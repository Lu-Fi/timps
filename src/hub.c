#include "hub.h"
#include "log.h"
#include "util.h"
#include "trace.h"
#include <string.h>

#define MOD "HUB"
static hub_source g_src[HUB_NSRC];
static void (*g_idr_cb)(int) = NULL;
static void (*g_act_cb)(int,int) = NULL;

void hub_set_idr_cb(void (*cb)(int src)){ g_idr_cb = cb; }

/* One IDR clock per video source, shared by every consumer (hub.h). The
 * encoder is shared, so N slow consumers each self-healing at their own
 * once-per-second cadence used to cost N IDRs per second - and an IDR at CBR
 * is the largest frame there is, so it lengthens every consumer's queue and
 * provokes the next round of drops. */
static pthread_mutex_t  g_idr_lock = PTHREAD_MUTEX_INITIALIZER;
static int64_t          g_idr_last_us[MS_MAX_VSTREAM];
static int64_t          g_idr_due_us[MS_MAX_VSTREAM];   /* valid while pending */
static volatile int     g_idr_pending[MS_MAX_VSTREAM];
static int64_t          g_key_us[MS_MAX_VSTREAM];       /* last keyframe publish */

/* 1 = issue now; else the request is coalesced until last+min_us (the
 * earliest of all pending deadlines wins), never dropped - see hub_tick */
static int idr_gate_locked(int src, int64_t now, int64_t min_us)
{
    int go = !g_idr_last_us[src] || now - g_idr_last_us[src] >= min_us;
    if (go) { g_idr_last_us[src] = now; g_idr_pending[src] = 0; }
    else {
        int64_t due = g_idr_last_us[src] + min_us;
        if (!g_idr_pending[src] || due < g_idr_due_us[src]) g_idr_due_us[src] = due;
        g_idr_pending[src] = 1;
    }
    return go;
}

static int idr_gate(int src, int64_t min_us)
{
    int64_t now = ms_now_us();
    pthread_mutex_lock(&g_idr_lock);
    int go = idr_gate_locked(src, now, min_us);
    pthread_mutex_unlock(&g_idr_lock);
    return go;
}

void hub_request_idr(int src)
{
    if ((unsigned)src < MS_MAX_VSTREAM && !idr_gate(src, HUB_IDR_START_MIN_US))
        return;
    if (g_idr_cb) g_idr_cb(src);
}

void hub_request_idr_since(int src, int64_t since_us)
{
    if ((unsigned)src < MS_MAX_VSTREAM) {
        pthread_mutex_lock(&g_idr_lock);
        int have = g_key_us[src] && g_key_us[src] >= since_us;
        pthread_mutex_unlock(&g_idr_lock);
        if (have) return;
    }
    hub_request_idr(src);
}

void hub_note_forced_idr(int src)
{
    if ((unsigned)src >= MS_MAX_VSTREAM) return;
    int64_t now = ms_now_us();
    pthread_mutex_lock(&g_idr_lock);
    g_idr_last_us[src] = now;
    pthread_mutex_unlock(&g_idr_lock);
}

/* Its own clock, never g_idr_last_us: the keyframe it produces lands in a
 * throwaway queue, so charging it to the start gate made the client's real
 * start request, moments later, wait out the whole interval. */
static int64_t g_idr_warm_us[MS_MAX_VSTREAM];

void hub_request_idr_warmup(int src)
{
    if ((unsigned)src >= MS_MAX_VSTREAM) return;
    hub_source *s = &g_src[src];
    pthread_mutex_lock(&s->lock);
    int ready = s->vp_ready;
    pthread_mutex_unlock(&s->lock);
    if (ready) return;
    int64_t now = ms_now_us();
    int go;
    pthread_mutex_lock(&g_idr_lock);
    go = (!g_idr_warm_us[src] || now - g_idr_warm_us[src] >= HUB_IDR_START_MIN_US)
      && (!g_idr_last_us[src] || now - g_idr_last_us[src] >= HUB_IDR_START_MIN_US);
    if (go) g_idr_warm_us[src] = now;
    pthread_mutex_unlock(&g_idr_lock);
    if (go && g_idr_cb) g_idr_cb(src);
}

/* recovery backoff (#1611): an IDR is the largest frame, so on a link that
 * keeps overflowing each forced one causes the next overflow. Every recovery
 * IDR granted within HUB_IDR_STORM_US + interval of the previous one doubles
 * the interval up to HUB_IDR_RECOVERY_MAX_US; beyond the GOP length the
 * natural keyframe comes first and cancels the request. Grants issued later by
 * hub_tick() count too: under a steady overflow nearly all of them come from
 * there. All g_rec_* are under g_idr_lock. */
static int64_t g_rec_last_us[MS_MAX_VSTREAM];
static int64_t g_rec_iv_us[MS_MAX_VSTREAM];
static int     g_rec_pending[MS_MAX_VSTREAM];

