/* webrtc.c - WHEP signalling + the ICE-lite/DTLS/SRTP session (see webrtc.h). */
#ifdef USE_WEBRTC
#include "webrtc.h"
#include "stun.h"
#include "dtls.h"
#include "srtp.h"
#include "../log.h"
#include "../util.h"
#include "../auth.h"
#include "../hub.h"
#include "../frame.h"
#include "../fanqueue.h"
#include "../codec/vparam.h"
#include "../rtsp/rtp.h"
#include "../clients.h"
#if defined(USE_WEBTORRENT) && defined(USE_BACKCHANNEL)
#define WRTC_TALK 1
#include "../rtsp/backchannel.h"
#include "../codec/g711.h"
#endif

#include <stdio.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <pthread.h>
#include <arpa/inet.h>
#include <time.h>
#include <sys/socket.h>
#include <netinet/in.h>

#define MOD "WEBRTC"

/* One browser tab is one session; the cap bounds threads, sockets and - now
 * that media flows - hub subscriptions. */
#ifndef WEBRTC_MAX_SESSIONS
#define WEBRTC_MAX_SESSIONS 4
#endif
/* ICE + DTLS on a LAN complete in tens of milliseconds; anything still
 * unfinished this late is a peer that went away mid-negotiation. */
#define WEBRTC_SETUP_US (30LL * 1000000)
/* A connected browser sends STUN consent checks every few seconds
 * (RFC 7675), so silence this long means the tab is gone. */
#define WEBRTC_IDLE_US  (30LL * 1000000)
/* The conventional WebRTC packet size, well under any path MTU once the
 * 10-byte SRTP tag, UDP and IP are added - and far enough below RTP_MTU_MAX
 * that the tag can never push a packet past what the sink buffer holds. */
#define WEBRTC_MTU      1200
/* Was 16 from 80e59ae, when this queue carried video only. bd028ef put G.711
 * audio (25 pkt/s) in the same queue without re-sizing it, which halved the
 * time budget a burst has to drain into (~640ms -> ~320ms at a typical GOP
 * cadence) - measured on the fleet as real overflow events (hundreds across
 * cam-01 and cam-02). Doubled to restore the original time budget; still
 * the shallowest media queue in the codebase on purpose (RTSP/fMP4: 64,
 * SRT/record: 128) - WebRTC is the one consumer that wants to drop rather
 * than buffer when it falls behind. Bounded by FQ_MAX_BYTES regardless, so
 * the cost of being wrong here is latency, not memory. */
#define WEBRTC_QCAP     32
/* How long the media loop parks on the fanqueue before looping round to the
 * socket again: the upper bound on reacting to a PLI or a consent check. */
#define WEBRTC_POP_MS   20
/* How long DELETE waits for the session thread to actually finish releasing
 * before answering, so a 200 means "gone", not "asked to go". Comfortably
 * above the loop's own longest blocking wait (250 ms pre-DTLS). */
#define WEBRTC_DELETE_WAIT_MS 600
/* m-sections accepted in one offer. A WHEP viewer offers video, or video +
 * audio; the slack is for an offer that also carries an m=application
 * (data channel), which is answered rejected rather than refused outright. */
#define WEBRTC_MAX_MSEC 4
#ifdef USE_WEBTORRENT
/* Hole punch for a remote viewer: ICE checks to its offered IPv4 candidates
 * every WEBRTC_PUNCH_MS until its own checks latch a peer, for at most
 * WEBRTC_PUNCH_US. Each is a packet to an address the offer named, so only
 * after the HMAC check (wt.c) and only to a bounded set. */
#define WEBRTC_PUNCH_MAX 16
#define WEBRTC_PUNCH_MS  200
#define WEBRTC_PUNCH_US  (5LL * 1000000)
/* srflx query on the session socket: tries x wait */
#define WEBRTC_STUN_TRIES 3
#define WEBRTC_STUN_MS    300
/* RFC 8445 5.1.2.1: type 100 (srflx), local 65535, component 1 */
#define WEBRTC_PRIO_SRFLX 1694498815u
#endif
#ifdef WRTC_TALK
/* Talk-back from a remote viewer. The media thread only queues the PCMU
 * payload; a writer thread per talking session does the speaker writes, which
 * block on the AO open/close and once the AO ring (6 x 40 ms) is full.
 * Accepted audio stays at most BACKLOG ahead of the wall clock, the schedule
 * restarts whenever it falls LAG behind, and the writer drops audio older
 * than STALE (AO open, AO clock slower than ours). */
#define WRTC_TALK_BACKLOG_US (200 * 1000LL)
#define WRTC_TALK_LAG_US     (40 * 1000LL)
#define WRTC_TALK_STALE_US   (100 * 1000LL)
/* speaker could not be opened: try again after this */
#define WRTC_TALK_FAIL_US    (3000 * 1000LL)
/* no talk packet this long: give the speaker back (mic off in the viewer) */
#define WRTC_TALK_IDLE_US    (1000 * 1000LL)
#define WRTC_TALK_MAX        1024     /* samples per packet */
#define WRTC_TALK_RING       4096     /* PCMU bytes, 512 ms */
#define WRTC_TALK_QN         32

typedef struct {
    pthread_t       thr;
    pthread_mutex_t mu;
    pthread_cond_t  cv;
    int             stop;
    unsigned        rd, wr;                    /* byte counters into ring[] */
    unsigned        qh, qt;                    /* packet counters into q[] */
    unsigned        drop;                      /* dropped on the media thread */
    struct { int n; int64_t t; } q[WRTC_TALK_QN];
    uint8_t         ring[WRTC_TALK_RING];
} wrtc_talk;
#endif

/* Generic NACK (RFC 4585 6.2.1): protected video packets are kept and resent
 * unchanged when the viewer asks. Without it one lost packet froze the
 * picture until the viewer gave up and sent a PLI (~3.5 s on a phone). The
 * ring holds about WRTC_RTX_KEEP_S of video at the stream bitrate. */
#define WRTC_RTX_KEEP_S 3
#define WRTC_RTX_MIN   (256 * 1024)   /* ring sizes are powers of two */
#define WRTC_RTX_MAXB  (1024 * 1024)
#define WRTC_RTX_IDX   2048           /* by seq & (IDX - 1); power of two */
#define WRTC_RTX_AGAIN_MS 40          /* the same packet not resent sooner */
/* Pacing: video leaves at 2.5x the stream bitrate instead of in one burst
 * per frame - a burst is what the Wi-Fi path drops. A frame is never spread
 * over more than WRTC_PACE_SPREAD_US, so a huge IDR cannot back up the
 * queue. Resends share the bucket and are skipped while it is more than
 * WRTC_RTX_DEFICIT_US behind. */
#define WRTC_PACE_MIN_BPS   125000    /* bytes/s */
#define WRTC_PACE_SPREAD_US 200000
#define WRTC_PACE_BURST_US  5000
#define WRTC_RTX_DEFICIT_US 100000

typedef struct { uint32_t pos; uint16_t seq, len, sent_ms, sent; } wrtc_rtx_e;
typedef struct {
    uint32_t   wpos;                  /* bytes written, wraps with the ring */
    uint32_t   size;
    wrtc_rtx_e e[WRTC_RTX_IDX];
    uint8_t    ring[];
} wrtc_rtx;

typedef struct {
    volatile int       used;
    volatile int       run;
    unsigned           gen;               /* slot generation, for DELETE's wait */
    char               id[33];
    char               lufrag[9];
    char               lpwd[33];
    char               expect_user[80];   /* "<lufrag>:<their-ufrag>" */
    int                fd;
    int                port;
    struct sockaddr_in peer;
    int                have_peer;
    ms_dtls           *dtls;
    pthread_t          thr;
    uint8_t            peer_fp[32];       /* the offer's a=fingerprint (sha-256) */
    /* media */
    int                chn;               /* hub video source */
    int                pt;                /* negotiated H264 payload type */
    uint32_t           ssrc;              /* promised in the answer's a=ssrc */
    int                have_audio;
    int                asrc;              /* HUB_AUDIO_SRC or HUB_AUDIO_SRC2 */
    int                apt;               /* negotiated G.711 payload type */
    uint32_t           assrc;
    srtp_session       srtp;
    rtp_track          vtrack, atrack;
    fanqueue           q;
    int                qinit, subbed, subbed_a;
    int                cid;               /* clients.h entry while streaming */
    char               ua[CLIENTS_AGENT_MAX];   /* the WHEP POST's User-Agent */
    int64_t            last_idr_us;
    int                nack;              /* the offer has a=rtcp-fb:<pt> nack */
    wrtc_rtx          *rtx;
    unsigned           rtx_sent, rtx_gone, rtx_over;
    int64_t            pace_t;            /* when the bucket's next byte may go */
    int                pace_bps;          /* bytes/s for the frame being sent */
    int64_t            send_max_us;       /* longest rtp_send_h264, and its frame */
    int                send_max_len, send_max_key;
    unsigned           send_slow;         /* frames that took over 30 ms */
#ifdef USE_STREAM_OPUS
    int                acodec;            /* MS_AC_PCMU/PCMA/OPUS */
#endif
#ifdef USE_WEBTORRENT
    int                remote;            /* came through a WebTorrent tracker */
    char               rpwd[257];         /* the offer's ice-pwd, for the punch */
    uint8_t            tiebreak[8];
    struct sockaddr_in punch[WEBRTC_PUNCH_MAX];
    int                npunch;
#endif
#ifdef WRTC_TALK
    volatile int       talk;              /* answered sendrecv; 0 = webtorrent.talk went off */
    int                talk_fail;         /* writer could not be started */
    int64_t            talk_t0_us, talk_acc_us;
    wrtc_talk         *tw;                /* writer, from the first talk packet on */
#endif
} wrtc_session;

static wrtc_session   g_sess[WEBRTC_MAX_SESSIONS];
static pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER;
#ifdef USE_WEBTORRENT
/* remote offers in answer_offer(); webrtc_stop() waits for them */
static int g_inflight, g_stopping;
#endif
static unsigned        g_gen_ctr;
static ms_dtls_ctx    *g_dtls_ctx;
static int             g_port_cfg;
static int             g_port_max;
static int             g_chn_cfg;

int webrtc_available(void) { return g_dtls_ctx != NULL; }

/* ---------------- SDP helpers (line-anchored, CRLF or LF) ---------------- */

/* Every lookup is bounded by [beg,end): an offer has several m-sections now,
 * and a session-level scan that ran into the next one would answer with
 * another media's mid, ufrag or rtpmap. `end` NULL means "to the NUL". */
static const char *sdp_line_n(const char *beg, const char *end, const char *pre)
{
    size_t n = strlen(pre);
    const char *p = beg;
    while (p && *p && (!end || p < end)) {
        if ((!end || p + (ptrdiff_t)n <= end) && !strncmp(p, pre, n)) return p + n;
        const char *e = strchr(p, '\n');
        p = e ? e + 1 : NULL;
    }
    return NULL;
}

