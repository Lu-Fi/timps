/* record.c - local recording to SD as fragmented-MP4 segments, raptor-RMR
 * style. Subscribes to a video stream (+AAC audio) on the hub and muxes with
 * the SAME fmp4 muxer used for /stream.mp4, writing rotating segment files
 * under <record.dir>/<hostname>/records/<strftime name>.mp4.
 *
 * Modes:
 *   continuous  - record whenever enabled.
 *   motion      - record around motion: a small ring buffer provides pre-roll
 *                 (from the keyframe before the trigger), and recording
 *                 continues until post_roll_s after the last motion.
 * A manual override (/control record start/stop, the control-bar button) wins
 * over the config mode. Segments rotate every record.segment_s at a keyframe
 * boundary; before each new segment the oldest files are pruned until at least
 * record.min_free_mb is free.
 *
 * Only built with USE_RECORD (default on); without it the stubs at the bottom
 * keep the call sites (main.c/control.c) unconditional, exactly like srt.c. */
#ifdef USE_RECORD
#include "record.h"
#include "hub.h"
#include "frame.h"
#include "fanqueue.h"
#include "mp4/fmp4.h"
#include "codec/aac.h"
#include "rotate_caps.h"   /* ms_vstream_eff_dims (post-rotation mux dims) */
#include "hal/imp_motion.h"
#include "log.h"
#include "util.h"

#include <pthread.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>
#include <time.h>
#include <errno.h>
#include <sys/stat.h>
#include <dirent.h>
#include <fcntl.h>

#define MOD "REC"
/* fanqueue capacity (packet pointers; retained packet payloads are the real
 * cost) - a stalled recorder consumer otherwise pins every queued ms_pkt's
 * full frame alive via refcount. At roughly 2K@4-6 Mbit/s, 256 slots could
 * pin several MB per stall; 128 halves that worst case while still giving a
 * slow SD card/segment-rotation stall plenty of headroom (M10). */
#ifndef REC_QCAP
#define REC_QCAP   128
#endif
#define RING_CAP   256          /* pre-roll ring: recent packets */
/* pre-roll ring is otherwise bounded only by count (RING_CAP) and time
 * (pre_roll_s) - neither bounds BYTES. At modest fps a long pre_roll_s and a
 * high bitrate can hold far fewer than RING_CAP packets while each one is
 * large, so total memory referenced (these are pkt_ref()'d, not copied, but
 * still real bytes kept alive) is otherwise unbounded. Hard safety backstop,
 * independent of config: even the most generous realistic pre_roll_s/bitrate
 * combination fits comfortably under this. -D-overridable like the other
 * small-RAM knobs (default unchanged, L17). */
#ifndef RING_MAX_BYTES
#define RING_MAX_BYTES (4*1024*1024)
#endif

static const ms_config *g_rc;
static ms_stopgate      g_gate;   /* P-02: stop-condvar (was a volatile run flag + slice-sleep) */
static pthread_t        g_thr;
static int              g_started;

static pthread_mutex_t  g_lock = PTHREAD_MUTEX_INITIALIZER;
static int              g_manual = -1;   /* -1 auto, 0 forced off, 1 forced on */
/* status snapshot (under g_lock) */
static int              g_recording;
static long long        g_curbytes;
static char             g_curfile[160];
/* write-error latch (under g_lock) for ms_record_status - see record.h */
static long long        g_werrs;
static long long        g_werr_us;
static char             g_werr[64];
/* statvfs result for /control (under g_lock), refreshed by rec_thread: run on
 * the HTTP thread, a wedged SD card or hard-mounted NFS blocked every poll */
static long long        g_free_mb = -1;
#define REC_FREE_POLL_US (10*1000000LL)

static void free_mb_refresh(int64_t *next_us)
{
    int64_t now = ms_now_us();
    if (now < *next_us) return;
    *next_us = now + REC_FREE_POLL_US;
    char dir[128];
    config_str_lock();
    snprintf(dir,sizeof dir,"%s",g_rc->record.dir);
    config_str_unlock();
    long long fm = ms_free_mb(dir);
    pthread_mutex_lock(&g_lock);
    g_free_mb = fm;
    pthread_mutex_unlock(&g_lock);
}

static void note_werr(const char *op, int err)
{
    pthread_mutex_lock(&g_lock);
    g_werrs++;
    g_werr_us = ms_now_us();
    snprintf(g_werr, sizeof g_werr, "%s: %s", op, strerror(err));
    pthread_mutex_unlock(&g_lock);
}

/* ---- pre-roll ring (motion mode) ---- */
static ms_pkt *r_buf[RING_CAP];
static int     r_head, r_count;
static size_t  r_bytes;                /* sum of r_buf[*]->len currently held */

static void ring_clear(void)
{
    for (int i=0;i<r_count;i++) pkt_unref(r_buf[(r_head+i)%RING_CAP]);
    r_head=r_count=0; r_bytes=0;
}
static void ring_push(ms_pkt *p, int64_t pre_us)
{
    if (r_count==RING_CAP){
        r_bytes-=r_buf[r_head]->len;
        pkt_unref(r_buf[r_head]); r_head=(r_head+1)%RING_CAP; r_count--;
    }
    r_buf[(r_head+r_count)%RING_CAP]=pkt_ref(p); r_count++; r_bytes+=p->len;
    /* trim by time, but keep the newest keyframe at or before the cutoff: the
     * window starts decoding there, and a plain time trim dropped it and cut
     * the pre-roll to whatever followed the next keyframe (often ~nothing).
     * Without such a keyframe everything older than the cutoff is useless -
     * flush_ring() starts at a keyframe anyway. */
    int64_t cut = p->pts_us - pre_us;
    int n_old = 0, lastkey = -1;
    for (; n_old<r_count-1; n_old++){
        ms_pkt *f=r_buf[(r_head+n_old)%RING_CAP];
        if (f->pts_us > cut) break;
        if (f->media==MS_MEDIA_VIDEO && f->keyframe) lastkey=n_old;
    }
    int drop = pre_us<=0 ? r_count-1 : lastkey>=0 ? lastkey : n_old;
    for (int i=0;i<drop;i++){
        ms_pkt *f=r_buf[r_head];
        r_bytes-=f->len; pkt_unref(f); r_head=(r_head+1)%RING_CAP; r_count--;
    }
    /* hard byte backstop, independent of the time trim above (see
     * RING_MAX_BYTES) */
    while (r_count>1 && r_bytes>RING_MAX_BYTES){
        ms_pkt *f=r_buf[r_head];
        r_bytes-=f->len; pkt_unref(f); r_head=(r_head+1)%RING_CAP; r_count--;
    }
}

int rec_clip_cap_s(int seconds, int kbps, long long tmp_free_mb, long long avail_mb)
{
    if (kbps <= 0) kbps = 4000;
    long long per_s = (long long)kbps * 1000 / 8 + 16000;      /* + audio, boxes */
    long long room = tmp_free_mb;
    if (avail_mb >= 0 && (room < 0 || avail_mb < room)) room = avail_mb;
    if (room < 0) return seconds;
    long long fit = room * 1024 * 1024 / 2 / per_s;
    return fit < seconds ? (int)fit : seconds;
}

#ifdef REC_RING_TEST
/* test-only view of the ring - see scripts/test_record_ring.c */
void rec_ring_push_test(ms_pkt *p, int64_t pre_us) { ring_push(p, pre_us); }
void rec_ring_clear_test(void) { ring_clear(); }
/* pts of the oldest buffered keyframe (the pre-roll start), -1 if none */
int64_t rec_ring_start_test(void)
{
    for (int i=0;i<r_count;i++){
        ms_pkt *p=r_buf[(r_head+i)%RING_CAP];
        if (p->media==MS_MEDIA_VIDEO && p->keyframe) return p->pts_us;
    }
    return -1;
}
int rec_ring_count_test(void) { return r_count; }
#endif