static int64_t rec_iv(int src, int64_t now)
{
    int64_t iv = g_rec_iv_us[src];
    if (!iv || now - g_rec_last_us[src] >= HUB_IDR_STORM_US + iv)
        iv = HUB_IDR_RECOVERY_MIN_US;
    return iv;
}

static void rec_granted(int src, int64_t now)
{
    int64_t iv = rec_iv(src, now);
    int storm = g_rec_last_us[src] && now - g_rec_last_us[src] < HUB_IDR_STORM_US + iv;
    g_rec_iv_us[src] = storm && iv < HUB_IDR_RECOVERY_MAX_US ? iv * 2 : iv;
    g_rec_last_us[src] = now;
    g_rec_pending[src] = 0;
}

int hub_request_idr_recovery(int src)
{
    if ((unsigned)src >= MS_MAX_VSTREAM) { hub_request_idr(src); return 1; }
    /* already coalesced: hub_tick() or a keyframe settles it. Consumers frozen
     * until a keyframe re-ask per packet; without this each of those costs a
     * syscall (no vDSO here) and a global lock for nothing. */
    if (g_idr_pending[src]) return 0;
    int64_t now = ms_now_us();
    pthread_mutex_lock(&g_idr_lock);
    int go = idr_gate_locked(src, now, rec_iv(src, now));
    if (go) rec_granted(src, now);
    else g_rec_pending[src] = 1;
    pthread_mutex_unlock(&g_idr_lock);
    if (go && g_idr_cb) g_idr_cb(src);
    return go;
}

/* A keyframe reaching the fan-out is what every deferred recovery request was
 * waiting for: consumers resync on it. Without cancelling the request here,
 * hub_tick() would force a SECOND IDR one interval later into an encoder whose
 * consumers have already recovered - so a single overflow burst cost two. */
static void hub_note_keyframe(int src, int64_t now)
{
    if ((unsigned)src >= MS_MAX_VSTREAM) return;
    pthread_mutex_lock(&g_idr_lock);
    g_key_us[src] = now;
    g_idr_pending[src] = 0;
    g_rec_pending[src] = 0;
    pthread_mutex_unlock(&g_idr_lock);
}

/* queue-overflow events per video stream (hub.h). 32-bit + __sync,
 * the same lock-free pattern httpd.c's g_drop_frames already uses. */
static volatile unsigned g_qdrops[MS_MAX_VSTREAM];

/* Rate-limited per-(consumer kind, stream) overflow summary. Sustained drops
 * were invisible at the shipped loglevel: the consumers WARN once per session
 * on their first KEYFRAME drop and log everything else at DEBUG, so an
 * operator with dozens of drops saw a silent log and a moving /control
 * counter. */
static const char *const g_dropkind[HUB_DROP_NKIND] = {
    "rec", "rtsp", "mp4", "webrtc", "srt"
};
static pthread_mutex_t g_dropsum_lock = PTHREAD_MUTEX_INITIALIZER;
static struct { unsigned n; int64_t t0; } g_dropsum[HUB_DROP_NKIND][MS_MAX_VSTREAM];
/* earliest open window deadline, 0 = no window open. Read unlocked once per
 * published frame (hub_tick), so a torn/stale read only delays a summary. */
static volatile int64_t g_dropsum_due;

static void drop_report(int kind, int src, unsigned n, int64_t span_us)
{
    LOGW(MOD,"chn=%d %s: %u queue overflow%s in the last %llds "
             "(consumer too slow)",
         src, g_dropkind[kind], n, n==1?"":"s",
         (long long)((span_us + 500000) / 1000000));
}

void hub_count_drops(fanqueue *q, int src, int kind)
{
    q->drop_src = src; q->drop_kind = kind;
}

/* Runs on the producer thread, once per push that evicted: `now` is the
 * publish instant the caller already holds, so no clock read of its own. */
static void note_drop(const fanqueue *q, int64_t now)
{
    int src = q->drop_src, kind = q->drop_kind;
    if ((unsigned)src >= MS_MAX_VSTREAM || (unsigned)kind >= HUB_DROP_NKIND)
        return;
    __sync_fetch_and_add(&g_qdrops[src], 1u);
    unsigned rep_n = 0; int64_t rep_span = 0;
    pthread_mutex_lock(&g_dropsum_lock);
    if (g_dropsum[kind][src].t0 == 0) g_dropsum[kind][src].t0 = now;
    g_dropsum[kind][src].n++;
    if (now - g_dropsum[kind][src].t0 >= HUB_DROP_REPORT_US) {
        rep_n = g_dropsum[kind][src].n; rep_span = now - g_dropsum[kind][src].t0;
        g_dropsum[kind][src].n = 0; g_dropsum[kind][src].t0 = 0;
    }
    /* cheapest correct deadline: the oldest open window can only be at or
     * before this one, so arm on the first opener and let hub_tick rescan */
    if (!g_dropsum_due) g_dropsum_due = now + HUB_DROP_REPORT_US;
    pthread_mutex_unlock(&g_dropsum_lock);
    if (rep_n) drop_report(kind, src, rep_n, rep_span);
}

