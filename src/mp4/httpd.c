#include "httpd.h"
#include "fmp4.h"
#include "../net.h"
#include "../hub.h"
#include "../log.h"
#include "../util.h"
#include "../rotate_caps.h"  /* ms_vstream_eff_dims (post-rotation mux dims) */
#include "../codec/aac.h"
#include "../auth.h"
#include "../tls.h"
#include "../trace.h"
#include "../clients.h"
#ifdef USE_CONTROL
#include "../control.h"
#ifdef USE_WEBTORRENT
#include "../webtorrent/wt_proto.h"   /* wt_wipe */
#endif
#include "../daynight.h"
#include "../events.h"
#endif
#ifdef USE_BC_WS
#include "../rtsp/talk_ws.h"
#include "../rtsp/backchannel.h"   /* bc_available(): backchannel set up at boot */
#endif
#ifdef USE_WEBRTC
#include "../webrtc/webrtc.h"
#endif
#include <stdio.h>
#include <strings.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <poll.h>
#include <fcntl.h>
#include <arpa/inet.h>
#include <sys/socket.h>

#define MOD "HTTP"

/* HTTP_MAX_CLIENTS (the global limit on concurrent HTTP connections) now lives
 * in util.h: GET /control advertises it as caps.http_max_clients, and one
 * definition shared by the enforcer and the advertiser cannot drift apart. */
/* fanqueue capacity for fMP4 streaming clients (pointers; retained packet
 * payloads are the real cost -> keep this bounded and modest) */
#ifndef MS_MP4_QCAP
#define MS_MP4_QCAP 64
#endif
/* per-client adaptive-drop high-water mark (http.adaptive_drop): the fanqueue
 * is this client's private buffer, kept near-empty by a healthy consumer.
 * Crossing 3/4 of capacity means ~1.5-2s of video (at 25fps over 64 slots)
 * has piled up unsent - a genuinely struggling link, not a momentary IDR
 * burst (a keyframe plus a few P-frames is <10 packets). -D overridable like
 * MS_MP4_QCAP itself. */
#ifndef MS_MP4_DROP_HIWAT
#define MS_MP4_DROP_HIWAT (MS_MP4_QCAP*3/4)
#endif
/* fanqueue capacity for MJPEG streaming clients. Deliberately far smaller than
 * MS_MP4_QCAP, because MJPEG is not a coded stream: every part is an
 * independent, self-contained JPEG, so a client that has fallen behind gains
 * nothing from a deep backlog - the frames it would eventually receive are
 * already stale by the time it drains them, and the only thing depth buys is
 * latency. (fMP4/RTSP need depth for the opposite reason: dropping one P-frame
 * corrupts the rest of the GOP, so their queues absorb bursts instead.)
 * The queue only ever fills once the socket send buffer is full, i.e. the
 * client genuinely cannot keep up - TCP already smooths ordinary jitter - so
 * 2 slots (one being written, one fresh behind it) is the useful depth and
 * anything beyond it is lag plus pinned memory: JPEGs run 100-800 KB, and the
 * previous cap of 8 let a single stalled viewer pin the whole FQ_MAX_BYTES
 * budget (2 MB) while drifting up to 1.6 s behind at 5 fps. -D overridable
 * like MS_MP4_QCAP. */
#ifndef MS_MJPEG_QCAP
#define MS_MJPEG_QCAP 2
#endif
/* H-2 hardening: disconnect detection in the fMP4/MJPEG streaming loops is
 * data-driven (crecv() is only even polled once fanqueue_pop times out with
 * no packet), so an encoder-stall (hub source pinned but the HAL stopped
 * publishing) plus a client that vanished without an orderly TCP close (power
 * loss, NAT drop) or is on TLS (crecv(MSG_DONTWAIT) can never observe an
 * orderly close there, see crecv() above) left the loop spinning at the
 * fanqueue_pop timeout cadence forever - healthy-looking thread, zero log
 * output, connection slot pinned until restart. A subscribed hub source is
 * expected to always publish (that is the entire on-demand design's
 * invariant - see hub.c), so a long enough run of zero packets is itself
 * proof of a stall independent of what crecv() can observe; bound the leak
 * by giving up once no packet has arrived for this long. Generous relative to
 * any real configured frame rate (even 1 fps clears it 60x over) so it never
 * fires on a healthy, merely slow stream. */
/* An fMP4 presentation whose moov declares an audio trak stalls in MSE as soon
 * as that trak stops advancing: the browser intersects the buffered ranges of
 * all active tracks, so silent audio freezes the VIDEO. The warmup below only
 * settles this at connect time - audio.mute via /control mutes MID-connection,
 * and the HAL then keeps draining the AI without publishing, so the source
 * stays "active" and nothing else notices. Drop such a client instead: on
 * reconnect the warmup sees no AAC and serves a correct video-only moov.
 * 5 s is well above ordinary AAC jitter (~64 ms/frame) and below the point
 * where a frozen picture reads as a dead stream. */
#ifndef MS_MP4_AUDIO_GAP_US
#define MS_MP4_AUDIO_GAP_US (5LL*1000000)
#endif
#ifndef MS_STREAM_STALL_US
#define MS_STREAM_STALL_US (60LL*1000000)
#endif
/* Shutdown drain window (httpd_stop): how long teardown waits for the detached
 * per-connection threads to return. -D overridable like the caps above, purely
 * so a shutdown-latency measurement can widen it and SEE how long the threads
 * actually take instead of only learning that they blew a fixed deadline. */
#ifndef MS_HTTP_DRAIN_MS
#define MS_HTTP_DRAIN_MS 500
#endif
/* How long a connection may take to reveal WHICH protocol it speaks, i.e. to
 * send its first byte, when http.https makes this port serve both (see the
 * sniff in conn_thread). Same magnitude as the header-block deadline that
 * follows it - a peer that sends nothing at all would have been dropped there
 * anyway, this just does it before a thread is committed to either path. */
#ifndef MS_HTTP_SNIFF_MS
#define MS_HTTP_SNIFF_MS 3000
#endif
/* once half the slots are in use: unauthenticated connections older than 1 s
 * one peer may hold (a browser's burst authenticates long before that) */
#ifndef HTTP_PREAUTH_PER_PEER
#define HTTP_PREAUTH_PER_PEER 4
#endif

static volatile int g_nconn;   /* current connection count (sync builtins) */
/* M-1: every live connection, so httpd_stop() can END its thread instead of
 * merely waiting for it - a streaming loop parked in fanqueue_pop() has no
 * other way to learn that the daemon is going away. See ms_client_reg in
 * util.h; rtsp.c registers its clients in the same one. */
static ms_client_slot g_clients[HTTP_MAX_CLIENTS];
static ms_client_reg  g_clientreg = MS_CREG_INIT(g_clients);
static ms_peer_slot   g_preauth_s[HTTP_MAX_CLIENTS];
static ms_peercap     g_preauth = MS_PEERCAP_INIT(g_preauth_s);
static volatile int   g_stopping;   /* httpd_stop() ran: /events loops leave */
/* adaptive-drop visibility (http.adaptive_drop): frames a client-side fanqueue
 * discarded while frozen waiting for a keyframe (see the dropping state in
 * mp4_stream below). Per-channel, summed across every mp4 client on that
 * channel - not per-connection, since a single struggling client's drops are
 * the interesting signal regardless of how many other clients are healthy. */
/* plain int, not int64: MIPS32 has no native 64-bit atomic instruction, so
 * __sync_fetch_and_add on a wider type would need libatomic (not linked) */
static volatile unsigned g_drop_frames[MS_MAX_VSTREAM];
static volatile unsigned g_drop_bytes[MS_MAX_VSTREAM];

struct httpd {
    const ms_config *cfg;
    int              lfd;
    pthread_t        thr;
    volatile int     run;
    void            *tls_ctx;   /* ms_tls_ctx* when http.https (USE_TLS), else NULL */
};

/* tr: opt-in send trace (trace.h). NULL for every non-streaming request; only
 * stream_mp4() points it at its own stack-local ctx, so csend()'s hook costs a
 * NULL test on all the short-lived endpoints. */
typedef struct { int fd; const ms_config *cfg; int local; int head; void *tls; void *tls_ctx;
                 ms_trace_ctx *tr;
                 int slot;   /* g_clientreg index, -1 = unregistered */
                 struct sockaddr_in peer;
                 int cid;    /* clients.h entry while streaming, else -1 */
                 int mcors;  /* media responses may carry the CORS header */
                 int preauth;/* g_preauth handle until the auth gate, 0 = none */
                 char ua[CLIENTS_AGENT_MAX]; } hconn;

/* connection I/O that transparently uses TLS when this is an HTTPS connection
 * (c->tls set), otherwise the plain socket. Without USE_TLS these are exactly
 * the old net_sendall(c->fd,...) / recv(c->fd,...) calls. */
static void preauth_put(hconn *c)
{
    if (!c->preauth) return;
    ms_peercap_put(&g_preauth, c->preauth);
    c->preauth = 0;
}

/* rejection logs a scanner can trigger at will: once a minute, with a count */
static void reject_warn(const char *why, const struct sockaddr_in *peer)
{
    static ms_ratelog rl = MS_RATELOG_INIT;
    unsigned muted;
    if (!ms_ratelog_due(&rl, &muted)) return;
    char ip[INET_ADDRSTRLEN] = "?";
    inet_ntop(AF_INET, &peer->sin_addr, ip, sizeof ip);
    LOGW(MOD,"%s, rejecting client %s (%u more suppressed)", why, ip, muted);
}

static int csend(hconn *c, const void *buf, int len)
{
    /* trace.h: the fMP4 body is ONE TCP connection carrying muxed A/V, so this
     * single write is where a shared-pipe stall shows up. Bracketing it is what
     * separates "the link blocked" from "we were slow building the fragment". */
    int64_t t_wr = ms_trace_wr_begin();
    int rc;
#ifdef USE_TLS
    if (c->tls) {
        rc = ms_tls_write((ms_tls_conn *)c->tls, buf, len);
    } else
#endif
    {
        rc = net_sendall(c->fd, buf, len);
    }
    ms_trace_wr_end(c->tr, t_wr, rc >= 0 ? len : 0);
    if (rc >= 0) clients_bytes(c->cid, len);
    return rc;
}

/* csend() for a response made of several pieces: one gather-write instead of
 * one syscall (and, with TCP_NODELAY set, one TCP segment) per piece. MJPEG
 * pays this per frame - part header, JPEG body and boundary delimiter were
 * three of each. TLS has no scatter/gather write, so the HTTPS path keeps the
 * sequential writes it always did; it is not the per-frame-cost case.
 * net_sendmsg_all() consumes `iov` in place on a partial write, so the caller
 * must treat the array as spent afterwards. */
static int csendv(hconn *c, struct iovec *iov, int niov)
{
    int total = 0;
    for (int i = 0; i < niov; i++) total += (int)iov[i].iov_len;
    int64_t t_wr = ms_trace_wr_begin();
    int rc;
#ifdef USE_TLS
    if (c->tls) {
        rc = 0;
        for (int i = 0; i < niov && rc >= 0; i++)
            if (iov[i].iov_len)
                rc = ms_tls_write((ms_tls_conn *)c->tls, iov[i].iov_base,
                                  (int)iov[i].iov_len);
    } else
#endif
    {
        rc = net_sendmsg_all(c->fd, iov, niov);
    }
    ms_trace_wr_end(c->tr, t_wr, rc >= 0 ? total : 0);
    if (rc >= 0) clients_bytes(c->cid, total);
    return rc;
}
/* one-line exit-reason log for the streaming loops: a failed csend() is the
 * ONLY way a live streaming client can vanish with no log line at all (every
 * other exit already speaks), and it is also the one that leaves a torn
 * fragment/part on the wire - the peer's demuxer then reports "corruption"
 * that never existed as sent bytes. EAGAIN here is SO_SNDTIMEO expiry: 15s
 * of zero TCP progress, i.e. the peer stopped reading (dead link/frozen
 * client), not a fault in what was being sent. */
static void log_send_fail(const char *what, int chn, int err, int64_t up_us)
{
    long long up_s = (long long)(up_us/1000000);
    /* orderly-ish client departures (tab closed, player stopped) come in as
     * EPIPE/ECONNRESET and are everyday events - INFO. Everything else means
     * the peer went silent while we still had data (SO_SNDTIMEO expiry shows
     * as EAGAIN) - WARN, because the send died mid-frame and the peer's
     * demuxer will report a truncated/corrupt tail that was never sent. */
    if (err==EPIPE || err==ECONNRESET)
        LOGI(MOD,"%s=%d: client disconnected after %llds (%s)",
             what, chn, up_s, strerror(err));
    else
        LOGW(MOD,"%s=%d: send failed after %llds (%s) - dropping client; the "
                 "write is torn mid-frame, so the peer logs a truncated tail",
             what, chn, up_s,
             (err==EAGAIN||err==EWOULDBLOCK) ?
                 "no TCP progress for 15s, SO_SNDTIMEO - peer stopped reading" :
                 strerror(err));
}

static int crecv(hconn *c, void *buf, int len, int flags)
{
#ifdef USE_TLS
    if (c->tls) {
        /* no cheap non-blocking peek over TLS: report "no data" (-1, like a
         * plain recv EAGAIN), NOT 0 - the streaming loops treat 0 as orderly
         * close and would drop live TLS clients on every idle poll */
        if (flags & MSG_DONTWAIT) return -1;
        return ms_tls_read((ms_tls_conn *)c->tls, buf, len);
    }
#endif
    return recv(c->fd, buf, len, flags);
}

/* Value of header `name` (given with its ':') in the head that ends at body,
 * matched only at a line start - a header VALUE that happens to contain the
 * name must not match. NULL if absent. */
static const char *head_find(const char *buf, const char *body, const char *name)
{
    size_t nl = strlen(name);
    for (const char *p = strchr(buf, '\n'); p && p + 1 < body; p = strchr(p + 1, '\n'))
        if (!strncasecmp(p + 1, name, nl)) return p + 1 + nl;
    return NULL;
}

/* One read for the deadline-bounded head/body loops: >0 bytes, 0 = nothing
 * yet (retry under the caller's deadline), <0 = EOF/error. ms_tls_read()'s 0
 * is "no data yet" (a non-application record), not EOF. TLS reads run
 * non-blocking: on the blocking fd each trickled partial record restarted the
 * 30 s SO_RCVTIMEO while the caller's 5 s deadline was only checked between
 * records. */
static int crecv_dl(hconn *c, void *buf, int len)
{
#ifdef USE_TLS
    if (c->tls) {
        int fl = fcntl(c->fd, F_GETFL, 0);
        if (fl >= 0) fcntl(c->fd, F_SETFL, fl | O_NONBLOCK);
        int r = ms_tls_read((ms_tls_conn *)c->tls, buf, len);
        if (fl >= 0) fcntl(c->fd, F_SETFL, fl);
        return r;
    }
#endif
    int r = (int)recv(c->fd, buf, (size_t)len, 0);
    if (r < 0 && errno == EINTR) return 0;
    return r == 0 ? -1 : r;
}

/* the player HTML is split so the correct MSE codec string (derived from the
 * live SPS) can be injected between HEAD and TAIL at request time */
static const char *PLAYER_HEAD =
"<!doctype html><html><head><meta charset=utf-8><title>timps</title>"
"<style>body{background:#111;color:#eee;font-family:sans-serif;text-align:center;margin:0}"
"#wrap{position:relative;display:inline-block;margin-top:1em}"
"video{max-width:96%;background:#000;display:block}"
/* embed mode (in an iframe): no chrome, video fills the frame */
"body.embed #wrap{margin:0;display:block}body.embed video{max-width:100%;width:100%}"
"#msg{position:absolute;top:50%;left:50%;transform:translate(-50%,-50%);"
"color:#f88;font-size:.85em;max-width:90%;display:none}"
"</style></head>";
static const char *PLAYER_TAIL =
"const msg=document.getElementById('msg');"
"const showMsg=(t)=>{if(msg){msg.textContent=t;msg.style.display='block';}};"
"const hideMsg=()=>{if(msg)msg.style.display='none';};"
/* iOS Safari never exposes window.MediaSource; since iOS 17.1 it exposes
 * window.ManagedMediaSource instead (requires disableRemotePlayback, set on
 * the <video> tag below). Desktop browsers keep using plain MediaSource. */
"const MS=window.ManagedMediaSource||window.MediaSource;"
"if(!(MS&&MS.isTypeSupported(mime))){showMsg('Live preview needs a browser with Media Source support.');v.src=src;}"
"else{"
/* Fix 2: the whole MSE pipeline lives in connect() so it can be rebuilt.
 * A backgrounded browser tab is throttled and stops draining TCP; the server
 * then drops the idle socket (15s SO_SNDTIMEO in accept_thread), which ended
 * the fetch reader and, previously, permanently killed the <video> with no
 * recovery. Now: one connection at a time (cur), auto-reconnect on any stream
 * end/error while visible, and rebuild on return-to-foreground. */
"let cur=null,timer=0;"
/* Tear one connection fully down (idempotent via c.dead): abort its fetch so
 * the server socket closes at once instead of riding out the send timeout, end
 * its MediaSource, and revoke ITS object URL (never a newer connection's). */
"const teardown=(c)=>{if(!c||c.dead)return;c.dead=true;"
"try{c.ac.abort();}catch(e){}"
"try{if(c.ms.readyState==='open')c.ms.endOfStream();}catch(e){}"
"try{URL.revokeObjectURL(c.url);}catch(e){}};"
/* At most one pending reconnect; never while hidden or while a live conn exists */
"const retry=()=>{if(timer||document.hidden||(cur&&!cur.dead))return;"
"timer=setTimeout(()=>{timer=0;connect();},1000);};"
"function connect(){if(timer){clearTimeout(timer);timer=0;}"
"if(cur&&!cur.dead)return;"                     /* guard: never two live conns / fetch loops */
"const conn={dead:false,ac:new AbortController(),ms:new MS()};cur=conn;"
"const ms=conn.ms;conn.url=URL.createObjectURL(ms);v.src=conn.url;"
"const fail=()=>{teardown(conn);retry();};"
"ms.addEventListener('sourceopen',async()=>{if(conn.dead)return;"
"try{ms.duration=Infinity;}catch(e){}"          /* Safari live-MSE hint */
"let sb;try{sb=ms.addSourceBuffer(mime);}"
"catch(e){showMsg('Preview: codec not supported by this browser.');teardown(conn);return;}"
"sb.mode='sequence';const q=[];let busy=false;"
/* drop buffered data older than ~10s behind playback so the SourceBuffer
 * never fills up during a long-running live stream */
