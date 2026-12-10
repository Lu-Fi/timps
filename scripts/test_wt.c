/* Host harness for src/webtorrent/wt_proto.c and wt_ws.c, driven by
 * scripts/test_wt.py (see `make test-wt`). It only marshals hex on the
 * command line and stdout; the checking is done in Python against
 * hashlib/hmac/json and an independent WebSocket server. The daemon gets
 * SHA-256 from mbedTLS; this file carries a plain one (FIPS 180-4) that the
 * Python side checks against hashlib first. Not part of the daemon. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <poll.h>
#include <errno.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include "webtorrent/wt_proto.h"
#include "webtorrent/wt_ws.h"

/* ---- SHA-256 for the host test ---- */
static const uint32_t K[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
#define RR(x,n) (((x) >> (n)) | ((x) << (32 - (n))))
typedef struct { uint32_t h[8]; uint8_t b[64]; size_t bl; uint64_t len; } sha_ctx;
static void sha_blk(sha_ctx *c, const uint8_t *p)
{
    uint32_t w[64], a, b, cc, d, e, f, g, h;
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[4*i] << 24 | (uint32_t)p[4*i+1] << 16 | (uint32_t)p[4*i+2] << 8 | p[4*i+3];
    for (int i = 16; i < 64; i++)
        w[i] = (RR(w[i-2],17) ^ RR(w[i-2],19) ^ (w[i-2] >> 10)) + w[i-7] +
               (RR(w[i-15],7) ^ RR(w[i-15],18) ^ (w[i-15] >> 3)) + w[i-16];
    a = c->h[0]; b = c->h[1]; cc = c->h[2]; d = c->h[3];
    e = c->h[4]; f = c->h[5]; g = c->h[6]; h = c->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = h + (RR(e,6) ^ RR(e,11) ^ RR(e,25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        uint32_t t2 = (RR(a,2) ^ RR(a,13) ^ RR(a,22)) + ((a & b) ^ (a & cc) ^ (b & cc));
        h = g; g = f; f = e; e = d + t1; d = cc; cc = b; b = a; a = t1 + t2;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d;
    c->h[4] += e; c->h[5] += f; c->h[6] += g; c->h[7] += h;
}
static void sha_upd(sha_ctx *c, const uint8_t *p, size_t n)
{
    c->len += n;
    while (n--) { c->b[c->bl++] = *p++; if (c->bl == 64) { sha_blk(c, c->b); c->bl = 0; } }
}
void wt_sha256(const void *const *part, const size_t *len, int n, uint8_t out[32])
{
    sha_ctx c = { { 0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
                    0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19 }, {0}, 0, 0 };
    for (int i = 0; i < n; i++) sha_upd(&c, (const uint8_t *)part[i], len[i]);
    uint64_t bits = c.len * 8;
    uint8_t pad = 0x80, z = 0, l[8];
    sha_upd(&c, &pad, 1);
    while (c.bl != 56) sha_upd(&c, &z, 1);
    for (int i = 0; i < 8; i++) l[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha_upd(&c, l, 8);
    for (int i = 0; i < 8; i++) {
        out[4*i] = (uint8_t)(c.h[i] >> 24); out[4*i+1] = (uint8_t)(c.h[i] >> 16);
        out[4*i+2] = (uint8_t)(c.h[i] >> 8); out[4*i+3] = (uint8_t)c.h[i];
    }
}

/* ---- helpers ---- */
static int unhex(const char *h, uint8_t *o, int cap)
{
    int n = 0;
    while (h[0] && h[1] && n < cap) { unsigned v; sscanf(h, "%2x", &v); o[n++] = (uint8_t)v; h += 2; }
    return n;
}
static void hex(const void *p, size_t n)
{
    for (size_t i = 0; i < n; i++) printf("%02x", ((const uint8_t *)p)[i]);
}
static char *unhex_str(const char *h)
{
    size_t n = strlen(h) / 2;
    char *s = malloc(n + 1);
    unhex(h, (uint8_t *)s, (int)n);
    s[n] = 0;
    return s;
}

static int fd_rd(void *ctx, void *b, int n, int to)
{
    int fd = *(int *)ctx;
    struct pollfd p = { .fd = fd, .events = POLLIN, .revents = 0 };
    int pr = poll(&p, 1, to);
    if (pr == 0) return 0;
    if (pr < 0) return -1;
    int r = (int)recv(fd, b, (size_t)n, 0);
    return r > 0 ? r : -1;
}
static int fd_wr(void *ctx, const void *b, int n)
{
    int fd = *(int *)ctx;
    return (int)send(fd, b, (size_t)n, MSG_NOSIGNAL) == n ? n : -1;
}

int main(int argc, char **argv)
{
    if (argc < 2) return 1;
    const char *cmd = argv[1];
    if (!strcmp(cmd, "sha256")) {
        uint8_t b[4096], d[32];
        int n = unhex(argv[2], b, sizeof b);
        const void *p[1] = { b };
        size_t l[1] = { (size_t)n };
        wt_sha256(p, l, 1, d);
        hex(d, 32); printf("\n");
        return 0;
    }
    if (!strcmp(cmd, "infohash")) {
        uint8_t ih[WT_ID_LEN];
        wt_info_hash(argv[2], ih);
        hex(ih, WT_ID_LEN); printf("\n");
        return 0;
    }
    if (!strcmp(cmd, "effkey")) {
        char e[WT_KEY_CAP];
        printf("%s\n", wt_key_effective(argv[2], e, sizeof e) ? "-" : e);
        return 0;
    }
    if (!strcmp(cmd, "alnum")) {
        char s[128];
        int n = atoi(argv[2]);
        if (wt_random_alnum(s, (size_t)n)) return 1;
        printf("%s\n", s);
        return 0;
    }
    if (!strcmp(cmd, "tag") || !strcmp(cmd, "ok")) {   /* key dir|- oidhex sdphex [got] */
        uint8_t oid[WT_ID_LEN];
        unhex(argv[4], oid, WT_ID_LEN);
        char *sdp = unhex_str(argv[5]), t[WT_AUTH_HEX + 1];
        if (!strcmp(cmd, "tag")) { wt_auth_tag(argv[2], argv[3], oid, sdp, t); printf("%s\n", t); }
        else printf("%d\n", wt_auth_ok(argv[2], oid, sdp, argv[6]));
        free(sdp);
        return 0;
    }
    if (!strcmp(cmd, "take")) {                        /* sdphex name */
        char *sdp = unhex_str(argv[2]), v[80];
        if (wt_sdp_take_attr(sdp, argv[3], v, sizeof v)) printf("-\n");
        else { printf("%s ", v); hex(sdp, strlen(sdp)); printf("\n"); }
        free(sdp);
        return 0;
    }
    if (!strcmp(cmd, "jbin") || !strcmp(cmd, "jstr")) { /* hex -> JSON text */
        uint8_t b[2048];
        char out[16384];
        int n = unhex(argv[2], b, sizeof b - 1);
        wt_jbuf j = { out, sizeof out, 0, 0 };
        if (!strcmp(cmd, "jbin")) wt_jb_bin(&j, b, (size_t)n);
        else { b[n] = 0; wt_jb_str(&j, (const char *)b); }
        if (j.ovf) return 1;
        hex(out, j.len); printf("\n");
        return 0;
    }
    if (!strcmp(cmd, "jget")) {   /* jsonhex path [bin]: decoded value hex, "-" = absent/bad */
        char *js = unhex_str(argv[2]), out[16384];
        const char *b = js, *e = js + strlen(js), *ve = NULL;
        char path[128];
        snprintf(path, sizeof path, "%s", argv[3]);
        for (char *k = strtok(path, "."); k; k = strtok(NULL, ".")) {
            b = wt_json_member(b, e, k, &ve);
            if (!b) { printf("-\n"); free(js); return 0; }
            e = ve;
        }
        int n = wt_json_str(b, e, out, sizeof out);
        if (n < 0) { printf("-\n"); free(js); return 0; }
        if (argc > 4) {
            uint8_t id[WT_ID_LEN];
            if (wt_utf8_bin(out, (size_t)n, id, WT_ID_LEN)) printf("-\n");
            else { hex(id, WT_ID_LEN); printf("\n"); }
        } else { hex(out, (size_t)n); printf("\n"); }
        free(js);
        return 0;
    }
    if (!strcmp(cmd, "replay")) {
        static wt_replay r;
        uint8_t id[WT_ID_LEN];
        enum { N = WT_REPLAY_N + 4 };
        for (int i = 0; i < N; i++) {
            memset(id, 0, sizeof id);
            id[0] = (uint8_t)i; id[19] = 0x5a;
            if (wt_replay_has(&r, id)) { printf("dup %d\n", i); return 2; }
            wt_replay_add(&r, id);
        }
        int ok = 1;
        for (int i = 0; i < N; i++) {
            memset(id, 0, sizeof id);
            id[0] = (uint8_t)i; id[19] = 0x5a;
            ok &= wt_replay_has(&r, id) == (i >= N - WT_REPLAY_N);
        }
        printf("%s\n", ok ? "ok" : "bad");
        return ok ? 0 : 2;
    }
    if (!strcmp(cmd, "ws")) {                         /* port: client scenario */
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        struct sockaddr_in a;
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET;
        a.sin_port = htons((uint16_t)atoi(argv[2]));
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (connect(fd, (struct sockaddr *)&a, sizeof a)) return 1;
        wt_io io = { &fd, fd_rd, fd_wr };
        int hr = wt_ws_handshake(&io, "127.0.0.1", argc > 3 ? argv[3] : "/", 3000);
        printf("handshake %d\n", hr);
        fflush(stdout);
        if (hr) return 0;
        wt_ws w;
        if (wt_ws_init(&w, &io)) return 1;
        wt_ws_send(&w, 1, "hello", 5);
        for (;;) {
            int any = 0, n = wt_ws_recv(&w, 3000, &any);
            if (n < 0) { printf("closed oversize=%u\n", w.oversize); break; }
            if (n > 0) {
                printf("msg "); hex(w.msg, (size_t)n); printf("\n");
                fflush(stdout);
                wt_ws_send(&w, 1, w.msg, n);            /* echo back */
            } else if (!any) { printf("timeout\n"); break; }
        }
        wt_ws_free(&w);
        close(fd);
        return 0;
    }
    return 1;
}