/* Emit and close any open drop-summary window for a stream. Called when a
 * stream loses its last subscriber: an on-demand stream then idle-stops and
 * publishes nothing more, so hub_tick() would hold the window open until the
 * next viewer arrives - minutes or hours later - and report the burst as if
 * it had just happened. */
static void hub_drop_flush(int src)
{
    if ((unsigned)src >= MS_MAX_VSTREAM) return;
    struct { int k; unsigned n; int64_t span; } rep[HUB_DROP_NKIND];
    int nrep = 0;
    int64_t now = ms_now_us();
    pthread_mutex_lock(&g_dropsum_lock);
    for (int k=0;k<HUB_DROP_NKIND;k++){
        if (!g_dropsum[k][src].n) continue;
        rep[nrep].k=k; rep[nrep].n=g_dropsum[k][src].n;
        rep[nrep].span=now-g_dropsum[k][src].t0; nrep++;
        g_dropsum[k][src].n=0; g_dropsum[k][src].t0=0;
    }
    pthread_mutex_unlock(&g_dropsum_lock);
    /* g_dropsum_due may now name a window that is gone; hub_tick() rescans and
     * recomputes it, so a stale deadline costs one scan and nothing else. */
    for (int i=0;i<nrep;i++) drop_report(rep[i].k, src, rep[i].n, rep[i].span);
}

/* Producer-side tick, called once per published frame. Two jobs, both of them
 * "a deadline passed and nobody is going to come back and ask": issue a
 * recovery IDR that was coalesced away, and close a drop-summary window whose
 * consumer went quiet. Both fast paths are one load of a volatile. */
static void hub_tick(int src, int64_t now)
{
    if ((unsigned)src < MS_MAX_VSTREAM && g_idr_pending[src]) {
        int go = 0;
        pthread_mutex_lock(&g_idr_lock);
        if (g_idr_pending[src] && now >= g_idr_due_us[src]) {
            g_idr_pending[src] = 0; g_idr_last_us[src] = now; go = 1;
            if (g_rec_pending[src]) rec_granted(src, now);
        }
        pthread_mutex_unlock(&g_idr_lock);
        if (go && g_idr_cb) g_idr_cb(src);
    }
    if (g_dropsum_due && now >= g_dropsum_due) {
        struct { int k, s; unsigned n; int64_t span; } rep[HUB_DROP_NKIND*MS_MAX_VSTREAM];
        int nrep = 0;
        int64_t next = 0;
        pthread_mutex_lock(&g_dropsum_lock);
        for (int k=0;k<HUB_DROP_NKIND;k++)
            for (int s=0;s<MS_MAX_VSTREAM;s++){
                if (!g_dropsum[k][s].t0) continue;
                if (now - g_dropsum[k][s].t0 >= HUB_DROP_REPORT_US){
                    rep[nrep].k=k; rep[nrep].s=s; rep[nrep].n=g_dropsum[k][s].n;
                    rep[nrep].span=now-g_dropsum[k][s].t0; nrep++;
                    g_dropsum[k][s].n=0; g_dropsum[k][s].t0=0;
                } else {
                    int64_t d = g_dropsum[k][s].t0 + HUB_DROP_REPORT_US;
                    if (!next || d < next) next = d;
                }
            }
        g_dropsum_due = next;
        pthread_mutex_unlock(&g_dropsum_lock);
        for (int i=0;i<nrep;i++)
            if (rep[i].n) drop_report(rep[i].k, rep[i].s, rep[i].n, rep[i].span);
    }
}

unsigned hub_get_drops(int src)
{
    return (unsigned)src < MS_MAX_VSTREAM ? g_qdrops[src] : 0u;
}
void hub_set_activity_cb(void (*cb)(int src, int active)){ g_act_cb = cb; }

/* Activity callback serialization. Notifications are LEVEL based (derived
 * from the current nsub at callback time), never edge based, so concurrent
 * subscribe/unsubscribe can never deliver a stale "stop" after a "start".
 * g_act_lock serializes callbacks; s->lock is NOT held while calling out
 * (the callback may call back into hub functions). */
static pthread_mutex_t g_act_lock = PTHREAD_MUTEX_INITIALIZER;

static void hub_notify_activity(int src)
{
    hub_source *s = hub_get(src);
    if (!s || !g_act_cb) return;
    pthread_mutex_lock(&g_act_lock);
    /* re-read nsub NOW: the last notification to run always carries the
     * current subscriber state, so a source with consumers is never stopped */
    int n;
    pthread_mutex_lock(&s->lock); n = s->nsub; pthread_mutex_unlock(&s->lock);
    g_act_cb(src, n > 0 ? 1 : 0);
    pthread_mutex_unlock(&g_act_lock);
}