"const evict=()=>{try{if(sb.buffered.length){const s=sb.buffered.start(0),e=v.currentTime-10;"
"if(e>s+4&&!sb.updating)sb.remove(s,e);}}catch(e){}};"
"const pump=()=>{if(conn.dead||busy||sb.updating||ms.readyState!=='open'||!q.length)return;"
"busy=true;const c=q[0];try{sb.appendBuffer(c);q.shift();}"
"catch(e){busy=false;if(e.name==='QuotaExceededError')evict();else fail();}};"
"sb.addEventListener('updateend',()=>{busy=false;"
"if(v.buffered.length){if(v.currentTime<v.buffered.start(0))v.currentTime=v.buffered.start(0);"
/* Stay near the live edge so a PTZ move shows with minimal delay. A MediaSource
 * <video> otherwise plays wherever autoplay happened to start (often 1-3s of
 * accumulated buffer) and never catches up unless it falls seconds behind.
 * Hard-seek only on a big drift (post-stall); otherwise nudge playbackRate to
 * gently drain the buffer down to ~1.5s behind live (a larger jitter margin
 * than the previous 0.5s - measured WiFi-loss stalls on some cameras run up
 * to ~1.8s, and 0.5s of cushion wasn't enough to absorb them without a
 * visible freeze), scaling the rate with how far behind we are so a large
 * startup buffer drains in a few seconds and steady state settles at 1x. */
"const end=v.buffered.end(v.buffered.length-1),behind=end-v.currentTime;"
"if(behind>5)v.currentTime=end-1.5;"
"else v.playbackRate=behind>1.5?Math.min(1.3,1+(behind-1.5)*0.5):1;}"
"evict();pump();});"
"sb.addEventListener('error',fail);"
"try{const res=await fetch(src,{signal:conn.ac.signal});const rd=res.body.getReader();hideMsg();"
"while(true){const{done,value}=await rd.read();if(done||conn.dead)break;q.push(value);pump();}}"
"catch(e){}fail();"                             /* stream ended/errored/aborted -> reconnect */
"});}"
/* close cleanly when hidden (frees the server socket, blocks reconnect while
 * hidden), rebuild when shown again; connect() self-guards against duplicates */
"document.addEventListener('visibilitychange',()=>{"
"if(document.hidden)teardown(cur);else connect();});"
"connect();}"
"</script></body></html>";

/* like http_send but with extra response headers ("Name: v\r\n" lines),
 * used to attach the CORS set to /control responses */
static void http_send_ex(hconn *c, const char *status, const char *ctype,
                         const char *extra, const char *body, int bodylen)
{
    char hdr[1024];
    int n = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %d\r\n%s"
        "Cache-Control: no-cache\r\nConnection: close\r\n\r\n",
        status, ctype, bodylen, extra ? extra : "");
    if (n >= (int)sizeof hdr) return;      /* never send a truncated header */
    struct iovec iov[2];
    iov[0].iov_base = hdr;           iov[0].iov_len = (size_t)n;
    /* HEAD (RFC 7231 4.3.2): same headers a GET would send - including the
     * Content-Length of the body a GET would have returned - but no body */
    int niov = 1;
    if (body && bodylen && !c->head) {
        iov[1].iov_base = (void*)body; iov[1].iov_len = (size_t)bodylen;
        niov = 2;
    }
    csendv(c, iov, niov);
}

static void http_send(hconn *c, const char *status, const char *ctype,
                      const char *body, int bodylen)
{
    http_send_ex(c, status, ctype, "", body, bodylen);
}

/* CORS header for the media endpoints (/stream.mp4, /stream.mjpeg,
 * /snapshot.jpg): '*' is safe here because media auth never relies on
 * ambient browser credentials - access is localhost, the ?token= query
 * (which any origin the user gave the token to may use) or explicit Basic.
 * Sent unconditionally: harmless without an Origin, and it keeps the
 * fMP4/MJPEG/snapshot responses fetch()able cross-origin (the WebUI MSE
 * preview loads /stream.mp4 via fetch). */
#define MEDIA_CORS_HDR "Access-Control-Allow-Origin: *\r\n"
/* Only with credentials configured, a valid token or a local peer: on an open
 * camera '*' would let any web page the viewer opens read the video. */
#define MEDIA_CORS (c->mcors ? MEDIA_CORS_HDR : "")

/* HTTP response headers for /stream.mp4 (streamed body, no length) */
static int mp4_resp_hdr(hconn *c, char *out, int cap)
{
    return snprintf(out, (size_t)cap,
        "HTTP/1.1 200 OK\r\nContent-Type: video/mp4\r\n"
        "Cache-Control: no-cache\r\nConnection: close\r\n%s\r\n", MEDIA_CORS);
}

static void stream_mp4(hconn *c, int chn)
{
    const ms_config *cfg = c->cfg;
    /* enabled/codec/geometry are restart-only: read the boot snapshot so a live
     * /control edit cannot mux this fMP4 stream with a codec/dimensions the
     * running encoder is not producing. See config.h. */
    if (chn<0 || chn>=MS_MAX_VSTREAM || !g_cfg_boot.video[chn].enabled) chn = 0;

    /* HEAD: the headers a GET would send, no body - and no encoder
     * pipeline wake-up for a mere probe */
    char rh[160];
    int rhn = mp4_resp_hdr(c, rh, sizeof rh);
    if (c->head) { csend(c, rh, rhn); return; }

    /* trace.h: per-connection send trace. Lives on this thread's stack for the
     * whole streaming request and is unhooked before returning, so csend() on
     * any later request of this connection sees tr==NULL again. Armed before
     * the very first csend() so the response headers and the fMP4 init segment
     * (the biggest single write of the session) are accounted for too. */
    ms_trace_ctx trc;
    char trwho[16]; snprintf(trwho, sizeof trwho, "fd%d", c->fd);
    ms_trace_open(&trc, "mp4", trwho, chn);
    c->tr = &trc;

    fanqueue q;
    /* every exit before the 200 answers with a status: the WebUI preview
     * retries on >=500, never on a bare empty reply */
    if (fanqueue_init(&q, MS_MP4_QCAP)) {
        http_send_ex(c,"503 Service Unavailable","text/plain",MEDIA_CORS,"oom",3);
        c->tr = NULL; return;
    }
    hub_count_drops(&q, chn, HUB_DROP_MP4);
    if (hub_subscribe(chn, &q) != 0) {           /* source full (>HUB_MAX_SUBS) */
        http_send_ex(c,"503 Service Unavailable","text/plain",MEDIA_CORS,"busy",4);
        fanqueue_free(&q);
        c->tr = NULL;
        return;
    }
    /* a keyframe published from here on is in q (hub_request_idr_since) */
    int64_t key_since_us = ms_now_us();
    /* M-1: publish the queue this connection is about to block on, from here
     * to the fanqueue_free() below - EVERY wait in this function is a wait on
     * it, including the two setup loops. Closing it is the wake-up that works
     * unconditionally: shutting the socket down only ends this loop by the
     * detour of crecv() returning 0, which needs a pop to time out first
     * (measured 201 ms vs 30 ms) and, over TLS, never happens at all - crecv()
     * cannot report an orderly close there. The socket shutdown is still worth
     * having, but for the OTHER parking spot: a csend() blocked on a client
     * that stopped reading, which no queue close can reach. */
    ms_creg_set_queue(&g_clientreg, c->slot, &q);
    c->cid = clients_add(CLI_FMP4, &c->peer, chn, c->ua);
    /* fMP4 can only carry AAC; use it only if the HAL actually produces AAC */
    int acodec=MS_AC_NONE, asr=0, ach=0;
    /* the return value is the source's "active" flag: hub_clear_audio_params()
     * clears it when the HAL failed to bring the capture channel up, but
     * LEAVES acodec at AAC. Ignoring it meant every new connection still paid
     * the full ~800 ms warmup below (and logged a warning) on a camera whose
     * audio can never arrive - measured 0.772 s to first header byte. */
    int aactive = hub_get_audio(&acodec, &asr, &ach);
    int can_audio = (aactive && acodec==MS_AC_AAC);
    if (can_audio && hub_subscribe(HUB_AUDIO_SRC, &q) != 0)
        can_audio = 0;                           /* degrade to video-only */
    /* the keyframe that matters is requested after the audio warmup below */
    hub_request_idr_warmup(chn);

    /* wait for parameter sets */
    fmp4_mux mux; fmp4_init(&mux);
    mux.has_video = 1;
    mux.vcodec = g_cfg_boot.video[chn].codec;      /* restart-only: see config.h */
    /* ACTUAL running dims (hub_get_video_params reflects any T23 SW-rotate /
     * T31 FS-rotate safe-envelope refusal - see hub.h); fall back to the raw
     * boot-config computation only if the HAL hasn't populated the hub yet. */
    int ew, eh;
    if (!hub_get_video_params(chn, NULL, &ew, &eh, NULL))
        ms_vstream_eff_dims(&g_cfg_boot.video[chn], &ew, &eh);
    mux.width  = ew;
    mux.height = eh;
    mux.fps    = g_cfg_boot.video[chn].fps;
    int ok=0;
    /* the fanqueue_closed() test is what makes this wait interruptible:
     * without it a client that connected just as the daemon started shutting
     * down would sit here sleeping past the whole teardown (M-1). */
    for (int i=0;i<HUB_VPARAM_WAIT_MS/10 && !fanqueue_closed(&q);i++){
        vparam vp;
        if (hub_get_vparam(chn,&vp) && vparam_ready(&vp)){ mux.vp=vp; mux.vp_ready=1; ok=1; break; }
        usleep(10000);
    }
    if (!ok){
        if (fanqueue_closed(&q)) goto out;          /* shutting down, not a fault */
        LOGW(MOD,"no video params, abort mp4");
        http_send_ex(c,"503 Service Unavailable","text/plain",MEDIA_CORS,"no video",8);
        goto out;
    }

    /* Only declare an audio track if AAC frames are actually flowing. A track
     * that is announced in moov but never fed makes browsers stall the whole
     * presentation (video freezes waiting for audio). Warm up briefly and
     * commit to audio only once we've seen a real AAC packet; discard whatever
     * we pop here (we re-request an IDR afterwards). */
    int want_audio = 0;
    if (can_audio) {
        /* fanqueue_closed(): same reason as the parameter wait above - a pop on
         * a closed queue returns NULL at once, so without the test this would
         * spin its 80 iterations instead of leaving. */
        for (int i=0;i<80 && !want_audio && !fanqueue_closed(&q);i++){  /* up to ~800 ms */
            ms_pkt *p = fanqueue_pop(&q, 10);
            if (!p) continue;
            if (p->media==MS_MEDIA_AUDIO) want_audio = 1;
            pkt_unref(p);
        }
        if (!want_audio) LOGW(MOD,"no AAC within warmup -> video-only mp4");
        key_since_us = ms_now_us();              /* the warmup discarded q */
    }
    if (want_audio) {
        mux.has_audio = 1;
        mux.a_timescale = asr;
        mux.a_channels  = ach;
        aac_asc(asr, ach, mux.asc);
    } else if (can_audio) {
        hub_unsubscribe(HUB_AUDIO_SRC, &q);             /* stop pulling audio */
        can_audio = 0;
    }
    hub_request_idr_since(chn, key_since_us);           /* fresh keyframe after warmup */

    if (csend(c, rh, rhn)<0) goto out;

    ms_buf seg;
    if (ms_buf_init(&seg, 4096)) goto out;
    /* fmp4_init_segment fails when the video track isn't warmed up yet or on
     * OOM mid-build (ms_buf sets seg.err, box_close()/box-size patches then
     * skip themselves, leaving seg with some bytes but not a valid box
     * tree) - either way sending it would hand the client a corrupt moov,
     * so bail instead of csend()-ing whatever partial bytes accumulated. */
    if (fmp4_init_segment(&mux, &seg) != 0){ ms_buf_free(&seg); goto out; }
    if (csend(c, seg.data, seg.len)<0){ ms_buf_free(&seg); goto out; }
    ms_buf_free(&seg);
    LOGI(MOD,"mp4 client streaming chn=%d",chn);
    int64_t conn0_us = ms_now_us();   /* for the exit-reason lines below */

    int got_key=0;
    int64_t pre_key_probe_us = 0;   /* see the got_key==0 branch below (H-1) */
    int adaptive = cfg->http_adaptive_drop;
    int dropping = 0;      /* adaptive: skipping this client's frames until a keyframe */
    int64_t drop_idr_us = 0;   /* rate-limit the safety IDR request while dropping */
    int drop_warned = 0;   /* one WARN per client; per-drop detail stays LOGD */
    /* persistent per-connection fragment buffer (M1): reset to len=0/err=0
     * each frame instead of ms_buf_init()/ms_buf_free() per packet - avoids
     * a malloc+free on every single video/audio frame of every connected
     * client. Reused for the life of the connection; freed once when the
     * loop below exits.
     *
     * Z1: on a plain (non-TLS) connection this now holds only moof + the
     * 8-byte mdat header (~120 B) - fmp4_video_fragment_iov() sends the AU
     * itself straight out of the packet, so the buffer never has to be
     * frame-sized. That matters more than the copy it saves: ms_buf_reserve
     * grows by powers of two, so a 300 KB IDR fragment pinned 512 KB (a
     * 1440p one, 1 MB) per client for the life of the connection against a
     * ~5 MB RSS daemon, and ms_buf_reset's shrink run never completed because
     * every GOP's IDR restarted it. HTTP_MAX_CLIENTS is 16.
     *
     * TLS keeps the contiguous path: csendv() has no scatter/gather write
     * over TLS and serialises per iovec, which would turn one fragment into
     * up to 65 tiny TLS records (~29 B of framing each) and 65 write
     * syscalls - strictly worse than the copy. Same call this made before,
     * so the HTTPS path is unchanged; sink_send in rtsp.c splits for RTSPS
     * for the same reason. */
    int use_iov = 1;
#ifdef USE_TLS
    if (c->tls) use_iov = 0;
#endif
    /* soft cap for the per-frame ms_buf_reset: with the gather-write the
     * steady state is a head plus the odd small audio fragment, so hand back
     * anything an overflow AU (>FMP4_NAL_IDX NALs) forced us to grow to. */
    const size_t frag_soft = use_iov ? 4096 : 256*1024;
    ms_buf frag;
    if (ms_buf_init(&frag, 4096)) goto out;        /* OOM */
    fmp4_frag_iov fi;              /* refilled per video frame, see fmp4.h */
    fi.niov = 0;
    int64_t last_pkt_us = ms_now_us();   /* H-2: encoder-stall bound, see above */
    int64_t last_audio_us = last_pkt_us; /* see MS_MP4_AUDIO_GAP_US */
    /* blocking socket: net_sendall must never write a partial fragment */
    while (1) {
        /* P-03 (fanqueue): ONE lock/unlock for the pop and for everything this
         * loop used to ask the same queue right afterwards - closed?, the two
         * overflow flags, the backlog depth. Each was its own cycle on the
         * mutex the producer contends for, up to five per frame per client. */
        fq_status qs;
        ms_pkt *p = fanqueue_pop_ex(&q, 200, &qs);
        /* M-1: teardown closed our queue - leave NOW, dropping whatever this
         * pop still had in hand. Sending it out could block up to SO_SNDTIMEO
         * (15 s) on a client that stopped reading, which is exactly the wedge
         * the drain in httpd_stop() cannot survive. */
        if (qs.closed) { pkt_unref(p); break; }
        if (!p) {
            char t[8]; int n=crecv(c,t,sizeof t,MSG_DONTWAIT);
            if (n==0) {
                LOGI(MOD,"mp4 chn=%d: client closed after %llds", chn,
                     (long long)((ms_now_us()-conn0_us)/1000000));
                break;
            }
            int64_t idle_now = ms_now_us();
            /* trace.h: idle tick for the periodic summary - reuses the stall
             * check's clock read, so no extra syscall on this path */
            ms_trace_window(&trc, idle_now);
            if (idle_now - last_pkt_us > MS_STREAM_STALL_US) {
                LOGW(MOD,"mp4 chn=%d: no packets for %llds - encoder stall, "
                         "dropping this client", chn,
                     (long long)(MS_STREAM_STALL_US/1000000));
                break;
            }
            continue;
        }
        last_pkt_us = ms_now_us();
        /* A declared-but-unfed audio trak freezes the whole presentation in
         * MSE (see MS_MP4_AUDIO_GAP_US). Only meaningful once we committed to
         * audio in the moov; video-only clients never reach the else branch. */
        if (p->media == MS_MEDIA_AUDIO) {
            last_audio_us = last_pkt_us;
            /* delivered audio makes any older eviction stale: clear the flag
             * so the gap branch below only ever sees evictions from the
             * CURRENT gap, not a congestion burst minutes ago */
            fanqueue_take_dropped_audio(&q);
        } else if (mux.has_audio &&
                   last_pkt_us - last_audio_us > MS_MP4_AUDIO_GAP_US) {
            /* Audio stopped ARRIVING - but was it ever produced? Overflow
             * evicts audio from this client's queue like everything else
             * (fanqueue drop-oldest is media-blind), and last_audio_us only
             * advances on a POP - so a congested client (long csend() stalls,
             * queue wrapping meanwhile) trips this gap with the mic wide
             * open. Observed on cam-01 QA 2026-08-22: the fMP4 client got
             * "muted mid-stream?"-dropped 3 min into a congestion event that
             * two RTSP sessions rode out with mere frame drops. Evicted-since-
             * last-delivered audio proves the source is alive: keep the client
             * and restart the window (honest degradation like rtsp.c's
             * overflow branch - the overflow WARN below already tells the
             * story). A REAL mute leaves nothing to evict and still drops one
             * window later, so the MSE unfed-trak protection is intact. */
            if (fanqueue_take_dropped_audio(&q)) {
                last_audio_us = last_pkt_us;
                LOGD(MOD,"mp4 chn=%d: audio gap is eviction (overflow), not "
                         "a mute - keeping client", chn);
            } else {
                LOGW(MOD,"mp4 chn=%d: no audio for %llds while video flows "
                         "- dropping client", chn,
                     (long long)(MS_MP4_AUDIO_GAP_US/1000000));
                pkt_unref(p);
                break;
            }
        }
        /* trace.h: last_pkt_us IS the pop instant, so t_pop costs nothing extra
         * on this path - only the t_done read after the send does. */
        int64_t t_pop = ms_trace_on(MS_TR_AU) ? last_pkt_us : 0;
        int tr_q = -1, tr_qcap = -1;
        if (t_pop) {
            ms_trace_au_begin(&trc);
            if (ms_trace_on(MS_TR_Q)) { tr_q = qs.count; tr_qcap = qs.cap; }
        }
        /* self-guarded on MS_TR_SUM, so summaries work with MS_TR_AU off too */
        ms_trace_window(&trc, last_pkt_us);
        int lost_key = qs.dropped_key;
        /* WARN once per client: sustained overflow was otherwise invisible
         * below DEBUG - only the /control counters moved */
        if (lost_key && !drop_warned++)
            LOGW(MOD,"mp4 chn=%d: send queue overflowed, dropping frames "
                     "(client/network too slow) - details at DEBUG", chn);
        /* ANY VIDEO eviction breaks GOP integrity for this client, not just a
         * lost keyframe: dropped mid-GOP P-frames leave every later P-frame of
         * that GOP referencing AUs the decoder never got (same defect rtsp.c
         * heals via its dropped_video branch). This client's queue can evict
         * without ever tripping the two old triggers: the FQ_MAX_BYTES
         * byte budget binds below MS_MP4_DROP_HIWAT slots during a bitrate
         * spike (2 MB / 48 slots = ~43 KB/frame, an ordinary motion burst at
         * 1080p), and a hole shorter than one GOP need not contain a keyframe.
         * Observed on cam-L (T23/atbm6062 weak WiFi) QA 2026-08-11:
         * ~1.4-1.6 s eviction holes whose delivery resumed on mid-GOP
         * P-frames - silent corruption the adaptive path was built to
         * prevent. An evicted AUDIO packet does not: it still counts as an
         * overflow (the hub counts it), but freezing video on it would discard
         * a whole good GOP for nothing (the audio gap has its own handling
         * above). */
        int lost_video = qs.dropped_video;
        if (adaptive) {
            /* Per-client adaptive frame-dropping. This client's fanqueue is
             * its own private buffer; if it backs up (a weak link that can't
             * keep up) or the producer already had to evict a keyframe to make
             * room, the queued GOP tail is (or is about to become) a headless,
             * undecodable H.264 GOP. Naively forwarding those P-frames would
             * make the decoder build on references it never got - visible
             * corruption/drift for up to a full GOP (2s). Instead we FREEZE
             * this client on its last good frame and drop forward through the
             * backlog until the next NATURAL keyframe, then resume cleanly at
             * that fresh, self-contained GOP boundary. Draining pops (no mux,
             * no send) also let this client catch back up to the live edge.
             * The freeze itself asks the shared encoder for nothing: only the
             * progress guarantee below does, via the hub's per-stream
             * rate-limited recovery path, so one weak link cannot spike the
             * bitrate for every other subscriber (Frigate, recording, healthy
             * viewers). Worst case this client gets a keyframe-only slideshow
             * - honest degradation, never corruption. */
            if (lost_video) dropping = 1;
            if (!dropping && qs.count >= MS_MP4_DROP_HIWAT) dropping = 1;
            if (dropping) {
                if (p->media == MS_MEDIA_VIDEO && p->keyframe) {
                    dropping = 0;                /* clean boundary: resume here */
                } else {
                    /* Freeze on the last good frame and drain the backlog until
                     * the next keyframe. 'dropping' MUST NOT be able to starve
                     * the client: on a slow SoC under sustained overflow the
                     * fanqueue can evict natural keyframes before this consumer
                     * pops them, so a keyframe might otherwise never arrive at
                     * the head and the stream would hang forever (the v1 bug).
                     * Guarantee progress by asking the encoder for a fresh IDR,
                     * rate-limited per stream (1 s, backing off to 8 s while
                     * overflows repeat) so a chronically weak client cannot
                     * spam global IDR requests and spike the shared encoder
                     * for every other subscriber. Recovery is bounded by that
                     * interval or the next natural keyframe, never unbounded. */
                    int64_t now = ms_now_us();
                    if (now - drop_idr_us > 1000000) {
                        LOGD(MOD,"mp4 chn=%d: overflow backlog - freezing "
                                 "client, IDR re-requested", chn);
                        hub_request_idr_recovery(chn);
                        drop_idr_us = now;
                    }
                    __sync_fetch_and_add(&g_drop_frames[chn], 1u);
                    __sync_fetch_and_add(&g_drop_bytes[chn], (unsigned)p->len);
                    pkt_unref(p);
                    continue;
                }
            }
        } else if (lost_video) {
            /* legacy (adaptive_drop off): the queue overflowed - ask the
             * encoder for a fresh IDR so the client doesn't decode garbage
             * until the next natural GOP. The hub rate-limits per stream and
             * coalesces, so every video eviction may ask. */
            LOGD(MOD,"mp4 chn=%d: overflow dropped %s - IDR re-requested",
                 chn, lost_key ? "a keyframe" : "P-frame(s)");
            hub_request_idr_recovery(chn);
        }
        ms_buf_reset(&frag, frag_soft);  /* reuse, shrink an outlier buffer back */
        int frag_ok = 1;
        fi.niov = 0;                     /* stale iovecs must never outlive their AU */
        if (p->media==MS_MEDIA_VIDEO) {
            if (!got_key){
                if(!p->keyframe){
                    /* H-1: packets keep arriving here, so fanqueue_pop above
                     * never times out and the disconnect probe at the top of
                     * the loop is unreachable - and the encoder was only
                     * ever asked for a keyframe once, before this loop
                     * started. If it never delivers one (HAL wedge), this
                     * used to discard forever: healthy-looking thread, zero
                     * log output, no exit. Retry the IDR request and probe
                     * for a stale/disconnected client on the same ~1s
                     * cadence the adaptive-drop path below already uses. */
                    int64_t now = ms_now_us();
                    if (now - pre_key_probe_us > 1000000) {
                        pre_key_probe_us = now;
                        hub_request_idr(chn);
                        char t[8];
                        if (crecv(c, t, sizeof t, MSG_DONTWAIT) == 0){
                            pkt_unref(p);
                            break;
                        }
                    }
                    pkt_unref(p); continue;
                }
                got_key=1;
            }
            /* Z1: the iovec form aliases p->data, so the send below MUST stay
             * above this frame's pkt_unref() - it does (same zero-copy flush
             * barrier rtsp.c documents at its own unref). Audio fragments keep
             * the contiguous path: an AAC frame is a few hundred bytes, so
             * there is no copy worth avoiding and no buffer worth not growing. */
            frag_ok = use_iov
                ? fmp4_video_fragment_iov(&mux, p->data, p->len, p->keyframe,
                                          p->pts_us, &frag, &fi) == 0
                : fmp4_video_fragment(&mux, p->data, p->len, p->keyframe,
                                      p->pts_us, &frag) == 0;
        } else if (want_audio && got_key) {
            frag_ok = fmp4_audio_fragment(&mux, p->data, p->len, p->pts_us, &frag) == 0;
        }
        /* a failed fragment (OOM mid-build) can still have partial bytes in
         * frag - never send those, they're not a valid moof/mdat and would
         * desync the client's SourceBuffer for the rest of the session. If
         * we dropped a keyframe's fragment this way, ask for a fresh IDR so
         * the stream can resync as soon as memory pressure clears. */
        int rc = 0, serr = 0;
        if (!frag_ok) {
            LOGW(MOD,"dropped a corrupt %s fragment (OOM?)",
                 p->media==MS_MEDIA_VIDEO?"video":"audio");
            if (p->media==MS_MEDIA_VIDEO && p->keyframe) hub_request_idr_recovery(chn);
        } else if (fi.niov) {
            /* one sendmsg() for head + every NAL - same bytes, same single
             * TCP write, without staging the AU anywhere first */
            rc = csendv(c, fi.iov, fi.niov);
            if (rc<0) serr = errno;   /* before trace/unref can clobber it */
        } else if (frag.len) {
            rc = csend(c, frag.data, frag.len);
            if (rc<0) serr = errno;   /* before trace/unref can clobber it */
        }
        /* trace.h: read what the line needs before the packet can be recycled.
         * Note `send - wr` here is the fMP4 mux cost - the fMP4 analogue of the
         * RTSP packetizer, and the thing to look at when a slow AU shows a
         * small wr. On the gather-write path that cost is now just the moof
         * build plus the Annex-B walk; only TLS and audio still copy the
         * payload. */
        if (t_pop)
            ms_trace_au_end(&trc, p->media, p->keyframe, p->len, p->enq_us,
                            t_pop, ms_now_us(), tr_q, tr_qcap);
        if (rc >= 0 && frag_ok && p->media == MS_MEDIA_VIDEO && p->enq_us > 0)
            clients_latency(c->cid, ms_now_us() - p->enq_us + p->cap_age_us);
        pkt_unref(p);
        if (rc<0) {
            log_send_fail("mp4 chn", chn, serr, ms_now_us()-conn0_us);
            break;
        }
    }
    ms_buf_free(&frag);
out:
    hub_unsubscribe(chn, &q);
    if (can_audio) hub_unsubscribe(HUB_AUDIO_SRC, &q);
    /* withdraw before the queue dies: after this returns no stop-side
     * fanqueue_close() can reach it any more (see ms_client_reg in util.h) */
    clients_del(c->cid); c->cid = -1;
    ms_creg_set_queue(&g_clientreg, c->slot, NULL);
    fanqueue_free(&q);
    c->tr = NULL;           /* trc dies with this frame; unhook before return */
}

