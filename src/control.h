/* control.h - optional live-control parsing (compiled only with -DUSE_CONTROL).
 *
 * POST /control takes a nested JSON blob (prudynt-like, but native timps):
 *
 *   { "image": {"brightness":140,"contrast":128,"saturation":128,
 *               "sharpness":128,"hue":128,"hflip":0,"vflip":0,"running_mode":1,
 *               "anti_flicker":1,"ae_compensation":128,"max_again":160,
 *               "max_dgain":80,"sinter_strength":128,"temper_strength":128,
 *               "dpc_strength":128,"defog_strength":128,"drc_strength":128,
 *               "highlight_depress":0,"backlight_compensation":0,"colorfx":0,"scene":0,
 *               "core_wb_mode":0,"wb_rgain":0,"wb_bgain":0},
 *     "audio": {"volume":90,"gain":30,"alc_gain":0,"high_pass":1,"agc":1,
 *               "agc_target_dbfs":10,"agc_compression_db":0,"ns":2,
 *               "enabled":1,"codec":"aac","samplerate":16000,"channels":1,
 *               "bitrate":32,"force_stereo":0,
 *               "spk_enabled":0,"spk_volume":80,"spk_gain":25},
 *     "osd":   {"enabled":1},                          <- master switch only
 *     "osd0":  {"0":{"enabled":1,"text":"%Y-%m-%d %H:%M:%S","x":10,"y":10,
 *                    "font_size":32,"color":"0xFFFFFFFF",
 *                    "outline":1,"outline_color":"0xFF000000"},
 *               "3":{"enabled":0}},                    <- video stream 0 items
 *     "osd1":  {"0":{"text":"sub cam"}},               <- video stream 1 items
 *     "video": {"0":{"enabled":1,"codec":"h264","width":1920,"height":1080,
 *                    "fps":25,"bitrate":3500,"rc_mode":"cbr","gop":50,
 *                    "max_gop":60,"profile":2,"qp":35,"min_qp":20,
 *                    "max_qp":45,"rotation":0,"buffers":2,
 *                    "rtsp_path":"/ch0"},
 *               "1":{"bitrate":600}},
 *     "sensor":{"model":"gc2053","i2c_addr":55,"fps":25,
 *               "width":1920,"height":1080} }
 *
 * Every recognized setting is flattened to its config-file key (image.*,
 * audio.*, osdS.N.* per stream S, osd.enabled, videoN.*, sensor.*), applied
 * to the in-memory config,
 * OSD: every video stream has its own independent overlay set. The canonical
 * keys are osd<S>.<N>.<field> ("osd0"/"osd1" JSON sections, applied live via
 * imp_osd). The legacy shared form {"osd":{"0":{...}}} -> osdN.* keys is
 * still parsed and mirrors the item onto EVERY stream (backward compat).
 * applied live through hub_control() -> HAL, and finally persisted into the
 * config file (only the changed keys; comments/order preserved). Live audio
 * keys are volume/gain/alc_gain/mute/talk_ws (spk_* and aec at the next AO
 * open);
 * the F_RESTART ones (codec, samplerate, agc, ns, ...) take effect on
 * restart. videoN.* and sensor.* keys are persist-first: every one
 * is stored + persisted, and MOST take effect on the next restart only
 * (encoder/FrameSource/sensor attributes are not reconfigured on the running
 * pipeline) - EXCEPT the rate-control subset this platform can apply to the
 * live encoder (enc_caps.h; classic SoCs: the whole rc block incl. rc_mode,
 * new-API SoCs: bitrate/min_qp/max_qp plus i_bias_lvl on T31/C100; host sim:
 * none). GET /control advertises that subset as "caps":{"video_live":[...]}
 * next to the conservative "restart":["video","sensor",...] list, and
 * each POST reply reports in "deferred"/"deferred_keys" which of ITS changed
 * video/sensor fields (never rtsp_path, which is live) and F_RESTART
 * audio or osd fields did NOT reach the running pipeline (channel down,
 * classic H265, rejected IMP call, sim) - so a caller can tell what is in
 * effect now from what waits for a restart, per request, not per platform
 * guess. Unknown keys and missing fields are ignored - and the unknown ones are
 * now NAMED back in the reply's "ignored" array, so a body mixing a valid key
 * with a typo no longer reads as a clean success. The legacy flat form ({"brightness":140,
 * "running_mode":1, "force_mode":"night"}) still works and maps to image.*.
 *
 * Further sections (applied live + persisted, see control.c):
 *   "record":    {"active":1|0} manual override + the record.* config keys
 *                (enabled/channel/mode/dir/name/segment_s/pre_roll_s/
 *                post_roll_s/min_free_mb/audio)
 *   "timelapse": the timelapse.* config keys (enabled/channel/dir/name/
 *                interval_s/keep_days); the running timelapse thread reads
 *                them live. GET /control echoes both sections with live
 *                status (recording/free_mb/last_file/...). */
