/* wt.c - WebTorrent tracker client (see wt.h). */
#ifdef USE_WEBTORRENT
#include "wt.h"
#include "wt_proto.h"
#include "wt_ws.h"
#include "../config.h"
#include "../log.h"
#include "../util.h"
#include "../tls.h"
#include "../err_codes.h"
#include "../webrtc/webrtc.h"
#ifdef USE_BACKCHANNEL
#include "../rtsp/backchannel.h"
#endif

#include <mbedtls/sha256.h>
#include <mbedtls/platform_util.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <netdb.h>
#include <pthread.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <netinet/in.h>

#define MOD "WEBTORRENT"

#define WT_MAX_TRACKERS   3
#define WT_SLOTS          (2 * WT_MAX_TRACKERS)  /* room for stopping threads */
#define WT_CONNECT_MS     10000
#define WT_PING_US        (30LL * 1000000)
#define WT_DEAD_US        (75LL * 1000000)
#define WT_ANNOUNCE_DEF_S 120
#define WT_ANNOUNCE_MIN_S 60
#define WT_BACKOFF_MAX_S  60
/* a session that held this long earns the short backoff again */
#define WT_STABLE_S       30
#define WT_RATE_PER_S     10
#define WT_ANS_CAP        4096
#define WT_CA_FILE        "/etc/ssl/certs/ca-certificates.crt"
/* longest blocking step between two stop checks */
#define WT_SLICE_MS       200
/* STUN server address: re-resolved after this, or sooner after a failure */
#define WT_STUN_TTL_S     300
#define WT_STUN_RETRY_S   30
#define zeroize(p, n)     mbedtls_platform_zeroize((p), (n))

enum { TS_CONNECTING, TS_ANNOUNCED, TS_BACKOFF };
static const char *const ts_name[] = { "connecting", "announced", "backoff" };

typedef struct {
    volatile int used;         /* a thread owns the slot */
    volatile int stop;
    int         verify;
    char        url[96];
    ms_stopgate gate;
    pthread_t   thr;
    /* status, under g_wt.mx */
    int         state;
    int64_t     since_us;
    int         last_err;
    /* thread-local */
    int         interval;
    int64_t     rl_t0;
    int         rl_n;
    int         quiet;         /* connect failures already reported */
    int         stun_retry;    /* the last STUN query failed */
} wt_trk;

typedef struct {
    unsigned offers, answered, bad_auth, replay, full, no_h264, oversize,
             stun_fail, malformed, rate_limited, failed;
} wt_counters;

static struct {
    pthread_mutex_t mx;
    int             started, running, state_err;
    char            key[WT_KEY_CAP];           /* effective key */
    uint8_t         ih[WT_ID_LEN];
    uint8_t         peer_id[WT_ID_LEN];
    unsigned        key_gen;
    char            trackers[sizeof g_cfg.webtorrent.tracker];
    int             verify;
    char            stun_host[sizeof g_cfg.webtorrent.stun_server];
    int             stun_port;
    unsigned        stun_gen;
    int             max_sessions;
    int             talk;
    wt_replay       replay;          /* answered offer_ids */
    wt_replay       refused;         /* authenticated but not answered */
    char            srflx_last[24];
    wt_counters     n;
    ms_tls_cctx    *cc[2];
    int             cc_refs[2];
    wt_trk          trk[WT_SLOTS];
} g_wt = { .mx = PTHREAD_MUTEX_INITIALIZER };

static pthread_mutex_t g_sup_mx = PTHREAD_MUTEX_INITIALIZER;
/* one offer at a time across all trackers (a viewer sends one offer to one
 * tracker, so this rarely waits) */
static pthread_mutex_t g_offer_mx = PTHREAD_MUTEX_INITIALIZER;

void wt_sha256(const void *const *part, const size_t *len, int n, uint8_t out[32])
{
    mbedtls_sha256_context c;
    mbedtls_sha256_init(&c);
    mbedtls_sha256_starts(&c, 0);
    for (int i = 0; i < n; i++)
        mbedtls_sha256_update(&c, (const unsigned char *)part[i], len[i]);
    mbedtls_sha256_finish(&c, out);
    mbedtls_sha256_free(&c);
}

#define CNT(f) do { pthread_mutex_lock(&g_wt.mx); g_wt.n.f++; \
                    pthread_mutex_unlock(&g_wt.mx); } while (0)

static void trk_set(wt_trk *t, int st, int err)
{
    pthread_mutex_lock(&g_wt.mx);
    if (t->state != st) t->since_us = ms_now_us();
    t->state = st;
    if (err >= 0) t->last_err = err;
    pthread_mutex_unlock(&g_wt.mx);
}

/* ---------------- transport ---------------- */

typedef struct { int fd; ms_tls_conn *tls; volatile int *stop; } trk_io;

/* waits at most WT_SLICE_MS per call, so every read loop sees a stop */
static int io_rd(void *ctx, void *b, int n, int timeout_ms)
{
    trk_io *x = (trk_io *)ctx;
    if (*x->stop) return -1;
    if (!(x->tls && ms_tls_pending(x->tls) > 0)) {
        struct pollfd p = { .fd = x->fd, .events = POLLIN, .revents = 0 };
        int pr = poll(&p, 1, timeout_ms < WT_SLICE_MS ? timeout_ms : WT_SLICE_MS);
        if (pr == 0 || (pr < 0 && errno == EINTR)) return 0;
        if (pr < 0) return -1;
    }
    if (x->tls) return ms_tls_cread(x->tls, b, n);
    int r = (int)recv(x->fd, b, (size_t)n, 0);
    if (r < 0 && (errno == EINTR || errno == EAGAIN)) return 0;
    return r > 0 ? r : -1;
}

