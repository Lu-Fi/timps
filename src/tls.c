/* tls.c - mbedTLS server wrapper (see tls.h). Only compiled with USE_TLS. */
#ifdef USE_TLS
#include "tls.h"
#include "log.h"

#include <mbedtls/ssl.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/pk.h>
#include <mbedtls/version.h>

#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

/* Session resumption (RFC 5077 tickets). Optional: an mbedTLS trimmed for
 * flash may have the protocol feature (MBEDTLS_SSL_SESSION_TICKETS) or the
 * ticket implementation (MBEDTLS_SSL_TICKET_C, i.e. ssl_ticket.c and the
 * mbedtls_ssl_ticket_* API) compiled out - either way this file still builds,
 * and just runs without resumption. Same defensive shape as the optional
 * MBEDTLS_ERR_SSL_* macros in ms_tls_accept() below. */
#if defined(MBEDTLS_SSL_SESSION_TICKETS) && defined(MBEDTLS_SSL_TICKET_C)
#define MS_TLS_TICKETS 1
#include <mbedtls/ssl_ticket.h>
/* Ticket key lifetime, and with it the key ROTATION period - mbedTLS only
 * rotates when this is non-zero. Passing 0 would mean one ticket key for the
 * device's entire uptime (a camera runs for months), so a single key
 * compromise would retroactively decrypt every session ever resumed under it.
 * 12h bounds that window while still covering a WebUI session or a day of
 * RTSPS reconnects. Must also stay under the 7 days TLS 1.3 permits. */
#define MS_TLS_TICKET_LIFETIME 43200u    /* seconds = 12 h */
#endif

/* One ms_tls_ctx holds ONE mbedtls_ctr_drbg_context, seeded once in
 * ms_tls_ctx_new(). Every accepted connection then draws from that same DRBG
 * from its own thread (handshake, key exchange, and mbedtls_pk_parse_keyfile on
 * mbedTLS 3.x). mbedTLS only serialises its internal state when it is built
 * with MBEDTLS_THREADING_C; without it, concurrent handshakes race on the DRBG
 * - which corrupts the very state that is supposed to produce unpredictable
 * output, and does so silently. There is no runtime check for this, so fail the
 * BUILD instead of shipping a TLS server that is unsafe under exactly the load
 * it exists for. Give the reader the two ways out rather than just a refusal.
 * No extra include needed: <mbedtls/version.h> above already pulls in the
 * config (mbedtls/config.h on 2.x, mbedtls/build_info.h on 3.x), so the macro
 * is visible either way - and including build_info.h directly would break 2.x,
 * which this file still supports via its MBEDTLS_VERSION_MAJOR branches. */
#if !defined(MBEDTLS_THREADING_C)
#error "timps USE_TLS needs an mbedTLS built with MBEDTLS_THREADING_C: one CTR_DRBG is shared across all connection threads and mbedTLS will not lock it otherwise. Rebuild mbedTLS with MBEDTLS_THREADING_C (plus MBEDTLS_THREADING_PTHREAD), or build timps with USE_TLS=0."
#endif

#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <pthread.h>
#include <time.h>

#include "util.h"       /* ms_now_us */

#define MOD "TLS"

/* How long a peer may take to complete the TLS handshake, in total. Both a
 * per-recv SO_RCVTIMEO and the wall-clock cap in ms_tls_accept() use it; the
 * callers' own post-handshake timeouts (net_set_timeouts()) are the same
 * magnitude. */
#define MS_TLS_HANDSHAKE_S 10
/* Handshake steps (the RSA/ECDHE math is what costs, ~100s of ms on the MIPS
 * core) run at most this many at a time. Held only around each non-blocking
 * mbedtls_ssl_handshake() call, never across the poll() waits, so a slow peer
 * cannot hold a slot. */
#define MS_TLS_HS_CONCURRENT 2
static pthread_mutex_t g_hs_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_hs_cv = PTHREAD_COND_INITIALIZER;
static int             g_hs_busy;

