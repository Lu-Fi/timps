/* wt.h - remote viewing through WebTorrent trackers (raptor rwd compatible).
 *
 * The camera announces itself in a room (SHA-256("raptor:" + share key)) on
 * public WSS trackers, receives the viewer page's signed WebRTC offer through
 * the tracker, answers it signed (webrtc.c does the WebRTC part) and the media
 * then goes directly between camera and browser. Only compiled with
 * USE_WEBTORRENT; runtime switch webtorrent.enabled (default 0).
 */
#ifndef MS_WT_H
#define MS_WT_H
#ifdef USE_WEBTORRENT

#include <stddef.h>

/* main(): after webrtc_start(), before the main loop; wt_tick() once a second
 * there (also called by control.c after a key change); wt_stop() before
 * webrtc_stop(). wt_tick() reads webtorrent.* from g_cfg and starts, stops or
 * re-keys the tracker threads. */
void wt_start(void);
void wt_tick(void);
void wt_stop(void);

/* New configured share key (20 random [a-zA-Z0-9]); 0 = ok */
int  wt_new_key(char out[32]);
/* {"key":"..","url":".."} for the configured key; -1 when it is not usable */
int  wt_share_json(char *buf, size_t cap);
/* GET /control: the caps entry and the status object (no key, no URL with
 * key). snprintf semantics. */
int  wt_caps_json(char *buf, size_t cap);
int  wt_status_json(char *buf, size_t cap);

#endif
#endif