static int io_wr(void *ctx, const void *b, int n)
{
    trk_io *x = (trk_io *)ctx;
    if (x->tls) return ms_tls_write(x->tls, b, n);
    int off = 0;
    while (off < n) {
        int r = (int)send(x->fd, (const char *)b + off, (size_t)(n - off), MSG_NOSIGNAL);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        off += r;
    }
    return n;
}

/* wss://host[:port][/path] or ws:// (no TLS: for a local test tracker) */
static int parse_url(const char *url, int *tls, char *host, size_t hc, int *port,
                     char *path, size_t pc)
{
    const char *p;
    if (!strncmp(url, "wss://", 6)) { *tls = 1; p = url + 6; *port = 443; }
    else if (!strncmp(url, "ws://", 5)) { *tls = 0; p = url + 5; *port = 80; }
    else return -1;
    size_t hl = strcspn(p, ":/");
    if (!hl || hl >= hc) return -1;
    for (size_t i = 0; i < hl; i++) {
        char c = p[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '-')) return -1;
    }
    memcpy(host, p, hl);
    host[hl] = 0;
    p += hl;
    if (*p == ':') {
        char *e;
        long v = strtol(p + 1, &e, 10);
        if (e == p + 1 || v < 1 || v > 65535) return -1;
        *port = (int)v;
        p = e;
    }
    if (!*p) p = "/";
    if (*p != '/' || strlen(p) >= pc) return -1;
    for (const char *q = p; *q; q++) if (*q <= ' ' || *q > '~') return -1;
    strcpy(path, p);
    return 0;
}

static int tcp_connect(wt_trk *t, const char *host, int port)
{
    struct addrinfo hints, *ai = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;           /* IPv4: the host candidate is IPv4 */
    hints.ai_socktype = SOCK_STREAM;
    char ps[8];
    snprintf(ps, sizeof ps, "%d", port);
    if (getaddrinfo(host, ps, &hints, &ai) != 0) return -1;
    int fd = -1;
    for (struct addrinfo *a = ai; a && fd < 0 && !t->stop; a = a->ai_next) {
        fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) break;
        fcntl(fd, F_SETFD, FD_CLOEXEC);
        int fl = fcntl(fd, F_GETFL, 0);
        fcntl(fd, F_SETFL, fl | O_NONBLOCK);
        int r = connect(fd, a->ai_addr, a->ai_addrlen);
        if (r < 0 && errno == EINPROGRESS) {
            int64_t end = ms_now_us() + WT_CONNECT_MS * 1000LL;
            r = -1;
            while (!t->stop && ms_now_us() < end) {
                struct pollfd p = { .fd = fd, .events = POLLOUT, .revents = 0 };
                int pr = poll(&p, 1, WT_SLICE_MS);
                if (pr > 0) {
                    int err = 0;
                    socklen_t el = sizeof err;
                    getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el);
                    r = err ? -1 : 0;
                    break;
                }
                if (pr < 0 && errno != EINTR) break;
            }
        }
        if (r != 0) { close(fd); fd = -1; continue; }
        fcntl(fd, F_SETFL, fl);
        /* bounds a read inside a TLS record and every write */
        struct timeval tv = { WT_CONNECT_MS / 1000, 0 };
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    }
    freeaddrinfo(ai);
    return fd;
}

static int stun_resolve(const char *host, int port, struct sockaddr_in *out)
{
    struct addrinfo hints, *ai = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    char ps[8];
    snprintf(ps, sizeof ps, "%d", port);
    if (!host[0] || getaddrinfo(host, ps, &hints, &ai) != 0 || !ai) return 0;
    memcpy(out, ai->ai_addr, sizeof *out);
    freeaddrinfo(ai);
    return 1;
}

/* The tracker socket's own address is loopback when the tracker is reached
 * through a local proxy or tunnel; take the source address of the default
 * route instead (no packet is sent by a UDP connect). */
static void route_ip(const struct sockaddr_in *to, char *lip, size_t cap)
{
    struct sockaddr_in d, a;
    socklen_t al = sizeof a;
    if (to) d = *to;
    else {
        memset(&d, 0, sizeof d);
        d.sin_family = AF_INET;
        d.sin_port = htons(53);
        d.sin_addr.s_addr = htonl(0x08080808);
    }
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return;
    if (connect(fd, (struct sockaddr *)&d, sizeof d) == 0 &&
        getsockname(fd, (struct sockaddr *)&a, &al) == 0 && a.sin_addr.s_addr != htonl(INADDR_ANY) &&
        (ntohl(a.sin_addr.s_addr) >> 24) != 127)
        inet_ntop(AF_INET, &a.sin_addr, lip, cap);
    close(fd);
}

/* The CA bundle (host: 121 certificates, ~360 KB heap) is parsed once per
 * verify mode and shared; outside g_wt.mx so GET /control does not wait. */
static ms_tls_cctx *cc_get(int i, int *ca_missing)
{
    *ca_missing = 0;
    pthread_mutex_lock(&g_wt.mx);
    ms_tls_cctx *c = g_wt.cc[i];
    if (c) g_wt.cc_refs[i]++;
    pthread_mutex_unlock(&g_wt.mx);
    if (c) return c;
    ms_tls_cctx *n = ms_tls_cctx_new(i, WT_CA_FILE, ca_missing);
    if (!n) return NULL;
    pthread_mutex_lock(&g_wt.mx);
    if (!g_wt.cc[i]) { g_wt.cc[i] = n; n = NULL; }
    c = g_wt.cc[i];
    g_wt.cc_refs[i]++;
    pthread_mutex_unlock(&g_wt.mx);
    ms_tls_cctx_free(n);
    return c;
}