/* ---- filesystem helpers ----
 * ms_path_unsafe / ms_free_mb / ms_mkdirs / ms_media_path live in util.c,
 * shared with timelapse.c - the '..' check is a security check (L10/L-2) and
 * used to exist as word-identical twins here and there; see util.h for the
 * chosen component semantics. */

/* how many prune victims one tree walk collects. Once the card sits at
 * min_free_mb - the steady state of continuous recording - EVERY seg_open()
 * prunes, and the old code re-walked the whole records tree (opendir/readdir/
 * lstat over thousands of segments) once per deleted file. That walk runs
 * synchronously inside seg_open() while encoded frames pile into the record
 * fanqueue, so on a full card it costs dropped frames / a re-requested IDR
 * that every RTSP+SRT viewer pays for too, not just the recording. One walk
 * now yields this many oldest files; a rotation frees at most one segment's
 * worth of space, so 32 covers a normal cycle many times over and the
 * re-walk below is the rare fallback (e.g. after an external bulk write to
 * the card). */
#define PRUNE_BATCH 32

typedef struct { int64_t mt; char path[336]; } prune_cand;

/* insertion into a bounded array kept sorted oldest-first: with PRUNE_BATCH
 * small this beats a heap in both code size and constant factor, and the
 * common case (a file NEWER than every candidate held) is a single compare.
 * A pre-NTP-sync mtime sorts as NEWEST (keeping its relative order): that
 * footage was written right after a boot/power cut, which is exactly what
 * must not go first. */
static void cand_add(prune_cand *c, int *n, const char *path, time_t t)
{
    int64_t mt = (int64_t)t < MS_SANE_EPOCH || ms_presync_recent(t) ? (int64_t)t + ((int64_t)1 << 40)
                                                                   : (int64_t)t;
    if (*n==PRUNE_BATCH && mt>=c[PRUNE_BATCH-1].mt) return;
    int i = (*n<PRUNE_BATCH) ? (*n)++ : PRUNE_BATCH-1;
    for (; i>0 && c[i-1].mt>mt; i--) c[i]=c[i-1];
    c[i].mt=mt; snprintf(c[i].path,sizeof c[i].path,"%s",path);
}

/* recursively collect the PRUNE_BATCH oldest regular files under base (by
 * mtime), and accumulate the total size of every regular file seen into
 * *bytes. lstat (not stat) so a symlink is never followed out of the records
 * tree, and depth-bounded like timelapse.c's prune_old (L8).
 *
 * The total is carried out of this walk rather than measured by a second one:
 * the reachability check in prune_free() needs the tree's size, and every
 * entry is already being lstat'd here. A separate sizing walk doubled the
 * opendir/readdir/lstat cost of every segment rotation in the steady state
 * where the card sits at min_free_mb and each rotation prunes. */
static void collect_oldest(const char *base, prune_cand *c, int *n, int depth,
                           long long *bytes)
{
    if (depth>8) return;
    DIR *d=opendir(base); if(!d) return;
    struct dirent *e;
    int entries=0;
    while ((e=readdir(d))){
        if (!strcmp(e->d_name,".")||!strcmp(e->d_name,"..")) continue;
        entries++;
        char p[336]; snprintf(p,sizeof p,"%s/%s",base,e->d_name);
        struct stat s; if (lstat(p,&s)!=0) continue;
        if (S_ISDIR(s.st_mode))       collect_oldest(p,c,n,depth+1,bytes);
        else if (S_ISREG(s.st_mode)){ cand_add(c,n,p,s.st_mtime); *bytes+=s.st_size; }
    }
    closedir(d);
    /* pruned hour/day dirs would pile up (24 a day) and slow every walk;
     * runs on rec_thread before seg_open's mkdir, so no live dir is empty */
    if (depth>0 && !entries) rmdir(base);
}

#ifdef REC_RING_TEST
void rec_collect_oldest_test(const char *base, int *n, long long *bytes)
{
    static prune_cand c[PRUNE_BATCH];
    *n = 0; *bytes = 0;
    collect_oldest(base, c, n, 0, bytes);
}
#endif

/* a renamed camera (or one sharing the volume) leaves records that no prune
 * under the current hostname can reach; name them so the refusal has a cause */
static void log_other_hosts(const char *dir, const char *host)
{
    DIR *d=opendir(dir); if(!d) return;
    struct dirent *e;
    char list[128]=""; size_t l=0; int n=0;
    while ((e=readdir(d))){
        if (e->d_name[0]=='.' || !strcmp(e->d_name,host)) continue;
        char p[400]; struct stat s;
        snprintf(p,sizeof p,"%s/%s/records",dir,e->d_name);
        if (stat(p,&s)!=0 || !S_ISDIR(s.st_mode)) continue;
        if (l+strlen(e->d_name)+2<sizeof list)
            l+=snprintf(list+l,sizeof list-l,"%s%s",n?", ":"",e->d_name);
        n++;
    }
    closedir(d);
    if (n)
        LOGW(MOD,"%d other host dir(s) with records under %s (%s): not pruned "
                 "from here, delete them by hand if they are stale",
             n,dir,list);
}

/* delete oldest segment files until at least min_free_mb is available.
 * min_free_mb comes from the caller's under-lock record snapshot (F-02), not a
 * lock-free g_rc->record read. Returns 0 if the caller may proceed to record
 * (already had enough free space, or pruning reached the target), -1 if
 * min_free_mb cannot be reached even by deleting every existing recording -
 * the caller must not record rather than empty the archive chasing a target
 * it can never hit. */