static int hs_step(mbedtls_ssl_context *ssl)
{
    pthread_mutex_lock(&g_hs_mx);
    while (g_hs_busy >= MS_TLS_HS_CONCURRENT) pthread_cond_wait(&g_hs_cv, &g_hs_mx);
    g_hs_busy++;
    pthread_mutex_unlock(&g_hs_mx);
    int r = mbedtls_ssl_handshake(ssl);
    pthread_mutex_lock(&g_hs_mx);
    g_hs_busy--;
    pthread_cond_signal(&g_hs_cv);
    pthread_mutex_unlock(&g_hs_mx);
    return r;
}

struct ms_tls_ctx {
    mbedtls_ssl_config       conf;
    mbedtls_x509_crt         cert;
    mbedtls_pk_context       key;
    mbedtls_entropy_context  entropy;
    mbedtls_ctr_drbg_context drbg;
#ifdef MS_TLS_TICKETS
    mbedtls_ssl_ticket_context ticket;
#endif
};

struct ms_tls_conn {
    mbedtls_ssl_context ssl;
    mbedtls_net_context net;
};

ms_tls_ctx *ms_tls_ctx_new(const char *cert_file, const char *key_file)
{
    ms_tls_ctx *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    mbedtls_ssl_config_init(&c->conf);
    mbedtls_x509_crt_init(&c->cert);
    mbedtls_pk_init(&c->key);
    mbedtls_entropy_init(&c->entropy);
    mbedtls_ctr_drbg_init(&c->drbg);
#ifdef MS_TLS_TICKETS
    mbedtls_ssl_ticket_init(&c->ticket);
#endif

    const char *pers = "timps-tls";
    if (mbedtls_ctr_drbg_seed(&c->drbg, mbedtls_entropy_func, &c->entropy,
                              (const unsigned char *)pers, strlen(pers)) != 0) {
        LOGE(MOD, "ctr_drbg seed failed"); goto fail;
    }
    if (mbedtls_x509_crt_parse_file(&c->cert, cert_file) != 0) {
        LOGE(MOD, "cannot parse cert %s", cert_file); goto fail;
    }
#if MBEDTLS_VERSION_MAJOR >= 3
    if (mbedtls_pk_parse_keyfile(&c->key, key_file, NULL,
                                 mbedtls_ctr_drbg_random, &c->drbg) != 0)
#else
    if (mbedtls_pk_parse_keyfile(&c->key, key_file, NULL) != 0)
#endif
    {
        LOGE(MOD, "cannot parse key %s", key_file); goto fail;
    }
    if (mbedtls_ssl_config_defaults(&c->conf, MBEDTLS_SSL_IS_SERVER,
                                    MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
        LOGE(MOD, "ssl config defaults failed"); goto fail;
    }
#if MBEDTLS_VERSION_MAJOR < 3
    /* M2: mbedTLS 2.x's PRESET_DEFAULT still negotiates TLS 1.0/1.1 - require
     * TLS 1.2 (3.x already defaults to >=1.2 and drops this API in 3.2+) */
    mbedtls_ssl_conf_min_version(&c->conf, MBEDTLS_SSL_MAJOR_VERSION_3,
                                 MBEDTLS_SSL_MINOR_VERSION_3);
#endif
    mbedtls_ssl_conf_rng(&c->conf, mbedtls_ctr_drbg_random, &c->drbg);
    /* No ciphersuite list on purpose. The default already puts ChaCha20 first
     * and TLS 1.2 honours the server's order; TLS 1.3 follows the client's
     * (no server-preference knob in 3.6), so AES-first clients cost software
     * AES on this MIPS core. Dropping AES-256-GCM would steer some clients to
     * ChaCha20, but is an interop risk nobody has measured the payoff of. */
#ifdef MS_TLS_TICKETS
    /* Resumption saves a full handshake (an RSA/ECDHE signature on a 1 GHz
     * MIPS core) whenever the WebUI reopens a connection. Tickets only - the
     * TLS 1.2-only session cache is deliberately NOT wired up, because
     * PRESET_DEFAULT here reaches TLS 1.3, where any modern browser lands and
     * where the cache does nothing. Draws from the same DRBG as the rest of
     * the config, which therefore has to outlive the ticket context (see the
     * free order in ms_tls_ctx_free).
     * SECURITY: a RESUMED session is not forward-secret - anyone who obtains
     * the ticket key can decrypt recorded traffic of every session resumed
     * under it. MS_TLS_TICKET_LIFETIME bounds that window; full handshakes
     * keep their ECDHE forward secrecy either way. Failing to set the ticket
     * context up costs only resumption, so it warns rather than killing an
     * otherwise working listener. */
    if (mbedtls_ssl_ticket_setup(&c->ticket, mbedtls_ctr_drbg_random, &c->drbg,
                                 MBEDTLS_CIPHER_AES_256_GCM,
                                 MS_TLS_TICKET_LIFETIME) != 0)
        LOGW(MOD, "session ticket setup failed - no resumption on this listener");
    else
        mbedtls_ssl_conf_session_tickets_cb(&c->conf, mbedtls_ssl_ticket_write,
                                            mbedtls_ssl_ticket_parse, &c->ticket);
#endif
    if (mbedtls_ssl_conf_own_cert(&c->conf, &c->cert, &c->key) != 0) {
        LOGE(MOD, "cert/key pair rejected (%s / %s)", cert_file, key_file);
        goto fail;
    }
    LOGI(MOD, "TLS server context ready (cert %s)", cert_file);
    return c;
fail:
    ms_tls_ctx_free(c);
    return NULL;
}

void ms_tls_ctx_free(ms_tls_ctx *c)
{
    if (!c) return;
    mbedtls_ssl_config_free(&c->conf);
    mbedtls_x509_crt_free(&c->cert);
    mbedtls_pk_free(&c->key);
#ifdef MS_TLS_TICKETS
    /* before the DRBG: the ticket context holds a pointer to it (mbedTLS may
     * still rotate the key from here) - and after the conf, which points at
     * the ticket context via the write/parse callbacks */
    mbedtls_ssl_ticket_free(&c->ticket);
#endif
    mbedtls_ctr_drbg_free(&c->drbg);
    mbedtls_entropy_free(&c->entropy);
    free(c);
}

/* Handshake failures that are NOT plain peer noise are the only runtime
 * evidence of a broken TLS setup (cert the clients reject, cipher/config
 * mismatch) - the shipped INFO level must see them, but rate-limited: a
 * scanner hammering a broken listener must not flood the 64 KB syslog ring. */
static void hs_fail_warn(int r, int fd)
{
    static pthread_mutex_t mtx = PTHREAD_MUTEX_INITIALIZER;
    static time_t t_last;
    static unsigned muted;
    pthread_mutex_lock(&mtx);
    time_t now = time(NULL);
    if (!t_last || now - t_last >= 60) {
        /* Who tripped it matters as much as the code: one browser tab with no
         * certificate exception looks exactly like a scanner in the counter
         * alone, and the operator cannot tell them apart without the peer. */
        char peer[INET_ADDRSTRLEN + 8] = "unknown";
        struct sockaddr_in sa;
        socklen_t sl = sizeof sa;
        if (getpeername(fd, (struct sockaddr *)&sa, &sl) == 0 &&
            sa.sin_family == AF_INET)
            inet_ntop(AF_INET, &sa.sin_addr, peer, sizeof peer);

        /* MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE (-0x7780) is the single most
         * common failure on these cameras and it does NOT mean what the old
         * wording here said. It means the PEER sent us a fatal alert, i.e. the
         * client refused OUR certificate and hung up - our config is fine. The
         * usual reason is the self-signed cert thingino generates: its SAN
         * carries only the .local hostname, so a browser reaching the camera by
         * IP gets a name mismatch, and a certificate exception granted for the
         * web UI on :443 does not carry over to timps on :8880 (different
         * origin). Saying "our cert may be expired / our TLS config may be
         * broken" for this sent at least one investigation down the wrong path. */
        if (r == MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE)
            LOGW(MOD, "handshake failed with %s: fatal alert -0x%x (+%u "
                      "suppressed) - client rejects our cert",
                 peer, -r, muted);
        else
            LOGW(MOD, "handshake failed with %s: -0x%x (+%u suppressed)",
                 peer, -r, muted);
        t_last = now;
        muted = 0;
    } else
        muted++;
    pthread_mutex_unlock(&mtx);
}

ms_tls_conn *ms_tls_accept(ms_tls_ctx *ctx, int fd)
{
    ms_tls_conn *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    int fl = fcntl(fd, F_GETFL, 0);   /* the blocking mode to put back, see below */
    struct timeval rcv0 = { 0, 0 };   /* the caller's SO_RCVTIMEO, put back too */
    socklen_t rcvl = sizeof rcv0;
    int have_rcv0 = getsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &rcv0, &rcvl) == 0;
    mbedtls_ssl_init(&c->ssl);
    mbedtls_net_init(&c->net);
    c->net.fd = fd;
    if (mbedtls_ssl_setup(&c->ssl, &ctx->conf) != 0) goto fail;
    mbedtls_ssl_set_bio(&c->ssl, &c->net, mbedtls_net_send, mbedtls_net_recv, NULL);
    /* M1: bound the handshake. A client that connects and never speaks used
     * to park this thread in recv() inside mbedtls_ssl_handshake() forever.
     * On a blocking fd with SO_RCVTIMEO, a timed-out read surfaces as
     * MBEDTLS_ERR_NET_RECV_FAILED (not WANT_READ), so the loop below exits.
     * Callers (rtsp/httpd accept paths) set the same-magnitude timeout via
     * net_set_timeouts() already; this keeps the guarantee local to tls.c. */
    {
        struct timeval tv = { MS_TLS_HANDSHAKE_S, 0 };
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    }
    /* ...which bounds ONE recv(), not the handshake. A peer that sends a byte
     * just before each timeout expires restarts it forever, and on a BLOCKING
     * fd mbedtls_ssl_handshake() does every one of those recv()s inside a
     * single call - so no deadline written out here would ever be reached: the
     * thread is pinned pre-auth for as long as the peer keeps trickling.
     * Drive the handshake NON-BLOCKING instead, which hands control back as
     * WANT_READ/WANT_WRITE whenever the socket runs dry, and do the waiting in
     * this loop against one wall-clock deadline for the whole exchange (same
     * shape as the post-handshake header reads in httpd.c/ws.c). Restored to
     * blocking below: ms_tls_write() retries WANT_WRITE with a bare continue,
     * which would busy-spin a core on a non-blocking fd. */
    if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    int64_t hs_deadline = ms_now_us() + (int64_t)MS_TLS_HANDSHAKE_S * 1000000;
    int r;
    while ((r = hs_step(&c->ssl)) != 0) {
        if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE) {
            /* peer noise (dead/mute/garbage-speaking connections: scanners,
             * timeouts, resets) stays on DEBUG; everything else - which
             * includes the cert/config error classes - goes to hs_fail_warn.
             * The #ifdefs keep this building across mbedTLS 2.x/3.x (error
             * macros are #defines there, some were pruned in 3.0). */
            if (r == MBEDTLS_ERR_SSL_CONN_EOF ||
                r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY ||
                r == MBEDTLS_ERR_NET_CONN_RESET ||
#ifdef MBEDTLS_ERR_SSL_INVALID_RECORD
                r == MBEDTLS_ERR_SSL_INVALID_RECORD ||
#endif
#ifdef MBEDTLS_ERR_SSL_UNEXPECTED_MESSAGE
                r == MBEDTLS_ERR_SSL_UNEXPECTED_MESSAGE ||
#endif
                r == MBEDTLS_ERR_NET_RECV_FAILED)
                LOGD(MOD, "handshake failed (-0x%x)", -r);
            else
                hs_fail_warn(r, fd);
            goto fail;
        }
        int64_t left = hs_deadline - ms_now_us();
        if (left > 0) {
            struct pollfd p = { .fd = fd, .revents = 0,
                                .events = (r == MBEDTLS_ERR_SSL_WANT_WRITE)
                                          ? POLLOUT : POLLIN };
            int pr = poll(&p, 1, (int)(left / 1000) + 1);
            if (pr > 0) continue;
            if (pr < 0 && errno == EINTR) continue;
            if (pr < 0) { LOGD(MOD, "handshake poll: %s", strerror(errno)); goto fail; }
        }
        /* peer noise like the classes just above, so DEBUG too */
        LOGD(MOD, "handshake not completed within %ds - dropping",
             MS_TLS_HANDSHAKE_S);
        goto fail;
    }
    if (fl >= 0) fcntl(fd, F_SETFL, fl);
    if (have_rcv0) setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &rcv0, sizeof rcv0);
    return c;