static void cc_put(int i)
{
    pthread_mutex_lock(&g_wt.mx);
    g_wt.cc_refs[i]--;
    pthread_mutex_unlock(&g_wt.mx);
}

/* ---------------- tracker protocol ---------------- */

static int send_announce(wt_ws *ws, const uint8_t ih[WT_ID_LEN],
                         const uint8_t pid[WT_ID_LEN], const char *event)
{
    char b[512];
    wt_jbuf j = { b, sizeof b, 0, 0 };
    wt_jb_raw(&j, "{\"action\":\"announce\",\"info_hash\":");
    wt_jb_bin(&j, ih, WT_ID_LEN);
    wt_jb_raw(&j, ",\"peer_id\":");
    wt_jb_bin(&j, pid, WT_ID_LEN);
    wt_jb_raw(&j, ",\"numwant\":0,\"uploaded\":0,\"downloaded\":0,\"left\":0,\"event\":\"");
    wt_jb_raw(&j, event);
    wt_jb_raw(&j, "\"}");
    return j.ovf ? -1 : wt_ws_send(ws, 1, b, (int)j.len);
}

static int json_id(const char *m, const char *e, const char *name, uint8_t out[WT_ID_LEN])
{
    const char *ve, *v = wt_json_member(m, e, name, &ve);
    char s[4 * WT_ID_LEN + 1];
    int n = v ? wt_json_str(v, ve, s, sizeof s) : -1;
    return (n >= 0 && wt_utf8_bin(s, (size_t)n, out, WT_ID_LEN) == 0) ? 0 : -1;
}

/* webtorrent.talk only counts with the backchannel set up at boot and the
 * speaker on */
static int wt_talk_ok(int cfg_talk)
{
#ifdef USE_BACKCHANNEL
    config_str_lock();
    int spk = g_cfg.audio.spk_enabled;
    config_str_unlock();
    return cfg_talk && spk && bc_available();
#else
    (void)cfg_talk;
    return 0;
#endif
}

