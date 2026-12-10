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
 * there (also called by control.c after a key change); at shutdown
 * wt_stop_signal() first (no wait), wt_stop() before webrtc_stop(). wt_tick()
 * reads webtorrent.* from g_cfg and starts, stops or re-keys the tracker
 * threads, and ends remote sessions on a key change or when switched off. */
void wt_start(void);
void wt_tick(void);
void wt_stop_signal(void);
void wt_stop(void);

/* New share key (20 random [a-zA-Z0-9]) when force or none is set, stored
 * in g_cfg and written to the config file at once. 0 = made and written,
 * 1 = a key exists (no force), 2 = made but not written, -1 = failed. */
int  wt_key_make(int force);
/* {"key":"..","url":".."} for the configured key; -1 when it is not usable */
int  wt_share_json(char *buf, size_t cap);
/* GET /control: the caps entry and the status object (no key, no URL with
 * key). snprintf semantics. */
int  wt_caps_json(char *buf, size_t cap);
int  wt_status_json(char *buf, size_t cap);

#endif
#endif