/* copy up to the next space/CR/LF */
static int sdp_tok(const char *p, char *out, int cap)
{
    int i = 0;
    while (p && p[i] && p[i] != ' ' && p[i] != '\r' && p[i] != '\n' &&
           i < cap - 1) { out[i] = p[i]; i++; }
    out[i] = 0;
    return i;
}

/* copy the rest of the line */
static int sdp_rest(const char *p, char *out, int cap)
{
    int i = 0;
    while (p && p[i] && p[i] != '\r' && p[i] != '\n' && i < cap - 1) {
        out[i] = p[i]; i++;
    }
    out[i] = 0;
    return i;
}

typedef struct {
    const char *beg, *end;      /* the m= line through the last of its attrs */
    const char *fmts;           /* first payload type in the m= line */
    char        kind[12];       /* "video" / "audio" / "application" / ... */
    char        proto[48];      /* "UDP/TLS/RTP/SAVPF" */
    char        mid[32];
    int         accept;         /* answered with a real port, not 0 */
} sdp_msec;

typedef struct {
    const char *sdp;
    const char *sess_end;       /* start of the first m= line */
    sdp_msec    m[WEBRTC_MAX_MSEC];
    int         nm;
} sdp_offer;

/* An attribute of one m-section, falling back to the session level - which is
 * where Firefox puts a=fingerprint and where either browser may put
 * a=ice-ufrag/a=ice-pwd (RFC 8859). */
static const char *sdp_attr(const sdp_offer *o, const sdp_msec *m,
                            const char *pre)
{
    const char *v = sdp_line_n(m->beg, m->end, pre);
    return v ? v : sdp_line_n(o->sdp, o->sess_end, pre);
}

/* Split the offer into its m-sections. Returns the count, or -1 if there are
 * none or more than WEBRTC_MAX_MSEC (an answer must mirror every one of them,
 * so an offer we cannot mirror is refused rather than half-answered). */
static int sdp_parse(sdp_offer *o, const char *sdp)
{
    memset(o, 0, sizeof *o);
    o->sdp = sdp;
    const char *p = sdp;
    while (p && *p) {
        if (!strncmp(p, "m=", 2)) {
            if (!o->sess_end) o->sess_end = p;
            if (o->nm >= WEBRTC_MAX_MSEC) return -1;
            sdp_msec *m = &o->m[o->nm++];
            m->beg = p;
            /* Every step stays inside THIS line: a truncated "m=video" with no
             * port would otherwise let the plain skip-to-space walk on into
             * the next line and read its words as this section's proto. */
            const char *q = p + 2;
            q += sdp_tok(q, m->kind, sizeof m->kind);
            while (*q == ' ') q++;
            while (*q && *q != ' ' && *q != '\r' && *q != '\n') q++;  /* port */
            while (*q == ' ') q++;
            q += sdp_tok(q, m->proto, sizeof m->proto);
            while (*q == ' ') q++;
            m->fmts = q;
            if (o->nm > 1) o->m[o->nm - 2].end = p;
        }
        const char *e = strchr(p, '\n');
        p = e ? e + 1 : NULL;
    }
    if (!o->nm) return -1;
    o->m[o->nm - 1].end = sdp + strlen(sdp);
    return o->nm;
}

/* Is `mid` one of the mids the offer's a=group:BUNDLE line lists? Two media
 * over one ICE transport is only legal if the offerer asked for it. */
static int bundle_has(const sdp_offer *o, const char *mid)
{
    const char *g = sdp_line_n(o->sdp, o->sess_end, "a=group:BUNDLE");
    if (!g) return 0;
    char line[256], tok[32];
    sdp_rest(g, line, sizeof line);
    for (const char *p = line; *p; ) {
        while (*p == ' ') p++;
        if (!*p) break;
        p += sdp_tok(p, tok, sizeof tok);
        if (!strcmp(tok, mid)) return 1;
    }
    return 0;
}

/* An RTP payload type is 7 bits of decimal (RFC 3550 5.1). atoi() alone would
 * turn a non-numeric format token - "webrtc-datachannel", or a hostile
 * "a=rtpmap:abc PCMU/8000" - into payload type 0, which happens to be PCMU's
 * static assignment. Returns -1 for anything that is not a plain 0..127. */
static int pt_num(const char *s)
{
    if (!s[0]) return -1;
    for (int i = 0; s[i]; i++) if (s[i] < '0' || s[i] > '9') return -1;
    int v = atoi(s);
    return (v >= 0 && v <= 127) ? v : -1;
}

/* value of `key=` inside the a=fmtp line of `pt` within one m-section, or "" */
static void fmtp_param(const sdp_msec *ms, const char *pt, const char *key,
                       char *out, int cap)
{
    char want[32], line[512];
    out[0] = 0;
    snprintf(want, sizeof want, "a=fmtp:%s ", pt);
    const char *f = sdp_line_n(ms->beg, ms->end, want);
    if (!f || sdp_rest(f, line, sizeof line) <= 0) return;
    size_t kl = strlen(key);
    for (const char *p = line; p; ) {
        while (*p == ' ' || *p == '\t') p++;   /* "a=1; b=2" is legal too */
        if (!strncmp(p, key, kl) && p[kl] == '=') {
            int i = 0;
            p += kl + 1;
            while (p[i] && p[i] != ';' && i < cap - 1) { out[i] = p[i]; i++; }
            while (i > 0 && (out[i-1] == ' ' || out[i-1] == '\t')) i--;
            out[i] = 0;
            return;
        }
        p = strchr(p, ';');
        if (p) p++;
    }
}

/* Pick the offered payload type to actually send H264 on.
 *
 * Milestone 1 echoed the offer's FIRST payload type, which on Chrome is VP8 -
 * harmless while nothing was sent, fatal now. A browser offers H264 several
 * times over, once per profile-level-id/packetization-mode combination, and
 * only the entry whose profile matches what the encoder is really producing
 * will decode. So: require packetization-mode=1 (FU-A, the only thing
 * rtp_send_h264() emits), then prefer an exact profile-level-id match against
 * the live SPS, then a matching profile_idc, then anything.
 * Returns the payload type, or -1 when the offer carries no usable H264. */
static int pick_h264_pt(const sdp_msec *ms, const vparam *vp, char *pt_out,
                        int pt_cap)
{
    char ours[8];
    snprintf(ours, sizeof ours, "%02X%02X%02X", vp->sps[1], vp->sps[2],
             vp->sps[3]);
    int best = -1, best_score = 0;
    char pt[8];
    const char *m = ms->fmts;
    while (*m) {
        while (*m == ' ') m++;
        if (!*m || *m == '\r' || *m == '\n') break;
        m += sdp_tok(m, pt, sizeof pt);
        int ptn = pt_num(pt);
        if (ptn < 0) continue;
        char want[32], rm[64];
        snprintf(want, sizeof want, "a=rtpmap:%s ", pt);
        const char *r = sdp_line_n(ms->beg, ms->end, want);
        if (!r || sdp_rest(r, rm, sizeof rm) <= 0) continue;
        if (strncasecmp(rm, "H264/90000", 10)) continue;
        char mode[8], plid[16];
        fmtp_param(ms, pt, "packetization-mode", mode, sizeof mode);
        if (atoi(mode) != 1) continue;
        fmtp_param(ms, pt, "profile-level-id", plid, sizeof plid);
        int score = 1;
        if (strlen(plid) == 6) {
            if (!strncasecmp(plid, ours, 4)) score = 3;      /* profile+iop */
            else if (!strncasecmp(plid, ours, 2)) score = 2; /* profile_idc */
        }
        if (score > best_score) {
            best_score = score;
            best = ptn;
            snprintf(pt_out, (size_t)pt_cap, "%s", pt);
        }
        if (best_score == 3) break;
    }
    /* Normal with Chrome, which offers no High-profile H264 at all: it still
     * plays, because a receiver initialises its decoder from the in-band SPS
     * rather than from the SDP. Firefox, which really is baseline-only, will
     * not - hence the line. */
    if (best >= 0 && best_score < 2)
        LOGI(MOD, "no offered H264 matches profile %s - answering pt %s with "
                  "ours", ours, pt_out);
    return best;
}

/* a=rtcp-fb:<pt> nack on its own (not "nack pli"), on any line of the section */
static int offer_has_nack(const sdp_msec *ms, const char *pt)
{
    char want[32];
    snprintf(want, sizeof want, "a=rtcp-fb:%s nack", pt);
    for (const char *p = ms->beg; p && (!ms->end || p < ms->end); ) {
        const char *r = sdp_line_n(p, ms->end, want);
        if (!r) return 0;
        if (*r == '\r' || *r == '\n' || !*r) return 1;
        p = strchr(r, '\n');
        if (p) p++;
    }
    return 0;
}

/* Same idea for audio, with one codec instead of a profile ladder: find the
 * payload type the offer maps to the G.711 flavour this daemon actually
 * encodes. Returns -1 when the offer carries none - the answer then rejects
 * the audio m-section rather than negotiating a codec nothing is sent on. */
static int pick_g711_pt(const sdp_msec *ms, int acodec)
{
    const char *want_rtpmap = (acodec == MS_AC_PCMA) ? "PCMA/8000" : "PCMU/8000";
    int static_pt = (acodec == MS_AC_PCMA) ? 8 : 0;
    char pt[8];
    const char *m = ms->fmts;
    while (*m) {
        while (*m == ' ') m++;
        if (!*m || *m == '\r' || *m == '\n') break;
        m += sdp_tok(m, pt, sizeof pt);
        int ptn = pt_num(pt);
        if (ptn < 0) continue;
        char want[32], rm[64];
        snprintf(want, sizeof want, "a=rtpmap:%s ", pt);
        const char *r = sdp_line_n(ms->beg, ms->end, want);
        if (r && sdp_rest(r, rm, sizeof rm) > 0) {
            if (!strncasecmp(rm, want_rtpmap, 9)) return ptn;
            continue;
        }
        /* No rtpmap: RFC 3551's static assignment still stands (0 = PCMU,
         * 8 = PCMA), and it is what a minimal non-browser WHEP client sends. */
        if (ptn == static_pt) return static_pt;
    }
    return -1;
}

#ifdef WRTC_TALK
/* 1 when the offer lets this m-section carry media to us: a=sendrecv, or no
 * direction at all (RFC 3264 5.1 default) */
static int offer_sends(const sdp_offer *o, const sdp_msec *m)
{
    static const char *const dir[] = { "a=sendrecv", "a=sendonly", "a=recvonly", "a=inactive" };
    for (int lvl = 0; lvl < 2; lvl++)
        for (int i = 0; i < 4; i++)
            if (lvl ? sdp_line_n(o->sdp, o->sess_end, dir[i])
                    : sdp_line_n(m->beg, m->end, dir[i]))
                return i == 0;
    return 1;
}
#endif