static void trk_offer(wt_trk *t, wt_ws *ws, const char *m, const char *e,
                      const char *host, const char *lip, const struct sockaddr_in *stun)
{
    static ms_ratelog rl_auth = MS_RATELOG_INIT, rl_fail = MS_RATELOG_INIT;
    unsigned muted;
    uint8_t oid[WT_ID_LEN], vpid[WT_ID_LEN], ih[WT_ID_LEN];
    if (t->stop) return;
    CNT(offers);
    int64_t now = ms_now_us();
    if (now - t->rl_t0 >= 1000000) { t->rl_t0 = now; t->rl_n = 0; }
    if (++t->rl_n > WT_RATE_PER_S) { CNT(rate_limited); return; }
    if (json_id(m, e, "offer_id", oid) || json_id(m, e, "peer_id", vpid)) {
        CNT(malformed);
        return;
    }
    const char *oe, *ob = wt_json_member(m, e, "offer", &oe), *se;
    const char *sv = ob ? wt_json_member(ob, oe, "sdp", &se) : NULL;
    char *sdp = sv ? (char *)malloc(WT_MSG_MAX + 1) : NULL;
    int sl = sdp ? wt_json_str(sv, se, sdp, WT_MSG_MAX + 1) : -1;
    if (sl <= 0 || (size_t)sl != strlen(sdp)) {
        CNT(malformed);
        free(sdp);
        return;
    }

    char key[WT_KEY_CAP], *ans = NULL, *js = NULL;
    uint8_t pid[WT_ID_LEN];
    pthread_mutex_lock(&g_offer_mx);
    pthread_mutex_lock(&g_wt.mx);
    memcpy(key, g_wt.key, sizeof key);
    memcpy(ih, g_wt.ih, sizeof ih);
    memcpy(pid, g_wt.peer_id, sizeof pid);
    int maxs = g_wt.max_sessions;
    int talk = g_wt.talk;
    unsigned gen = g_wt.key_gen;
    int seen = wt_replay_has(&g_wt.replay, oid) || wt_replay_has(&g_wt.refused, oid);
    if (seen) g_wt.n.replay++;
    pthread_mutex_unlock(&g_wt.mx);
    if (seen) goto out;
    {   /* a relayed message for the room this key left */
        uint8_t mih[WT_ID_LEN];
        if (json_id(m, e, "info_hash", mih) == 0 && memcmp(mih, ih, WT_ID_LEN)) goto out;
    }

    /* the HMAC comes before anything parses the SDP */
    char auth[WT_AUTH_HEX + 2];
    if (wt_sdp_take_attr(sdp, "x-raptor-auth", auth, sizeof auth) ||
        !wt_auth_ok(key, oid, sdp, auth)) {
        CNT(bad_auth);
        if (ms_ratelog_due(&rl_auth, &muted))
            LOGW(MOD, "offer via %s rejected: not signed with the share key (+%u)",
                 host, muted);
        goto out;
    }
    char st[4];
    int stream = -1;
    if (!wt_sdp_take_attr(sdp, "x-raptor-stream", st, sizeof st) &&
        st[0] >= '0' && st[0] <= '9' && !st[1]) stream = st[0] - '0';

    wrtc_remote rm;
    memset(&rm, 0, sizeof rm);
    rm.stream = stream;
    rm.max_remote = maxs;
    rm.talk = talk;
    rm.stun = stun;
    rm.srflx_ok = -1;
    char sid[33] = "";
    ans = (char *)malloc(WT_ANS_CAP);
    int rc = ans ? webrtc_answer_remote(sdp, lip, &rm, ans, WT_ANS_CAP - 96, sid, sizeof sid)
                 : 503;
    pthread_mutex_lock(&g_wt.mx);
    /* webtorrent.talk went off while this offer was being answered */
    int talk_off = talk && !g_wt.talk;
    /* refusals in their own ring: they must not push answered ids out */
    wt_replay_add(rc == 201 ? &g_wt.replay : &g_wt.refused, oid);
    int stale = g_wt.key_gen != gen;
    if (rm.srflx_ok == 0) { g_wt.n.stun_fail++; t->last_err = ERR_WT_STUN; t->stun_retry = 1; }
    if (rm.srflx_ok == 1) {
        memcpy(g_wt.srflx_last, rm.srflx, sizeof g_wt.srflx_last);
        if (t->last_err == ERR_WT_STUN) t->last_err = 0;
    }
    if (rc == WRTC_FULL) g_wt.n.full++;
    else if (rc == WRTC_NO_H264) g_wt.n.no_h264++;
    else if (rc != 201) g_wt.n.failed++;
    pthread_mutex_unlock(&g_wt.mx);
    if (talk_off) webrtc_remote_talk_off();
    if (rm.srflx_ok == 0 && ms_ratelog_due(&rl_fail, &muted))
        LOGW(MOD, "no reply from the STUN server: answering with the host "
                  "candidate only, remote viewers behind NAT may not connect (+%u)", muted);
    if (rc == 201 && (stale || t->stop)) {
        /* the key was rotated or the feature stopped meanwhile */
        webrtc_delete(sid);
        goto out;
    }
    if (rc != 201) {
        if (ms_ratelog_due(&rl_fail, &muted))
            LOGI(MOD, "offer via %s not answered: %s (+%u)", host,
                 rc == WRTC_FULL ? "webtorrent.max_sessions reached or no free WebRTC slot" :
                 rc == WRTC_NO_H264 ? "no running H264 stream" : "offer not usable",
                 muted);
        goto out;
    }

    char tag[WT_AUTH_HEX + 1];
    wt_auth_tag(key, "answer", oid, ans, tag);
    size_t al = strlen(ans);
    snprintf(ans + al, WT_ANS_CAP - al, "a=x-raptor-auth:%s\r\n", tag);

    size_t jc = 2 * strlen(ans) + 512;
    js = (char *)malloc(jc);
    wt_jbuf j = { js, js ? jc : 0, 0, js ? 0 : 1 };
    wt_jb_raw(&j, "{\"action\":\"announce\",\"info_hash\":");
    wt_jb_bin(&j, ih, WT_ID_LEN);
    wt_jb_raw(&j, ",\"peer_id\":");
    wt_jb_bin(&j, pid, WT_ID_LEN);
    wt_jb_raw(&j, ",\"to_peer_id\":");
    wt_jb_bin(&j, vpid, WT_ID_LEN);
    wt_jb_raw(&j, ",\"answer\":{\"type\":\"answer\",\"sdp\":");
    wt_jb_str(&j, ans);
    wt_jb_raw(&j, "},\"offer_id\":");
    wt_jb_bin(&j, oid, WT_ID_LEN);
    wt_jb_raw(&j, "}");
    if (j.ovf || wt_ws_send(ws, 1, js, (int)j.len) != 0) {
        webrtc_delete(sid);
        CNT(failed);
        LOGW(MOD, "answer via %s not sent", host);
    } else {
        CNT(answered);
        LOGI(MOD, "answered an offer via %s (session %s, %zu bytes)", host, sid, j.len);
    }
out:
    pthread_mutex_unlock(&g_offer_mx);
    zeroize(key, sizeof key);
    free(js);
    free(ans);
    free(sdp);
}

static void trk_message(wt_trk *t, wt_ws *ws, int len, const char *host,
                        const char *lip, const struct sockaddr_in *stun)
{
    const char *m = ws->msg, *e = m + len, *ve, *v;
    if ((v = wt_json_member(m, e, "offer", &ve)) && *v == '{') {
        trk_offer(t, ws, m, e, host, lip, stun);
        return;
    }
    if ((v = wt_json_member(m, e, "failure reason", &ve))) {
        static ms_ratelog rl = MS_RATELOG_INIT;
        unsigned muted;
        char r[96];
        int n = wt_json_str(v, ve, r, sizeof r);
        for (int i = 0; i < n; i++) if (r[i] < ' ' || r[i] > '~') r[i] = '?';
        if (ms_ratelog_due(&rl, &muted))
            LOGW(MOD, "%s refused the announce: %s (+%u)", host, n > 0 ? r : "?", muted);
        trk_set(t, TS_ANNOUNCED, ERR_WT_REFUSED);
    }
    if ((v = wt_json_member(m, e, "interval", &ve))) {
        int iv = atoi(v);
        if (iv > 0)
            t->interval = iv < WT_ANNOUNCE_MIN_S ? WT_ANNOUNCE_MIN_S : iv > 3600 ? 3600 : iv;
    }
}

