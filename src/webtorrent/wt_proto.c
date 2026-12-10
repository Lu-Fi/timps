/* wt_proto.c - WebTorrent tracker wire forms (see wt_proto.h). */
#include "wt_proto.h"

#include <string.h>
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>

void wt_wipe(void *p, size_t n)
{
    volatile uint8_t *v = (volatile uint8_t *)p;
    while (n--) *v++ = 0;
}

int wt_random(void *p, size_t n)
{
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    size_t off = 0;
    while (off < n) {
        ssize_t r = read(fd, (uint8_t *)p + off, n - off);
        if (r <= 0) break;
        off += (size_t)r;
    }
    close(fd);
    return off == n ? 0 : -1;
}

int wt_random_alnum(char *out, size_t n)
{
    static const char cs[] =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    uint8_t raw[32];
    size_t w = 0, r = sizeof raw;
    while (w < n) {
        if (r == sizeof raw) {
            if (wt_random(raw, sizeof raw) != 0) return -1;
            r = 0;
        }
        if (raw[r] < 248) out[w++] = cs[raw[r] % 62];   /* 248 = 4 * 62 */
        r++;
    }
    out[n] = 0;
    return 0;
}

void wt_info_hash(const char *key, uint8_t out[WT_ID_LEN])
{
    uint8_t h[32];
    const void *p[2] = { "raptor:", key };
    size_t l[2] = { 7, strlen(key) };
    wt_sha256(p, l, 2, h);
    memcpy(out, h, WT_ID_LEN);
}

int wt_key_effective(const char *cfg_key, char *out, size_t cap)
{
    size_t n = strlen(cfg_key);
    if (n < WT_KEY_MIN || n > WT_KEY_MAX || cap < n + 6) return -1;
    for (size_t i = 0; i < n; i++)
        if (cfg_key[i] < 0x21 || cfg_key[i] > 0x7e) return -1;
    uint8_t fold[4] = { 0x5a, 0xa5, 0x3c, 0xc3 };
    for (size_t i = 0; i < n; i++) fold[i & 3] ^= (uint8_t)cfg_key[i];
    static const char cs[] = "abcdefghijklmnopqrstuvwxyz0123456789";
    for (int i = 0; i < 4; i++) out[i] = cs[fold[i] % 36];
    out[4] = '_';
    memcpy(out + 5, cfg_key, n + 1);
    return 0;
}

static void hex_of(const uint8_t *b, size_t n, char *out)
{
    static const char hx[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[2 * i]     = hx[b[i] >> 4];
        out[2 * i + 1] = hx[b[i] & 15];
    }
    out[2 * n] = 0;
}

void wt_auth_tag(const char *key, const char *dir, const uint8_t oid[WT_ID_LEN],
                 const char *sdp, char out[WT_AUTH_HEX + 1])
{
    uint8_t k[64], pad[64], inner[32], mac[32];
    size_t kl = strlen(key);
    memset(k, 0, sizeof k);
    if (kl > 64) {
        const void *p[1] = { key };
        wt_sha256(p, &kl, 1, k);
    } else {
        memcpy(k, key, kl);
    }
    char oh[2 * WT_ID_LEN + 1];
    hex_of(oid, WT_ID_LEN, oh);

    for (int i = 0; i < 64; i++) pad[i] = k[i] ^ 0x36;
    const void *ip[6] = { pad, dir, "\n", oh, "\n", sdp };
    size_t il[6] = { 64, strlen(dir), 1, 2 * WT_ID_LEN, 1, strlen(sdp) };
    wt_sha256(ip, il, 6, inner);

    for (int i = 0; i < 64; i++) pad[i] = k[i] ^ 0x5c;
    const void *op[2] = { pad, inner };
    size_t ol[2] = { 64, 32 };
    wt_sha256(op, ol, 2, mac);
    hex_of(mac, 32, out);
    wt_wipe(k, sizeof k);
    wt_wipe(pad, sizeof pad);
    wt_wipe(inner, sizeof inner);
}

int wt_auth_ok(const char *key, const uint8_t oid[WT_ID_LEN], const char *sdp,
               const char *got)
{
    char want[WT_AUTH_HEX + 1];
    if (!got || strlen(got) != WT_AUTH_HEX) return 0;
    wt_auth_tag(key, "offer", oid, sdp, want);
    unsigned d = 0;
    for (int i = 0; i < WT_AUTH_HEX; i++) {
        unsigned char c = (unsigned char)got[i];
        if (c >= 'A' && c <= 'F') c = (unsigned char)(c + 32);
        d |= (unsigned)(c ^ (unsigned char)want[i]);
    }
    return d == 0;
}