/* JPEG source selection for /snapshot.jpg and /stream.mjpeg:
 *   no ?chn=  -> dedicated jpeg.* channel (fallback: first videoN.jpeg)
 *   ?chn=N    -> ONLY the JPEG encoder piggybacked on video stream N
 *                (videoN.jpeg=true) - no fallback, an explicit request for
 *                a channel that isn't a usable source is a 404, not a
 *                silent substitution.
 * Parses the query string, then hands off to hub_pick_jpeg_src() (shared
 * with timelapse.c's channel-selection - see hub.c) for the actual
 * priority/fallback logic. Returns a hub source id or -1 if nothing
 * suitable is enabled. */
static int jpeg_src_from_path(const char *path, const ms_config *cfg)
{
    const char *q = ms_qparam(path, "chn");
    int chn = q ? atoi(q) : -1;
    return hub_pick_jpeg_src(cfg, chn, q != NULL);
}

/* single latest JPEG snapshot.
 *
 * On-demand: timps encodes nothing while idle, so subscribing to the JPEG
 * hub source is what WAKES that encoder (hub_notify_activity -> HAL
 * jpeg_thread: fs_use + StartRecvPic). The cold-wake, two-phase-wait grab
 * itself (piggyback parent-video wake included) is shared with timelapse.c
 * as hub_grab_jpeg() - see hub.h/hub.c for the full mechanism. This function
 * only owns the HTTP side: the 404/503 responses and writing the JPEG bytes
 * out as a response. Worst case is HUB_JPEG_GRAB_WAIT_MS plus
 * HUB_JPEG_GRAB_WAIT_MS + HUB_JPEG_COLD_EXTRA_MS (4.5 s at the defaults), never
 * hangs the connection. */
/* publish the grab's queue into this connection's registry slot, so
 * ms_creg_wake_all() can close it on shutdown (see hub_grab_hook in hub.h) */
static void snap_qhook(struct fanqueue *q, void *ctx)
{
    ms_creg_set_queue(&g_clientreg, ((hconn *)ctx)->slot, q);
}

/* fast-boot timing: the first snapshot served after start */
static __attribute__((noinline)) void snap_first_log(int64_t t0, int64_t enq)
{
    static int done;
    if (__atomic_exchange_n(&done, 1, __ATOMIC_RELAXED)) return;
    int r = (int)(t0/1000), j = (int)(enq/1000), e = (int)(ms_now_us()/1000);
    LOGI(MOD,"first snapshot: request at %d.%03d s, JPEG +%d ms, sent +%d ms",
         r/1000, r%1000, j - r, e - r);
}

static void snapshot_jpg(hconn *c, int src)
{
    if (src < 0){ http_send_ex(c,"404 Not Found","text/plain",MEDIA_CORS,"no jpeg",7); return; }
    int64_t t0 = ms_now_us();
    int busy = 0;
    ms_pkt *p = hub_grab_jpeg(src, HUB_JPEG_GRAB_WAIT_MS, &busy, snap_qhook, c);
    if (p) {
        char hdr[224];
        int n=snprintf(hdr,sizeof hdr,
            "HTTP/1.1 200 OK\r\nContent-Type: image/jpeg\r\nContent-Length: %zu\r\n"
            "Cache-Control: no-cache\r\nConnection: close\r\n%s\r\n", p->len, MEDIA_CORS);
        /* never send a truncated header (n >= sizeof hdr means snprintf's
         * would-be length overran the buffer) - same guard as http_send_ex.
         * HEAD gets the true Content-Length of the grabbed frame, no body. */
        if (n < (int)sizeof hdr) {
            struct iovec iov[2];
            iov[0].iov_base = hdr;      iov[0].iov_len = (size_t)n;
            iov[1].iov_base = p->data;  iov[1].iov_len = p->len;
            csendv(c, iov, c->head ? 1 : 2);
        }
        snap_first_log(t0, p->enq_us);
        pkt_unref(p);
    } else if (busy) {
        http_send_ex(c,"503 Service Unavailable","text/plain",MEDIA_CORS,"busy",4);
    } else {
        http_send_ex(c,"503 Unavailable","text/plain",MEDIA_CORS,"no frame",8);
    }
}

/* MJPEG multipart stream. 'bnd' overrides the multipart boundary (so it matches
 * what a web-UI CGI/proxy already announced, e.g. the thingino preview). */
static void stream_mjpeg(hconn *c, int src, const char *bnd)
{
    if (src < 0){ http_send_ex(c,"404 Not Found","text/plain",MEDIA_CORS,"no jpeg",7); return; }
    char BND[64];
    if (bnd && bnd[0]){
        int i=0; for (; bnd[i] && bnd[i]!='&' && i<(int)sizeof(BND)-1; i++){
            char ch=bnd[i];
            BND[i] = ((ch>='A'&&ch<='Z')||(ch>='a'&&ch<='z')||(ch>='0'&&ch<='9')||ch=='-'||ch=='_') ? ch : '_';
        }
        BND[i]=0;
        if (!BND[0]) snprintf(BND,sizeof BND,"msmjpeg");
    } else snprintf(BND,sizeof BND,"msmjpeg");

    char rh[288];
    int n=snprintf(rh,sizeof rh,
        "HTTP/1.1 200 OK\r\nContent-Type: multipart/x-mixed-replace; boundary=%s\r\n"
        "Cache-Control: no-cache\r\nConnection: close\r\n%s\r\n", BND, MEDIA_CORS);
    /* HEAD: same headers a GET would send (incl. the boundary), no body,
     * no encoder wake-up */
    if (c->head){ csend(c,rh,n); return; }

    /* subscribe BEFORE sending headers so a full source can answer 503 */
    fanqueue q;
    if (fanqueue_init(&q,MS_MJPEG_QCAP)){
        http_send_ex(c,"503 Service Unavailable","text/plain",MEDIA_CORS,"oom",3);
        return;
    }
    if (hub_subscribe(src, &q) != 0) {   /* too many subscribers */
        http_send_ex(c,"503 Service Unavailable","text/plain",MEDIA_CORS,"busy",4);
        fanqueue_free(&q);
        return;
    }
    if (csend(c,rh,n)<0){ hub_unsubscribe(src,&q); fanqueue_free(&q); return; }
    /* The boundary delimiter is what tells a client that the PREVIOUS part is
     * complete. Emitting it as the PREFIX of the next part (the old
     * "\r\n--BND\r\nContent-Type: ..." in one write) means frame N is only
     * declared finished once frame N+1 exists - a client that scans for the
     * delimiter instead of trusting Content-Length therefore shows every frame
     * one full frame period late (~200 ms at the default 5 fps). Send the
     * delimiter immediately AFTER each body instead, and open the body with one
     * delimiter here. Same bytes on the wire, same RFC 2046 framing (delimiter
     * line, part headers, blank line, body) - only the instant of the write
     * moves, from "when the next frame arrives" to "now".
     * dlm carries the leading CRLF that terminates the preceding body; the
     * opening delimiter is the same string without it, hence dlm+2. */
    char dlm[80];
    int dn = snprintf(dlm, sizeof dlm, "\r\n--%s\r\n", BND);
    if (dn >= (int)sizeof dlm ||                      /* cannot happen: BND<=63 */
        csend(c, dlm + 2, dn - 2) < 0) {
        hub_unsubscribe(src,&q); fanqueue_free(&q); return;
    }
    LOGI(MOD,"mjpeg client streaming");
    int64_t conn0_us = ms_now_us();   /* for the exit-reason lines below */
    /* M-1: from here on this thread only ever waits on the queue, so publish
     * it - see stream_mp4 above. The csend()s before this point are covered by
     * the fd shutdown instead. */
    ms_creg_set_queue(&g_clientreg, c->slot, &q);
    /* list the video stream the JPEG rides on; -1 = the dedicated jpeg.* channel */
    c->cid = clients_add(CLI_MJPEG, &c->peer, src > HUB_JPEG_SRC ? src - HUB_JPEG_SRC - 1 : -1,
                         c->ua);
    int64_t last_pkt_us = ms_now_us();   /* H-2: encoder-stall bound, see above */
    while (1) {
        /* P-03 (fanqueue): ONE lock/unlock for the pop and the closed? this
         * loop used to ask the same queue right before it - see stream_mp4. */
        fq_status qs;
        ms_pkt *p = fanqueue_pop_ex(&q, 500, &qs);
        /* M-1: teardown closed our queue - leave NOW, dropping whatever this
         * pop still had in hand (see stream_mp4). */
        if (qs.closed) { pkt_unref(p); break; }
        if (!p) {
            char t[8]; int r=crecv(c,t,sizeof t,MSG_DONTWAIT);
            if (r==0) {
                LOGI(MOD,"mjpeg src=%d: client closed after %llds", src,
                     (long long)((ms_now_us()-conn0_us)/1000000));
                break;
            }
            if (ms_now_us() - last_pkt_us > MS_STREAM_STALL_US) {
                LOGW(MOD,"mjpeg: no frames for %llds - encoder stall, "
                         "dropping this client",
                     (long long)(MS_STREAM_STALL_US/1000000));
                break;
            }
            continue;
        }
        last_pkt_us = ms_now_us();
        char part[160];
        int hn=snprintf(part,sizeof part,
            "Content-Type: image/jpeg\r\nContent-Length: %zu\r\n\r\n",
            p->len);
        /* a truncated multipart header would desync the boundary framing for
         * the rest of the stream - never send it, tear the stream down like
         * any other write failure (n >= sizeof part = snprintf overran) */
        int rc = -1;
        if (hn < (int)sizeof part) {
            /* part header + JPEG + the delimiter that closes this part and
             * opens the next one, in ONE write. The delimiter goes out NOW,
             * not when the next frame shows up - that is the whole point (see
             * the comment above dlm) - and putting all three in one iovec is
             * what keeps that from costing three syscalls/segments a frame. */
            struct iovec iov[3];
            iov[0].iov_base = part;     iov[0].iov_len = (size_t)hn;
            iov[1].iov_base = p->data;  iov[1].iov_len = p->len;
            iov[2].iov_base = dlm;      iov[2].iov_len = (size_t)dn;
            rc = csendv(c, iov, 3);
        }
        int serr = rc<0 ? errno : 0;
        if (rc >= 0 && p->enq_us > 0)
            clients_latency(c->cid, last_pkt_us - p->enq_us + p->cap_age_us);
        pkt_unref(p);
        if (rc<0) {
            log_send_fail("mjpeg src", src, serr, ms_now_us()-conn0_us);
            break;
        }
    }
    hub_unsubscribe(src, &q);
    clients_del(c->cid); c->cid = -1;
    ms_creg_set_queue(&g_clientreg, c->slot, NULL);
    fanqueue_free(&q);
}

