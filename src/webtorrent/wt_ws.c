/* wt_ws.c - WebSocket client for the tracker connection (see wt_ws.h). */
#include "wt_ws.h"
#include "wt_proto.h"
#include "../sha1.h"
#include "../util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Once a frame has started, the rest of it may take this long. */
#define WT_FRAME_MS 5000

static int rd_exact(wt_io *io, void *b, int n, int timeout_ms)
{
    int64_t end = ms_now_us() + (int64_t)timeout_ms * 1000;
    int got = 0;
    while (got < n) {
        int64_t left = (end - ms_now_us()) / 1000;
        if (left <= 0) return -1;
        int r = io->rd(io->ctx, (uint8_t *)b + got, n - got, (int)left);
        if (r < 0) return -1;
        got += r;
    }
    return 0;
}

int wt_ws_handshake(wt_io *io, const char *host, const char *path, int timeout_ms)
{
    uint8_t kr[16];
    char key[32], req[512];
    if (wt_random(kr, sizeof kr) != 0) return -1;
    key[ms_base64(key, kr, sizeof kr)] = 0;
    int n = snprintf(req, sizeof req,
                     "GET %s HTTP/1.1\r\n"
                     "Host: %s\r\n"
                     "Upgrade: websocket\r\n"
                     "Connection: Upgrade\r\n"
                     "Sec-WebSocket-Key: %s\r\n"
                     "Sec-WebSocket-Version: 13\r\n"
                     "\r\n", path, host, key);
    if (n <= 0 || n >= (int)sizeof req || io->wr(io->ctx, req, n) != n) return -1;

    char rsp[4096];
    int len = 0;
    int64_t end = ms_now_us() + (int64_t)timeout_ms * 1000;
    for (;;) {
        if (len >= (int)sizeof rsp - 1) return -2;
        int64_t left = (end - ms_now_us()) / 1000;
        if (left <= 0) return -1;
        /* byte by byte: whatever follows the header belongs to the frames */
        int r = io->rd(io->ctx, rsp + len, 1, (int)left);
        if (r < 0) return -1;
        len += r;
        rsp[len] = 0;
        if (len >= 4 && !memcmp(rsp + len - 4, "\r\n\r\n", 4)) break;
    }
    if (strncmp(rsp, "HTTP/1.1 101", 12)) return -2;

    static const char guid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    sha1_ctx c;
    uint8_t d[20];
    char want[32];
    sha1_init(&c);
    sha1_update(&c, (const unsigned char *)key, strlen(key));
    sha1_update(&c, (const unsigned char *)guid, sizeof guid - 1);
    sha1_final(&c, d);
    want[ms_base64(want, d, 20)] = 0;

    for (char *l = strstr(rsp, "\r\n"); l; l = strstr(l, "\r\n")) {
        l += 2;
        if (strncasecmp(l, "Sec-WebSocket-Accept:", 21)) continue;
        const char *v = l + 21;
        while (*v == ' ' || *v == '\t') v++;
        size_t vl = strcspn(v, " \t\r\n");
        return (vl == strlen(want) && !memcmp(v, want, vl)) ? 0 : -3;
    }
    return -3;
}

int wt_ws_init(wt_ws *w, const wt_io *io)
{
    memset(w, 0, sizeof *w);
    w->io = *io;
    w->msg = (char *)malloc(WT_MSG_MAX + 1);
    return w->msg ? 0 : -1;
}

void wt_ws_free(wt_ws *w)
{
    free(w->msg);
    w->msg = NULL;
}

int wt_ws_send(wt_ws *w, int opcode, const void *p, int len)
{
    if (len < 0 || len > 65535) return -1;
    uint8_t *f = (uint8_t *)malloc((size_t)len + 8);
    if (!f) return -1;
    int h = 2;
    f[0] = (uint8_t)(0x80 | (opcode & 0x0F));
    if (len < 126) {
        f[1] = (uint8_t)(0x80 | len);
    } else {
        f[1] = 0x80 | 126;
        f[2] = (uint8_t)(len >> 8);
        f[3] = (uint8_t)len;
        h = 4;
    }
    uint8_t m[4];
    if (wt_random(m, sizeof m) != 0) { free(f); return -1; }
    memcpy(f + h, m, 4);
    h += 4;
    for (int i = 0; i < len; i++) f[h + i] = ((const uint8_t *)p)[i] ^ m[i & 3];
    int r = w->io.wr(w->io.ctx, f, h + len) == h + len ? 0 : -1;
    free(f);
    return r;
}

int wt_ws_recv(wt_ws *w, int timeout_ms, int *any_rx)
{
    uint8_t h[14];
    int r = w->io.rd(w->io.ctx, h, 1, timeout_ms);
    if (r == 0) return 0;
    if (r < 0) return -1;
    if (rd_exact(&w->io, h + 1, 1, WT_FRAME_MS)) return -1;
    if (any_rx) *any_rx = 1;

    int fin = h[0] & 0x80, op = h[0] & 0x0F;
    if (h[0] & 0x70) return -1;                 /* no extension was negotiated */
    uint64_t len = h[1] & 0x7F;
    if (len == 126) {
        if (rd_exact(&w->io, h + 2, 2, WT_FRAME_MS)) return -1;
        len = ((uint64_t)h[2] << 8) | h[3];
    } else if (len == 127) {
        if (rd_exact(&w->io, h + 2, 8, WT_FRAME_MS)) return -1;
        len = 0;
        for (int i = 0; i < 8; i++) len = (len << 8) | h[2 + i];
        if (len > (1u << 20)) return -1;
    }
    uint8_t mk[4] = { 0, 0, 0, 0 };
    int masked = h[1] & 0x80;                   /* a server must not, tolerated */
    if (masked && rd_exact(&w->io, mk, 4, WT_FRAME_MS)) return -1;

    if (op >= 8) {
        uint8_t cb[125];
        if (!fin || len > sizeof cb) return -1;
        if (len && rd_exact(&w->io, cb, (int)len, WT_FRAME_MS)) return -1;
        for (int i = 0; i < (int)len; i++) cb[i] ^= mk[i & 3];
        if (op == 8) return -1;
        if (op == 9 && wt_ws_send(w, 10, cb, (int)len) != 0) return -1;
        return 0;
    }
    if (op == 1 || op == 2) {
        if (w->in_msg) return -1;
        w->in_msg = 1;
        w->len = 0;
        w->skip = (op == 2);
    } else if (op != 0 || !w->in_msg) {
        return -1;
    }
    if (!w->skip && (uint64_t)w->len + len > WT_MSG_MAX) {
        w->skip = 1;
        w->oversize++;
    }
    if (w->skip) {
        uint8_t junk[512];
        while (len) {
            int k = len > sizeof junk ? (int)sizeof junk : (int)len;
            if (rd_exact(&w->io, junk, k, WT_FRAME_MS)) return -1;
            len -= (uint64_t)k;
        }
    } else if (len) {
        char *dst = w->msg + w->len;
        if (rd_exact(&w->io, dst, (int)len, WT_FRAME_MS)) return -1;
        if (masked)
            for (int i = 0; i < (int)len; i++) dst[i] ^= (char)mk[i & 3];
        w->len += (int)len;
    }
    if (!fin) return 0;
    w->in_msg = 0;
    if (w->skip) { w->skip = 0; return 0; }
    w->msg[w->len] = 0;
    return w->len;
}