#ifndef MS_CONTROL_H
#define MS_CONTROL_H
#include <stddef.h>
#include "hal/imp_motion.h"   /* ms_motion_status for control_motion_json */

/* Apply + persist the settings found in a JSON text. No-op for unknown keys.
 * Safe to call with a partial/empty string. */
/* Outcome of one POST /control body. The old signature was void and httpd
 * answered {"ok":true} unconditionally - the response did not merely omit an
 * error, it ASSERTED success, so a client could not tell a typo from a write.
 *
 * apply_ctrl_fields walks the field TABLE and looks each name up in the body, so
 * the apply path is structurally blind to a key the tables do not know. What CAN
 * be stated exactly is how many known fields the body carried - and that is
 * enough for a client to verify its own write: post one key, expect
 * accepted >= 1. The unknown names are reported separately by a second, purely
 * informational walk in the other direction (ign_scan, see `ignored` below).
 *
 *   accepted - fields recognised and applied, INCLUDING writes of the value a
 *              field already had. Kept separate from `changed` on purpose: a
 *              client re-posting the current value must not read an empty
 *              change list as failure.
 *   changed  - subset that actually differed; these are echoed with their
 *              EFFECTIVE value, i.e. after clamping. Clamping is deliberate and
 *              documented, so a clamped write is a success, not an error - the
 *              echo is how the caller learns what it really got.
 *   rejected - values refused outright (empty, "null", "undefined"), plus
 *              COMMANDS that were understood and failed (record.clip with an
 *              unwritable path). accepted==0 with rejected>0 is a different
 *              answer from accepted==0 with rejected==0 and httpd.c grades it
 *              differently (409 vs 422): the first means the key names were
 *              right and the values were not, the second means this build does
 *              not know the key names at all. */
#define CTRL_ECHO_CAP 512
#define CTRL_DEFER_CAP 1024
#define CTRL_IGN_CAP 512
#define CTRL_ERR_CAP 512
/* longest field name ign_note() will carry; the longest key any table holds is
 * daynight.total_gain_night_threshold's 26-char leaf, so anything near this is
 * already not a field name. */
#define CTRL_IGN_NAME 48
typedef struct {
    int accepted;
    int changed;
    int rejected;
    /* applied but NOT written to the config file: one request changed more
     * keys than the persist list holds. Live now, gone after a reboot - and
     * until this counter existed the caller had no way to learn that. */
    int not_persisted;
    /* changed keys queued for the rate-limited file write (persist_gate.h):
     * on disk within PG_WINDOW_US, or at shutdown; lost only on power loss */
    int pending;
    /* CHANGED videoN.* / sensor.* / F_RESTART fields that were persisted but
     * did NOT reach the running pipeline (hub_control() returned 0): they take
     * effect on the next daemon restart. Subset of `changed` - an unchanged re-post
     * reports nothing here, exactly like the echo. defer[] carries the keys
     * as a ready-made JSON array body ("\"video0.width\",\"sensor.fps\"");
     * defer_full mirrors echo_full (0 = list overflowed, count still exact). */
    int deferred;
    /* The changed settings as a ready-made JSON object body, e.g.
     * "\"daynight.day_confirm_s\":\"41\"" - EFFECTIVE values, i.e. after
     * clamping, which is the whole point: a caller that posted 999 and got 99
     * learns so from the reply instead of having to GET the whole document
     * again. Bounded on purpose (one connection thread's stack is already the
     * tightest in the daemon); if more changed than fits, `echo_full` stays 0
     * and the caller falls back to a GET. */
    char echo[CTRL_ECHO_CAP];
    int  echo_full;   /* 1 = echo lists every changed field */
    char defer[CTRL_DEFER_CAP];
    int  defer_full;  /* 1 = defer lists every deferred field */
    /* Fields the request CARRIED that this build did not apply: a typo, a key
     * from another section, a key gated out of this binary, or one with no
     * F_CTRL. Independent of accepted/changed/rejected - nothing about what is
     * applied changes because of this list, it only stops a mixed request from
     * looking like a clean success. `{"quality_lvl":7,"quality_level":5}`
     * answered 200 accepted:1 and dropped the typo without a word; only an
     * all-unknown request was ever visible (422 unknown_fields), i.e. the case
     * a client is least likely to hit. Prefixed keys, as a ready-made JSON
     * array body ("\"video0.quality_level\""). ign_full mirrors echo_full/
     * defer_full: 0 = the list is short (buffer full, or a name too long to
     * carry).
     *
     * Scope, so a caller does not over-read it: it reports unknown FIELDS
     * inside sections this build understands. An unknown top-level section, an
     * out-of-range stream/item index, and an object-valued member are not
     * fields and are not listed - a `0` there is not a promise that every name
     * in the body was understood. */
    char ign[CTRL_IGN_CAP];
    int  ign_full;
    /* "unsupported": F_NOHW keys the body carried (feature absent on this SoC);
     * not applied, not counted in accepted. JSON array body, prefixed names. */
    char uns[CTRL_IGN_CAP];
    int  uns_n;
    /* "errors": per key the numeric reason (err_codes.h) it was refused, not
     * applied, or will not take effect at the next start (videoN.rotation).
     * JSON object body; err_n counts entries even when err_full is 0. */
    char err[CTRL_ERR_CAP];
    int  err_full, err_n;
#ifdef USE_WEBTORRENT
    /* {"key":..,"url":..} after {"webtorrent":{"action":"share"|"rotate"}} */
    char wt[384];
#endif
} ctrl_result;