#ifdef USE_STREAM_OPUS
/* the offer's payload type for opus/48000/2, or -1 */
static int pick_opus_pt(const sdp_msec *ms)
{
    char pt[8];
    const char *m = ms->fmts;
    while (*m) {
        while (*m == ' ') m++;
        if (!*m || *m == '\r' || *m == '\n') break;
        m += sdp_tok(m, pt, sizeof pt);
        int ptn = pt_num(pt);
        if (ptn < 0) continue;
        char want[32], rm[64];
        snprintf(want, sizeof want, "a=rtpmap:%s ", pt);
        const char *r = sdp_line_n(ms->beg, ms->end, want);
        if (r && sdp_rest(r, rm, sizeof rm) > 0 && !strncasecmp(rm, "opus/48000", 10))
            return ptn;
    }
    return -1;
}
#endif

/* "AA:BB:..." (RFC 8122) -> 32 raw bytes. Returns 0 on success. Rejects
 * anything but sha-256: it is what every browser offers, and quietly
 * accepting an algorithm we then compare with SHA-256 would pass every
 * certificate. */
static int parse_fingerprint(const char *line, uint8_t out[32])
{
    char alg[16];
    int n = sdp_tok(line, alg, sizeof alg);
    if (n <= 0 || strcasecmp(alg, "sha-256")) return -1;
    const char *p = line + n;
    while (*p == ' ') p++;
    int i = 0;
    while (i < 32) {
        int hi = -1, lo = -1;
        for (int k = 0; k < 2; k++) {
            char c = *p++;
            int v;
            if      (c >= '0' && c <= '9') v = c - '0';
            else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
            else return -1;
            if (k) lo = v; else hi = v;
        }
        out[i++] = (uint8_t)((hi << 4) | lo);
        if (i == 32) break;
        if (*p++ != ':') return -1;
    }
    /* exactly 32 bytes, nothing trailing but end-of-line */
    return (*p == 0 || *p == '\r' || *p == '\n') ? 0 : -1;
}

/* ---------------- bounded answer builder ---------------- */

typedef struct { char *p; int cap, len, ovf; } sdpbuf;

static void sb_add(sdpbuf *b, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

static void sb_add(sdpbuf *b, const char *fmt, ...)
{
    if (b->ovf) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b->p + b->len, (size_t)(b->cap - b->len), fmt, ap);
    va_end(ap);
    if (n < 0 || n >= b->cap - b->len) { b->ovf = 1; return; }
    b->len += n;
}

/* ---------------- session ---------------- */

static int same_addr(const struct sockaddr_in *a, const struct sockaddr_in *b)
{
    return a->sin_addr.s_addr == b->sin_addr.s_addr && a->sin_port == b->sin_port;
}

static void sess_release(wrtc_session *s)
{
    clients_del(s->cid); s->cid = -1;
    if (s->subbed)   { hub_unsubscribe(s->chn, &s->q); s->subbed = 0; }
    if (s->subbed_a) { hub_unsubscribe(s->asrc, &s->q); s->subbed_a = 0; }
    if (s->qinit)  { fanqueue_free(&s->q); s->qinit = 0; }
    free(s->rtx); s->rtx = NULL;
    if (s->dtls) { ms_dtls_free(s->dtls); s->dtls = NULL; }
    if (s->fd >= 0) { close(s->fd); s->fd = -1; }
    s->have_peer = 0;
    srtp_wipe(&s->srtp, sizeof s->srtp);
    /* the ICE password is a session credential like the SRTP keys */
    srtp_wipe(s->lpwd, sizeof s->lpwd);
    srtp_wipe(s->lufrag, sizeof s->lufrag);
    srtp_wipe(s->expect_user, sizeof s->expect_user);
#ifdef USE_WEBTORRENT
    srtp_wipe(s->rpwd, sizeof s->rpwd);
    srtp_wipe(s->tiebreak, sizeof s->tiebreak);
#endif
    srtp_wipe(s->peer_fp, sizeof s->peer_fp);
    __sync_synchronize();
    s->used = 0;
}

static uint32_t rd32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static void rtx_keep(wrtc_rtx *x, uint16_t seq, const uint8_t *p, int n)
{
    uint32_t off = x->wpos % x->size;
    if (off + (uint32_t)n > x->size) x->wpos += x->size - off;
    memcpy(x->ring + x->wpos % x->size, p, (size_t)n);
    wrtc_rtx_e *e = &x->e[seq & (WRTC_RTX_IDX - 1)];
    e->pos = x->wpos;
    e->seq = seq;
    e->len = (uint16_t)n;
    e->sent = 0;
    x->wpos += (uint32_t)n;
}

static int stream_kbps(const wrtc_session *s)
{
    if (s->chn < 0 || s->chn >= MS_MAX_VSTREAM) return 0;
    return g_cfg.video[s->chn].bitrate_kbps;
}

static int pace_rate(const wrtc_session *s, size_t frame)
{
    int64_t r = (int64_t)stream_kbps(s) * 125 * 5 / 2;
    int64_t f = (int64_t)frame * 1000000 / WRTC_PACE_SPREAD_US;
    if (r < WRTC_PACE_MIN_BPS) r = WRTC_PACE_MIN_BPS;
    if (r < f) r = f;
    return r > 0x7FFFFFFF ? 0x7FFFFFFF : (int)r;
}

static void pace_take(wrtc_session *s, int n, int64_t now)
{
    if (s->pace_t < now - WRTC_PACE_BURST_US) s->pace_t = now - WRTC_PACE_BURST_US;
    s->pace_t += (int64_t)n * 1000000 / s->pace_bps;
}

/* Sleeps until the packet's slot. A late wakeup is made up by the following
 * packets going out without a sleep. */
static void pace_wait(wrtc_session *s, int n)
{
    int64_t now = ms_now_us();
    if (s->pace_t < now - WRTC_PACE_BURST_US) s->pace_t = now - WRTC_PACE_BURST_US;
    int64_t w = s->pace_t - now;
    if (w > 1000) {
        if (w > 999999) w = 999999;
        struct timespec ts = { 0, (long)(w * 1000) };
        nanosleep(&ts, NULL);
    }
    pace_take(s, n, now);
}

/* The bytes are still there unless newer packets ran a full ring past them.
 * Returns 0 when the packet is gone (only a keyframe helps then). */
static int rtx_resend(wrtc_session *s, uint16_t seq, int64_t now)
{
    wrtc_rtx *x = s->rtx;
    wrtc_rtx_e *e = &x->e[seq & (WRTC_RTX_IDX - 1)];
    if (!e->len || e->seq != seq || x->wpos - e->pos > x->size) {
        s->rtx_gone++;
        return 0;
    }
    uint16_t ms = (uint16_t)(now / 1000);
    if (e->sent && (uint16_t)(ms - e->sent_ms) < WRTC_RTX_AGAIN_MS) return 1;
    if (s->pace_t - now > WRTC_RTX_DEFICIT_US) { s->rtx_over++; return 1; }
    e->sent = 1;
    e->sent_ms = ms;
    pace_take(s, e->len, now);
    if (sendto(s->fd, x->ring + e->pos % x->size, e->len, 0,
               (struct sockaddr *)&s->peer, sizeof s->peer) > 0) {
        s->rtx_sent++;
        clients_bytes(s->cid, e->len);
    }
    return 1;
}

/* Rate-limited like rtsp.c's overflow-heal path: the IDR request hits the
 * shared encoder, so one unhappy browser must not spike the bitrate for every
 * subscriber. */
static void sess_want_idr(wrtc_session *s, const char *why)
{
    int64_t now = ms_now_us();
    if (now - s->last_idr_us > 1000000) {
        s->last_idr_us = now;
        LOGD(MOD, "%s: %s - requesting IDR", s->id, why);
        hub_request_idr_recovery(s->chn);
    }
}

/* rtp_out_fn. The hdr/pay split that lets rtsp.c hand the kernel a
 * scatter/gather write is of no use here: SRTP authenticates and encrypts one
 * contiguous buffer, so both halves are copied into this stack packet first.
 * That copy is the deliberate cost of the encrypted transport, and it is why
 * this sink does no rtp_batch staging either - there is nothing left to keep
 * zero-copy. */
static int wrtc_rtp_out(void *ctx, const uint8_t *hdr, int hlen,
                        const uint8_t *pay, int plen, int rtcp)
{
    wrtc_session *s = (wrtc_session *)ctx;
    uint8_t buf[RTP_MTU_MAX + SRTP_MAX_OVERHEAD];
    if (hlen < 0 || plen < 0 ||
        hlen + plen > (int)sizeof buf - SRTP_MAX_OVERHEAD) return -1;
    memcpy(buf, hdr, (size_t)hlen);
    if (plen) memcpy(buf + hlen, pay, (size_t)plen);
    int n = rtcp ? srtp_protect_rtcp(&s->srtp, buf, hlen + plen, (int)sizeof buf)
                 : srtp_protect_rtp (&s->srtp, buf, hlen + plen, (int)sizeof buf);
    if (n < 0) return -1;
    int video = !rtcp && hlen >= 12 && rd32(hdr + 8) == s->ssrc;
    int kept = video && s->rtx;
    if (kept) rtx_keep(s->rtx, (uint16_t)((hdr[2] << 8) | hdr[3]), buf, n);
    if (video) pace_wait(s, n);
    ssize_t r;
    do {
        r = sendto(s->fd, buf, (size_t)n, 0,
                   (struct sockaddr *)&s->peer, sizeof s->peer);
    } while (r < 0 && errno == EINTR);
    if (r > 0) clients_bytes(s->cid, (int)r);
    /* A UDP send error (ENOBUFS, a transient EHOSTUNREACH) abandons the rest
     * of this access unit but never the session - a WebRTC peer that is really
     * gone is caught by the consent-check idle timeout instead. A packet kept
     * for NACK is not abandoned: the viewer gets it on request, but a frame
     * cut short leaves no gap to ask about. */
    return r < 0 && !kept ? -1 : 0;
}

static void handle_rtcp(wrtc_session *s, const uint8_t *p, int len)
{
    int off = 0;
    while (off + 4 <= len) {
        int l = ((((int)p[off + 2] << 8) | p[off + 3]) + 1) * 4;
        if (l < 4 || off + l > len) break;
        int pt = p[off + 1], fmt = p[off] & 0x1F;
        /* RTPFB FMT 1: FCIs of PID + bitmask of the 16 following seqs */
        if (pt == 205 && fmt == 1 && s->rtx && l >= 16 &&
            rd32(p + off + 8) == s->ssrc) {
            int64_t now = ms_now_us();
            int held = 1;
            for (int f = off + 12; f + 4 <= off + l; f += 4) {
                uint16_t pid = (uint16_t)((p[f] << 8) | p[f + 1]);
                unsigned blp = ((unsigned)p[f + 2] << 8) | p[f + 3];
                held &= rtx_resend(s, pid, now);
                for (int b = 0; b < 16; b++)
                    if (blp & (1u << b))
                        held &= rtx_resend(s, (uint16_t)(pid + b + 1), now);
            }
            if (!held) sess_want_idr(s, "NACK for a packet no longer held");
        }
        /* PSFB (RFC 4585): FMT 1 = PLI, FMT 4 = FIR (RFC 5104 4.3.1). Both
         * mean "I need a fresh keyframe". */
        if (pt == 206 && (fmt == 1 || fmt == 4))
            sess_want_idr(s, fmt == 1 ? "PLI" : "FIR");
        off += l;
    }
}

