/* tls.h - tiny mbedTLS server wrapper shared by HTTPS (httpd) and RTSPS (rtsp).
 * Compiled only when USE_TLS is defined (BR2_PACKAGE_MBEDTLS selected); without
 * it timps is plain HTTP/RTSP and this header is empty. */
#ifndef MS_TLS_H
#define MS_TLS_H
#ifdef USE_TLS

typedef struct ms_tls_ctx  ms_tls_ctx;   /* server context: cert + key + RNG */
typedef struct ms_tls_conn ms_tls_conn;  /* one accepted TLS connection */

/* Build a server context from a PEM cert + key file. NULL on failure. */
ms_tls_ctx  *ms_tls_ctx_new(const char *cert_file, const char *key_file);
void         ms_tls_ctx_free(ms_tls_ctx *ctx);

/* Wrap an accepted socket fd and run the handshake. NULL on failure (the caller
 * still owns/closes fd). */
ms_tls_conn *ms_tls_accept(ms_tls_ctx *ctx, int fd);

/* Blocking-ish read: >0 bytes, 0 = no data right now (retry), <0 = closed/error.
 * Write: writes all len bytes; returns len, or <0 on error. */
int          ms_tls_read(ms_tls_conn *c, void *buf, int len);
int          ms_tls_write(ms_tls_conn *c, const void *buf, int len);
/* bytes already decrypted/buffered inside the TLS layer (invisible to poll()
 * on the raw fd); check before any poll()-gated read on a TLS connection */
int          ms_tls_pending(ms_tls_conn *c);
void         ms_tls_close(ms_tls_conn *c);

#ifdef USE_WEBTORRENT
/* Client side (WebTorrent tracker connections). One context holds the RNG and,
 * with verify set, the parsed CA bundle; connections share it. */
typedef struct ms_tls_cctx ms_tls_cctx;
/* NULL on failure; *ca_missing = 1 when verify was asked for and the bundle
 * could not be parsed (the caller then refuses to connect). */
ms_tls_cctx *ms_tls_cctx_new(int verify, const char *ca_file, int *ca_missing);
void         ms_tls_cctx_free(ms_tls_cctx *cc);
/* Handshake on a connected socket, with SNI and (verify) the certificate and
 * host name check. NULL on failure or when *stop becomes set (checked every
 * 200 ms), *verify_failed = 1 when the certificate was the reason. The
 * caller still owns fd. */
ms_tls_conn *ms_tls_connect(ms_tls_cctx *cc, int fd, const char *host,
                            int timeout_ms, const volatile int *stop, int *verify_failed);
/* ms_tls_read() for a client: a TLS 1.3 session ticket is not an error */
int          ms_tls_cread(ms_tls_conn *c, void *buf, int len);
#endif

#endif /* USE_TLS */
#endif
