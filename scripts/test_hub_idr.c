/* test_hub_idr.c - host-only unit test for the hub's shared IDR clock.
 *
 * An IDR at CBR is the largest frame there is, so every forced one lengthens
 * every consumer's queue and provokes the next round of drops. The recovery
 * path therefore rate-limits per stream and COALESCES what it cannot issue
 * (hub_request_idr_recovery + hub_tick). That leaves one thing easy to get
 * wrong, and easy to reintroduce silently in a refactor: a coalesced request
 * whose keyframe has meanwhile arrived must be CANCELLED. Otherwise a single
 * overflow burst costs two IDRs - one to heal, one an interval later into an
 * encoder whose consumers have already recovered.
 *
 * Both halves of that contract are pinned here: a keyframe cancels a pending
 * request, and an absent keyframe still gets one. Also pinned: a cold-start
 * warm-up request does not defer the client's own start request, and the hub
 * counts a consumer's evictions itself, so one that never pops again is
 * counted too.
 *
 * Built with a shortened HUB_IDR_RECOVERY_MIN_US so the test does not have to
 * sleep a real second per case (the header's #ifndef makes the override move
 * hub.c and the test together).
 *
 * Build/run: make test-hub-idr
 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "hub.h"
#include "util.h"

#if HUB_IDR_RECOVERY_MIN_US > 200000LL || HUB_IDR_START_MIN_US > 100000LL
#error "build with a shortened HUB_IDR_RECOVERY_MIN_US - see the Makefile target"
#endif

static int failures = 0;
static int checks   = 0;
static const char *cur = "";

static void ck_eq(long got, long want, const char *what)
{
    checks++;
    if (got != want) {
        failures++;
        printf("  FAIL [%s] %s: got %ld, want %ld\n", cur, what, got, want);
    }
}

static int g_idr[MS_MAX_VSTREAM];
static int64_t g_idr_t[MS_MAX_VSTREAM];
static void idr_cb(int src)
{
    if ((unsigned)src < MS_MAX_VSTREAM) { g_idr[src]++; g_idr_t[src] = ms_now_us(); }
}

/* a publish the hub will accept: no subscribers needed, the per-frame
 * bookkeeping (and hub_tick) runs before the subscriber snapshot */
static void publish(int src, int keyframe)
{
    static const uint8_t au[8] = { 0,0,0,1, 0x65, 0x11, 0x22, 0x33 };
    hub_publish(src, au, sizeof au, ms_now_us(), keyframe,
                MS_MEDIA_VIDEO, ms_now_us());
}

/* end any recovery backoff and pending request left by an earlier case */
static void settle(void)
{
    usleep(HUB_IDR_STORM_US + HUB_IDR_RECOVERY_MAX_US + 20000);
    for (int i = 0; i < MS_MAX_VSTREAM; i++) publish(i, 1);
}

/* A drop burst asks for recovery once per still-queued packet of the headless
 * GOP. The first request goes out; the rest coalesce. The keyframe that the
 * first one produced then arrives - and must retire the coalesced ones. */
static void t_keyframe_cancels_pending(void)
{
    const int src = 0;
    cur = "keyframe cancels a pending recovery";
    ck_eq(hub_request_idr_recovery(src), 1, "first recovery request is issued");
    ck_eq(g_idr[src], 1, "encoder asked once");
    ck_eq(hub_request_idr_recovery(src), 0, "a second one coalesces");
    ck_eq(hub_request_idr_recovery(src), 0, "and so does a third");
    ck_eq(g_idr[src], 1, "still only one request");

    publish(src, 1);                       /* the IDR we asked for arrives */
    usleep(HUB_IDR_RECOVERY_MIN_US * 2);   /* the deferral interval elapses */
    publish(src, 0);
    publish(src, 0);
    ck_eq(g_idr[src], 1, "no second IDR forced after the keyframe");
}

/* The other half: without a keyframe the coalesced request must still be
 * issued, or a consumer frozen until its next keyframe waits forever. */
static void t_pending_still_fires_without_keyframe(void)
{
    const int src = 1;
    cur = "coalesced recovery still fires";
    ck_eq(hub_request_idr_recovery(src), 1, "first recovery request is issued");
    ck_eq(hub_request_idr_recovery(src), 0, "a second one coalesces");
    ck_eq(g_idr[src], 1, "encoder asked once so far");

    publish(src, 0);
    ck_eq(g_idr[src], 1, "not before the interval has passed");
    usleep(HUB_IDR_RECOVERY_MIN_US * 2);
    publish(src, 0);
    ck_eq(g_idr[src], 2, "the deferred request is issued by hub_tick");
    publish(src, 0);
    ck_eq(g_idr[src], 2, "and only once");
}