fail:
    if (fl >= 0) fcntl(fd, F_SETFL, fl);
    mbedtls_ssl_free(&c->ssl);
    free(c);
    return NULL;
}

int ms_tls_read(ms_tls_conn *c, void *buf, int len)
{
    int r = mbedtls_ssl_read(&c->ssl, (unsigned char *)buf, (size_t)len);
    if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE)
        return 0;                          /* no data yet */
    if (r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return -1;
    /* mbedtls_ssl_read() returns 0 when the underlying transport hit EOF
     * WITHOUT a close_notify (killed browser tab, WiFi drop, RST) - the
     * session is unusable from here on, exactly like close_notify. This has
     * to be -1 and not the "no data yet" 0: a caller that retries on 0
     * re-polls a FIN'd socket, which is permanently POLLIN, and busy-spins
     * (B1, review 2026-09-12 - /talk pinned the core for seconds per abrupt
     * disconnect). The <= 0 consumers (httpd.c crecv loops, rtsp.c r_recv)
     * are unaffected; ws.c's io_read maps -1 to EOF/WS_CLOSED. */
    if (r == 0) return -1;                 /* transport EOF, no close_notify */
    return r;                              /* >0 bytes, <0 error/closed */
}

int ms_tls_write(ms_tls_conn *c, const void *buf, int len)
{
    int off = 0;
    while (off < len) {
        int r = mbedtls_ssl_write(&c->ssl, (const unsigned char *)buf + off,
                                  (size_t)(len - off));
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE)
            continue;
        if (r <= 0) return -1;
        off += r;
    }
    return off;
}