int hub_active(int src)
{
    hub_source *s = hub_get(src); if(!s) return 0;
    int n; pthread_mutex_lock(&s->lock); n=s->nsub; pthread_mutex_unlock(&s->lock);
    return n>0;
}

int hub_subs(int src)
{
    hub_source *s = hub_get(src); if(!s) return 0;
    int n; pthread_mutex_lock(&s->lock); n=s->nsub; pthread_mutex_unlock(&s->lock);
    return n;
}

int hub_video_subs(void)
{
    int total=0;
    for (int i=0;i<MS_MAX_VSTREAM;i++){
        hub_source *s=hub_get(i); if(!s) continue;
        pthread_mutex_lock(&s->lock); total+=s->nsub; pthread_mutex_unlock(&s->lock);
    }
    return total;
}

int hub_image_subs(void)
{
    int total = hub_video_subs();
    for (int i=HUB_JPEG_SRC;i<HUB_JPEG_SRC+HUB_NJPEG;i++){
        hub_source *s=hub_get(i); if(!s) continue;
        pthread_mutex_lock(&s->lock); total+=s->nsub; pthread_mutex_unlock(&s->lock);
    }
    return total;
}

static int (*g_control_cb)(const char*,const char*) = NULL;
void hub_set_control_cb(int (*cb)(const char *key, const char *val)){ g_control_cb = cb; }
int hub_control(const char *key, const char *val){ return g_control_cb ? g_control_cb(key, val) : 0; }

static void (*g_control_commit_cb)(void) = NULL;
void hub_set_control_commit_cb(void (*cb)(void)){ g_control_commit_cb = cb; }
void hub_control_commit(void){ if (g_control_commit_cb) g_control_commit_cb(); }

/* ---- JPEG source selection & on-demand grab ----------------------------
 * See hub.h for the callers/rationale. */

int hub_pick_jpeg_src(const ms_config *cfg, int chn, int strict)
{
    /* videoN.enabled is restart-only: a boot-disabled stream that was live-
     * enabled has no publisher, so it cannot be a JPEG source - gate on the
     * boot snapshot (see config.h). */
    if (chn>=0 && chn<MS_MAX_VSTREAM &&
        g_cfg_boot.video[chn].enabled && g_cfg_boot.video[chn].jpeg_enabled)
        return HUB_JPEG_SRC_N(chn);
    if (strict) return -1;
    if (cfg->jpeg.enabled && !config_privacy_any(cfg)) return HUB_JPEG_SRC;
    for (int i=0;i<MS_MAX_VSTREAM;i++)
        if (g_cfg_boot.video[i].enabled && g_cfg_boot.video[i].jpeg_enabled)
            return HUB_JPEG_SRC_N(i);
    return -1;
}

/* a mutex, not an atomic: 64-bit atomics need libatomic on MIPS32 */
static pthread_mutex_t g_img_lock = PTHREAD_MUTEX_INITIALIZER;
static int64_t         g_img_ready_us;

void hub_set_image_ready_at(int64_t us)
{
    pthread_mutex_lock(&g_img_lock); g_img_ready_us = us; pthread_mutex_unlock(&g_img_lock);
}

static int64_t image_hold_until(void)
{
    pthread_mutex_lock(&g_img_lock);
    int64_t r = g_img_ready_us;
    pthread_mutex_unlock(&g_img_lock);
    int64_t cap = ms_now_us() + (int64_t)HUB_IMAGE_HOLD_MAX_MS * 1000;
    return r > cap ? cap : r;
}

/* pop the next packet, discarding anything that isn't a JPEG (defensive:
 * every hub source publishes exactly one media type in practice, but a
 * subscriber has no other way to be sure) or arrives before not_before,
 * within the remaining deadline (extended by that hold). */
static ms_pkt *jpeg_pop(fanqueue *q, int wait_ms, int64_t not_before)
{
    int64_t now = ms_now_us();
    int64_t deadline = now + (int64_t)wait_ms*1000 +
                       (not_before > now ? not_before - now : 0);
    for (;;){
        int64_t left_ms = (deadline - ms_now_us())/1000;
        if (left_ms <= 0) return NULL;             /* timed out */
        ms_pkt *p = fanqueue_pop(q,(int)left_ms);
        if (!p) return NULL;                       /* timed out */
        if (p->media==MS_MEDIA_JPEG && ms_now_us() >= not_before) return p;
        pkt_unref(p);
    }
}