static int prune_free(int min_free_mb)
{
    if (min_free_mb<=0) return 0;
    /* record.dir is runtime-mutable via /control: snapshot it under the
     * config string lock (never hold the lock across statfs/unlink) */
    char dir[128];
    config_str_lock();
    snprintf(dir,sizeof dir,"%s",g_rc->record.dir);
    config_str_unlock();
    if (ms_path_unsafe(dir,NULL)) return -1;   /* never prune outside the tree (L10) */

    long long fm=ms_free_mb(dir);
    if (fm<0) return 0;              /* statvfs failed; behave as before (no-op) */
    if (fm>=min_free_mb) return 0;   /* already satisfied, nothing to prune */

    /* An unreachable target refuses every call, and seg_open() is called
     * once per incoming packet while nothing is open - measured ~31/s on a
     * stuck camera. Each refusal otherwise re-walks the whole records tree
     * (collect_oldest) just to re-derive the same "still unreachable"
     * answer. Back off after a refusal instead: skip straight to refusing,
     * no walk, until the backoff expires - a single statvfs call (already
     * done above) is all a retry costs while stuck. Free space appearing
     * some other way (manual deletion, a config fix) is still noticed no
     * later than the backoff window, and the already-satisfied fast path
     * above is never gated by this at all. */
    static int64_t refused_until_us;
    if (ms_now_us() < refused_until_us) return -1;

    char base[200]; char host[64];
    ms_hostname(host,sizeof host);           /* F4 handling lives in ms_hostname */
    snprintf(base,sizeof base,"%s/%s/records",dir,host);

    static int warned;

    /* ~11 KB kept off the record thread's stack: only rec_thread ever reaches
     * prune_free (via seg_open), so a function-local static needs no locking -
     * same reasoning as seg_write's persistent fragment buffer. */
    static prune_cand cand[PRUNE_BATCH];
    for (int walk=0; walk<32; walk++){
        fm=ms_free_mb(dir);
        if (fm<0 || fm>=min_free_mb) return 0;
        int n=0; long long tree_bytes=0;
        collect_oldest(base,cand,&n,0,&tree_bytes);

        /* Reachability check BEFORE deleting anything: if freeing every byte
         * of every existing recording still would not reach min_free_mb, no
         * amount of pruning gets there - the old code kept deleting anyway,
         * one PRUNE_BATCH walk at a time, until the archive was empty and it
         * STILL hadn't reached an unreachable target. Refuse instead, once per
         * bad-value edge so it does not spam every segment rotation.
         * First walk only: later walks have already deleted files, so their
         * (smaller) tree total would refuse mid-prune. */
        if (walk==0){
            long long max_recoverable = fm + tree_bytes/(1024*1024);
            if (max_recoverable < min_free_mb){
                if (!warned){
                    LOGW(MOD,"record.min_free_mb=%d unreachable (%lldMB free, "
                             "%lldMB max) - not recording",
                         min_free_mb,fm,max_recoverable);
                    log_other_hosts(dir,host);
                    warned=1;
                }
                /* Surface the refusal the same way a write failure would
                 * (write_errors/last_error in record_get_status()) - otherwise a
                 * client that just asked for record.active=1 sees the request
                 * accepted, "recording" never turns true, and nothing explains why. */
                pthread_mutex_lock(&g_lock);
                g_werrs++;
                g_werr_us = ms_now_us();
                snprintf(g_werr,sizeof g_werr,"min_free_mb=%d unreachable (max %lldMB)",
                         min_free_mb,max_recoverable);
                pthread_mutex_unlock(&g_lock);
                refused_until_us = g_werr_us + 5*1000000;   /* see the backoff comment above */
                return -1;
            }
            warned=0;
        }

        if (!n) return 0;                    /* nothing left to prune */
        for (int i=0;i<n;i++){
            if (unlink(cand[i].path)!=0){
                if (errno==ENOENT) continue;
                /* read-only remount / I/O error: without the backoff the
                 * open retry walks the whole tree twice a second */
                int err=errno;
                static int64_t unlink_logged_us;
                if (!unlink_logged_us || ms_now_us()-unlink_logged_us>60*1000000LL){
                    LOGE(MOD,"prune: unlink %s: %s - not recording",cand[i].path,strerror(err));
                    unlink_logged_us=ms_now_us();
                }
                note_werr("prune unlink",err);
                refused_until_us=ms_now_us()+5*1000000;
                return -1;
            }
            LOGI(MOD,"pruned %s (free %lld MB < %d)",cand[i].path,fm,min_free_mb);
            fm=ms_free_mb(dir);
            if (fm<0 || fm>=min_free_mb) return 0;
        }
    }
    return 0;
}

/* ---- segment writer ---- */

static FILE     *w_fp;
static fmp4_mux  w_mux;
static int       w_got_key;
static int64_t   w_start_us;
static int       w_chn;
static int64_t   w_sync_us;    /* last fflush+fsync (M7 periodic durability) */
static off_t     w_sub_off;    /* bytes handed to writeback at the last sync tick */
static off_t     w_adv_off;    /* bytes already dropped from the page cache */
static char      w_path[512];
static int       w_vfrags;     /* video fragments written into this segment */
static int64_t   w_err_until_us; /* no new segment before this after a write error */

/* how often the open segment is flushed+fsync'd to media; without this a
 * power cut loses up to segment_s of recording from the page cache (M7) */
#ifndef REC_SYNC_US
#define REC_SYNC_US (5*1000000LL)
#endif

/* AV-02: how long rec_thread waits before retrying seg_open() after a FAILED
 * open. Without it the retry runs once per incoming packet - measured ~31/s on
 * a stuck camera (see the prune_free() comment above) - and every attempt is a
 * full statvfs + two config-string round trips + time()/localtime_r()/
 * gethostname() + one mkdir() per path component + open(O_CREAT|O_EXCL), i.e.
 * ~350-430 syscalls/s, plus an unrate-limited LOGE to the central log
 * collector, for the whole duration of an SD-removed / read-only / ENOSPC
 * condition. This costs nothing behaviourally: ring_clear() runs only after a
 * SUCCESSFUL open, so the pre-roll survives the delay exactly as intended, and
 * the only visible effect is that recording resumes up to one backoff later
 * after a transient failure - the window that currently burns 31 futile
 * attempts per second. */
#ifndef REC_OPEN_RETRY_US
#define REC_OPEN_RETRY_US (500*1000LL)
#endif

static void seg_close(void);   /* fwd: seg_write closes on a write error */
static void seg_fail(void);
#ifndef REC_WERR_RETRY_US
#define REC_WERR_RETRY_US (5*1000000LL)
#endif

static void status_set(int rec, long long bytes, const char *file)
{
    pthread_mutex_lock(&g_lock);
    g_recording=rec; g_curbytes=bytes;
    snprintf(g_curfile,sizeof g_curfile,"%.*s",(int)sizeof(g_curfile)-1,file?file:"");
    pthread_mutex_unlock(&g_lock);
}

