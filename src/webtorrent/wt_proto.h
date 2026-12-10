/* wt_proto.h - WebTorrent tracker wire forms shared with raptor's rwd and the
 * thingino viewer page (share.js): room hash, share-key derivation, SDP
 * signing, binary-string JSON. No I/O and no mbedTLS here, so the host test
 * (make test-wt) links it as is; wt_sha256() comes from wt.c or the test.
 * Only compiled with USE_WEBTORRENT (and the host test). */
#ifndef MS_WT_PROTO_H
#define MS_WT_PROTO_H

#include <stddef.h>
#include <stdint.h>

#define WT_ID_LEN    20     /* info_hash, peer_id, offer_id: 20-byte binary strings */
#define WT_AUTH_HEX  64     /* a=x-raptor-auth:<hex HMAC-SHA256> */
#define WT_KEY_MIN   8      /* configured share_key length, as raptor checks it */
#define WT_KEY_MAX   26     /* 4 prefix + '_' + 26 fits raptor's char[32] */
#define WT_KEY_CAP   40
#define WT_REPLAY_N  128

/* SHA-256 over the concatenation of n parts. Provided by wt.c (mbedTLS) in
 * the daemon and by scripts/test_wt.c in the host test. */
void wt_sha256(const void *const *part, const size_t *len, int n, uint8_t out[32]);
/* memset the compiler cannot drop */
void wt_wipe(void *p, size_t n);
/* /dev/urandom; returns 0 when all n bytes were read */
int  wt_random(void *p, size_t n);

/* SHA-256("raptor:" + key) cut to 20 bytes */
void wt_info_hash(const char *key, uint8_t out[WT_ID_LEN]);
/* Configured key -> the key on the wire: raptor's 4-character prefix (an XOR
 * fold of the key into [a-z0-9]) + "_" + key. -1 when the configured key is
 * shorter than WT_KEY_MIN, longer than WT_KEY_MAX or not printable ASCII. */
int  wt_key_effective(const char *cfg_key, char *out, size_t cap);
/* n random characters of [a-zA-Z0-9] (unbiased), NUL-terminated */
int  wt_random_alnum(char *out, size_t n);

/* HMAC-SHA256(key, dir "\n" hex(offer_id) "\n" sdp) as 64 lower-case hex */
void wt_auth_tag(const char *key, const char *dir, const uint8_t oid[WT_ID_LEN],
                 const char *sdp, char out[WT_AUTH_HEX + 1]);
/* constant-time check of an offer's tag (hex case ignored) */
int  wt_auth_ok(const char *key, const uint8_t oid[WT_ID_LEN], const char *sdp,
                const char *got);
/* Find the first line "a=<name>:<value>", copy the value, remove the line
 * (CRLF or LF included). 0 = taken, -1 = missing or too long (SDP untouched). */
int  wt_sdp_take_attr(char *sdp, const char *name, char *val, size_t cap);

/* JSON reader: the value of member `name` of the object starting at s (s..e).
 * Returns the value start and sets *ve to its end, or NULL. */
const char *wt_json_member(const char *s, const char *e, const char *name,
                           const char **ve);
/* Decode a JSON string value (vb at the opening quote) to UTF-8. Returns the
 * byte length (embedded NULs possible, out is NUL-terminated), -1 on error
 * or overflow. */
int  wt_json_str(const char *vb, const char *ve, char *out, size_t cap);
/* A binary string (code points U+0000..U+00FF as UTF-8) to exactly n bytes.
 * 0 = ok, -1 = other length or a code point above U+00FF. */
int  wt_utf8_bin(const char *s, size_t slen, uint8_t *out, size_t n);

/* JSON writer into a fixed buffer; ovf is sticky */
typedef struct { char *p; size_t cap, len; int ovf; } wt_jbuf;
void wt_jb_raw(wt_jbuf *b, const char *s);
void wt_jb_str(wt_jbuf *b, const char *s);                       /* "..." escaped */
void wt_jb_bin(wt_jbuf *b, const uint8_t *v, size_t n);          /* binary string */

/* offer_ids already answered */
typedef struct { uint8_t id[WT_REPLAY_N][WT_ID_LEN]; int n, next; } wt_replay;
int  wt_replay_has(const wt_replay *r, const uint8_t id[WT_ID_LEN]);
void wt_replay_add(wt_replay *r, const uint8_t id[WT_ID_LEN]);

#endif