#ifdef WRTC_TALK
static void *talk_thread(void *arg)
{
    wrtc_session *s = arg;
    wrtc_talk *w = s->tw;
    uint8_t ul[WRTC_TALK_MAX];
    int16_t pcm[WRTC_TALK_MAX];
    int held = 0, busy = 0;
    int64_t last = 0, fail_until = 0, blk_max = 0;
    unsigned pkts = 0, drop = 0;

    pthread_mutex_lock(&w->mu);
    for (;;) {
        /* queued audio is dropped at session end or once talk went off */
        int have = w->qh != w->qt && !w->stop && s->talk;
        if (!have && !w->stop && !(held && (!s->talk ||
                                            ms_now_us() - last > WRTC_TALK_IDLE_US))) {
            if (held) {
                struct timespec ts;
                clock_gettime(CLOCK_MONOTONIC, &ts);
                ts.tv_nsec += 100 * 1000000L;
                if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
                pthread_cond_timedwait(&w->cv, &w->mu, &ts);
            } else {
                pthread_cond_wait(&w->cv, &w->mu);
            }
            continue;
        }
        if (!have) {
            /* idle, talk switched off or session end: give the speaker back */
            if (held) {
                drop += w->drop;
                w->drop = 0;
                pthread_mutex_unlock(&w->mu);
                bc_release(s);
                LOGI(MOD, "%s: remote viewer stopped talking (%u packets, %u dropped, "
                          "longest speaker write %lld ms)", s->id, pkts, drop,
                     (long long)(blk_max / 1000));
                held = 0;
                blk_max = 0;
                pkts = drop = 0;
                pthread_mutex_lock(&w->mu);
            }
            if (w->stop) break;
            continue;
        }
        int n = w->q[w->qh % WRTC_TALK_QN].n;
        int64_t t = w->q[w->qh % WRTC_TALK_QN].t;
        for (int i = 0; i < n; i++) ul[i] = w->ring[(w->rd + (unsigned)i) % WRTC_TALK_RING];
        w->rd += (unsigned)n;
        w->qh++;
        pthread_mutex_unlock(&w->mu);

        int64_t now = ms_now_us();
        if (now < fail_until || now - t > WRTC_TALK_STALE_US) {
            drop++;
        } else {
            g711_ulaw_decode(ul, (size_t)n, pcm);
            int r = bc_feed_pcm(s, pcm, n, 8000);
            int64_t blk = ms_now_us() - now;
            if (r > 0) {
                if (!held) LOGI(MOD, "%s: remote viewer talking", s->id);
                if (blk > blk_max) blk_max = blk;
                held = 1;
                busy = 0;
                last = now;
                pkts++;
            } else {
                if (!busy)
                    LOGI(MOD, "%s: talk-back dropped, %s", s->id, r < 0
                         ? "the speaker is off or cannot be opened"
                         : "another talker holds the speaker");
                busy = 1;
                drop++;
                if (r < 0) {
                    /* we hold the election: hand it back, retry later */
                    bc_release(s);
                    fail_until = ms_now_us() + WRTC_TALK_FAIL_US;
                }
            }
        }
        pthread_mutex_lock(&w->mu);
    }
    pthread_mutex_unlock(&w->mu);
    return NULL;
}

static int talk_start(wrtc_session *s)
{
    wrtc_talk *w = calloc(1, sizeof *w);
    if (!w) return -1;
    pthread_condattr_t a;
    pthread_condattr_init(&a);
    pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
    pthread_mutex_init(&w->mu, NULL);
    pthread_cond_init(&w->cv, &a);
    pthread_condattr_destroy(&a);
    s->tw = w;
    /* MS_STACK_STREAM: the speaker write runs the vendor AO calls */
    if (ms_thread_create(&w->thr, MS_STACK_STREAM, talk_thread, s) != 0) {
        pthread_cond_destroy(&w->cv);
        pthread_mutex_destroy(&w->mu);
        free(w);
        s->tw = NULL;
        return -1;
    }
    return 0;
}

static void talk_stop(wrtc_session *s)
{
    wrtc_talk *w = s->tw;
    if (!w) return;
    pthread_mutex_lock(&w->mu);
    w->stop = 1;
    pthread_cond_signal(&w->cv);
    pthread_mutex_unlock(&w->mu);
    pthread_join(w->thr, NULL);
    pthread_cond_destroy(&w->cv);
    pthread_mutex_destroy(&w->mu);
    free(w);
    s->tw = NULL;
}

/* One authenticated, decrypted RTP packet from the viewer's microphone. */
static void talk_rx(wrtc_session *s, const uint8_t *p, int len)
{
    int hlen = srtp_rtp_hlen(p, len);
    if (hlen < 0 || hlen >= len || (p[1] & 0x7F) != s->apt) return;
    int plen = len - hlen;
    if (p[0] & 0x20) {                          /* padding */
        int pad = p[len - 1];
        if (pad < 1 || pad > plen) return;
        plen -= pad;
    }
    if (plen <= 0 || plen > WRTC_TALK_MAX) return;
    if (!s->tw) {
        if (s->talk_fail) return;
        if (talk_start(s) != 0) {
            s->talk_fail = 1;
            LOGW(MOD, "%s: talk-back off, cannot start the speaker writer", s->id);
            return;
        }
    }
    wrtc_talk *w = s->tw;

    int64_t now = ms_now_us(), fus = (int64_t)plen * 125;   /* 8 kHz */
    if (!s->talk_t0_us || now > s->talk_t0_us + s->talk_acc_us + WRTC_TALK_LAG_US) {
        s->talk_t0_us = now;
        s->talk_acc_us = 0;
    }
    pthread_mutex_lock(&w->mu);
    if (s->talk_t0_us + s->talk_acc_us + fus - now > WRTC_TALK_BACKLOG_US ||
        w->qt - w->qh >= WRTC_TALK_QN ||
        w->wr - w->rd + (unsigned)plen > WRTC_TALK_RING) {
        w->drop++;
    } else {
        s->talk_acc_us += fus;
        for (int i = 0; i < plen; i++) w->ring[(w->wr + (unsigned)i) % WRTC_TALK_RING] = p[hlen + i];
        w->wr += (unsigned)plen;
        w->q[w->qt % WRTC_TALK_QN].n = plen;
        w->q[w->qt % WRTC_TALK_QN].t = now;
        w->qt++;
        pthread_cond_signal(&w->cv);
    }
    pthread_mutex_unlock(&w->mu);
}
#endif

static int sess_start_media(wrtc_session *s)
{
    /* RFC 8827 6.5: the certificate the peer just proved possession of must be
     * the one the offer announced. Without this the DTLS handshake only proves
     * that SOMETHING holding our ice-pwd is on the other end. */
    uint8_t fp[32];
    if (ms_dtls_peer_fingerprint(s->dtls, fp) != 0) return -1;
    if (memcmp(fp, s->peer_fp, sizeof fp) != 0) {
        LOGW(MOD, "%s: peer certificate does not match the offer's "
                  "a=fingerprint - dropping", s->id);
        return -1;
    }

    uint8_t km[SRTP_KEYING_LEN];
    if (ms_dtls_export_srtp(s->dtls, km, sizeof km) != 0) return -1;
    /* We answered a=setup:passive, so we are the DTLS server and protect with
     * the server half of the exported keying material. */
    int r = srtp_init(&s->srtp, km, sizeof km, 1);
    srtp_wipe(km, sizeof km);
    if (r != 0) return -1;

    rtp_track_init(&s->vtrack, s->pt, 90000, WEBRTC_MTU, "timps",
                   wrtc_rtp_out, s);
    s->vtrack.ssrc = s->ssrc;      /* the a=ssrc the answer already promised */
    s->pace_bps = pace_rate(s, 0);
    if (s->nack) {
        uint32_t sz = WRTC_RTX_MIN;
        while (sz < WRTC_RTX_MAXB &&
               sz < (uint32_t)stream_kbps(s) * 125 * WRTC_RTX_KEEP_S) sz <<= 1;
        if ((s->rtx = calloc(1, sizeof *s->rtx + sz))) s->rtx->size = sz;
        else LOGW(MOD, "%s: no memory for NACK resends", s->id);
    }
    if (s->have_audio) {
#ifdef USE_STREAM_OPUS
        /* RFC 7587: the Opus RTP clock is 48 kHz whatever the encoder runs at */
        rtp_track_init(&s->atrack, s->apt, s->acodec == MS_AC_OPUS ? 48000 : 8000,
                       WEBRTC_MTU, "timps", wrtc_rtp_out, s);
#else
        rtp_track_init(&s->atrack, s->apt, 8000, WEBRTC_MTU, "timps",
                       wrtc_rtp_out, s);
#endif
        s->atrack.ssrc = s->assrc;
    }

    if (fanqueue_init(&s->q, WEBRTC_QCAP) != 0) return -1;
    s->qinit = 1;
    hub_count_drops(&s->q, s->chn, HUB_DROP_WEBRTC);
    if (hub_subscribe(s->chn, &s->q) != 0) return -1;
    s->subbed = 1;
    s->cid = clients_add(CLI_WEBRTC, &s->peer, s->chn, s->ua);   /* peer is bound by now */
    /* One queue for both sources, exactly as an RTSP session does it: packets
     * carry their own media tag, so the ordering the hub published in is the
     * ordering that goes on the wire. */
    if (s->have_audio) {
        if (hub_subscribe(s->asrc, &s->q) != 0) return -1;
        s->subbed_a = 1;
    }
    /* Same reason RTSP's PLAY does it: without a keyframe now the tab stays
     * black until the next scheduled IDR. */
    hub_request_idr(s->chn);
    s->last_idr_us = ms_now_us();
    return 0;
}

/* 0 = keep going, -1 = session over */
static int drive_handshake(wrtc_session *s, int *connected)
{
    int r = ms_dtls_handshake(s->dtls);
    if (r == 0) {
        if (sess_start_media(s) != 0) {
            LOGW(MOD, "%s: DTLS up but media setup failed", s->id);
            return -1;
        }
        *connected = 1;
#ifdef USE_STREAM_OPUS
        LOGI(MOD, "%s: DTLS+SRTP up, streaming video%d pt=%d ssrc=%u%s",
             s->id, s->chn, s->pt, s->ssrc,
             !s->have_audio ? "" : s->acodec == MS_AC_OPUS ? " + Opus audio" :
             " + G.711 audio");
#else
        LOGI(MOD, "%s: DTLS+SRTP up, streaming video%d pt=%d ssrc=%u%s",
             s->id, s->chn, s->pt, s->ssrc,
             s->have_audio ? " + G.711 audio" : "");
#endif
    }
    return r < 0 ? -1 : 0;
}