int ms_tls_pending(ms_tls_conn *c)
{
    /* bytes already decrypted into the TLS layer's buffer: invisible to
     * poll() on the raw fd, so poll-based loops must check this first (L7) */
    return (int)mbedtls_ssl_get_bytes_avail(&c->ssl);
}

void ms_tls_close(ms_tls_conn *c)
{
    if (!c) return;
    mbedtls_ssl_close_notify(&c->ssl);
    mbedtls_ssl_free(&c->ssl);
    free(c);
}

#ifdef USE_WEBTORRENT
#if defined(MBEDTLS_PSA_CRYPTO_C)
#include <psa/crypto.h>
#endif

struct ms_tls_cctx {
    int                      verify;
    mbedtls_ssl_config       conf;
    mbedtls_x509_crt         ca;
    mbedtls_entropy_context  entropy;
    mbedtls_ctr_drbg_context drbg;
};

ms_tls_cctx *ms_tls_cctx_new(int verify, const char *ca_file, int *ca_missing)
{
    *ca_missing = 0;
    ms_tls_cctx *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    mbedtls_ssl_config_init(&c->conf);
    mbedtls_x509_crt_init(&c->ca);
    mbedtls_entropy_init(&c->entropy);
    mbedtls_ctr_drbg_init(&c->drbg);
#if defined(MBEDTLS_PSA_CRYPTO_C)
    /* TLS 1.3 runs on PSA; idempotent */
    (void)psa_crypto_init();
#endif
    const char *pers = "timps-tls-cli";
    if (mbedtls_ctr_drbg_seed(&c->drbg, mbedtls_entropy_func, &c->entropy,
                              (const unsigned char *)pers, strlen(pers)) != 0 ||
        mbedtls_ssl_config_defaults(&c->conf, MBEDTLS_SSL_IS_CLIENT,
                                    MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT) != 0)
        goto fail;
    mbedtls_ssl_conf_rng(&c->conf, mbedtls_ctr_drbg_random, &c->drbg);
    c->verify = verify;
    if (verify) {
        /* fail closed: a missing bundle is not a reason to trust anyone */
        if (mbedtls_x509_crt_parse_file(&c->ca, ca_file) < 0 || !c->ca.raw.len) {
            *ca_missing = 1;
            goto fail;
        }
        mbedtls_ssl_conf_ca_chain(&c->conf, &c->ca, NULL);
        mbedtls_ssl_conf_authmode(&c->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    } else {
        mbedtls_ssl_conf_authmode(&c->conf, MBEDTLS_SSL_VERIFY_NONE);
    }
    return c;
fail:
    ms_tls_cctx_free(c);
    return NULL;
}

void ms_tls_cctx_free(ms_tls_cctx *c)
{
    if (!c) return;
    mbedtls_ssl_config_free(&c->conf);
    mbedtls_x509_crt_free(&c->ca);
    mbedtls_ctr_drbg_free(&c->drbg);
    mbedtls_entropy_free(&c->entropy);
    free(c);
}

ms_tls_conn *ms_tls_connect(ms_tls_cctx *cc, int fd, const char *host,
                            int timeout_ms, const volatile int *stop, int *verify_failed)
{
    *verify_failed = 0;
    ms_tls_conn *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    int fl = fcntl(fd, F_GETFL, 0);
    mbedtls_ssl_init(&c->ssl);
    mbedtls_net_init(&c->net);
    c->net.fd = fd;
    if (mbedtls_ssl_setup(&c->ssl, &cc->conf) != 0 ||
        mbedtls_ssl_set_hostname(&c->ssl, host) != 0) goto fail;
    mbedtls_ssl_set_bio(&c->ssl, &c->net, mbedtls_net_send, mbedtls_net_recv, NULL);
    if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    int64_t deadline = ms_now_us() + (int64_t)timeout_ms * 1000;
    int r;
    while ((r = hs_step(&c->ssl)) != 0) {
        if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE) {
            /* VERIFY_NONE still records flags: only a checking context can
             * have failed on the certificate */
            if (cc->verify && (r == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED ||
                               mbedtls_ssl_get_verify_result(&c->ssl) != 0))
                *verify_failed = 1;
            LOGD(MOD, "client handshake with %s failed (-0x%x)", host, -r);
            goto fail;
        }
        int64_t left = deadline - ms_now_us();
        if (left <= 0 || (stop && *stop)) goto fail;
        if (left > 200000) left = 200000;            /* see a stop within 200 ms */
        struct pollfd p = { .fd = fd, .revents = 0,
                            .events = (r == MBEDTLS_ERR_SSL_WANT_WRITE) ? POLLOUT : POLLIN };
        int pr = poll(&p, 1, (int)(left / 1000) + 1);
        if (pr < 0 && errno != EINTR) goto fail;
    }
    if (fl >= 0) fcntl(fd, F_SETFL, fl);
    return c;
fail:
    if (fl >= 0) fcntl(fd, F_SETFL, fl);
    mbedtls_ssl_free(&c->ssl);
    free(c);
    return NULL;
}

int ms_tls_cread(ms_tls_conn *c, void *buf, int len)
{
    int r = mbedtls_ssl_read(&c->ssl, (unsigned char *)buf, (size_t)len);
    if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE)
        return 0;
#ifdef MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET
    if (r == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) return 0;
#endif
    if (r == 0) return -1;
    return r;
}
#endif /* USE_WEBTORRENT */

#endif /* USE_TLS */