ms_pkt *hub_grab_jpeg(int src, int wait_ms, int *busy,
                      hub_grab_hook hook, void *hook_ctx)
{
    if (busy) *busy = 0;
    fanqueue q;
    if (fanqueue_init(&q,4)) return NULL;
    if (hub_subscribe(src,&q)!=0){ fanqueue_free(&q); if (busy) *busy=1; return NULL; }
    /* make the queue reachable before the first wait, so a shutdown that lands
     * between here and the release below can close it (see hub_grab_hook) */
    if (hook) hook(&q, hook_ctx);
    /* read after the subscribe: its activity callback may have set it */
    int64_t hold = image_hold_until();
    ms_pkt *p = jpeg_pop(&q,wait_ms,hold);
    if (!p && fanqueue_closed(&q)) {            /* shutting down: do not start
                                                 * the second half at all */
        if (hook) hook(NULL, hook_ctx);
        hub_unsubscribe(src,&q); fanqueue_free(&q);
        return NULL;
    }
    int vsrc=-1;                    /* helper video subscription (2nd half) */
    fanqueue vq;
    if (!p){
        if (src > HUB_JPEG_SRC){    /* piggyback: HUB_JPEG_SRC_N(n) -> video n */
            vsrc = src - (HUB_JPEG_SRC + 1);
            /* tiny queue: the video frames themselves are discarded (drop-
             * oldest on overflow); the subscription only exists to wake the
             * parent video pipeline like any RTSP/fMP4 viewer would */
            if (fanqueue_init(&vq,2)!=0) vsrc=-1;
            else if (hub_subscribe(vsrc,&vq)!=0){ fanqueue_free(&vq); vsrc=-1; }
        }
        p = jpeg_pop(&q, vsrc >= 0 ? wait_ms + HUB_JPEG_COLD_EXTRA_MS : wait_ms,
                     hold);
    }
    /* release the helper video subscription FIRST (it was taken last), then
     * the JPEG one; hub_unsubscribe waits out any in-flight publish before
     * its fanqueue is freed (no UAF), and once both are gone the HAL's
     * activity callback + idle-stop debounce return the camera to idle. */
    if (vsrc>=0){ hub_unsubscribe(vsrc,&vq); fanqueue_free(&vq); }
    if (hook) hook(NULL, hook_ctx);   /* before the free, never after */
    hub_unsubscribe(src,&q);
    fanqueue_free(&q);
    return p;
}

/* hub_publish() snapshots s->subs[] under s->lock and then pushes to those
 * queues AFTER releasing s->lock (see hub_publish). Since hub_unsubscribe()
 * callers destroy/free their fanqueue right after it returns, a push that
 * already snapshotted a queue must be allowed to finish before unsubscribe
 * for that queue returns - otherwise fanqueue_push() could run against a
 * queue whose mutex/cond has just been destroyed (use-after-free).
 * hub_publish() has exactly one producer thread per source (one video/jpeg/
 * audio thread per hub_source), so a plain per-source busy flag - not a
 * counter - is enough to track "a push for this source is in flight".
 * Kept as hub.c-local arrays (not fields on hub_source in hub.h) since this
 * is purely an internal publish/unsubscribe handshake; protected by the
 * same per-source s->lock as the rest of hub_source. */
static int             g_pushing[HUB_NSRC];
static pthread_cond_t  g_push_done[HUB_NSRC];

/* P-01: one recycling packet pool per hub source. The producer assembles each
 * access unit straight into a pooled buffer and hands it to hub_publish_take(),
 * so the old per-frame malloc + full-frame copy (pkt_new in hub_publish) is
 * gone on the converted paths. Pools are process-lifetime statics (never
 * freed): a slow subscriber can hold a packet long after the producer stopped,
 * and the last unref must always find a live pool to return the buffer to.
 *
 * Sizing (per source):
 *   HUB_POOL_MAX_FREE - idle buffers kept for reuse. The idle case needs just
 *     1 (the producer keeps publishing with 0 subs through the stop-debounce
 *     window, borrowing+returning the SAME buffer with zero churn). A few more
 *     absorb the small in-flight working set of a couple of responsive clients
 *     (build + a handful queued) without malloc churn; a genuinely slow client
 *     or the recorder pre-roll ring pins many buffers, but those exceed the
 *     pool and simply fall back to malloc/free - i.e. no worse than today.
 *   HUB_POOL_KEEP_CAP - the small/large split point. Freelist entries stay at
 *     or under it, bounding the freelist's idle memory to HUB_POOL_MAX_FREE *
 *     HUB_POOL_KEEP_CAP per source (~384 KB). High-frequency P-frames stay
 *     well under it and recycle for free.
 *
 * R-01 (REVIEW_2026-08-07, left open pending a soak measurement): at 96 KB
 * this split ALSO used to mean "freed on return", and the frames above it are
 * not the one-off the comment assumed - every IDR is (256-400 KB observed at
 * 1080p/3000 kbps) and every 1080p JPEG is (~800 KB observed, hal_ingenic.c
 * :106-117), i.e. ~1/GOP per video source plus every MJPEG/snapshot frame paid
 * a malloc+free of that size. pkt_pool now keeps ONE such buffer per source
 * (pkt_pool->big) so those recycle too, handed out only for requests that are
 * themselves over the split so cap ~= len still holds on every published
 * packet. Raising HUB_POOL_KEEP_CAP instead would have quadrupled the idle
 * ceiling this constant exists to defend; the one big slot adds at most one
 * buffer, and hub_pool_trim() gives it back when a producer stops. */