#ifdef USE_WEBTORRENT
/* ICE checks from the camera to the remote viewer's candidates: they open
 * this side's NAT mapping towards the viewer, so the viewer's own checks
 * (it is the controlling, full-ICE side) can come in. Answers to them are
 * Binding Success Responses, which the demux below drops. Sending them
 * latches nothing: only an incoming check that passes MESSAGE-INTEGRITY sets
 * the peer, so the DTLS cookie note in dtls.c still holds. */
static void send_punch(wrtc_session *s)
{
    char user[96], tok[33];
    uint8_t txid[12], pkt[STUN_MAX_MSG];
    /* USERNAME is "<receiver ufrag>:<sender ufrag>"; expect_user is ours first */
    snprintf(user, sizeof user, "%s:%s", s->expect_user + 9, s->lufrag);
    auth_gen_token(tok);
    memcpy(txid, tok, sizeof txid);
    for (int i = 0; i < s->npunch; i++) {
        txid[0] = (uint8_t)(tok[0] + i);
        int n = stun_build_request(pkt, sizeof pkt, txid, user, s->rpwd,
                                   WEBRTC_PRIO_SRFLX, s->tiebreak);
        if (n > 0)
            sendto(s->fd, pkt, (size_t)n, 0, (struct sockaddr *)&s->punch[i],
                   sizeof s->punch[i]);
    }
}
#endif

/* Datagrams drained per loop pass. One recvfrom() per pass let a trivial UDP
 * flood to the (guessable) media port tail-drop the consent checks, DTLS and
 * RTCP this session lives on. */
#define WEBRTC_RX_BURST 32

static void *sess_thread(void *arg)
{
    wrtc_session *s = (wrtc_session *)arg;
    uint8_t buf[2048];
    int64_t born = ms_now_us(), last_rx = born;
    int connected = 0, got_key = 0;
#ifdef USE_WEBTORRENT
    int64_t next_punch = born;
#endif

    while (s->run) {
        struct pollfd p = { .fd = s->fd, .events = POLLIN, .revents = 0 };
#ifdef USE_WEBTORRENT
        int punching = s->npunch && !s->have_peer &&
                       ms_now_us() - born < WEBRTC_PUNCH_US;
        if (punching && ms_now_us() >= next_punch) {
            send_punch(s);
            next_punch = ms_now_us() + WEBRTC_PUNCH_MS * 1000;
        }
        int pr = poll(&p, 1, connected ? 0 : ((s->dtls) ? 20 : (punching ? 50 : 250)));
#else
        /* Once media flows the blocking wait moves to the fanqueue below, so
         * the socket is only drained, not waited on. */
        int pr = poll(&p, 1, connected ? 0 : ((s->dtls) ? 20 : 250));
#endif
        if (pr < 0) { if (errno == EINTR) continue; break; }
        int dead = 0;
        for (int k = 0; !dead && pr > 0 && (p.revents & POLLIN) && k < WEBRTC_RX_BURST; k++) {
            struct sockaddr_in from;
            socklen_t fl = sizeof from;
            int n = (int)recvfrom(s->fd, buf, sizeof buf, MSG_DONTWAIT,
                                  (struct sockaddr *)&from, &fl);
            if (n < 0) { if (errno == EINTR) continue; break; }   /* EAGAIN: drained */
            if (n > 0) {
                /* RFC 7983 demux on the first byte: 0-3 STUN, 20-63 DTLS,
                 * 128-191 RTP/RTCP. */
                if (buf[0] <= 3) {
                    stun_req rq;
                    if (stun_parse_request(buf, n, s->lpwd, s->expect_user, &rq)) {
                        uint8_t rsp[STUN_MAX_MSG];
                        int rn = stun_build_response(rsp, sizeof rsp, rq.txid,
                                                     &from, s->lpwd);
                        if (rn > 0)
                            sendto(s->fd, rsp, (size_t)rn, 0,
                                   (struct sockaddr *)&from, sizeof from);
                        /* Peer-reflexive learning (RFC 8445 7.3.1.3): the
                         * first authenticated source becomes the peer, and a
                         * nominated one replaces it until the handshake has
                         * completed - a multi-homed client's DTLS may already
                         * have started on a pair it then did not nominate.
                         * After that the transport is bound. */
                        if (!s->have_peer ||
                            (rq.use_candidate && !connected &&
                             !same_addr(&from, &s->peer))) {
                            s->peer = from;
                            s->have_peer = 1;
                            if (s->dtls) ms_dtls_set_peer(s->dtls, &from);
                            char ip[INET_ADDRSTRLEN] = "?";
                            inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
                            LOGI(MOD, "%s: ICE peer %s:%u%s", s->id, ip,
                                 ntohs(from.sin_port),
                                 rq.use_candidate ? " (nominated)" : "");
                        }
                        /* consent (RFC 7675) only from the bound peer: another
                         * pair's checks must not keep a dead session alive */
                        if (same_addr(&from, &s->peer)) last_rx = ms_now_us();
                    }
                } else if (buf[0] >= 20 && buf[0] <= 63) {
                    /* SECURITY INVARIANT (see the cookie note in dtls.c): DTLS
                     * is only ever fed from an address that already passed
                     * stun_parse_request()'s MESSAGE-INTEGRITY check above,
                     * which is what makes HelloVerifyRequest redundant here.
                     * Do not relax this condition. */
                    if (s->have_peer && same_addr(&from, &s->peer)) {
                        if (!s->dtls)
                            s->dtls = ms_dtls_new(g_dtls_ctx, s->fd, &s->peer);
                        if (s->dtls) {
                            /* one datagram per feed: drive it right away */
                            ms_dtls_feed(s->dtls, buf, n);
                            if (!connected) {
                                if (drive_handshake(s, &connected) < 0) dead = 1;
                            } else if (ms_dtls_read_post(s->dtls) < 0) {
                                LOGI(MOD, "%s: peer closed DTLS", s->id);
                                dead = 1;
                            }
                        }
                    }
                } else if (buf[0] >= 128 && buf[0] <= 191) {
                    /* rtcp-mux (RFC 5761 4): the second byte separates RTCP
                     * packet types from RTP payload types. RTP is only taken
                     * on a talk-back session; otherwise it is dropped. */
                    int ok = connected && n >= 2 && s->have_peer &&
                             same_addr(&from, &s->peer);
                    if (ok && buf[1] >= 192 && buf[1] <= 223) {
                        int pl = srtp_unprotect_rtcp(&s->srtp, buf, n);
                        if (pl > 0) {
                            last_rx = ms_now_us();
                            handle_rtcp(s, buf, pl);
                        }
                    }
#ifdef WRTC_TALK
                    else if (ok && s->talk) {
                        int pl = srtp_unprotect_rtp(&s->srtp, buf, n);
                        if (pl > 0) {
                            /* authenticated, from the bound peer: as good
                             * as a consent check */
                            last_rx = ms_now_us();
                            talk_rx(s, buf, pl);
                        }
                    }
#endif
                }
            }
        }
        if (dead) break;
        /* no datagram: still drives the handshake retransmission timer */
        if (s->dtls && !connected && drive_handshake(s, &connected) < 0) break;
        int64_t now = ms_now_us();
        if (connected) {
            fq_status qs;
            ms_pkt *pk = fanqueue_pop_ex(&s->q, WEBRTC_POP_MS, &qs);
            if (qs.closed) { pkt_unref(pk); break; }
            now = ms_now_us();
            /* only a video eviction breaks the GOP. Not gated on last_idr_us:
             * that throttles PLI/FIR, and a drop inside its window would go
             * unhealed - the hub rate-limits recovery per stream and
             * coalesces instead. */
            if (qs.dropped_video) hub_request_idr_recovery(s->chn);
            if (pk) {
                if (pk->media == MS_MEDIA_VIDEO) {
                    if (!got_key && pk->keyframe) got_key = 1;
                    int64_t t0 = got_key ? ms_now_us() : 0;
                    s->pace_bps = pace_rate(s, pk->len);
                    int sr = got_key ? rtp_send_h264(&s->vtrack, pk->data, pk->len,
                                                     pk->pts_us) : -1;
                    if (got_key) {
                        int64_t dt = ms_now_us() - t0;
                        if (dt > 30000) s->send_slow++;
                        if (dt > s->send_max_us) {
                            s->send_max_us = dt;
                            s->send_max_len = (int)pk->len;
                            s->send_max_key = pk->keyframe;
                        }
                    }
                    if (sr >= 0) {
                        rtp_sr_anchor(&s->vtrack,
                                      pk->enq_us > 0 ? pk->enq_us : now);
                        if (pk->enq_us > 0)
                            clients_latency(s->cid, now - pk->enq_us + pk->cap_age_us);
                    }
                } else if (pk->media == MS_MEDIA_AUDIO && s->have_audio) {
                    if (
#ifdef USE_STREAM_OPUS
                        (s->acodec == MS_AC_OPUS
                         ? rtp_send_opus(&s->atrack, pk->data, pk->len, pk->pts_us)
                         : rtp_send_g711(&s->atrack, pk->data, pk->len, pk->pts_us))
#else
                        rtp_send_g711(&s->atrack, pk->data, pk->len,
                                      pk->pts_us)
#endif
                        >= 0)
                        rtp_sr_anchor(&s->atrack,
                                      pk->enq_us > 0 ? pk->enq_us : now);
                }
                /* Nothing defers a send here (no batching), so the packet
                 * reference can go back as soon as rtp_send_* returns. */
                pkt_unref(pk);
            }
            rtp_maybe_sr(&s->vtrack, now);
            if (s->have_audio) rtp_maybe_sr(&s->atrack, now);
        }
        if (!connected && now - born > WEBRTC_SETUP_US) {
            LOGW(MOD, "%s: no ICE/DTLS completion within %llds - closing",
                 s->id, (long long)(WEBRTC_SETUP_US / 1000000));
            break;
        }
        if (now - last_rx > WEBRTC_IDLE_US) {
            LOGI(MOD, "%s: idle, closing", s->id);
            break;
        }
    }
    if (s->subbed) {
        int64_t bnow = ms_now_us();
        rtp_send_bye(&s->vtrack, bnow);
        if (s->subbed_a) rtp_send_bye(&s->atrack, bnow);
    }
    if (s->subbed)
        LOGI(MOD, "%s: resent %u packets on NACK (%u no longer held, %u over "
                  "budget, ring %u KB); longest video send %lld ms (%s, %d bytes), "
                  "%u over 30 ms",
             s->id, s->rtx_sent, s->rtx_gone, s->rtx_over,
             s->rtx ? s->rtx->size / 1024 : 0,
             (long long)(s->send_max_us / 1000), s->send_max_key ? "IDR" : "P",
             s->send_max_len, s->send_slow);
#ifdef WRTC_TALK
    talk_stop(s);
#endif
    sess_release(s);
    return NULL;
}

static int udp_bind(int port)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    int fl = fcntl(fd, F_GETFD, 0);
    if (fl >= 0) fcntl(fd, F_SETFD, fl | FD_CLOEXEC);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons((uint16_t)port);
    if (bind(fd, (struct sockaddr *)&a, sizeof a) < 0) { close(fd); return -1; }
    return fd;
}