/* One connection: returns how long it stayed announced, in seconds (-1 never) */
static int trk_session(wt_trk *t)
{
    char host[96], path[96], hosthdr[112], lip[INET_ADDRSTRLEN] = "0.0.0.0";
    int tls, port, ca_missing = 0, vf = 0, cci = -1, ret = -1;
    if (parse_url(t->url, &tls, host, sizeof host, &port, path, sizeof path)) {
        if (!t->quiet) LOGW(MOD, "tracker URL '%s' not usable (wss://host[:port][/path])", t->url);
        t->quiet = 1;
        trk_set(t, TS_BACKOFF, ERR_WT_TRACKER);
        return -1;
    }
    trk_set(t, TS_CONNECTING, -1);
    trk_io io = { -1, NULL, &t->stop };
    wt_ws ws;
    memset(&ws, 0, sizeof ws);
    const char *why = NULL;
    int err = ERR_WT_TRACKER;

    io.fd = tcp_connect(t, host, port);
    if (t->stop) goto done;
    if (io.fd < 0) { why = "unreachable"; goto done; }
    if (tls) {
        cci = t->verify ? 1 : 0;
        ms_tls_cctx *cc = cc_get(cci, &ca_missing);
        if (!cc) {
            cci = -1;
            why = ca_missing ? "CA bundle " WT_CA_FILE " missing, refusing an unverified "
                               "connection (webtorrent.tls_verify = 0 overrides)"
                             : "TLS setup failed";
            if (ca_missing) err = ERR_WT_CA_MISSING;
            goto done;
        }
        io.tls = ms_tls_connect(cc, io.fd, host, WT_CONNECT_MS, &t->stop, &vf);
        if (t->stop) goto done;
        if (!io.tls) {
            why = vf ? "certificate not valid for this host" : "TLS handshake failed";
            if (vf) err = ERR_WT_TLS_VERIFY;
            goto done;
        }
    } else if (!t->quiet) {
        LOGW(MOD, "%s: plain ws://, the tracker path is not encrypted", host);
    }
    if ((port == 443 && tls) || (port == 80 && !tls)) snprintf(hosthdr, sizeof hosthdr, "%s", host);
    else snprintf(hosthdr, sizeof hosthdr, "%s:%d", host, port);
    wt_io wio = { &io, io_rd, io_wr };
    int hr = wt_ws_handshake(&wio, hosthdr, path, WT_CONNECT_MS);
    if (t->stop) goto done;
    if (hr) {
        why = hr == -3 ? "WebSocket accept key wrong" : hr == -2 ? "no WebSocket upgrade"
                       : "WebSocket upgrade timed out";
        goto done;
    }
    if (wt_ws_init(&ws, &wio)) { why = "out of memory"; goto done; }
    {
        struct sockaddr_in a;
        socklen_t al = sizeof a;
        if (getsockname(io.fd, (struct sockaddr *)&a, &al) == 0)
            inet_ntop(AF_INET, &a.sin_addr, lip, sizeof lip);
    }

    uint8_t ih[WT_ID_LEN], pid[WT_ID_LEN];
    char sh[sizeof g_wt.stun_host];
    pthread_mutex_lock(&g_wt.mx);
    memcpy(ih, g_wt.ih, sizeof ih);
    memcpy(pid, g_wt.peer_id, sizeof pid);
    unsigned gen = g_wt.key_gen, sgen = g_wt.stun_gen;
    memcpy(sh, g_wt.stun_host, sizeof sh);
    int sport = g_wt.stun_port;
    pthread_mutex_unlock(&g_wt.mx);
    struct sockaddr_in stun;
    int have_stun = stun_resolve(sh, sport, &stun);
    if (!have_stun) LOGW(MOD, "STUN server %s:%d does not resolve", sh, sport);
    if (!strncmp(lip, "127.", 4) || !strcmp(lip, "0.0.0.0"))
        route_ip(have_stun ? &stun : NULL, lip, sizeof lip);
    int64_t stun_t = ms_now_us();
    t->stun_retry = 0;

    if (send_announce(&ws, ih, pid, "started")) { why = "announce not sent"; goto done; }
    trk_set(t, TS_ANNOUNCED, have_stun ? 0 : ERR_WT_STUN);
    LOGI(MOD, "announced on %s", host);
    t->quiet = 0;
    t->interval = WT_ANNOUNCE_DEF_S;
    int64_t t0 = ms_now_us(), last_rx = t0, last_ping = t0, last_ann = t0;
    unsigned seen_over = 0;
    ret = 0;
    while (!t->stop) {
        int64_t now = ms_now_us();
        pthread_mutex_lock(&g_wt.mx);
        unsigned g = g_wt.key_gen, s = g_wt.stun_gen;
        uint8_t nih[WT_ID_LEN];
        memcpy(nih, g_wt.ih, sizeof nih);
        if (s != sgen) { memcpy(sh, g_wt.stun_host, sizeof sh); sport = g_wt.stun_port; }
        pthread_mutex_unlock(&g_wt.mx);
        if (g != gen) {
            /* rotated: leave the old room, join the new one now */
            send_announce(&ws, ih, pid, "stopped");
            memcpy(ih, nih, sizeof ih);
            gen = g;
            if (send_announce(&ws, ih, pid, "started")) break;
            last_ann = now;
        }
        /* a new server, a failed query or an old address: resolve again */
        if (s != sgen || now - stun_t >= (int64_t)WT_STUN_TTL_S * 1000000 ||
            ((t->stun_retry || !have_stun) && now - stun_t >= (int64_t)WT_STUN_RETRY_S * 1000000)) {
            int had = have_stun;
            sgen = s;
            stun_t = now;
            t->stun_retry = 0;
            have_stun = stun_resolve(sh, sport, &stun);
            if (have_stun != had || !have_stun)
                trk_set(t, TS_ANNOUNCED, have_stun ? 0 : ERR_WT_STUN);
        }
        if (now - last_ann >= (int64_t)t->interval * 1000000) {
            if (send_announce(&ws, ih, pid, "started")) break;
            last_ann = now;
        }
        if (now - last_ping >= WT_PING_US) {
            if (wt_ws_send(&ws, 9, "tp", 2)) break;
            last_ping = now;
        }
        if (now - last_rx > WT_DEAD_US) { why = "silent for 75 s"; break; }
        int any = 0;
        int n = wt_ws_recv(&ws, 1000, &any);
        if (any) last_rx = ms_now_us();
        if (ws.oversize != seen_over) {
            pthread_mutex_lock(&g_wt.mx);
            g_wt.n.oversize += ws.oversize - seen_over;
            pthread_mutex_unlock(&g_wt.mx);
            seen_over = ws.oversize;
        }
        if (n < 0) { why = "connection closed"; break; }
        if (n > 0) trk_message(t, &ws, n, host, lip, have_stun ? &stun : NULL);
    }
    if (t->stop) {
        send_announce(&ws, ih, pid, "stopped");
        wt_ws_send(&ws, 8, "\x03\xe8", 2);
        why = NULL;
    }
    ret = (int)((ms_now_us() - t0) / 1000000);
done:
    if (t->stop) why = NULL;
    if (why) {
        if (!t->quiet)
            LOGW(MOD, "%s: %s (retrying quietly)", host, why);
        else
            LOGD(MOD, "%s: %s", host, why);
        t->quiet = 1;
        trk_set(t, TS_BACKOFF, err);
    }
    wt_ws_free(&ws);
    if (io.tls) ms_tls_close(io.tls);
    if (cci >= 0) cc_put(cci);
    if (io.fd >= 0) close(io.fd);
    return ret;
}