/* --- Digest-auth nonce table --------------------------------------------
 * HTTP here is one-connection-per-request ("Connection: close"), so a
 * digest nonce cannot live in per-connection state the way the RTSP
 * session's s->nonce does: the 401 that issues the nonce and the
 * authenticated retry arrive on different connections. Track recently
 * issued nonces in a small global ring instead (bounded memory; overflow
 * just evicts the oldest outstanding challenge, whose client then gets a
 * fresh 401 with stale=true and retries silently). Replay protection:
 *   - qop=auth clients (RFC 7616/2617): nc must strictly increase per
 *     nonce, so a sniffed (nonce,nc,response) triple is rejected on
 *     replay while a legitimate client keeps reusing the nonce with
 *     nc++ (NVR snapshot pollers) until the TTL expires;
 *   - legacy RFC 2069 clients (no qop): the nonce is one-shot -
 *     consumed by its first successful use, replays always fail.
 * A stateless signed-timestamp nonce was rejected: replay REJECTION
 * inherently needs per-nonce state (nc high-water / consumed flag); a
 * pure MAC'd timestamp would accept a sniffed response for the whole
 * validity window. Nonce values themselves come from auth_make_nonce()
 * (/dev/urandom-backed, 128 bit). */
#ifndef HTTP_NONCE_MAX
#define HTTP_NONCE_MAX 64
#endif
#define HTTP_NONCE_TTL_US (300*1000000LL)          /* 5 min challenge life */
/* Every 401 mints a nonce, credential-less probes included. Capping what one
 * peer can hold means a flood from one address recycles its own entries
 * instead of evicting another client's challenge before it can answer it. */
#define HTTP_NONCE_PER_PEER 4

static struct hnonce { char n[33]; int64_t born; uint64_t nc_hi; uint32_t ip; }
                       g_nonces[HTTP_NONCE_MAX];
static pthread_mutex_t g_nonce_mx = PTHREAD_MUTEX_INITIALIZER;

/* mint + remember a fresh challenge nonce for a 401 to peer ip */
static void http_new_nonce(char out[33], uint32_t ip)
{
    auth_make_nonce(out);
    int64_t now = ms_now_us();
    pthread_mutex_lock(&g_nonce_mx);
    struct hnonce *e = NULL, *free_e = NULL, *oldest = NULL, *peer_oldest = NULL;
    int peer_n = 0;
    for (int i = 0; i < HTTP_NONCE_MAX; i++) {
        struct hnonce *x = &g_nonces[i];
        if (!x->n[0] || now - x->born > HTTP_NONCE_TTL_US) { if (!free_e) free_e = x; continue; }
        if (!oldest || x->born < oldest->born) oldest = x;
        if (x->ip == ip) {
            peer_n++;
            if (!peer_oldest || x->born < peer_oldest->born) peer_oldest = x;
        }
    }
    e = peer_n >= HTTP_NONCE_PER_PEER ? peer_oldest : free_e ? free_e : oldest;
    snprintf(e->n, sizeof e->n, "%s", out);
    e->born  = now;
    e->nc_hi = 0;
    e->ip    = ip;
    pthread_mutex_unlock(&g_nonce_mx);
}

/* nonce/nc freshness check for an already crypto-valid Digest response;
 * consumes (no-qop) or advances (qop=auth) the entry under the lock.
 * strcmp on the nonce is fine timing-wise: nonces are public values,
 * sent in clear in every 401. */
static int http_nonce_check(const char *nonce, const char *nc, uint32_t ip)
{
    int64_t now = ms_now_us();
    int ok = 0;
    pthread_mutex_lock(&g_nonce_mx);
    for (int i = 0; i < HTTP_NONCE_MAX; i++) {
        struct hnonce *e = &g_nonces[i];
        if (!e->n[0]) continue;
        if (now - e->born > HTTP_NONCE_TTL_US) { e->n[0] = 0; continue; }
        if (strcmp(e->n, nonce) != 0) continue;
        if (e->ip != ip) break;                    /* issued to another peer */
        if (nc && nc[0]) {                         /* qop=auth: nc must grow */
            char *end = NULL;
            uint64_t v = strtoull(nc, &end, 16);
            if (v > 0 && end && *end == 0 && v > e->nc_hi) { e->nc_hi = v; ok = 1; }
        } else {                                   /* RFC 2069: one-shot */
            e->n[0] = 0;
            ok = 1;
        }
        break;
    }
    pthread_mutex_unlock(&g_nonce_mx);
    return ok;
}

/* returns 1 if the request carries valid Basic or Digest credentials (or
 * auth disabled). When a Digest response is cryptographically valid for
 * the configured credentials but its nonce is not one we recently issued
 * (expired/evicted/replayed), *digest_stale is set so the 401 advertises
 * stale=true and the client re-handshakes without re-prompting the user
 * (per RFC 7616 3.3 stale MUST only be sent when the creds were right). */
static int http_check_auth(const ms_config *cfg, const char *buf,
                           const char *method, const char *path,
                           uint32_t ip, int *digest_stale)
{
    const char *user = cfg->http_user[0] ? cfg->http_user : cfg->rtsp_user;
    const char *pass = cfg->http_user[0] ? cfg->http_pass : cfg->rtsp_pass;
    if (!user[0]) return 1;                        /* auth disabled */
    /* find Authorization header (case-insensitive) */
    const char *p = buf;
    while (*p) {
        if (strncasecmp(p,"Authorization:",14)==0) {
            p+=14; while(*p==' ')p++;
            char line[512]; int i=0;
            while (*p && *p!='\r' && *p!='\n' && i<(int)sizeof(line)-1) line[i++]=*p++;
            line[i]=0;
            if (strncasecmp(line,"Digest",6)==0) {
                char cn[64], nc[16];
                /* path is the request line's Request-URI (2nd token, %255s):
                 * the client's digest uri MUST match it or the response is a
                 * replay for a different URI - reject like any auth failure */
                if (!auth_http_digest(method, path, line, user, pass,
                                      cn, sizeof cn, nc, sizeof nc))
                    return 0;                      /* wrong user/pass/uri/format */
                if (http_nonce_check(cn, nc, ip)) return 1;
                if (digest_stale) *digest_stale = 1;
                return 0;
            }
            return auth_http_basic(line, user, pass);
        }
        const char *e=strchr(p,'\n'); if(!e)break; p=e+1;
    }
    return 0;
}

#ifdef USE_CONTROL
/* copy the value of request header 'name' (give it WITH the trailing ':')
 * into out; case-insensitive, matched at line starts only. Returns 1 if
 * found. The value is cut at CR/LF, so it can never inject headers when
 * reflected into a response. Only the /control+/events token/CORS helpers
 * below use this, hence the USE_CONTROL guard. */
static int http_header(const char *buf, const char *name, char *out, int cap)
{
    size_t nl = strlen(name);
    const char *p = buf;
    while (*p) {
        if (strncasecmp(p, name, nl)==0) {
            p += nl; while (*p==' ') p++;
            int i=0;
            while (*p && *p!='\r' && *p!='\n' && i<cap-1) out[i++]=*p++;
            out[i]=0;
            return 1;
        }
        const char *e=strchr(p,'\n'); if(!e)break; p=e+1;
    }
    return 0;
}

/* token auth for /control, /events and the HTTP media endpoints: the token
 * travels as "X-Timps-Token:" header or as ?token= in the query string
 * (header preferred - a query token can end up in proxy/access logs; <img>/
 * <video src>/EventSource can only use the query form). Valid tokens: the
 * random per-boot g_ctl_token (published only to local privileged readers
 * via http.token_file) and the optional persistent http.token secret.
 * Constant-time comparison. The token never unlocks RTSP. */
static int http_check_token(const ms_config *cfg, const char *buf, const char *path)
{
    char tok[128];
    if (!http_header(buf, "X-Timps-Token:", tok, sizeof tok)) {
        const char *q = ms_qparam(path, "token");
        if (!q) return 0;
        int i=0;
        while (q[i] && q[i]!='&' && i<(int)sizeof(tok)-1){ tok[i]=q[i]; i++; }
        tok[i]=0;
    }
    if (!tok[0]) return 0;
    if (g_ctl_token[0]     && auth_token_eq(tok, g_ctl_token))     return 1;
    if (cfg->http_token[0] && auth_token_eq(tok, cfg->http_token)) return 1;
    return 0;
}

/* CORS header set for /control responses: reflect the request's Origin (a
 * cross-origin page cannot read the token file nor the token, so reflecting
 * does not hand control to a malicious origin; '*' is deliberately avoided
 * once a token is in play). No Allow-Credentials: auth is the token header
 * (or Basic typed into the request), never ambient cookies. */
static int http_cors(const char *buf, char *out, int cap)
{
    char origin[256];
    out[0]=0;
    if (!http_header(buf, "Origin:", origin, sizeof origin) || !origin[0])
        return 0;
    snprintf(out, (size_t)cap,
        "Access-Control-Allow-Origin: %s\r\n"
        "Vary: Origin\r\n"
        "Access-Control-Allow-Headers: X-Timps-Token, Content-Type\r\n"
        "Access-Control-Allow-Methods: GET, POST, OPTIONS"
#ifdef USE_WEBRTC
        /* WHEP session teardown is a cross-origin DELETE; without it here the
         * browser's preflight fails and a closing tab silently leaves the
         * session to time out. #ifdef'd so a USE_WEBRTC=0 build is unchanged. */
        ", DELETE"
#endif
        "\r\n"
        "Access-Control-Max-Age: 600\r\n", origin);
    return 1;
}

/* ---------------- GET /events: Server-Sent-Events push ----------------
 * Long-lived text/event-stream (same open-socket pattern as /stream.mjpeg)
 * that PUSHES JSON state instead of being polled. Event types:
 *   motion   - the /control "motion" status object (grid + active cells)
 *   daynight - the /control "daynight" status object (mode/brightness/gain)
 *   stats    - {"uptime_s","clients","video":[{"chn","subs","fps","kbps",
 *              "width","height","codec","drop_frames","drop_bytes"},..]}
 * ?stream=motion,daynight,stats selects types (default: all). Auth/CORS are
 * the /control rules (conn_thread); note EventSource cannot send headers, so
 * browsers pass the token as ?token= (accepted by http_check_token). Each
 * connection blocks on the events condvar (events_wait, woken by
 * imp_motion.c/daynight.c/control.c). Motion is QUEUE-driven: each
 * connection drains the events.c snapshot ring with a private cursor and
 * emits every queued grid change (lossless; a lapped slow client just loses
 * the oldest), with a resample+dedup pass only as initial-state/resync.
 * daynight/stats stay level-sampled with per-connection dedup; the full
 * state goes out once on connect and stats tick every events.stats_ms.
 * A ": ping" comment goes out when nothing happened for a while so dead
 * clients are detected promptly and proxies keep the stream open. */

#ifndef EVENTS_KEEPALIVE_MS
#define EVENTS_KEEPALIVE_MS 12000
#endif

static volatile int g_nsse;      /* current /events connections (sync builtins) */
static int64_t g_start_us;       /* daemon start, for the stats uptime */

/* Coalescing output for the SSE frames produced by ONE pass of the
 * events_stream() loop. One csend() per event meant a burst - a /control POST
 * that changes eight keys emits eight "config" events, a motion drain several
 * "motion" ones - went out as that many ~60-200 byte TCP segments (NODELAY is
 * on), i.e. that many WiFi frames per open WebUI tab. Nothing between two
 * emits in one pass blocks (they are all local state reads), so buffering
 * them costs no delivery latency: the buffer is flushed at the end of every
 * pass, before the loop parks on events_wait(). SSE framing is unchanged -
 * the same bytes in the same order, just fewer writes. */
typedef struct {
    hconn   *c;
    int64_t *last_write;
    int      n;
    char     buf[2048];          /* >= 1 max frame + headroom, see sse_emit */
} sse_out;

/* push whatever is buffered; <0 = client gone (write error) */
static int sse_flush(sse_out *o)
{
    if (o->n <= 0) return 0;
    int n = o->n;
    o->n = 0;                    /* never re-send on error */
    int rc = csend(o->c, o->buf, n);
    if (rc >= 0) *o->last_write = ms_now_us();
    return rc;
}

/* buffer one "event: <type>\ndata: <json>\n\n" frame; <0 = client gone (a
 * flush this call had to make failed). Oversized payloads are dropped, never
 * truncated - a cut data line would poison the whole stream for the parser. */
static int sse_emit(sse_out *o, const char *type, const char *json)
{
    char frame[1280];            /* fits a max-grid motion event + headroom */
    int n = snprintf(frame, sizeof frame, "event: %s\ndata: %s\n\n", type, json);
    if (n >= (int)sizeof frame){ LOGW(MOD,"sse %s event too large, dropped",type); return 0; }
    if (n > (int)sizeof o->buf - o->n) {
        int rc = sse_flush(o);   /* frame < sizeof buf, so it fits after this */
        if (rc < 0) return rc;
    }
    memcpy(o->buf + o->n, frame, (size_t)n);
    o->n += n;
    return 0;
}

/* the periodic "stats" payload: what timps actually tracks - subscriber
 * counts, the measured per-stream fps/bitrate (the OSD {fps}/{bitrate}
 * sources, see hub_get_fps/hub_get_bitrate), and cumulative adaptive-drop
 * counters (0/0 unless http.adaptive_drop=1 and a client's link is actually
 * struggling - see g_drop_frames/g_drop_bytes).
 *
 * Split into collect/render/changed (rather than one function like the old
 * stats_json()) so events_stream() can decide whether a tick is worth
 * sending BEFORE paying for the snprintf/emit - same shape as the existing
 * motion/daynight dedup below, just done as a signature split instead of a
 * hand-unrolled field compare, since here there is an array of streams
 * rather than a handful of scalars. */
typedef struct {
    int64_t uptime_s;
    int     clients;
    int     n;                      /* enabled streams actually reported */
    struct {
        int      chn, subs;
        float    fps, kbps;
        int      width, height, codec;
        unsigned drop_frames, drop_bytes;
    } v[MS_MAX_VSTREAM];
} stats_snapshot;

static void stats_collect(stats_snapshot *st)
{
    st->uptime_s = (ms_now_us()-g_start_us)/1000000;
    st->clients  = hub_video_subs();
    st->n = 0;
    for (int i=0;i<MS_MAX_VSTREAM;i++){
        /* report the RUNNING stream (boot snapshot) so enabled/geometry/codec
         * stay consistent with the measured fps/kbps beside them, not a live-
         * edited g_cfg the encoder has not picked up. See config.h. */
        if (!g_cfg_boot.video[i].enabled) continue;
        /* ACTUAL running dims - same fix as stream_mp4() above: prefer the
         * hub's post-refusal effective dims, raw computation only as a
         * pre-hub-population fallback. */
        int w, h;
        if (!hub_get_video_params(i, NULL, &w, &h, NULL))
            ms_vstream_eff_dims(&g_cfg_boot.video[i], &w, &h);
        int j = st->n++;
        st->v[j].chn    = i;
        st->v[j].subs   = hub_subs(i);
        st->v[j].fps    = hub_get_fps(i);
        st->v[j].kbps   = hub_get_bitrate(i);
        st->v[j].width  = w;
        st->v[j].height = h;
        st->v[j].codec  = g_cfg_boot.video[i].codec;
        st->v[j].drop_frames = g_drop_frames[i];
        st->v[j].drop_bytes  = g_drop_bytes[i];
    }
}

static int stats_render_json(const stats_snapshot *st, char *buf, size_t cap)
{
    size_t o = 0;
    #define APP(...) do { \
        int _n = snprintf(o<cap?buf+o:buf, o<cap?cap-o:0, __VA_ARGS__); \
        if (_n>0) o += (size_t)_n; \
    } while (0)
    APP("{\"uptime_s\":%lld,\"clients\":%d,\"video\":[",
        (long long)st->uptime_s, st->clients);
    for (int j=0;j<st->n;j++)
        APP("%s{\"chn\":%d,\"subs\":%d,\"fps\":%.1f,\"kbps\":%.0f,"
            "\"width\":%d,\"height\":%d,\"codec\":\"%s\","
            "\"drop_frames\":%u,\"drop_bytes\":%u}",
            j?",":"", st->v[j].chn, st->v[j].subs, st->v[j].fps, st->v[j].kbps,
            st->v[j].width, st->v[j].height,
            st->v[j].codec==MS_VC_H265?"h265":"h264",
            st->v[j].drop_frames, st->v[j].drop_bytes);
    APP("]}");
    #undef APP
    return (int)o;
}

/* worth pushing before the next scheduled tick? uptime_s is deliberately NOT
 * part of this - it changes every second by definition, comparing it would
 * defeat the whole point. subs/dims/codec/drop counters change rarely but
 * matter immediately (a drop-counter bump means a client's link is actively
 * struggling - reporting it up to events_stats_ms late is the wrong
 * trade-off), so those are exact-match. fps/kbps are continuous measured
 * values that wobble by measurement noise even when nothing meaningful
 * changed, so those get a threshold - same style as the daynight dedup
 * above (db>=1.0f / dg>=5%). */
static int stats_changed(const stats_snapshot *a, const stats_snapshot *b)
{
    if (a->clients != b->clients || a->n != b->n) return 1;
    for (int j=0;j<a->n;j++){
        if (a->v[j].chn != b->v[j].chn || a->v[j].subs != b->v[j].subs) return 1;
        if (a->v[j].width != b->v[j].width || a->v[j].height != b->v[j].height) return 1;
        if (a->v[j].codec != b->v[j].codec) return 1;
        if (a->v[j].drop_frames != b->v[j].drop_frames ||
            a->v[j].drop_bytes  != b->v[j].drop_bytes) return 1;
        float dfps = a->v[j].fps - b->v[j].fps; if (dfps < 0) dfps = -dfps;
        if (dfps >= 0.1f) return 1;
        float dkbps = a->v[j].kbps - b->v[j].kbps; if (dkbps < 0) dkbps = -dkbps;
        float kthresh = b->v[j].kbps > 0.0f ? b->v[j].kbps * 0.05f : 8.0f;
        if (dkbps >= kthresh) return 1;
    }
    return 0;
}