/* Every session owns its own socket, so a single fixed webrtc.port would serve
 * exactly one viewer - the next bind() gets EADDRINUSE. Walk the configured
 * range instead (by default webrtc.port .. webrtc.port + cap - 1, so the range
 * is as wide as the session table). Port 0 stays one ephemeral bind: the OS
 * hands out a free port every time. */
static int udp_bind_session(void)
{
    if (!g_port_cfg) return udp_bind(0);
    for (int p = g_port_cfg; p <= g_port_max; p++) {
        int fd = udp_bind(p);
        if (fd >= 0) return fd;
    }
    return -1;
}

/* ---------------- WHEP ---------------- */

#ifdef USE_WEBTORRENT
/* A candidate address becomes the destination of our checks, so an offer
 * must not aim them at loopback, link-local, multicast/broadcast, "this
 * network", the camera's own address (own), or a port below 1024. Other
 * private addresses stay: a viewer on the same LAN is a real peer. */
static int punch_addr_ok(uint32_t h, uint32_t own, int port)
{
    return (h >> 24) != 0 && (h >> 24) != 127 && (h >> 16) != 0xA9FE &&
           h < 0xE0000000u && h != own && port >= 1024;
}

/* IPv4 UDP component-1 candidates of the offer, any level, deduplicated */
static void parse_punch(wrtc_session *s, const char *sdp, const char *local_ip)
{
    struct in_addr own = { 0 };
    inet_pton(AF_INET, local_ip, &own);
    for (const char *p = sdp; p && *p; ) {
        if (!strncmp(p, "a=candidate:", 12)) {
            char line[256], fnd[33], tr[8], addr[64], typ[16];
            int comp, port;
            unsigned prio;
            struct in_addr a;
            sdp_rest(p + 12, line, sizeof line);
            if (sscanf(line, "%32s %d %7s %u %63s %d typ %15s", fnd, &comp, tr,
                       &prio, addr, &port, typ) == 7 &&
                comp == 1 && !strcasecmp(tr, "udp") && port > 0 && port < 65536 &&
                inet_pton(AF_INET, addr, &a) == 1 &&
                punch_addr_ok(ntohl(a.s_addr), ntohl(own.s_addr), port)) {
                int dup = 0;
                for (int i = 0; i < s->npunch; i++)
                    if (s->punch[i].sin_addr.s_addr == a.s_addr &&
                        s->punch[i].sin_port == htons((uint16_t)port)) dup = 1;
                if (!dup && s->npunch < WEBRTC_PUNCH_MAX) {
                    struct sockaddr_in *d = &s->punch[s->npunch++];
                    memset(d, 0, sizeof *d);
                    d->sin_family = AF_INET;
                    d->sin_addr = a;
                    d->sin_port = htons((uint16_t)port);
                }
            }
        }
        const char *e = strchr(p, '\n');
        p = e ? e + 1 : NULL;
    }
}

/* Binding Request from the session socket to the STUN server: the public
 * address of exactly this socket, fresh per session. 1 = *out set. */
static int srflx_query(int fd, const struct sockaddr_in *stun, struct sockaddr_in *out)
{
    char tok[33];
    uint8_t txid[12], pkt[64], rsp[STUN_MAX_MSG];
    for (int t = 0; t < WEBRTC_STUN_TRIES; t++) {
        auth_gen_token(tok);
        memcpy(txid, tok, sizeof txid);
        int n = stun_build_request(pkt, sizeof pkt, txid, NULL, NULL, 0, NULL);
        if (n <= 0 || sendto(fd, pkt, (size_t)n, 0, (const struct sockaddr *)stun,
                             sizeof *stun) < 0) continue;
        int64_t end = ms_now_us() + WEBRTC_STUN_MS * 1000;
        for (;;) {
            int64_t left = (end - ms_now_us()) / 1000;
            if (left <= 0) break;
            struct pollfd pf = { .fd = fd, .events = POLLIN, .revents = 0 };
            if (poll(&pf, 1, (int)left) <= 0) continue;
            struct sockaddr_in from;
            socklen_t fl = sizeof from;
            int r = (int)recvfrom(fd, rsp, sizeof rsp, MSG_DONTWAIT,
                                  (struct sockaddr *)&from, &fl);
            if (r > 0 && from.sin_addr.s_addr == stun->sin_addr.s_addr &&
                stun_parse_success(rsp, r, txid, out))
                return 1;
        }
    }
    return 0;
}

static int answer_offer(const char *offer, const char *local_ip, int req_chn,
                        const char *agent, char *ans, int anscap, char *sid, int sidcap,
                        wrtc_remote *rm)
#else
int webrtc_whep(const char *offer, const char *local_ip, int req_chn,
                const char *agent, char *ans, int anscap, char *sid, int sidcap)
