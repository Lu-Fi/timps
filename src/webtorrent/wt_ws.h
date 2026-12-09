/* wt_ws.h - small RFC 6455 WebSocket client for the tracker connection.
 * Transport-agnostic (plain TCP in the host test, TLS in wt.c). ws.c is the
 * server side for /talk and is not shared. Only compiled with USE_WEBTORRENT. */
#ifndef MS_WT_WS_H
#define MS_WT_WS_H

#include <stdint.h>

#define WT_MSG_MAX 16384

typedef struct {
    void *ctx;
    /* >0 bytes, 0 = nothing within timeout_ms, <0 = closed or error */
    int (*rd)(void *ctx, void *buf, int len, int timeout_ms);
    /* writes all len bytes: len, or <0 */
    int (*wr)(void *ctx, const void *buf, int len);
} wt_io;

typedef struct {
    wt_io    io;
    char    *msg;          /* WT_MSG_MAX + 1, one reassembled text message */
    int      len;
    int      in_msg;       /* a fragmented text message is being collected */
    int      skip;         /* the message being collected is too large */
    unsigned oversize;     /* messages dropped for size */
} wt_ws;

/* HTTP upgrade. 0 = ok, -1 = I/O error or timeout, -2 = not a 101,
 * -3 = wrong Sec-WebSocket-Accept. */
int  wt_ws_handshake(wt_io *io, const char *host, const char *path, int timeout_ms);
int  wt_ws_init(wt_ws *w, const wt_io *io);
void wt_ws_free(wt_ws *w);
/* one masked frame (opcode 1 = text, 8 = close, 9 = ping, 10 = pong) */
int  wt_ws_send(wt_ws *w, int opcode, const void *p, int len);
/* >0 = a complete text message of that length in w->msg (NUL-terminated),
 * 0 = none within timeout_ms (pings answered, *any_rx set when a frame came),
 * -1 = closed or protocol error */
int  wt_ws_recv(wt_ws *w, int timeout_ms, int *any_rx);

#endif
