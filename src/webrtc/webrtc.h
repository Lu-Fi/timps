/* webrtc.h - optional WHEP endpoint: ICE-lite + DTLS-SRTP, H264 + G.711.
 *
 * Answer a browser's SDP offer, respond to its STUN connectivity checks as an
 * ICE-lite peer, complete the DTLS handshake as the passive side, then send
 * the hub's H264 stream - and, when the daemon's audio.codec really is G.711
 * (or Opus in a USE_STREAM_OPUS build), the audio source bundled alongside
 * it - through the rtsp/rtp.c packetizer and srtp.c.
 * Deliberately NOT here: AAC audio (an offer's audio m-section is answered
 * with port 0 instead), NACK/retransmission, FEC, simulcast, congestion
 * control, H265, IPv6, RTP header extensions.
 * Only compiled with USE_WEBRTC.
 */
#ifndef MS_WEBRTC_H
#define MS_WEBRTC_H
#ifdef USE_WEBRTC

#include "../config.h"

/* Builds the shared DTLS context (cert/key are http.tls_cert/http.tls_key)
 * when webrtc.enabled is set. Safe to call when disabled - it just logs
 * nothing and leaves webrtc_available() at 0. */
void webrtc_start(const ms_config *cfg);
void webrtc_stop(void);
int  webrtc_available(void);

/* POST /webrtc/whep. `offer` is the request body (an SDP offer), `local_ip`
 * the dotted address the client reached us on (getsockname on the HTTP
 * connection), which becomes our single host candidate. `req_chn` is the
 * ?chn= video stream, -1 for webrtc.channel. Returns the HTTP status code to
 * send; on 201 `ans` holds the SDP answer and `sid` the session id for the
 * Location header. */
int  webrtc_whep(const char *offer, const char *local_ip, int req_chn,
                 const char *agent, char *ans, int anscap, char *sid, int sidcap);

/* DELETE /webrtc/whep/<id> (the Location the 201 handed out). Stops the
 * session's media thread and returns only once it has actually released its
 * socket, hub subscriptions and DTLS/SRTP state - so a viewer's tab closing
 * frees the slot immediately instead of burning the 30 s idle timeout.
 * Returns the HTTP status: 200 for a session that existed, 404 otherwise. */
int  webrtc_delete(const char *id);

#ifdef USE_WEBTORRENT
#include <netinet/in.h>
/* Remote viewer through a WebTorrent tracker (src/webtorrent/wt.c). The offer
 * is already authenticated (HMAC) when it gets here. */
typedef struct {
    int stream;                       /* a=x-raptor-stream; -1 = none */
    int max_remote;                   /* webtorrent.max_sessions */
    int talk;                         /* talk-back allowed (webtorrent.talk) */
    const struct sockaddr_in *stun;   /* resolved STUN server, NULL = no query */
    /* out */
    int  srflx_ok;                    /* -1 not tried, 0 failed, 1 ok */
    char srflx[24];                   /* "a.b.c.d:port" */
    int  audio;                       /* audio m-section answered */
} wrtc_remote;
/* WRTC_NO_H264: neither stream is H264; WRTC_FULL: remote cap or no slot */
#define WRTC_NO_H264 415
#define WRTC_FULL    429
/* Same answer as webrtc_whep() plus a srflx candidate (STUN query on the
 * session socket) and hole-punch checks to the offer's candidates. Audio:
 * G.711 with the offer's PT, or PCMU with the static PT 0 when the relayed
 * offer lists none (the viewer strips its relayed copy; its browser's offer
 * has PCMU); Opus only without that. With rm->talk and PCMU the audio is
 * answered sendrecv and the viewer's microphone goes to the speaker
 * (USE_BACKCHANNEL builds). Refused (404) once webrtc_stop() began. */
int  webrtc_answer_remote(const char *offer, const char *local_ip, wrtc_remote *rm,
                          char *ans, int anscap, char *sid, int sidcap);
int  webrtc_remote_sessions(void);
/* End every remote session (rotate, disable); LAN WHEP sessions stay.
 * Returns how many were asked to stop. */
int  webrtc_close_remote(void);
/* webtorrent.talk went off: running remote sessions stop taking talk-back
 * (their SDP stays sendrecv; the RTP is dropped and the speaker given back). */
void webrtc_remote_talk_off(void);
/* What a remote answer now carries as audio: "pcmu" (audio.codec or
 * audio.codec2), else "opus" (audio.codec = opus, USE_STREAM_OPUS), else
 * "none" (a PCMA source is not in the viewer's offer). */
const char *webrtc_remote_audio(void);
#endif

#endif /* USE_WEBRTC */
#endif