#endif
{
    if (!g_dtls_ctx) return 404;
    if (!offer || strncmp(offer, "v=0", 3)) return 400;

    sdp_offer off;
    if (sdp_parse(&off, offer) < 0) return 400;

    /* The one m-section that must be answerable: video. */
    sdp_msec *vm = NULL;
    for (int i = 0; i < off.nm; i++)
        if (!strcmp(off.m[i].kind, "video")) { vm = &off.m[i]; break; }
    if (!vm) return 400;
    /* "UDP/TLS/RTP/SAVPF" and friends. A plain RTP/AVP offer would be echoed
     * back and then wait forever for a DTLS handshake that is not coming. */
    if (!strstr(vm->proto, "SAVP")) return 400;

    char rufrag[64] = "";
    const char *p;
    if ((p = sdp_attr(&off, vm, "a=ice-ufrag:")) == NULL) return 400;
    if (sdp_tok(p, rufrag, sizeof rufrag) == (int)sizeof rufrag - 1 &&
        p[sizeof rufrag - 1] && !strchr(" \r\n", p[sizeof rufrag - 1])) {
        LOGW(MOD, "offer's ice-ufrag is longer than %d characters", (int)sizeof rufrag - 1);
        return 400;          /* a cut ufrag would never match the checks */
    }
    if (!rufrag[0]) return 400;
    /* We never send a Binding Request (ICE-lite), so the remote pwd is never
     * used - but an offer without one is malformed, and answering it would
     * leave the browser's checks unanswerable for a reason we chose not to
     * notice. */
#ifdef USE_WEBTORRENT
    char rpwd[257] = "";
    if ((p = sdp_attr(&off, vm, "a=ice-pwd:")) == NULL) return 400;
    /* kept for the hole punch; a cut pwd would sign checks nobody accepts */
    if (rm && sdp_tok(p, rpwd, sizeof rpwd) == (int)sizeof rpwd - 1) return 400;
#else
    if (!sdp_attr(&off, vm, "a=ice-pwd:")) return 400;
#endif

    uint8_t peer_fp[32];
    if ((p = sdp_attr(&off, vm, "a=fingerprint:")) == NULL ||
        parse_fingerprint(p, peer_fp) != 0) {
        LOGW(MOD, "offer has no usable sha-256 a=fingerprint");
        return 400;
    }
    /* We answer a=setup:passive, so the offerer has to be willing to be the
     * DTLS client. A passive offerer would leave both ends waiting. */
    {
        char setup[16] = "";
        if ((p = sdp_attr(&off, vm, "a=setup:")) != NULL)
            sdp_tok(p, setup, sizeof setup);
        if (setup[0] && strcmp(setup, "actpass") && strcmp(setup, "active")) {
            LOGW(MOD, "offer wants a=setup:%s - we can only be passive", setup);
            return 400;
        }
    }

    for (int i = 0; i < off.nm; i++)
        if (!off.m[i].mid[0]) {
            const char *mp = sdp_line_n(off.m[i].beg, off.m[i].end, "a=mid:");
            if (mp) sdp_tok(mp, off.m[i].mid, sizeof off.m[i].mid);
            if (!off.m[i].mid[0]) snprintf(off.m[i].mid, sizeof off.m[i].mid,
                                           "%d", i);
        }

    int chn = g_chn_cfg;
#ifdef USE_WEBTORRENT
    if (rm) {
        /* a=x-raptor-stream: 1 = sub stream, anything else main; then the
         * other stream when the chosen one is not running or not H264 */
        int want = rm->stream == 1 ? 1 : 0, vc = -1;
        chn = -1;
        for (int k = 0; k < 2 && chn < 0; k++) {
            int c = k ? !want : want;
            if (c < MS_MAX_VSTREAM && hub_get_video_params(c, &vc, NULL, NULL, NULL) &&
                vc == MS_VC_H264) chn = c;
        }
        if (chn < 0) return WRTC_NO_H264;
    } else
#endif
    if (req_chn >= 0) {
        /* an explicit ?chn= for a stream that is not running is the client's
         * mistake, not a warm-up to wait out */
        if (req_chn >= MS_MAX_VSTREAM ||
            !hub_get_video_params(req_chn, NULL, NULL, NULL, NULL)) {
            LOGW(MOD, "offer asks for video%d, which is not running", req_chn);
            return 400;
        }
        chn = req_chn;
    }
    {
        int vc = -1;
        if (hub_get_video_params(chn, &vc, NULL, NULL, NULL) && vc != MS_VC_H264) {
            LOGW(MOD, "video%d is not H264 - WebRTC carries H264 only", chn);
            return 400;
        }
    }

    /* Same warm-up RTSP's DESCRIBE does: encoding is on-demand, so on a fresh
     * boot the SPS the answer's profile-level-id and sprop-parameter-sets come
     * from does not exist until something subscribes. */
    vparam vp;
    int vready = hub_get_vparam(chn, &vp) && vparam_ready(&vp);
    if (!vready) {
        fanqueue wq;
        int winit = fanqueue_init(&wq, 4) == 0;
        int wsub = winit && hub_subscribe(chn, &wq) == 0;
        hub_request_idr_warmup(chn);
        for (int i = 0; i < 200 && !vready; i++) {
            if (hub_get_vparam(chn, &vp) && vparam_ready(&vp)) { vready = 1; break; }
            usleep(10000);
        }
        if (wsub)  hub_unsubscribe(chn, &wq);
        if (winit) fanqueue_free(&wq);
    }
    if (!vready) {
        LOGW(MOD, "no SPS/PPS for video%d - cannot answer", chn);
        return 503;
    }

    char ptstr[8] = "";
    int pt = pick_h264_pt(vm, &vp, ptstr, sizeof ptstr);
    if (pt < 0) {
        LOGW(MOD, "offer carries no H264 with packetization-mode=1");
        return 400;
    }
    vm->accept = 1;

    /* Audio: only if the daemon really encodes G.711 AND the offer carries it
     * AND the offerer put both mids in one BUNDLE group (this endpoint has a
     * single ICE transport, so two separate transports cannot be answered).
     * Anything else leaves the audio m-section answered with port 0 rather
     * than negotiating a codec that would never carry a packet. */
    sdp_msec *am = NULL;
    int apt = -1, acodec = MS_AC_NONE, arate = 0, ach = 0;
    int asrc = HUB_AUDIO_SRC;
    for (int i = 0; i < off.nm; i++)
        if (!strcmp(off.m[i].kind, "audio")) { am = &off.m[i]; break; }
    if (am) {
        /* Primary source first (unchanged behaviour when audio.codec is
         * already G.711); otherwise the optional audio.codec2 side-encode,
         * which exists precisely because AAC cannot ride this transport. */
        if (!hub_get_audio(&acodec, &arate, &ach)) acodec = MS_AC_NONE;
#ifdef USE_STREAM_OPUS
        int pcodec = acodec;
#endif
        if (acodec != MS_AC_PCMU && acodec != MS_AC_PCMA) {
            if (hub_get_audio2(&acodec, &arate, &ach)) asrc = HUB_AUDIO_SRC2;
            else acodec = MS_AC_NONE;
        }
        if ((acodec == MS_AC_PCMU || acodec == MS_AC_PCMA) &&
            strstr(am->proto, "SAVP") &&
            bundle_has(&off, vm->mid) && bundle_has(&off, am->mid))
            apt = pick_g711_pt(am, acodec);
#ifdef USE_WEBTORRENT
        /* The viewer page relays a copy of its offer stripped to Opus, but
         * its browser holds the full offer, which has PCMU (0) because
         * share.js prefers it; PCMA is not in it. So PCMU only. */
        if (rm && apt < 0 && acodec == MS_AC_PCMU && strstr(am->proto, "SAVP") &&
            bundle_has(&off, vm->mid) && bundle_has(&off, am->mid))
            apt = 0;
#endif
#ifdef USE_STREAM_OPUS
        /* without a G.711 match: audio.codec = opus as is */
        if (apt < 0 && pcodec == MS_AC_OPUS && strstr(am->proto, "SAVP") &&
            bundle_has(&off, vm->mid) && bundle_has(&off, am->mid) &&
            (apt = pick_opus_pt(am)) >= 0) {
            acodec = MS_AC_OPUS;
            asrc = HUB_AUDIO_SRC;
        }
#endif
        if (apt >= 0) am->accept = 1;
        else LOGI(MOD, "audio m-section answered with port 0 (hub codec %d, "
                       "no matching G.711 payload type in one BUNDLE)", acodec);
    }
#ifdef WRTC_TALK
    /* talk-back: the browser sends with the codec of the answer, so PCMU only */
    int talk = rm && rm->talk && am && am->accept && acodec == MS_AC_PCMU &&
               offer_sends(&off, am);
#endif

    pthread_mutex_lock(&g_mx);
    wrtc_session *s = NULL;
#ifdef USE_WEBTORRENT
    /* remote viewers share the slots with LAN WHEP but never take more than
     * webtorrent.max_sessions of them, and never evict anyone */
    int nremote = 0;
    for (int i = 0; i < WEBRTC_MAX_SESSIONS; i++)
        if (g_sess[i].used && g_sess[i].remote) nremote++;
    if (!rm || nremote < rm->max_remote)
#endif
    for (int i = 0; i < WEBRTC_MAX_SESSIONS; i++)
        if (!g_sess[i].used) { s = &g_sess[i]; break; }
#ifdef USE_WEBTORRENT
    if (!s) { pthread_mutex_unlock(&g_mx); return rm ? WRTC_FULL : 503; }
#else
    if (!s) { pthread_mutex_unlock(&g_mx); return 503; }
#endif
    memset(s, 0, sizeof *s);
    s->gen  = ++g_gen_ctr;
    s->used = 1;
    s->fd = -1;
    s->cid = -1;
    pthread_mutex_unlock(&g_mx);

    s->chn = chn;
    if (agent) {
        strncpy(s->ua, agent, sizeof s->ua - 1);
        s->ua[sizeof s->ua - 1] = 0;
    }
    s->pt  = pt;
    s->nack = offer_has_nack(vm, ptstr);
    memcpy(s->peer_fp, peer_fp, sizeof s->peer_fp);
    if (am && am->accept) { s->have_audio = 1; s->apt = apt; s->asrc = asrc; }
#ifdef WRTC_TALK
    s->talk = talk;
#endif
#ifdef USE_STREAM_OPUS
    s->acodec = acodec;
#endif
#ifdef USE_WEBTORRENT
    if (rm) {
        s->remote = 1;
        memcpy(s->rpwd, rpwd, sizeof s->rpwd);
        parse_punch(s, offer, local_ip);
        rm->audio = s->have_audio;
    }
#endif

    /* ICE credentials: auth_gen_token() is the /dev/urandom-backed generator
     * the control token already uses. 8 hex chars of ufrag and 32 of pwd sit
     * well inside RFC 8445's 4/22-character minimums.
     * Assembled in locals and copied in: building expect_user straight from
     * s->lufrag has source and destination inside the same object, which
     * -Wrestrict flags. */
    char tok[33], lufrag[9];
    auth_gen_token(s->id);
    auth_gen_token(tok);
    memcpy(lufrag, tok, 8);
    lufrag[8] = 0;
    auth_gen_token(s->lpwd);
    memcpy(s->lufrag, lufrag, sizeof lufrag);
    snprintf(s->expect_user, sizeof s->expect_user, "%s:%s", lufrag, rufrag);

    /* The SSRC has to be known here, not in rtp_track_init(): the answer
     * announces it in a=ssrc so the browser can bind the incoming stream to
     * this transceiver without waiting to infer it. */
    auth_gen_token(tok);
    tok[8] = 0;
    s->ssrc = (uint32_t)strtoul(tok, NULL, 16);
    if (!s->ssrc) s->ssrc = 1;
    if (s->have_audio) {
        /* Distinct from the video SSRC: it is what separates the two streams
         * inside the one bundled transport, and it keys their SRTP rollover
         * counters apart (srtp.h). */
        auth_gen_token(tok);
        tok[8] = 0;
        s->assrc = (uint32_t)strtoul(tok, NULL, 16);
        if (!s->assrc || s->assrc == s->ssrc) s->assrc = s->ssrc ^ 0x5A5A5A5Au;
        if (!s->assrc) s->assrc = 2;
    }

    s->fd = udp_bind_session();
    if (s->fd < 0) {
        LOGE(MOD, "cannot bind udp port %d-%d: %s", g_port_cfg,
             g_port_cfg ? g_port_max : 0, strerror(errno));
        sess_release(s);
        return 503;
    }
    {
        struct sockaddr_in a;
        socklen_t al = sizeof a;
        if (getsockname(s->fd, (struct sockaddr *)&a, &al) != 0) {
            sess_release(s);
            return 503;
        }
        s->port = ntohs(a.sin_port);
    }
#ifdef USE_WEBTORRENT
    struct sockaddr_in sx;
    int have_sx = 0;
    if (rm) {
        auth_gen_token(tok);
        memcpy(s->tiebreak, tok, sizeof s->tiebreak);
        rm->srflx_ok = -1;
        if (rm->stun) {
            have_sx = srflx_query(s->fd, rm->stun, &sx);
            rm->srflx_ok = have_sx;
            if (have_sx) {
                char sip[INET_ADDRSTRLEN];
                inet_ntop(AF_INET, &sx.sin_addr, sip, sizeof sip);
                snprintf(rm->srflx, sizeof rm->srflx, "%s:%u", sip, ntohs(sx.sin_port));
                /* a camera with a public address has nothing to add */
                if (!strcmp(sip, local_ip) && ntohs(sx.sin_port) == s->port) have_sx = 0;
            }
        }
    }
#endif

    char fmtp[1024];
    int fn = vparam_sdp_fmtp(&vp, pt, fmtp, sizeof fmtp);
    /* snprintf semantics: a too-small buffer returns what it WOULD have
     * written, so a bare >0 test used to accept a silently cut sprop line. */
    if (fn <= 0 || fn >= (int)sizeof fmtp) { sess_release(s); return 500; }

    /* o= sess-id must be a NUMERIC string (RFC 4566 5.2) - the session's hex
     * id is fine for the Location header but not here. */
    static unsigned long long sdp_sid;
    if (!sdp_sid) sdp_sid = (unsigned long long)time(NULL) + 2208988800ULL;

    sdpbuf b = { ans, anscap, 0, 0 };
    sb_add(&b,
        "v=0\r\n"
        "o=- %llu 1 IN IP4 %s\r\n"
        "s=-\r\n"
        "t=0 0\r\n"
        "a=ice-lite\r\n",
        sdp_sid, local_ip);
    /* Only the mids actually answered may stay in the group (RFC 8843 7.3.2):
     * a rejected m-line listed in BUNDLE is a malformed answer. */
    sb_add(&b, "a=group:BUNDLE");
    for (int i = 0; i < off.nm; i++)
        if (off.m[i].accept) sb_add(&b, " %s", off.m[i].mid);
    sb_add(&b, "\r\na=msid-semantic: WMS timps\r\n");

    for (int i = 0; i < off.nm; i++) {
        sdp_msec *m = &off.m[i];
        if (!m->accept) {
            /* RFC 3264 6: a rejected stream keeps its place and its format
             * list, and gets port 0. Echo the offer's first format so the
             * m-line stays syntactically valid. */
            char f1[32] = "0";        /* "webrtc-datachannel" is 18 */
            sdp_tok(m->fmts, f1, sizeof f1);
            sb_add(&b, "m=%s 0 %s %s\r\nc=IN IP4 %s\r\na=mid:%s\r\n"
                       "a=inactive\r\n",
                   m->kind, m->proto, f1[0] ? f1 : "0", local_ip, m->mid);
            continue;
        }
        int is_video = (m == vm);
        sb_add(&b,
            "m=%s %d %s %d\r\n"
            "c=IN IP4 %s\r\n"
            "a=mid:%s\r\n"
            "a=rtcp-mux\r\n"
            "a=ice-ufrag:%s\r\n"
            "a=ice-pwd:%s\r\n"
            "a=fingerprint:sha-256 %s\r\n"
            "a=setup:passive\r\n"
            "a=%s\r\n",
            m->kind, s->port, m->proto, is_video ? pt : apt, local_ip, m->mid,
            s->lufrag, s->lpwd, ms_dtls_fingerprint(g_dtls_ctx),
#ifdef WRTC_TALK
            !is_video && s->talk ? "sendrecv" :
#endif
            "sendonly");
        if (is_video) {
            char nl[40] = "";
            /* only answered when it was offered (RFC 4585 4.2) */
            if (s->nack) snprintf(nl, sizeof nl, "a=rtcp-fb:%d nack\r\n", pt);
            sb_add(&b,
                "a=rtpmap:%d H264/90000\r\n"
                "%s"
                "a=rtcp-fb:%d nack pli\r\n"
                "a=rtcp-fb:%d ccm fir\r\n"
                "%s"
                "a=msid:timps timps-video\r\n"
                "a=ssrc:%u cname:timps\r\n"
                "a=ssrc:%u msid:timps timps-video\r\n",
                pt, nl, pt, pt, fmtp, s->ssrc, s->ssrc);
        }
#ifdef USE_STREAM_OPUS
        else if (acodec == MS_AC_OPUS) {
            sb_add(&b,
                "a=rtpmap:%d opus/48000/2\r\n"
                "a=ptime:40\r\n"
                "a=msid:timps timps-audio\r\n"
                "a=ssrc:%u cname:timps\r\n"
                "a=ssrc:%u msid:timps timps-audio\r\n",
                apt, s->assrc, s->assrc);
        }
#endif
        else {
            sb_add(&b,
                /* 40 ms is what the AI capture actually delivers per frame
                 * (numPerFrm = rate*40/1000 in hal_ingenic.c), so that is what
                 * one G.711 RTP packet carries. */
                "a=rtpmap:%d %s/8000\r\n"
                "a=ptime:40\r\n"
                "a=msid:timps timps-audio\r\n"
                "a=ssrc:%u cname:timps\r\n"
                "a=ssrc:%u msid:timps timps-audio\r\n",
                apt, acodec == MS_AC_PCMA ? "PCMA" : "PCMU",
                s->assrc, s->assrc);
        }
#ifdef USE_WEBTORRENT
        sb_add(&b, "a=candidate:1 1 udp 2130706431 %s %d typ host\r\n",
               local_ip, s->port);
        if (have_sx) {
            char sip[INET_ADDRSTRLEN];
            inet_ntop(AF_INET, &sx.sin_addr, sip, sizeof sip);
            sb_add(&b, "a=candidate:2 1 udp %u %s %u typ srflx raddr %s rport %d\r\n",
                   WEBRTC_PRIO_SRFLX, sip, ntohs(sx.sin_port), local_ip, s->port);
        }
        sb_add(&b, "a=end-of-candidates\r\n");
#else
        sb_add(&b,
            "a=candidate:1 1 udp 2130706431 %s %d typ host\r\n"
            "a=end-of-candidates\r\n", local_ip, s->port);
#endif
    }
    if (b.ovf) { sess_release(s); return 500; }
    snprintf(sid, (size_t)sidcap, "%s", s->id);

#ifdef USE_WEBTORRENT
    /* the offer may have outlived webrtc_stop()'s wait */
    pthread_mutex_lock(&g_mx);
    int stopping = g_stopping;
    pthread_mutex_unlock(&g_mx);
    if (stopping) { sess_release(s); return 503; }
#endif
    s->run = 1;
    /* MS_STACK_CONN, not MS_STACK_UTIL: this thread runs an mbedTLS
     * handshake, the same reason httpd.c's connection threads use it. */
    if (ms_thread_create(&s->thr, MS_STACK_CONN, sess_thread, s) != 0) {
        LOGE(MOD, "cannot start session thread");
        sess_release(s);
        return 503;
    }
    pthread_detach(s->thr);
#if defined(USE_STREAM_OPUS) || defined(USE_WEBTORRENT)
    const char *via = "WHEP";
    const char *atx = s->have_audio ? (acodec == MS_AC_PCMA ? ", PCMA" : ", PCMU") : "";
#ifdef USE_WEBTORRENT
    if (rm) via = "WebTorrent";
#endif
#ifdef USE_STREAM_OPUS
    if (s->have_audio && acodec == MS_AC_OPUS) atx = ", Opus";
#endif
    const char *ttx = "";
#ifdef WRTC_TALK
    if (s->talk) ttx = ", talk-back";
#endif
    LOGI(MOD, "%s: answered %s offer, ICE-lite candidate %s:%d, video%d H264 pt=%d%s%s%s",
         s->id, via, local_ip, s->port, chn, pt, atx,
         s->have_audio && s->asrc == HUB_AUDIO_SRC2 ? " (codec2)" : "", ttx);
#else
    LOGI(MOD, "%s: answered WHEP offer, ICE-lite candidate %s:%d, H264 pt=%d%s%s",
         s->id, local_ip, s->port, pt,
         s->have_audio ? (acodec == MS_AC_PCMA ? ", PCMA" : ", PCMU") : "",
         s->have_audio && s->asrc == HUB_AUDIO_SRC2 ? " (codec2)" : "");
#endif
    return 201;
}