int wt_sdp_take_attr(char *sdp, const char *name, char *val, size_t cap)
{
    size_t nl = strlen(name);
    char *line = sdp;
    while (line && *line) {
        if (line[0] == 'a' && line[1] == '=' && !strncmp(line + 2, name, nl) &&
            line[2 + nl] == ':') {
            const char *v = line + 3 + nl;
            size_t vl = strcspn(v, "\r\n");
            if (vl >= cap) return -1;
            memcpy(val, v, vl);
            val[vl] = 0;
            const char *end = v + vl;
            if (*end == '\r') end++;
            if (*end == '\n') end++;
            memmove(line, end, strlen(end) + 1);
            return 0;
        }
        line = strchr(line, '\n');
        if (line) line++;
    }
    return -1;
}

/* ---------------- JSON reader ---------------- */

static const char *ws(const char *p, const char *e)
{
    while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

/* end of the string starting at the quote p (one past the closing quote) */
static const char *str_end(const char *p, const char *e)
{
    for (p++; p < e; p++) {
        if (*p == '\\') { p++; continue; }
        if (*p == '"') return p + 1;
    }
    return NULL;
}

/* one past the value starting at p */
static const char *val_end(const char *p, const char *e)
{
    if (p >= e) return NULL;
    if (*p == '"') return str_end(p, e);
    if (*p == '{' || *p == '[') {
        int depth = 0;
        while (p < e) {
            if (*p == '"') { p = str_end(p, e); if (!p) return NULL; continue; }
            if (*p == '{' || *p == '[') depth++;
            else if (*p == '}' || *p == ']') { if (--depth == 0) return p + 1; }
            p++;
        }
        return NULL;
    }
    while (p < e && *p != ',' && *p != '}' && *p != ']' && *p != ' ' &&
           *p != '\t' && *p != '\r' && *p != '\n') p++;
    return p;
}

const char *wt_json_member(const char *s, const char *e, const char *name,
                           const char **ve)
{
    const char *p = ws(s, e);
    if (p >= e || *p != '{') return NULL;
    p++;
    char k[32];
    for (;;) {
        p = ws(p, e);
        if (p >= e || *p != '"') return NULL;
        const char *ke = str_end(p, e);
        if (!ke) return NULL;
        int kl = wt_json_str(p, ke, k, sizeof k);
        p = ws(ke, e);
        if (p >= e || *p != ':') return NULL;
        p = ws(p + 1, e);
        const char *vend = val_end(p, e);
        if (!vend) return NULL;
        if (kl >= 0 && !strcmp(k, name)) { *ve = vend; return p; }
        p = ws(vend, e);
        if (p < e && *p == ',') { p++; continue; }
        return NULL;
    }
}

static int hex4(const char *h, unsigned *v)
{
    *v = 0;
    for (int i = 0; i < 4; i++) {
        char c = h[i];
        int d = (c >= '0' && c <= '9') ? c - '0' :
                (c >= 'a' && c <= 'f') ? c - 'a' + 10 :
                (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
        if (d < 0) return -1;
        *v = (*v << 4) | (unsigned)d;
    }
    return 0;
}

int wt_json_str(const char *vb, const char *ve, char *out, size_t cap)
{
    if (vb >= ve || *vb != '"' || ve - vb < 2 || ve[-1] != '"' || !cap) return -1;
    size_t o = 0;
    const char *p = vb + 1, *e = ve - 1;
    while (p < e) {
        unsigned char c = (unsigned char)*p++;
        unsigned cp;
        if (c < 0x20) return -1;
        if (c != '\\') {
            if (o + 1 >= cap) return -1;
            out[o++] = (char)c;
            continue;
        }
        if (p >= e) return -1;
        c = (unsigned char)*p++;
        switch (c) {
        case '"': case '\\': case '/': cp = c; break;
        case 'b': cp = '\b'; break;
        case 'f': cp = '\f'; break;
        case 'n': cp = '\n'; break;
        case 'r': cp = '\r'; break;
        case 't': cp = '\t'; break;
        case 'u':
            if (e - p < 4 || hex4(p, &cp)) return -1;
            p += 4;
            if (cp >= 0xD800 && cp <= 0xDBFF) {
                unsigned lo;
                if (e - p < 6 || p[0] != '\\' || p[1] != 'u' || hex4(p + 2, &lo) ||
                    lo < 0xDC00 || lo > 0xDFFF) return -1;
                p += 6;
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                return -1;
            }
            break;
        default: return -1;
        }
        uint8_t u[4];
        int n;
        if (cp < 0x80)        { u[0] = (uint8_t)cp; n = 1; }
        else if (cp < 0x800)  { u[0] = (uint8_t)(0xC0 | (cp >> 6));
                                u[1] = (uint8_t)(0x80 | (cp & 0x3F)); n = 2; }
        else if (cp < 0x10000){ u[0] = (uint8_t)(0xE0 | (cp >> 12));
                                u[1] = (uint8_t)(0x80 | ((cp >> 6) & 0x3F));
                                u[2] = (uint8_t)(0x80 | (cp & 0x3F)); n = 3; }
        else                  { u[0] = (uint8_t)(0xF0 | (cp >> 18));
                                u[1] = (uint8_t)(0x80 | ((cp >> 12) & 0x3F));
                                u[2] = (uint8_t)(0x80 | ((cp >> 6) & 0x3F));
                                u[3] = (uint8_t)(0x80 | (cp & 0x3F)); n = 4; }
        if (o + (size_t)n >= cap) return -1;
        memcpy(out + o, u, (size_t)n);
        o += (size_t)n;
    }
    out[o] = 0;
    return (int)o;
}

int wt_utf8_bin(const char *s, size_t slen, uint8_t *out, size_t n)
{
    const uint8_t *p = (const uint8_t *)s, *e = p + slen;
    size_t i = 0;
    while (p < e) {
        if (i == n) return -1;
        if (*p < 0x80) {
            out[i++] = *p++;
        } else if (e - p >= 2 && (p[0] & 0xFE) == 0xC2 && (p[1] & 0xC0) == 0x80) {
            out[i++] = (uint8_t)(((p[0] & 0x03) << 6) | (p[1] & 0x3F));
            p += 2;
        } else {
            return -1;
        }
    }
    return i == n ? 0 : -1;
}

/* ---------------- JSON writer ---------------- */

static void jb_put(wt_jbuf *b, const char *s, size_t n)
{
    if (b->ovf) return;
    if (b->len + n + 1 > b->cap) { b->ovf = 1; return; }
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = 0;
}

void wt_jb_raw(wt_jbuf *b, const char *s) { jb_put(b, s, strlen(s)); }

static void jb_char(wt_jbuf *b, uint8_t c)
{
    char u[8];
    switch (c) {
    case '"':  jb_put(b, "\\\"", 2); return;
    case '\\': jb_put(b, "\\\\", 2); return;
    case '\n': jb_put(b, "\\n", 2);  return;
    case '\r': jb_put(b, "\\r", 2);  return;
    default: break;
    }
    if (c < 0x20 || c >= 0x7F) {
        snprintf(u, sizeof u, "\\u%04x", c);
        jb_put(b, u, 6);
    } else {
        jb_put(b, (const char *)&c, 1);
    }
}

void wt_jb_str(wt_jbuf *b, const char *s)
{
    jb_put(b, "\"", 1);
    for (; *s; s++) {
        uint8_t c = (uint8_t)*s;
        if (c >= 0x80) jb_put(b, s, 1);   /* UTF-8 passes through */
        else jb_char(b, c);
    }
    jb_put(b, "\"", 1);
}

void wt_jb_bin(wt_jbuf *b, const uint8_t *v, size_t n)
{
    jb_put(b, "\"", 1);
    for (size_t i = 0; i < n; i++) jb_char(b, v[i]);
    jb_put(b, "\"", 1);
}

/* ---------------- replay ring ---------------- */

int wt_replay_has(const wt_replay *r, const uint8_t id[WT_ID_LEN])
{
    for (int i = 0; i < r->n; i++)
        if (!memcmp(r->id[i], id, WT_ID_LEN)) return 1;
    return 0;
}

void wt_replay_add(wt_replay *r, const uint8_t id[WT_ID_LEN])
{
    memcpy(r->id[r->next], id, WT_ID_LEN);
    r->next = (r->next + 1) % WT_REPLAY_N;
    if (r->n < WT_REPLAY_N) r->n++;
}