static void events_stream(hconn *c, const char *path, const char *cors)
{
    const ms_config *cfg = c->cfg;

    /* HEAD: headers only, no SSE body, no client-slot consumed */
    if (c->head) {
        char hh[768];
        int hhn = snprintf(hh, sizeof hh,
            "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
            "Cache-Control: no-store\r\nConnection: close\r\n"
            "X-Accel-Buffering: no\r\n%s\r\n", cors);
        if (hhn < (int)sizeof hh) csend(c, hh, hhn);
        return;
    }

    /* ?stream= filter: absent = all; present = only the listed types */
    int want_motion = 1, want_dn = 1, want_stats = 1, want_config = 1;
    const char *f = ms_qparam(path, "stream");
    if (f){
        char fl[80]; int i = 0;
        for (; f[i] && f[i] != '&' && i < (int)sizeof fl - 1; i++) fl[i] = f[i];
        fl[i] = 0;
        want_motion = strstr(fl, "motion")   != NULL;
        want_dn     = strstr(fl, "daynight") != NULL;
        want_stats  = strstr(fl, "stats")    != NULL;
        want_config = strstr(fl, "config")   != NULL;
    }

    /* own cap below the global HTTP_MAX_CLIENTS: a flood of /events
     * connections must not exhaust the per-connection threads (each SSE
     * client parks one thread until it disconnects) */
    /* the <=0 fallback is shared with control.c (util.h) so the number
     * caps.events_max_clients advertises is the number enforced here */
    int max = cfg->events_max_clients > 0 ? cfg->events_max_clients
                                          : EVENTS_MAX_CLIENTS_DEF;
    if (__sync_add_and_fetch(&g_nsse, 1) > max){
        __sync_fetch_and_sub(&g_nsse, 1);
        LOGW(MOD,"sse client limit (%d) reached, rejecting", max);
        http_send_ex(c,"503 Service Unavailable","text/plain",cors,"busy",4);
        return;
    }

    char hdr[768];
    int hn = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\n"
        "X-Accel-Buffering: no\r\n%s\r\n", cors);
    if (hn >= (int)sizeof hdr) goto out;
    {   /* headers + preamble (EventSource reconnect delay and a first-byte
         * comment) in ONE gather-write: they are always sent together, so
         * two writes were two TCP segments for no reason. */
        static const char pre[] = "retry: 3000\n\n: connected\n\n";
        struct iovec iov[2];
        iov[0].iov_base = hdr;         iov[0].iov_len = (size_t)hn;
        iov[1].iov_base = (void *)pre; iov[1].iov_len = sizeof pre - 1;
        if (csendv(c, iov, 2) < 0) goto out;
    }
    LOGI(MOD,"sse client streaming (%d/%d)", g_nsse, max);
    c->cid = clients_add(CLI_EVENTS, &c->peer, -1, c->ua);

    {
    ms_motion_status lm;                          /* last-sent snapshots */
    stats_snapshot lst;
    int have_m = 0, have_d = 0, have_st = 0;
    int ld_en = 0, ld_mode = 0, ld_ds = -2, ld_ii = -1;
    float ld_b = 0.0f, ld_g = 0.0f;
    int stats_ms = cfg->events_stats_ms;
    int64_t next_stats = (want_stats && stats_ms > 0) ? ms_now_us() : INT64_MAX;
    int64_t last_write = ms_now_us();
    unsigned gen = events_generation();
    unsigned mq_cur = events_motion_cursor();     /* private snapshot cursor */
    unsigned cfg_cur = events_config_cursor();    /* private config-table cursor */
    char js[1280];                                /* max_cells active[]; daynight ~1 KiB worst case */
    sse_out so;                                   /* one write per loop pass */
    so.c = c; so.last_write = &last_write; so.n = 0;

    memset(&lm, 0, sizeof lm);
    memset(&lst, 0, sizeof lst);
    for (;;){
        int rc = 0;
        if (want_motion){
            ms_motion_status m;
            /* drain the snapshot ring first: the producer queued EVERY grid
             * change, so none can coalesce away between two wakeups (the old
             * resample+dedup here dropped paired transitions) */
            while (rc >= 0 && events_motion_pop(&mq_cur, &m)){
                lm = m; have_m = 1;
                if (control_motion_json(js, sizeof js, &m) < (int)sizeof js)
                    rc = sse_emit(&so, "motion", js);
            }
            /* level resync: the initial full state on connect, plus changes
             * that never enter the ring (config edits via /control, the host
             * sim stub). Dedup vs the last-sent snapshot; last_ms just counts
             * up, so it is deliberately NOT compared. */
            if (rc >= 0){
                motion_get_status(&m);
                if (!have_m || m.available != lm.available ||
                    m.enabled != lm.enabled || m.cols != lm.cols ||
                    m.rows != lm.rows || m.cells != lm.cells ||
                    m.sensitivity != lm.sensitivity ||
                    memcmp(m.active, lm.active, sizeof m.active)){
                    lm = m; have_m = 1;
                    if (control_motion_json(js, sizeof js, &m) < (int)sizeof js)
                        rc = sse_emit(&so, "motion", js);
                }
            }
        }
        if (rc >= 0 && want_dn){
            int en = 0, mode = 0, ds = -1;
            float b = -1.0f, g = -1.0f, lu = -1.0f;
            float ex = -1.0f, nb = -1.0f, dt = -1.0f;
            daynight_get_status(&en, &mode, &b, &g, &ex, &lu, &nb, &dt, &ds);
            dn_ir_idle_status ii;
            daynight_ir_idle_status(&ii);
            int iis = ii.cfg | ii.available << 1 | ii.dark << 2;
            float db = b - ld_b; if (db < 0) db = -db;
            float dg = g - ld_g; if (dg < 0) dg = -dg;
            /* change thresholds match the producer filter in daynight.c */
            if (!have_d || en != ld_en || mode != ld_mode || ds != ld_ds ||
                iis != ld_ii || db >= 1.0f ||
                dg >= (ld_g > 0.0f ? ld_g * 0.05f : 8.0f)){
                ld_en = en; ld_mode = mode; ld_b = b; ld_g = g; ld_ds = ds;
                ld_ii = iis;
                have_d = 1;
                if (control_daynight_json(js, sizeof js, en, mode, b, g, ex,
                                          lu, nb, dt, ds) < (int)sizeof js)
                    rc = sse_emit(&so, "daynight", js);
            }
        }
        if (rc >= 0 && ms_now_us() >= next_stats){
            next_stats = ms_now_us() + (int64_t)stats_ms * 1000;
            stats_snapshot st;
            stats_collect(&st);
            if (!have_st || stats_changed(&st, &lst)){
                lst = st; have_st = 1;
                if (stats_render_json(&st, js, sizeof js) < (int)sizeof js)
                    rc = sse_emit(&so, "stats", js);
            }
        }
        if (rc >= 0 && want_config){
            /* settings changed elsewhere (another client's /control POST):
             * a lapped eviction first (rare - many distinct keys changed
             * while this client was off the condvar), then every key this
             * client hasn't seen the latest value of yet. Values are
             * already sanitize_val()-cleaned in control.c (no raw quotes/
             * control bytes), safe to splice into the JSON string as-is. */
            if (events_config_resync(&cfg_cur))
                rc = sse_emit(&so, "config", "{\"resync\":true}");
            char ck[40], cv[160];
            while (rc >= 0 && events_config_pop(&cfg_cur, ck, sizeof ck, cv, sizeof cv)){
                /* Escape like every other JSON surface: the value here is the
                 * CANONICAL stored one, so a quote or backslash that reached
                 * timps.conf by hand (POSTed values are stripped of both) would
                 * otherwise emit a broken event and desync the client's parser
                 * mid-stream. Same escaper as GET /control and the POST reply. */
                char eck[sizeof ck * 3], ecv[sizeof cv * 3];
                ms_json_esc(ck, eck, sizeof eck);
                ms_json_esc(cv, ecv, sizeof ecv);
                int jl = snprintf(js, sizeof js,
                    "{\"key\":\"%s\",\"value\":\"%s\"}", eck, ecv);
                if (jl < (int)sizeof js)
                    rc = sse_emit(&so, "config", js);
            }
        }
        /* everything this pass produced goes out as one write, here, before
         * the loop parks - see sse_out */
        if (rc >= 0) rc = sse_flush(&so);
        if (rc < 0) break;                        /* client gone (EPIPE) */

        /* block until a producer notifies or the stats/keepalive tick is
         * due; the timeout also bounds how long a dead client can linger */
        int wait_ms = (int)((last_write + EVENTS_KEEPALIVE_MS*1000LL - ms_now_us())/1000);
        if (next_stats != INT64_MAX){
            int sms = (int)((next_stats - ms_now_us())/1000);
            if (sms < wait_ms) wait_ms = sms;
        }
        if (wait_ms < 25) wait_ms = 25;           /* coalesce notify bursts */
        gen = events_wait(gen, wait_ms);
        if (g_stopping) break;

        /* detect an orderly close even while nothing is being pushed */
        char t[8]; int r = crecv(c, t, sizeof t, MSG_DONTWAIT);
        if (r == 0) break;
        if (ms_now_us() - last_write >= EVENTS_KEEPALIVE_MS*1000LL){
            if (csend(c, ": ping\n\n", 8) < 0) break;
            last_write = ms_now_us();
        }
    }
    }
out:
    clients_del(c->cid); c->cid = -1;
    __sync_fetch_and_sub(&g_nsse, 1);
    LOGI(MOD,"sse client disconnected (%d left)", g_nsse);
}
#endif /* USE_CONTROL */

#ifdef USE_CONTROL
/* ?name=1 */
static int qflag(const char *path, const char *name)
{
    const char *v = ms_qparam(path, name);
    return v && v[0] == '1';
}
#endif

/* extract ?chn=N from the request path; returns def if absent/invalid */
static int path_chn(const char *path, const ms_config *cfg, int def)
{
    const char *q = ms_qparam(path, "chn");
    /* enabled is restart-only -> boot snapshot (see config.h) */
    if (q){ int n=atoi(q); if(n>=0 && n<MS_MAX_VSTREAM && g_cfg_boot.video[n].enabled) return n; }
    return def;
}

/* serve the preview page with an MSE codec string derived from the live SPS */
static void serve_player(hconn *c, const char *path)
{
    const ms_config *cfg = c->cfg;
    int chn = path_chn(path, cfg, cfg->http_preview_chn);
    if (chn<0||chn>=MS_MAX_VSTREAM||!g_cfg_boot.video[chn].enabled) chn=0;  /* restart-only */

    char vcodec[48] = "avc1.640028";               /* High@4.0 fallback */
    /* only a cold hub needs the keyframe; a page load must not force one.
     * HEAD only probes: no encoder wake-up and no wait for the SPS. */
    if (!c->head) hub_request_idr_warmup(chn);
    for (int i=0;i<100;i++){
        vparam vp;
        if (hub_get_vparam(chn,&vp) && vparam_ready(&vp)){
            if (vp.codec==MS_VC_H264 && vp.sps_len>=4)
                snprintf(vcodec,sizeof vcodec,"avc1.%02X%02X%02X",vp.sps[1],vp.sps[2],vp.sps[3]);
            else if (vp.codec==MS_VC_H265) {
                /* derive from the real SPS profile_tier_level; keep the old
                 * guessed string only if the SPS isn't parseable yet */
                if (vparam_hevc_codecs(&vp, vcodec, sizeof vcodec) < 0)
                    snprintf(vcodec,sizeof vcodec,"hvc1.1.6.L123.B0");
            }
            break;
        }
        if (c->head) break;
        usleep(10000);
    }
    int acodec=MS_AC_NONE; hub_get_audio(&acodec,NULL,NULL);
    const char *aud = (acodec==MS_AC_AAC) ? ", mp4a.40.2" : "";

    /* embed mode: bare video to drop into an iframe (e.g. the thingino web UI).
     * No heading/chrome - the host page provides the surrounding UI. */
    int embed = (strstr(path,"embed") != NULL);

    char html[4096];
    int n = snprintf(html, sizeof html,
        "%s<body class=\"%s\">%s"
        "<div id=wrap><video id=v autoplay muted controls playsinline disableremoteplayback>"
        "</video><div id=msg></div></div>"
        "<script>const v=document.getElementById('v');"
        "const mime='video/mp4; codecs=\"%s%s\"';const src='/stream.mp4?chn=%d';%s",
        PLAYER_HEAD,
        embed?"embed":"",
        embed?"":"<h3>timps preview</h3>",
        vcodec, aud, chn, PLAYER_TAIL);
    if (n<0 || n>=(int)sizeof html){
        /* a truncated page is a page cut mid-<script>, not a smaller page:
         * the browser gets a dead player and no reason for it. Same rule as
         * the /control JSON above - never ship a corrupt body as 200. */
        http_send(c,"500 Internal Server Error","text/plain","player page too large",21);
        return;
    }
    http_send(c,"200 OK","text/html",html,n);
}

#ifdef USE_TLS
/* Give up on a connection before it has spoken a word of any protocol: the
 * three-step teardown conn_thread's `done:` label does, minus the TLS close
 * (there is no TLS connection yet on any path that calls this). */
static void conn_drop(hconn *c)
{
    preauth_put(c);
    ms_creg_del(&g_clientreg, c->slot);   /* before close(): fd reuse */
    close(c->fd);
    free(c);
    __sync_fetch_and_sub(&g_nconn, 1);
}

/* The first byte the client sent, LEFT IN THE SOCKET BUFFER (MSG_PEEK) so
 * whichever protocol path is chosen still reads the stream from its true
 * beginning. <0 = nothing arrived within wait_ms, or the peer went away;
 * wait_ms=0 asks without blocking at all. */
static int peek_first_byte(int fd, int wait_ms)
{
    struct pollfd p; p.fd = fd; p.events = POLLIN; p.revents = 0;
    int pr;
    do { pr = poll(&p, 1, wait_ms); } while (pr < 0 && errno == EINTR);
    if (pr <= 0) return -1;
    unsigned char b = 0;
    ssize_t r;
    do { r = recv(fd, &b, 1, MSG_PEEK); } while (r < 0 && errno == EINTR);
    if (r <= 0) return -1;                 /* r==0: POLLIN meant EOF */
    return (int)b;
}
#endif /* USE_TLS */

#if defined(USE_WEBRTC) || defined(USE_CONTROL)
/* Read a request body into the heap instead of the shared 4 KB stack buffer
 * conn_thread parses headers in. A real Chrome/Firefox SDP offer is 2.5-5 KB,
 * and a /control body must not depend on how many cookie bytes the browser
 * sent ahead of it. Same bounded-deadline read loop as the in-buffer path,
 * just targeting a malloc'd buffer. Returns the NUL-terminated body (caller
 * frees) or NULL with *status set to what to answer. */
#define WEBRTC_BODY_MAX 16384
#define CONTROL_BODY_MAX 8192
static char *read_body_heap(hconn *c, const char *buf, int n, const char **status, int max)
{
    const char *hdr_end = strstr(buf, "\r\n\r\n");
    if (!hdr_end) { *status = "400 Bad Request"; return NULL; }
    const char *body = hdr_end + 4;
    if (head_find(buf, body, "Transfer-Encoding:")) { *status = "411 Length Required"; return NULL; }
    const char *cl = head_find(buf, body, "Content-Length:");
    int clen = cl ? atoi(cl) : 0;
    if (clen <= 0)               { *status = "411 Length Required";   return NULL; }
    if (clen > max)              { *status = "413 Payload Too Large"; return NULL; }
    char *out = (char *)malloc((size_t)clen + 1);
    if (!out) { *status = "503 Service Unavailable"; return NULL; }
    int have = n - (int)(body - buf);
    if (have > clen) have = clen;
    if (have > 0) memcpy(out, body, (size_t)have);
    int64_t deadline = ms_now_us() + 5*1000000LL;
    while (have < clen) {
        int64_t left_us = deadline - ms_now_us();
        if (left_us <= 0) break;
#ifdef USE_TLS
        if (!(c->tls && ms_tls_pending((ms_tls_conn *)c->tls) > 0))
#endif
        {
            struct pollfd pfd; pfd.fd = c->fd; pfd.events = POLLIN; pfd.revents = 0;
            if (poll(&pfd, 1, (int)(left_us/1000)+1) <= 0) break;
        }
        int r = crecv_dl(c, out + have, clen - have);
        if (r < 0) break;
        have += r;
    }
    if (have < clen) { free(out); *status = "400 Bad Request"; return NULL; }
    out[clen] = 0;
    return out;
}
#endif

/* "METHOD SP target SP": 0 = ok, -2 = target too long, -1 = malformed (no
 * leading whitespace, no method longer than the buffer spilling into path) */
static int req_line(const char *b, char *m, size_t mcap, char *t, size_t tcap)
{
    size_t ml = strcspn(b, " \r\n");
    if (ml == 0 || ml >= mcap || b[ml] != ' ') return -1;
    const char *p = b + ml + 1;
    size_t tl = strcspn(p, " \r\n");
    if (tl == 0) return -1;
    if (tl >= tcap) return -2;
    memcpy(m, b, ml); m[ml] = 0;
    memcpy(t, p, tl); t[tl] = 0;
    return 0;
}

/* DNS-rebinding guard (auth_host_ok); loopback peers are on-device */
static int host_allowed(hconn *c, const char *buf)
{
    char hn[128];
    if (gethostname(hn, sizeof hn) != 0) hn[0] = 0;
    hn[sizeof hn - 1] = 0;
    if (auth_host_ok(buf, hn, c->cfg->http_allowed_hosts)) return 1;
    static ms_ratelog rl = MS_RATELOG_INIT;
    unsigned muted;
    if (ms_ratelog_due(&rl, &muted)) {
        char h[64] = "";
        auth_hdr_get(buf, "Host", h, sizeof h);
        LOGW(MOD,"refused Host \"%s\" (not this camera; add it to "
                 "http.allowed_hosts for a proxy) (%u more suppressed)", h, muted);
    }
    return 0;
}