static int seg_open(int chn, const ms_record_cfg *rc)
{
    /* AV-02: readiness test BEFORE any filesystem work. fmp4_init_segment()
     * rejects has_video && !vp_ready outright (mp4/fmp4.c), and this function
     * always sets has_video, so a cold start / encoder restart / live channel
     * switch fails EVERY attempt until a keyframe has carried a parameter set
     * through the hub - roughly one GOP. Testing it down at the mux step meant
     * each of those attempts did a real prune_free() + mkdirs() +
     * open(O_CREAT|O_EXCL) + fdopen() + malloc() + fclose() + unlink() on the
     * card: two SD metadata transactions per incoming packet for a condition
     * that is not even an error. record_clip() has always tested this first
     * (see its open site below); seg_open() now matches. */
    vparam vp;
    if (!(hub_get_vparam(chn,&vp) && vparam_ready(&vp))) return -1;
    if (prune_free(rc->min_free_mb)!=0) return -1;   /* target unreachable; see prune_free() */
    /* record.dir/name are runtime-mutable via /control: snapshot them under
     * the config string lock before strftime/path building */
    char dir[128], name[96];
    config_str_lock();
    snprintf(dir,sizeof dir,"%s",g_rc->record.dir);
    snprintf(name,sizeof name,"%s",g_rc->record.name);
    config_str_unlock();
    if (ms_path_unsafe(dir,name)){
        LOGE(MOD,"unsafe record.dir/name ('..' or absolute name), not recording");
        return -1;
    }
    static int rootfs_warned;
    if (ms_dir_on_rootfs(dir)){
        if (!rootfs_warned++){
            LOGE(MOD,"record.dir %s is on the root filesystem (card not mounted?) "
                     "- not recording", dir);
            note_werr("record.dir on rootfs", EROFS);
        }
        return -1;
    }
    rootfs_warned=0;
    /* O_EXCL, not fopen("wb"): the segment name is only as unique as the
     * strftime pattern's own granularity (default: one second). A stop/start
     * inside the same window - motion re-triggering right after post_roll
     * expiry is the realistic one - or a backwards clock step onto an
     * already-recorded timestamp would otherwise silently truncate a COMPLETE
     * earlier segment. Failing instead would be wrong too: a clock step back
     * over an hour of existing files would stall recording for that whole
     * hour (the caller just retries seg_open on the next packet). So uniquify
     * with a -N suffix - nothing already on the card is ever destroyed, and
     * the retry path isn't entered at all. Same rigor as the rest of this
     * function: every failure path below unlinks `path`, which now always
     * names the file actually opened. */
    char stem[400], path[512];
    ms_media_path(stem,sizeof stem,dir,"records",name,"");
    snprintf(path,sizeof path,"%s.mp4",stem);
    ms_mkdirs(path);
    /* O_CLOEXEC: see ms_fopen_wb() */
    int fd=open(path,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0644);
    for (int i=1; fd<0 && errno==EEXIST && i<1000; i++){
        snprintf(path,sizeof path,"%s-%d.mp4",stem,i);
        fd=open(path,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0644);
        if (fd>=0) LOGW(MOD,"segment name collision, wrote %s instead",path);
    }
    if (fd<0){
        /* retried on every packet: log a new errno at once, a repeat once a minute */
        static int last_e; static time_t last_t;
        int e=errno; time_t now=time(NULL);
        if (e!=last_e || now-last_t>=60){
            LOGE(MOD,"open %s: %s",path,strerror(e));
            last_e=e; last_t=now;
        }
        return -1;
    }
    w_fp=fdopen(fd,"wb");
    if (!w_fp){
        LOGE(MOD,"fdopen %s: %s",path,strerror(errno));
        close(fd); unlink(path);         /* don't leave an empty stub (L6) */
        return -1;
    }

    fmp4_init(&w_mux);
    w_mux.has_video=1;
    /* codec/geometry/fps are restart-only: mux the segment as the RUNNING
     * encoder actually produces it (boot snapshot), not a live-edited g_cfg -
     * a mismatch yields a container that misdescribes its own samples. config.h */
    w_mux.vcodec=g_cfg_boot.video[chn].codec;
    /* ACTUAL running dims (hub_get_video_params reflects any T23 SW-rotate /
     * T31 FS-rotate safe-envelope refusal - see hub.h); fall back to the raw
     * boot-config computation only if the HAL hasn't populated the hub yet
     * (shouldn't happen here in practice - recording starts well after HAL
     * start - but zero/garbage dims would corrupt the mp4 track anyway). */
    int ew, eh;
    if (!hub_get_video_params(chn, NULL, &ew, &eh, NULL))
        ms_vstream_eff_dims(&g_cfg_boot.video[chn], &ew, &eh);
    w_mux.width =ew;
    w_mux.height=eh;
    w_mux.fps   =g_cfg_boot.video[chn].fps;
    w_mux.vp=vp; w_mux.vp_ready=1;          /* verified at entry (AV-02) */
    int ac=MS_AC_NONE,asr=0,ach=0;
    if (rc->audio && hub_get_audio(&ac,&asr,&ach) && ac==MS_AC_AAC){
        w_mux.has_audio=1; w_mux.a_timescale=asr; w_mux.a_channels=ach;
        aac_asc(asr,ach,w_mux.asc);
    }
    ms_buf seg;
    if (ms_buf_init(&seg,4096)){ fclose(w_fp); w_fp=NULL; unlink(path); return -1; }
    /* only OOM mid-build reaches here now - the not-warmed-up-yet case (no
     * vparam from a keyframe through the hub, e.g. right at cold start or a
     * live channel switch) is caught at entry before any filesystem work
     * (AV-02). Writing anyway would produce a moov-less segment
     * file that no player can open - bail and let the writer loop above
     * retry seg_open() on the next packet instead. */
    if (fmp4_init_segment(&w_mux,&seg)!=0){
        ms_buf_free(&seg); fclose(w_fp); w_fp=NULL;
        unlink(path);
        return -1;
    }
    size_t n=seg.len?fwrite(seg.data,1,seg.len,w_fp):0;
    if (seg.len && n!=seg.len){
        LOGE(MOD,"write %s: %s",path,strerror(errno));
        ms_buf_free(&seg); fclose(w_fp); w_fp=NULL;
        unlink(path);                    /* don't leave a moov-less stub (L6) */
        return -1;
    }
    ms_buf_free(&seg);
    w_got_key=0; w_start_us=ms_now_us(); w_chn=chn; w_sync_us=w_start_us;
    w_sub_off=0; w_adv_off=0;
    w_vfrags=0;
    snprintf(w_path,sizeof w_path,"%s",path);
    status_set(1,(long long)n,path);
    ms_presync_note(path);
    LOGI(MOD,"recording -> %s",path);
    return 0;
}

/* AV-04: writev() that resumes across partial writes - the regular-file
 * analogue of net_sendmsg_all() (net.c), and the same loop. A writev to a
 * regular file normally completes in one call, but EINTR or a filesystem
 * running out of room mid-write can stop it short, and a torn fragment
 * corrupts every fragment after it in the segment. Consumes the accepted
 * bytes off the FRONT of the array, so `iov` is modified - fine here, the
 * caller refills it per packet. Returns the byte count written, or -1 with
 * errno set. Loop bound is the byte total, not niov, for the same reason
 * net_sendmsg_all uses it: it terminates regardless of what the array holds. */
static long writev_all(int fd, struct iovec *iov, int niov)
{
    size_t total = 0;
    for (int i = 0; i < niov; i++) total += iov[i].iov_len;
    size_t done = 0;
    while (done < total){
        ssize_t n = writev(fd, iov, niov);
        if (n <= 0){
            if (n < 0 && errno == EINTR) continue;
            if (n == 0) errno = EIO;      /* no progress and no error: bail */
            return -1;
        }
        done += (size_t)n;
        size_t left = (size_t)n;
        while (left > 0 && niov > 0){
            if (left >= iov->iov_len){ left -= iov->iov_len; iov++; niov--; }
            else { iov->iov_base = (uint8_t*)iov->iov_base + left;
                   iov->iov_len -= left; left = 0; }
        }
    }
    return (long)total;
}