/* A keyframe on one stream must not retire another stream's pending request:
 * the clock and the deferral are per video source. */
static void t_cancel_is_per_stream(void)
{
    const int a = 0, b = 1;
    cur = "cancellation is per stream";
    settle();
    int base_a = g_idr[a], base_b = g_idr[b];
    ck_eq(hub_request_idr_recovery(b), 1, "stream b requests recovery");
    ck_eq(hub_request_idr_recovery(b), 0, "and coalesces the next one");
    publish(a, 1);                         /* keyframe on the OTHER stream */
    usleep(HUB_IDR_RECOVERY_MIN_US * 2);
    publish(b, 0);
    ck_eq(g_idr[a] - base_a, 0, "stream a was never asked");
    ck_eq(g_idr[b] - base_b, 2, "stream b's deferred request survived");
}

/* Start requests (hub_request_idr) used to bypass the clock: a client
 * hammering RTSP DESCRIBE or reconnecting in a loop forced a keyframe on
 * nearly every frame. Now they coalesce like recovery requests, on the
 * shorter start interval. */
static void t_start_requests_coalesce(void)
{
    const int src = 0;
    cur = "start requests are rate limited";
    usleep(HUB_IDR_RECOVERY_MIN_US * 2);
    int base = g_idr[src];
    for (int i = 0; i < 5; i++) hub_request_idr(src);
    ck_eq(g_idr[src] - base, 1, "a burst of five asks the encoder once");
    publish(src, 0);
    ck_eq(g_idr[src] - base, 1, "not before the start interval has passed");
    usleep(HUB_IDR_START_MIN_US * 2);
    publish(src, 0);
    ck_eq(g_idr[src] - base, 2, "the coalesced start request is issued");
    publish(src, 0);
    ck_eq(g_idr[src] - base, 2, "and only once");

    cur = "a keyframe retires a coalesced start request";
    usleep(HUB_IDR_RECOVERY_MIN_US * 2);
    base = g_idr[src];
    hub_request_idr(src);
    hub_request_idr(src);
    publish(src, 1);
    usleep(HUB_IDR_START_MIN_US * 2);
    publish(src, 0);
    ck_eq(g_idr[src] - base, 1, "no second IDR after the keyframe");
}

/* Cold start: RTSP DESCRIBE / a WebRTC offer / the fMP4 audio warm-up spend a
 * keyframe on a throwaway queue just to capture SPS/PPS, and the client's own
 * start request follows within the start interval. When the warm-up request
 * armed the start gate, that real request was deferred by up to a whole
 * interval - latency on every cold first connect. */
static void t_cold_start_warmup_does_not_defer_start(void)
{
    static const uint8_t ps_au[] = {
        0,0,0,1, 0x67, 0x64, 0x00, 0x28,
        0,0,0,1, 0x68, 0xee, 0x3c, 0x80,
        0,0,0,1, 0x65, 0x11, 0x22, 0x33 };
    const int src = 0;
    vparam vp;
    cur = "cold start: warm-up does not defer the start request";
    usleep(HUB_IDR_RECOVERY_MIN_US * 2);
    hub_set_video_params(src, MS_VC_H264, 640, 480, 15);   /* cold again */
    int base = g_idr[src];
    hub_request_idr_warmup(src);
    ck_eq(g_idr[src] - base, 1, "the warm-up keyframe is requested");
    hub_publish(src, ps_au, sizeof ps_au, ms_now_us(), 1,
                MS_MEDIA_VIDEO, ms_now_us());
    ck_eq(hub_get_vparam(src, &vp), 1, "parameter sets captured");
    hub_request_idr(src);
    ck_eq(g_idr[src] - base, 2, "the client's start request goes out at once");

    cur = "cold start: the start gate still holds";
    hub_request_idr(src);
    ck_eq(g_idr[src] - base, 2, "a second start request is coalesced");
    publish(src, 1);                       /* retire it */

    cur = "warm hub: warm-up requests are free";
    usleep(HUB_IDR_RECOVERY_MIN_US * 2);
    base = g_idr[src];
    for (int i = 0; i < 5; i++) hub_request_idr_warmup(src);
    publish(src, 0);
    ck_eq(g_idr[src] - base, 0, "no IDR once SPS/PPS are cached");
}