static void *conn_thread(void *arg)
{
    hconn *c = (hconn*)arg;
    char *heap_body = NULL;       /* a /control body too big for buf */
    /* M-1: registered before the first blocking I/O of this connection (the
     * TLS handshake already is one), so httpd_stop() can reach it from here
     * on. Full registry -> -1 -> every ms_creg_* call below is a no-op. */
    c->slot = ms_creg_add(&g_clientreg, c->fd);
#ifdef USE_TLS
    /* http:// and https:// share ONE port, chosen PER CONNECTION by sniffing
     * the client's first byte rather than by configuration (http.https=1).
     * 0x16 is the TLS record type "handshake"; a plain HTTP client's first
     * byte is always a method letter - 'G', 'P', 'H', 'O', 'D' - so the
     * ambiguity that usually makes protocol sniffing a bad idea does not
     * arise here. thingino-motors' PTZ WebSocket listener (motor-ws.c) picks
     * ws:// vs wss:// on its single port exactly this way.
     *
     * Why sniff rather than let http.https pick one scheme for the whole port:
     * this port is not reached by a user typing a URL, it is reached by the
     * WebUI's preview page fetch()ing a stream from whatever scheme that page
     * itself was served over - and uhttpd's :80/:443 split is a SEPARATE
     * server whose scheme we do not control. A TLS-only :8880 then breaks
     * every http:// page (a self-signed cert cannot be click-through-trusted
     * for a subresource fetch - Safari just reports "Load failed"), and a
     * plaintext-only :8880 is mixed-content-blocked from an https:// page.
     * Serving both makes the page's scheme irrelevant, which is the only
     * arrangement that cannot be knocked over by the other server's config.
     *
     * http.https=2 keeps the old fail-closed behaviour as a deliberate opt-in
     * (see the semantics note in httpd_start): TLS mandatory, plaintext
     * refused. 1 means "TLS available here", not "TLS only".
     *
     * MSG_PEEK leaves the byte where it is, so both paths below read the
     * request/handshake from its true beginning. */
    if (c->tls_ctx) {
        int first = peek_first_byte(c->fd, MS_HTTP_SNIFF_MS);
        if (first < 0) {
            /* Connected and then said nothing (scanner, half-open probe,
             * slow-loris). Reclaimed here rather than after committing a
             * thread to a handshake or a header read. */
            LOGD(MOD,"client sent nothing within %d ms - dropping",
                 MS_HTTP_SNIFF_MS);
            conn_drop(c); return NULL;
        }
        if (first == 0x16) {
            /* HTTPS: run the TLS handshake before any request I/O. From here
             * on all reads/writes go through crecv/csend, which use c->tls
             * transparently. */
            c->tls = ms_tls_accept((ms_tls_ctx *)c->tls_ctx, c->fd);
            /* ms_tls_accept() already logged (and rate-limited) whatever was
             * worth logging; nothing useful can be said back to a peer that
             * is expecting TLS records. */
            if (!c->tls) { conn_drop(c); return NULL; }
        } else if (c->cfg->http_https >= 2) {
            /* Strict mode: TLS is mandatory on this port. Unlike the 503 in
             * accept_thread this CAN be said in plaintext usefully - the peer
             * demonstrably speaks it - so say why instead of just hanging up
             * on a connection an operator will otherwise have to tcpdump. */
            const char *r = "HTTP/1.1 426 Upgrade Required\r\n"
                            "Upgrade: TLS/1.2, HTTP/1.1\r\n"
                            "Connection: close\r\n"
                            "Access-Control-Allow-Origin: *\r\n"
                            "Content-Length: 14\r\n\r\nhttps required";
            net_sendall(c->fd, r, (int)strlen(r));
            LOGD(MOD,"plaintext request refused (http.https=2)");
            conn_drop(c); return NULL;
        }
        /* else: plain HTTP on a TLS-capable port - fall through, the peeked
         * byte is still the first thing the header loop below reads. */
    }
#endif
#ifdef USE_CONTROL
    char buf[4096];               /* room for a full nested /control JSON body */
#else
    char buf[1024];
#endif
    /* Accumulate until the header block is complete (CRLFCRLF), the buffer
     * fills, or a bounded deadline elapses. A single recv() can return a
     * partial request line/headers under TCP segmentation, TLS record
     * boundaries, or slow clients/proxies, which broke auth/path parsing
     * below (RTSP's client_thread already loops like this). The deadline
     * is needed here because these sockets carry no SO_RCVTIMEO: without
     * it, a client that trickles bytes in would park this thread forever
     * instead of just getting whatever arrived in the first read. */
    int n = 0;
    int64_t hdr_deadline = ms_now_us() + 5*1000000LL;
    for (;;) {
        int64_t left_us = hdr_deadline - ms_now_us();
        if (left_us <= 0) break;
#ifdef USE_TLS
        /* L7: bytes already decrypted into the TLS layer's buffer are
         * invisible to poll() on the raw fd - skip the wait when pending */
        if (!(c->tls && ms_tls_pending((ms_tls_conn *)c->tls) > 0))
#endif
        {
            struct pollfd pfd; pfd.fd = c->fd; pfd.events = POLLIN; pfd.revents = 0;
            int pr = poll(&pfd, 1, (int)(left_us/1000)+1);
            if (pr <= 0) break;                /* timeout or poll error */
        }
        int r = crecv_dl(c, buf+n, sizeof(buf)-1-n);
        if (r < 0) break;
        n += r;
        buf[n] = 0;
        if (strstr(buf,"\r\n\r\n") || n >= (int)sizeof(buf)-1) break;
    }
    if (n>0) {
        buf[n]=0;
        clients_agent_from(buf, c->ua, sizeof c->ua);
        char method[8], path[256];
        /* a target that does not fit is refused, not silently cut: the cut
         * copy would e.g. never match a Digest uri= */
        int rl = req_line(buf, method, sizeof method, path, sizeof path);
        if (rl == -2)
            http_send(c,"414 URI Too Long","text/plain","uri too long",12);
        else if (rl == 0 && !c->local && !host_allowed(c, buf))
            http_send(c,"421 Misdirected Request","text/plain","host not allowed",16);
        else if (rl == 0) {
            /* HEAD = GET semantics with the body suppressed everywhere
             * (http_send_ex + the per-handler checks below) */
            c->head = (strcmp(method,"HEAD")==0);
            /* /control + /events + media extras: CORS reflection + token
             * auth. tok_ok grants access to these paths ONLY (it is never
             * computed for others); everything else keeps the localhost/
             * Basic rules. /events and the media endpoints accept ?token=
             * because EventSource and <img>/<video src> cannot send custom
             * headers. */
            char cors[512]; cors[0]=0;
            int tok_ok = 0;
            int creds = c->cfg->http_user[0] || c->cfg->rtsp_user[0];
            c->mcors = creds || c->local;
#ifdef USE_CONTROL
            /* media endpoints: the /control token also unlocks VIEWING here
             * (never RTSP), so the thingino WebUI preview <img>/players can
             * load straight from this port without on-device proxy CGIs.
             * localhost and the open-when-no-user rule stay as they are. */
            /* NOTE: every alias the dispatcher below accepts must be listed
             * here, or that alias silently loses BOTH the ?token= unlock and
             * the CORS headers - "/mjpeg" did, so a valid token got a 401 on
             * it while "/stream.mjpeg" worked (docs promise identical rules). */
            int media = !strncmp(path,"/stream.mp4",11)   ||
                        !strncmp(path,"/snapshot.jpg",13) ||
                        !strncmp(path,"/stream.mjpeg",13) ||
                        !strncmp(path,"/mjpeg",6);
            if (media || !strncmp(path,"/control",8) || !strncmp(path,"/events",7)
#ifdef USE_BC_WS
                /* /talk needs the ?token= unlock for the same structural
                 * reason /events does: a browser's WebSocket constructor
                 * cannot set request headers, so "X-Timps-Token:" is not
                 * available to it and the query form is the only option. */
                || !strncmp(path,"/talk",5)
#endif
#ifdef USE_WEBRTC
                /* WHEP is a cross-origin fetch() from the WebUI page, and it
                 * is a POST with a body - so it needs both the CORS set and
                 * the ?token= unlock (a preflighted custom header works too,
                 * but the query form is what every other browser-facing
                 * endpoint here already uses). */
                || !strncmp(path,"/webrtc/",8)
#endif
               ) {
                /* also in a preflight: its URL carries the ?token= */
                tok_ok = http_check_token(c->cfg, buf, path);
                if (tok_ok) c->mcors = 1;
                int cors_ok = !media || c->mcors;
                if (cors_ok) http_cors(buf, cors, sizeof cors);
                if (!strcmp(method,"OPTIONS")) {
                    /* CORS preflight: answered before any auth - a preflight
                     * carries no credentials by design. 204, no body. */
                    /* Private Network Access: browsers enforcing the header
                     * form of PNA add Access-Control-Request-Private-Network
                     * when a fetch crosses into a more-private address space,
                     * and refuse the real request unless the preflight
                     * consents. Consent only for the camera's own pages
                     * (Origin host == Host) or a token holder: a remote page
                     * with default credentials must not be let in. Echoed
                     * only when asked for, never volunteered. */
                    const char *pna = "";
                    char pnaq[16];
                    if (cors_ok && (tok_ok || auth_origin_ok(buf)) &&
                        http_header(buf, "Access-Control-Request-Private-Network:",
                                    pnaq, sizeof pnaq) && !strcasecmp(pnaq,"true"))
                        pna = "Access-Control-Allow-Private-Network: true\r\n";
                    char r[768];
                    int rn = snprintf(r, sizeof r,
                        "HTTP/1.1 204 No Content\r\n%s%s"
                        "Content-Length: 0\r\nConnection: close\r\n\r\n", cors, pna);
                    csend(c, r, rn);
                    goto done;
                }
            }
#endif
            /* global gate: localhost, a valid token (tok_ok is only ever
             * set for /control, /events and the media endpoints), Digest
             * or Basic. The 401 offers Digest first (with a fresh tracked
             * nonce + qop="auth") and Basic second, so digest-capable
             * clients upgrade while plain Basic pollers keep working. */
            int stale = 0;
            if (!c->local && !tok_ok &&
                !http_check_auth(c->cfg, buf, method, path, c->peer.sin_addr.s_addr, &stale)) {
                /* only real credential failures feed the rate-limited
                 * brute-force report: a header-less request is the normal
                 * digest first round-trip, a stale nonce a normal retry */
                if (!stale && strcasestr(buf, "\nAuthorization:")) {
                    struct sockaddr_in pa; socklen_t pl = sizeof pa;
                    char ip[INET_ADDRSTRLEN] = "?";
                    if (getpeername(c->fd, (struct sockaddr*)&pa, &pl) == 0)
                        inet_ntop(AF_INET, &pa.sin_addr, ip, sizeof ip);
                    auth_fail_note(MOD, c->tls ? "https" : "http", ip);
                }
                char nonce[33];
                http_new_nonce(nonce, c->peer.sin_addr.s_addr);
                char r[1024];
                int rn = snprintf(r, sizeof r,
                    "HTTP/1.1 401 Unauthorized\r\n"
                    "WWW-Authenticate: Digest realm=\"" AUTH_REALM "\", "
                        "nonce=\"%s\", qop=\"auth\"%s\r\n"
                    "WWW-Authenticate: Basic realm=\"" AUTH_REALM "\"\r\n%s"
                    "Content-Length: 12\r\nConnection: close\r\n\r\n%s",
                    nonce, stale ? ", stale=true" : "", cors,
                    c->head ? "" : "Unauthorized");
                if (rn < (int)sizeof r) csend(c, r, rn);
                goto done;
            }
            preauth_put(c);
            /* CSRF: a browser re-sends cached Basic/Digest credentials on a
             * cross-site form POST, so only the token and localhost are
             * non-ambient. */
            if (!c->local && !tok_ok && !strcmp(method,"POST") && !auth_origin_ok(buf)) {
                LOGW(MOD,"refused cross-origin POST %.64s", path);
                http_send_ex(c,"403 Forbidden","text/plain",cors,"bad origin",10);
                goto done;
            }
            if (!strcmp(path,"/") || !strncmp(path,"/?",2) || !strncmp(path,"/index.html",11))
                serve_player(c, path);
            else if (!strncmp(path,"/stream.mp4",11))
                stream_mp4(c, path_chn(path, c->cfg, c->cfg->http_preview_chn));
            else if (!strncmp(path,"/snapshot.jpg",13))
                snapshot_jpg(c, jpeg_src_from_path(path, c->cfg));
            else if (!strncmp(path,"/stream.mjpeg",13)||!strncmp(path,"/mjpeg",6)){
                const char *b=ms_qparam(path,"boundary");
                stream_mjpeg(c, jpeg_src_from_path(path, c->cfg), b);
            }
#ifdef USE_CONTROL
            else if (!strncmp(path,"/control",8)) {
                /* live settings - allowed for: localhost (on-device bridge
                 * CGIs), a valid token (tok_ok, checked above), or configured
                 * credentials (Basic already enforced by the global gate) */
                const char *user = c->cfg->http_user[0] ? c->cfg->http_user
                                                        : c->cfg->rtsp_user;
                if (!c->local && !tok_ok && !user[0])
                    http_send_ex(c,"403 Forbidden","text/plain",cors,"local only",10);
                else if (strcmp(method,"GET") && !c->head && strcmp(method,"POST")) {
                    char hx[sizeof cors + 32];
                    snprintf(hx, sizeof hx, "Allow: GET, HEAD, POST\r\n%s", cors);
                    http_send_ex(c,"405 Method Not Allowed","text/plain",hx,"method not allowed",18);
                }
                else if (!strcmp(method,"GET") || c->head) {
                    /* HEAD previously fell into the POST branch below and
                     * ran control_apply_json("") - GET semantics instead */
                    /* GET /control?fields=1: the F_CTRL field-name inventory
                     * (see control_fields_json's doc comment in control.h) -
                     * a small, separate document from the main status dump
                     * below, so it gets its own (much smaller) heap buffer
                     * rather than sharing CONTROL_JSON_CAP. */
                    if (qflag(path, "fields")) {
                        #define CONTROL_FIELDS_CAP 8192
                        char *fj = (char *)malloc(CONTROL_FIELDS_CAP);
                        if (fj) {
                            int fn = control_fields_json(fj, CONTROL_FIELDS_CAP);
                            if (fn < 0) {
                                http_send_ex(c,"500 Internal Server Error","text/plain",
                                             cors,"fields json too large",21);
                            } else {
                                http_send_ex(c,"200 OK","application/json",cors,fj,fn);
                            }
                            free(fj);
                        } else {
                            http_send_ex(c,"503 Service Unavailable","text/plain",cors,"oom",3);
                        }
                        #undef CONTROL_FIELDS_CAP
                        goto control_get_done;
                    }
                    /* GET /control?clients=1: who streams what (clients.h),
                     * for the WebUI's client list. Own buffer like stats=1. */
                    if (qflag(path, "clients")) {
                        char *cj = (char *)malloc(CLIENTS_JSON_CAP);
                        if (cj) {
                            int cn = clients_json(cj, CLIENTS_JSON_CAP);
                            if (cn < 0)
                                http_send_ex(c,"500 Internal Server Error","text/plain",
                                             cors,"clients json too large",22);
                            else
                                http_send_ex(c,"200 OK","application/json",cors,cj,cn);
                            free(cj);
                        } else {
                            http_send_ex(c,"503 Service Unavailable","text/plain",cors,"oom",3);
                        }
                        goto control_get_done;
                    }
                    /* GET /control?stats=1: the WebUI stats card's slow path
                     * (control.h). Same own-small-buffer treatment as
                     * fields=1 - the point of the endpoint is to not pay for
                     * the full snapshot on a 5 s poll. */
                    if (qflag(path, "stats")) {
                        #define CONTROL_STATS_CAP 1024
                        char *sj = (char *)malloc(CONTROL_STATS_CAP);
                        if (sj) {
                            int sn = control_stats_json(sj, CONTROL_STATS_CAP);
                            if (sn < 0)
                                http_send_ex(c,"500 Internal Server Error","text/plain",
                                             cors,"stats json too large",20);
                            else
                                http_send_ex(c,"200 OK","application/json",cors,sj,sn);
                            free(sj);
                        } else {
                            http_send_ex(c,"503 Service Unavailable","text/plain",cors,"oom",3);
                        }
                        #undef CONTROL_STATS_CAP
                        goto control_get_done;
                    }
                    /* GET /control?dn_history=1[&last=N|&since=S][&max=N]:
                     * the daynight tuning series (control.h). Same
                     * own-small-buffer treatment as fields=1 above - it has
                     * nothing to do with the status dump and sizing them
                     * together would make every plain GET pay for it. */
                    if (qflag(path, "dn_history")) {
                        const char *q;
                        unsigned since = 0;
                        int last = 0, max = DN_HISTORY_MAX_ROWS;
                        if ((q = ms_qparam(path, "since")))
                            since = (unsigned)strtoul(q, NULL, 10);
                        if ((q = ms_qparam(path, "last")))
                            last = (int)strtol(q, NULL, 10);
                        if ((q = ms_qparam(path, "max")))
                            max = (int)strtol(q, NULL, 10);
                        /* worst-case row "[172800,1000000,1000000,255,100,1],"
                         * is 35 B; 48 leaves room and the envelope is small */
                        #define DN_HIST_CAP (DN_HISTORY_MAX_ROWS*48 + 512)
                        char *hj = (char *)malloc(DN_HIST_CAP);
                        if (hj) {
                            int hn = control_dn_history_json(hj, DN_HIST_CAP,
                                                             since, last, max);
                            if (hn == -2)
                                http_send_ex(c,"503 Service Unavailable","text/plain",cors,"oom",3);
                            else if (hn < 0)
                                http_send_ex(c,"500 Internal Server Error","text/plain",
                                             cors,"history json too large",22);
                            else
                                http_send_ex(c,"200 OK","application/json",cors,hj,hn);
                            free(hj);
                        } else {
                            http_send_ex(c,"503 Service Unavailable","text/plain",cors,"oom",3);
                        }
                        #undef DN_HIST_CAP
                        goto control_get_done;
                    }
                    /* worst case: caps + full image/audio/sensor blocks +
                     * 2 full video stream blocks + 2 per-stream OSD sets
                     * (2 x 8 items) with long texts + the motion status
                     * (up to MOTION_MAX_CELLS "active" entries). Heap, not
                     * stack: this buffer would otherwise sit in every
                     * conn_thread's frame, which is tight on small embedded
                     * libc thread-stack defaults.
                     * +4K headroom for "last_errors" (16 modules x ~190 B
                     * worst case, log.c) + queue_drops/record error fields. */
                    #define CONTROL_JSON_CAP 22528
                    char *js = (char *)malloc(CONTROL_JSON_CAP);
                    if (js) {
                        int jn = control_get_json(js, CONTROL_JSON_CAP);
                        if (jn < 0) {
                            /* buffer overflow: js holds a truncated, invalid-
                             * JSON prefix. Never ship that as 200 - tell the
                             * client generation failed so it can retry/alert
                             * rather than choke on corrupt data silently. */
                            http_send_ex(c,"500 Internal Server Error","text/plain",
                                         cors,"control json too large",22);
                        } else {
                            http_send_ex(c,"200 OK","application/json",cors,js,jn);
                        }
                        free(js);
                    } else {
                        http_send_ex(c,"503 Service Unavailable","text/plain",cors,"oom",3);
                    }
                    #undef CONTROL_JSON_CAP
                    control_get_done: ;
                } else {
                    char *body = strstr(buf,"\r\n\r\n");
                    if (body) {
                        body += 4;
                        /* body may arrive split: finish per Content-Length */
                        int have = n - (int)(body - buf), clen = 0;
                        /* Found by review: chunked bodies were previously read
                         * as raw bytes (chunk-size lines/CRLF framing
                         * included) and handed straight to the JSON scanner
                         * below, which looks for quoted names anywhere in the
                         * string rather than requiring well-formed JSON - a
                         * chunk boundary landing mid-key/value gave undefined
                         * results instead of a clear error. This server never
                         * proxies the body anywhere, so there's no request-
                         * smuggling angle to a second hop, but silently
                         * mis-parsing is still worse than saying so. No
                         * decoder exists here, so reject rather than guess.
                         *
                         * head_find() scopes it to header line starts: buf
                         * already holds whatever body bytes arrived in the
                         * same read, and the string inside the JSON (an OSD
                         * text, say) or inside another header's value must
                         * not 411 a well-formed request. */
                        if (head_find(buf, body, "Transfer-Encoding:")) {
                            http_send_ex(c,"411 Length Required","text/plain",cors,
                                        "Transfer-Encoding not supported, use Content-Length",51);
                            goto done;
                        }
                        /* Header-scoped like the Transfer-Encoding check
                         * above, and it matters more here: an unscoped scan
                         * finds a match INSIDE the JSON
                         * whenever the request carries no real Content-Length
                         * header, and then atoi()s whatever digits follow it in
                         * the body. Body content would be deciding the declared
                         * length of the body - a big number 413s a request the
                         * server was about to handle, and a small one truncates
                         * the JSON at that offset (body[clen]=0 below), so a
                         * mangled prefix gets applied and the rest silently
                         * vanishes. With the scope, a missing header means
                         * clen stays 0, which is exactly what a request that
                         * genuinely has no Content-Length already got. */
                        const char *cl = head_find(buf, body, "Content-Length:");
                        if (cl) clen = atoi(cl);
                        /* how many body bytes this fixed buffer can hold
                         * alongside the headers already consumed. A clen
                         * bigger than that used to get silently clamped and
                         * the truncated prefix applied as if it were the
                         * whole JSON - some keys take effect, others in the
                         * dropped tail just vanish, yet the client still
                         * gets 200 OK. Reject loudly instead. */
                        int cap = (int)sizeof(buf) - 1 - (int)(body - buf);
                        /* a negative Content-Length (e.g. "-1") used to slip
                         * past this guard entirely (clen > cap is false for
                         * any negative clen against a positive cap) */
                        if (clen < 0 || clen > CONTROL_BODY_MAX) {
                            http_send_ex(c,"413 Payload Too Large","text/plain",cors,
                                        "body too large",14);
                            goto done;
                        }
                        /* long headers (cookies) leave too little room in buf */
                        if (clen > cap) {
                            const char *st = "400 Bad Request";
                            heap_body = read_body_heap(c, buf, n, &st, CONTROL_BODY_MAX);
                            if (!heap_body) {
                                static const char bt[] = "{\"ok\":false,\"reason\":\"body_truncated\"}";
                                if (!strncmp(st, "503", 3))
                                    http_send_ex(c,st,"text/plain",cors,"oom",3);
                                else
                                    http_send_ex(c,"400 Bad Request","application/json",cors,
                                                 bt,(int)sizeof bt - 1);
                                goto done;
                            }
                            body = heap_body;
                            have = clen;
                        }
                        /* H2: same bounded-deadline poll as the header
                         * phase above - without it a client announcing a
                         * Content-Length but never sending the body parked
                         * this thread in recv() indefinitely */
                        int64_t body_deadline = ms_now_us() + 5*1000000LL;
                        while (have < clen && n < (int)sizeof(buf)-1) {
                            int64_t left_us = body_deadline - ms_now_us();
                            if (left_us <= 0) break;
#ifdef USE_TLS
                            /* L7: see the header loop */
                            if (!(c->tls && ms_tls_pending((ms_tls_conn *)c->tls) > 0))
#endif
                            {
                                struct pollfd pfd;
                                pfd.fd = c->fd; pfd.events = POLLIN; pfd.revents = 0;
                                if (poll(&pfd, 1, (int)(left_us/1000)+1) <= 0) break;
                            }
                            int r = crecv_dl(c, buf+n, sizeof(buf)-1-n);
                            if (r < 0) break;
                            n += r; have += r; buf[n] = 0;
                        }
                        /* Found by review: Content-Length was validated above
                         * but never actually ENFORCED as the boundary of what
                         * belongs to this request - buf[n]=0 above terminates
                         * at however many bytes a single write happened to
                         * deliver, which can be more than clen (a misdeclared
                         * length, or bytes from an attempted pipelined second
                         * request despite this server always answering
                         * Connection: close). Those extra bytes were still
                         * inside control_apply_json()'s scanned range, since
                         * its hand-rolled parser looks for quoted names
                         * anywhere in the string rather than requiring a
                         * single well-formed top-level object. Only trim when
                         * the declared length was actually reached - a short
                         * read (have < clen, already truncated by the
                         * deadline above) is a separate, pre-existing
                         * condition this isn't meant to paper over. */
                        if (have < clen) {
                            /* deadline or peer close: never apply a prefix */
                            static const char bt[] = "{\"ok\":false,\"reason\":\"body_truncated\"}";
                            http_send_ex(c,"400 Bad Request","application/json",cors,
                                         bt,(int)sizeof bt - 1);
                            goto done;
                        }
                        body[clen] = 0;
                    }
                    /* The old code answered {"ok":true} 200 to everything -
                     * garbage, truncated JSON, unknown keys and real writes
                     * alike - so no client could tell a typo from a write, and
                     * no test could fail. Report what actually happened:
                     *   400 - the body was not a JSON object at all
                     *   422 - it parsed, but carried no field this build knows
                     *         (typo, wrong section, or a key gated out of this
                     *         build); nothing was applied
                     *   409 - it parsed and every field in it WAS known, but
                     *         every one of them was refused (bad value, or a
                     *         command that failed); nothing was applied
                     *   200 - at least one known field was applied
                     *   503 - the daemon could not allocate to service it
                     *
                     * 422 used to cover BOTH of the middle two, and those are
                     * opposite instructions to the client. "no field this build
                     * knows" says: your key names are wrong for THIS binary -
                     * check spelling, or check whether the feature is compiled
                     * in at all (the fleet's two builds differ - see the tls
                     * block in GET /control). "every field was refused" says:
                     * your key names were right and the daemon understood you,
                     * the VALUES are the problem - re-send with valid ones. A
                     * client that retried the first case unchanged would loop
                     * forever; a client that went hunting for a missing build
                     * feature in the second would be chasing nothing. Same
                     * status code, so neither could be automated.
                     *
                     * WHICH meaning kept 422 was decided by the installed base,
                     * not by taste. The 409 case is the newer one (its counter,
                     * cr.rejected, only started being reachable when values
                     * began being refused outright), while "unknown field ->
                     * 422" is what is already asserted on deployed cameras -
                     * thingino's timps-selftest.sh probes an unknown key and
                     * FAILS the camera on anything but 422, and the WebUI's
                     * timps-api.js prints its "no setting in this request is
                     * known to this timps build" message on a 422 whose
                     * rejected==0. Moving THAT to a new code would have turned
                     * every fielded selftest red for a purely cosmetic gain.
                     * Moving the value-refusal case instead costs only the
                     * rejected>0 branch of that same WebUI message, which
                     * degrades to the generic "timps /control HTTP 409" line
                     * until the WebUI is updated - a worse sentence, not a
                     * broken client. 409 Conflict: a 4xx (client must change
                     * something), not retryable as-is, and not already spoken
                     * by this endpoint.
                     *
                     * "reason" is the fix for the next client, so it never has
                     * to infer any of this from the status line. Emitted only
                     * on the error answers: a 200 body stays byte-for-byte what
                     * it was, and this is the hot path a dragged slider posts on.
                     *
                     * "accepted" counts applied fields INCLUDING no-op rewrites,
                     * so re-posting the current value is a success, not a
                     * silent failure. Clamped writes count as accepted too -
                     * clamping is the documented contract, not an error. */
                    ctrl_result cr;
                    int prc = control_apply_json(body ? body : "", &cr);
                    const char *st, *reason;
                    if (prc == -4)                              { st = "503 Service Unavailable"; reason = "busy"; }
                    else if (prc == -3)                         { st = "503 Service Unavailable"; reason = "shutting_down"; }
                    else if (prc == -2)                          { st = "503 Service Unavailable"; reason = "oom"; }
                    else if (prc != 0)                          { st = "400 Bad Request";         reason = "not_json"; }
                    else if (cr.accepted == 0 && cr.rejected>0) { st = "409 Conflict";            reason = "values_rejected"; }
                    else if (cr.accepted == 0 && cr.uns_n>0)    { st = "422 Unprocessable Content"; reason = "not_supported_on_soc"; }
                    else if (cr.accepted == 0)                  { st = "422 Unprocessable Content"; reason = "unknown_fields"; }
                    else                                        { st = "200 OK";                  reason = NULL; }
                    /* "deferred"/"deferred_keys": changed video/sensor
                     * fields that were persisted but did not reach the
                     * running pipeline - they apply on the next restart
                     * (control.h). The count is always exact; the key list
                     * can overflow its buffer (deferred_truncated), the
                     * same contract as applied/truncated. */
                    /* "ignored": field names the body carried that this build
                     * does not apply (control.h). Purely informational - it
                     * changes no count and nothing about what was applied - and
                     * it exists because a request mixing one good key with one
                     * typo used to answer 200 accepted:1 and drop the typo
                     * silently; only an ALL-unknown body was visible, as 422.
                     * Same overflow contract as applied/deferred_keys. */
#ifdef USE_WEBTORRENT
                    char rb[sizeof cr.echo + sizeof cr.defer + sizeof cr.ign +
                            sizeof cr.uns + sizeof cr.err + sizeof cr.wt + 512];
#else
                    char rb[sizeof cr.echo + sizeof cr.defer + sizeof cr.ign +
                            sizeof cr.uns + sizeof cr.err + 512];
#endif
                    int rn = snprintf(rb, sizeof rb,
                        "{\"ok\":%s,\"accepted\":%d,\"changed\":%d,"
                        "\"rejected\":%d,\"not_persisted\":%d,\"pending\":%d,"
                        "\"deferred\":%d,\"deferred_keys\":[%s]%s,"
                        "\"ignored\":[%s]%s,"
                        "\"unsupported\":[%s]%s,"
                        "%s%s%s%s"
                        "\"applied\":{%s}%s%s%s%s}",
                        (prc==0 && cr.accepted>0) ? "true" : "false",
                        cr.accepted, cr.changed, cr.rejected, cr.not_persisted,
                        prc==0 ? cr.pending : 0,
                        prc==0 ? cr.deferred : 0,
                        prc==0 ? cr.defer : "",
                        (prc==0 && !cr.defer_full) ? ",\"deferred_truncated\":true" : "",
                        prc==0 ? cr.ign : "",
                        (prc==0 && !cr.ign_full) ? ",\"ignored_truncated\":true" : "",
                        prc==0 ? cr.uns : "",
                        (prc==0 && cr.uns_n>0) ? ",\"unsupported_reason\":\"not supported on this SoC\"" : "",
                        (prc==0 && cr.err_n>0) ? "\"errors\":{" : "",
                        prc==0 && cr.err_n>0 ? cr.err : "",
                        (prc==0 && cr.err_n>0) ? "}," : "",
                        (prc==0 && cr.err_n>0 && !cr.err_full) ? "\"errors_truncated\":true," : "",
                        prc==0 ? cr.echo : "",
                        (prc==0 && !cr.echo_full) ? ",\"truncated\":true" : "",
                        reason ? ",\"reason\":\"" : "", reason ? reason : "",
                        reason ? "\"" : "");
#ifdef USE_WEBTORRENT
                    /* share/rotate: key + link, only to this authorized caller */
                    if (prc == 0 && cr.wt[0] && rn > 0 && rn < (int)sizeof rb)
                        rn += snprintf(rb + rn - 1, sizeof rb - (size_t)rn + 1,
                                       ",\"webtorrent\":%s}", cr.wt) - 1;
#endif
                    if (rn < 0 || rn >= (int)sizeof rb) {
                        LOGW(MOD,"/control reply too large (%d)", rn);
                        st = "500 Internal Server Error";
                        rn = snprintf(rb, sizeof rb, "{\"ok\":false,\"reason\":\"reply_too_large\"}");
                    }
                    /* prc==0: a change was actually applied/persisted -
                     * bracket the write so control_quiesce() can wait for it
                     * instead of httpd_stop()'s post-quiesce connection-wake
                     * cutting it off underneath an already-successful apply
                     * (see control_response_begin()'s comment in control.h). */
                    if (prc == 0) control_response_begin();
                    http_send_ex(c,st,"application/json",cors,rb,rn);
                    if (prc == 0) control_response_end();
#ifdef USE_WEBTORRENT
                    if (cr.wt[0]) { wt_wipe(rb, sizeof rb); wt_wipe(cr.wt, sizeof cr.wt); }
#endif
                }
            }
            else if (!strncmp(path,"/events",7)) {
                /* SSE push stream - same access rules as /control:
                 * localhost, a valid token (tok_ok; EventSource passes it
                 * as ?token=), or configured credentials (Basic already
                 * enforced by the global gate) */
                const char *user = c->cfg->http_user[0] ? c->cfg->http_user
                                                        : c->cfg->rtsp_user;
                if (!c->cfg->events_enabled)
                    http_send_ex(c,"404 Not Found","text/plain",cors,"disabled",8);
                else if (!c->local && !tok_ok && !user[0])
                    http_send_ex(c,"403 Forbidden","text/plain",cors,"local only",10);
                else
                    events_stream(c, path, cors);
            }
#ifdef USE_BC_WS
            else if (!strncmp(path,"/talk",5)) {
                /* Browser-microphone backchannel - same access rules as
                 * /events: localhost, a valid token (tok_ok; a WebSocket can
                 * only pass it as ?token=, exactly like EventSource), or
                 * configured credentials (already enforced by the global
                 * gate above). talk_ws.c relies on this: it authenticates
                 * nothing itself. */
                const char *user = c->cfg->http_user[0] ? c->cfg->http_user
                                                        : c->cfg->rtsp_user;
                /* live-writable via /control: one read under the lock */
                config_str_lock();
                int talk_ws = c->cfg->audio.talk_ws;
                config_str_unlock();
                if (!talk_ws || !bc_available())
                    http_send_ex(c,"404 Not Found","text/plain",cors,"disabled",8);
                else if (!c->tls && talk_ws < 2)
                    /* audio.talk_ws=1 (the historical "on") is strict:
                     * getUserMedia() is refused outside a secure context, so
                     * a browser on a plaintext listener could normally never
                     * have obtained a microphone to send in the first place.
                     * Say so instead of upgrading a connection that cannot
                     * work. audio.talk_ws=2 opts out of that check for
                     * operators who grant the origin a secure context by hand
                     * (e.g. Chrome's unsafely-treat-insecure-origin-as-secure)
                     * - talk_ws_serve() takes a NULL tls and speaks plain
                     * ws:// just fine. */
                    http_send_ex(c,"426 Upgrade Required","text/plain",cors,"tls required",12);
                else if (!c->local && !tok_ok && !user[0])
                    http_send_ex(c,"403 Forbidden","text/plain",cors,"local only",10);
                else
                    talk_ws_serve(c->fd, c->tls, buf, n, path);
            }
#endif
#ifdef USE_WEBRTC
            else if (!strncmp(path,"/webrtc/whep",12)) {
                /* Same access rules as /control: localhost, a valid token, or
                 * configured credentials (the global gate already enforced
                 * Basic/Digest). webrtc.c authenticates nothing itself. */
                const char *user = c->cfg->http_user[0] ? c->cfg->http_user
                                                        : c->cfg->rtsp_user;
                /* Split from webrtc_available()'s plain 404 below: this build
                 * has USE_WEBRTC (the route exists at all, unlike on a build
                 * without it - that case never reaches this branch, it hits
                 * the generic 404 for an unknown path instead), it is just
                 * turned off by config. A client can tell "built in, disabled"
                 * from "not built" apart without parsing the body. */
                if (!c->cfg->webrtc_enabled)
                    http_send_ex(c,"503 Service Unavailable","text/plain",cors,"webrtc.enabled=0",16);
                else if (!webrtc_available())
                    http_send_ex(c,"404 Not Found","text/plain",cors,"disabled",8);
                else if (!c->tls && c->tls_ctx && c->cfg->webrtc_enabled < 2)
                    /* The offer carries the fingerprint we hold the peer to and
                     * the answer carries our ICE password, so a rewritten POST
                     * hands the whole session to whoever rewrote it - the media
                     * is encrypted to keys this exchange agrees on. /talk 426s
                     * plaintext the same way (audio.talk_ws), and webrtc.enabled=2
                     * is the same deliberate opt-out.
                     * Unlike /talk this also tests c->tls_ctx: a WHEP playback
                     * session needs no secure context to work in a browser, so
                     * refusing one on a port where the operator never configured
                     * TLS would only break a working setup. Where TLS IS
                     * configured on this very port, a plaintext POST is a
                     * downgrade, not a deployment choice. */
                    http_send_ex(c,"426 Upgrade Required","text/plain",cors,"tls required",12);
                else if (!c->local && !tok_ok && !user[0])
                    http_send_ex(c,"403 Forbidden","text/plain",cors,"local only",10);
                else if (!strcmp(method,"DELETE")) {
                    /* WHEP teardown: the id is the tail of the Location the
                     * 201 handed out. A bare /webrtc/whep DELETE addresses no
                     * session, and a query string is not part of the id. */
                    char sid[64] = "";
                    if (path[12] == '/') {
                        int i = 0;
                        const char *q = path + 13;
                        while (q[i] && q[i] != '?' && q[i] != '/' &&
                               i < (int)sizeof(sid)-1) { sid[i] = q[i]; i++; }
                        sid[i] = 0;
                    }
                    if (webrtc_delete(sid) == 200)
                        http_send_ex(c,"200 OK","text/plain",cors,"closed",6);
                    else
                        http_send_ex(c,"404 Not Found","text/plain",cors,
                                     "no such session",15);
                }
                else if (strcmp(method,"POST"))
                    http_send_ex(c,"405 Method Not Allowed","text/plain",cors,"POST or DELETE",14);
                else if (path[12] && path[12] != '?')
                    /* POST addresses the endpoint itself, never a session id */
                    http_send_ex(c,"404 Not Found","text/plain",cors,"not found",9);
                else {
                    const char *st = "400 Bad Request";
                    char *offer = read_body_heap(c, buf, n, &st, WEBRTC_BODY_MAX);
                    if (!offer) {
                        http_send_ex(c,st,"text/plain",cors,"bad offer",9);
                    } else {
                        /* our host candidate is the address this client
                         * reached us on - the trick gen_sdp() already uses */
                        char ip[INET_ADDRSTRLEN] = "0.0.0.0";
                        struct sockaddr_in loc; socklen_t ll = sizeof loc;
                        if (getsockname(c->fd,(struct sockaddr*)&loc,&ll)==0)
                            inet_ntop(AF_INET,&loc.sin_addr,ip,sizeof ip);
                        /* a malformed ?chn= must not quietly become
                         * webrtc.channel: map it out of range -> 400 */
                        const char *cq = ms_qparam(path, "chn");
                        int rchn = -1;
                        if (cq) {
                            long v = (cq[0] >= '0' && cq[0] <= '9')
                                     ? strtol(cq, NULL, 10) : MS_MAX_VSTREAM;
                            rchn = v > MS_MAX_VSTREAM ? MS_MAX_VSTREAM : (int)v;
                        }
                        /* The answer carries an fmtp with sprop-parameter-sets
                         * and now repeats the ICE/DTLS block per bundled
                         * m-section, so it is a few KB, not a few hundred
                         * bytes. webrtc_whep() 500s rather than truncate. */
                        char *ansbuf = (char*)malloc(8192);
                        char sid[33] = "";
                        int rc = ansbuf ? webrtc_whep(offer, ip, rchn, c->ua, ansbuf,
                                                      8192, sid, sizeof sid) : 503;
                        if (rc == 201) {
                            char extra[768];
                            snprintf(extra, sizeof extra,
                                "%sLocation: /webrtc/whep/%s\r\n"
                                "Access-Control-Expose-Headers: Location\r\n",
                                cors, sid);
                            http_send_ex(c,"201 Created","application/sdp",extra,
                                         ansbuf,(int)strlen(ansbuf));
                        } else if (rc == 400)
                            http_send_ex(c,"400 Bad Request","text/plain",cors,
                                         "unsupported offer",17);
                        else if (rc == 404)
                            http_send_ex(c,"404 Not Found","text/plain",cors,"disabled",8);
                        else if (rc == 503)
                            http_send_ex(c,"503 Service Unavailable","text/plain",cors,"busy",4);
                        else
                            http_send_ex(c,"500 Internal Server Error","text/plain",
                                         cors,"answer failed",13);
                        free(ansbuf);
                        free(offer);
                    }
                }
            }
#endif
#endif
            else
                http_send(c,"404 Not Found","text/plain","not found",9);
        } else
            http_send(c,"400 Bad Request","text/plain","bad request",11);
    }
done:
    free(heap_body);
#ifdef USE_TLS
    if (c->tls) ms_tls_close((ms_tls_conn *)c->tls);
#endif
    /* M-1: unregister BEFORE close() - once closed, this fd number can be
     * handed to another accept(), and httpd_stop() must never shutdown() a
     * reused fd (same rule as rtsp.c's registry). */
    preauth_put(c);
    ms_creg_del(&g_clientreg, c->slot);
    close(c->fd);
    free(c);
    __sync_fetch_and_sub(&g_nconn, 1);
    return NULL;
}