#ifndef HUB_POOL_MAX_FREE
#define HUB_POOL_MAX_FREE 4
#endif
#ifndef HUB_POOL_KEEP_CAP
#define HUB_POOL_KEEP_CAP (96*1024)
#endif
static pkt_pool        g_pool[HUB_NSRC];

void hub_init(void)
{
    for (int i=0;i<HUB_NSRC;i++){
        memset(&g_src[i], 0, sizeof(hub_source));
        pthread_mutex_init(&g_src[i].lock, NULL);
        g_pushing[i] = 0;
        pthread_cond_init(&g_push_done[i], NULL);
        pkt_pool_init(&g_pool[i], HUB_POOL_MAX_FREE, HUB_POOL_KEEP_CAP);
    }
}

ms_pkt *hub_pkt_get(int src, size_t cap)
{
    if (src < 0 || src >= HUB_NSRC) return NULL;
    return pkt_pool_get(&g_pool[src], cap);
}

void hub_pool_trim(int src)
{
    if (src < 0 || src >= HUB_NSRC) return;
    pkt_pool_trim(&g_pool[src]);
}

hub_source *hub_get(int src)
{
    if (src<0 || src>=HUB_NSRC) return NULL;
    return &g_src[src];
}

void hub_set_video_params(int src, int vcodec, int w, int h, int fps)
{
    hub_source *s = hub_get(src); if(!s) return;
    pthread_mutex_lock(&s->lock);
    s->active=1; s->vcodec=vcodec; s->width=w; s->height=h; s->fps=fps;
    vparam_init(&s->vp, vcodec);
    s->vp_ready=0;
    pthread_mutex_unlock(&s->lock);
}

int hub_get_video_params(int src, int *vcodec, int *w, int *h, int *fps)
{
    hub_source *s = hub_get(src); if(!s) return 0;
    int act;
    pthread_mutex_lock(&s->lock);
    act = s->active;
    if (vcodec) *vcodec = s->vcodec;
    if (w)      *w      = s->width;
    if (h)      *h      = s->height;
    if (fps)    *fps    = s->fps;
    pthread_mutex_unlock(&s->lock);
    return act;
}

int hub_get_vparam(int src, vparam *out)
{
    hub_source *s = hub_get(src); if(!s) return 0;
    int ready;
    pthread_mutex_lock(&s->lock);
    *out = s->vp;
    ready = s->vp_ready;
    pthread_mutex_unlock(&s->lock);
    return ready;
}

double hub_get_fps(int src)
{
    hub_source *s = hub_get(src); if(!s) return 0.0;
    double fps;
    pthread_mutex_lock(&s->lock);
    /* fwin only advances while the producer publishes - same staleness rule as
     * hub_get_bitrate() below, which has had it since eda8302 while this one
     * did not. Without it an idle on-demand stream reports whatever the last
     * closed window happened to hold, and the window right before an idle-stop
     * (or right after a StartRecvPic) is exactly the atypical one. That made
     * {fps} and {bitrate} disagree on the same overlay - a frozen number next
     * to a 0 - with no way for a reader to tell which was measuring. */
    fps = (ms_now_us() - s->fwin < 2000000) ? s->mfps : 0.0;
    pthread_mutex_unlock(&s->lock);
    return fps;
}

double hub_get_bitrate(int src)
{
    hub_source *s = hub_get(src); if(!s) return 0.0;
    double kbps;
    pthread_mutex_lock(&s->lock);
    /* bwin only advances while the producer publishes; if the last window is
     * stale the stream is idle (on-demand encoder stopped) - report 0 rather
     * than a frozen last-seen rate. */
    kbps = (ms_now_us() - s->bwin < 2000000) ? s->mkbps : 0.0;
    pthread_mutex_unlock(&s->lock);
    return kbps;
}

static void audio_set(int src, int acodec, int samplerate, int channels)
{
    hub_source *s = hub_get(src); if(!s) return;
    pthread_mutex_lock(&s->lock);
    s->active=1; s->acodec=acodec; s->samplerate=samplerate; s->channels=channels;
    pthread_mutex_unlock(&s->lock);
}

static void audio_clear(int src)
{
    hub_source *s = hub_get(src); if(!s) return;
    pthread_mutex_lock(&s->lock);
    s->active=0;
    pthread_mutex_unlock(&s->lock);
}