static void seg_write(ms_pkt *p)
{
    if (!w_fp) return;
    /* persistent per-recorder fragment buffer (M1): reset to len=0/err=0
     * each packet instead of ms_buf_init()/ms_buf_free() per packet. Only
     * rec_thread ever calls seg_write, so a function-local static is safe
     * without locking; it grows once to the steady-state fragment size via
     * ms_buf_reserve and is then reused for the life of the process. */
    static ms_buf frag;
    /* ~650 B of the record thread's 128 KB stack, refilled from scratch every
     * packet (see fmp4.h) - stack rather than another static because it is
     * write-before-read and small, the same call-local placement stream_mp4()
     * uses. */
    fmp4_frag_iov fi;
    /* AV-04: with the gather-write below the steady state is a ~120 B
     * moof + mdat header plus the odd small audio fragment, so hand back
     * anything a >FMP4_NAL_IDX-NAL overflow AU forced us to grow to. The old
     * 256 KB soft cap was set against fragments that ROUTINELY exceeded it -
     * util.c:69 says so outright - so ms_buf_reset's shrink run never
     * completed and the buffer sat at the high-water IDR size (~128 KB at
     * fleet settings, 512 KB at 4-6 Mbps) for the life of the process. Same
     * constant and same reasoning as mp4/httpd.c's Z1 conversion. */
    ms_buf_reset(&frag, 4096);
    fi.niov = 0;                     /* stale iovecs must never outlive their AU */
    int frag_ok=1;
    if (p->media==MS_MEDIA_VIDEO){
        if (!w_got_key){ if (!p->keyframe){ return; } w_got_key=1; }
        /* AV-04: iovec form - moof + the mdat header are built into frag, the
         * access unit itself is written straight out of the packet. The
         * iovecs alias p->data, so the write below must happen before the
         * caller's pkt_unref(); both callers (rec_thread, flush_ring) hold
         * their reference across the whole seg_write call. An AU with more
         * than FMP4_NAL_IDX NALs is muxed contiguously into frag and handed
         * back as one iovec, so there is still only one write path. */
        frag_ok = fmp4_video_fragment_iov(&w_mux,p->data,p->len,p->keyframe,
                                          p->pts_us,&frag,&fi)==0;
    } else if (p->media==MS_MEDIA_AUDIO && w_mux.has_audio && w_got_key){
        /* audio keeps the contiguous path: an AAC fragment is a few hundred
         * bytes, so there is no copy worth avoiding and no buffer worth not
         * growing (mp4/httpd.c makes the same split). */
        frag_ok = fmp4_audio_fragment(&w_mux,p->data,p->len,p->pts_us,&frag)==0;
    }
    /* a failed fragment (OOM mid-build) can hold partial, non-box-tree bytes
     * - writing those to the file would corrupt the rest of this segment,
     * same reasoning as the /stream.mp4 path in mp4/httpd.c. Drop just this
     * packet instead; the next successful fragment keeps the file going. */
    if (!frag_ok){
        LOGW(MOD,"dropped a corrupt %s fragment while recording (OOM?)",
             p->media==MS_MEDIA_VIDEO?"video":"audio");
        return;
    }
    size_t wrote=0;
    if (fi.niov){
        /* stdio and the raw fd share one file offset, so anything still in
         * libc's buffer (the init segment from seg_open, any buffered audio
         * fragment) MUST be drained before writing around it or the fragments
         * land out of order. On a video-only recording the buffer is empty and
         * fflush issues no syscall at all; with audio it issues the write
         * stdio would have issued at the next large fwrite anyway, so the
         * syscall count is a wash. Its error is handled exactly like a short
         * write, same as the periodic-durability fflush below. */
        int werr = fflush(w_fp)!=0 ? errno : 0;
        if (!werr){
            long wn = writev_all(fileno(w_fp), fi.iov, fi.niov);
            if (wn < 0) werr = errno; else { wrote = (size_t)wn; w_vfrags++; }
        }
        if (werr){
            /* SD yanked / disk full: stop the segment so status stops claiming
             * 'recording'. The writer loop reopens (which then fails -> backs
             * off and retries) instead of silently looking healthy. */
            LOGE(MOD,"segment write failed (%s), closing",strerror(werr));
            note_werr("write", werr);
            seg_fail(); return;
        }
    } else if (frag.len){
        wrote = frag.len;
        size_t wn=fwrite(frag.data,1,frag.len,w_fp);
        if (wn!=frag.len){
            int e=errno;   /* before LOGE, which may clobber errno */
            LOGE(MOD,"segment write failed (%s), closing",strerror(e));
            note_werr("write", e);
            seg_fail(); return;
        }
    }
    if (wrote){
        pthread_mutex_lock(&g_lock); g_curbytes+=wrote; pthread_mutex_unlock(&g_lock);
        /* periodic durability (M7) without stalling the record thread (M-3):
         * fflush hands libc's buffer to the kernel (a real short-write error
         * still surfaces here and closes the segment), then kick ASYNC writeback
         * with sync_file_range() instead of a blocking fsync() - a slow SD card
         * can no longer park this thread for seconds and drop frames. The
         * durable fsync happens at seg_close(). */
        int64_t now=ms_now_us();
        if (now - w_sync_us >= REC_SYNC_US){
            if (fflush(w_fp)!=0){
                int e=errno;
                LOGE(MOD,"segment flush failed (%s), closing",strerror(e));
                note_werr("flush", e);
                seg_fail(); return;
            }
            int fd=fileno(w_fp);
            /* drop what the PREVIOUS tick submitted: append-only data nobody
             * reads back would otherwise fill the page cache of a 64 MB board.
             * Pages still under writeback are skipped by the kernel anyway. */
            if (w_sub_off > w_adv_off){
                posix_fadvise(fd, w_adv_off, w_sub_off - w_adv_off,
                              POSIX_FADV_DONTNEED);
                w_adv_off = w_sub_off;
            }
            sync_file_range(fd, 0, 0, SYNC_FILE_RANGE_WRITE);
            off_t cur = lseek(fd, 0, SEEK_CUR);
            if (cur > 0) w_sub_off = cur;
            w_sync_us=now;
        }
    }
}

static void seg_close(void)
{
    if (!w_fp) return;
    FILE *fp=w_fp; w_fp=NULL;
    /* fclose/fsync results matter (M7): buffered data is only handed to the
     * kernel at fclose, and only reaches media after fsync - ignoring both
     * silently truncated the tail of the segment on error/power cut. */
    int err=0;
    if (fflush(fp)!=0) err=errno;
    else if (fsync(fileno(fp))!=0) err=errno;
    else posix_fadvise(fileno(fp), 0, 0, POSIX_FADV_DONTNEED);   /* all durable */
    if (fclose(fp)!=0 && !err) err=errno;
    if (err){
        LOGE(MOD,"segment close/sync failed: %s (tail may be truncated)",strerror(err));
        note_werr("close/sync", err);
    }
    LOGI(MOD,"segment closed (%lld bytes)",g_curbytes);
    status_set(0,0,"");
}

/* write error (#9): a segment without a video fragment is dropped, and the
 * writer waits before the next open - on a full card the open succeeds and
 * the first write fails, which left one empty .mp4 per GOP */
static void seg_fail(void)
{
    int empty = !w_vfrags;
    seg_close();
    if (empty && unlink(w_path)==0) LOGW(MOD,"removed empty segment %s",w_path);
    w_err_until_us = ms_now_us() + REC_WERR_RETRY_US;
}

/* Write the buffered pre-roll, starting at the OLDEST keyframe still in the
 * ring - a decodable start as far back as pre_roll_s allows. Scanning newest
 * first instead would pick the most recent keyframe and cap every pre-roll at
 * roughly one GOP no matter what pre_roll_s says, which is not what the ring
 * is trimmed to hold (ring_push) nor what the cap warning in rec_thread
 * measures. Returns 0 when the ring held no keyframe (a live start). */
static int flush_ring(void)
{
    int start=-1;
    for (int i=0;i<r_count;i++){
        ms_pkt *p=r_buf[(r_head+i)%RING_CAP];
        if (p->media==MS_MEDIA_VIDEO && p->keyframe){ start=i; break; }
    }
    if (start<0) return 0;
    for (int i=start;i<r_count;i++) seg_write(r_buf[(r_head+i)%RING_CAP]);
    return 1;
}

/* ---- decision ---- */

/* rc is the caller's per-pass under-lock record snapshot (F-02). */
static int motion_recent(const ms_record_cfg *rc)
{
#ifdef USE_CONTROL
    ms_motion_status st; motion_get_status(&st);
    if (!st.available || !st.enabled) return 0;
    return st.last_ms>=0 && st.last_ms < (long long)rc->post_roll_s*1000;
#else
    (void)rc;
    return 0;
#endif
}

static int want_run(const ms_record_cfg *rc)
{
    int man; pthread_mutex_lock(&g_lock); man=g_manual; pthread_mutex_unlock(&g_lock);
    if (man==1) return 1;
    if (man==0) return 0;
    return rc->enabled;
}
static int want_write(const ms_record_cfg *rc)
{
    int man; pthread_mutex_lock(&g_lock); man=g_manual; pthread_mutex_unlock(&g_lock);
    if (man==0) return 0;
    if (man==1) return 1;
    if (!rc->enabled) return 0;
    if (rc->mode==0) return 1;                     /* continuous */
    return motion_recent(rc);                       /* motion */
}

/* ---- thread ---- */

