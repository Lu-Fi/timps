/* stun.h - the sliver of RFC 5389/8445 an ICE-lite responder needs.
 *
 * timps never gathers candidates, never sends a Binding Request and never
 * runs connectivity checks: the browser does all of that. All that is needed
 * here is to recognise the browser's checks, prove we hold the ice-pwd we put
 * in the SDP answer, and answer them. Only compiled with USE_WEBRTC.
 */
#ifndef MS_STUN_H
#define MS_STUN_H
#ifdef USE_WEBRTC

#include <stdint.h>
#include <netinet/in.h>

#define STUN_MAX_MSG 1024

typedef struct {
    uint8_t txid[12];
    char    username[192];   /* USERNAME value: "<our-ufrag>:<their-ufrag>" */
    int     use_candidate;   /* nomination flag (RFC 8445 7.3.1.5) */
} stun_req;

/* Cheap classifier for the RFC 7983 demux: first two bits zero and the magic
 * cookie present. Says nothing about authenticity. */
int stun_is_stun(const uint8_t *p, int len);

/* Parse a Binding Request and verify BOTH its FINGERPRINT and its
 * MESSAGE-INTEGRITY against `pwd` (our ice-pwd, the short-term credential).
 * Returns 1 only for a request that carried a valid integrity attribute -
 * everything else is 0, which is what lets the DTLS layer below treat a
 * latched peer address as already authenticated. A non-NULL `user` must
 * match USERNAME, checked before the HMAC. */
int stun_parse_request(const uint8_t *p, int len, const char *pwd,
                       const char *user, stun_req *out);

/* Binding Success Response with XOR-MAPPED-ADDRESS, MESSAGE-INTEGRITY and
 * FINGERPRINT. Returns the length written, or -1. */
int stun_build_response(uint8_t *out, int cap, const uint8_t txid[12],
                        const struct sockaddr_in *peer, const char *pwd);

#ifdef USE_WEBTORRENT
/* Client side, for the WebTorrent path: a srflx query and the hole punch.
 * Binding Request; with user/pwd an ICE check (USERNAME, ICE-CONTROLLED with
 * the tiebreaker, PRIORITY, MESSAGE-INTEGRITY, FINGERPRINT), without them a
 * bare request to a STUN server. Returns the length, or -1. */
int stun_build_request(uint8_t *out, int cap, const uint8_t txid[12],
                       const char *user, const char *pwd, uint32_t prio,
                       const uint8_t tiebreak[8]);
/* 1 = a Binding Success Response to txid carrying an IPv4 (XOR-)MAPPED-
 * ADDRESS, stored in *mapped; 0 otherwise. Not authenticated: only used for
 * the answer to our own query to the STUN server. */
int stun_parse_success(const uint8_t *p, int len, const uint8_t txid[12],
                       struct sockaddr_in *mapped);
#endif

#endif /* USE_WEBRTC */
#endif