/* A DESCRIBE flood against a cold hub: warm-ups are rate limited among
 * themselves and against any fresh forced IDR. */
static void t_warmup_flood_bounded(void)
{
    const int src = 1;
    cur = "cold hub: a warm-up flood is bounded";
    settle();
    hub_set_video_params(src, MS_VC_H264, 640, 480, 15);
    int base = g_idr[src];
    for (int i = 0; i < 10; i++) hub_request_idr_warmup(src);
    ck_eq(g_idr[src] - base, 1, "ten warm-ups ask the encoder once");
    usleep(HUB_IDR_START_MIN_US * 2);
    publish(src, 0);
    ck_eq(g_idr[src] - base, 1, "a skipped warm-up is not deferred");
    hub_request_idr_warmup(src);
    ck_eq(g_idr[src] - base, 2, "one more after the interval");

    usleep(HUB_IDR_START_MIN_US * 2);
    hub_request_idr(src);
    hub_request_idr_warmup(src);
    ck_eq(g_idr[src] - base, 3, "no warm-up right after a start request");
}

/* An fMP4 client on a stopped encoder: the HAL forces an IDR when it starts
 * the encoder, then the client's warm-up and start requests follow within a
 * few frames. Each request is latched by libimp, so the stream used to start
 * I,I,I (openimp #874). The HAL's own IDR counts on the clock, and a start
 * request whose keyframe is already queued is not sent. */
static void t_encoder_start_one_idr(void)
{
    static const uint8_t ps_au[] = {
        0,0,0,1, 0x67, 0x64, 0x00, 0x28,
        0,0,0,1, 0x68, 0xee, 0x3c, 0x80,
        0,0,0,1, 0x65, 0x11, 0x22, 0x33 };
    const int src = 1;
    fanqueue q;
    cur = "encoder start: one IDR for start + warm-up + start request";
    usleep(HUB_IDR_RECOVERY_MIN_US * 2);
    hub_set_video_params(src, MS_VC_H264, 640, 480, 15);   /* cold */
    ck_eq(fanqueue_init(&q, 8), 0, "init queue");
    ck_eq(hub_subscribe(src, &q), 0, "subscribe");
    int64_t since = ms_now_us();
    int base = g_idr[src];
    hub_note_forced_idr(src);              /* HAL: StartRecvPic + RequestIDR */
    hub_request_idr_warmup(src);
    ck_eq(g_idr[src] - base, 0, "warm-up skipped after the HAL's IDR");
    hub_publish(src, ps_au, sizeof ps_au, ms_now_us(), 1,
                MS_MEDIA_VIDEO, ms_now_us());
    hub_request_idr_since(src, since);
    ck_eq(g_idr[src] - base, 0, "start request skipped, keyframe is queued");
    usleep(HUB_IDR_START_MIN_US * 2);
    publish(src, 0);
    ck_eq(g_idr[src] - base, 0, "nothing deferred either");

    cur = "encoder start: a discarded keyframe is still re-requested";
    usleep(HUB_IDR_RECOVERY_MIN_US * 2);
    base = g_idr[src];
    hub_request_idr_since(src, ms_now_us());
    ck_eq(g_idr[src] - base, 1, "no keyframe since: request goes out");
    publish(src, 1);
    hub_unsubscribe(src, &q);
    fanqueue_free(&q);
}

/* A consumer blocked in send never pops again, so it cannot report its own
 * drops; the hub has to count them at the push that evicted. A queue never
 * registered with hub_count_drops() is not counted. */
static void t_stalled_consumer_counted(void)
{
    const int src = 0;
    cur = "a stalled consumer's evictions are counted";
    fanqueue q, u;
    ck_eq(fanqueue_init(&q, 2), 0, "init counted queue");
    ck_eq(fanqueue_init(&u, 2), 0, "init uncounted queue");
    hub_count_drops(&q, src, HUB_DROP_RTSP);
    ck_eq(hub_subscribe(src, &q), 0, "subscribe counted queue");
    ck_eq(hub_subscribe(src, &u), 0, "subscribe uncounted queue");
    unsigned base = hub_get_drops(src);
    for (int i = 0; i < 5; i++) publish(src, 0);   /* nobody ever pops */
    ck_eq((long)(hub_get_drops(src) - base), 3, "three evicting pushes, three counts");
    hub_unsubscribe(src, &q);
    hub_unsubscribe(src, &u);
    fanqueue_free(&q);
    fanqueue_free(&u);
}