static void *rec_thread(void *arg)
{
    (void)arg;
    fanqueue q; int subscribed=0, sub_audio=0, sub_chn=-1;
    /* drop recovery (mirrors mp4/httpd.c's adaptive drop): after an eviction
     * every queued packet up to the next keyframe belongs to a headless GOP,
     * so freeze the segment rather than write frames whose references are not
     * in the file. Cleared on the first keyframe popped afterwards. */
    int regate=0, drop_warned=0;
    /* AV-02: earliest time a failed seg_open() may be retried. Independent of
     * (and composing with) prune_free()'s own refused_until_us backoff: that
     * one gates just the unreachable-min_free_mb refusal from inside
     * seg_open(), this one gates the whole call after ANY failure, so
     * whichever deadline is later is the one that actually delays the retry. */
    int64_t open_retry_us=0, free_next_us=0;

    while (!ms_stopgate_stopped(&g_gate)){
        free_mb_refresh(&free_next_us);
        ms_presync_check();
        /* read the live config every pass so channel / mode / pre-roll changes
         * from /control take effect WITHOUT a daemon restart (the thread used to
         * freeze these at start, so picking "Substream" or switching mode in the
         * WebUI silently kept the boot-time values).
         * F-02: snapshot the whole record section ONCE per pass under the config
         * string lock (the daynight.c pattern) and work from the local copy, so
         * the /control writer never races these int/enum reads (the strings are
         * still re-snapshotted at their own point of use in seg_open/prune_free).
         * The lock is held only for the struct copy, never across HAL/IO. */
        ms_record_cfg rc;
        config_str_lock();
        rc = g_rc->record;
        config_str_unlock();
        int chn=rc.channel; if (chn<0||chn>=MS_MAX_VSTREAM) chn=0;
        int motion_mode=(rc.mode==1);
        int64_t pre_us=(int64_t)rc.pre_roll_s*1000000;

        /* config.c clamps record.pre_roll_s to 0..60s, but the pre-roll ring is
         * hard-capped at RING_CAP packets AND RING_MAX_BYTES bytes (a deliberate
         * embedded memory budget, NOT resized here). At a real encode bitrate
         * the byte cap is the binding limit - e.g. ~11s at 3 Mbit/s - so a large
         * configured pre_roll_s silently under-delivers. Warn once (per process)
         * when the configured value cannot actually be held at THIS stream's
         * bitrate/fps, so an operator gets a clear signal instead of silent
         * truncation. Derivation: byte cap seconds = RING_MAX_BYTES*8 / bitrate;
         * packet cap seconds = RING_CAP / fps; the ring holds the smaller. */
        if (motion_mode && rc.pre_roll_s>0){
            static int preroll_warned;
            if (!preroll_warned){
                /* bitrate/fps are restart-only (VID_REST): read the boot snapshot
                 * so the warning reflects what the encoder actually produces. */
                int kbps=g_cfg_boot.video[chn].bitrate_kbps, fps=g_cfg_boot.video[chn].fps;
                double cap_s=1e9;                       /* unknown bitrate -> no cap */
                if (kbps>0) cap_s=(double)RING_MAX_BYTES*8.0/((double)kbps*1000.0);
                if (fps>0){ double ps=(double)RING_CAP/(double)fps; if (ps<cap_s) cap_s=ps; }
                if ((double)rc.pre_roll_s > cap_s+0.5){
                    preroll_warned=1;
                    LOGW(MOD,"record.pre_roll_s=%d not held: ~%.0fs max for "
                             "ch%d (%d kbps, %d fps, %d pkts/%d MB)",
                         rc.pre_roll_s, cap_s, chn, kbps, fps,
                         RING_CAP, RING_MAX_BYTES/(1024*1024));
                }
            }
        }

        if (!want_run(&rc)){
            if (w_fp) seg_close();
            if (subscribed){
                hub_unsubscribe(sub_chn,&q); if (sub_audio) hub_unsubscribe(HUB_AUDIO_SRC,&q);
                fanqueue_free(&q); subscribed=0; sub_audio=0; sub_chn=-1;
            }
            ring_clear(); regate=0;
            /* P-02: idle (recording disabled) - one stop-aware wait instead
             * of a 300 ms poll. 1 s poll cadence (was ~3.3 wakeups/s) only
             * bounds how fast a /control ENABLE (or manual trigger) is noticed
             * from the fully-idle state, which has no pre-roll to lose anyway;
             * shutdown is still immediate (stop wakes the wait at once). */
            if (ms_stopgate_wait(&g_gate, 1000)) break;
            continue;
        }
        /* channel switched live -> drop the old subscription, re-open below */
        if (subscribed && chn!=sub_chn){
            if (w_fp) seg_close();
            hub_unsubscribe(sub_chn,&q); if (sub_audio) hub_unsubscribe(HUB_AUDIO_SRC,&q);
            fanqueue_free(&q); subscribed=0; sub_audio=0; sub_chn=-1;
            ring_clear(); regate=0;
        }
        if (!subscribed){
            if (fanqueue_init(&q,REC_QCAP)){ if (ms_stopgate_wait(&g_gate,300)) break; continue; }
            hub_count_drops(&q,chn,HUB_DROP_REC);
            if (hub_subscribe(chn,&q)!=0){ fanqueue_free(&q); if (ms_stopgate_wait(&g_gate,500)) break; continue; }
            int ac=MS_AC_NONE,asr=0,ach=0;
            int have_a = hub_get_audio(&ac,&asr,&ach);
            if (rc.audio && have_a && ac==MS_AC_AAC)
                sub_audio = (hub_subscribe(HUB_AUDIO_SRC,&q)==0);
            else if (rc.audio){
                /* B5: the fMP4 muxer only carries AAC. With G.711 or audio off
                 * (USE_FAAC=0 falls back to G.711) recordings come out video-
                 * only - say so once instead of silently dropping the track. */
                static int aac_warned;
                if (!aac_warned){
                    aac_warned=1;
                    LOGW(MOD,"record.audio=1 but audio codec is %s - recordings "
                             "are video-only; AAC (build with USE_FAAC=1) required",
                         ac==MS_AC_PCMU?"g711u":ac==MS_AC_PCMA?"g711a":
                         have_a?"unknown":"none/disabled");
                }
            }
            hub_request_idr(chn); subscribed=1; sub_chn=chn; drop_warned=0;
        }

        /* record.audio is re-read live like channel/mode/pre_roll above:
         * seg_open() already re-reads it per segment and declares (or omits)
         * the AAC track accordingly, but the audio hub subscription was only
         * decided once in the !subscribed block. A live 0->1 toggle therefore
         * left new segments declaring an AAC track that received no samples
         * (broken/empty audio track); a 1->0 toggle leaked the subscription.
         * Reconcile the subscription with the live flag every pass so both
         * transitions take effect without a re-subscribe. The sub_audio guard
         * makes repeated toggling idempotent (no double-subscribe / no leak);
         * the AAC gate matches seg_open() so a declared track is always the
         * one we are actually subscribed to. */
        if (subscribed){
            int want_audio = rc.audio;
            if (want_audio && !sub_audio){
                int ac=MS_AC_NONE,asr=0,ach=0;
                if (hub_get_audio(&ac,&asr,&ach) && ac==MS_AC_AAC)
                    sub_audio = (hub_subscribe(HUB_AUDIO_SRC,&q)==0);
            } else if (!want_audio && sub_audio){
                hub_unsubscribe(HUB_AUDIO_SRC,&q); sub_audio=0;
            }
        }

        /* P-03 (as rtsp.c/httpd.c): one lock cycle for the pop and both
         * overflow flags. It also stops a keyframe drop from leaving
         * dropped_any set for the NEXT pop to count a second time. */
        fq_status qs;
        ms_pkt *p=fanqueue_pop_ex(&q,200,&qs);
        int writing=want_write(&rc);
        if (!p){ if (w_fp && !writing) seg_close(); continue; }
        /* a dropped keyframe corrupts the GOP outright; a dropped P-frame is
         * silent but breaks it just the same for anyone decoding this
         * recording later. Freeze until the next keyframe and ask the encoder
         * for one - rate-limited across ALL consumers of this stream, since a
         * forced IDR hits the one shared encoder (hub.h). */
        if (qs.dropped_any) {
            if (!drop_warned++)
                LOGW(MOD,"chn=%d: record queue overflowed, dropping frames "
                         "(storage/consumer too slow) - details at DEBUG",chn);
            /* only a VIDEO eviction breaks the GOP. An evicted audio packet
             * costs a few ms of sound; freezing on it would throw away a whole
             * GOP of perfectly decodable video for nothing. */
            if (qs.dropped_video) {
                LOGD(MOD,"chn=%d: overflow dropped %s - re-gating on the next "
                         "keyframe, IDR re-requested",
                     chn, qs.dropped_key?"a keyframe":"P-frame(s)");
                regate = 1;
                hub_request_idr_recovery(chn);
                /* whatever pre-roll is buffered now has a hole in it, and
                 * flush_ring() would write straight across it */
                if (!writing) ring_clear();
            } else {
                LOGD(MOD,"chn=%d: overflow dropped audio only - video kept",chn);
            }
        }

        /* stopping writing still closes the segment on this packet, exactly as
         * the else-branch below used to - the freeze must not keep a segment
         * open (and "recording") after want_write went false */
        if (!writing && w_fp) seg_close();
        if (regate){
            if (p->media==MS_MEDIA_VIDEO && p->keyframe) regate = 0;
            else {
                /* keep asking while frozen: drops stop as soon as we are no
                 * longer writing, so nothing else would re-arm the request
                 * (mp4/httpd.c's freeze path does the same) */
                if (p->media==MS_MEDIA_VIDEO) hub_request_idr_recovery(chn);
                pkt_unref(p); continue;
            }
        }

        if (writing){
            if (!w_fp && ms_now_us() >= open_retry_us && ms_now_us() >= w_err_until_us){
                /* only drop the pre-roll once recording actually started; a
                 * transient seg_open failure keeps the ring for the retry */
                if (seg_open(chn,&rc)==0){
                    /* a live start waits for the next keyframe - ask for it
                     * instead of losing up to a GOP of the event */
                    if (motion_mode && !flush_ring()) hub_request_idr(chn);
                    ring_clear();
                    open_retry_us=0;
                } else open_retry_us = ms_now_us() + REC_OPEN_RETRY_US;  /* AV-02 */
            }
            if (w_fp){
                /* rotate at a keyframe once the segment is long enough */
                if (rc.segment_s>0 && p->media==MS_MEDIA_VIDEO && p->keyframe &&
                    ms_now_us()-w_start_us >= (int64_t)rc.segment_s*1000000){
                    seg_close();
                    if (seg_open(chn,&rc)!=0){
                        open_retry_us = ms_now_us() + REC_OPEN_RETRY_US;  /* AV-02 */
                        pkt_unref(p); continue;
                    }
                }
                seg_write(p);
            } else if (motion_mode) {
                /* open keeps failing (card missing/read-only): keep the ring
                 * rolling, or a much later successful open spliced minutes-old
                 * pre-roll straight onto live frames */
                ring_push(p,pre_us);
            }
        } else {
            if (motion_mode) ring_push(p,pre_us);   /* buffer for pre-roll */
        }
        pkt_unref(p);
    }

    if (w_fp) seg_close();
    if (subscribed){
        hub_unsubscribe(sub_chn,&q); if (sub_audio) hub_unsubscribe(HUB_AUDIO_SRC,&q);
        fanqueue_free(&q);
    }
    ring_clear();
    return NULL;
}