/* Returns 0 if the body was a JSON object, -1 if it was not parseable at all,
 * -2 on an internal failure (OOM), -3 if control_quiesce() has already been
 * called (shutting down), -4 if another POST held the apply lock for
 * CTL_LOCK_S (a wedged libimp call) - none of which is the caller's fault and must not
 * be reported to it as a bad request (httpd.c answers 503 to -2/-3, 400 to
 * -1). res may be NULL; on -2/-3 only its counters are set, not its echo. */
int control_apply_json(const char *json, ctrl_result *res);
/* Shutdown: refuse new POSTs (-2 -> 503) and wait up to timeout_ms for one
 * still applying/persisting, so process exit cannot cut its config write. */
void control_quiesce(int timeout_ms);
/* main loop, ~1 s: writes the pending config keys once their window is over */
void control_tick(void);
/* write the pending config keys now (shutdown, after the last POST) */
void control_persist_flush(void);
/* Bracket the HTTP response write for a successfully applied POST (prc==0),
 * httpd.c only. control_apply_json() returning is not the end of the story:
 * the connection thread still has to serialize and write the response, and
 * httpd_stop()'s ms_creg_wake_all() (right after control_quiesce()) force-
 * closes every open connection's fd, response in flight or not. Without
 * this, a change that landed and persisted fine can still be reported to
 * the client as a failure if it races shutdown - seen for real: a
 * switch_cmd hook's self-loopback POST persisted image.running_mode
 * correctly and then logged "POST failed" because the 200 it should have
 * gotten was cut off mid-write. control_quiesce() waits (bounded) for this
 * to reach 0 before the caller is allowed to start closing connections. */
void control_response_begin(void);
void control_response_end(void);

/* Shared read-only status object builders: GET /control embeds these and the
 * /events SSE stream pushes them stand-alone, so both endpoints emit the
 * IDENTICAL shape by construction. Each writes one complete {...} object and
 * returns the would-be length like snprintf (>= cap means truncated). The
 * caller provides the snapshot so dedup compares exactly what was sent. */
int  control_motion_json(char *buf, size_t cap, const ms_motion_status *st);
int  control_daynight_json(char *buf, size_t cap, int enabled, int mode,
                           float brightness, float total_gain, float exposure,
                           float ae_luma, float night_ref, float probe_bar,
                           int isp_desync);

/* Serialize the current (in-memory) controllable values as JSON into buf.
 * The dump starts with a per-build capability list
 * "caps":{"image":[...],"audio":[...],"osd":[...],"restart":[...]}:
 * image/audio list the keys the HAL wires LIVE on this PLATFORM
 * (isp_caps.h/audio_caps.h) so the WebUI can grey out what the SoC cannot do;
 * "osd" lists the per-item leaf keys /control accepts (incl. outline/
 * outline_color; the sets are dumped per stream as "osd0"/"osd1" and the
 * master "enabled" needs a restart); "restart" lists the sections (video,
 * sensor) whose keys are persist-only plus every F_RESTART key of audio.* and
 * osd.* by full name ("audio.codec", "osd.font_path", ...);
 * rtsp_max_clients/http_max_clients/events_max_clients are the concurrent-
 * client ceilings each server refuses past (503 / 503 / 503) - not inferable
 * from anywhere else, and per-board, since the first two are -D overridable.
 * Top-level "srt" and "tls" objects report per-BUILD feature availability the
 * same way ({"available":0} when the binary was compiled without it): the
 * fleet's firmware and standalone builds differ in exactly these, and the
 * version string cannot tell them apart.
 * Returns the number of bytes written (excluding the NUL), or -1 if the output
 * did not fit in cap (the buffer holds a truncated, INVALID-JSON prefix - the
 * caller must not serve it as a successful response). */