#ifdef USE_WEBTORRENT
int webrtc_whep(const char *offer, const char *local_ip, int req_chn,
                const char *agent, char *ans, int anscap, char *sid, int sidcap)
{
    return answer_offer(offer, local_ip, req_chn, agent, ans, anscap, sid, sidcap, NULL);
}

int webrtc_answer_remote(const char *offer, const char *local_ip, wrtc_remote *rm,
                         char *ans, int anscap, char *sid, int sidcap)
{
    pthread_mutex_lock(&g_mx);
    int ok = g_dtls_ctx && !g_stopping;
    if (ok) g_inflight++;
    pthread_mutex_unlock(&g_mx);
    if (!ok) return 404;
    int rc = answer_offer(offer, local_ip, -1, "webtorrent", ans, anscap, sid, sidcap, rm);
    pthread_mutex_lock(&g_mx);
    g_inflight--;
    pthread_mutex_unlock(&g_mx);
    return rc;
}

int webrtc_close_remote(void)
{
    int n = 0;
    pthread_mutex_lock(&g_mx);
    for (int i = 0; i < WEBRTC_MAX_SESSIONS; i++)
        if (g_sess[i].used && g_sess[i].remote && g_sess[i].run) {
            g_sess[i].run = 0;           /* the session thread releases it */
            n++;
        }
    pthread_mutex_unlock(&g_mx);
    return n;
}

void webrtc_remote_talk_off(void)
{
#ifdef WRTC_TALK
    pthread_mutex_lock(&g_mx);
    for (int i = 0; i < WEBRTC_MAX_SESSIONS; i++)
        if (g_sess[i].used && g_sess[i].remote) g_sess[i].talk = 0;
    pthread_mutex_unlock(&g_mx);
#endif
}

int webrtc_remote_sessions(void)
{
    int n = 0;
    pthread_mutex_lock(&g_mx);
    for (int i = 0; i < WEBRTC_MAX_SESSIONS; i++)
        if (g_sess[i].used && g_sess[i].remote) n++;
    pthread_mutex_unlock(&g_mx);
    return n;
}

const char *webrtc_remote_audio(void)
{
    int ac = MS_AC_NONE, a2 = MS_AC_NONE, r, ch;
    if (!hub_get_audio(&ac, &r, &ch)) ac = MS_AC_NONE;
    /* the viewer's offer has PCMU, not PCMA (see answer_offer) */
    if (ac == MS_AC_PCMU) return "pcmu";
    if (ac != MS_AC_PCMA && hub_get_audio2(&a2, &r, &ch) && a2 == MS_AC_PCMU)
        return "pcmu";
#ifdef USE_STREAM_OPUS
    if (ac == MS_AC_OPUS) return "opus";
#endif
    return "none";
}
#endif

int webrtc_delete(const char *id)
{
    if (!g_dtls_ctx || !id || !*id) return 404;
    /* The id is 128 bits from auth_gen_token(); nothing else about the URL is
     * trusted, and the route itself already ran the /control auth rules. */
    wrtc_session *s = NULL;
    unsigned gen = 0;
    pthread_mutex_lock(&g_mx);
    for (int i = 0; i < WEBRTC_MAX_SESSIONS; i++)
        if (g_sess[i].used && !strcmp(g_sess[i].id, id)) {
            s = &g_sess[i];
            gen = s->gen;
            s->run = 0;          /* the session thread releases everything */
            break;
        }
    pthread_mutex_unlock(&g_mx);
    if (!s) return 404;

    /* Answer only once the slot is actually free (or has been handed to a new
     * session, which means ours finished), so a 200 is not a promise. */
    for (int w = 0; w < WEBRTC_DELETE_WAIT_MS / 10; w++) {
        pthread_mutex_lock(&g_mx);
        int gone = !s->used || s->gen != gen;
        pthread_mutex_unlock(&g_mx);
        if (gone) { LOGI(MOD, "%s: closed by DELETE", id); return 200; }
        usleep(10000);
    }
    /* Marked, not yet reaped: the thread is in a bounded wait and will free
     * the slot on its own. Still a success from the client's point of view. */
    LOGW(MOD, "%s: DELETE marked the session but it has not finished yet", id);
    return 200;
}

void webrtc_start(const ms_config *cfg)
{
    if (!cfg->webrtc_enabled) return;
    g_port_cfg = cfg->webrtc_port;
    g_port_max = cfg->webrtc_port_max;
    if (g_port_cfg) {
        if (g_port_max < g_port_cfg)
            g_port_max = g_port_cfg + WEBRTC_MAX_SESSIONS - 1;
        if (g_port_max > 65535) g_port_max = 65535;
    }
    g_chn_cfg  = cfg->webrtc_channel;
    g_dtls_ctx = ms_dtls_ctx_new(cfg->http_tls_cert, cfg->http_tls_key);
    if (!g_dtls_ctx) {
        LOGE(MOD, "webrtc.enabled=1 but no usable DTLS certificate (%s / %s) "
                  "- /webrtc/whep stays disabled",
             cfg->http_tls_cert, cfg->http_tls_key);
        return;
    }
    LOGI(MOD, "WHEP endpoint /webrtc/whep ready (ICE-lite + DTLS-SRTP, H264 "
              "video%d); fingerprint %s", g_chn_cfg,
         ms_dtls_fingerprint(g_dtls_ctx));
    if (g_port_cfg)
        LOGI(MOD, "media udp %d-%d, one port per session (%d slots)",
             g_port_cfg, g_port_max, WEBRTC_MAX_SESSIONS);
}

void webrtc_stop(void)
{
    if (!g_dtls_ctx) return;
#ifdef USE_WEBTORRENT
    pthread_mutex_lock(&g_mx);
    g_stopping = 1;              /* no new remote offer from here on */
    pthread_mutex_unlock(&g_mx);
#endif
    for (int i = 0; i < WEBRTC_MAX_SESSIONS; i++) g_sess[i].run = 0;
    int live = 0;
    /* 1 s: a session thread's longest blocking wait is the 250 ms pre-DTLS
     * poll, and main()'s shutdown guillotine still has to cover the vendor
     * teardown after this. */
    for (int w = 0; w < 100; w++) {
        live = 0;
#ifdef USE_WEBTORRENT
        /* an offer still in answer_offer() may yet start a session */
        pthread_mutex_lock(&g_mx);
        live = g_inflight;
        for (int i = 0; i < WEBRTC_MAX_SESSIONS; i++) g_sess[i].run = 0;
        pthread_mutex_unlock(&g_mx);
#endif
        for (int i = 0; i < WEBRTC_MAX_SESSIONS; i++) live += g_sess[i].used;
        if (!live) break;
        usleep(10000);
    }
    if (live) {
        /* A session thread still holds this config (and its ssl contexts point
         * into it). Leaking one struct at shutdown is the lesser evil - and
         * the pointer stays set too: a pre-DTLS session still passes it to
         * ms_dtls_new(). */
        LOGW(MOD, "%d session(s) still running at stop - leaving the DTLS "
                  "context allocated", live);
        return;
    }
    ms_dtls_ctx_free(g_dtls_ctx);
    g_dtls_ctx = NULL;
}

#endif /* USE_WEBRTC */