/* ---- public ---- */

void record_start(const ms_config *cfg)
{
    if (g_started) return;
    g_rc=cfg; ms_stopgate_init(&g_gate); g_started=1;
    if (ms_thread_create(&g_thr,MS_STACK_STREAM,rec_thread,NULL)!=0){ g_started=0; ms_stopgate_stop(&g_gate); LOGE(MOD,"thread"); return; }
    LOGI(MOD,"recorder ready (mode=%s dir=%s)",
         cfg->record.mode==1?"motion":"continuous", cfg->record.dir);
}

void record_stop(void)
{
    if (!g_started) return;
    ms_stopgate_stop(&g_gate); pthread_join(g_thr,NULL); g_started=0;
}

#ifdef USE_CONTROL
void record_get_status(ms_record_status *st)
{
    if (!st) return;
    memset(st,0,sizeof *st);
    st->available=1;
    if (g_rc){
        /* F-02/F-03: the enabled/channel/mode ints are runtime-mutable via
         * /control - snapshot them under the config string lock. */
        config_str_lock();
        st->enabled=g_rc->record.enabled;
        st->channel=g_rc->record.channel;
        st->mode=g_rc->record.mode;
        config_str_unlock();
    }
    pthread_mutex_lock(&g_lock);
    st->free_mb=g_free_mb;
    st->recording=g_recording; st->bytes=g_curbytes;
    st->manual_off = (g_manual==0);
    snprintf(st->file,sizeof st->file,"%s",g_curfile);
    st->write_errors=g_werrs; st->last_error_us=g_werr_us;
    snprintf(st->last_error,sizeof st->last_error,"%s",g_werr);
    pthread_mutex_unlock(&g_lock);
    if (st->mode==1){
        ms_motion_status mst; motion_get_status(&mst);
        st->motion_gate_available = mst.available;
        st->motion_gate_enabled = mst.enabled;
    }
}

int record_set_active(int on)
{
    pthread_mutex_lock(&g_lock);
    g_manual = on<0 ? -1 : on?1:0;
    pthread_mutex_unlock(&g_lock);
    LOGI(MOD,"manual override -> %s", on<0?"auto":on?"on":"off");
    return 0;
}

/* On-demand clip for send2 (Telegram/motion video). Self-contained: its own hub
 * subscription + fmp4 muxer, independent of the rotating SD recorder above, so
 * it works whether or not record.enabled is set (subscribing wakes the encoder
 * on demand). Captures forward from the next keyframe for `seconds` into a
 * finalized-enough fMP4 (same format the SD segments use). Blocks. Path is
 * restricted to /tmp/ (send2 uses mktemp there) so a /control caller can't
 * overwrite arbitrary files. */
/* Open (O_CREAT) a file below /tmp without following a symlink in ANY path
 * component - O_NOFOLLOW alone covers only the last one, so a planted
 * /tmp/x -> /etc redirected the write. Missing directories are created. On
 * success *dfd holds the parent directory and *leaf the file name within it
 * (for unlinkat); the caller closes *dfd. */