static void *trk_thread(void *arg)
{
    wt_trk *t = (wt_trk *)arg;
    int backoff = 1;
    while (!t->stop) {
        int held = trk_session(t);
        if (t->stop) break;
        if (held >= WT_STABLE_S) backoff = 1;
        trk_set(t, TS_BACKOFF, -1);
        uint8_t j = 0;
        wt_random(&j, 1);
        if (ms_stopgate_wait(&t->gate, backoff * 1000 + (j * backoff * 250) / 255)) break;
        if (backoff < WT_BACKOFF_MAX_S) {
            backoff *= 2;
            if (backoff > WT_BACKOFF_MAX_S) backoff = WT_BACKOFF_MAX_S;
        }
    }
    pthread_mutex_lock(&g_wt.mx);
    t->used = 0;
    pthread_mutex_unlock(&g_wt.mx);
    return NULL;
}

/* ---------------- supervisor ---------------- */

/* under g_wt.mx */
static void stop_all(void)
{
    for (int i = 0; i < WT_SLOTS; i++)
        if (g_wt.trk[i].used && !g_wt.trk[i].stop) {
            g_wt.trk[i].stop = 1;
            ms_stopgate_stop(&g_wt.trk[i].gate);
        }
    g_wt.running = 0;
}

/* under g_wt.mx; 0 = at least one thread started (or the list is empty) */
static int start_all(const char *list, int verify)
{
    static ms_ratelog rl = MS_RATELOG_INIT;
    unsigned muted;
    char urls[WT_MAX_TRACKERS][96];
    int nu = 0, started = 0;
    for (const char *p = list; *p && nu < WT_MAX_TRACKERS; ) {
        while (*p == ',' || *p == ' ') p++;
        size_t l = strcspn(p, ", ");
        if (!l) break;
        if (l < sizeof urls[0]) {
            memcpy(urls[nu], p, l);
            urls[nu++][l] = 0;
        } else if (ms_ratelog_due(&rl, &muted)) {
            LOGW(MOD, "tracker URL of %zu characters skipped (max %zu) (+%u)",
                 l, sizeof urls[0] - 1, muted);
        }
        p += l;
    }
    int free_slots = 0;
    for (int i = 0; i < WT_SLOTS; i++) free_slots += !g_wt.trk[i].used;
    if (free_slots < nu) return -1;   /* stopping threads still hold slots */
    for (int k = 0, i = 0; k < nu && i < WT_SLOTS; i++) {
        wt_trk *t = &g_wt.trk[i];
        if (t->used) continue;
        memset(t, 0, sizeof *t);
        snprintf(t->url, sizeof t->url, "%s", urls[k++]);
        t->verify = verify;
        t->since_us = ms_now_us();
        ms_stopgate_init(&t->gate);
        t->used = 1;
        /* MS_STACK_CONN: a TLS handshake and webrtc_answer_remote() run here */
        if (ms_thread_create(&t->thr, MS_STACK_CONN, trk_thread, t) != 0) {
            t->used = 0;
            if (ms_ratelog_due(&rl, &muted))
                LOGE(MOD, "cannot start the tracker thread for %s (+%u)", t->url, muted);
            continue;
        }
        pthread_detach(t->thr);
        started++;
    }
    if (!nu && ms_ratelog_due(&rl, &muted))
        LOGW(MOD, "webtorrent.tracker lists no usable URL (+%u)", muted);
    return (nu && !started) ? -1 : 0;
}

static int persist_key(const char *k)
{
    const char *keys[1] = { "webtorrent.share_key" }, *vals[1] = { k };
    return (g_cfg_path && g_cfg_path[0]) ? config_write_keys(g_cfg_path, keys, vals, 1) : -1;
}

/* The one place a key is made: new when force or none is set; stored in
 * g_cfg and written to the file at once. Under g_sup_mx. 0 = new key stored
 * and written, 1 = nothing to do, 2 = stored but not written, -1 = failed. */