static void *accept_thread(void *arg)
{
    httpd *h = (httpd*)arg;
    LOGI(MOD,"listening on port %d", h->cfg->http_port);
    while (h->run) {
        struct sockaddr_in peer; socklen_t pl=sizeof peer;
        int fd = net_accept_cloexec(h->lfd,(struct sockaddr*)&peer,&pl);
        if (fd<0){
            if (h->run) { net_accept_warn(MOD, h->cfg->http_port, errno); usleep(50000); }
            continue;
        }
        /* H2: bounded I/O - a silent client (or one that stops reading) must
         * time out in recv()/send() instead of pinning this slot's thread
         * forever; streaming clients read continuously and never trip these */
        net_set_timeouts(fd, 30, 15);
        /* live media is latency-sensitive: without TCP_NODELAY, Nagle holds a
         * small fMP4 fragment until the previous one is ACKed, which combined
         * with client delayed-ACK adds tens to ~200 ms per fragment. The RTSP
         * path already sets this (rtsp.c); each fragment is one send() here so
         * the syscall-batching tradeoff that made RTSP interleave carefully
         * does not apply. */
        net_set_nodelay(fd);
        /* a dead /events or stream peer must not hold its thread for the
         * ~15 min of TCP retransmits */
        net_set_keepalive(fd, 20, 5, 4);
        net_set_user_timeout(fd, 45000);
        int local = ((ntohl(peer.sin_addr.s_addr) & 0xFF000000u) == 0x7F000000u);
        char why[96] = "";
        int counted = 0;
        /* global connection cap: each client costs a thread + queue */
        if (g_nconn >= HTTP_MAX_CLIENTS) {
            /* free a slot held by a stale unauthenticated connection: this
             * client's retry gets it */
            int ev = ms_peercap_evict(&g_preauth);
            snprintf(why, sizeof why, "connection limit (%d) reached%s", HTTP_MAX_CLIENTS,
                     ev ? ", oldest unauthenticated connection dropped" : "");
        }
        else if (!local && !(counted = ms_peercap_take(&g_preauth, peer.sin_addr.s_addr, fd,
                      g_nconn >= HTTP_MAX_CLIENTS/2 ? HTTP_PREAUTH_PER_PEER : 0)))
            snprintf(why, sizeof why, "too many unauthenticated connections from one peer");
        if (why[0]) {
            /* The cap is checked BEFORE the TLS handshake - deliberately, since
             * the whole point is to spend nothing on a client we are turning
             * away. But that means this plaintext 503 used to be written onto a
             * socket where the peer is mid-ClientHello and expects a
             * ServerHello: to a TLS client it is not a status at all, just a
             * malformed record, so it aborts the connection. The browser then
             * cannot tell "camera busy, retry" from "TLS is broken" - and the
             * preview page's own careful `res.status >= 500 -> retry` handling
             * never fires, because there is no parseable status to see.
             * So: only speak plaintext HTTP to a peer that is itself speaking
             * plaintext. To a TLS one, close instead. A bare close is still a poor
             * signal, but it is an honest transport-level refusal rather than a
             * protocol violation that masquerades as a TLS fault. Doing better
             * (a real 503 inside TLS) means completing a handshake purely to
             * say "busy", which spends exactly the CPU and the slot this cap
             * exists to protect. */
            int speak_plain = 1;
#ifdef USE_TLS
            if (h->tls_ctx) {
                /* The port now serves BOTH schemes (see conn_thread's sniff),
                 * so "is the listener plaintext?" no longer has one answer -
                 * only this connection does. Ask the same question the sniff
                 * asks, but WITHOUT waiting: a rejection path must not park
                 * the accept loop on a peer that has not spoken yet. A client
                 * that has already sent its ClientHello (the common case -
                 * the cap is hit under load, when data is in flight) gets the
                 * honest bare close; one that has sent nothing yet falls back
                 * to the plaintext 503, which is what this port did for every
                 * client before TLS was an option and is the right guess for
                 * the browser this cap exists to keep informed. */
                int first = peek_first_byte(fd, 0);
                speak_plain = (first != 0x16 && h->cfg->http_https < 2);
            }
#endif
            if (speak_plain) {
                /* Every other response path (2xx/4xx and the OPTIONS
                 * preflight, see http_cors()/MEDIA_CORS) sends
                 * Access-Control-Allow-Origin - this early cap rejection
                 * is the one place that didn't, since it fires before
                 * per-request CORS handling even starts. Without it a
                 * same-origin-but-different-port page (the normal
                 * preview.html:80 -> timpsd:8880 split) sees a CORS
                 * failure instead of the real 503, so its >=500 retry
                 * logic never triggers and the stream stays dead. */
                const char *r="HTTP/1.1 503 Service Unavailable\r\n"
                              "Access-Control-Allow-Origin: *\r\n"
                              "Content-Length: 4\r\nConnection: close\r\n\r\nbusy";
                net_sendall(fd, r, (int)strlen(r));
            }
            close(fd);
            reject_warn(why, &peer);
            continue;
        }
        hconn *c = (hconn*)calloc(1,sizeof(hconn));
        if (!c){
            ms_peercap_put(&g_preauth, counted);
            close(fd); continue;
        }
        c->fd=fd; c->cfg=h->cfg; c->slot=-1;   /* real slot assigned in conn_thread */
        c->peer=peer; c->cid=-1; c->preauth=counted;
        /* loopback (127.0.0.0/8) clients skip auth: the local web UI must always
         * be able to reach the streamer, external clients still need the
         * password. This replaces prudynt's "web UI auth key". */
        c->local = local;
        c->tls_ctx = h->tls_ctx;   /* NULL unless http.https (USE_TLS) */
        __sync_fetch_and_add(&g_nconn, 1);
        pthread_t t;
        if (ms_thread_create(&t,MS_STACK_CONN,conn_thread,c)==0) pthread_detach(t);
        else { preauth_put(c); close(fd); free(c); __sync_fetch_and_sub(&g_nconn, 1); }
    }
    return NULL;
}