static int audio_get(int src, int *acodec, int *samplerate, int *channels)
{
    hub_source *s = hub_get(src); if(!s) return 0;
    int act;
    pthread_mutex_lock(&s->lock);
    act = s->active;
    if (acodec) *acodec = s->acodec;
    if (samplerate) *samplerate = s->samplerate;
    if (channels) *channels = s->channels;
    pthread_mutex_unlock(&s->lock);
    return act;
}

void hub_set_audio_params(int acodec, int samplerate, int channels)
{ audio_set(HUB_AUDIO_SRC, acodec, samplerate, channels); }
void hub_clear_audio_params(void) { audio_clear(HUB_AUDIO_SRC); }
int  hub_get_audio(int *acodec, int *samplerate, int *channels)
{ return audio_get(HUB_AUDIO_SRC, acodec, samplerate, channels); }

void hub_set_audio2_params(int acodec, int samplerate, int channels)
{ audio_set(HUB_AUDIO_SRC2, acodec, samplerate, channels); }
void hub_clear_audio2_params(void) { audio_clear(HUB_AUDIO_SRC2); }
int  hub_get_audio2(int *acodec, int *samplerate, int *channels)
{ return audio_get(HUB_AUDIO_SRC2, acodec, samplerate, channels); }

int hub_subscribe(int src, fanqueue *q)
{
    hub_source *s = hub_get(src); if(!s) return -1;
    int rc=-1, nsnap=0;
    pthread_mutex_lock(&s->lock);
    if (s->nsub < HUB_MAX_SUBS){ s->subs[s->nsub++]=q; rc=0; }
    nsnap = s->nsub;   /* L11: snapshot for logging - nsub can change again
                        * the moment the lock is released */
    pthread_mutex_unlock(&s->lock);
    if (rc==0){
        LOGD(MOD,"subscribe src=%d nsub=%d", src, nsnap);
        hub_notify_activity(src);      /* level based, not edge based */
    }
    return rc;
}

void hub_unsubscribe(int src, fanqueue *q)
{
    hub_source *s = hub_get(src); if(!s) return;
    pthread_mutex_lock(&s->lock);
    for (int i=0;i<s->nsub;i++){
        if (s->subs[i]==q){
            s->subs[i]=s->subs[--s->nsub];
            break;
        }
    }
    /* Wait out any hub_publish() push already in flight for this source: it
     * may have snapshotted subs[] (possibly including q) before we removed
     * q above, and our caller frees/destroys q right after we return. */
    while (g_pushing[src])
        pthread_cond_wait(&g_push_done[src], &s->lock);
    int nsnap = s->nsub;   /* L11: snapshot for logging (see hub_subscribe) */
    pthread_mutex_unlock(&s->lock);
    LOGD(MOD,"unsubscribe src=%d nsub=%d", src, nsnap);
    if (nsnap == 0) hub_drop_flush(src);
    hub_notify_activity(src);          /* level based, not edge based */
}

/* Shared per-frame under-lock bookkeeping for both hub_publish() (borrowed
 * buffer, copies) and hub_publish_take() (pooled buffer, no copy). Updates the
 * cached vparam/fps/bitrate for VIDEO and snapshots the subscriber list, all
 * under s->lock. `now` is the producer's publish instant, threaded in from the
 * caller (see hub_publish() in hub.h): this used to sample its own here, under
 * the lock, microseconds after the caller had already paid a syscall for one.
 * vparam_update() reads the AU buffer HERE, exactly as before, at the same
 * point in the sequence relative to the push - the take path passes
 * the same (data,len) it will hand to subscribers, and the producer's packet is
 * still fully owned at this point, so vparam sees identical bytes. Raises
 * g_pushing[src] while a subscriber snapshot is "out" so a concurrent
 * hub_unsubscribe() waits for the push loop before destroying a fanqueue.
 * Returns the snapshot count; sets *pushing (nonzero => caller must call
 * hub_finish_push()). */
static int hub_prepare_locked(hub_source *s, int src,
                              const uint8_t *data, size_t len,
                              int keyframe, int media, int64_t now,
                              fanqueue **subs_snap, int *pushing)
{
    int nsub_snap;
    *pushing = 0;
    if (media == MS_MEDIA_VIDEO && keyframe) hub_note_keyframe(src, now);
    hub_tick(src, now);
    pthread_mutex_lock(&s->lock);
    if (media == MS_MEDIA_VIDEO) {
        if (keyframe || !s->vp_ready) {
            if (vparam_update(&s->vp, data, len)) s->vp_ready = 1;
        }
        if (s->fwin == 0) s->fwin = now;
        s->fcount++;
        if (now - s->fwin >= 1000000) {
            s->mfps = s->fcount * 1000000.0 / (now - s->fwin);
            s->fcount = 0; s->fwin = now;
        }
        if (s->bwin == 0) s->bwin = now;
        s->bcount += len;
        if (now - s->bwin >= 1000000) {
            /* bytes -> kbit/s: bytes*8/1000 over (now-bwin)/1e6 seconds */
            s->mkbps = s->bcount * 8000.0 / (now - s->bwin);
            s->bcount = 0; s->bwin = now;
        }
    }
    nsub_snap = s->nsub;
    for (int i=0;i<nsub_snap;i++) subs_snap[i] = s->subs[i];
    if (nsub_snap > 0) { g_pushing[src] = 1; *pushing = 1; }
    pthread_mutex_unlock(&s->lock);
    return nsub_snap;
}