static int clip_open(const char *path, int *dfd, char *leaf, size_t lcap)
{
    int d = open("/tmp", O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    if (d < 0) return -1;
    char buf[256]; snprintf(buf, sizeof buf, "%s", path + 5);
    char *p = buf, *slash;
    while ((slash = strchr(p, '/'))){
        *slash = 0;
        if (*p){
            if (mkdirat(d, p, 0755) != 0 && errno != EEXIST){ close(d); return -1; }
            int nd = openat(d, p, O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
            close(d);
            if (nd < 0) return -1;
            d = nd;
        }
        p = slash + 1;
    }
    if (!*p){ close(d); errno = EISDIR; return -1; }
    /* O_EXCL|O_NOFOLLOW: never clobber an existing file or follow a planted
     * symlink (send2 hands us a fresh mktemp -u name) */
    int fd = openat(d, p, O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC, 0600);
    if (fd < 0){ int e = errno; close(d); errno = e; return -1; }
    snprintf(leaf, lcap, "%s", p);
    *dfd = d;
    return fd;
}

static long long mem_avail_mb(void)
{
    long long avail;
    ms_meminfo_kb(NULL, &avail);
    return avail < 0 ? -1 : avail / 1024;
}

int record_clip(const char *path, int seconds)
{
    /* /tmp/ only AND no ".." component: strncmp alone lets "/tmp/../etc/x"
     * through, which ms_mkdirs()+open() would then overwrite. This used to be
     * strstr(path,"..") - a SUBSTRING test that silently diverged from the
     * component semantics this comment already promised. ms_has_dotdot blocks
     * every traversal the substring test blocked (only a whole ".." component
     * ever walks upward), and now all '..' checks share one meaning. */
    if (!path || strncmp(path,"/tmp/",5)!=0 || ms_has_dotdot(path) || !g_rc) return -1;
    if (seconds<=0) seconds=6;
    if (seconds>30) seconds=30;
    /* F-02: snapshot the live record ints (channel/audio) under the lock; this
     * runs on the /control HTTP thread, racing the /control writer otherwise. */
    int rc_channel, rc_audio;
    config_str_lock();
    rc_channel=g_rc->record.channel;
    rc_audio=g_rc->record.audio;
    config_str_unlock();
    int chn=rc_channel; if (chn<0||chn>=MS_MAX_VSTREAM) chn=0;
    int fit = rec_clip_cap_s(seconds, g_cfg_boot.video[chn].bitrate_kbps,
                             ms_free_mb("/tmp"), mem_avail_mb());
    if (fit < 1) { LOGW(MOD,"clip %s refused: too little RAM for /tmp", path); return -1; }
    if (fit < seconds) {
        LOGW(MOD,"clip %s shortened to %d s (RAM for /tmp)", path, fit);
        seconds = fit;
    }

    /* one clip at a time: capture runs on the /control HTTP thread and pins an
     * encoder + fanqueue + a tmpfs (RAM) file for its whole duration. Without a
     * cap, rapid motion events park every HTTP worker and stack parallel clips
     * in RAM. Extra requests are dropped (return -1). */
    static pthread_mutex_t clip_lock = PTHREAD_MUTEX_INITIALIZER;
    if (pthread_mutex_trylock(&clip_lock)!=0){ LOGW(MOD,"clip busy, skipped %s",path); return -1; }

    fanqueue q; int have_q=0, sub_v=0, sub_audio=0;
    ms_buf frag;  int have_frag=0;
    fmp4_mux mux; FILE *fp=NULL; int rc=-1;
    int cdfd=-1; char leaf[256];
    int ac=MS_AC_NONE,asr=0,ach=0;
    int64_t deadline=0, giveup=ms_now_us()+(int64_t)(seconds+5)*1000000;
    int regate=0;            /* see rec_thread(): no headless GOP in the clip */

    if (fanqueue_init(&q,REC_QCAP)) goto out; have_q=1;
    hub_count_drops(&q,chn,HUB_DROP_REC);
    if (hub_subscribe(chn,&q)!=0) goto out; sub_v=1;
    if (rc_audio && hub_get_audio(&ac,&asr,&ach) && ac==MS_AC_AAC)
        sub_audio=(hub_subscribe(HUB_AUDIO_SRC,&q)==0);
    hub_request_idr(chn);
    if (ms_buf_init(&frag,4096)) goto out; have_frag=1;

    while (!ms_stopgate_stopped(&g_gate)){
        int64_t now=ms_now_us();
        if (!fp && now>=giveup) break;           /* no start point ever arrived */
        fq_status qs;
        ms_pkt *p=fanqueue_pop_ex(&q,200,&qs);
        if (!p){ if (fp && now>=deadline) break; continue; }
        /* see the matching block in rec_thread() above */
        if (qs.dropped_video) { regate=1; hub_request_idr_recovery(chn); }
        if (regate){
            if (p->media==MS_MEDIA_VIDEO && p->keyframe) regate=0;
            else {
                if (p->media==MS_MEDIA_VIDEO) hub_request_idr_recovery(chn);
                pkt_unref(p);
                /* the deadline still binds while frozen: this runs on the
                 * /control HTTP worker and holds clip_lock, so waiting out a
                 * whole GOP past `seconds` blocks the caller for nothing */
                if (fp && now>=deadline) break;
                continue;
            }
        }

        if (!fp){
            /* open on the first keyframe with a ready parameter set */
            if (!(p->media==MS_MEDIA_VIDEO && p->keyframe)){ pkt_unref(p); continue; }
            vparam vp;
            if (!(hub_get_vparam(chn,&vp) && vparam_ready(&vp))){ pkt_unref(p); continue; }
            int fd=clip_open(path,&cdfd,leaf,sizeof leaf);
            if (fd<0){ LOGW(MOD,"clip open %s: %s",path,strerror(errno)); pkt_unref(p); break; }
            fp=fdopen(fd,"wb");
            if (!fp){ close(fd); unlinkat(cdfd,leaf,0); pkt_unref(p); break; }
            fmp4_init(&mux);
            /* restart-only codec/geometry/fps -> boot snapshot (see config.h) */
            mux.has_video=1; mux.vcodec=g_cfg_boot.video[chn].codec;
            /* ACTUAL running dims - see the seg_open() call site above for why
             * hub_get_video_params() takes priority over the raw computation. */
            int ew, eh;
            if (!hub_get_video_params(chn, NULL, &ew, &eh, NULL))
                ms_vstream_eff_dims(&g_cfg_boot.video[chn], &ew, &eh);
            mux.width=ew; mux.height=eh;
            mux.fps=g_cfg_boot.video[chn].fps;
            mux.vp=vp; mux.vp_ready=1;
            if (sub_audio){ mux.has_audio=1; mux.a_timescale=asr; mux.a_channels=ach;
                            aac_asc(asr,ach,mux.asc); }
            frag.len=0; frag.err=0;
            if (fmp4_init_segment(&mux,&frag)!=0 ||
                (frag.len && fwrite(frag.data,1,frag.len,fp)!=frag.len)){
                fclose(fp); fp=NULL; unlinkat(cdfd,leaf,0); pkt_unref(p); break;
            }
            deadline=now+(int64_t)seconds*1000000;
        }

        frag.len=0; frag.err=0;
        int wrote=0;
        if (p->media==MS_MEDIA_VIDEO)
            wrote=(fmp4_video_fragment(&mux,p->data,p->len,p->keyframe,p->pts_us,&frag)==0);
        else if (p->media==MS_MEDIA_AUDIO && mux.has_audio)
            wrote=(fmp4_audio_fragment(&mux,p->data,p->len,p->pts_us,&frag)==0);
        if (wrote && frag.len && fwrite(frag.data,1,frag.len,fp)!=frag.len){
            LOGE(MOD,"clip write failed (%s), dropping",strerror(errno));
            fclose(fp); fp=NULL; unlinkat(cdfd,leaf,0); pkt_unref(p); break;
        }
        pkt_unref(p);
        if (now>=deadline) break;
    }

    if (fp){
        /* fclose flushes the last buffered fragment - if THAT write fails the
         * clip is truncated and must not be reported as success (L5) */
        if (fclose(fp)!=0){
            LOGE(MOD,"clip close %s: %s",path,strerror(errno));
            unlinkat(cdfd,leaf,0);
        } else { rc=0; LOGI(MOD,"clip -> %s (%ds)",path,seconds); }
    }
    else LOGW(MOD,"clip: no frames for %s",path);

out:
    if (cdfd>=0) close(cdfd);
    if (have_frag) ms_buf_free(&frag);
    if (sub_v) hub_unsubscribe(chn,&q);
    if (sub_audio) hub_unsubscribe(HUB_AUDIO_SRC,&q);
    if (have_q) fanqueue_free(&q);
    pthread_mutex_unlock(&clip_lock);
    return rc;
}
#endif

#else /* !USE_RECORD */
#include "record.h"
#include <string.h>
void record_start(const ms_config *cfg) { (void)cfg; }
void record_stop(void) {}
#ifdef USE_CONTROL
/* available=0 tells /control (and the WebUI record page) the feature is not
 * compiled in; the manual override and clip capture report failure. */
void record_get_status(ms_record_status *st) { memset(st, 0, sizeof *st); st->free_mb = -1; }
int  record_set_active(int on) { (void)on; return -1; }
int  record_clip(const char *path, int seconds) { (void)path; (void)seconds; return -1; }
#endif
#endif /* USE_RECORD */