httpd *httpd_start(const ms_config *cfg)
{
    httpd *h = (httpd*)calloc(1,sizeof(*h));
    if (!h) return NULL;
    h->cfg=cfg;
#ifdef USE_CONTROL
    g_start_us = ms_now_us();          /* uptime base for /events stats */
#endif
    /* TLS FIRST, before the listener exists. HTTPS here is not a second port
     * the way RTSPS is (rtsp.c opens its own rtsp.tls_port and losing it
     * leaves plain RTSP exactly as plain as it always was) - it is the SAME
     * port, serving both schemes, picked per connection (conn_thread).
     *
     * http.https SEMANTICS (tri-state, and 1 changed meaning in v1.9.11):
     *   0 = plaintext only. No TLS context, no sniff, byte-identical to what
     *       this port always did.
     *   1 = BOTH. TLS is available on this port and a client that starts a
     *       TLS handshake gets it; a plain HTTP client is still served.
     *       Previously 1 meant TLS-ONLY, which made the preview unreachable
     *       from any WebUI page served over the other scheme - see the long
     *       note in conn_thread for why sniffing beats picking one.
     *   2 = TLS only, plaintext refused with a 426. The old meaning of 1,
     *       kept as a deliberate opt-in for operators who want no plaintext
     *       on this port at all.
     * Anything > 0 builds the context, so the fail-closed rule below is
     * unchanged for both on-values.
     *
     * Falling back to plaintext when TLS was ASKED FOR but could not be built
     * is a different thing entirely from serving plaintext alongside a
     * working TLS listener: it hands every Basic-Auth header and http.token
     * to anyone on the network on the very port the operator configured
     * http.https to protect, announced by one LOGE at boot and nothing
     * afterwards. Some of these cameras are in bedrooms. So: requested-but-
     * broken TLS refuses to serve at all. The listener is never bound, which
     * is the ongoing signal a one-time log line is not - every client gets a
     * connection refusal instead of a silent downgrade, and the streamer's
     * other outputs (RTSP, recording) keep running. The camera stays
     * reachable for repair over the firmware's own web UI/SSH, which do not
     * live on this port.
     * This only triggers when TLS was explicitly requested AND the context
     * still failed - S95timps' ensure_tls_certs() generates a self-signed
     * pair before start, so a cert-less first boot does not land here, and
     * http.https=0 never reaches this block at all. */
#ifdef USE_TLS
    if (cfg->http_https) {
        h->tls_ctx = ms_tls_ctx_new(cfg->http_tls_cert, cfg->http_tls_key);
        if (!h->tls_ctx){
            LOGE(MOD,"http.https=%d: TLS setup failed (cert %s, key %s) - "
                     "refusing port %d",
                 cfg->http_https, cfg->http_tls_cert, cfg->http_tls_key,
                 cfg->http_port);
            free(h);
            return NULL;
        }
    }
#else
    /* No TLS in this build, so http.https cannot be honoured. Not fail-closed
     * (the operator cannot fix it without a different binary, and rtsp.c's
     * equivalent warns and carries on) - but it must not be silent either. */
    if (cfg->http_https)
        LOGE(MOD,"http.https=%d but no USE_TLS in this build - port %d "
                 "serves PLAIN HTTP", cfg->http_https, cfg->http_port);
#endif
#ifdef USE_BC_WS
    /* audio.talk_ws=1 means "serve /talk, TLS required". On a port that will
     * never be TLS that is unsatisfiable: every /talk request 426s. Rather
     * than let it look enabled-but-broken, say so once at startup - /control
     * reports talk_ws:0 for exactly this case, so the WebUI hides the button
     * and the operator has nothing but the log to explain why. */
    {
        int tls_port = 0;
#ifdef USE_TLS
        tls_port = cfg->http_https;
#endif
        if (cfg->audio.talk_ws == 1 && !tls_port)
            LOGW(MOD,"audio.talk_ws=1 needs TLS, port %d is plaintext%s - "
                     "/talk off",
                 cfg->http_port,
#ifdef USE_TLS
                 " (http.https=0)"
#else
                 " (no TLS in this build)"
#endif
                 );
    }
#endif
    h->lfd=net_listen_tcp(cfg->http_port, NET_TCP_BACKLOG);
    if (h->lfd<0){
        LOGE(MOD,"cannot bind http port %d",cfg->http_port);
#ifdef USE_TLS
        if (h->tls_ctx) ms_tls_ctx_free((ms_tls_ctx *)h->tls_ctx);
#endif
        free(h); return NULL;
    }
#ifdef USE_TLS
    /* Say WHICH of the two on-modes is running: "HTTPS enabled" read as
     * "plain HTTP is gone" for as long as that was true, and an operator who
     * upgrades into the new meaning of 1 has no other way to notice that the
     * port still answers http://. */
    if (h->tls_ctx)
        LOGI(MOD, cfg->http_https >= 2
                    ? "HTTPS only on port %d (http.https=2, plaintext refused)"
                    : "HTTP and HTTPS both served on port %d (http.https=1, "
                      "scheme detected per connection)",
             cfg->http_port);
#endif
    h->run=1;
    ms_thread_create(&h->thr,MS_STACK_UTIL,accept_thread,h);
    return h;
}

void httpd_stop(httpd *h)
{
    if (!h) return;
    h->run=0;
    shutdown(h->lfd, SHUT_RDWR);   /* close() alone does not wake accept() */
    pthread_join(h->thr,NULL);     /* before close(): the fd must not be reused under accept4 */
    close(h->lfd);
#ifdef USE_CONTROL
    control_quiesce(1000);
#endif
    /* Finding 3: the per-connection threads are pthread_detach'd, so the join
     * above only reaped the accept thread - an in-flight /control POST handler
     * can still be inside isp_apply_image / imp_osd_apply / motion_sync (direct
     * IMP calls) when main() next runs g_hal->stop() and destroys those
     * channels. Give the detached conn_threads a bounded window (~500 ms, same
     * shape as the RTSP 1s drain) to return; g_nconn hits 0 once the last one
     * does. Previously ONLY USE_TLS builds waited here, and only to protect the
     * tls_ctx free - the same wait is needed regardless of TLS to keep handlers
     * off the HAL, so it now runs unconditionally.
     *
     * M-1: the window alone was never enough, and the long-lived media stream
     * this comment used to wave at as an acceptable casualty was in fact the
     * common case. Such a loop waits on PACKETS, not on its socket: h->run is
     * invisible to it, nothing in a shutdown makes a frame stop arriving, and
     * over TLS crecv() cannot even report an orderly close. Measured: three
     * HTTP stream threads still live 20 s into teardown - i.e. still reading
     * the TLS context freed just below. So END them first and only then wait:
     * ms_creg_wake_all() closes each connection's stream queue (fanqueue_pop
     * returns at once and fanqueue_closed() tells the loop to leave) and shuts
     * its fd down (for a thread parked in send()/recv() instead - up to
     * SO_SNDTIMEO, 15 s, on a client that stopped reading). The drain then has
     * something that will actually finish inside its window. main()'s hard-exit
     * alarm stays the ultimate backstop, but is no longer what this path
     * depends on. */
    g_stopping = 1;
    ms_creg_wake_all(&g_clientreg);
#ifdef USE_CONTROL
    events_notify();               /* /events loops sleep up to 12 s in events_wait */
#endif
    int64_t drain0 = ms_now_us();
    for (int i = 0; i < (MS_HTTP_DRAIN_MS+9)/10 && g_nconn > 0; i++) usleep(10000);
    /* Say whether the drain actually drained. Without this the failure mode is
     * invisible: teardown continues either way, and "still live" is exactly the
     * state in which the tls_ctx free below is a use-after-free. */
    if (g_nconn > 0) {
        /* Found by review: this used to free tls_ctx/h unconditionally right
         * after the warning below, which is exactly a use-after-free for
         * whichever thread(s) are still live - a detached conn_thread that
         * hasn't noticed the wake yet can still be inside mbedtls_ssl_* on a
         * ctx this would just have freed out from under it. httpd_stop() runs
         * once, immediately before g_hal->stop() and process exit (main.c),
         * so leaking tls_ctx/h on this path trades a crash for a leak the OS
         * reclaims within seconds anyway - the only sane trade this close to
         * exit. */
        LOGW(MOD,"%d connection thread(s) still live after a %lld ms "
                 "drain - leaking tls_ctx/h", g_nconn,
             (long long)((ms_now_us()-drain0)/1000));
        return;
    }
    LOGI(MOD,"all connection threads gone after %lld ms",
         (long long)((ms_now_us()-drain0)/1000));
#ifdef USE_TLS
    if (h->tls_ctx) {
        /* the drain above already let any TLS handshake/read/write conn_thread
         * settle, so the ctx none of them still reference is safe to free. */
        ms_tls_ctx_free((ms_tls_ctx *)h->tls_ctx);
    }
#endif
    free(h);
}