int  control_get_json(char *buf, size_t cap);

/* GET /control?fields=1: the authoritative inventory of every F_CTRL-flagged
 * config field, grouped by section (config.h's cfg_fields_*() accessor
 * names: "image","audio","sensor","osd","osd_item","motion","record",
 * "timelapse","daynight","video","privacy","roi" - the only sections that have any
 * F_CTRL fields at all; jpeg/rtsp/http/events/general/sim/srt have none).
 * Walks the SAME tables apply_ctrl_fields() uses in control.c - never
 * hand-lists field names a second time, so this can't itself drift from what
 * POST /control actually accepts. Exists so an external test harness (see
 * scripts/timps-qa.sh section 8) can diff its own hand-maintained
 * "fields I test" list against this and flag newly-added POST-able fields
 * that nobody wired into test coverage yet - the exact bug class the F_CTRL
 * consolidation itself fixed one layer down (config.c fields existing but
 * never reachable from a hand-written array), recurring one layer up in the
 * QA script. "osd_item"/"video"/"privacy" are per-instance tables (one
 * field-name set shared by every OSD item / video stream / privacy region,
 * not enumerated per index) - a listed name means "instance>0" too, not just
 * index 0. Returns the byte count like control_get_json, or -1 if truncated. */
int  control_fields_json(char *buf, size_t cap);

/* GET /control?stats=1: the slow-path complement of the /events "stats" push,
 * for the WebUI preview stats card.
 *
 * Deliberately NOT a subset of the full snapshot: it carries only the fields
 * the SSE "stats" event cannot (per-stream configured gop/profile/rc_mode, and
 * the IMP_Encoder_Query backlog ave_bitrate/left_pics/left_stream_bytes/
 * left_stream_frames), because fps/kbps/dims/codec/subs/drop counters already
 * arrive pushed. The card used to poll the whole ~8 KB /control document every
 * 5 s for those few hundred bytes. Anything else that card needs later belongs
 * here too - the contract is "what the stats push can't carry", not "encoder".
 *
 * Shape mirrors the corresponding sub-objects of the full snapshot so a client
 * can read either source with the same code:
 *   {"video":{"0":{"gop":..,"profile":..,"rc_mode":".."},..},
 *    "encoder":{"0":{"left_pics":..,"left_stream_bytes":..,
 *                    "left_stream_frames":..[,"ave_bitrate":..]},..},
 *    "system":{"ncpu":..,"load":[1,5,15],"mem_total_kb":..,"mem_avail_kb":..,
 *              "cpu_pct":..,"timps_cpu_pct":..,"timps_rss_kb":..}}
 * "system" (not in the full snapshot) is read from /proc per request; the two
 * CPU shares are of the whole machine since the previous sample, -1 at first
 * (docs/ai/reference.md). "video" lists every stream slot; "encoder" omits channels whose query fails
 * (disabled stream / SW-rotate path / host sim) rather than reporting zeros,
 * and ave_bitrate only appears where the SoC supplies it - same rules as the
 * full snapshot. Returns the byte count like control_get_json, or -1 if
 * truncated. */
int  control_stats_json(char *buf, size_t cap);

/* GET /control?dn_history=1: the daynight decision series the WebUI tuning
 * graph plots, paged out of the in-RAM ring in events.c.
 *
 * ?last=N  backfills from the newest N samples (page load / lapped-cursor
 * resync); ?since=S tails from a cursor. Either way a response carries at
 * most DN_HISTORY_MAX_ROWS rows - a client with more to catch up on just
 * follows "next" again until it equals "head". The answer carries head/oldest/next/lapped so a
 * client can tell "nothing new" from "I fell out of the window", plus a
 * t_now/wall_now pair: samples are stamped monotonically because the camera
 * boots without NTP, so the client re-derives wall times from that pair on
 * every response and a mid-session clock step moves the whole series
 * together instead of tearing it.
 *
 * Returns the byte count, -1 if truncated, -2 on allocation failure. */
#define DN_HISTORY_MAX_ROWS 600
int  control_dn_history_json(char *buf, size_t cap, unsigned since, int last,
                             int max);

#endif