/* #1611: on a link that keeps overflowing, back-to-back recovery IDRs double
 * the interval (up to HUB_IDR_RECOVERY_MAX_US); a quiet spell resets it. */
static void t_recovery_backoff(void)
{
    const int src = 0;
    cur = "recovery backoff";
    usleep(HUB_IDR_STORM_US + HUB_IDR_RECOVERY_MAX_US + 20000);   /* quiet: reset */
    publish(src, 1);                                  /* clears any pending request */
    int base = g_idr[src];
    ck_eq(hub_request_idr_recovery(src), 1, "first recovery after a quiet spell is issued");
    usleep(HUB_IDR_RECOVERY_MIN_US + 10000);
    ck_eq(hub_request_idr_recovery(src), 1, "one interval later: issued, interval doubles");
    usleep(HUB_IDR_RECOVERY_MIN_US + 10000);
    ck_eq(hub_request_idr_recovery(src), 0, "one base interval later: deferred now");
    publish(src, 1);                                  /* natural keyframe cancels it */
    usleep(HUB_IDR_RECOVERY_MIN_US * 2 + 10000);
    ck_eq(hub_request_idr_recovery(src), 1, "after the doubled interval: issued");
    ck_eq(g_idr[src] - base, 3, "three IDRs forced");
    usleep(HUB_IDR_STORM_US + HUB_IDR_RECOVERY_MAX_US + 20000);
    ck_eq(hub_request_idr_recovery(src), 1, "after a quiet spell: issued");
    usleep(HUB_IDR_RECOVERY_MIN_US + 10000);
    ck_eq(hub_request_idr_recovery(src), 1, "and the base interval applies again");
}

/* A steady overflow: every request after the first coalesces and is issued by
 * hub_tick(). Those grants must drive the backoff too (review 2026-12-24). */
static void t_recovery_backoff_tick(void)
{
    const int src = 0;
    cur = "recovery backoff via hub_tick";
    settle();
    int base = g_idr[src];
    int64_t t0 = ms_now_us(), prev = 0, gap = 0;
    int seen = base;
    while (ms_now_us() - t0 < 1000000) {
        hub_request_idr_recovery(src);
        publish(src, 0);
        if (g_idr[src] != seen) {
            if (prev) gap = g_idr_t[src] - prev;
            prev = g_idr_t[src];
            seen = g_idr[src];
        }
        usleep(5000);
    }
    int n = g_idr[src] - base;
    ck_eq(n >= 5 && n <= 8, 1, "a 1 s storm forces 5..8 IDRs, not one per base interval");
    ck_eq(gap >= HUB_IDR_RECOVERY_MAX_US - 10000, 1, "the interval reaches the maximum");
}

/* the dedicated jpeg.* channel cannot draw privacy masks (review 2026-12-24) */
static void t_jpeg_src_privacy(void)
{
    static ms_config c;
    cur = "dedicated JPEG source vs privacy masks";
    memset(&c, 0, sizeof c);
    c.jpeg.enabled = 1;
    ck_eq(hub_pick_jpeg_src(&c, -1, 0), HUB_JPEG_SRC, "no mask: dedicated channel");
    c.privacy[1][2].enabled = 1;
    ck_eq(hub_pick_jpeg_src(&c, -1, 0), -1, "a mask on any stream: not the dedicated channel");
}

int main(void)
{
    printf("hub shared IDR clock\n\n");
    hub_init();
    hub_set_idr_cb(idr_cb);
    for (int i = 0; i < MS_MAX_VSTREAM; i++)
        hub_set_video_params(i, MS_VC_H264, 640, 480, 15);

    t_keyframe_cancels_pending();
    t_pending_still_fires_without_keyframe();
    t_cancel_is_per_stream();
    t_start_requests_coalesce();
    t_cold_start_warmup_does_not_defer_start();
    t_warmup_flood_bounded();
    t_encoder_start_one_idr();
    t_stalled_consumer_counted();
    t_recovery_backoff();
    t_recovery_backoff_tick();
    t_jpeg_src_privacy();

    printf("\n%d/%d checks passed\n", checks - failures, checks);
    return failures ? 1 : 0;
}