/* Clear the in-flight-push flag and wake any hub_unsubscribe() waiting on it. */
static void hub_finish_push(int src)
{
    hub_source *s = hub_get(src); if(!s) return;
    pthread_mutex_lock(&s->lock);
    g_pushing[src] = 0;
    pthread_cond_broadcast(&g_push_done[src]);
    pthread_mutex_unlock(&s->lock);
}

void hub_publish(int src, const uint8_t *data, size_t len,
                 int64_t pts_us, int keyframe, int media, int64_t now_us)
{
    hub_source *s = hub_get(src); if(!s) return;

    fanqueue *subs_snap[HUB_MAX_SUBS];
    int pushing = 0;
    int nsub_snap = hub_prepare_locked(s, src, data, len, keyframe, media,
                                       now_us, subs_snap, &pushing);

    if (nsub_snap == 0) return;      /* nobody listening: skip the malloc + copy */

    /* The big pkt_new (malloc + up to ~1 MB memcpy) is done AFTER releasing the
     * lock. Prefer hub_publish_take() on the hot video/JPEG paths to avoid this
     * copy entirely; this borrowed-buffer path stays for the audio producers
     * (tiny frames) and any caller that cannot assemble into a pooled buffer. */
    ms_pkt *p = pkt_new(data, len, pts_us, keyframe, media);
    if (p) {
        /* Publish-instant stamp, now UNCONDITIONAL (was trace-gated): besides
         * trace.h's per-AU `age`, the RTCP SR pairing (rtsp.c rtp_sr_anchor)
         * needs the capture-side wall time of each packet - pairing the media
         * timestamp with the consumer loop's iteration clock instead is off
         * by the fanqueue latency, which spikes to hundreds of ms during a
         * TCP-backpressure drain and made every SR sent mid-drain claim a
         * different bogus timeline (ffmpeg: "Non-monotonic DTS" waves on the
         * plain TCP+audio path, rtcpfix-camC/-camA 2026-08-11). One
         * clock_gettime per published frame PER SOURCE (~25-40/s), not per
         * subscriber - well under P-03's per-session-per-frame concern. And
         * now not even that: it is the producer's own reading, handed in. */
        p->enq_us = now_us;
        /* push after releasing s->lock; each push takes its own ref, the
         * builder's own reference is released once below. */
        for (int i=0;i<nsub_snap;i++)
            if (fanqueue_push(subs_snap[i], pkt_ref(p)))
                note_drop(subs_snap[i], now_us);
        pkt_unref(p);
    }

    if (pushing) hub_finish_push(src);   /* clear even if pkt_new failed */
}

void hub_publish_take(int src, ms_pkt *p,
                      int64_t pts_us, int keyframe, int media, int64_t now_us)
{
    hub_source *s = hub_get(src);
    if (!s || !p) { pkt_unref(p); return; }   /* pkt_unref(NULL) is a no-op */

    p->pts_us   = pts_us;
    p->keyframe = keyframe;
    p->media    = media;
    /* see hub_publish(): unconditional publish-instant stamp (trace `age` +
     * the RTCP SR media<->wall anchor), taken from the producer's own clock
     * read. Stamped before the fan-out so every subscriber sees the same
     * publish instant. */
    p->enq_us   = now_us;

    fanqueue *subs_snap[HUB_MAX_SUBS];
    int pushing = 0;
    int nsub_snap = hub_prepare_locked(s, src, p->data, p->len, keyframe, media,
                                       now_us, subs_snap, &pushing);

    if (nsub_snap == 0) {
        /* 0 subscribers: consume the producer's reference. This returns the
         * buffer straight to the source pool (no copy, no free) - invariant (a):
         * publishing through the idle-stop window stays a borrow+return of the
         * same buffer, never a per-frame malloc/free. */
        pkt_unref(p);
        return;
    }

    /* Zero-copy fan-out: each push takes its own ref; the producer's own
     * reference is released once below (its buffer returns to the pool only
     * once the last subscriber has drained it). */
    for (int i=0;i<nsub_snap;i++)
        if (fanqueue_push(subs_snap[i], pkt_ref(p)))
            note_drop(subs_snap[i], now_us);
    pkt_unref(p);

    if (pushing) hub_finish_push(src);
}