static int key_make_locked(int force)
{
    char nk[sizeof g_cfg.webtorrent.share_key];
    config_str_lock();
    int have = g_cfg.webtorrent.share_key[0] != 0;
    config_str_unlock();
    if (have && !force) return 1;
    memset(nk, 0, sizeof nk);
    if (wt_random_alnum(nk, 20) != 0) return -1;
    int r = persist_key(nk) == 0 ? 0 : 2;
    config_str_lock();
    memcpy(g_cfg.webtorrent.share_key, nk, sizeof nk);
    config_str_unlock();
    zeroize(nk, sizeof nk);
    if (r) LOGW(MOD, "share key not saved to the config file: the link changes "
                     "after a restart");
    return r;
}

int wt_key_make(int force)
{
    pthread_mutex_lock(&g_sup_mx);
    int r = key_make_locked(force);
    pthread_mutex_unlock(&g_sup_mx);
    return r;
}

void wt_start(void)
{
    char rid[13];
    pthread_mutex_lock(&g_wt.mx);
    memcpy(g_wt.peer_id, "-TP0001-", 8);
    if (wt_random_alnum(rid, 12) == 0) memcpy(g_wt.peer_id + 8, rid, 12);
    else memcpy(g_wt.peer_id + 8, "000000000000", 12);
    g_wt.started = 1;
    pthread_mutex_unlock(&g_wt.mx);
    wt_tick();
}

void wt_tick(void)
{
    pthread_mutex_lock(&g_sup_mx);
    if (!g_wt.started) { pthread_mutex_unlock(&g_sup_mx); return; }
    int en;
    config_str_lock();
    en = g_cfg.webtorrent.enabled;
    config_str_unlock();
    /* once: the link has to survive a reboot */
    if (en && key_make_locked(0) == 0)
        LOGI(MOD, "generated a share key (POST /control "
                  "{\"webtorrent\":{\"action\":\"share\"}} returns the link)");
    ms_wt_cfg c;
    config_str_lock();
    c = g_cfg.webtorrent;
    config_str_unlock();
    char eff[WT_KEY_CAP];
    int keyok = c.share_key[0] && wt_key_effective(c.share_key, eff, sizeof eff) == 0;
    zeroize(c.share_key, sizeof c.share_key);
    int rtc = webrtc_available();
    int want = c.enabled && rtc && keyok;
    int talk = wt_talk_ok(c.talk), talk_off;

    pthread_mutex_lock(&g_wt.mx);
    int err = !c.enabled ? 0 : !rtc ? ERR_WT_NO_WEBRTC : !keyok ? ERR_WT_KEY : 0;
    if (err && err != g_wt.state_err)
        LOGW(MOD, "%s", err == ERR_WT_NO_WEBRTC
             ? "webtorrent.enabled = 1 needs WebRTC (webrtc.enabled and a DTLS certificate)"
             : "webtorrent.share_key must be 8 to 26 characters 0x21..0x7e");
    g_wt.state_err = err;
    int rekeyed = 0;
    if (keyok && strcmp(eff, g_wt.key)) {
        rekeyed = g_wt.key[0] != 0;
        memcpy(g_wt.key, eff, sizeof g_wt.key);
        wt_info_hash(g_wt.key, g_wt.ih);
        memset(&g_wt.replay, 0, sizeof g_wt.replay);
        memset(&g_wt.refused, 0, sizeof g_wt.refused);
        g_wt.key_gen++;
    }
    zeroize(eff, sizeof eff);
    if (strcmp(c.stun_server, g_wt.stun_host) || c.stun_port != g_wt.stun_port) {
        memcpy(g_wt.stun_host, c.stun_server, sizeof g_wt.stun_host);
        g_wt.stun_port = c.stun_port;
        g_wt.stun_gen++;
    }
    g_wt.max_sessions = c.max_sessions;
    talk_off = g_wt.talk && !talk;
    g_wt.talk = talk;
    if (g_wt.running && (!want || strcmp(c.tracker, g_wt.trackers) ||
                         c.tls_verify != g_wt.verify)) {
        stop_all();
        LOGI(MOD, "%s", want ? "tracker settings changed, reconnecting" : "stopped");
    }
    if (want && !g_wt.running && start_all(c.tracker, c.tls_verify) == 0) {
        memcpy(g_wt.trackers, c.tracker, sizeof g_wt.trackers);
        g_wt.verify = c.tls_verify;
        g_wt.running = 1;
    }
    for (int i = 0; i < 2; i++)
        if (g_wt.cc[i] && !g_wt.cc_refs[i] && (!g_wt.running || i != (g_wt.verify ? 1 : 0))) {
            ms_tls_cctx_free(g_wt.cc[i]);
            g_wt.cc[i] = NULL;
        }
    pthread_mutex_unlock(&g_wt.mx);
    if (talk_off) webrtc_remote_talk_off();
    /* an old link or a switched-off feature must not keep a viewer */
    if (!want || rekeyed) {
        int n = webrtc_close_remote();
        if (n) LOGI(MOD, "closed %d remote session(s): %s", n,
                    rekeyed ? "share key changed" : "remote viewing off");
    }
    pthread_mutex_unlock(&g_sup_mx);
}

void wt_stop_signal(void)
{
    pthread_mutex_lock(&g_sup_mx);
    pthread_mutex_lock(&g_wt.mx);
    g_wt.started = 0;
    stop_all();
    pthread_mutex_unlock(&g_wt.mx);
    pthread_mutex_unlock(&g_sup_mx);
}

void wt_stop(void)
{
    wt_stop_signal();
    int live = 0;
    /* every network wait checks stop within WT_SLICE_MS; a thread inside
     * getaddrinfo() cannot be woken. It is detached, only touches g_wt, and
     * webrtc_stop() refuses its offer, so it is left behind. */
    for (int w = 0; w < 30; w++) {
        live = 0;
        pthread_mutex_lock(&g_wt.mx);
        for (int i = 0; i < WT_SLOTS; i++) live += g_wt.trk[i].used;
        pthread_mutex_unlock(&g_wt.mx);
        if (!live) break;
        usleep(10000);
    }
    pthread_mutex_lock(&g_wt.mx);
    for (int i = 0; i < 2; i++)
        if (g_wt.cc[i] && !g_wt.cc_refs[i]) { ms_tls_cctx_free(g_wt.cc[i]); g_wt.cc[i] = NULL; }
    zeroize(g_wt.key, sizeof g_wt.key);
    pthread_mutex_unlock(&g_wt.mx);
    if (live) LOGW(MOD, "%d tracker thread(s) still running at stop", live);
}

/* ---------------- /control ---------------- */

int wt_share_json(char *buf, size_t cap)
{
    char k[sizeof g_cfg.webtorrent.share_key], url[sizeof g_cfg.webtorrent.viewer_url];
    char eff[WT_KEY_CAP], full[sizeof url + 3 * WT_KEY_CAP + 8];
    char je[2 * WT_KEY_CAP], ju[2 * sizeof full];
    config_str_lock();
    memcpy(k, g_cfg.webtorrent.share_key, sizeof k);
    memcpy(url, g_cfg.webtorrent.viewer_url, sizeof url);
    config_str_unlock();
    int ok = wt_key_effective(k, eff, sizeof eff) == 0;
    zeroize(k, sizeof k);
    if (!ok) return -1;
    size_t o = (size_t)snprintf(full, sizeof full, "%s#key=", url);
    for (const char *p = eff; *p && o + 4 < sizeof full; p++) {
        unsigned char c = (unsigned char)*p;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '_' || c == '-' || c == '.' || c == '~')
            full[o++] = (char)c;
        else
            o += (size_t)snprintf(full + o, sizeof full - o, "%%%02X", c);
    }
    full[o] = 0;
    ms_json_esc(eff, je, sizeof je);
    ms_json_esc(full, ju, sizeof ju);
    int n = snprintf(buf, cap, "{\"key\":\"%s\",\"url\":\"%s\"}", je, ju);
    zeroize(eff, sizeof eff);
    zeroize(je, sizeof je);
    zeroize(full, sizeof full);
    zeroize(ju, sizeof ju);
    return n;
}

int wt_caps_json(char *buf, size_t cap)
{
    config_str_lock();
    int en = g_cfg.webtorrent.enabled;
    config_str_unlock();
    return snprintf(buf, cap, "\"webtorrent\":{\"available\":%d,\"enabled\":%d},",
                    webrtc_available(), en);
}

int wt_status_json(char *buf, size_t cap)
{
    ms_wt_cfg c;
    config_str_lock();
    c = g_cfg.webtorrent;
    config_str_unlock();
    zeroize(c.share_key, sizeof c.share_key);
    char jt[2 * sizeof c.tracker], js[2 * sizeof c.stun_server], jv[2 * sizeof c.viewer_url];
    ms_json_esc(c.tracker, jt, sizeof jt);
    ms_json_esc(c.stun_server, js, sizeof js);
    ms_json_esc(c.viewer_url, jv, sizeof jv);
    int sessions = webrtc_remote_sessions();
    const char *audio = webrtc_remote_audio();
    int talk = c.enabled && wt_talk_ok(c.talk) && !strcmp(audio, "pcmu");
    size_t o = 0;
#define WAPP(...) do { int _n = snprintf(buf + (o < cap ? o : cap), o < cap ? cap - o : 0, \
                                         __VA_ARGS__); if (_n > 0) o += (size_t)_n; } while (0)
    pthread_mutex_lock(&g_wt.mx);
    WAPP("\"webtorrent\":{\"enabled\":%d,\"state\":\"%s\",\"error\":%d,"
         "\"tracker\":\"%s\",\"stun_server\":\"%s\",\"stun_port\":%d,\"tls_verify\":%d,"
         "\"viewer_url\":\"%s\",\"max_sessions\":%d,\"sessions\":%d,\"audio\":\"%s\","
         "\"talk\":%d,"
         "\"srflx_last\":\"%s\",\"trackers\":[",
         c.enabled, !c.enabled ? "off" : g_wt.state_err ? "error" : "on", g_wt.state_err,
         jt, js, c.stun_port, c.tls_verify, jv, c.max_sessions, sessions,
         audio, talk, g_wt.srflx_last);
    int first = 1;
    int64_t now = ms_now_us();
    for (int i = 0; i < WT_SLOTS; i++) {
        wt_trk *t = &g_wt.trk[i];
        if (!t->used || t->stop) continue;
        char ju[2 * sizeof t->url];
        ms_json_esc(t->url, ju, sizeof ju);
        WAPP("%s{\"url\":\"%s\",\"state\":\"%s\",\"since\":%lld,\"last_error\":%d}",
             first ? "" : ",", ju, ts_name[t->state],
             (long long)((now - t->since_us) / 1000000), t->last_err);
        first = 0;
    }
    wt_counters n = g_wt.n;
    pthread_mutex_unlock(&g_wt.mx);
    WAPP("],\"counters\":{\"offers\":%u,\"answered\":%u,\"bad_auth\":%u,\"replay\":%u,"
         "\"full\":%u,\"no_h264\":%u,\"oversize\":%u,\"stun_fail\":%u,\"malformed\":%u,"
         "\"rate_limited\":%u,\"failed\":%u}}",
         n.offers, n.answered, n.bad_auth, n.replay, n.full, n.no_h264, n.oversize,
         n.stun_fail, n.malformed, n.rate_limited, n.failed);
#undef WAPP
    return (int)o;
}

#endif /* USE_WEBTORRENT */
