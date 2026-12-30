# timps — Troubleshooting Catalogue

**Audience: an AI assistant helping a thingino user whose camera misbehaves.**
Companion to `docs/ai/reference.md` (what timps *is*) and
`docs/ai/config-keys.md` (what every key *means*). This file is the
*failure* view: symptom → cause → how to confirm → fix.

## How to use this file

1. Start at **§0 Quick triage**: match the user's words to a section anchor.
2. If the user pasted a log line, go straight to **§12 Log-message
   dictionary** — it covers every `LOGE`/`LOGW` string in `src/`.
3. Always confirm build and version first: `GET /control` → `version`,
   `caps.*`, `*.available`. Most "it doesn't work" reports are
   *compiled out*, not misconfigured. The section after this one lists the
   commands and a bug-report checklist.
4. Quote key names exactly. A wrong key name sends the user on a dead end,
   and `POST /control` silently lists unknown names under `ignored`.
5. Entries marked **(unverified)** are inference, vendor documentation or a
   field measurement with no record in this repository — say so when you
   repeat them.
6. §15 is the closing note for the assistant; **§16 follows it** and catalogues
   the shipped scripts and CGIs.

Everything else here was read out of this repository at **v1.9.28
(2026-09-28)**; a statement marked **since v1.9.28** is new in that release
(on an older camera the previous behaviour applies). Source files are named; line numbers deliberately are not.

---

## What runs on this camera, and a bug-report checklist

Added for v1.12.0. Ask for these before diagnosing anything; most reports are
a different build, a different libimp or a different streamer.

### How to tell what runs

| Question | Command | What it tells |
| --- | --- | --- |
| Which timps binary? | `timpsd -V` (or `--version`) | Prints `timps <version>` (the `git describe` string the binary was built from) and exits; starts no daemon (`src/main.c`). `-v` is **not** the version: it starts the daemon with DEBUG logging. |
| What does the running daemon say? | `curl -s http://127.0.0.1:8880/control` | `version` (same string, from the process that actually runs) and `caps` (what this build can do on this SoC with this libimp). A `-V` that differs from `version` means the daemon was not restarted after an update. |
| Vendor libimp or OpenIMP? | `timpsd --check-libs; echo $?` | `timpsd: libimp OK (vendor build, <lib>)` or `(OpenIMP build, <lib>)` and exit 0; 78 = binary and libimp are from different stacks, 79 = a required IMP function is missing, 80 = could not check (§1.11). Reads no config and takes no lock, so it is safe while the daemon runs. |
| Which firmware image? | `grep -E '^(BUILD_ID\|SOC\|IMAGE_ID)=' /etc/os-release` | thingino writes `BUILD_ID="<branch>+<commit>, <build time>"`, plus the SoC family and the image (board) name. |

A timps version alone does not identify a build: the `USE_*` options and the
libimp flavour differ per image. Branch on `caps`, never on the version.

### Bug-report checklist

Collect, then open an issue at <https://github.com/Lu-Fi/timps/issues>:

1. timps version: `timpsd -V` and `version` from `GET /control`.
2. Image: `BUILD_ID` from `/etc/os-release`.
3. SoC and sensor: `SOC` from `/etc/os-release`, `sensor.model` from
   `GET /control`.
4. Which libimp: the `timpsd --check-libs` line (vendor or OpenIMP).
5. The relevant `/etc/timps.conf` keys, exact names and values (remove
   `*.pass`, `http.token` and `srt.passphrase`).
6. The log: `logread | grep -E 'timpsd|libimp'` (the init script logs with
   the tag `timps`; `grep timps` catches both).
7. The full `GET /control` answer (`caps`, `last_errors`, the section of the
   feature).
8. What was expected and what was seen, with the time it happened.

For the meaning of a pasted log line use §12; do not repeat it here.

---

## 0. Quick triage

| The user says… | Go to |
| --- | --- |
| "No video at all", stream URL just hangs | [§2 Video/encoder](#2-video-and-encoder), [§1 Startup](#1-startup-and-config) |
| "Daemon isn't running / camera keeps rebooting" | [§1 Startup](#1-startup-and-config) |
| "It just died / exited on its own", a pasted `/run/timps.crash` | [§1.9 Exit codes and crash artefacts](#19-startup-exit-codes-and-crash-artefacts) |
| "timpsd is not started", `libimp mismatch` / `libimp lacks` in the log, exit 78/79 | [§1.11 libimp does not fit the build](#111-libimp-does-not-fit-the-build-exit-78--79) |
| "Black image" / "green image" / "frozen frame" | [§2 Video/encoder](#2-video-and-encoder), [§3 Image/ISP](#3-image--isp--day-night) |
| "Purple / pink / IR-tinted picture" | [§3 Image/ISP](#3-image--isp--day-night) |
| "Horizontal bands / flicker under lights" | [§3 Image/ISP](#3-image--isp--day-night) |
| "Image is upside down / sideways / rotation ignored" | [§2 Video/encoder](#2-video-and-encoder) |
| "Choppy, stuttering, freezes then jumps" | [§2 Video/encoder](#2-video-and-encoder), [§4 Streaming](#4-streaming-per-protocol) |
| "Bitrate is way higher than I set" | [§2 Video/encoder](#2-video-and-encoder) |
| "RTSP won't connect" / VLC error | [§4.1 RTSP](#41-rtsp) |
| "Browser preview black / stalls" | [§4.2 HTTP](#42-http-fmp4-mjpeg-snapshot-sse) |
| "WebRTC stays black / never connects" | [§4.3 WebRTC/WHEP](#43-webrtc--whep) |
| "viewer.thingino.com / share link does not connect" (WebTorrent) | [§4.3a Remote viewing](#43a-remote-viewing-via-webtorrent-trackers) |
| "SRT player gets nothing" | [§4.4 SRT](#44-srt) |
| "No audio" (anywhere) | [§6 Audio](#6-audio-and-backchannel) |
| "Talk-back / two-way audio doesn't work" | [§6 Audio](#6-audio-and-backchannel) |
| "Mic got noisy after I used talk" | [§6 Audio](#6-audio-and-backchannel) |
| "No motion events" / "too many motion events" | [§7 Motion](#7-motion) |
| "No recordings" / "recordings have gaps" | [§5 Recording](#5-recording-timelapse-storage) |
| "SD card / NFS share fills up" | [§5 Recording](#5-recording-timelapse-storage) |
| "Day/night keeps flapping" | [§3 Image/ISP](#3-image--isp--day-night) |
| "Stays in night mode all day" / "never goes to night" | [§3 Image/ISP](#3-image--isp--day-night) |
| "CPU pegged / camera hot / load high" | [§2 Video/encoder](#2-video-and-encoder) |
| "Settings don't stick after reboot" | [§1 Startup](#1-startup-and-config) |
| "Can't log in" / 401 / 403 | [§8 Auth/network/TLS](#8-auth-network-tls) |
| "Browser warns about the certificate" | [§8 Auth/network/TLS](#8-auth-network-tls) |
| "https:// doesn't load but http:// does" (or vice versa) | [§8 Auth/network/TLS](#8-auth-network-tls) |
| "WebUI page is missing / buttons do nothing" | [§9 WebUI and plugins](#9-webui-and-plugins) |
| "PTZ / pan-tilt doesn't move" | [§10 PTZ interplay](#10-ptz-interplay-thingino-motors) |
| "Upgraded and now X broke" | [§11 Build/flash/OTA](#11-build-flash-ota) |
| "Flash full / OTA fails / no space" | [§11 Build/flash/OTA](#11-build-flash-ota) |
| "It worked on prudynt" | `docs/ai/reference.md` §1 — different daemon, different config file |
| "The snapshot button / heartbeat / restart button is broken" | [§16 Shipped scripts and CGIs](#16-shipped-scripts-cgis-and-helpers), [§9 WebUI](#9-webui-and-plugins) |
| "What does `/usr/sbin/<x>` do?" / a shipped script misbehaves | [§16 Shipped scripts and CGIs](#16-shipped-scripts-cgis-and-helpers) |
| "Which version / build / libimp is this?", a bug report | [What runs on this camera](#what-runs-on-this-camera-and-a-bug-report-checklist) |
| A pasted log line | [§12 Log dictionary](#12-log-message-dictionary) |
| A config file that "looks right" | [§13 Misconfiguration gallery](#13-misconfiguration-gallery) |

---

## 1. Startup and config

### 1.1 The daemon does not come up at all

**Symptom:** no stream on any port, `GET /control` refused, WebUI shows
nothing.

Confirm, in this order:

```sh
ls -l /usr/bin/timpsd        # wrong streamer? prudynt/raptor has no timpsd
pidof timpsd
logread | grep -i timps | tail -n 100
```

`timpsd` writes to syslog because `general.syslog` defaults to on; the init
script backgrounds the process, so **stderr is discarded** — `logread` is the
only log. `src/main.c` parses `-c <config>`, `-v` (raise the level to DEBUG
— **verbose, not version**: `timpsd -v` starts the daemon, and a second one
refuses at the lock; **up to v1.9.28 it was undone a moment later** by the
config file's `general.loglevel`, so it only covered the config parse — use
`general.debug_modules` there), `-h` (print `timps <version>` plus a one-line
usage and exit 0), and **since v1.10.0** `-V`/`--version` (print
`timps <version>`, exit 0) and `--check-libs` (§1.11). **Since v1.9.30** any
other argument exits **2** with `timps: invalid argument '<arg>'` and the usage
line; up to v1.9.29 it was silently ignored and the daemon started. The default
config path is `/etc/timps.conf`.

| Log line (`src/main.c`) | Cause | Fix |
| --- | --- | --- |
| `another timpsd instance already holds <path> - refusing to start` | Single-instance lock held. A second instance re-initialising the ISP would corrupt the first one's pipeline, so it refuses. Exit code **1**. | Find and stop the other `timpsd`. Usually a hand-started one plus the init script. |
| `[LIBIMP] libimp mismatch: …` / `[LIBIMP] libimp lacks …`, or `timpsd not started (exit 78)` under tag `timps` | **Since v1.10.0.** `timpsd` and `libimp.so` belong to different stacks; exit **78**/**79** before config, lock or ISP. | §1.11 |
| `no HAL backend available` | Binary built without a usable HAL (neither the Ingenic backend nor the sim). | Build problem, not config — rebuild the package. |
| `HAL init failed - retrying in <N>s` | The **init** stage failed: `IMP_ISP_Open`, `IMP_ISP_AddSensor`, `IMP_ISP_EnableSensor` or `IMP_System_Init`, all inside `isp_init()`. **Retries forever** with exponential backoff 5 → 60 s, and these failures **do not count** toward the start-failure budget. | See §1.2. |
| `HAL start failed (<n>/10) - unwinding and retrying in <N>s` | The **start** stage failed: framesource/encoder/OSD/bind bring-up in `ing_start()`. This is the only path bounded at `MS_STARTUP_MAX_START_FAILS` = **10**, after which the one-shot reboot fires. | See §1.2. |

**The distinction matters for triage.** A wrong or missing sensor fails in
`isp_init()`, so it produces `HAL init failed - retrying` forever and
**never reaches the reboot escalation**. A camera that reboots itself once has
a *start*-stage problem (rmem, encoder, framesource), not a sensor problem. The
`video pipeline bring-up failed - tearing down partial state` line comes only
from `ing_start()`'s fail label, and is the marker that this attempt was one of
the ten.

### 1.2 The one-shot recovery reboot

After 10 consecutive `start()` failures (or a teardown that had to be
abandoned), `src/main.c` escalates to **one** real `reboot()` and no more.
This is the 2026-08-22 T31 fleet precedent: process-level retries never
cleared the board's stuck rmem carve-out, a real reboot cleared it every time.

The one-shot-ness lives in a marker file, `/etc/timps-startup-reboot.flag`
(`MS_STARTUP_REBOOT_MARKER`). Three log outcomes:

- `… - escalating to ONE reboot before giving up permanently` — normal
  escalation. The camera reboots. Expect it back in a minute.
- `… - AGAIN after the recovery reboot, giving up (needs manual
  intervention)` — the reboot did not help.
  **Do not tell the user to keep power-cycling.** This is a board/hardware or
  SDK-state problem; collect `dmesg` and the full `logread`.
- `…, but reboot marker … not writable (…) - giving up WITHOUT reboot` —
  the rootfs (`/etc`) is full or read-only. Without the
  marker every boot would take the same escalation and reboot again, so
  timps deliberately stays down rather than boot-loop. Fix the rootfs first;
  that re-enables the one-shot recovery reboot.

**since v1.9.28**: after an **abandoned** teardown the same three outcomes happen, but only as
`timpsd: HAL teardown abandoned - …` lines on **stderr** (not syslog): the
`siglongjmp` out of the wedged `g_hal->stop()` may have left the log lock
held, so that path does not risk a `LOGE`. In `logread` it shows as the last
`HAL start failed (N/10) - unwinding and retrying` followed by a reboot or
silence.

Related: `could not clear the startup-reboot marker … Remove it by hand`
means a **stale** marker is sitting there and the *next*, unrelated incident
will skip its recovery reboot. `rm /etc/timps-startup-reboot.flag`.

A camera that "reboots every few minutes" is therefore **not** timps's
escalation path (that fires once), and it cannot be a timps respawn loop
either, because **nothing respawns `timpsd`** (§2.2). Look elsewhere — a
kernel watchdog, a PMIC, or the power supply.

The underlying condition this escalation exists for is worth knowing: after
a restart, **the previous instance's rmem carve-out (22 MB on T31 boards) is
not always released** by the time the new instance runs. `S95timps`'s wait
loop only proves the PID is gone; the kernel-side ISP/encoder release lags.
`IMP_System_Init`'s small allocations squeak through while the encoder's big
contiguous allocation in `start()` still fails. Before v1.9.3 a single
`start()` failure exited the process permanently — 5 of 12 cameras stayed
down after one fleet restart on 2026-08-22 and needed manual reboots.
**Upgrade to ≥ 1.9.3.**

One operational scar to recognise: **`S95timps stop` during a bring-up
backoff sleep kills `timpsd` with no log line at all.** Not because the
handlers are missing — `on_signal` is installed *before* the retry loop, so
`SIGINT`/`SIGTERM` is caught and just clears `g_run`. The silence is that the
loop's own `if (!g_run) return 1;` exits with **no log line at all**: no
`shutting down`, no `teardown complete`. It looks exactly like a silent crash;
the tell is the absence of a crash record in `/run/timps.crash` (§1.9).

### 1.3 Config file handling — what is and is not true

Verified in `src/config.c`:

- **A missing config file is not fatal.** `config load` logs
  `config <path> not found, using defaults` and runs on built-in defaults.
  timps does **not** create the file at first boot; `config_write_keys()`
  creates it the first time something is persisted.
- **Rewrites preserve whole-line comments — but not inline ones.**
  `config_write_keys()` copies the existing file line by line, replaces the
  lines whose key it owns, appends the rest, and writes atomically (`mkstemp` +
  `fsync` + `rename` + directory `fsync`). Full-line comments, blank lines,
  ordering and unknown lines survive. **An inline `# comment` on a rewritten
  key's own line is lost**, because `write_kv_line()` regenerates that line as
  `key = value`. So "the daemon will eat your comments" is wrong *in general*
  and right *for the trailing comment on a key you then change from the WebUI*.
  Matches `docs/ai/config-keys.md` §1.5. On v1.9.27 every rewrite also reset
  the file to mode 0644; **since v1.9.28** it keeps the existing mode, so a
  `chmod 600 /etc/timps.conf` sticks.
- **Duplicate lines for the same key:** the *first* occurrence is replaced,
  later duplicates are **dropped** on the next rewrite. Before a rewrite, the
  loader applies lines in file order, so the **last** one wins at load time.
  A file with two different values for one key therefore changes meaning the
  first time that key is persisted. Remove duplicates.
- **Aliases are canonicalised on write.** A pre-rename alias line (e.g.
  `rtsp.username`, `daynight.total_gain_day_threshold`) is *replaced* by its
  canonical spelling rather than left behind alongside a new line.
- **Long lines are dropped, not truncated:** `config: line longer than 510
  chars skipped (key "…")`. **since v1.9.28** a line with an embedded NUL byte is dropped the
  same way. Only the key is logged, never a prefix of the value.
- **Unbalanced quotes are kept verbatim, quotes included:**
  `config: <key> has an opening quote but no closing one`.
- **Inline comments are stripped** from unquoted values. `osd0.text = Kamera
  #2` persists as `Kamera` — the writer quotes values containing
  `space # " ' ;` for exactly this reason, but a *hand-edited* unquoted value
  loses everything from the `#`. Quote it.
- **Unknown keys log `unknown key <name>` and are dropped.** They are not
  stored, not echoed, and do not survive a rewrite. **since v1.9.28** the most likely
  one after an upgrade is `unknown key osd.vars_file`: the key was removed
  (the `{placeholder}` file is fixed at `/tmp/timps_osd.vars`). Delete the
  line; nothing else changes.

### 1.4 "The setting doesn't stick"

Four distinct causes, distinguishable from the `POST /control` reply body:

| Reply field | Meaning | What to do |
| --- | --- | --- |
| `"ignored":["…"]` | The build does not know that field name (typo, or feature compiled out). Counts are unaffected — a request mixing one good key with one typo still answers `200`. | Check the spelling against `GET /control?fields=1`. |
| `"deferred":N,"deferred_keys":[…]` | Changed fields that were **persisted but did not reach the running pipeline**: `video*`/`sensor.*`, and since v1.9.20 the restart-only `audio.*`/`osd.*` keys (`caps.restart`). | Restart `timpsd`. |
| `"not_persisted":N` | The value is live in memory but was **not written to the file**. | Split the request, or fix the failed write; see below. |
| `"rejected":N` | A value was refused outright (e.g. `speaker play` with a bad path). | Fix the value. |

`not_persisted` in practice: `control.c` batches at most `CTRL_MAX_CHG` =
**48** changed keys per request. Past that the tail stays live-but-unsaved and
`too many settings in one request, <key> not persisted` appears in the log.
A failed config write (no space, read-only overlay, `fsync`/`rename` error) is
counted too, with `<n> setting(s) are live but NOT saved to <path> (<m> more failed writes)` (ERR, at most once a minute) after
the `cannot create tmp …`/`fsync …`/`rename …` warning. The next POST, even
one repeating the same value, retries those keys.

`config_write_keys()` has a second, higher cap of **64** keys per call, whose
warning is `config_write_keys: <n> keys in one call, only the first 64 are
persisted`. **That line is unreachable from `/control`** — 48 < 64 — so if a
user pastes it, the write came from some other caller, not from a POST. Do not
tell them to split their request.

The other way a change silently does not persist:
`read error on <path> … ABORTING the config rewrite … this flash needs
attention` — a bad flash block. The *old* file is intact and the change is
live only. Take this seriously: the flash is failing.

### 1.5 Values that are clamped, coerced or ignored rather than rejected

This is the single most common source of "it accepted my value and did
something else". `src/config.c` **clamps numeric keys into range** and
**coerces unsupported enums**, then reads back and persists the *clamped*
value — so `GET /control` shows what the encoder will really do, not what
the user typed. It does not reject.

Consequences worth stating to a user:

- `videoN.fps = 0` becomes **1** (range 1..120). `videoN.bitrate = 0`
  becomes **16** kbps (range 16..50000).
- `videoN.width/height` clamp to 64..4096, `sensor.width/height` to 0..8192.
- `image.*` knobs clamp to the `imp_isp.h` domains (mostly 0..255;
  `highlight_depress`/`backlight_compensation` 0..10; WB gains per SoC,
  **since v1.10.0**: 0..255 on T10/T20/T30, 0..4095 on
  T21/T23/T31, 0..65535 elsewhere — up to v1.9.33 0..65535 everywhere).
- `general.fs_keepalive` takes `-1`/`0`/`1` (clamped) or `auto`/`on`/`off`
  (and `true`/`false`/`yes`/`no`); any other word logs a warning and becomes
  `-1` (auto). **Since v1.12.0** the default is `1`, so a typo turns the
  keepalive **off** on every SoC except OpenIMP T23/T40/T41.
- `motion.cols`/`motion.rows` clamp so that `cols × rows ≤ MOTION_CELL_LIMIT`
  (`src/motion_caps.h`; 52 on most SDKs, **4** on the old T10/T20 3.9.0 SDK).
  The axis *being set* is clamped against the current other axis.
- `daynight.mode` with an unknown word logs
  `daynight.mode: unknown '<x>', keeping auto` and stays on `auto`.
- **since v1.9.19:** an *autodetected* `sensor.fps` is capped at
  **30** and says so (`sensor.fps: driver max_fps=<N>, auto capped to 30 (set
  sensor.fps to override)`). **since v1.9.20** the cap rises to
  the fastest enabled `videoN.fps` when that is higher. This is the one clamp
  that does **not** apply to a configured value — write `sensor.fps`
  explicitly and it is passed through. §1.10
- Rotation and codec are coerced at parse time — see §2.
- `"nan"` in a float key lands on the lower rail rather than poisoning every
  comparison downstream (`pflt_cl()`).

**The one exception where clamping is loudly called out** is transport
security. Fields flagged `F_SECVAL` (`http.https`, `rtsp.tls`) log:

> `http.https = 'strict' is not a valid value and was read as 0 - that is
> PLAINTEXT, no TLS. Valid: 0, 1 or 2`

Because `pbool()` turns any unrecognised word into `0`, a typo like `ture`,
`enabled` or `strict` silently disables TLS. Always have the user read this
key back from `GET /control`.

### 1.6 Keys that exist, persist, echo back — and do nothing

`src/config.c` warns once per session for each of these:

| Key | Log line | Reality |
| --- | --- | --- |
| `videoN.max_gop` | `videoN.max_gop is reserved and IGNORED - the keyframe interval comes from videoN.gop` | Use `videoN.gop`. |
| `motion.roi_x/y/w/h` | `motion.roi_* is deprecated and IGNORED - use the motion grid (motion.cols/rows + cells) instead` | Use the cell grid. |
| `osd.hinting` on a build without `USE_OSD_HINTING` | `osd.hinting is stored but has no effect in this build` | Rebuild with `BR2_PACKAGE_TIMPS_OSD_HINTING`, or accept the default rendering. |
| `videoN.qp` under any `rc_mode` other than `fixqp` | *(no warning)* | Only consumed as `iInitialQP` when `rc_mode = fixqp`. |
| `videoN.quality_lvl` / `change_pos` / `fluc_lvl` on a new-API SoC | `videoN.quality_lvl/change_pos/fluc_lvl: no equivalent field in this SoC's encoder API - values ignored` | Classic-SoC knobs only. `fluc_lvl` is additionally H.265-only. |
| `videoN.i_bias_lvl` where the SDK lacks `SetChnQpIPDelta` | `videoN.i_bias_lvl: this SoC's SDK has no IMP_Encoder_SetChnQpIPDelta - value ignored` | Nothing to do. |

### 1.7 daynight keys of earlier engines

`daynight.<key> is retired and IGNORED (day/night engine of 1.10.1, see
docs/ai/config-keys.md)` — one warning per key: `day_gain_pct`,
`baseline_delay_s`, `boot_settle_max_s`, `boot_stable_pct`,
`night_reconfirm_s`, `probe_max_skip_s`, `threshold_low`, `threshold_high`,
`hysteresis`, `learn`, `state_path`, `probe_jump_pct`, `probe_settle_s`,
`ref_delay_s`, `ir_min_headroom`, `boot_settle_s`, `transition_s`,
`ir_ratio_night`, `ir_ratio_day`, and **since v1.10.1** `probe_min_gap_s`,
`probe_confirm_s`, `boot_probe`, `diagnose_thresholds`. Delete the lines.

The **gain thresholds** kept their old names as aliases:
`daynight.total_gain_day_threshold` → `daynight.day_gain`,
`total_gain_night_threshold` → `night_gain`. Existing tuning still applies.

### 1.8 Sensor identity mismatches

`config_sensor_finalize()` (`src/config.c`) reads the kernel sensor registry
under `/proc/jz/sensor/` (flat, or under a `sensor0/` subdirectory — both
layouts exist) and treats the **loaded driver as authoritative** for the
sensor name and I2C address:

- `config sensor.model 'X' != loaded driver 'Y' - using 'Y' (the config value
  would crash the ISP)` — a mismatching name makes the sensor kernel module
  work from a zero attribute table (`pclk`/`line_time` = 0) and divide by
  zero, i.e. **SIGFPE in the kernel**. The override is a safety net; fix the
  config line anyway.
- `config sensor.i2c 0x.. != loaded driver 0x.. - using 0x..` — same idea.

Resolution and fps stay config-first (the registry often reports 0). When
nothing supplies them: fall back to `video0`'s values, then 1920×1080 @ 25,
model `gc2053`, I²C `0x37`. A camera reporting `sensor: gc2053 … 1920x1080
@25fps` on hardware that is not a GC2053 means `/proc/jz/sensor/` was
unreadable — the sensor `.ko` did not load.

### 1.9 Startup, exit codes and crash artefacts

Nothing supervises `timpsd` (§2.2), so *how* it died is the whole diagnosis.
All of this is `src/main.c`.

**Exit 0** — every one of these looks identical to `start-stop-daemon`:

- `-h` on the command line (prints version + usage).
- A normal shutdown. The marker is the last line, `teardown complete -
  exiting`, after `shutting down`.
- `hard_exit()`: the 4 s shutdown guillotine (**since v1.9.28**; 3 s, re-armed once, on v1.9.27) (`MS_SHUTDOWN_ALARM_S`, one deadline
  for the whole teardown including the vendor HAL stop) fired, or
  a **second** `SIGINT`/`SIGTERM` arrived while the first was being handled. It
  `_exit(0)`s wherever teardown happens to be — an unfinished recording segment
  loses its `moov`. It writes `timpsd: shutdown alarm fired - hard exit` to
  **stderr**, which the init script discards, so in `logread` the only evidence
  is the **absence of `teardown complete - exiting`** after `shutting down`.
- The video watchdog giving up (§2.2). It does `raise(SIGTERM)`, i.e. it goes
  through the ordinary teardown and returns 0 — so "the camera stopped serving
  and the daemon exited cleanly" is the expected shape, not a contradiction.

**Exit 2** (since v1.9.30): an unknown command-line argument.

**Exit 78 / 79** (**since v1.10.0**): the libimp does not fit the
build — 78 flavour mismatch (OpenIMP vs vendor), 79 a required IMP function
missing. Decided before the config is read, the lock is taken or any IMP call
is made, so nothing is left behind (no lock, no ISP state); only the
`start-stop-daemon` pidfile names a dead pid, which `S95timps stop` and
`status` already handle. §1.11

**Exit 1:**

- The singleton `flock` is held by another `timpsd`.
- `SIGINT`/`SIGTERM` during a bring-up backoff sleep — **no log line at all**
  (§1.2).
- The non-reboot branches of `startup_give_up()`: the reboot was already spent
  for this incident, the marker file cannot be written, or `reboot()` itself
  failed. Each logs its own LOGE first (§12.1).
- A HAL teardown that had to be abandoned while the operator was already
  stopping the daemon.

**Death by signal.** `SIGSEGV`, `SIGBUS`, `SIGFPE` and `SIGABRT` are caught
only to record the fault, then the default disposition is restored and the
signal is **re-raised** (so the shell/parent sees a signal death, not an exit
code; `_exit(128 + sig)` is an unreachable fallback). The handler writes to
stderr **and** to **`/run/timps.crash`**, which is the file worth asking for:

- the signal name, `si_addr` and the faulting `pc`;
- the whole of `/proc/self/maps`;
- one classification line, `fault address is in: …`, naming
  **`libimp.so`** (Ingenic video/ISP/encoder), **`libaudioProcess.so`**
  (Ingenic audio), `timpsd` itself, another mapping, or
  "not inside any mapped region (wild/corrupted pointer)".

That one line decides whether the bug is ours or the vendor's. An alternate
signal stack is installed, so a stack-overflow `SIGSEGV` is still captured;
`sigaltstack failed` in the log means it is not. On v1.9.27 only the main
thread had one, so a stack overflow in a worker thread died with no crash
record; **since v1.9.28** every thread timps starts gets its own (vendor threads
inside `libimp` still do not).

**Signals that are *not* handled:**

- **`SIGHUP` has no handler.** The default action terminates the process — no
  teardown, no log line, no crash file. `S95timps` has no `reload` for exactly
  this reason; do not suggest `kill -HUP`.
- `SIGPIPE` is ignored (a dead client must not kill the daemon).
- `SIGALRM` is used for **two different deadlines**: the 4 s shutdown
  guillotine above, and a 20 s **bring-up** teardown deadline
  (`MS_STARTUP_STOP_ALARM_S`). The second does not kill the process — it
  abandons the wedged `g_hal->stop()` via `siglongjmp` and writes
  `timpsd: HAL teardown did not return - abandoning it` to **stderr only**.
  Caveat: if the vendor call is stuck in an uninterruptible kernel ioctl,
  neither deadline can fire.

**Runtime files worth naming when asking a user to look:**

| Path | What it is |
| --- | --- |
| `/run/timps.lock` | The singleton `flock` (mode 0644). Held for the daemon's lifetime; a failed `flock` is the "another timpsd instance already holds …" refusal. If it cannot even be **opened**, timps logs `proceeding without the single-instance guard` and runs anyway. |
| `/run/timps.crash` | The fatal-signal record described above (mode 0644, truncated on each crash). |
| `/run/timps.token` | The per-boot `/control` token (`http.token_file`, mode 0640). |
| `/run/timps/audio_out` | The play FIFO (mode 0660, `USE_PLAY`) — see §6.5. |
| `/var/run/timpsd.pid` | Written by `start-stop-daemon -m`, **not** by timpsd, and never removed by it. |
| `/etc/timps-startup-reboot.flag` | The one-shot recovery-reboot marker (§1.2) — on `/etc` on purpose, so it survives the reboot. |
| `/run/timps-motion.lock` | `timps-motion`'s `flock` against overlapping motion events (package-side, not the daemon). |
| `/run/timps-irprobe.<type>` | `timps-irprobe`'s nonce stamp for its 60 s re-light watchdog, one per illuminator type (`ir940`/`ir850`/`ir`). |
| `/run/motors-active` | Set by thingino-motors; `timps-motion` returns silently while it exists. |

**Non-fatal start-up conditions**, all of which leave a running daemon:

| Condition | What happens |
| --- | --- |
| Config file missing or unreadable | `config <path> not found, using defaults`. Built-in defaults, not fatal, and the file is not created until something is persisted. |
| RTSP port in use | `cannot bind rtsp port <n>`, `rtsp_start()` returns NULL, everything else runs. |
| HTTP port in use, or TLS fail-closed | `httpd_start()` returns NULL. **`webrtc_start()` is skipped whenever `httpd` is NULL**, so a bind failure on the HTTP port silently takes WHEP down with it. |
| RTSPS cert/bind failure | Degrades to plain RTSP (not fail-closed, unlike HTTP). §4.1 |
| Sensor not found / ISP init fails | Retries forever, no reboot escalation (§1.1). |
| Audio bring-up fails | `audio input unavailable`, video continues. §6.1 |
| A second instance | `another timpsd instance already holds …` + exit 1. |
| `libimp.so` cannot be opened by name, or none of the required IMP functions resolves | `[LIBIMP]` warning `… - libimp check skipped`; the daemon starts as before (**since v1.10.0**, §1.11). |

### 1.10 `sensor.fps` — what auto gives you, and what the driver holds

**All of this section is since v1.9.19.** On v1.9.18 and earlier
the sensor rate was set and never checked, and nothing was logged at all.

Three different numbers get confused here:

| Number | Where it comes from | Where to read it |
| --- | --- | --- |
| The **requested** sensor rate | `sensor.fps`, or the driver's `max_fps` when unset | `GET /control` → `sensor.fps` |
| The rate the **driver holds** | `IMP_ISP_Tuning_GetSensorFPS()` after the set call | the log line below — **not** exposed over `/control` |
| The **stream** rate | `videoN.fps`, per encoder channel | `GET /control` → `video.<N>.fps` |

One line per bring-up, from `isp_set_sensor_fps()` in
`src/hal/hal_ingenic.c`:

> `sensor fps: requested 25, driver holds 25/1, set rc=0`

- INFO when the set call returned `0` **and** the readback matches.
- **WARN** when the return code is non-zero, or the driver holds a different
  rate (`driver holds 25/1 (25.00)` against a requested 30 means the driver
  refused). The number the driver holds is the truth; `GET /control` keeps
  echoing what was requested.
- **WARN** `readback unavailable (rc=…)` when the driver's
  `IMP_ISP_Tuning_GetSensorFPS` fails or returns a zero denominator. The set
  call may still have worked; this line says only that it could not be
  verified. (Up to the fix in v1.9.19 this was also the permanent state on
  T10, whose SDK was wrongly assumed not to declare the getter.)

Pitfalls:

- **Auto is capped.** Leaving `sensor.fps` unset on a sensor whose driver
  advertises more caps it at 30 and logs
  `sensor.fps: driver max_fps=40, auto capped to 30`. The GC2053 is the
  motivating case: it reports `max_fps = 40` on a mode its clock runs at 30.
  To ask for more, write the value explicitly. On v1.9.19 this also capped a
  stream configured above 30 (e.g. `video0.fps = 60` on a 60 fps sensor) to
  a 30 fps sensor; **since v1.9.20** the cap is the fastest
  enabled `videoN.fps` when that is higher, and the log says which registry
  key (`max_fps` or `fps`) the value came from.
- **`videoN.fps` is the stream rate only.** It is passed to the framesource,
  never to the sensor driver, so raising it does not raise capture. §13 #18
- **`sensor.fps` is restart-only** (like every `sensor.*` key): a POST persists
  it and the POST reply lists it under `deferred`. It reaches the ISP at the
  next bring-up.
- A WARN here that persists across restarts is a driver/SoC limit, not a config
  error — at `sensor.fps = 30` on a T31 GC2053 also check
  `image.anti_flicker` (the driver publishes a 25 fps line model at probe, so
  neither 50 nor 60 Hz lands on a true mains period). §3.1

---

### 1.11 libimp does not fit the build (exit 78 / 79)

**Since v1.10.0.** Every `timpsd` is built for one libimp stack:
`USE_OPENIMP=1` = OpenIMP, the open stack (thingino `BR2_PACKAGE_OPENIMP`,
branch `aperto`); `USE_OPENIMP=0` = the original Ingenic vendor libimp (every
other branch; links `-limp -lalog -lsysutils`). A mixed install used to crash
at the first IMP call that one side lacks (a NULL call: uClibc leaves a
missing strong import at 0 instead of refusing to load). Now
`src/hal/libimp_check.c` decides first, through `dlopen("libimp.so")` +
`dlsym` on that handle:

1. **Flavour:** the library is OpenIMP if it exports any of
   `OpenIMP_P0_GetState`, `OpenIMP_AVC_Create`, `OpenIMP_Tuning_Create` (all
   three are in OpenIMP's export map on every SoC; no vendor libimp has any
   `OpenIMP_*` symbol). Different from the build → exit **78**.
2. **Required functions:** 24 IMP functions every start calls
   (`LIBIMP_REQUIRED` in `src/hal/libimp_check.h`: `IMP_System_*`,
   `IMP_ISP_Open/AddSensor/EnableSensor/EnableTuning/…`,
   `IMP_FrameSource_CreateChn/SetChnAttr/EnableChn/…`,
   `IMP_Encoder_CreateGroup/CreateChn/RegisterChn/StartRecvPic/PollingStream/GetStream/ReleaseStream`).
   One missing → exit **79**.

Messages (daemon: module `LIBIMP`, level E, syslog; `--check-libs`: stderr,
prefixed `timpsd: `):

- `libimp mismatch: this timpsd is built for OpenIMP (USE_OPENIMP=1) but /usr/lib/libimp.so is the Ingenic vendor libimp - install the vendor-flavour timpsd (USE_OPENIMP=0) or the OpenIMP libimp`
- `libimp mismatch: this timpsd is built for the Ingenic vendor libimp (USE_OPENIMP=0) but /usr/lib/libimp.so is OpenIMP - install the OpenIMP-flavour timpsd (USE_OPENIMP=1) or the vendor libimp`
- `libimp lacks <name> - /usr/lib/libimp.so does not fit this timpsd`
- daemon only, last: `not starting: the libimp does not fit this build (exit <78|79>)`

The path is the one the loader actually used (`dladdr`).

**`S95timps` preflight (older images).** Until 2026-11-21 thingino's
`S95timps start` ran `timpsd --check-libs` before `start-stop-daemon`; on
78/79 it logged the lines under tag `timps`, added
`timpsd not started (exit 78): libimp does not fit this timpsd build` and did
not start the daemon. Current images start `timpsd` directly (the init
scripts after it start about 2 s sooner; the first picture does not); the
daemon then exits 78/79 with the
`LIBIMP` lines above.

**Confirm:**

```sh
timpsd --check-libs; echo $?        # 0 / 78 / 79 / 80; reads no config, takes no lock
logread | grep -E 'LIBIMP|timps: timpsd'
```

**Fix:** the image is mixed — usually a `timpsd` copied over from another
build, or a firmware built with the other stack. Flash a consistent image, or
install the `timpsd` built for the libimp on the camera. Do **not** suggest
`LD_PRELOAD` or copying `libalog.so`.

**What it cannot catch.** A dynamic-loader failure happens before `main()` —
e.g. a vendor-flavour `timpsd` on an image without `libalog.so`
(`can't load library 'libalog.so'`). Neither the daemon nor `--check-libs` can
report that themselves. On older images the init script's `daemon.warn` line
(`timpsd --check-libs exited <rc>, starting anyway: …`) showed it; on current
images nothing logs it, so run `timpsd --check-libs` by hand.
The check is also skipped, with a warning, when `libimp.so` cannot be opened
by name or none of the 24 names resolves (`… - libimp check skipped`), so a
broken lookup never stops a camera: the daemon starts, and `--check-libs`
(**since v1.10.0**) exits **80** instead of 0.

---

## 2. Video and encoder

### 2.1 On-demand encoding — the #1 false alarm

timps starts the framesource/encoder **when a client attaches** and stops it
`MS_IDLE_STOP_US` = **2 s** after the last one leaves
(`src/hal/hal_ingenic.c`). So:

- `framesource N disabled (idle)` and `video chnN idle` in the log are
  **normal**, not a fault. `framesource 0 enabled` followed 2–3 s later by
  `framesource 0 disabled (idle)` with no client is the ISP latch kick after a
  `running_mode` or flip change (day/night switch, re-assert, probe); **since
  v1.10.0** the disable comes after the 2 s debounce, before it came
  500 ms after the enable. **Since v1.13.4** T20/T21/T31 (T30 since
  v1.13.5) kick only for a flip change, not for `running_mode`.
- **Open-stack T23/T40/T41 (since v1.10.0), every SoC since v1.12.0:**
  `general.fs_keepalive` defaults to on there, so each stream logs `framesource N enabled` once at
  start and `framesource N disabled (idle)` **never** while the daemon runs;
  `video chnN idle` (the encoder) still appears. A `disabled (idle)` line on
  such a camera means the keepalive is off — check `caps.framesource` and
  `general.fs_keepalive` (`0`/`off`/`false`/`no` is off; an unknown word
  logs `is not a valid value, using -1 (auto)` and is off outside open-stack
  T23/T40/T41). See
  `docs/ai/reference.md` §11 "Camera hangs".
- `GET /control` omits a channel from the `encoder.<n>` object when it is not
  running. An *absent* channel is not the same as a broken one.
- "No video" reported from a `GET /control` snapshot alone is meaningless.
  Have the user actually open the stream, then look.

### 2.2 No video, or video that stops

| Log (`src/hal/hal_ingenic.c`) | Meaning | Action |
| --- | --- | --- |
| `chnN: PollingStream idle (rc=…, miss#N) - encoder emits no frames` | The encoder produced nothing for a full watchdog window (`MS_VIDEO_WATCHDOG_ITERS` = 10). | Occasional single misses self-heal. Repeats mean the ISP/encoder is wedged. |
| `chnN: encoder dead after N consecutive misses - forcing a framesource disable/enable cycle to recover (recovery attempt n/5)` | Automatic recovery, bounded at `MS_VIDEO_WATCHDOG_MAX_RECOVERIES` = **5**. | Watch whether it recovers. |
| `chnN: N forced-recovery cycles without a frame - exiting` | The encoder/ISP is not coming back on its own. Gave up; the **process exits**. It does so by `raise(SIGTERM)`, i.e. through the ordinary shutdown path — so it **exits 0** with `shutting down` … `teardown complete - exiting`, and the pidfile `start-stop-daemon -m` wrote is **left behind**. A stale `/var/run/timpsd.pid` after a watchdog give-up is therefore expected, and `S95timps status` will report a pid that no longer exists. | **Nothing restarts it.** See the warning below. If it recurs, this is an SDK/board problem — collect `dmesg`. |

> **There is no watchdog and no respawn for `timpsd`.** `/etc/inittab` has no
> respawn line, `S95timps` is start/stop only, and `/dev/watchdog` covers
> kernel hangs, not a dead userspace process. **If `timpsd` exits for any
> reason it stays dead until a human or a cron job notices.** A user who says
> "the camera went dark and came back only after I rebooted" has usually hit
> exactly this, not a hardware fault.
| `chnN: StartRecvPic kept failing for N attempts - exiting` | **since v1.9.28**: the encoder never *starts* (with a client attached, ~25 s of failed starts, logged as `framesource N: EnableChn failed (attempt N)` on the 1st and every 20th try). Same exit and same consequences as the line above; v1.9.27 retried such a start forever. | As above. |
| `jpeg chnN: N forced-recovery cycles without a frame - giving up on this channel` | Same watchdog on the JPEG channel, but it only disables **JPEG** (MJPEG and snapshot) until restart; video keeps running. | Restart `timpsd` to get snapshots back. |
| `chnN: GetStream failed after PollingStream OK (#n)` | Transient SDK hiccup. Logged on the 1st and every 20th in a row. | Ignore unless constant. |
| `video pipeline bring-up failed - tearing down partial state` | `ing_start()` failed; `main()`'s retry loop takes over (§1.1). | Read the LOGE immediately above it — that one names the real failure. |

Bring-up LOGEs that precede it, in pipeline order:
`IMP_ISP_Open failed` → `IMP_ISP_AddSensor failed (sensor=…)` →
`IMP_ISP_EnableSensor failed (sensor=…)` → `IMP_System_Init failed after N
tries` → `FS_CreateChn N` / `FS_SetChnAttr N failed` →
`Encoder_CreateGroup N failed` / `Encoder_CreateChn N` /
`Encoder_RegisterChn N to group M failed` → `Bind fsN->encM failed` /
`Bind fsN->osdM failed` / `Bind osdN->encM failed` →
`video chnN thread create failed`.

`IMP_System_Init busy, retry n/5 in 1s (ISP still releasing?)` is the
signature of a **previous instance's rmem not yet released** — the classic
"restarted too fast" case. It usually clears by itself.

`<phase>: N IMP call(s) failed (first: …) - the next start may fail ISP init`
is a teardown that did not fully clean up. Expect the *next* start to be
rockier; a reboot is the reliable cure.

### 2.3 Dropped frames / the stream never becomes decodable

| Log | Meaning |
| --- | --- |
| `chnN: AU exceeds max buffer (need=…, max=…, packCount=…) - dropping frame (N dropped so far)` | One access unit was bigger than the assembly buffer. The buffer is sized from the stream resolution between `MS_AU_BUF_MIN` (128 KB) and `MS_AU_BUF_MAX` (1 MB; 2 MiB + 64 KiB on T23 builds). The dropped frame is not replaced: P-frames after it decode blocky until the next scheduled IDR. Usual causes: a bitrate far too high for the fps (see below) or `rc_mode = fixqp` with a very low `qp` (T20 1080p at `qp = 1` passes 1 MiB, Lu-Fi/openimp#2414); raise `qp` / `min_qp` or lower `bitrate`. The limit is deliberate: such streams are tens of MB/s, which no client or Wi-Fi link carries. |
| `chnN: AU assembly overflow (cap=…, need=…)` / `chnN: no memory for AU packet` | Same family; the latter is genuine OOM. |
| `chnN: JPEG exceeds max buffer` / `JPEG assembly overflow` / `no memory for JPEG packet` | Same for the JPEG channel (`MS_JPEG_BUF_MIN` 96 KB … `MS_JPEG_BUF_MAX` 1 MB). |
| `jpeg chnN: empty stream (packCount=…) - dropping frame` | The SDK returned a zero-pack stream. |

**The livelock to recognise.** When the dropped AU is a *keyframe*, the
downstream heal path asks for another IDR, which is just as large, which is
dropped again — P-frames flow and no client ever gets a decodable picture.
timps warns about this at bring-up, before it can happen:

> `encoder chnN: ~<K> KB IDR at <B> kbps/<F> fps, AU buffer 1024 KB - lower
> videoN.bitrate`

Keyframes that do not fit are dropped, and clients may never get a decodable
stream. The other fix is a build with a larger `MS_AU_BUF_MAX`.

The trigger, read straight off `enc_create()`, is
`bitrate_kbps × 1000 / fps > MS_AU_BUF_MAX / 10 × 8` = **838 856**
(80 % of the 1 MB buffer). Rearranged: the warning fires when

> `videoN.bitrate` **> ~839 × `videoN.fps`** kbps

— about **21 Mbps at 25 fps**, 12.6 Mbps at 15 fps. 25000 kbps at 25 fps trips
it; 4096 kbps at 25 fps is nowhere near it. (An older edition of this file said
`fps × 6500`, which is ~8× too strict and would have you lowering a perfectly
healthy 4 Mbps stream.) Lowering the bitrate is still the right answer when it
*does* fire — a 1 MB keyframe is not a setting anyone on these boards wants.

#### Consumer-side drops: reading `queue_drops`

`queue_drops[<n>]` in `GET /control` counts **consumer-queue evictions** on
video stream `n`: a subscriber (RTSP session, fMP4 client, WebRTC session, SRT,
the recorder) fell behind and its own `fanqueue` dropped the oldest packets.
It is *not* an encoder-side counter — that is `encoder.<n>.au_drops` — and it
says nothing about which consumer was slow. **since v1.9.20** the
hub counts at the push that evicts: one count per published packet that had
to evict from a consumer's queue, audio included, for every consumer alike. On
v1.9.19 each consumer counted its own drops when it next popped a packet - so
a client wedged in `send()`, which never pops again, was **never counted**
(the classic "a viewer is stuck but `queue_drops` stays 0"), and RTSP/SRT
counted only video evictions, WebRTC only those outside its PLI window. Expect
higher numbers from v1.9.20 for the same situation; compare rates, not
absolute values across versions.

**since v1.9.19** the log says which one, at the shipped log
level, at most once per 60 s per (consumer kind, stream):

> `chn=0 rec: 12 queue overflows in the last 60s (consumer too slow)`

(on v1.9.19 the line ended `(consumer too slow, IDR re-requested)`)

The kinds are `rec`, `rtsp`, `mp4`, `webrtc`, `srt` (`HUB_DROP_*` in
`src/hub.h`), the module tag is `HUB`, and the counter behind the line is the
same `queue_drops`. The window is emitted by the producer, so an open one is
also flushed when its stream loses its last subscriber — otherwise an
on-demand stream that idle-stops would hold the line back until the next
viewer attached. Before v1.9.19 each consumer WARNed once per session on its
*first keyframe* drop and logged everything else at DEBUG, so a camera dropping
steadily showed a silent log and only a moving counter — the usual reason a
user reports "the number goes up and nothing is in the log".

What `queue_drops` means, unchanged in v1.9.19:

- **A rising number is a consumer/link problem, not an encoder problem.** Find
  the kind in the summary line, then the client: a weak WiFi viewer, an NVR
  pulling more than the link carries, an NFS `record.dir` that stalled.
- **It never resets** except on restart (`g_qdrops[]` in `src/hub.c` is only
  ever incremented), so compare two reads a minute apart rather than reacting
  to an absolute value.
- **Recovery requests are never lost.** **since v1.9.20** RTSP,
  SRT and WebRTC hand every video eviction to the hub instead of dropping
  requests inside their own 1 s window; on v1.9.19 a P-frame lost within a
  second of the previous request stayed unhealed until the next natural
  keyframe (2–3 s at `gop=50`).
- **since v1.15.1** the recovery interval backs off while overflows repeat:
  each recovery IDR issued within 5 s + the interval of the previous one
  doubles it, 1 s -> 2 -> 4 -> 8 s (`HUB_IDR_RECOVERY_MAX_US`); a quiet 5 s +
  interval resets it to 1 s. With the default `gop=50` the natural keyframe
  (2-3 s) then comes first. The state is per stream, so one viewer on a weak
  link also delays the forced keyframe for the others, WebRTC PLIs included,
  by up to one GOP. An RTSP client that lost frames skips the rest of that GOP
  instead of sending P-frames it cannot decode (Lu-Fi/openimp#1611).
- **There is no config key for any of this.** The recovery interval
  (`HUB_IDR_RECOVERY_MIN_US`, 1 s, backing off to 8 s) and the summary interval
  (`HUB_DROP_REPORT_US`, 60 s) are compile-time constants in `src/hub.h`, and
  deliberately so. `http.adaptive_drop` is the only related runtime knob, and
  it governs the fMP4 path only.

### 2.4 Bitrate is much higher than configured

Three separate mechanisms, all real:

1. **`rc_mode` semantics.** `cbr` is the only mode that treats
   `videoN.bitrate` as a ceiling to hold. `vbr`, `smart`, `capped_vbr`,
   `capped_quality` treat it as a target/cap with quality-driven excursions,
   and `fixqp` ignores it entirely (the rate is whatever the fixed QP
   produces). A user who sets `rc_mode = fixqp` and then complains the
   bitrate ignores their setting has found the documented behaviour.
2. **Per-SoC mode fallbacks**, logged at bring-up:
   `rc_mode capped_vbr/capped_quality has no classic-SoC equivalent -> using
   vbr` and `rc_mode smart has no new-API equivalent -> using
   capped_quality`. The mode actually in force is the one in
   `GET /control?stats=1`.
3. **IDR storms.** Every consumer whose queue overflows asks the shared
   encoder for a fresh keyframe, and that keyframe goes to **all** clients.
   One slow viewer therefore raises the bitrate for everyone. Look at
   `queue_drops` in `GET /control` and at
   `… send queue overflowed, dropping frames (client/network too slow)`.
   **since v1.9.19:** recovery IDRs are rate-limited **per video
   stream** (`hub_request_idr_recovery()`, 1 s) instead of per consumer, so
   *N* slow consumers can no longer cost *N* IDRs/s on the one shared encoder.
   A request that loses the race is coalesced, not dropped — it is issued by
   the next published frame once the interval has passed, so a frozen consumer
   always gets its keyframe. A keyframe published before that interval elapses
   **cancels** the coalesced request (it is what the consumers were waiting
   for), so a single drop burst costs one forced IDR, not two. Requests a
   client needs to **start** decoding
   (subscribe, RTSP `DESCRIBE`/`PLAY`, a fresh fMP4 `GET`, the WebRTC answer)
   still go out immediately — **since v1.9.28** unless the stream had a forced IDR
   less than 500 ms ago, in which case they are coalesced the same way; and
   `DESCRIBE` and the fMP4 player page only ask while the stream is cold (that
   request does not arm the 500 ms limit, so the client's own start IDR right
   after is not delayed). **Since v1.13.2** the IDR the HAL itself forces
   when an encoder starts (also on watchdog and AutoZoom restarts) counts as
   such a forced IDR, so the cold-stream request is skipped then, and a fresh
   fMP4 `GET` skips its start IDR when a keyframe already reached its queue
   (Lu-Fi/openimp#874: the first fMP4 client got I,I,I). So a
   client reconnecting in a loop, or a monitor hammering `DESCRIBE`, can no
   longer turn every frame into a keyframe. A single slow consumer healed
   exactly as fast as on v1.9.18 up to v1.15.0; **since v1.15.1** the interval
   backs off up to 8 s while overflows repeat (§2.3).

Also: `videoN.min_qp (a) > max_qp (b) - programming b..a` — timps swaps them
rather than refusing. And `Encoder_SetChnQpBounds N (a..b) failed - using SDK
default range` means the SoC refused the bounds outright.

### 2.5 Live changes that "don't take"

`hal_ingenic.c` applies rate control live where the SDK allows it and
otherwise defers to restart, logging which happened:

- `control <key> applied to the running encoder (takes effect at the next
  IDR/GOP)` — applied, but you will not see it until the next keyframe.
- `SetChnAttrRcMode chnN failed - value applies on restart`,
  `SetChnBitRate chnN failed …`, `SetChnQpBounds chnN failed …`,
  `SetChnQpIPDelta chnN failed …`, `SetChnAttrRcMode chnN (fixqp qp) failed …`
  — the live path was refused; the value is persisted and applies on restart.
- `live rc change on an H265 stream: the classic SDK's SetChnAttrRcMode is
  H264-only - applies on restart` — **H.265 rate control is restart-only on
  classic SoCs.** Expected, not a bug.
- `<key> persisted, applies on restart` — the generic deferred case, and what
  puts a key in the POST reply's `deferred_keys`.

Resolution, codec, GOP, profile, rotation, buffers and every `sensor.*` key
are restart-required. Restart: `/etc/init.d/S95timps restart`.

### 2.6 Rotation

Rotation is always built since v1.12.1 (up to v1.12.0 it was the
build option `USE_ROTATE`, off by default). On an SoC without an apply path
no `ROT_HAS_*` macro is defined (`src/rotate_caps.h`) and `config.c`'s
`prot()` coerces every non-zero `videoN.rotation` to 0, logging
`rotation <d> unsupported on this SoC -> 0`.

Capability matrix (`src/rotate_caps.h`):

| SoC | 90 / 270 | 180 |
| --- | --- | --- |
| T40, T41 | `ROT_HAS_HW_I2D` — true hardware I2D rotate | **Yes**, genuine per-channel |
| T31 | `ROT_HAS_FS_ROTATE` — libimp FrameSource rotate | No |
| T10, T20, T21, T23, T30 | OpenIMP builds only (`ROT_HAS_FS_ROTATE`; T10/T20/T21 **since v1.10.0**, T23/T30 **since v1.12.0**), and only with an OpenIMP that rotates on that SoC (T1x first in `6b7f5ae`; T23/T30 OpenIMP `next` `17082ed3`+); otherwise the stream starts unrotated. T10/T20/T21: sub streams only, 16-aligned, at most 704x576, whatever the libimp reports. T23/T30: the limits from `OpenIMP_FS_RotateLimits` (currently 1280x720, align 16, every channel); without them as T10/T20/T21. Vendor libimp: **No** — coerced to 0 | No |
| C100 | **No** — coerced to 0 | No |

This matrix is the v1.12.0 state. On a camera `caps.rotation` and
`video.<N>.rotation_state` in `GET /control` are the live answer; see also
[`docs/wiki/Platform-SDK-Support.md`](../wiki/Platform-SDK-Support.md) and,
for OpenIMP, <https://lu-fi.github.io/openimp/feature-matrix.html>.

On every SoC except T40/T41, `rotation = 180` logs
`rotation 180 unsupported on this SoC -> 0 (use image.hflip+image.vflip)`.
That is the correct advice: there, 180 was only ever a *global* ISP
Hflip+Vflip falsely modelled as per-stream. `image.hflip = 1` +
`image.vflip = 1` does exactly the same thing, on every channel, everywhere.

**Legacy values:** `rotation = 1` and `2` are accepted as the raw libimp
`rotTo90` enum (1 → 90, 2 → 270), so a `prudynt.cfg`-style `rotation=1`
lands on the same physical direction it did there.

**Direction is not uniform.** On T40/T41, 90 = clockwise; on T31 and
T10/T20/T21/T23/T30, 90 = counter-clockwise (kept numerically aligned with
prudynt-t/raptor). **T23 changed in v1.12.0**: the removed software rotate
turned 90 clockwise, the OpenIMP FrameSource rotate turns it
counter-clockwise. A T23 whose picture is upside down after the upgrade
needs `90` and `270` swapped.

**T31 FrameSource rotate rejections** — the stream comes up **unrotated**
and says so:

- `videoN: refusing FS-rotate WxH not 64-aligned - stream will run
  UNROTATED` (`FS_ROT_ENV_T31` in `src/hal/fs_rot_env.h`: 64-aligned)
- `videoN: refusing FS-rotate WxH@F exceeds FS-rotate cap (<=1280x704,
  <=15fps; past it libimp software-rotates and the oversized geometry fails
  Encoder bring-up) - stream will run UNROTATED` (at most 1280×704 pixels,
  15 fps)
- `videoN: FS-rotate enable (SetChnRotate) failed - disabling rotation for
  this stream, bringing it up UNROTATED`
- `FS_SetI2dAttr N failed (rotation may stay inactive)`

**T10/T20/T21 FrameSource rotate rejections** (OpenIMP builds, **since
v1.10.0**) — the stream comes up **unrotated** and says so. **Since v1.12.0**
timps keeps T10/T20/T21 in this envelope even when the libimp reports more
(OpenIMP before `2c9cd7b5` reported 4096x4096, align 2), so the cap text
stays `<=704x576 pixels, ...`:

- `videoN: FS-rotate refused on the main stream (sub streams only) -
  UNROTATED` — `video0` is never rotated here; rotate a sub stream, e.g.
  `video1` at 640x368.
- `videoN: refusing FS-rotate WxH not 16-aligned - stream will run UNROTATED`
  — e.g. the default 640x360; use 640x368.
- `videoN: refusing FS-rotate WxH@F exceeds FS-rotate cap (<=704x576 pixels,
  OpenIMP software rotate is sub-stream only) - stream will run UNROTATED`
- `videoN: SetChnRotate is an OpenIMP stub - UNROTATED (needs an OpenIMP
  that rotates on this SoC)` — an OpenIMP stub such as `9cab219`, the
  OpenIMP of the old thingino `ciao` pin; upgrade to one that rotates (T1x
  first in `6b7f5ae`). Without `OpenIMP_Cap_FsRotate` timps calls
  `SetChnRotate` with a 0x0 picture first; a rotating OpenIMP refuses that,
  this stub reports success for anything. (Up to v1.11.1 these three lines
  ended in `(needs OpenIMP 6b7f5ae+)`.)
- `videoN: SetChnRotate refused WxH - UNROTATED` — the OpenIMP refused this
  geometry; one without T1x rotation refuses every 90/270: OpenIMP
  `6857610`, `0c02f45`, `636b6ac`.
- `videoN: libimp has no IMP_FrameSource_SetChnRotate - UNROTATED (needs
  an OpenIMP that rotates on this SoC)` — the vendor libimp or an old
  OpenIMP.
- On stderr, from OpenIMP itself (not a timps line):
  `[FS] SetChnRotate chN: unsupported rotTo90=M 0x0` once per rotated stream
  start — the 0x0 check above, expected with a rotating OpenIMP.

**T23 and T30** (OpenIMP builds, **since v1.12.0**) use the same
FrameSource rotate and print the same lines. An OpenIMP exporting
`OpenIMP_FS_RotateLimits` sets the envelope per channel (current OpenIMP:
T23 and T30 1280x720, align 16, the same for every channel, no fps cap; an
alignment that is not a power of two is rounded up to the next one; the cap
text then reads `the limits this OpenIMP reports`, and a channel it reports
no limits for reads `this OpenIMP does not rotate this channel`); without it
the T10/T20/T21 envelope applies. With `OpenIMP_Cap_FsRotate` the 0x0 check
is skipped. Up to v1.11.1 T23 had a timps-own software rotate; its log
lines (`SW rotate at ...`, `refusing SW rotate ...`, `sw-rot ...`) no longer
exist.

**Rotation is restart-required** and the advertised dimensions swap
(`eff_width`/`eff_height` in `GET /control`). **Since v1.11.0**
`video.<N>.rotate_path` says how the running stream is rotated: `off`,
`band` (vendor libimp 90/270: OSD/privacy only in the top `eff_width` rows),
`hw` (whole frame). `sw` (the removed T23 software rotate) only from timps
≤ 1.11.1.

### 2.7 OSD and privacy masks

Hard limits (`src/config.h`): **`MS_MAX_VSTREAM` = 2** video streams,
**`MS_MAX_OSD` = 8** overlay items per stream, **`MS_MAX_PRIVACY` = 4**
privacy regions, `MS_MAX_STR` = 64 bytes per string field.

| Log (`src/hal/imp_osd.c`) | Meaning / fix |
| --- | --- |
| `osd stream N item M: rendered WxH exceeds usable WxH - skipped (reduce font_size/text length)` | The rendered text does not fit. Shorten it or lower `osd<S>.<N>.font_size`. **since v1.9.28** logged at most once per 60 s per item, and that text is not rendered again until it or the item's style changes (v1.9.27 re-rasterized and re-warned every tick). |
| `logo <path> (WxH) exceeds usable WxH - skipped` | Logo bigger than the frame. |
| `logo <path> not loaded` | File missing/unreadable/not a supported bitmap — **since v1.9.28** or not a regular file: a FIFO or device path for a logo, font or the vars file is refused instead of blocking the OSD thread (or, for `font_path`, startup) forever. |
| `stream N rotated D: OSD/privacy limited to the top P px of WxH` | **Vendor-libimp 90/270 streams (T31; timps applies the same clamp on vendor T40/T41): OSD/privacy only work in a top band** (`video.<N>.rotate_path` = `band` since v1.11.0); lower overlays are clamped up. This is a libimp `picHeight` range-check, not something timps can widen. Use a square stream, an unrotated stream for the overlay, or OpenIMP (whole frame). |
| `osd stream N item M: CreateRgn failed (region pool exhausted?)` / `osd stream N privacy M: CreateRgn failed` | The SDK's region pool ran out. Reduce the number of overlays/masks. |
| `IMP_OSD_SetPoolSize(N KB) failed - OSD overlays may not composite` | The OSD memory pool could not be sized at ISP init. |
| `IMP_OSD_RegisterRgn(rgnN,grpM) failed - this overlay will stay invisible` | The region exists but is not attached. |
| `IMP_OSD_SetGrpRgnAttr(rgnN,grpM) failed - overlay may render with wrong alpha or not at all` | Usually a transparency/alpha problem. |
| `osd updater thread create failed - overlays will not update` | Static OSD only from here on. |
| `osd item N: no region on stream M (disabled at startup) - enable persisted, applies on restart` | An OSD **item** disabled at boot has no region, so enabling it live cannot work. Restart. |
| `privacy N: no region on stream M (OSD+privacy off at startup) - persisted, applies on restart` | **Not** the same rule — see below. |
| `stream 0: direct mode, overlays and privacy masks drawn by the ISP OSD` | **Since v1.13.1** on T23, **since v1.13.5** on T32/T33 (up to v1.13.4 the line read `stream 0: T23 direct mode, ...`). With `direct_mode=1`, stream 0 uses the ISP OSD instead of `IMP_OSD` (§12.9). Masks are opaque there (the alpha byte of `color` is ignored). On T23 up to v1.13.0 and on T32/T33 up to v1.13.4, stream 0 shows no overlays and no masks in direct mode: upgrade. |

**The two are different, and conflating them sends users on a needless
restart.** `imp_osd_setup()` creates a region for each OSD item **only if that
item was enabled at boot**, but it **pre-creates all four privacy regions**
(hidden when disabled) as soon as the stream has an OSD group at all. So:

- **OSD items:** you genuinely cannot turn one on at runtime if it was off when
  `timpsd` started. The POST succeeds and persists; the picture changes at the
  next restart.
- **Privacy masks:** they *can* be toggled, moved and resized live. The warning
  fires only when the stream has **no OSD group in the first place** — i.e.
  `osd.enabled = 0` **and** no privacy region was enabled at boot — or when
  `CreateRgn` failed. `caps.privacy.available` reports `0` in exactly that
  case. The fix is to enable one privacy region (or OSD) in the file and
  restart **once**; after that every mask is live.

**Key spelling:** the canonical config key is `osd<S>.<N>.<field>`, dots
throughout — `osd0.0.enabled`, `osd1.3.font_size` (`osd_key()` in
`src/config.c`). There is no `osd0_0` form. Over `POST /control` the nesting is
`{"osd0":{"0":{"enabled":1}}}`; `{"osd":{"0":{…}}}` is the legacy shared form
that writes the item onto **every** stream.

**"How much CPU does the OSD cost, and can I lower it?"** Measured on a T31
(cam-01, single core, 2026-09-25, `nice 19` spinner A/B, 3 interleaved
rounds, 4 items per stream: date/time, `{hostname}`, `{uptime}`, logo):
- **In total ~8-9 points of the core.** In one run it was 36.8 % vs 28.8 %
  with `osd.enabled = 0`, in another 23.6 % vs 14.4 %.
- **`osd.enabled = 1` with every item disabled costs nothing** (+0.2).
- **The same items with fixed text still cost +6.6.** The per-second
  re-render of a changing time/uptime adds only about +2.6.
- **`osd.supersample = 1` and `osd.hinting = 0` make no measurable
  difference.**

So nearly all of it is the per-frame overlay of every shown region, not the
TTF rasterizer. A glyph cache would save 2 points at most, and the overlay
cost is SDK/SoC dependent. To save CPU on a weak camera (T20), drop items
that change every second (`{uptime}`, seconds in the time format) or disable
the OSD items on the substream. Lowering the render quality doesn't help.

---

### 2.8 ROI regions or crop/zoom have no effect

**Since v1.10.0.** Check `GET /control` first:

| What you see | Meaning |
| --- | --- |
| `caps.roi.tier` / `caps.fcrop.tier` = `experimental` | The SDK call returns 0, the effect is unverified on this SoC (vendor T10/T20/T21 ROI; vendor T31 FrontCrop, and T23/T31 OpenIMP FrontCrop on a driver without `fcrop_upscale_pct`). Nothing to fix in the config. |
| `unsupported` | Not offered on this SoC/libimp (or the libimp lacks the weak symbol; OpenIMP T23 ROI since v1.10.1: a libimp without `OpenIMP_Cap_T23HelixRoi`, i.e. older than OpenIMP v2026.10.11-rc1). A POST answers `"unsupported"`; a file value logs `roiS.N enabled but ignored: …` / `image.fcrop_enable=1 ignored: …` once at start. |
| `caps.roi.streams[S]` = `h265` / `rotated` | ROI needs an unrotated H.264 stream; log `roiS: stream is … - regions ignored`. T31 with OpenIMP 2026-12-28 or later also takes H.265: there `h265` until the stream has been opened once, after that an older libimp. |
| `caps.fcrop.state` = `rejected` | timps refused the window (below 64×64, or no sensor size; log `image.fcrop …: needs at least 64x64 inside the WxH sensor`), or SetFrontCrop returned `-EINVAL` (no stream can show it; T23: window below the stream-0 size), logged once as `SetFrontCrop … refused (rc=…)`, not retried. |
| `caps.fcrop.state` = `failed` | SetFrontCrop failed with another error. Log `SetFrontCrop … refused (rc=…)`. |
| T20: crop shows on the substream only | Expected: on T20 only downscaled channels show the FrontCrop window. |
| T23/T31 OpenIMP: a window smaller than the stream is `rejected` | The driver's `fcrop_upscale_pct` is 0 (no upscaling). **Since v1.11.0** set `image.fcrop_upscale_pct` (live, at most `caps.fcrop.upscale_max` = 100); log `image.fcrop_upscale_pct: A -> B`. Never higher: T31 at 150 hard-hangs. |
| `image.fcrop_upscale_pct` answers `"unsupported"` (104) | `caps.fcrop.upscale_max` = -1: not T23/T31 OpenIMP, or the driver has no `fcrop_upscale_pct` parameter. A file value logs `image.fcrop_upscale_pct=N ignored: …` at start. |
| T23: crop not applied after a POST | Expected when `caps.fcrop.live` = 0: the driver lacks `fcrop_upscale_pct` (open-tx-isp older than 164225e5/25b1d8c7), so T23 FrontCrop is start-only; the POST persists, `/etc/init.d/S95timps restart` applies it. Needs open-tx-isp 3cf9bdac or newer (older drivers hung on a crop change). Vendor T23: `unsupported`. |

ROI rectangles are logged at INFO as the macroblock corners actually sent
(`roiS.N: applied as x0,y0-x1,y1`). A crop leaves privacy masks, OSD and ROI at
their stream-frame position — re-check privacy masks after zooming.

## 3. Image / ISP / day-night

### 3.1 Flicker and banding under artificial light

**Symptom:** horizontal bands under LED or fluorescent light, usually rolling
slowly up or down the picture; outdoors or in daylight the picture is clean.

`image.anti_flicker` means **0 = off, 1 = 50 Hz, 2 = 60 Hz**
(`src/hal/hal_ingenic.c`). It must match the mains frequency: lamps flicker
at twice that (100 or 120 Hz), and anti-flicker makes the AE use exposure
times that are whole half-periods (10 ms at 50 Hz, 8.33 ms at 60 Hz), so
every row collects the same light. With the wrong value the AE steps in the
wrong unit and the bands appear. 50 Hz: Europe, most of Asia and Africa,
Australia. 60 Hz: most of the Americas, South Korea, Taiwan, the
Philippines, Saudi Arabia, western Japan.

**Default:** `1` (50 Hz) **since v1.10.0**; up to v1.9.33 it was `2`
(60 Hz), and thingino's shipped `/etc/timps.conf` carried an explicit `2`. So:

* A 50 Hz camera that was set up before the change most likely still has
  `2` in its file (an upgrade keeps a saved `/etc/timps.conf`) and shows
  bands. Fix: `1`.
* A 60 Hz camera that was flashed fresh or reset after the change gets `1`
  and shows bands. Fix: `2`.

Live, no restart, and persisted:
`POST /control {"image":{"anti_flicker":1}}` (or `2`).

**Confirm on the camera.** `GET /control` → `image.anti_flicker` is the
configured value. What the ISP actually uses is in `/proc/jz/isp/isp-m0`
(T20: `/proc/jz/isp/isp_info`, which prints `ISP Antiflicker : 50` or `60`,
`0` = off). A T31 dump has (other SoCs and SDKs may format it differently):

```
ISP OUTPUT FPS : 25 / 1
SENSOR Integration Time : 104 lines
SENSOR Max Integration Time : 1410 lines
Antiflicker : 2
Antiflicker nodes: 4: step : 295. 591. 886. 1182.
```

Integration time is in sensor lines. One line lasts about
`1000 / (fps x max integration time)` ms (here 1000 / (25 x 1410) =
0.0284 ms), so the first node is 295 x 0.0284 = 8.4 ms: a 60 Hz setting.
At 50 Hz it would be about 352 lines (10 ms). Under artificial light with
the right setting, `SENSOR Integration Time` sits on one of the nodes, i.e.
on a multiple of 10 ms (50 Hz) or 8.33 ms (60 Hz). A value below the first
node (as above) means the scene is so bright that the AE left the nodes;
there anti-flicker cannot help (see the wiki's "Picking
`image.anti_flicker`").

**Interplay with `sensor.fps`.** The frame rate decides how the bands move,
not whether they appear: they roll at the beat between the light and the
frame rate, e.g. 5 Hz at 15 fps on 50 Hz mains (7 x 15 - 100), and stand
still when the frame rate divides the flicker rate (25 fps at 50 Hz, 30 fps
at 60 Hz). Standing bands are still wrong. The correct setting removes them
at any rate: a T23 sc2336p on 50 Hz mains went from 1.15 % RMS row ripple at
`2` (15 fps) to 0.09 % at `1`, at 15 fps and likewise at 25 fps.
Exception: a driver whose line model does not match `sensor.fps` puts the
nodes in the wrong place (the GC2053 on T31 at `sensor.fps = 30`, §1.10);
use `sensor.fps = 25` there.

If banding persists at the correct setting with the integration time on a
node, the light source itself is PWM-dimmed at a frequency the AE cannot lock
to — no config fixes that.

### 3.2 Purple / pink / magenta / IR-tinted picture

Three distinct causes; separate them before advising.

**(a) `image.running_mode` forced while the board optics disagree.** In
timps's model (see `docs/wiki/Day-Night.md`) `image.running_mode` is *only*
the ISP colour pipeline (0 = day/colour, 1 = night/mono). The IR-cut filter
and the illuminator are moved by the **board hook**, `daynight.switch_cmd`.
If something sets `running_mode` directly — a script, a WebUI slider, a
POST — without running the hook, the ISP renders the day pipeline while the
IR-cut filter is still out and the IR LEDs are on. The result is the classic
purple/magenta cast. **Do not advise "just set `image.running_mode = 0` to
get colour back".** Let the day/night machine do it, or drive
`daynight.switch_cmd` too.

Related warning: `running_mode=<d> never followed the switch to <mode>` — the board hook chain (`switch_cmd` → `color`
→ `POST /control`) is incomplete, or someone overrode the mode by hand.
**Since v1.13.0:** timps no longer re-POSTs that stale `running_mode`
(before, the re-assert drove the ISP against its own switch).

**(b) Wrong Bayer/flip handling at ISP probe time.** On T21 (and relatives)
the ISP samples the sensor's mbus code at probe, not at `sensor_init`, so a
flip-compensated code has to be set in `sensor_probe()`. A camera that is
mirrored *and* mis-coloured is a sensor-driver problem, not a timps config
problem. `/proc/jz/isp/isp-m0` shows the cached pattern. **(unverified in
this repo — it is a kernel/sensor-driver issue outside `src/`.)**

**(c) timps restarted with `daynight.enabled = 0` after a night.** With the
automaton off timps never runs `daynight.switch_cmd`: the IR-cut filter stays
where it was, while the ISP starts in `image.running_mode` (day by default).
A camera boot is safe (`/etc/init.d/S06ircut` puts the filter in at boot), but
a streamer restart without a reboot after the camera was in night (also a
kernel-module swap on a test camera) leaves the filter out under a day
pipeline. Fix: `ircut on` (or `daynight day`), or reboot; with
`daynight.enabled = 1` timps drives the filter itself at start
(`switching to day (start)`, before the boot check; until v1.14.0 only at
the boot check, 14-24 s in, so a restart at night showed the IR scene in
colour until then, openimp#1354). Seen on a T10 in a light box, 2026-11-16.

### 3.3 Day/night never switches, or flaps

First: `daynight.enabled` must be **1**, and `GET /control`'s `daynight`
object tells you what the machine believes: `exposure` (the index it decides
on), `night_baseline` (the illuminator-lit level at the last look, or the
darker level it followed after 60 s 10 % above it),
`day_trigger` (the bar a look must read below to ask for a check).

How it decides (**since v1.10.1**, `config-keys.md` §14): day→night on the
day pipeline above `night_gain` or the AE at its limit for `day_confirm_s`
(6 s when very dark); at night a **look** (illuminator off 8 s, silent) every
45 min or when the lit level falls `jump_pct` below the last look; a
**check** (day pipeline, one click) when the look reads below the bar; a
check anyway after `heartbeat_max_s` (18 h) without a day reading.
**Since v1.12.0** a look that cannot find day (lit × 0.9 at or above the bar)
is skipped, and a creeping light (no 10 s step of more than 15 %) is judged
with the jump bar and a failed check's `k`; near the bar it looks without a
`jump_pct` step (`look (near)`).

The decision inputs come from an ISP dump file, `daynight.isp_path`. If it
is unreadable but a known alternative works (T20: `isp_info`) you get the
INFO line `<path> is not readable, using <other> instead` — harmless. Worse is
`no exposure reading from <path> - detection idle` — **detection does nothing
at all**. **Since v1.11.0** vendor T21 never reads it (the vendor driver
corrupts the kernel heap on that proc read): INFO `<path> is not read on the
vendor T21 driver …: exposure from IMP only`, expected. A detection thread
that stops ticking (e.g. after a kernel oops in a proc read) logs one ERROR,
`detection thread silent for N s - day/night does not switch`; only a restart
brings it back.

| Symptom | Cause | Fix |
| --- | --- | --- |
| Night all evening in a lit room, `check (…): night, exposure N` in the log | The day pipeline reads above `day_gain`: a dim room. | Raise `daynight.day_gain` above N (well below `night_gain`). |
| Night although a lamp is on, no look in the log | The lamp did not move the illuminator-lit level by `jump_pct` nor (**since v1.11.0**) its colour by `color_pct` (`color_dev_pct` in `GET /control`), or colour looks are spaced out (5, 10, 20 … min after earlier ones), or `color_trigger` is `"unavailable"` on this SoC; the next timer look comes within 45 min. | Wait, lower `jump_pct` or `color_pct`, or POST `{"daynight":{"probe":1}}`. |
| `look (…): … -> check` then `check (…): night` every evening | Other cameras' infrared lights the scene without the illuminator; the day pipeline stays dark. One pair per light change, then the bar holds. | Expected; nothing to fix. |
| Day in a dark room | `night_gain` above what the AE reaches and the AE not at a reported limit. | Lower `night_gain` below the exposure the camera shows in the dark. |
| Two clicks at every start in the dark | Every boot checks. | Expected. |
| Several `check (…): night` (click pairs) every morning at dawn | Daylight creeps in: each look reads below a bar the day pipeline does not yet meet. **Since v1.12.0** a creep is judged with the failed check's `k` for 1 h, a railed check no longer sets that `k`, and a check under 1.5 × `day_gain` waits 10 s for the AE (fleet what-if: failed morning checks 178 → 94 over 121 mornings). | Update to v1.12.0. If the checks still read just above `day_gain`, raise `day_gain`. |
| Many `look (…) skipped: lit L, bar B` lines at dawn (**since v1.12.0**) | The lit level sits at or above the bar, so the dark reading could not beat it; the look is skipped, the illuminator stays on and the timer starts over. About half of the morning looks in the fleet. | Expected. Timer and requested looks still run; `{"daynight":{"probe":1}}` forces one. |
| Day comes later at dawn than with v1.11.x | Fewer failed checks cost minutes: on average 5 min later in the fleet what-if. A creep near the bar looks by itself (`look (near)`). | Expected. Raise `day_gain` only if the day picture is already good while the checks read just above it. |
| A lamp switched on right after a failed check: no look, camera stays in night | Before v1.12.0 the lamp-lit level could become the night reference, so the lamp was no jump. **Since v1.12.0** a level `jump_pct` brighter than the one before the check is not adopted; the lamp jumps and looks. | Update to v1.12.0, or POST `{"daynight":{"probe":1}}`. |

| Log line (`src/daynight.c`) | Level | Meaning |
| --- | --- | --- |
| `look (<why>): lit L dark D bar B k K -> check\|night\|locked (N s)` | D | A look: `why` = `timer`, `jump`, `requested`, `idle`, **since v1.11.0** `color`, **since v1.12.0** `near` (a creep close to the bar). **Since v1.11.0** `locked (N s)`: the look predicts day but a lockout after failed checks holds the check back N s more (before: `-> check` with no check). |
| `look (<why>) skipped: lit L, bar B` | D | **Since v1.12.0.** L × 0.9 is at or above the bar, so the look could only find night: the illuminator stays on, L becomes the reference and the timer starts over. Never for `timer`/`requested`, nor for a look that only learns the bar. |
| `colour moved N %` / `colour back to the scene before the look` | D | **Since v1.11.0.** The `color_pct` trigger fired / the colour returned after a colour look that found night (new reference, no look). |
| `colour statistics: N us per read` | I | **Since v1.11.0.** Logged once (third read): the AWB statistics work on this camera. |
| `check (<why>): day, exposure E < G` / `check (<why>): night, exposure E` | I | The day pipeline's verdict. `why` adds `boot`, `guarantee`. |
| `check (<why>): dark D gave day before - the light changed, no bar learnt` | D | **Unreleased.** The check found night at a dark reading that gave day within the hour: the light went off during the check. No bar is learnt from it (once per day check); before, the next look under the same lamp stayed night (Lu-Fi/openimp#2622). |
| `look (<why>): dark D, the bar came from N - learnt again` | D | **Unreleased.** D is over 4 × the dark reading that set the bar, either after a check without a look (that look saw a lamp lit in between) or with a railed check (the lamp went off during the check). The bar is learnt from D. |
| `switching to day\|night (<why>): <cmd> …` | I | The board drive; the tail is machine-readable. |
| `daynight.day_gain A is above night_gain B - swapped` | W | `day_gain` must be the lower number. |
| `ISP did not follow the switch to <mode> - one cycle` | W | The ISP latched; one real edge through the other mode. A restart cures a permanent latch. |
| `ISP is in <mode> while auto day/night stands on <mode> - switching back (daynight.enabled = 0 to switch by hand)` | W | **Since v1.13.0.** Something outside timps (a hand-run `daynight day`/`night`) switched the ISP while auto runs; after 10 s timps switches back. If the ISP falls back again, each re-switch waits twice as long (up to 16 min) until the ISP has agreed for 60 s. Switch by hand only with `daynight.enabled = 0`. |
| `no exposure reading from <path> - detection idle` | W | Check `daynight.isp_path`. |
| `boot: no exposure reading - asserting <mode> (image.running_mode in the file)` | W | No measurement at boot; the mode in `/etc/timps.conf` is asserted once. While auto runs, that file value is the last mode set outside auto, not the last switch (**since v1.13.0** wording; before: `asserting the persisted <mode>`). |
| `'<cmd> <arg>' failed (rc=…) - is the script installed?` | W | `daynight.switch_cmd` missing. **Without it the IR-cut filter never moves.** |
| `'<cmd> on\|off' failed (rc=…)` | W | `daynight.irprobe_cmd` missing/failing; two in a row turn looks off for the session (the camera then checks like one without a switchable LED). |
| `illuminator could not be switched back on after a look …` | W | The hook failed twice; the LED may stay off until the next switch. |
| `'<cmd> <arg>' (pid N) did not finish in time - killing it …` / `… survived SIGKILL …` | W/E | The hook is slow or wedged in the kernel. |
| `daynight: fork failed: …` / `irprobe: fork failed: …` | W | Out of memory. §5.5 |
| `cannot start detection thread` | W | Day/night is off for this run. |

### 3.4 The ISP disagrees with the decided mode

`ISP did not follow the switch to <mode> - one cycle` — after the board hook
the ISP still shows the other mode: timps drives one real transition through
the other mode, the only thing a latched ISP acts on. It does not adopt a mode
someone set by hand (`color on`, a POST of `image.running_mode`); `isp_desync`
in the status reports the mismatch until the engine's next switch.
`SetISPRunningMode(<mode>) failed (rc=…)` from `HAL_ING` means the SDK
refused the mode change outright — seen on some T41/GC5603 bring-ups.

### 3.5 Schedule mode

- `mode=schedule needs daynight.time_night_start/time_day_start or
  daynight.sun_latitude/sun_longitude` — and the clock must be set: **a
  camera without NTP has no usable clock**, so schedule mode cannot work
  before time sync.
- `mode=schedule: no usable calendar or clock unset - forcing nothing` —
  same, seen at run time.
- **since v1.9.28** `daynight.time_night_start/time_day_start ("<a>"/"<b>") is not a
  usable window (both must be HH:MM and differ) - ignored[, the sun calendar
  is used instead]` — only one edge set, a malformed value, or both edges
  equal. v1.9.27 treated such a window as configured and then could not
  answer it.
- A sunrise/sunset offset that pushes an edge past solar midnight (a large
  positive sunset offset, say) was clipped to the current solar day on
  v1.9.27 — night began at local midnight-ish while `sun_computed_*` showed
  the later time. **since v1.9.28** the neighbouring days' windows count too.
- `time window (<a>..<b>) and location (<lat>/<lon>) both set - the time
  window wins` — the sun settings are ignored. Configure
  **either** `time_night_start`/`time_day_start` **or**
  `sun_latitude`/`sun_longitude`, never both.

`daynight.mode` is deliberately **not** POST-able through the generic table;
`control.c` validates it by hand and logs
`ignoring daynight.mode = '<x>' (not auto/schedule)` for anything else.

### 3.6 Day/night tracing

`daynight.trace_path` is a **config-file-only** key (`F_NOGET` — not
POST-able, not echoed). Two guards:

- `trace_path <p> is not under /tmp, /run or /dev/shm - tracing to flash
  wears it out` — always trace to tmpfs.
- `cannot open trace_path <p>: … - tracing disabled until the path changes`.

For a live look without a restart, prefer:

```sh
curl -s -X POST -H "X-Timps-Token: $T" http://<cam>:8880/control \
     -d '{"general":{"debug_modules":"daynight"}}'
```

and read the `check (…): night, exposure N` lines: N is the day-pipeline
reading to compare with `day_gain`.

### 3.7 AE integration-time cap (`image.ae_it_max_us`)

Three failure logs, all from `HAL_ING`:

- `image.ae_it_max_us: GetExpr gave no line/max reference (…), cap not
  applied` — no AE maximum, or no line time, from any source, so
  microseconds cannot be converted to sensor lines. The key cannot work on this camera. **since
  v1.9.30** it is logged once per timps start (it used to repeat on every
  set) with the reason in the parentheses (`no AE maximum from any source` /
  `zero line time and no sensor fps`), and the boot line says the same:
  `sensor mode's own AE max 0 lines (0us - NO reference, the cap cannot work
  here)`. Run timps with `-v` (**since v1.9.30**; before, `-v` was overridden by
  `general.loglevel`) or POST `{"general":{"debug_modules":"HAL_ING"}}` (live,
  any version) to see the raw readings on every attempt: `ae_it: GetExpr rc=…
  it=… min=… max=… line_us=…` and, on T10/T20/T21/T30, `ae_it:
  GetIntegrationTime rc=… mode=… it=… max=… | GetSensorFPS rc=… n/d`.
- `image.ae_it_max_us=<n>: SDK rejected the cap (<lines>, rc=…) - AE maximum
  unchanged` (**since v1.9.30** "rejected the removal" when the write was the
  uncapped maximum going back).
- **since v1.9.28** `image.ae_it_max_us=<n>: <lines> lines exceeds this SDK's 16-bit
  field - capping at 65535` (T10/T20/T21/T30) — on v1.9.27 the value
  silently wrapped into a tiny cap.
- `image.ae_it_max_us=<n>: AE max still <lines> lines after <k> writes, cap
  not honoured` — <k> writes on a live, delivering pipeline and the sensor/ISP
  ignores the cap; timps keeps retrying slowly. Do not keep raising the
  value; it will not help.

`image.ae_it_max_us=<n> … is above the sensor mode's own maximum … - nothing
to cap` (LOGI) means the value is larger than what the sensor can do anyway
and no cap of ours is in force. Range is 0..1000000 µs; 0 = off.

**since v1.9.30** the cap changes live in both directions. Each write logs one
`INFO` line:

- `image.ae_it_max_us=<n>: cap set to|raised to|lowered to <L> lines (<us>us), was …; mode max <M> (…); GetExpr|GetIntegrationTime max=<R>` — `<R>` is what that source now reports, in lines.
- `image.ae_it_max_us=<n>: cap removed, mode max <M> lines (…), was <L> (…); GetExpr|GetIntegrationTime max=<R>`
  (`<n>` is `0`, or a value at/above the mode's maximum: the sensor mode's
  own maximum is written back; ` (pre-switch reference)` after it means that
  maximum was read before a `running_mode` switch)
- `… re-applied …` / `… removal re-applied …` — the frame-path supervisor
  re-writing because the readback did not match yet (normal once after a POST
  with nobody watching), followed by `cap in effect …` / `cap removal in
  effect … after <k> write(s) on the live frame path`.

**Where the numbers come from.** T23/T31/C100: `GetExpr`
(`integration_time_max`, `one_line_expr_in_us`). Its maximum is the ISP AE's
own limit, not the sensor's VTS: on cam-01 it stayed 2246 lines at 15 and
20 fps while `/proc/jz/isp/isp-m0`'s "SENSOR Max Integration Time" followed
the VTS to 2996. T10/T20/T21/T30 (**since v1.9.30**): `GetExpr` is often empty
there (all zero on a Wyze Cam v2, T20X/jxf23 — the key never worked on it
before), so the maximum comes from `GetIntegrationTime`'s
`max_integration_time` (the Apical AE's own limit, reset to the sensor's
VTS − margin on every sensor fps change) and, when `GetExpr` has no line time,
the line time is derived as 1 s / (sensor fps × that maximum). The INFO lines
then say `line from fps` and `GetIntegrationTime max=…`.
`GetIntegrationTime` is used even where `GetExpr` does fill a maximum: on the
older SDK `GetExpr`'s maximum is the sensor driver's attribute, which a cap
never moves (Wyze Cam v2: 1121 after every write, so the supervisor kept
re-writing). If the readback source does not move after
3 writes in a row, timps logs once `image.ae_it_max_us: <source> never
reflected a write (3, max=<R> lines), cap unverified` — the cap cannot be
verified on this SDK — and from then on writes once per POST and once per
chn0 re-enable, without the supervisor re-applying or judging it (until the
next timps start).
The margin makes the derived line ~0.3 % long, so the cap ends up a fraction
of a percent *shorter* than asked.

`<M>` is the remembered uncapped maximum; `GetExpr`'s own maximum reads the
cap while one is in force, so do not compare against that. A boot with the
key set logs `sensor mode's own AE max <M> lines (…); the cap is written once
frames are delivered`, and a later `sensor mode's own AE max is now …` means
the reference was re-read (new sensor mode, e.g. after a day/night switch).
A removal that never shows up in the readback warns `image.ae_it_max_us=<n>:
AE max still <R> lines (mode <M>) after <k> removal writes`; a restart clears
it.

### 3.8 Image knobs that silently do nothing on this SoC

Every `image.*` key is accepted and persisted on every SoC; the HAL skips
what the platform cannot do. Whether a key *exists* here is announced by
`GET /control`'s `caps` object, built from the same `ISP_HAS_*` matrix
(`src/isp_caps.h`) that `hal_ingenic.c` guards its calls with. Keys that are
platform-gated: `hue`, `ae_compensation`, `max_again`/`max_dgain`,
`sinter_strength`/`temper_strength`, `dpc_strength`, `defog_strength`,
`drc_strength`, `highlight_depress`, `backlight_compensation`,
`core_wb_mode`/`wb_rgain`/`wb_bgain`, `ae_it_max_us`.

**So "I set `image.defog_strength` and nothing happened" is answered by
`caps`, not by trying harder.**

`IMP_ISP_EnableTuning failed - image tuning unavailable` means **no**
`image.*` key will do anything this run.

---

### 3.9 IR LED off at night until someone connects (Idle-Dark)

**Since v1.10.0**, only with `daynight.ir_idle_off = 1` (off by
default). Not a fault: once nothing has needed a picture for
`daynight.ir_idle_linger_s` (60 s), timps switches only the IR LED off and
keeps the camera in night. `GET /control` shows `daynight.ir_idle.dark = 1`.
A new viewer gets the LED at once; the first 1-4 s of video are dark or
settling, and `/snapshot.jpg`/timelapse wait up to ~3.5 s (max 5 s) for the
AE. Turn it off with POST `{"daynight":{"ir_idle_off":0}}` - the LED comes
back on immediately.

`daynight.ir_idle.reason` when it does **not** act: `disabled`, `schedule`,
`keepalive` (no FrameSource keepalive: `general.fs_keepalive = 0`, or auto,
which is on only for OpenIMP T23/T40/T41; the default is `1` since v1.12.0),
`no_illuminator`, `white_light`, `hook`. The WebUI's Day / Night page shows
the same as a chip ("not available: …" with the fix); while that page is
open its own preview counts as a viewer, so it reads "IR on · watched".

**LED off and no streamer running** (e.g. after `S95timps stop` had to
SIGKILL a wedged daemon, an OOM kill or a crash while idle-dark): nothing in
the firmware restarts `timpsd`. Since `timps-irprobe` `3af7d99e4` the hook's
`idle` arms a 900 s watchdog that the re-assert every 600 s renews, so the LED comes back on at most ~15 min after the last
re-assert - unless the board has switched to day since
(`/run/thingino/daynight_mode`). An older hook leaves it off. Either way,
`/etc/init.d/S95timps start` brings the streamer back and its boot check
decides afresh; `pidof timpsd` and `logread | grep timps` show whether and
why it stopped.

| Log line (`src/daynight.c`) | Level | Meaning / fix |
| --- | --- | --- |
| `daynight.ir_idle_off=1 needs the framesource keepalive (general.fs_keepalive) …` | W | Nothing is measured while idle on this build/SoC; the feature stays off. |
| `'<cmd> idle' failed (rc=…) - the hook has no 'idle' verb (update timps-irprobe) or nothing to switch; Idle-Dark stays off` | W | Firmware's `timps-irprobe` predates Idle-Dark, or the board has no switchable IR LED. Update the firmware. |
| `'<cmd> idle' refused (white light is among the illuminators daynight.controls switches) - Idle-Dark stays off` | W | `daynight.controls.white` is on: the white light would light every reading. |
| `look (idle): …` / `check (idle): …` | D/I | While idle a reading below the bar for 30 s runs a check (nobody is watching). |effective on this SoC/stack). Idle-Dark pauses until the next day/night switch; leave it off on this camera. |

## 4. Streaming per protocol

Shared facts:

- **Every listener binds `INADDR_ANY`.** `src/net.c`'s `net_listen_tcp()`
  takes no address; there is **no `http.bind` / `rtsp.bind` key anywhere in
  timps.** Do not advise one. Restrict access with the firewall.
- **Per-source subscriber cap `HUB_MAX_SUBS` = 16** (`src/hub.h`). Past it,
  `hub_subscribe()` fails and the protocol layer answers "busy".
- Socket timeouts are `net_set_timeouts(fd, 30, 15)`: 30 s receive, **15 s
  send**. A client that stops reading is dropped after 15 s with
  `… send failed after <N>s (no TCP progress for 15s, SO_SNDTIMEO - peer
  stopped reading) - dropping client; the write is torn mid-frame` — the peer
  logs a truncated tail, which is expected, not corruption.

### 4.1 RTSP

`src/rtsp/rtsp.c`. Response codes a user can actually hit:

| Code | Cause | What the user should do |
| --- | --- | --- |
| `401 Unauthorized` (Digest + Basic challenge, realm `timps`) | `rtsp.user` is set. A fresh nonce is minted on every challenge; RTSP Digest additionally binds the nonce to **this connection**, so a replayed header fails. | Supply credentials. VLC prompts. |
| `404 Not Found` on DESCRIBE/SETUP | **No video stream is boot-enabled at all.** A path that merely does not match is *not* a 404 — see the note below. **The connection is closed.** | Check `videoN.enabled`. |
| `406 Not Acceptable` | `SETUP trackID=2` (ONVIF backchannel) when the backchannel is not available. | `audio.backchannel = 1` **and restart** (see §6.4). |
| `454 Session Not Found` | The `Session:` header does not match this connection's session. | Usually a client bug or a stale TEARDOWN. The running stream is *not* torn down. |
| `455 Method Not Valid in This State` | `PLAY` before any `SETUP`. Connection closed. | Client bug. |
| `461 Unsupported Transport` | No `Transport:` header, `client_port=0`, an unparseable port, or a multicast-only request. Connection kept. | timps supports RTP/AVP UDP unicast and RTP/AVP/TCP interleaved. **Multicast is not supported.** VLC falls back to TCP by itself. |
| `405 Method Not Allowed` with `Allow: OPTIONS, GET_PARAMETER, TEARDOWN` | `PAUSE` or a mid-session `DESCRIBE` while playing. Media keeps running. | **timps does not implement PAUSE.** The player's pause button gets a clean 405 instead of hanging. |
| `500 Internal Server Error` | The server could not bind a UDP port pair after 64 tries in 6000–14190. Connection closed. **since v1.9.28**: also on `DESCRIBE` when the SDP does not fit its buffer (log `SDP for chnN exceeds N bytes - refusing DESCRIBE`; v1.9.27 sent it truncated). | Something else holds the whole range, or the box is out of sockets. Use TCP interleaved. |
| `503 Service Unavailable` with `Retry-After: 1` on DESCRIBE | No SPS/PPS after a 2 s warm-up — the encoder has not produced parameter sets yet. | Retry. Persistent → §2.2. |
| `503 Service Unavailable` on PLAY | `hub_subscribe()` failed: the source is at `HUB_MAX_SUBS` = 16. Log: `subscribe failed (source full), closing session=…` | Close other viewers. |
| Raw `RTSP/1.0 503 Service Unavailable` with **no CSeq**, socket closed immediately | `RTSP_MAX_CLIENTS` = **8** concurrent clients reached. Log (at most once a minute): `client limit (8) reached, rejecting <ip> (<n> more suppressed)`; with `, oldest unauthenticated connection dropped` a connection that had not authenticated for over 1 s was closed to make room, and a retry gets in. Or, once more than half the slots are taken, this peer already holds `RTSP_PREAUTH_PER_PEER` = **3** unauthenticated connections older than 1 s: `too many unauthenticated connections from <ip>, rejecting`. | Close viewers, or rebuild with `-DRTSP_MAX_CLIENTS=N`. |
| `551 Option not supported` | A `Require:` tag other than `backchannel`. | Client bug. |

> **ffmpeg/Frigate `non monotonically increasing dts`** on an RTSP input
> (mostly on the video track, a few ms each): up to v1.13.0 the RTCP sender
> report paired the media time with the packet's publish time, so a late
> publish thread moved the mapping, and ffmpeg re-times the stream on every
> SR. **Since v1.13.1** the SR uses the least-delayed packet of a
> 5-10 s window (measured on a T23DL without load: 1 + 20 warnings → 0 + 0).
> Many warnings while the camera is overloaded are a load problem (§2.3).
>
> Warnings of the form `A >= A` (equal dts) come from a second cause: two
> frames with the same capture timestamp (the T23 frame source repeats a
> frame when the sensor delivers fewer than the stream rate). Up to v1.13.0
> timps stepped the second one by 1 us, below one RTP tick. **Since the next
> release** it steps half a frame.

> **At the RTSP client limit the server answers a bare
> `RTSP/1.0 503 Service Unavailable`** and closes the socket. Some older
> documentation and source comments claimed `453 (Not Enough Bandwidth)`;
> that was never what `src/rtsp/rtsp.c` sends.

**A wrong RTSP path does not 404 — it silently serves ch0.**
`find_video_by_path()` matches each **boot-enabled** stream's `rtsp_path` as a
prefix and, failing that, **falls back to the first boot-enabled stream**. So
`rtsp://<cam>/typo` plays the main stream, and `rtsp://<cam>/ch1` on a camera
with `video1.enabled = 0` also plays the main stream — at main-stream
resolution and bitrate. A user reporting "my substream URL gives me the full
1080p feed" has found this, not a resolution bug. Confirm with the SDP's
`a=framesize`/dimensions or `GET /control`'s `eff_width`/`eff_height`.

**SDP facts worth knowing** when a client behaves oddly:

- Track numbering is fixed: **`trackID=0` video, `trackID=1` audio,
  `trackID=2` the ONVIF backchannel** (`a=sendonly`, only when the backchannel
  was enabled at **boot**).
- The audio track is `mpeg4-generic` for AAC (with the RFC 3640 `config=`
  parameter), `opus/48000/2` on a `USE_STREAM_OPUS` build, or the **static**
  payload types **0 (PCMU) / 8 (PCMA)** for G.711.
- `a=range:npt=now-` marks the stream live and unbounded (RFC 2326 A.3), and
  `a=control:*` is the aggregate control URL.
- Responses carry an **explicit `Content-Base`** (the request URL,
  `/`-terminated), so a client resolves `a=control:trackID=N` against that
  rather than guessing a base. A client that ignores `Content-Base` and uses
  the full `rtsp[s]://host:port/chN` URL as the path is the classic way to end
  up on the wrong stream via the fallback above.
- UDP unicast server ports are an even/odd pair picked at random in
  **6000..14190** (even base), retried up to 64 times; exhaustion is the
  `500 Internal Server Error` row above.

**Connection dropped with no response at all** means one of: a request body
whose `Content-Length` would overflow the 4096-byte buffer; an incomplete
request pending longer than `RTSP_REQ_TIMEOUT_US` = **10 s** (log: `control
request incomplete after 10s, closing`); a bogus interleaved frame length; a
TLS handshake failure on the RTSPS port. **since v1.9.28** also: the **5th rejected
login** on one connection (after its `401`), and a connection that has not
reached `PLAY` within **60 s** of connecting (log: `no PLAY within 60s of
connecting, closing`) — the latter is normal for port scanners and for an NVR
that only probes with `OPTIONS`. A connection that has not authenticated (on
an open camera: has sent nothing but `OPTIONS`) is closed after
`RTSP_PREAUTH_S` = **15 s** (DEBUG: `not authenticated within 15s of
connecting, closing`); its receive timeout is 15 s until then, 30 s after.

**Session reaping:** `RTSP_SESSION_TIMEOUT_S` = 60 is advertised as
`;timeout=60`; sessions are reaped at **2× = 120 s** of idleness, and only
for UDP transports. Log: `session=… idle >120s (client gone without
TEARDOWN), reaping`. A TCP-interleaved client that vanishes is noticed by
the failing send instead. **since v1.9.28** the control
connection has TCP keepalive (20 s idle, 4 probes 5 s apart), so a UDP client
whose host vanished without a FIN (power cut, WiFi drop) is dropped after
~40 s, before the 120 s reaper.

**Choppy RTSP / drops over a VPN or WiFi:**
`session=… chn=N: send queue overflowed, dropping frames (client/network too
slow) - details at DEBUG` (`MS_RTSP_QCAP` = 64). The 64 queue slots (audio
packets share them) bind before `general.client_queue_kb` unless the mean
packet is above 32 KB, so raising that key does not make an RTSP client drop
later. **Since v1.15.1** a client that lost frames skips the rest of that GOP
and resumes at the next keyframe instead of showing a smeared picture. Lower
`videoN.bitrate`, prefer TCP interleaved, and check `rtsp.mtu` — the default **1200** is
already the VPN-safe value; 1400 is a LAN-only optimisation and will
fragment over most tunnels. Range is 548..1472.

**A UDP client loses a block of packets in its first seconds** (ffmpeg:
`RTP: missed 100..400 packets`, typically on a fast WiFi link): check the
client host's `/proc/net/snmp` Udp `RcvbufErrors`. If it grew by the same
count, the client's receive buffer overflowed while the client was not
reading yet (stream start/analysis) - it never was network loss, and the
camera cannot fix it without adding IDR latency (pacing was measured: only
~3 Mbit/s, i.e. up to 1.8 s of IDR delay, removed it). Give the client a
bigger buffer (ffmpeg `-buffer_size 4194304`) or use TCP. `timps-qa.sh`
reports this share separately as a WARN.

**RTSPS (`rtsp.tls = 1`, `rtsp.tls_port`)** is a **second port**, and unlike
HTTPS it is **not fail-closed**: if the TLS context or the bind fails, plain
RTSP keeps serving and you get `RTSPS requested but TLS context failed -
plain RTSP only`, `cannot bind rtsps port <n>`, or `RTSPS requested but built
without USE_TLS`. Never assume RTSPS is active just because `rtsp.tls = 1`.

`cannot bind rtsp port <n>` on the main port means **no RTSP at all** —
`rtsp_start()` returns NULL. Almost always a port already in use (another
streamer still running).

`send_resp: response too large (hdr=…, body=…, cap=…), dropping` is
practically only reachable with an enormous SDP; report it as a bug.

### 4.2 HTTP: fMP4, MJPEG, snapshot, SSE

`src/mp4/httpd.c`. Ports and schemes are covered in §8.

| Response | Cause |
| --- | --- |
| `503 Service Unavailable` / `busy`, with `Access-Control-Allow-Origin: *` | `HTTP_MAX_CLIENTS` = **16** concurrent connections. Log (at most once a minute): `connection limit (16) reached, rejecting client <ip> (<n> more suppressed)`; with `, oldest unauthenticated connection dropped` a connection stuck before the auth gate for over 1 s was closed to make room, and a retry gets in. Also, once 8 slots are taken, a peer already holding `HTTP_PREAUTH_PER_PEER` = **4** connections older than 1 s that have not passed the auth gate: `too many unauthenticated connections from one peer, rejecting client <ip>`. Loopback is exempt. **`preview.html` alone holds 3+ slots per open tab** (the media stream plus two SSE subscriptions), so ~5 tabs is the real ceiling. |
| Connection closed with no bytes at all | Same cap, but on a TLS port where the peer already sent a ClientHello (a plaintext 503 into a TLS handshake looks like a TLS fault); or the 5 s header deadline expired (3 s for the first byte on a TLS-capable port); or (v1.9.27 only) the request line was malformed. |
| `400 Bad Request` / `bad request` | **since v1.9.28**: the request line could not be parsed (since v1.10.0 also: leading whitespace, or a method longer than 7 characters). |
| `414 URI Too Long` | **since v1.9.28**: the request target is longer than 255 characters (v1.9.27 cut it silently, so e.g. a Digest `uri=` for a long URL never matched). |
| `403 Forbidden` / `bad origin` on a `POST` | **since v1.9.28**: a Basic/Digest-authenticated POST from a page on another host (CSRF guard). Log: `refused cross-origin POST <path>`. See §8.1. |
| `404 Not Found` / `no jpeg` on `/snapshot.jpg`, `/stream.mjpeg`, `/mjpeg` | No JPEG source. An explicit `?chn=N` is **strict** — if that stream's `videoN.jpeg` is off you get 404, with no fallback to the other stream. |
| `503 Service Unavailable` / `busy` on a media path | The source is at `HUB_MAX_SUBS` = 16, or a snapshot grab collided with another. |
| `503 Unavailable` / `no frame` on `/snapshot.jpg` (note the non-standard reason phrase) | Subscribed fine, but no JPEG arrived within `HUB_JPEG_GRAB_WAIT_MS` = 1500 ms (idle source: the parent video pipeline is woken and the wait extended by `HUB_JPEG_COLD_EXTRA_MS` = 1500 ms, worst case ~4.5 s; a JPEG channel that delivers nothing 2 s after start has its framesource recycled, `MS_JPEG_COLD_STALL_US` — with `general.fs_keepalive` on only its encoder is restarted, logged `recycling the encoder (framesource kept alive)`). The JPEG channel is stalled — see §2.2. |
| `404 Not Found` / `not found` | Unknown path. This one is sent **without** CORS headers, so a cross-origin fetch reports a CORS error rather than a 404. Don't be misled. |
| `500 Internal Server Error` / `player page too large` | The generated player HTML exceeded its 4096-byte buffer. |
| `503 Service Unavailable` / `busy` on `/events` | SSE cap reached: `events.max_clients` if > 0, otherwise `EVENTS_MAX_CLIENTS_DEF` = **8**. Log: `sse client limit (<n>) reached, rejecting`. |
| `404 Not Found` / `disabled` on `/events` | `events.enabled = 0`. |
| `403 Forbidden` / `local only` | See §8.2. |

**The browser preview goes black or freezes for one viewer.** Look for these,
in order:

1. `mp4 chn=N: send queue overflowed, dropping frames (client/network too
   slow) - details at DEBUG` — `MS_MP4_QCAP` = 64, drop high-water 48. With
   `http.adaptive_drop = 1` (the **default**) that one client freezes on its
   last frame and resumes at the next keyframe, instead of being fed a
   headless GOP. **This is the design, not a bug.** Setting
   `http.adaptive_drop = 0` restores the older behaviour where the queue
   overflow triggers an IDR request — which raises the bitrate for *every*
   viewer.
2. `mp4 chn=N: no packets for <N>s - encoder stall, dropping this client` —
   `MS_STREAM_STALL_US` = **60 s** with nothing from the encoder. The client
   is dropped so it reconnects. See §2.2.
3. `mp4 chn=N: no audio for <N>s while video flows - dropping client` —
   the client reconnects video-only.
   `MS_MP4_AUDIO_GAP_US` = **5 s**. The `moov` already declared an audio
   track, so the player would stall waiting for it. Usually someone set
   `audio.mute = 1` mid-stream. Expected behaviour: one reconnect, then
   video-only.
4. `no video params, abort mp4` — no SPS/PPS within a 2 s wait. On v1.9.27
   the connection is closed **with no HTTP response at all**, so the browser
   reports a network error, not a status code; **since v1.9.28** it answers
   `503` `no video` (as does a queue allocation failure, body `oom`), which
   lets the WebUI's retry-on-5xx kick in.
5. `no AAC within warmup -> video-only mp4` — audio was configured but the
   AAC encoder produced nothing in time; the fragment is built without an
   audio track. See §6.
6. `dropped a corrupt video/audio fragment (OOM?)` — memory pressure.

**MJPEG specifics:** `MS_MJPEG_QCAP` = **2**, deliberately much smaller than
the fMP4 queue — every JPEG is independent, so a backlog only adds latency.
`mjpeg: no frames for <N>s - encoder stall, dropping this client` is the
same 60 s stall rule.

**SSE specifics:** `sse <name> event too large, dropped` means one event
overflowed its buffer. Keepalive comments arrive every 12 s; a client that
sees nothing for longer has really lost the connection.

At shutdown, `N connection thread(s) still live after a 500 ms drain -
leaking tls_ctx/h` is a deliberate, safe choice during teardown (rather than
risking a use-after-free on process exit), not a leak to report.

### 4.3 WebRTC / WHEP

`src/webrtc/`, endpoint `/webrtc/whep`. Limits: `WEBRTC_MAX_SESSIONS` = **4**
(one UDP port per slot, `webrtc.port` … `webrtc.port_max`), setup deadline
30 s, idle timeout 30 s, MTU 1200, offer body cap `WEBRTC_BODY_MAX` = 16384.
Only STUN checks from the bound peer address refresh the idle timer (ICE
consent); checks on another candidate pair are still answered but do not keep
a session alive.

| Response | Cause | Fix |
| --- | --- | --- |
| `404 Not Found` on the path itself (generic `not found`) | Built without `USE_WEBRTC`. | Rebuild with `BR2_PACKAGE_TIMPS_WEBRTC`. |
| `503` / `webrtc.enabled=0` | Compiled in, turned off. | `webrtc.enabled = 1` **and restart** (`webrtc.*` are start-up settings). |
| `404` / `disabled` | `webrtc_available()` is false: the **DTLS context could not be built** from `http.tls_cert` / `http.tls_key`. Boot LOGE: `webrtc.enabled=1 but no usable DTLS certificate (<cert> / <key>) - /webrtc/whep stays disabled`. | WebRTC needs a certificate *even on a plaintext port* — DTLS-SRTP is not optional. Generate one. |
| `426 Upgrade Required` / `tls required` | A plaintext POST on a port where TLS **is** configured and `webrtc.enabled < 2`. | Use `https://`, or set `webrtc.enabled = 2` to accept a plaintext POST deliberately. |
| `403 Forbidden` / `local only` | §8.2. | |
| `405 Method Not Allowed` / `POST or DELETE` | Wrong method. | |
| `404` / `not found` | `POST /webrtc/whep/<something>` — POST must address the bare endpoint. | |
| `404` / `no such session` | `DELETE` for an unknown id. | |
| `411` / `413` / `400` / `503`, body `bad offer` | Missing `Content-Length`, a `Transfer-Encoding` header, an offer over 16 KB, a short read within 5 s, or OOM. | |
| `400 Bad Request` / `unsupported offer` | See the list below. | |
| `503` / `busy` | No SPS/PPS after a 2 s warm-up; **all 4 session slots in use**; `cannot bind udp port <a>-<b>`; thread creation failed. | Close other viewers, or widen `webrtc.port`…`webrtc.port_max`. |
| `500` / `answer failed` | The SDP answer did not fit 8192 bytes, or the fmtp could not be built. | Report as a bug. |
| `201 Created` | Success. The `Location:` header carries the session id to DELETE later. | |

`400 unsupported offer` in detail — each has its own LOGW:

- `video<N> is not H264 - WebRTC carries H264 only` → **set the WebRTC
  channel's `videoN.codec = h264`.** H.265 will never work over WHEP here.
- `offer carries no H264 with packetization-mode=1`.
- `offer has no usable sha-256 a=fingerprint`.
- `offer wants a=setup:<x> - we can only be passive` (timps is ICE-lite and
  DTLS-passive; the offer must be `actpass` or `active`).
- No `video` m-section, or a plain `RTP/AVP` (non-`SAVP`) offer, or a missing
  `a=ice-ufrag:` / `a=ice-pwd:`.
- `offer's ice-ufrag is longer than 63 characters` (it used to be cut and then
  never matched the browser's checks).

**Session established but the picture stays black:**

- `<sid>: no ICE/DTLS completion within <N>s - closing` — the browser's ICE
  never reached us. Almost always a network path problem: timps is
  **ICE-lite with a single host candidate**, no STUN, no TURN, no
  mDNS-candidate resolution. **It only works on a directly reachable LAN
  path.** Do not advise "add a STUN server" — there is nowhere to configure
  one.
- `<sid>: peer certificate does not match the offer's a=fingerprint -
  dropping` — a MITM, or a browser that renegotiated.
- `<sid>: DTLS up but media setup failed`.
- `dtls handshake failed (-0x…)`, `peer presented no DTLS certificate`,
  `peer negotiated no usable SRTP profile (…)`, `peer requested an SRTP MKI
  (… bytes) - unsupported`, `no transform after handshake - cannot export
  srtp keys`, `srtp keying material export failed (-0x…)` — DTLS-SRTP
  negotiation failures, all in `src/webrtc/dtls.c`.

**Firefox never plays the stream; Chrome does.** **Still open.** The answer's
`profile-level-id` comes from the live SPS, and `videoN.profile` defaults to
**2 (High)**. Chrome offers no High-profile H.264 in its own SDP but accepts
the answer anyway and decodes from the in-band SPS; **Firefox is
baseline-only in its SDP and refuses.** Chrome/Chromium is the tested target.
A user who must use Firefox can try `videoN.profile = 0` on the WebRTC
channel (restart required) — **(that workaround is inference, not something
measured in this repo)**.

**No audio in a WHEP session:** WebRTC here carries **G.711 only**. Set
`audio.codec2 = pcmu` so the second encode exists. Note
`audio.codec2: <N>Hz capture cannot feed 8kHz G.711 - off` — the capture rate
must be resamplable to 8 kHz. LOGI `audio m-section answered with port 0
(hub codec …, no matching G.711 payload type in one BUNDLE)` is the "no
audio negotiated" case.

**since v1.9.28**: an `a=fmtp` with a space after `;` (`packetization-mode=1;
profile-level-id=…`, legal and sent by some non-browser WHEP clients) is
accepted — v1.9.27 answered those offers `400 unsupported offer`. A session
whose final DTLS flight was lost now recovers when the browser retransmits
(on v1.9.27 the camera ignored the retransmission, so the browser never
finished its handshake and the picture stayed black), and `<sid>: peer closed DTLS` (INFO)
is the browser ending the session cleanly.

`<sid>: DELETE marked the session but it has not finished yet` — DELETE
returns 200 after waiting up to 600 ms. Harmless.

`N session(s) still running at stop - leaving the DTLS context allocated` —
shutdown-time, deliberate, like the HTTP one.

**"WebRTC has ~400 ms delay, I expected ~100".** Measured on cam-01 (T31,
LAN, Chrome/Edge on Linux, 2026-09-26) with the preview's `delay ≈` readout
and `getStats()`: camera 18 ms (`?clients=1` `lat_ms`), network ~10 ms,
decode ~5 ms, but a video jitter buffer of ~350 ms whose own need
(`jitterBufferMinimumDelay`) is only ~50-65 ms. The rest is the browser
holding video back to lip-sync it with the audio, and the audio was slow
because of the **viewer's audio output**: `AudioContext.outputLatency` and
the `media-playout` stats showed ~240 ms on a Bluetooth headset. Audio and
video `estimatedPlayoutTimestamp` agreed within ~12 ms, so timps's RTCP SR
timelines are consistent; nothing on the camera side delays the audio.

| Same camera, same session type | total |
| --- | --- |
| audio to a Bluetooth headset (~240 ms output latency) | ≈ 360-385 ms |
| audio to the laptop's built-in speaker | ≈ 170-200 ms |
| no audio track | ≈ 84 ms |

The remaining audio share is Chrome's NetEq buffer (~120-150 ms) for the
40 ms G.711 packets (one AI capture frame each). Splitting them into two
20 ms packets was tried and made it **worse** (NetEq ~190 ms, total 471 ms):
both halves leave back-to-back and NetEq treats that as a burst. So: for the
lowest latency, leave audio off or play it on a wired/built-in output.

**Video freezes for a second or more, now and then.** A lost packet is resent
on NACK; at session end the log has one line per session:
`<id>: resent N packets on NACK (G no longer held, B over budget, ring K KB);
longest video send T ms (IDR|P, bytes), S over 30 ms`. `no longer held` = the
packet was older than the ring (about 3 s); `over budget` = skipped because
the session was more than 100 ms behind its pace. If losses are low and the
freezes come at a fixed period, measure the camera's Wi-Fi link: ping it every
0.2 s from a wired host (`ping -D -i 0.2`). Delays of 0.5-1.5 s at a fixed
interval are a link stall (the camera receives nothing, then a burst); no
sender setting fixes that. Seen with an ath10k access point: every 20 s it
skipped beacons (AP kernel log `SWBA overrun on vdev 0, skipped old beacon`)
and the camera got nothing for 0.2-1.6 s; the phase stayed the same across a
camera reboot.

### 4.3a Remote viewing via WebTorrent trackers

`src/webtorrent/`, build flag `USE_WEBTORRENT` (thingino Kconfig
`BR2_PACKAGE_TIMPS_WEBTORRENT`, default n), runtime switch `webtorrent.enabled` (default `0`). Same protocol as
raptor's `rwd`: the viewer page (viewer.thingino.com) and the camera meet in a
room on public WebTorrent trackers; the tracker only relays the signed SDP
offer and answer, the media goes directly camera <-> browser over the same
ICE-lite/DTLS-SRTP path as WHEP. Check `GET /control` first:
`caps.webtorrent` absent = not built; `webtorrent.state`,
`webtorrent.trackers[].state` / `last_error`, `webtorrent.counters`.

| Symptom | Cause | Fix |
| --- | --- | --- |
| `caps.webtorrent` absent | Built without `USE_WEBTORRENT`. | Rebuild. |
| `webtorrent.state = "error"`, `error: 601` | WebRTC is not available: `webrtc.enabled = 0`, no DTLS certificate, or `http.enabled = 0` (WebRTC starts with the HTTP server). | Fix WebRTC first (§4.3). `webrtc.*` needs a restart. |
| `error: 606` | `webtorrent.share_key` is not 8..26 characters 0x21..0x7e (no space). | Set a valid key, or `{"webtorrent":{"action":"rotate"}}`. |
| tracker `state: "backoff"`, `last_error: 602` | Tracker unreachable: DNS, TCP, TLS handshake, WebSocket upgrade, or silent for 75 s. Reconnects 1, 2, 4 .. 60 s plus jitter. | Check DNS and outbound 443 from the camera. One dead tracker is harmless while the other is `announced`. |
| `last_error: 603` | The tracker certificate did not verify (wrong clock, intercepting proxy, outdated CA bundle). | Set the camera clock (NTP); update the image. `webtorrent.tls_verify = 0` is the last resort (exposes SDP and IPs to the network path, not the key). |
| `last_error: 604` | `/etc/ssl/certs/ca-certificates.crt` missing and `tls_verify = 1`: refused on purpose. | Image with the CA bundle (`BR2_PACKAGE_CA_CERTIFICATES`). |
| `last_error: 607` | The tracker sent a `failure reason` (logged as `<host> refused the announce: ...`). | Read the reason. |
| Viewer: "waiting for camera", `counters.offers` does not grow | The viewer reached a tracker the camera is not on, or a different room. | Both default trackers configured and `announced`; the link key is the **effective** key (`<prefix>_<share_key>`) as `{"webtorrent":{"action":"share"}}` returns it. |
| `counters.bad_auth` grows | Offers signed with another key: an old link after a rotate, or a typo in the key. | Send the current link. |
| `counters.replay` grows | An `offer_id` among the last 128 answered or 128 refused again (tracker resend or replay): refused. Older ones are not remembered. | Nothing; the viewer uses a fresh id per try. |
| `counters.full` grows | `webtorrent.max_sessions` remote viewers already, or all 4 WebRTC slots taken. No eviction. | Raise `webtorrent.max_sessions` (max 4) or close viewers. |
| `counters.no_h264` grows | Neither video stream is a running H264 stream. | `videoN.codec = h264` on at least one stream. |
| `counters.stun_fail` grows, tracker `last_error: 605`, `srflx_last` empty | No answer from `webtorrent.stun_server` within 3 x 300 ms. The answer then has the host candidate only. | Check outbound UDP to the STUN server; another server via `webtorrent.stun_server`/`stun_port`. |
| Answered (`counters.answered` grows) but no picture, `<sid>: no ICE/DTLS completion within 30s` | The direct UDP path did not open. No TURN: a symmetric NAT on either side (some mobile networks, CGNAT) defeats the hole punch. | Try the viewer from another network; LAN/VPN users can use WHEP directly. |
| Picture but no sound, `webtorrent.audio = "none"` | No PCMU source: `audio.codec2 = none` with `audio.codec = aac`, or `audio.codec = pcma` (the viewer's offer has PCMU and Opus, not PCMA). Remote audio is PCMU from `audio.codec2 = pcmu` (static PT 0 in the answer; the browser's full offer has PCMU because share.js prefers it), or Opus in a `USE_STREAM_OPUS` build with `audio.codec = opus`. | `audio.codec2 = pcmu` with `audio.codec = aac`, or `audio.codec = pcmu` (restart). Also check the viewer is unmuted. |
| No talk button | `webtorrent.talk = 0` (default), no backchannel in the build or `audio.backchannel = 0` at boot, `audio.spk_enabled = 0`, or remote audio is not PCMU: the answer is then `sendonly`. `GET /control` `webtorrent.talk` is the effective value. | `webtorrent.talk = 1` (live) with `audio.backchannel = 1` (restart) and `audio.codec2 = pcmu`. |
| Talk button, nothing from the speaker | Another talker (RTSP backchannel, `/talk`) holds the speaker: log `talk-back dropped, another talker holds the speaker`; or log `talk-back dropped, the speaker is off or cannot be opened`. Or the speaker is off (`audio.spk_enabled`, volume). | Wait until the other talker stops; check the speaker on the LAN with `/talk`. |

Privacy and access, to state plainly: the link is the only access control;
whoever has it can watch while the feature is on. The trackers (third-party
servers) see the camera's public IP, the room hash and the SDP (local and
public IPs); the STUN server sees the public IP. Neither can derive the key or
forge an offer. Revoke a link with `{"webtorrent":{"action":"rotate"}}`; it
also closes running remote sessions, as does `webtorrent.enabled = 0`. The
camera sends hole-punch checks to the candidates of a signed offer, LAN
addresses included (not its own address, not ports below 1024).

### 4.4 SRT

`src/srt.c`. Limits: `SRT_MAX_CLIENTS` = **8**.

**Client URL form** (listener mode, the default):

```sh
ffplay 'srt://<ip>:9000?streamid=<id>'
ffmpeg -passphrase '<10-79 chars>' -i 'srt://<ip>:9000?streamid=<id>' -c copy out.ts
```

`streamid` is only needed when `srt.streamid` is set, and then it must match
exactly. Note that ffmpeg takes the passphrase as its **own option**, not as a
URL parameter. The listener fans **one shared encoded stream** out to every
accepted caller — extra viewers cost bandwidth, not encoder work, and they all
see the same GOP boundaries. Live link quality is in `GET /control`'s `srt`
object (`connected`, `rtt_ms`, `bw_mbps`, `rate_mbps`, `retrans`, `loss`,
`drop`); **`stats_age_s = -1` means no sample has been taken yet**, so the
other numbers mean nothing at that point.

| Symptom | Cause | Fix |
| --- | --- | --- |
| Client's handshake is rejected | `srt.streamid` is configured and the caller's streamid is missing or different. Log: `rejecting caller with missing/wrong streamid`. ffmpeg says "Connection setup failure". | Set the same `streamid=` in the client URL. |
| SRT never starts, daemon otherwise fine | `SRTO_PASSPHRASE rejected (need 10-79 chars): … - refusing to run unencrypted` — the passphrase is too short or too long. **timps refuses rather than falling back to unencrypted.** | Use a 10–79 character `srt.passphrase`. |
| `srt.mode=caller but srt.host is empty - SRT disabled` | Caller mode without a destination. | Set `srt.host`. |
| `unknown srt.mode '<x>' - using listener` | Typo. Valid: `listener`, `caller`. | |
| `SRT port <n> has NO access control - set srt.passphrase (10-79 chars)` | **since v1.9.28** (until v1.10.0: `SRT listener on port <n> has NO access control …`). Listener without a passphrase while `rtsp.user`/`http.user` is set: anyone who can reach the port gets the video; `srt.streamid` is plaintext and no secret. | Set a 10–79 character `srt.passphrase`. |
| `bind/listen on <port> failed: …` | Port in use. Only SRT dies; the rest of the daemon runs. | |
| `client limit (8) reached, rejecting` | Enforced **after** `srt_accept()`, so the client sees an accepted-then-closed connection with no message. | |
| `connection to <host>:<port> lost - reconnecting (quiet retries, backoff up to <N>s)` / `connect to … failed: … - retrying` | Caller mode, destination unreachable. Retries are quiet by design — the log does **not** spam. | Fix the destination. |
| `chn=N: no packets for <N>s - encoder stall, dropping this client` | Same 60 s stall rule as HTTP. | §2.2. |
| **No audio in the SRT stream** | `audio.enabled=1 but codec is <g711u/g711a/…> - SRT/MPEG-TS carries AAC only, stream is video-only` | Set `audio.codec = aac` (needs `USE_FAAC`). |
| Audio configured as AAC, still silent | `AAC rate <N> Hz has no ADTS index, SRT audio disabled` | Use a standard AAC rate (8000/11025/12000/16000/22050/24000/32000/44100/48000…). |

---

## 5. Recording, timelapse, storage

### 5.1 `{"record":{"active":1}}` returned 200 but nothing is recorded

**`200 OK` is not a promise that recording started.** Check
`GET /control`'s `record` object: `recording`, `write_errors`, `last_error`,
`motion_gate_enabled`, `manual_off`.

| Cause | Evidence | Fix |
| --- | --- | --- |
| `record.min_free_mb` is unreachable | `record.min_free_mb=<N> unreachable (<F>MB free, <M>MB max) - not recording` (`<M>` = free space if every existing recording were deleted; it refuses rather than empty the archive), and `last_error` says the same. | Lower `record.min_free_mb`, or use a bigger volume. **This is deliberate:** the old behaviour deleted the whole archive and still missed the target. **Since v1.15.1** a following WARN `<n> other host dir(s) with records under <dir> (...)` names trees of an earlier hostname that this camera does not prune; delete them by hand. |
| A recording cannot be deleted (**since v1.15.1**) | `prune: unlink <path>: <errno> - not recording` (LOGE, once a minute), `last_error` `prune unlink`. Read-only remount after a card error, or wrong permissions. Retried every 5 s. | Check the card (`dmesg`), remount or replace it. |
| `record.mode = motion` but motion is off, **and no manual latch is set** | `motion_gate_enabled` in the status, `manual_off` absent. This is the config-driven path (`record.enabled = 1`), not the `{"record":{"active":1}}` one — a manual `active:1` latch bypasses mode and motion entirely (see below). | `motion.enabled = 1` as well. |
| A manual stop latch is set | `manual_off` in the status. It **overrides the config**. | `POST /control {"record":{"active":1}}` or clear the latch. |
| Unsafe path | `unsafe record.dir/name ('..' or absolute name), not recording` (LOGE) | `record.name` must be **relative** and must not contain `..`. It is a `strftime` pattern under `<record.dir>/<host>/records/`. |
| The directory is not writable | `open <path>: <errno>` / `fdopen <path>: <errno>` | Mount it, check permissions. |
| `record.dir` is on the root filesystem | **since v1.9.28**: `record.dir <dir> is on the root filesystem (card not mounted?) - not recording` (LOGE, once per episode), `last_error` `record.dir on rootfs`. Almost always the SD mount point with no card mounted — v1.9.27 recorded into flash there. | Mount the card; `/tmp` is allowed for testing. |

`pruned <file> (free <N> MB < <M>)` (LOGI) is the **normal** retention
behaviour — oldest recordings are deleted to keep `min_free_mb` free.
"Oldest" is by mtime, and on a camera without an RTC the footage written after
a power cut but before NTP sync carries a ~1970 mtime: v1.9.27 deleted exactly
that footage first. **since v1.9.28** pre-2025 mtimes count as newest.
thingino, however, boots on the firmware build time, which is after 2025.
**since v1.15.1** timps notes every segment and shot written before the first
sync (`/run/sync_success`, written by thingino's ntpd callback, or a clock
step of more than 2 s). Until then those files count as newest; at the step
their mtimes are moved by the step (`clock set (step +<N>s): moved the time of
<n> file(s) written before`, LOGI). File names keep the build-time date. Files
of a run that ended before any sync keep the build-time mtime.

**How the three record switches actually combine** (`want_write()` in
`src/record.c`), because the precedence surprises people:

1. A manual **stop** latch (`{"record":{"active":0}}`) wins over everything —
   nothing is recorded, `manual_off` is set.
2. A manual **start** latch (`{"record":{"active":1}}`) wins over everything
   else — it records **continuously**, ignoring `record.enabled`,
   `record.mode` and `motion.enabled`.
3. Only with no latch (`active` omitted, or a negative value, which returns to
   config mode) do `record.enabled`, then `record.mode`, then
   `motion_recent()` decide.

### 5.2 Recordings exist but are broken or have gaps

| Log (`src/record.c`) | Meaning |
| --- | --- |
| `write <path>: <errno>` / `segment write failed (<e>), closing` | The volume went away mid-segment (SD card ejected, NFS server gone, disk full). The segment is closed. |
| `segment flush failed (<e>), closing` | Same class. |
| `segment close/sync failed: <e> (tail may be truncated)` | The final `fsync` failed — **the last seconds of that file may be unreadable.** |
| `segment name collision, wrote <other> instead` | Two segments resolved to the same name. Make `record.name` more specific (it is a `strftime` pattern — include `%S`). |
| `dropped a corrupt video/audio fragment while recording (OOM?)` | Memory pressure; that fragment is missing from the file. |
| `clip busy, skipped <name>` | A `record.clip` request arrived while another clip was still being written. **since v1.9.28** the second request is refused and counted in `rejected` (on v1.9.27 it waited behind the first one, and so did every other `POST /control`). |
| `clip: no frames for <name>` | The clip window contained no frames — the encoder was idle (see §2.1: on-demand encoding). |
| `record.pre_roll_s=<N> not held: ~<X>s max for ch<n> (<B> kbps, <F> fps, <P> pkts/<M> MB)` | The actual pre-roll is shorter. The pre-roll ring is bounded by packet count and bytes, not by seconds. A high bitrate buys fewer seconds. | 
| `chn=<n>: record queue overflowed, dropping frames (storage/consumer too slow) - details at DEBUG` | **since v1.9.19.** The recorder's own queue evicted packets — the storage could not keep up. Once per subscription; the per-60 s `HUB` summary (§2.3) counts the rest. |

**A gap in a recording is now a clean cut, not decoder residue
(since v1.9.19).** When the recorder's queue overflows, every
packet still queued up to the next keyframe references access units that are
not in the file. Up to and including v1.9.18 they were muxed anyway
(`w_got_key` is per *segment*, so it did not re-arm), and the recording
carried up to a full GOP of visible residue after the hole — measured on a
T31X with a blackholed NFS `record.dir`: ~1.2 s of OSD ghosting after a 28.4 s
gap. Since v1.9.19 the segment freezes on the drop and resumes at the next
keyframe, the same shape `http.adaptive_drop` already gave fMP4 clients.
Consequences worth stating:

- The **hole gets slightly longer** (it now ends at a keyframe, up to one GOP
  later) and what follows it is clean. This is the intended trade.
- Audio freezes with the video, so both tracks resume together.
- Segment rotation is unaffected — it can only fire on a keyframe, which is
  the packet that also ends the freeze.
- In `motion` mode a drop while buffering pre-roll **clears the ring**, so that
  event's clip starts at the trigger rather than writing across the hole.
- An eviction that hit only **audio** does none of this: the video GOP is
  intact, so freezing would throw away good video for nothing. It still counts
  as an overflow (`queue_drops`, the WARN, the summary).
- There is no key to turn this off, and a frozen recorder keeps asking for an
  IDR until it gets one.

**Network shares (NFS/CIFS) as `record.dir`** deserve a warning: every
failure above appears as an ordinary `write`/`fsync` error, and a hung mount
will block the recorder thread. Note also that a hung mount inside a
`daynight.switch_cmd` script produces the
`survived SIGKILL - abandoned` warning in §3.3. Prefer a local SD card;
if a share must be used, mount it `soft` with a timeout. **(The specific NFS
behaviour is inference — the code sees only generic I/O errors.)**

### 5.3 Recordings have no audio

`record.audio=1 but audio codec is <g711u/g711a/unknown/none|disabled> -
recordings are video-only; AAC (build with USE_FAAC=1) required`.
fMP4 carries AAC. Set `audio.codec = aac`; if that degrades to PCMU, the
build lacks `USE_FAAC` (see §6.1).

### 5.4 Timelapse

`src/timelapse.c`:

- `unsafe timelapse.dir/name ('..' or absolute name), skipping shot` — same
  path rule as recording.
- `open <path>: <e>` / `write <path>: <e>` — storage problem.
- `removed orphaned <path>.jpg.tmp` (INFO) — a shot cut by a power loss,
  cleaned up by the hourly prune (this camera's subtree, older than 60 s).
- `no frame from src=<n> within <N> ms - retrying in <N>s` — **the JPEG
  source produced nothing.** Timelapse is "just-in-time": it subscribes only
  when a shot is due. Check that `videoN.jpeg = true` (or `jpeg.enabled`) and
  that the JPEG channel is healthy (§2.2).
- `thread` (LOGE) — thread creation failed at start-up; timelapse is off.
- `timelapse.dir <dir> is on the root filesystem (card not mounted?) -
  skipping shots` — **since v1.9.28**, same rule as `record.dir` (§5.1).
- `timelapse.interval_s` is 1..INT_MAX; `keep_days` 0 = keep forever,
  clamped to 3650 **since v1.9.28**. On v1.9.27 a huge `keep_days` (e.g. 99999
  meant as "forever") overflowed the cutoff on 32-bit `time_t` and **deleted
  every shot**; if a user reports a vanished timelapse archive, that is the
  first question. Shots with a pre-2025 (pre-NTP) mtime were also pruned on
  the first pass; they no longer are.
  **since v1.15.1** the same applies to shots taken on thingino's build-time
  clock before the first NTP sync (see §5.1); until that sync a shot never
  replaces an existing file of the same name, it gets a `-N` suffix. On a
  camera that never syncs, the shots of the current run are pruned by age
  while no clock step is seen (since v1.15.1).
- A failed shot write (full or read-only card) doubles the wait to the next
  shot, up to 5 min, and resets on the next good shot (since v1.15.1).

### 5.5 Out-of-memory symptoms

These are the lines that mean *the board is out of RAM*, not that a feature
is misconfigured:

`no memory for AU packet`, `no memory for JPEG packet`,
`control_apply_json: OOM`, `daynight history: cannot allocate <N> samples,
keeping <M>`, `daynight: fork failed`, `irprobe: fork failed`,
`on_motion: cannot launch '<cmd>': <e> - motion event dropped (the hook
itself is fine; the board is out of memory)`, `dropped a corrupt … fragment
(OOM?)`.

Levers, in order of effect: lower `videoN.width`/`height`, lower
`videoN.buffers` (1..8), disable the second stream, disable JPEG on a
stream, drop `daynight.history_s`.

---

## 6. Audio and backchannel

### 6.1 No audio anywhere

Work down this list:

1. `audio.enabled` must be 1 (default 1) and `audio.mute` 0.
2. `audio input unavailable` (LOGE) or `no audio frames received - disabling
   audio input` (LOGE) — the SoC AI never delivered. (That watchdog was meant
   to fire after ~5 s; on v1.9.27 it counted polling misses, each up to
   `general.imp_polling_timeout`, and took ~255 s. **since v1.9.28** it is 5 s.) The mic is not wired, or
   the AI could not be opened: look for `IMP_AI_Enable failed`,
   `IMP_AI_SetChnParam failed`, `IMP_AI_EnableChn failed`.
3. `IMP_AI_SetPubAttr <N>Hz failed -> falling back` /
   `audio.samplerate <N>Hz unsupported by AI -> falling back` — the capture
   layer accepts **only 8000 and 16000 Hz** (`ai_rate_enum()` in
   `src/hal/hal_ingenic.c`), even though `audio.samplerate` clamps to
   8000..96000. The fallback order is configured → 16000 (AAC/Opus only) →
   8000. **Setting `audio.samplerate = 48000` does not give you 48 kHz
   audio.**
4. G.711 is **pinned to 8 kHz** regardless of `audio.samplerate` — otherwise
   the SDP would advertise 8 kHz while the AI ran at 16 kHz, giving
   double-speed playback.

### 6.2 Audio in one protocol but not another

This is by far the most common audio question. The matrix:

| Transport | Carries | Consequence |
| --- | --- | --- |
| RTSP / RTP | AAC, G.711 µ-law/A-law, Opus (only on `USE_STREAM_OPUS`) | Most flexible. |
| HTTP fMP4 (`/stream.mp4`, the browser preview) | **AAC only** | `audio.codec = pcmu` gives a silent preview. |
| SRT / MPEG-TS | **AAC only** | `audio.enabled=1 but codec is <x> - SRT/MPEG-TS carries AAC only, stream is video-only`. |
| WebRTC / WHEP | **G.711 only** | Needs `audio.codec2 = pcmu`. |
| Recording (fMP4) | **AAC only** | §5.3. |

So a camera set to `audio.codec = aac` + `audio.codec2 = pcmu` has audio
everywhere. A camera on G.711 alone has audio only in RTSP and WebRTC.

**AAC requires `USE_FAAC`, which is `0` by default in the upstream
`Makefile`** (the thingino package Kconfig `BR2_PACKAGE_TIMPS_FAAC` defaults
**y**, so firmware builds normally have it). Without it:
`no AAC encoder (build with USE_FAAC) -> using PCMU (G.711u)`. Also possible
at runtime: `faac_encoder_open failed (<e>) -> PCMU` and then
`faac fallback: reconfiguring AI <N>Hz -> 8000 for G.711`, and if even that
fails, `AI re-init at 8000 failed`.

Opus: `opus_encoder_create failed (<e>) -> PCMU`. Note that on a build
without `USE_STREAM_OPUS`, `audio.codec = opus` is **not** an error — it is
an unknown word and falls through to the default, **AAC**.

`unsupported AAC samplerate <N> Hz, using 16k index fallback` (`src/codec/
aac.c`) means the ADTS/ASC sample-rate index could not be derived; the
stream is tagged 16 kHz.

### 6.3 Stereo

`audio.channels = 2` / `audio.force_stereo = 1` is **simulated stereo** — the
mono mic duplicated to L=R. It requires AAC:
`audio.channels=2/force_stereo requires AAC - G.711 has no standard stereo,
staying mono`. That check also fires when an AAC request already degraded to
PCMU.

### 6.4 Talk-back (`/talk`) and the ONVIF backchannel

**`audio.backchannel` is read at boot only.** `bc_available()` reflects what
was configured when `timpsd` started, so **turning it on via `/control` does
not make `/talk` work** — `/talk` keeps answering `404 disabled` until a
restart. Same for the RTSP `trackID=2` backchannel, which answers
`406 Not Acceptable`.

`/talk` rejections (`src/mp4/httpd.c` then `src/rtsp/talk_ws.c`):

| Response | Cause | Fix |
| --- | --- | --- |
| `404` / `disabled` | `audio.talk_ws = 0`, or the backchannel was not configured at boot. | `audio.backchannel = 1`, `audio.talk_ws = 1`, restart. |
| `426 Upgrade Required` / `tls required` | `audio.talk_ws = 1` on a plaintext connection. | Serve over `https://`, or set `audio.talk_ws = 2` to accept plain `ws://` deliberately. |
| `403` / `local only` | §8.2. | |
| `405` / `GET required`, `400` / `not a websocket upgrade`, `426` / `websocket version 13 required` | Not a valid WebSocket handshake. | Client/proxy problem. |
| `400` / `bad rate` | `?rate=` must be one of 8000, 16000, 24000, 32000, 44100, 48000. Log: `refused: unsupported rate=<value>` (only the value: the query string also carries the token). | |
| `403` / `bad origin` | Log: `refused: cross-origin upgrade`. The `Origin` host must match the `Host` host (**ports are deliberately not compared**, because the WebUI is served by uhttpd on a different port). An `Origin` of `null` (sandboxed iframe) is refused; **no** `Origin` at all is allowed. | Serve the talk page from the camera's own hostname/IP. |
| WebSocket close **1008** `speaker busy` | Another talker holds the speaker. Log: `another talker holds the speaker - closing`. The owner is stolen only after 10 s of silence (`backchannel owner idle >10s - releasing speaker for queued playback`). | Wait, or close the other session. |
| WebSocket close **1011** `speaker unavailable` (**since v1.15.1**) | The audio output could not be opened (`audio.spk_enabled = 0`, or the AO device failed). Log: `speaker unavailable - closing`. Up to v1.15.0 the frames were counted as accepted and dropped. | Set `audio.spk_enabled = 1`; check the AO lines in the log. |
| WebSocket close **1001** `idle` | 10 s with no frames. | |
| WebSocket close **1003** `binary frames only` / **1009** | Client sent the wrong frame type, or a payload over 1024 bytes. | |

**`getUserMedia()` is refused by the browser on the talk page.** This is a
browser rule (secure context), not a timps rule. `audio.talk_ws = 2` only
tells *timps* to accept `ws://`; it cannot lift the browser's requirement.
Serve the page over HTTPS, or use the browser's insecure-origin override.

`AACInitDecoder failed` (`MOD bc`) means the AAC backchannel decoder could
not start — `USE_BC_AAC` builds only.

### 6.5 Speaker and local playback

- `audio.spk_enabled` is the master gate (default 1). On a build without
  `USE_PLAY` / `USE_BACKCHANNEL` there is **no AO pipeline at all**, and
  `spk_volume` / `spk_gain` / `aec` lose their `caps` entry.
- `audio output (speaker) unavailable` (LOGE) preceded by
  `IMP_AO_SetPubAttr <N>Hz failed -> falling back`, `IMP_AO_Enable failed`,
  `IMP_AO_EnableChn failed` — the board may simply have no speaker wired.
  Playback rates the AO accepts: 8000, 16000, 24000, 32000, 44100, 48000,
  96000.
- `IMP_AO_SendFrame failed` — a transient write failure.
- `speaker play: rejected '<path>'` (`MOD CTRL`) — the filename failed the
  path check. `play: cannot open <path>: <e>`, `play: bad WAV header in
  <path>`, `play: <path> is Opus but USE_PLAY_OPUS not built`,
  `play: op_open_file(<path>) failed (<n>)`.
- `mkfifo <path> failed: <e> - play queue disabled` /
  `open <path> failed: <e> - play queue disabled` /
  `cannot start play-FIFO thread` — the `/run/timps/audio_out` FIFO could not
  be created. `/run` full or read-only.
- **The FIFO protocol**, if `/usr/sbin/play` is missing or you need to test the
  daemon side directly: it is one line per command, mode 0660.

  ```sh
  echo 'PLAY url=/usr/share/sounds/chime_1.wav vol=80 gain=20 loop=2' > /run/timps/audio_out
  echo 'STOP' > /run/timps/audio_out
  ```

  Recognised tokens: `url=` (**absolute path**, required), `format=`, `vol=`,
  `gain=`, `rate=`, `loop=` (clamped 1..32), `delay=` (ms between loops).
  `append=` is accepted and **ignored** — the queue is a single latest-wins
  slot, not a playlist, so a new `PLAY` aborts the one in progress. The
  backchannel preempts either way.
- The **backchannel always preempts** the play queue for the speaker.

### 6.6 Microphone sounds noisy after using talk-back

Known and expected. `IMP_AI_EnableAec` brings up the vendor's full WebRTC
audio-processing chain on the mic — configured by `/etc/webrtc_profile.ini`,
**not** by any timps key — and it has been observed to leave the mic audibly
noisier until `timpsd` is restarted. `audio.aec` defaults to **0**. If a user
does not need echo cancellation, leave it off.

`IMP_AI_EnableAec failed - continuing without echo cancellation` means the
vendor DSP could not be engaged; on size-reduced images `libaudioProcess.so`
may have been stubbed out, which silently costs `aec`, `ns`, `agc` and
`high_pass`.

### 6.7 `high_pass` / `agc` / `ns` accepted but nothing changes

These four (`audio.high_pass`, `audio.agc`, `audio.agc_target_dbfs`,
`audio.agc_compression_db`, `audio.ns`) are **deliberately not live** even
though they are POST-able. libimp processes them on its own record thread and
frees them unlocked, so a live toggle would race the vendor thread. They
apply at the next AI bring-up, i.e. **at restart**.

Live audio keys are only: `volume`, `gain`, `alc_gain`, `mute`, and (on the
speaker side) `spk_volume`, `spk_gain`.

`audio.alc_gain unsupported on this platform (ignored)` — `IMP_AI_SetAlcGain`
exists on **T21, T31, C100** only. (A T10 build compiles against the T20
headers, which do not declare it.)

---

## 7. Motion

### 7.1 No motion events at all

1. `motion.enabled` defaults to **0**. It has to be turned on.
2. `IMP_IVS move detection not available in this build - motion detection
   disabled` — `MOTION_AVAILABLE` is 0 because the SDK has no
   `<imp/imp_ivs_move.h>`. `caps.motion.available` reports 0 and the WebUI
   greys the feature out. Nothing to configure.
3. `all <N> cells privacy-masked - motion not started` — **every** grid cell
   sits under a privacy region. Shrink the masks or the grid.
4. Bring-up LOGEs: `CreateGroup failed`, `CreateMoveInterface failed`,
   `CreateChn failed`, `RegisterChn failed`, `Bind FS->IVS failed`,
   `StartRecvPic failed`, `motion thread create failed`.
5. Check `motion.monitor_stream` points at an **enabled** stream. It is a
   `T_CHAN` field: anything outside 0..1 silently becomes **0**.

On success you get `motion detection started (WxH grid CxR=N cells,
sense=<s>/4, max <m>, hold=<t>ms)`.

### 7.2 Motion stalls

- `no IVS move results for over <N>ms - cycling the move channel to recover`
  (LOGE) then either `IVS move results resumed after a stall` (LOGI) or
  `IVS StartRecvPic failed during stall-recovery cycle` (LOGE).
- `motion.stalled = 1` in the status means a recovery cycle ran.
- `IMP_IVS_GetParam failed - falling back to full IVS rebuild` /
  `IMP_IVS_SetParam failed - falling back to full IVS rebuild` — a live
  sensitivity change could not be applied in place; a rebuild was done
  instead. Cosmetic.

### 7.3 Too many or too few events

- `motion.sensitivity` is 0..255 in the config but is mapped to the SDK's
  **0..4** (`sensitivity * 4 / 255`). So 0–63 → 0, 64–127 → 1, 128–191 → 2,
  192–254 → 3, 255 → 4. **Small changes around, say, 130 do nothing.** Move
  in steps of ~64.
- `motion.skip_frames` (≥ 1, default 5 when unset) trades latency for CPU.
  Lower for snappier detection, raise for cheaper.
- `motion.hold_ms` is how long a detected state is held. Raise it if the grid
  overlay misses single-frame motion.
- `motion.cols × motion.rows` is clamped to `MOTION_CELL_LIMIT` (52 on
  essentially every current SDK). The axis **being set** is clamped against
  the current other axis, so set them in the right order or set both.
  Defaults are 5×5.

### 7.4 The `on_motion` hook

`motion.on_motion` and `motion.cooldown_ms` are **config-file only**, by
design — they are a security boundary and carry no `F_CTRL` flag, so a POST
containing them is not applied. They **do** appear in the reply's `ignored`
array (`ign_note()` reports any member of a walked section that lacks
`F_CTRL`), so `{"motion":{"on_motion":"/x"}}` answers `200` with
`"ignored":["motion.on_motion"]` — the request is not silently swallowed.
Hand-edit `/etc/timps.conf` and restart.

The hook is run **without a shell and with no arguments**. So
`motion.on_motion = /usr/sbin/timps-motion --foo` will not work; put the
arguments inside the script.

**Since v1.9.10 it must be an absolute path.** The launcher moved from
`fork()` + `execlp()` to `posix_spawn()` (which was the fix for motion hooks
failing with `ENOMEM`, or getting `timpsd` OOM-killed, on low-RAM boards —
the double `fork()` copied ~97 MB of address space twice per event).
`posix_spawn` uses `execve`, so **there is no `PATH` search**: a bare command
name that used to work now silently fails. The wiki still describes
`execlp()` — that documentation is stale.

| Log (`src/hal/imp_motion.c`) | Meaning |
| --- | --- |
| `on_motion '<cmd>' cannot be executed - is the script installed and executable?` | Missing, not `+x`, or a bad interpreter line. |
| `on_motion '<cmd>' killed by signal <N> (out of memory?)` | The hook was killed. |
| `on_motion: <N> '<cmd>' hooks still running - skipping this event; the hook outlives motion.cooldown_ms` | **All `MOTION_HOOK_MAX` = 8 concurrent hook slots are busy** — `hooks_slot()` returned −1. The message's own wording blames `cooldown_ms`, and a hook slower than the cooldown is the usual way to get there, but the condition is the slot table, not the cooldown: 8 hooks must be in flight at once. Warned once per spell. **Raise `motion.cooldown_ms` or make the script faster** — events are being dropped. `cooldown_ms` has a floor of 250 ms. |
| `on_motion: cannot launch '<cmd>': <e> - motion event dropped (the hook itself is fine; the board is out of memory)` | `posix_spawn()` itself failed (not the exec). §5.5. |

Note the thingino package installs `/usr/sbin/timps-motion`
**unconditionally**, precisely because the shipped `timps.conf` points
`motion.on_motion` at it — otherwise every motion event would `posix_spawn()` a
missing script and log the "cannot be executed" warning above. (The comment in
`package/timps/timps.mk` still says `system()`; that text predates the
`posix_spawn` change and is stale.)

### 7.5 `motion.roi_*` does nothing

`motion.roi_* is deprecated and IGNORED - use the motion grid
(motion.cols/rows + cells) instead`. The single-ROI keys were replaced by the
cell grid. See §1.6.

---

## 8. Auth, network, TLS

### 8.1 What authentication actually exists

Verified in `src/auth.c`, `src/auth.h` and the gate in `src/mp4/httpd.c`:

- **HTTP Basic** and **HTTP Digest** (RFC 7616 `qop="auth"` plus legacy
  RFC 2069), realm `timps`, MD5.
- **RTSP Digest**, additionally bound to the nonce issued on *that*
  connection, so a sniffed `Authorization` header cannot be replayed.
- **A token** for `/control`, `/events`, the media paths, `/talk` and
  `/webrtc/whep`: header `X-Timps-Token:` or `?token=` in the query string
  (the query form exists because `EventSource`, `<img>`, `<video src>` and
  the `WebSocket` constructor cannot set headers). Two values are accepted:
  the per-boot 128-bit random token published to `http.token_file`
  (default **`/run/timps.token`**, mode 0640) and the optional persistent
  `http.token`. The token **never** unlocks RTSP.
- **Loopback bypass:** any peer in **127.0.0.0/8** skips authentication
  entirely. Hard-coded, not configurable — this is how the on-device WebUI
  CGIs reach the daemon.

**Things that do not exist. Never advise them:**

- No session cookie, no `Set-Cookie`, no `Secure`/`HttpOnly`/`SameSite`
  handling, no login endpoint, no logout.
- No CSRF token or header. **since v1.9.28** there **is** an Origin check: a
  `POST` authenticated by Basic/Digest whose `Origin` host differs from the
  `Host` header's host gets `403 bad origin` (browsers re-send cached HTTP
  credentials on cross-site form posts). Token and loopback requests, and
  clients that send no `Origin` (curl, scripts, NVRs), are unaffected; ports
  are not compared.
- **No lockout, no 429.** Since v1.10.0 every failed Basic/Digest
  attempt (HTTP and RTSP) waits **500 ms** before its `401`, on its own
  connection thread. `auth_fail_note()` otherwise only logs: from the 3rd
  failure, at most one line per minute, forgotten after 10 minutes of quiet. The line reads `<N> failed login
  attempts on <listener> since the last report (last from <peer>)`. A user who
  sees it is being scanned; it does not mean anything was blocked.
- **since v1.9.28** RTSP closes a connection after its **5th rejected login**. That is
  not a lockout either — the client can reconnect at once — it only stops one
  connection from guessing forever.
- **No `auth_bypass` key.** The equivalents are the loopback rule and the
  empty-credentials case below.
- **No `http.bind` / `rtsp.bind` key.** Everything binds all interfaces.

### 8.2 "403 Forbidden — local only"

`/control`, `/events`, `/talk` and `/webrtc/whep` answer `403 Forbidden` with
the body `local only` when **all three** are true: the peer is not loopback,
no valid token was presented, and **no credentials are configured**
(`http.user`, falling back to `rtsp.user`, is empty).

So: a camera with no username set is not "wide open on /control" — it is
**closed to the network** for those four endpoints and reachable only from
the camera itself or with the token. Conversely, the *media* endpoints
(`/stream.mp4`, `/snapshot.jpg`, `/stream.mjpeg`, the player page) **are**
fully public in that configuration, because `http_check_auth()` returns
success immediately when no user is configured.

> **That empty-credentials case is *not* what a thingino camera ships with.**
> `package/timps/files/timps.conf` sets `rtsp.user = thingino`,
> `rtsp.pass = thingino`, `http.user = thingino`, `http.pass = thingino`. So on
> a stock image:
> * `/control`, `/events`, `/talk`, `/webrtc/whep` answer **401**, not 403 —
>   credentials *are* configured, they are just the fleet-wide defaults;
> * the media endpoints are **not** public — they demand Basic/Digest too;
> * and **every camera on the network has the same password**. That is the
>   pitfall worth raising unprompted whenever a camera is reachable from
>   anything but a trusted VLAN. Change `http.user`/`http.pass` and
>   `rtsp.user`/`rtsp.pass` in `/etc/timps.conf` (they are file-only, §8.2's
>   last paragraph) and restart.
>
> A camera that really does answer `403 local only` has had its credentials
> **cleared** — someone edited the file, or it is running a config that
> predates the shipped template.

The two ways to fix a 403 from a LAN host:

```sh
T=$(ssh root@<cam> cat /run/timps.token)
curl -s -H "X-Timps-Token: $T" http://<cam>:8880/control
```

or set `http.user` + `http.pass` (or `rtsp.user` + `rtsp.pass`) and use
Basic/Digest. Note the password source follows the same fallback: if
`http.user` is empty, **both** user and password come from `rtsp.*`.

`http.user`, `http.pass`, `http.token`, `http.token_file`, `rtsp.user` and
`rtsp.pass` are **not** `F_CTRL` — they cannot be changed through
`POST /control`. Edit `/etc/timps.conf` and restart.

### 8.3 "401 Unauthorized" that keeps coming back

The 401 carries both a Digest and a Basic challenge. If the client loops:

- `stale=true` in the `WWW-Authenticate` header means the digest was
  cryptographically **correct** but the nonce was expired, evicted or
  replayed. The nonce table holds **32** entries with a **300 s** TTL
  (**since v1.9.28**: 64 entries, at most 4 per client IP, so one scanning
  address can no longer evict everyone else's challenge), and
  under `qop=auth` the `nc` counter must strictly increase. A client that
  reuses an `nc` gets a fresh challenge. Normal clients retry silently.
- No `stale=true` means the credentials are actually wrong.
- RTSP mints a **fresh nonce on every challenge**, so a client that caches
  one will fail; VLC handles this correctly.

### 8.4 HTTPS vs HTTP on the same port — the tri-state

`http.https` is **not a boolean** (v1.9.11 changed the meaning of `1`):

| Value | Behaviour |
| --- | --- |
| `0` | Plaintext only. No TLS context, no sniffing. A **TLS client** gets its ClientHello parsed as a request line, which fails — the socket is closed with **no reply at all** ("empty reply from server"). |
| `1` | **Both schemes on the one port**, chosen per connection by peeking the first byte (`0x16` ⇒ TLS). Boot log: `HTTP and HTTPS both served on port <n> (http.https=1, scheme detected per connection)`. |
| `2` | TLS only. A plaintext request gets `426 Upgrade Required` with `Upgrade: TLS/1.2, HTTP/1.1` and the body `https required`. Boot log: `HTTPS only on port <n> (http.https=2, plaintext refused)`. |

Two failure modes to recognise instantly:

- **The port refuses every connection (ECONNREFUSED).** `http.https > 0` but
  the TLS context could not be built:
  `http.https=<n>: TLS setup failed (cert <c>, key <k>) - refusing port <p>`
  (the TLS error above it names the cause). Rather than silently downgrade to
  plaintext and leak credentials, **the listener is never bound.** Fix
  or regenerate the cert/key. This is fail-closed on purpose — unlike RTSPS,
  which degrades to plain RTSP.
  The other way out is `http.https = 0`. Treat that as **an exposure, not a
  fix**: it turns the port back to plaintext, so every Basic/Digest
  `Authorization` header and every `?token=` on the media and `/control` URLs
  crosses the network in the clear — and `?token=` in a query string is exactly
  the value that ends up in proxy logs. It also disables
  `webrtc.enabled = 1` (the WHEP signalling POST then `426`s) and
  `audio.talk_ws = 1` (`/talk` `426`s), both of which require TLS on that port.
  Reach for it only on an isolated segment, and say out loud that it is a
  downgrade.
- **The port serves plaintext although `http.https` is set.**
  `http.https=<n> but no USE_TLS in this build - port <p> serves PLAIN HTTP`
  — any password or token sent to it goes over the network in the clear.
  Rebuild with `BR2_PACKAGE_TIMPS_TLS`.

And the silent one: a typo in the value. `pbool()` reads anything it does not
recognise as `0`, so `http.https = ture` is plaintext. This is why
`F_SECVAL` exists — see §1.5 for the warning it prints (added in **v1.9.12**;
before that there was no warning at all).

> **Upgrade hazard.** `http.https = 1` **changed meaning in v1.9.11**. It used
> to mean *TLS only*; it now means *both schemes*. There is no warning and no
> migration. An operator who hand-configured `1` (or `true`/`on`/`yes`) for
> strict TLS is, after the upgrade, **also accepting plaintext on that port**
> — every Basic/Digest header and `?token=` in the clear. **They must change
> the value to `2`.**

**Which shipped scripts survive `http.https = 2`.** Several on-camera helpers
parse `http.https` themselves to decide how to reach the daemon over loopback,
and not all of them know the tri-state. Checked against
`package/timps/files/`:

| Handles `2` correctly | Breaks on `2` |
| --- | --- |
| `timps-selftest.sh` (`case 1 \| 2 \| true \| yes \| on`) | `/usr/sbin/color` — `case` has no `2` arm, falls back to `http://`, every `running_mode` POST gets a **426** and logs `POST … failed - color mode NOT set (timpsd down?)`. **This breaks day/night.** |
| `www/x/timps-imp.cgi` (same `case`) | `www/x/ch0.jpg` (and its `ch1`/`dl0`/`dl1`/`onvif/image*.cgi` aliases) — no `2` arm; every snapshot answers `502 snapshot unavailable`. |
| | `www/x/timps-heartbeat.sh` — no `2` arm; the WebUI heartbeat goes blank. |
| | `send2common` — `copy_photo` hardcodes `http://127.0.0.1:8880`. |
| | `timps-motion` — reads `http.port` but hardcodes `http://`, so both the snapshot and the `record.clip` POST fail. |

So on `http.https = 2` expect: no day/night switching, no WebUI snapshots, no
heartbeat, and motion notifications without media. **`http.https = 1` avoids
all of it** (both schemes on the one port), which is why the build ships `1`.
Earlier editions of this file had this table backwards — `timps-selftest.sh`
and `timps-imp.cgi` are the two that *do* handle `2`.

Connections that just close with nothing: the 5 s header deadline expired
(`MS_HTTP_SNIFF_MS` = 3000 ms for the first byte), the TLS handshake took more
than `MS_TLS_HANDSHAKE_S` = 10 s, or the request line was malformed. A target
over 255 characters answers `414`.

### 8.5 Certificate warnings in the browser

`src/tls.c` boot-time failures:

| LOGE / LOGW | Meaning |
| --- | --- |
| `cannot parse cert <path>` / `cannot parse key <path>` | Wrong file, wrong format, or empty. |
| `cert/key pair rejected (<c> / <k>)` | The key does not belong to the certificate. |
| `ctr_drbg seed failed` | No entropy source. |
| `ssl config defaults failed` | mbedTLS build problem. |
| `session ticket setup failed - no resumption on this listener` | Harmless; handshakes are just slower. |

Handshake-time, and this is the one users paste:

> `handshake failed with <ip>: fatal alert -0x… (+<N> suppressed) - client
> rejects our cert`

Read it literally. The camera is fine and our TLS config is not at fault;
the **browser** refused the certificate (self-signed, or the name/IP it
connected to is not in the cert SAN). Causes, in order of frequency:

1. Self-signed certificate, never trusted. A browser tracks trust for a
   self-signed certificate **per origin — scheme + host + port**, so trusting
   the WebUI on :443 does **not** trust timps on :8880.
2. The user connected by IP but the certificate only has a DNS SAN (or vice
   versa).
3. A `fetch()`/XHR failure gives **no click-through prompt at all** in some
   browsers (Safari on iOS especially), so the preview just fails silently
   while the page itself loads. The thingino init script therefore symlinks
   timps's cert/key at uhttpd's, so both ports present the *same* identity.

`handshake failed with <ip>: -0x… (+<N> suppressed)` is the generic twin:
a rejected or expired cert, or a TLS config problem; the code is the mbedtls
error.

The "`+<N> suppressed`" counter exists because a scanner would otherwise
flood the 64 KB syslog ring.

### 8.6 Port collisions and bind failures

| Log | Consequence |
| --- | --- |
| `cannot bind http port <n>` | `httpd_start()` returns NULL — **no HTTP at all**, and therefore no `/control`, no WebUI bridge. |
| `cannot bind rtsp port <n>` | No RTSP at all. |
| `cannot bind rtsps port <n>` | RTSPS only; plain RTSP keeps working. |
| `bind/listen on <n> failed` (SRT) | Only SRT dies. |
| `cannot bind udp port <a>-<b>` (WebRTC) | That WHEP session answers 503 `busy`. |

The usual cause is another streamer still running. Check `pidof prudynt` /
`pidof raptor`, and see §11.2.

---

## 9. WebUI and plugins

The WebUI is not part of timps. It is `thingino-webui`, and timps only
contributes a plugin manifest plus a set of pages, CGIs and JS. The
assembly chain is:

`package/timps/files/timps.webui.json` → `/var/www/a/plugins/timps.webui.json`
→ `assemble_plugins.py` at **global target-finalize** → `/var/www/a/plugins.js`
→ `navigation.js` reads `window.thinginoUIConfig.plugins`.

### 9.1 A menu entry 404s

`assemble_plugins.py`'s `validate_manifests()` **never touches the
filesystem** — the `"pages"` and `"cgi"` lists are cross-manifest validation
only. A page listed in the manifest but not actually installed produces **no
build error** and a nav entry that 404s at runtime. Check that the `.html`
really exists under `/var/www/`.

Real instance: `var/www/x/restart-prudynt.cgi` carries prudynt's *name* but
is timps's own replacement file, and an unconditional `rm -f` of "stock
prudynt files" deleted it — the WebUI's **Restart button 404'd on every image
from 2026-08-16 until 2026-08-24**. A quick check on a live camera:
`curl .../x/restart-prudynt.cgi` should return **401 auth-required**, not
404.

### 9.2 A page is blank, or shows the wrong (stock) content

This is the **per-package-directories merge** problem, and it is the single
most important firmware-level gotcha in the package.

With `BR2_PER_PACKAGE_DIRECTORIES=y`, every package installs into its own
`per-package/<pkg>/target/` copy, and target-finalize merges them with
`rsync --files-from=-` fed by the package list reversed with `tac`. rsync
keeps the **first** occurrence of a path, so for a colliding file the
**alphabetically last package wins**. `timps` only beats packages sorting
before it. Nothing fails; the per-package tree is correct and only the merged
image is wrong.

Practical rules:

- `rm` inside `$(TARGET_DIR)` is undone by target-finalize.
- timps re-applies its five forked WebUI files
  (`preview.html`, `tool-sensor-data.html`, `a/tool-sensor-data.js`,
  `x/json-heartbeat.cgi`, `x/json-heartbeat-slow.cgi`) from a
  target-finalize hook precisely because of this.
- **Never `scp` a raw `package/*/files/www/*.html` onto a camera.** Those
  files are un-assembled (~300 lines); `assemble_plugins.py` only runs at
  target-finalize and is what injects the plugin script tags (PTZ, motion,
  talk, …) that turn them into the ~2000-line built pages. Rebuild the
  package, run target-finalize, and copy from
  `$(O)/target/var/www/` instead.

### 9.3 A menu entry appears twice, or in the wrong place

- `assemble_plugins.py` prints `WARNING: Label '<x>' not found for 'after:',
  appending` when an anchor label was renamed upstream. The entry silently
  moves to the end of its section.
- Duplicated entries are deliberate: timps installs
  `/config-photosensing.html` and `/config-privacy.html` but does **not**
  claim them in its manifest, because `thingino-daynightd` and
  `thingino-privacy-lite` already claim those paths and a second claim would
  be a **hard build failure** (`PluginError`, exit 1). The accepted cost is a
  possible double entry on a combined image.
- Two plugins claiming the same **CGI** is only a stderr warning, never
  fatal.

### 9.4 The preview page shows a PTZ joystick on a camera with no motors

Stock `S48webui-config` reports `device.motors=true` whenever
`/etc/thingino.json` merely *has* a `motors` key — and the common config
ships a disabled placeholder on every board. The timps package installs its
own `S48webui-config` to fix that. If a non-PTZ camera shows the joystick,
that fix did not land (see §9.2).

### 9.5 Buttons do nothing / the page cannot talk to the daemon

The WebUI reaches timps through `/control`. Check, in order:

1. `curl http://127.0.0.1:8880/control` **on the camera** — loopback bypasses
   auth, so this must work.
2. From a browser on the LAN it needs the token. `x/timps-token.cgi` is what
   supplies it to the page; if that CGI is missing (§9.2) every control call
   fails.
3. The preview page and timps are on **different ports**, so CORS is in play.
   timps sends `Access-Control-Allow-Origin` on every 2xx/4xx answer and on
   the `OPTIONS` preflight — but **not** on the generic `404 not found` and
   (before the fix) not on the early connection-cap rejection. A "CORS error"
   in the console can therefore really be a 404 or a 503.

---

## 10. PTZ interplay (thingino-motors)

**timps does not drive motors.** There is no PTZ code in `src/`. Pan/tilt
comes from the separate `thingino-motors` package (`/usr/bin/motors`, the
`S59motor` init script and a kernel module), and the WebUI joystick talks to
that, not to timps. So a "PTZ not working" report is almost never a timps
problem — but timps is involved in three ways.

**1. The joystick appears on a camera without motors.** See §9.4.

**2. "The camera moves but I see it late."** Measured on a Wuuk Y0510 / T31
(`dev_notes/PTZ_LATENCY_2026-08-29.md`), all four streams open
simultaneously, n = 24:

| Stream | mean | median | min | max |
| --- | --- | --- | --- | --- |
| RTSP main (ch0) | 588 ms | 541 ms | 386 ms | 1049 ms |
| RTSP sub (ch1) | 1220 ms | 1279 ms | 799 ms | 1604 ms |
| HTTP fMP4 | 690 ms | 548 ms | 360 ms | 3668 ms |
| HTTP MJPEG | 501 ms | 501 ms | 368 ms | 639 ms |

`motors -b` (the on-device "motor is moving" flag) flips at a mean of 71 ms,
so most of the rest is the sensor → ISP → encode → network → decode
pipeline. **The sub-stream is consistently ~700 ms slower than the main
stream** (B-frames ruled out; deeper encoder buffering at the low bitrate is
the working hypothesis, *not verified*). If a user complains about joystick
lag while watching a substream preview, moving them to the main stream or to
MJPEG is the cheap fix. Note the caveat in that document: an external NVR
(Frigate) may have been holding a fifth session open during the measurement,
and RTSP latency is sensitive to the consumer mix.

**3. Command-line gotcha:** `motors -x <n> -y <n>` alone **does nothing** —
it needs the `-d` direction verb, e.g. `motors -d h -x 2630 -y 0`.

**4. Do not restart the motor module while the camera is live.** A
`modprobe -r` / reload of the motor module on a running camera has been
observed to produce a kernel Oops. Use a full `reboot` for motor
configuration changes rather than `S59motor restart`.

**5. `invert_x` / `invert_y` double-toggle.** A suspected upstream bug in
`S59motor` where the two settings toggle each other; the report is drafted
but **not yet confirmed on hardware** — treat as **(unverified)**.

---

## 11. Build, flash, OTA

All paths here are in the thingino firmware tree, not in the timps repo.

### 11.1 "Feature X does not exist on my camera"

Distinguish **compiled out** from **turned off** before anything else:

```sh
curl -s http://127.0.0.1:8880/control | head -c 2000    # caps, *.available
curl -s 'http://127.0.0.1:8880/control?fields=1'        # every POST-able key name
```

Kconfig symbols in `package/timps/Config.in` and their `USE_*` flags, with
the **package defaults** (which differ from the bare `Makefile` defaults):

| Kconfig | Default | `USE_*` | What disappears at 0 |
| --- | --- | --- | --- |
| `BR2_PACKAGE_TIMPS_FAAC` | y | `USE_FAAC` | AAC → no audio in the browser preview, in SRT, or in recordings |
| `…_CONTROL` | y | `USE_CONTROL` | `/control` and the `?token=` auth path |
| `…_DAYNIGHT` | y | `USE_DAYNIGHT` | the day/night thread |
| `…_RECORD` | y | `USE_RECORD` | recording (`caps.record.available = 0`), ~11 KB |
| `…_TIMELAPSE` | y | `USE_TIMELAPSE` | timelapse, ~4 KB |
| `…_TLS` | y | `USE_TLS` | HTTPS + RTSPS |
| `…_WEBRTC` | y (needs TLS + CONTROL) | `USE_WEBRTC` | `/webrtc/whep` |
| `…_SRT` | **n** | `USE_SRT` | SRT output |
| `…_OSD_HINTING` | **n** | `USE_OSD_HINTING` | OSD autohinting (~2.1 KB) |
| `…_BACKCHANNEL` | **n** | `USE_BACKCHANNEL` | ONVIF backchannel, and the AO pipeline |
| `…_BC_AAC` | **n** | `USE_BC_AAC` | AAC backchannel decode |
| `…_BC_WS` | y **if** `…_TLS` | `USE_BC_WS` | `/talk` |
| `…_PLAY` | **n** | `USE_PLAY` | the `/usr/sbin/play` queue |
| `…_PLAY_OPUS` | **n** | `USE_PLAY_OPUS` | Opus playback |
| `…_STREAM_OPUS` | **n** | `USE_STREAM_OPUS` | Opus as an RTSP codec |
| `…_DIAG_TOOLS` | **n** | — | `/usr/bin/timps-{selftest,logcat-ship,dn-isp-log}` |

`…_ROTATE` (`USE_ROTATE`, default n) existed up to v1.12.0; since
v1.12.1 rotation is always built.

`USE_TRACE` has **no Kconfig symbol on purpose** — it is
`make … TIMPS_TRACE=1 rebuild-timps` only, and the daemon announces it
loudly: `send-pipeline tracing ENABLED (mask=0x… ) threshold=<N>ms - debug
only`. Leave it off in normal operation.

### 11.2 Two streamers, or the wrong streamer

The streamer is a Kconfig **choice** in
`package/thingino-streamer/Config.in` (`_NONE`, `_PRUDYNT`, `_RAPTOR`,
`_STRERO`, `_TIMPS`), so **two streamers cannot be enabled at once** — the
old "conflicts with prudynt-t" caveat is gone. The real hazards are leftovers:

- **`thingino-daynightd` survives a switch to timps.** It is selected only by
  the prudynt choice and has no `depends on` of its own, so a stale `=y`
  survives `olddefconfig`. Two day/night engines then fight over the IR-cut
  filter. `timps.mk` installs a `TIMPS_DISABLE_DAYNIGHTD` finalize hook that
  globs `rm -f /etc/init.d/*daynightd /etc/init.d/*dusk2dawn` — note it had
  to become a glob after a 2.0.0 rename (`S97daynightd` → `S10daynightd`)
  silently broke the old literal name.
- **The inverse:** on a clean timps image `/usr/sbin/{daynight,ircut,light}`
  are not built at all — they live in `thingino-daynightd/files/`. The
  recorded incident (cam-01, T31/SC4336P, 2026-08-12) is exactly the
  purple-image case from §3.2: **every `switch_cmd` invocation failed with
  `rc=127`, the IR-cut filter was never removed, total gain climbed from
  3500 to 22000+ over minutes, and the image went purple/IR-tinted.**
  `timps.mk` now installs those three scripts from the daynightd package's
  own `files/`. If a user's log shows `'<cmd> <arg>' failed (rc=…) - is the
  script installed?`, check `ls -l /usr/sbin/daynight /usr/sbin/ircut`.
- A stale `S96onvif_discovery` from another streamer makes ONVIF credentials
  come back empty, because the raptor/prudynt copy builds `/etc/onvif.json`
  from `raptorctl`. timps ships a replacement that reads `/etc/timps.conf`
  instead — but **it is not installed unconditionally**. It comes from a
  target-finalize hook (`TIMPS_INSTALL_ONVIF_DISCOVERY`) that **probes the
  target** and installs only if `usr/sbin/wsd_simple_server`,
  `var/www/onvif/onvif.cgi` or an existing `S96onvif_discovery` is there.
  Deliberately *not* gated on `BR2_PACKAGE_THINGINO_ONVIF` (which is often
  "not set" on images that do have ONVIF), but on a genuinely ONVIF-free image
  nothing is shipped at all.
  At **run** time the script also exits early: with `/run/portal_mode` present
  it prints `Disabled` and **exits 1**. When the default gateway does not answer
  a 1-second ping yet (slow WiFi association: the DHCP lease lands after rcS
  has passed S96), it logs `No reachable gateway yet, retrying in the
  background` and re-runs itself once the gateway answers, for up to 10 min;
  only then does it log `Disabled: no reachable gateway`. Before firmware
  `cf463ffc3` it gave up immediately, leaving `wsd_simple_server` down and
  `/etc/onvif.json` at the image's template values until the next reboot.
- **Building from a bare worktree without `THINGINO_USER_DIR`** silently
  regenerates `.config` from the board defconfig — which for most boards
  defaults to **PRUDYNT**, not timps.

### 11.3 A change to `.config` disappeared

Three mechanisms, all in the firmware `Makefile`:

1. `force-config` starts with `rm -rvf $(OUTPUT_DIR)/.config`. **Manual edits
   are deleted, not merged.**
2. `rebuild-%` depends on `force-config`, so **`make rebuild-timps`
   regenerates `.config` first** — the most common way people lose a
   hand-edit.
3. `check-config` regenerates whenever any config input file is newer than
   `.config`. A manual edit updates `.config`'s mtime and therefore
   *suppresses* regeneration — until the next time an input file is touched,
   at which point the edit vanishes with no warning.

**Per-camera settings belong in `user/<camera>/local.fragment`** (or
`user/common/local.fragment`, or `user/<camera>/<IP>/local.fragment` when
`IP=` is set). They are concatenated onto `.config` in that order, before
`olddefconfig`. Note the fragment loop uses plain `cat`, so **template
variables such as `$(SOC_FAMILY)` are NOT substituted in a user
`local.fragment`** (unlike the `# FRAG:` fragments and the camera defconfig).
`$(OUTPUT_DIR)/.config_original` is the pre-`olddefconfig` snapshot — use it
to see what `olddefconfig` dropped.

Kconfig can also drop things silently: a **recursive dependency** (a `select`
that loops back into a `choice` default) makes kconfig ignore the involved
defaults *without an error*, and in one reproduced case `olddefconfig` even
flipped `BR2_PACKAGE_THINGINO_UHTTPD_TLS_MBEDTLS` to "not set". This is why
`TIMPS_WEBRTC` and `TIMPS_BC_WS` use `depends on` rather than re-`select`ing
mbedTLS.

### 11.4 "I rebuilt but the camera still runs the old binary"

- Use `make CAMERA=… IP=… rebuild-timps`. `<pkg>-dirclean <pkg>` alone is
  **not** enough: `rebuild-<pkg>` also does `<pkg>-reinstall` and
  `target-finalize`, and those two were the actual gap.
- Do **not** `rm -rf` the output directory first — a source-only change needs
  only `rebuild-timps` on the *existing* output dir.
- `images/rootfs.squashfs` is **not** rebuilt when only a package changed
  (the Makefile's `ROOTFS_BIN: KERNEL_BIN` dependency does not track package
  changes). `rm -f images/rootfs.squashfs` before rebuilding to force it.
- **`GET /control`'s `version` can lie.** `timps.mk` computes `VERSION=` by
  running `git describe` against `TIMPS_OVERRIDE_SRCDIR` at parse time
  (Buildroot's rsync strips `.git` from the copy). If the override dir is not
  a git checkout, the binary reports the **pinned tag**, not your working
  tree. There is a recorded 2026-08 incident where `fw_ota.sh` reported
  "flashed successfully" on cameras whose `/usr/bin/timpsd` had demonstrably
  not changed.
- A targeted `rebuild-timps` / rootfs-squashfs shortcut **skips
  target-finalize**, which silently reverts live overlay edits to
  `thingino.json` / `timps.conf`. Verify `$(O)/target/etc/*`, not just the
  package binary.

### 11.5 Flash, partitions and OTA

- **The rootfs partition is not a fixed size.** It is cut to fit the image at
  U-Boot build time (`ROOTFS_SIZE_ALIGNED = round_up(size, 64 KiB)`), and the
  data partition gets whatever is left. A camera's "5120k rootfs" is the
  imprint of whatever image was on it the last time a **full** flash laid the
  partitions down — **not** a hardware limit. Before optimising an image for
  size, check what created the partition it has to fit.
- **The pack-time size checks are `printf` only. None of them is fatal** —
  the build exits 0 with an oversize image. Worse, `ROOTFS PARTITION
  OVERFLOW` is arithmetically **unreachable**, because the partition size is
  *defined* as the aligned binary size. The checks that can actually fire are
  `DATA PARTITION OVERFLOW`, `DATA PARTITION TOO SMALL FOR JFFS2` and
  `OVERSIZE`.
- **Always flash with `make ota`, never `ota-rootfs`, after a from-scratch
  build.** `ota-rootfs` refuses an oversized rootfs ("bigger than /dev/mtd4")
  only *after* it has already freed overlay space and remounted `/`
  read-only, and it writes the **data partition with no size check at all**.
  Measured 2026-08-20: a 10158080-byte `data.jffs2` was pushed at a camera
  whose data partition is 9280k — 655360 bytes too large. A
  `-m rootfs` after a from-scratch build has overflowed the data partition
  and broken SSH badly enough to need a physical power-cycle.
- **Flashing the rootfs replaces `/etc/timps.conf`.** Any switch set by hand
  on the camera is gone. `/etc/timps.conf` *is* in `overlay/etc/cfg-backup.list`,
  but the backup is only taken when `-B` is passed — `ota-upgrade` does,
  `ota-rootfs` / `ota-full` / `ota-kernel` / `ota-uboot` do **not**. The
  backup must also fit **one 64 KB erase block**.
- **squashfs rounds to 4096-byte blocks.** Below 4096 bytes the packed image
  cannot see a change at all — 39.4 KB of uncompressed JS removed bought
  exactly 4096 bytes. Do not size cleanups off `du`.
- `libstdc++.so.6.0.35` is 2130 KB, the single largest file. The
  `BR2_PACKAGE_TIMPS_DROP_LIBSTDCPP` option removes it only when a
  `readelf -d` sweep finds no user — but **that option is nested inside the
  WebUI+CONTROL block in `timps.mk`, so on an image without the WebUI (or
  with `TIMPS_CONTROL=n`) it silently does nothing.**
- **`libgcc_s.so.1` must stay.** uClibc `dlopen()`s it for `pthread_cancel`
  stack unwinding and there is no `DT_NEEDED` entry, so a link-time
  dependency scan proves nothing.
- On a 5 MB rootfs, **SRT and the audio filters are mutually exclusive**. With
  `libaudioProcess.so` stubbed out, `IMP_AI_EnableAec` fails, timps logs one
  WARN and carries on — a silent loss of `aec`, `ns`, `agc` and `high_pass`.

### 11.6 The init script

`/etc/init.d/S95timps` (runlevel 95 — after uhttpd's `S02ssl` and
`S48webui-config`, before `S96onvif_discovery`):

- It starts `timpsd` with `start-stop-daemon -S -b -m -p /var/run/timpsd.pid
  -x /usr/bin/timpsd -- -c /etc/timps.conf`. `timpsd` itself never forks; the
  `-b` is what backgrounds it. **There is no log redirection** — syslog is the
  only log.
- It provisions TLS certificates *before* starting the daemon, preferring
  symlinks to uhttpd's `/etc/ssl/certs/uhttpd.crt` + key so that both ports
  present the **same identity** (see §8.5), and falling back to
  `generate-timps-tls-certs.sh`. If the `ln -sf` fails it removes **both**
  paths (a half-made link would leave timpsd with a cert and no key) and logs
  `TLS: could not link …` / `TLS cert generation failed: …` through
  `logger -t timps` — i.e. under the tag **`timps`, not `timpsd`**, so a
  `logread | grep timpsd` misses them.
- **Regenerating the certificate: check what you are deleting first.** On a
  WebUI image `/etc/ssl/certs/timps.crt` and `/etc/ssl/private/timps.key` are
  normally **symlinks onto uhttpd's pair**. Deleting the *links* is safe —
  `ensure_tls_certs()` re-creates them on the next start. Deleting the
  *targets* (`uhttpd.crt` / `uhttpd.key`) takes **the WebUI** down with timps
  until uhttpd's own `S02ssl` regenerates them, which happens at boot, not
  immediately. `ls -l` before `rm`.
- **It only provisions a certificate when one of `http.https`, `rtsp.tls` or
  `webrtc.enabled` is *uncommented* in `/etc/timps.conf`.** On an image built
  with `TIMPS_TLS=y` + `TIMPS_WEBRTC=y` but **without**
  `BR2_PACKAGE_THINGINO_UHTTPD_TLS=y`, none of those lines is uncommented by
  the build-time `sed`, so no certificate is generated — and WHEP is compiled
  in, runtime-enabled, and dead with
  `webrtc.enabled=1 but no usable DTLS certificate`. **(Read from the
  sources; not confirmed end-to-end on a built image.)**
- **`wait_stop()` waits ~5 s.** It checks once whether busybox `usleep`
  works and loops 50 × 100 ms with it, 5 × `sleep 1` without it. Firmware
  before 2026-09-19 looped 50 times over `usleep 100000 2>/dev/null || sleep 1`,
  i.e. **50 s** without `usleep`: a `S95timps stop` that hangs for the better
  part of a minute on such an image is this, not a wedged daemon.
- **`stop` keeps the pidfile until timpsd is gone.** When the first
  `wait_stop` times out it sends `SIGKILL` (releasing the `/run/timps.lock`
  flock) and removes the pidfile only after the process exited; otherwise it
  prints `timpsd still stopping...` and `restart` keeps waiting. Firmware
  before 2026-09-19 deleted the pidfile unconditionally, so `restart` could
  start on top of a still-exiting instance; the singleton `flock` then refused
  the **new** process (`another timpsd instance already holds …`, exit 1),
  leaving the camera dark. On such an image, stop, wait, and start as two
  separate commands, or reboot.
- Images from v1.10.0 until 2026-11-21 ran `timpsd --check-libs` before
  the start; current images start `timpsd` directly, and a daemon whose libimp
  does not fit exits 78/79 itself — §1.11.
- `/etc/timps.conf` is installed at **build time**; there is no
  `timps.conf.example` and no first-boot seeding, despite what
  `package/timps/README.md` still says.

### 11.7 Upgrade targets — "upgrade to ≥ vX"

Latest release in `CHANGELOG.md` is **1.13.4 (2026-12-05)**. The table
below stops at 1.9.28; for a fix after that, the "since vX" mark in this
file or the `CHANGELOG.md` heading the entry sits under is the upgrade target,
and "since v1.14.0" means not released yet. Two caveats before
quoting a released version at a user:

- `CHANGELOG.md` **jumps from `[1.2.0]` to `[1.5.0]`**. The 1.3.x/1.4.x fixes
  are documented only in `dev_notes/RELEASE_v1.3.4.md`, `RELEASE_v1.3.5.md`,
  `RELEASE_v1.4.4.md`, `RELEASE_v1.4.5.md`, `RELEASE_v1.4.6.md`.
- There is **no `1.9.4` and no `1.9.7` heading**. Never name those as targets.

| The complaint | Upgrade to ≥ |
| --- | --- |
| RTSP/HTTP advertise a **permanently silent audio track** | **1.3.5** |
| **Crash when toggling `audio.agc` / `ns` / `high_pass`** live | **1.4.5** (1.4.4 only mitigated it) |
| ONVIF fails to start / port clash on 8080 | **1.5.0** (default `http.port` moved to **8880**) |
| A played sound file is **cut short at the end** | **1.6.0** |
| **Sub-stream delivers zero video forever** after one large IDR | **1.6.1** |
| **Video stops after hours**, only a restart fixes it | **1.6.2** |
| **Browser preview lags 1–3 s**, worst during PTZ | **1.6.3** |
| **`/snapshot.jpg` returns "no frame"**, MJPEG/preview go dark | **1.6.4** |
| A rotation outside the safe envelope **took the whole pipeline down** | **1.7.0** |
| **False night latch after a reflash into daylight** | **1.7.1** |
| **Overnight day/night flap loop** | **1.7.4** |
| **Stuck in night (or day) after a reboot, zero log output** | **1.7.5** |
| **Motion silently stalls forever**; immortal RTSP sessions; HTTP/SRT spin on an encoder stall; `record.post_roll_s=0` recorded nothing | **1.7.6** |
| **"The IR-cut clicking at night is annoying"** (8–12 flips/night); IR-reflection flip loop | **1.7.7**, properly **1.9.1** |
| **`rc_mode=fixqp` crashed the streamer**; `min_qp`/`max_qp` had no effect on T31/C100/T40/T41; `vbr`/`smart` silently ran as CBR on classic SoCs; `codec=h265` on T10/T20 streamed H.264 **mislabelled as H.265**; `jpeg.quality` had no effect on classic SoCs | **1.8.1** |
| **Double-instance ISP collision** → zero video + endless watchdog recovery; snapshot "no frame" on a refused rotation; recordings/SDP/`/control` advertising **swapped W/H** | **1.8.0** |
| mpv "No video PTS!"; seconds of **A/V skew on a fresh `/stream.mp4`**; preview stayed dead after a backgrounded tab | **1.8.2** |
| **hflip/vflip not taking effect at boot** on T23 | **1.8.3**; with stream 1 on **1.13.3** |
| **hflip/vflip/running_mode silently reverting hours after boot** | **1.8.4** |
| Timeline jumps every 15–25 s (mpv, ffmpeg — RTCP SR mapping). *"mpv self-pauses" is **(unverified)**: the 1.8.5 entry documents the timeline jump only.* | **1.8.5** |
| **IR video in broad daylight for hours**; **`videoN.gop` ran at DOUBLE the configured value on T31/C100/T40/T41**; rotated stream ran at double fps; fMP4 corrupted after a queue eviction | **1.9.0** |
| Slow-loris shapes in the **TLS handshake and the WebSocket frame read** (`tls.c`, `ws.c`) — a timeout a successful read renewed rather than spent. *An "RTSP slowloris" fix at 1.9.0 is **(unverified)**; the CHANGELOG records this class under 1.9.8 and not for RTSP.* | **1.9.8** |
| Stuck in night on a board with **no gain ceilings**; flapping 8–12× an evening on a dim room; **`libstdc++.so.6` (2.1 MB) on every SRT build** | **1.9.1** |
| **Half an hour of black-and-white in daylight while `/control` said "day"** | **1.9.2** |
| **Camera stays down after a restart** on memory-constrained T31s; **rebooted after dark → IR LEDs off all night** | **1.9.3** |
| **iOS Safari "Load failed"** after enabling HTTPS; **fMP4 permanently N s out of sync after a WiFi stall**; a hung `switch_cmd` froze day/night *and* shutdown; TLS warnings blamed the camera's own config | **1.9.5** |
| Camera whose dark rest state *is* an AE clip gets permanently stuck | **1.9.6** |
| **`record.min_free_mb` too high emptied the whole archive**; photosensing sliders silently did nothing; an abandoned probe left the illuminator off; **`record.pre_roll_s` capped at ~one GOP**; UDP backchannel accepted datagrams from any port on the peer's IP | **1.9.8** |
| `teardown: 2 IMP call(s) failed` on **100 % of clean shutdowns**; a keepalive client blocked every other talker forever; connection-cap 503 gave an opaque CORS error | **1.9.9** |
| **Motion hook `ENOMEM` / `timpsd` OOM-killed** on low-RAM boards; sensitivity slider snapped back on every refresh; **T41: no OSD overlay was ever drawn** | **1.9.10** |
| **Preview unusable when the page and the stream are on different schemes** | **1.9.11** (read the hazard in §8.4) |
| A killed tab / WiFi drop **busy-spun a core** on `/talk` (a TLS transport EOF without `close_notify` came back as `EAGAIN` in `ws.c`); **a typo in `http.https`/`rtsp.tls` silently downgraded the transport with no log**. *The specific "pinned the core for 3–10 s" figure is **(unverified)** — the CHANGELOG records the busy-spin, not a duration.* | **1.9.12** |
| WebRTC at all | **1.9.13**, and really **1.9.14** — before that every POST got a 426 and every session was video-only |
| **Timelapse archive wiped** by a huge `keep_days`; **post-power-cut footage pruned first**; motion **pre-roll far shorter than `pre_roll_s`**; recording into **flash with no SD card mounted**; `GET /control` **hanging on a wedged SD/NFS mount**; any web page could drive `/control` through cached Basic/Digest credentials; `osd.vars_file` could render `timps.conf` passwords into the video | **since v1.9.28** — quote that phrasing, not a version number |

Two upgrade side effects to warn about:

- **≥ 1.9.0 halves the keyframe interval on T31/C100/T40/T41.** The GOP bug
  meant those SoCs ran at *double* the configured interval. Cameras now emit
  twice as many keyframes; a user relying on the old behaviour should **raise
  `videoN.gop`**.
- **`audio.gain`'s default churned:** 31 → **15** in 1.9.10 → back to **25**
  in 1.9.14. A volume change across upgrades is usually this.

---

## 12. Log-message dictionary

Every `LOGE` and `LOGW` string in `src/` is listed here, grouped by the
module tag that appears in the log line, plus the few `LOGI` lines users
actually paste (level **I**). Format placeholders (`%d`, `%s`, …) are quoted as
they appear in the source, so a pasted line can be matched by its fixed prefix.

**since v1.10.1** the long messages are terse: subject, values, key
names and a short hint stay in the line, the explanation lives in this table.
An older build logs a longer wording; match it by its first words or values.

Reading a timps log line: `<level> <MOD> <message>`. Get the log with
`logread | grep -i timps`; the daemon is backgrounded by the init script so
**stderr is discarded** and syslog is the only sink (`general.syslog`
defaults to on). `GET /control`'s `last_errors` holds a recent slice, which
matters because the 64 KB syslog ring recycles within hours.

To raise detail for one subsystem without drowning the ring:

```sh
curl -s -X POST -H "X-Timps-Token: $T" http://<cam>:8880/control \
     -d '{"general":{"debug_modules":"daynight"}}'
```

### 12.1 `MAIN` (`src/main.c`)

| Message pattern | Level | Meaning | Action |
| --- | --- | --- | --- |
| `sigaltstack failed (%s) - a stack-overflow fault won't be caught` | W | The alternate signal stack could not be installed. | Cosmetic unless the daemon later dies without a backtrace. |
| `cannot open %s (%s) - proceeding without the single-instance guard` | W | The lock file could not be opened; two instances are now possible. | Check `/run` is writable. |
| `another timpsd instance already holds %s - refusing to start` | E | Single-instance lock held. A second instance re-initialising the ISP would corrupt the first's pipeline. | Stop the other `timpsd`. §1.1 |
| `%s - AGAIN after the recovery reboot, giving up (needs manual intervention)` | E | Bring-up failed again *after* the recovery reboot. | Manual intervention. **Do not keep power-cycling.** §1.2 |
| `%s, but reboot marker %s not writable (%s) - giving up WITHOUT reboot` | E | `/etc` is full or read-only, so no recovery reboot is attempted (a boot loop would be worse). | Fix the rootfs. §1.2 |
| `%s - escalating to ONE reboot before giving up permanently` | E | The camera is about to reboot itself, once. | Wait a minute. §1.2 |
| `reboot() itself failed (%s) - giving up instead` | E | No permission, or a sandboxed init. | Reboot manually. |
| `cannot write token file %s` / `short write on token file %s` | W | `http.token_file` (default `/run/timps.token`) could not be written. | `/run` full or read-only; token auth from the WebUI will fail. §8.1 |
| `no HAL backend available` | E | Built without a usable HAL. | Rebuild. |
| `could not clear the startup-reboot marker %s (%s) - remove it by hand` | W | A **stale** marker will make the next, unrelated failure skip its recovery reboot. | `rm /etc/timps-startup-reboot.flag`. |
| `HAL start failed (%d/%d) - unwinding and retrying in %ds` | E | Encoder/framesource bring-up failed. Budget is 10. | §1.1, §1.2 |
| `HAL init failed - retrying in %ds` | E | ISP/system init failed. Retries forever, backoff 5→60 s. | §1.1 |

### 12.2 `CONFIG` (`src/config.c`)

| Message pattern | Level | Meaning | Action |
| --- | --- | --- | --- |
| `rotation %d invalid -> 0` | W | Not 0/90/180/270 (or the legacy 1/2). | Use a valid value. §2.6 |
| `rotation %d unsupported on this SoC -> 0` | W | No 90/270 path here (up to v1.12.0 also: `USE_ROTATE` off). | §2.6 |
| `rotation 180 unsupported on this SoC -> 0 (use image.hflip+image.vflip)` | W | 180 is real only on T40/T41. | `image.hflip = 1` + `image.vflip = 1`. |
| `codec h265 unsupported on this SoC -> h264` | W | T10/T20/T23 have no H.265 encoder (T23: the SDK marks every H.265 rc struct unsupported). Coerced at parse time so the read-back matches what is emitted. | Use `h264`. |
| `codec h265 needs an OpenIMP with T30 H.265 (OpenIMP_Cap_H265) -> h264` | W | **since v1.12.0.** T30 with OpenIMP: the libimp does not export `OpenIMP_Cap_H265`, so the stream runs H.264. The vendor T30 libimp takes h265 as configured. | Use `h264`, or an OpenIMP with T30 H.265. |
| `audio.codec2 '%s' unsupported (pcmu or off) -> off` | W | `audio.codec2` takes `pcmu` or `off` only — deliberately not defaulting to AAC. | `audio.codec2 = pcmu`. |
| `%s%s = '%s' is not a valid value and was read as %d - that is PLAINTEXT, no TLS. Valid: %s` | W | A typo in `http.https` or `rtsp.tls`. **TLS is off.** | Fix the value (0/1/2). §1.5, §8.4 |
| `daynight.mode: unknown '%s', keeping auto` | W | Valid: `auto`, `schedule` (plus the legacy `sensor`/`time`/`sun`). | |
| `%s%s = '%s' is not a valid value, using -1 (auto). Valid: auto, on, off, -1, 0, 1` | W | **since v1.10.0.** `general.fs_keepalive` with a word it does not know; auto applies. **Since v1.12.0** (default `1`) that turns the keepalive off on every SoC except OpenIMP T23/T40/T41. | Fix the line. |
| `unknown osd item key %s` / `unknown privacy key %s` / `unknown video key %s` / `unknown key %s` | W | The key does not exist in this build. **It is dropped.** **since v1.9.28** `unknown key osd.vars_file` is expected on an old config: the key was removed and the path is fixed at `/tmp/timps_osd.vars`. | Check `GET /control?fields=1`; delete an `osd.vars_file` line. |
| `videoN.max_gop is reserved and IGNORED - the keyframe interval comes from videoN.gop` | W | Compat-only key. | Use `videoN.gop`. §1.6 |
| `osd.hinting is stored but has no effect in this build (compiled without OSD text autohinting)` | W | Built without `USE_OSD_HINTING`. | §1.6 |
| `motion.roi_* is deprecated and IGNORED - use the motion grid` | W | Replaced by the cell grid. | §7.5 |
| `%s is retired and IGNORED (day/night engine of 1.10.1, see docs/ai/config-keys.md)` | W | A day/night key of an earlier engine. | Delete the line. §1.7 |
| `sensor.fps: driver max_fps=%ld, auto capped to %d (set sensor.fps to override)` | I | **since v1.9.19.** `sensor.fps` was left unset and the driver advertised more than the cap (GC2053 reports 40 on a 30 fps mode). The cap is 30, or since v1.9.20 the fastest enabled `videoN.fps` if higher; from v1.9.20 the message reads `sensor.fps: driver %s=%ld, auto capped to %d (set sensor.fps to override)`, `%s` being `max_fps` or `fps`. The cap applies to the autodetected value only. | Nothing, unless more is really wanted — then set `sensor.fps` explicitly. §1.10 |
| `config %s not found, using defaults` | W | No config file. Not fatal. | §1.3 |
| `config: line longer than %zu chars skipped (key \"%.*s\")` | W | **since v1.9.28**. Until v1.9.27 the line read `(starts \"%.40s...\")`, i.e. logged a prefix of the value. A line over ~510 characters is **dropped whole**. | Shorten it. |
| `config: line with an embedded NUL byte skipped (key \"%.*s\")` | W | **since v1.9.28**. The line held a NUL byte (binary junk, a bad editor); it is dropped whole instead of silently truncated. | Rewrite the line. |
| `config: %s has an opening quote but no closing one - keeping the value verbatim, quotes included` | W | Unbalanced quote. | Fix the quoting. |
| `config sensor.model '%s' != loaded driver '%s' - using '%s' (the config value would crash the ISP)` | W | The kernel sensor driver wins. A mismatch would divide by zero in the kernel. | Fix `sensor.model`. §1.8 |
| `config sensor.i2c 0x%02x != loaded driver 0x%02lx - using 0x%02lx` | W | Same for the I²C address. | §1.8 |
| `config_write_keys: %d keys in one call, only the first %d are persisted (%s onwards stays live but unsaved)` | W | Over 64 keys in one persist call. | Split the request. §1.4 |
| `cannot create tmp for %s: %s` / `fdopen tmp failed` | W | The atomic-rewrite temp file could not be created. | Filesystem full or read-only. |
| `read error on %s (%s) - config rewrite aborted, setting live but NOT persisted` | E | **A bad flash block.** The old file is intact; the change is live only. | Take it seriously — the flash is failing. |
| `fsync %s failed: %s` / `rename %s -> %s failed` / `fsync dir %s failed: %s` | W | Durability steps of the atomic rewrite failed. A power cut can lose the change. | Check the filesystem. |
| `config: video%d.imp_chn=%d must equal the stream index (its hub slot) - using %d` | E | **since v1.9.28**. `videoN.imp_chn` doubles as the hub slot; any other value fed another stream's (or the audio) slot. | Remove the key or set it to `N`. |
| `config: jpeg.imp_chn=%d collides with a video stream's channel - using %d (-1: none free, jpeg disabled)` / `config: video%d.jpeg_chn=%d collides with another encoder channel - using %d (...)` | E | **since v1.9.28**. Two encoders on one channel would fail `start()` into the retry/reboot path; the value was moved. | Fix the channel numbers in the file. |
| `video%d: %dx%d -> %dx%d (sensor size; set video%d.width/height to override)` | I | **since v1.10.0.** `videoN.width/height` unset and the sensor is smaller than the default: the stream takes the sensor size instead of upscaling. | Set `videoN.width/height` to keep the old size. |

### 12.3 `CTRL` (`src/control.c`)

| Message pattern | Level | Meaning | Action |
| --- | --- | --- | --- |
| `too many settings in one request, %s not persisted` | W | More than `CTRL_MAX_CHG` = 48 **changed** keys in one POST; the tail is live but unsaved. | Split the request. §1.4 |
| `control_apply_json: OOM` | W | The ~9.6 KB change buffer could not be allocated; the POST answers 503 `oom`. | §5.5 |
| `speaker play: rejected '%s'` | W | The filename failed the path check. | Use a plain path under the sounds directory. |
| `ignoring daynight.mode = '%s' (not auto/schedule)` | W | `daynight.mode` is hand-validated, not table-driven. | Use `auto` or `schedule`. |
| `a /control POST was still applying at shutdown` | W | **since v1.9.28**. Shutdown waited 1 s for an in-flight POST (e.g. a slow config fsync) and gave up. | Only matters if it recurs; the file itself is replaced atomically. |
| `a /control response was still being written at shutdown` | W | **since v1.9.28**. A POST was applied and saved, but its response was not out after 1 s more; the client may report a failure for a change that did land. | Re-read the value with `GET /control` before retrying. |

### 12.4 `HAL_ING` (`src/hal/hal_ingenic.c`) — bring-up and teardown

| Message pattern | Level | Meaning | Action |
| --- | --- | --- | --- |
| `IMP_OSD_SetPoolSize(%d KB) failed - OSD overlays may not composite` | W | The OSD memory pool could not be sized. | On T41 this used to mean no overlay was ever drawn — upgrade to ≥ 1.9.10. |
| `IMP_ISP_Open failed` | E | The ISP device could not be opened. | Another instance? §1.1 |
| `IMP_ISP_AddSensor failed (sensor=%s)` | E | The named sensor is not the loaded driver. | §1.8 |
| `IMP_ISP_EnableSensor failed (sensor=%s)` | E | Sensor power-up failed. | Check the sensor `.ko` and wiring. |
| `IMP_System_Init failed after %d tries` | E | The vendor system layer never came up. | Usually rmem still held by a previous instance. §1.2 |
| `IMP_System_Init busy, retry %d/5 in 1s (ISP still releasing?)` | W | Previous instance's rmem not yet released. | Normally clears itself. |
| `IMP_ISP_EnableTuning failed - image tuning unavailable` | W | **No `image.*` key will do anything this run.** | Restart. §3.8 |
| `sensor fps: requested %d, driver holds %u/%u, set rc=%d` | I | **since v1.9.19.** The sensor driver accepted the rate and reads it back unchanged. One line per bring-up. | Nothing. §1.10 |
| `sensor fps: requested %d, driver holds %u/%u (%.2f), set rc=%d` | W | **since v1.9.19.** The set call failed (`rc != 0`) or the driver holds a **different** rate than was asked for. The rate the driver holds is the real one; `GET /control` keeps echoing the request. | Set `sensor.fps` to what the driver will hold, or accept it. Not a config error if it persists. §1.10 |
| `sensor fps: requested %d, set rc=%d, readback unavailable (rc=%d)` | W | **since v1.9.19.** `IMP_ISP_Tuning_GetSensorFPS` failed or reported a zero denominator (the getter is called on every supported SoC). The set call may well have worked; only the verification is missing. | Driver-specific; not a config error. §1.10 |
| `cannot read isp_ch0_pre_dequeue_time - assuming the pre-dequeue one-buffer schedule is active on framechan0` | W | T31 only: the module parameter could not be read, so `nrVBs` is forced to 1. | Cosmetic. |
| `chn0: buffers=%d but isp_ch0_pre_dequeue_time=%d forces one buffer - EnableChn will fail` | W | T31 with `isp_ch0_pre_dequeue_time > 0` **and** an explicit `videoN.buffers`: the driver forces a one-buffer schedule on framechan0 (dmesg: `one buffer schedule`) unless pre-dequeue is disabled at the driver. | **Delete the `videoN.buffers` line** (see §13). The real fps lever is removing `BR2_ISP_CH0_PRE_DEQUEUE_TIME` from the board defconfig — measured 13.5 → 24.9 fps. |
| `framesource %d: EnableChn failed (attempt %d)` | E | **since v1.9.28**. Until v1.9.27 `framesource %d: EnableChn failed%s` (`%s` = ` (retry)`), logged on every attempt. The framesource channel would not enable. Logged on the 1st and every 20th attempt. | See the line above; also §2.2. |
| `framesource %d: %d reference(s) still held at teardown` | W | Subscriber accounting leak at shutdown. | Report as a bug. |
| `framesource %d enabled` / `framesource %d disabled (idle)` | I | A real `EnableChn`/`DisableChn` edge. On-demand: per wake (client, snapshot, timelapse shot, latch kick). With `general.fs_keepalive` on: `enabled` once per start, `disabled (idle)` never. | Nothing; see §2.1. |
| `framesource keepalive %s (general.fs_keepalive=%d%s)` | I | **since v1.10.0.** Once per start: `on`/`off`, the raw value, `, auto` when it was `-1`. With the default (since v1.12.0): `on (general.fs_keepalive=1)`. | `off` without `general.fs_keepalive = 0` in the file → a typo (auto) or an explicit `-1`; §2.1. |
| `FS_CreateChn %d` / `FS_SetChnAttr %d failed` | E | Framesource geometry rejected. | Check `videoN.width`/`height` against the sensor. |
| `FS_SetI2dAttr %d failed (rotation may stay inactive)` | W | T40/T41 belt-and-braces rotation call. | §2.6 |
| `Encoder_CreateGroup %d failed` / `Encoder_CreateChn %d` / `Encoder_RegisterChn %d to group %d failed` | E | Encoder bring-up failed. | Check resolution, codec and `rc_mode` against the SoC. |
| `IMP_Encoder_SetDefaultParam(chn%d) failed - the attr struct below is only partly filled; CreateChn will likely reject it` | W | Precedes a `CreateChn` failure. | Same. |
| `Bind fs%d->osd%d failed` / `Bind osd%d->enc%d failed` / `Bind fs%d->enc%d failed` / `JPEG Bind fs%d->enc%d failed` | E | Pipeline binding failed. | §2.2 |
| `video chn%d thread create failed` / `audio thread create failed` / `jpeg chn%d thread create failed (channel kept for teardown)` | E | Out of memory or thread limits. | §5.5 |
| `video pipeline bring-up failed - tearing down partial state` | E | The summary line; the real cause is the LOGE above it. | §2.2 |
| `%s: %d IMP call(s) failed (first: %s) - the next start may fail ISP init` | W | Teardown did not fully clean up. | Expect a rocky next start; a reboot cures it. |
| `dedicated JPEG channel unavailable` | W | The standalone JPEG channel could not be created. | Use `videoN.jpeg` instead of `jpeg.enabled`. |
| `JPEG CreateChn %d failed` / `JPEG CreateGroup %d failed` / `JPEG RegisterChn %d failed` / `JPEG RegisterChn %d to group %d failed` | E | JPEG channel bring-up failed. | Check `jpeg.width`/`height`/`imp_chn`. |

### 12.5 `HAL_ING` — encoder, rate control, frames

| Message pattern | Level | Meaning | Action |
| --- | --- | --- | --- |
| `videoN.min_qp (%d) > max_qp (%d) - programming %d..%d` | W | Swapped. timps orders them rather than letting the SDK ignore both. | Fix the config. |
| `rc_mode capped_vbr/capped_quality has no classic-SoC equivalent -> using vbr` | W | Classic SoCs (T10–T30) have no capped modes. | §2.4 |
| `rc_mode smart has no new-API equivalent -> using capped_quality` | W | T31/C100/T40/T41 have no `smart`. | §2.4 |
| `encoder chn%d: ~%lu KB IDR at %d kbps/%d fps, AU buffer %d KB - lower videoN.bitrate` | W | **The livelock warning.** | Lower `videoN.bitrate`. §2.3 |
| `first JPEG chn%d: wanted at %d.%03d s, StartRecvPic +%d ms, published +%d ms (frame age %d ms, %d poll misses, %zu B)` | I | **Since v1.13.5.** Logged once per start: the first JPEG after start, times from the first request (monotonic clock). `frame age` is how long the captured frame waited for the encoder; on a T30 1080p it grows with the JPEG size. | None; start-up timing. |
| `videoN.quality_lvl/change_pos/fluc_lvl: no equivalent field in this SoC's encoder API - values ignored` | W | Classic-SoC knobs on a new-API SoC. | §1.6 |
| `videoN.i_bias_lvl: this SoC's SDK has no IMP_Encoder_SetChnQpIPDelta - value ignored` | W | T40/T41. | §1.6 |
| `Encoder_SetChnQpBounds %d (%d..%d) failed - using SDK default range` | W | The SoC refused the QP bounds. | |
| `Encoder_SetChnQpIPDelta %d (%d) failed - using SDK default` | W | Same for the I/P QP delta. | |
| `chn%d: StartRecvPic failed (attempt %d)` / `jpeg chn%d: StartRecvPic failed (attempt %d)` | E | The encoder would not start receiving. | §2.2 |
| `chn%d: PollingStream idle (rc=%d, miss#%d) - encoder emits no frames` | W | Watchdog window with no output. | §2.2 |
| `chn%d: encoder dead after %d consecutive misses - forcing a framesource disable/enable cycle to recover (recovery attempt %d/%d)` | E | Automatic recovery, max 5. | §2.2 |
| `chn%d: %d forced-recovery cycles without a frame - exiting` | E | The encoder/ISP is not coming back on its own. **The process exits and nothing restarts it.** | §2.2 |
| `chn%d: StartRecvPic kept failing for %d attempts - exiting` | E | **since v1.9.28**. Same give-up, reached when the encoder never even starts (~25 s of failed starts with a client attached). **The process exits and nothing restarts it.** | §2.2 |
| `jpeg chn%d: PollingStream idle (miss#%d) - encoder emits no frames` | W | Same on the JPEG channel. | |
| `jpeg chn%d: encoder dead after %d consecutive misses - %s to recover (recovery attempt %d/%d)` | E | JPEG recovery, max 5 (`MS_JPEG_WATCHDOG_MAX_RECOVERIES`). `%s` is `forcing a framesource disable/enable cycle`, or **since v1.10.0** with a kept FrameSource (`general.fs_keepalive` on) `restarting the encoder (framesource kept alive)`. | |
| `jpeg chn%d: no frame %d ms after start - recycling the %s (%d/%d)` | W | The JPEG cold-start recovery (`MS_JPEG_COLD_STALL_US`): `framesource`, or `encoder (framesource kept alive)` with the keepalive on. | §2.2 |
| `jpeg chn%d: %d forced-recovery cycles without a frame - giving up on this channel` | E | **JPEG only** is disabled; video survives. | Restart to get snapshots back. |
| `chn%d: GetStream failed after PollingStream OK (#%d)` / `jpeg chn%d: GetStream failed after PollingStream OK (#%d)` | W | Transient SDK hiccup; 1st and every 20th of a streak. | Ignore unless constant. |
| `chn%d: AU exceeds max buffer (need=%zu, max=%d, packCount=%u) - dropping frame (%u dropped so far)` | W | An access unit over `MS_AU_BUF_MAX` (1 MB; 2 MiB + 64 KiB on T23 builds). Deliberately **no** IDR is forced — that was the historical permanent-stall bug. | §2.3. On T23 at 1080p this is expected at stock defaults; the proven lever is raising `video0.min_qp`. Under `fixqp`: raise `videoN.qp`. |
| `chn%d: no memory for AU packet (need=%zu) - dropping frame` / `chn%d: AU assembly overflow (cap=%zu, need=%zu, packCount=%u) - dropping frame` | W | OOM / assembly overflow. | §5.5 |
| `chn%d: JPEG exceeds max buffer (need=%zu, max=%d) - dropping frame` / `chn%d: no memory for JPEG packet (need=%zu) - dropping frame` / `chn%d: JPEG assembly overflow (cap=%zu, need=%zu) - dropping frame` | W | Same for JPEG (`MS_JPEG_BUF_MAX` 1 MB). | |
| `jpeg chn%d: empty stream (packCount=%u) - dropping frame (%d)` | W | The SDK returned a zero-pack stream. | |
| `snapshot %s: %s` | W | Writing the periodic snapshot file failed. | Check `jpeg.snapshot_path`. |
| `jpeg.quality=%d not applied on T10, SDK default kept` | W | T10 special case, mirroring prudynt-t: custom quantization tables are known to degrade JPEG quality there. | Nothing to do. |
| `IMP_Encoder_SetJpegeQl(chn%d,q%d) failed (JPEG left at default)` | W | The quantization table was rejected. | |
| `live rc change on an H265 stream: the classic SDK's SetChnAttrRcMode is H264-only - applies on restart` | W | **H.265 rate control is restart-only on T21** (once per start). **Since v1.12.0** a T30 H.265 stream takes live rc keys at once and never logs this. | Restart. §2.5 |
| `Encoder_SetMbRC %d (%d) failed` | W | **since v1.12.0.** T20: the libimp refused `videoN.mbrc` for this channel (channel, value); the encoder keeps the libimp default (on). | Check the libimp; the stream still runs. |
| `SetChnAttrRcMode chn%d failed - value applies on restart` | W | Live rc refused. | §2.5 |
| `SetChnBitRate chn%d failed - value applies on restart` | W | Live bitrate refused. | §2.5 |
| `SetChnQpBounds chn%d failed - value applies on restart` | W | Live QP bounds refused. | §2.5 |
| `SetChnQpIPDelta chn%d failed - value applies on restart` | W | Live I/P delta refused. | §2.5 |
| `SetChnAttrRcMode chn%d (fixqp qp) failed - value applies on restart` | W | Live fixed-QP refused. | §2.5 |

> **Encoder telemetry needs a client.** `encoder.<n>.rc` reflects the
> encoder's *live* rate-control state, which only refreshes when the channel
> actually encodes. On a camera nobody is watching, a live `min_qp`/`max_qp`/
> `bitrate` POST reads back frozen **forever** and looks like a failed apply.
> Measured on a T41LQ: 2 s of RTSP and the readback followed immediately,
> every time. **Always attach a client before trusting an encoder readback.**

### 12.6 `HAL_ING` — rotation (FrameSource rotate)

| Message pattern | Level | Meaning | Action |
| --- | --- | --- | --- |
| `video%d: refusing FS-rotate %dx%d not %d-aligned - stream will run UNROTATED` | W | T31 needs 64-aligned geometry, T10/T20/T21/T23/T30 16-aligned (T23/T30: or the alignment the OpenIMP reports, rounded up to a power of two). | §2.6 |
| `video%d: refusing FS-rotate %dx%d@%d exceeds FS-rotate cap (%s) - stream will run UNROTATED` | W | Past the cap: T31 1280x704 at 15 fps; T10/T20/T21 704x576 whatever the libimp reports; T23/T30 the OpenIMP limits (`the limits this OpenIMP reports`, currently 1280x720), 704x576 without them. `this OpenIMP does not rotate this channel` = the OpenIMP reports no limits for it. | §2.6 |
| `video%d: FS-rotate refused on the main stream (sub streams only) - UNROTATED` | W | **since v1.10.0.** T10/T20/T21: `video0` is never rotated. T23/T30: not unless the OpenIMP reports limits for it. | §2.6 |
| `video%d: FS-rotate enable (SetChnRotate) failed - disabling rotation for this stream, bringing it up UNROTATED` | W | T31: the SDK call failed. | §2.6 |
| `video%d: SetChnRotate is an OpenIMP stub - UNROTATED (needs an OpenIMP that rotates on this SoC)` | W | **since v1.10.0** (up to v1.11.1 ending in `(needs OpenIMP 6b7f5ae+)`). T10/T20/T21 (since v1.12.0 also T23/T30): the OpenIMP stubs `SetChnRotate`. | Upgrade OpenIMP or set rotation 0. §2.6 |
| `video%d: SetChnRotate refused %dx%d - UNROTATED` | W | **since v1.10.0** (up to v1.11.1 ending in `(needs OpenIMP 6b7f5ae+)`). T10/T20/T21 (since v1.12.0 also T23/T30): the OpenIMP refused this geometry, or cannot rotate at all. | §2.6 |
| `video%d: libimp has no IMP_FrameSource_SetChnRotate - UNROTATED (needs an OpenIMP that rotates on this SoC)` | W | **since v1.10.0** (up to v1.11.1 ending in `(needs OpenIMP 6b7f5ae+)`). T10/T20/T21 (since v1.12.0 also T23/T30): no rotate entry point in libimp. | §2.6 |

### 12.7 `HAL_ING` — image / AE

| Message pattern | Level | Meaning | Action |
| --- | --- | --- | --- |
| `SetISPRunningMode(%s) failed (rc=%d)` | W | The SDK refused the day/night colour-pipeline change. Seen on some T41/GC5603 bring-ups. | §3.4 |
| `image.ae_it_max_us: GetExpr gave no line/max reference (%s), cap not applied` | W | No AE maximum or no line time from any source; the key cannot work here. **since v1.9.30** once per start (the suffix is new). | `-v`, §3.7 |
| `image.ae_it_max_us: %s never reflected a write (%d, max=%lu lines), cap unverified` | W | **since v1.9.30**. The readback source ignores the write. Either the write does nothing on this SDK, or the source is the wrong field. | `-v`, §3.7 |
| `image.ae_it_max_us=%d: SDK rejected the %s (%lu lines, rc=%d) - AE maximum unchanged` | W | Rejected (`cap` or, **since v1.9.30**, `removal`). | §3.7 |
| `image.ae_it_max_us=%d: AE max still %lu lines (mode %lu) after %d removal writes` | W | **since v1.9.30**. Writing the uncapped maximum back does not show in the readback. | Restart timps. §3.7 |
| `image.ae_it_max_us=%d: AE max still %lu lines after %d writes, cap not honoured` | W | The sensor ignores it. | Stop raising the value. §3.7 |
| `image.ae_it_max_us=%d: %lu lines exceeds this SDK's 16-bit field - capping at 65535` | W | **since v1.9.28**. T10/T20/T21/T30 only: the requested cap does not fit the SDK field. | Lower `image.ae_it_max_us`. |
| `image.fcrop_upscale_pct=%d ignored: no open-tx-isp fcrop_upscale_pct on this camera` | W | **Since v1.11.0.** A file value where `caps.fcrop.upscale_max` is -1. | Remove the key. §2.8 |
| `image.fcrop_upscale_pct: cannot write %s: %s` | W | **Since v1.11.0.** The driver parameter could not be written; the driver keeps its value. | Check the open-tx-isp module. §2.8 |
| `image.fcrop: the active %ux%u window no longer fits - full %dx%d sensor` | W | **Since v1.11.0.** A lowered `image.fcrop_upscale_pct` made the active window too small; the crop is off until a window that fits. | Raise the key or enlarge the window. §2.8 |
| `GetAeScenceAttr failed - ae_compensation not applied` / `SetAeScenceAttr(ae_compensation=%d) failed (rc=%d)` | W | T40 (**since v1.12.0**, vendor and OpenIMP) and T41 with OpenIMP: `image.ae_compensation` could not be read or written; the value stays persisted. | Check the libimp. |
| `GetAeExprInfo failed - max_again not applied` | W | **since v1.12.0.** T40: the AE attributes could not be read, so `image.max_again` was not written. | Check the libimp. |
| `SetAeExprInfo(max_again=%d) failed (rc=%d)` | W | **since v1.12.0.** T40: the AE analog gain ceiling was refused; the value stays persisted. | Check the libimp. |
| `max_again=%d: AE analog gain ceiling %u (x1024), mode %d` | I | **since v1.12.0.** T40: the ceiling read back after a write (`1024 × 2^(value/32)`; mode 0 = auto, i.e. `160`, the stack's own ceiling; 1 = manual). | Nothing. |
| `SetAntiFogAttr(%d) failed (rc=%d)` | W | **since v1.12.0.** T30: `image.defog_strength` was refused (`%d` is the SDK AntiFog mode: 0 off, 1 strong, 2 medium, 3 weak). | Check the libimp. |
| `GetRawDRC failed - drc_strength not applied` | W | **since v1.12.0.** T30: the DRC attributes could not be read before the first change, so `image.drc_strength` was not written. | Check the libimp. |
| `SetRawDRC(drc_strength=%d) failed (rc=%d)` | W | **since v1.12.0.** T30: `image.drc_strength` was refused; the value stays persisted. | Check the libimp. |
| `GetModule_Ratio failed - %s not applied` / `SetModule_Ratio(%s=%d) failed (rc=%d)` | W | T41 with OpenIMP: `sinter_strength` (since v1.9.33) or `temper_strength` (**since v1.10.0**) could not be written; the value stays persisted. | Check the OpenIMP/open-tx-isp build. |

### 12.8 `HAL_ING` — audio

| Message pattern | Level | Meaning | Action |
| --- | --- | --- | --- |
| `audio.samplerate %dHz unsupported by AI%s -> falling back` | W | Capture accepts **8000 and 16000 only**. | §6.1 |
| `IMP_AI_SetPubAttr %dHz failed%s -> falling back` | W | The AI rejected the rate. | §6.1 |
| `audio input unavailable` | E | No mic pipeline this run. | §6.1 |
| `IMP_AI_Enable failed` / `IMP_AI_SetChnParam failed` / `IMP_AI_EnableChn failed` | E | AI bring-up failed. | §6.1 |
| `no audio frames received - disabling audio input` | E | The AI reported success but never delivered. Audio is no longer advertised. | §6.1 |
| `audio in: %u capture gap(s), %lld ms lost in the last 60s (reader too slow)` | W | **Since v1.13.1.** Two captured audio frames (40 ms each) were more than 60 ms apart: the AI ring (`MS_AI_FRM_NUM` 6 frames, 240 ms) overran because the audio thread read too late, usually CPU load. Clients hear a gap; A/V sync holds (`audio_gap_resync`). At most one line per 60 s. | Reduce load (fewer streams/clients, lower bitrate). Occasional single gaps are harmless. |
| `audio.alc_gain unsupported on this platform (ignored)` | W | `IMP_AI_SetAlcGain` exists on T21/T31/C100 only. | §6.7 |
| `no AAC encoder (build with USE_FAAC) -> using PCMU (G.711u)` | W | No AAC in this build. | §6.2 |
| `faac_encoder_open failed (%s) -> PCMU` | W | The AAC encoder would not open. | §6.2 |
| `faac fallback: reconfiguring AI %dHz -> 8000 for G.711` | W | The follow-on capture reconfiguration. | |
| `AI re-init at 8000 failed` | E | Even the fallback failed — no audio. | |
| `opus_encoder_create failed (%s) -> PCMU` | W | Opus could not start. | |
| `faac_encoder_encode: %s` / `opus_encode: %s` | W | A per-frame encode error. | Constant repetition means a broken encoder. |
| `audio.codec2: %dHz capture cannot feed 8kHz G.711 - off` | W | The capture rate cannot be resampled to 8 kHz; **WebRTC gets no audio**. | Use `audio.samplerate = 16000`. §4.3 |
| `audio.channels=2/force_stereo requires AAC - G.711 has no standard stereo, staying mono` | W | Simulated stereo needs AAC. | §6.3 |
| `IMP_AO_SetPubAttr %dHz failed%s -> falling back` / `IMP_AO_Enable failed` / `IMP_AO_EnableChn failed` | W | Speaker bring-up steps failed. | §6.5 |
| `audio output (speaker) unavailable` | E | No AO pipeline. The board may have no speaker. | §6.5 |
| `IMP_AI_EnableAec failed - continuing without echo cancellation` | W | The vendor DSP could not be engaged — often because `libaudioProcess.so` was stubbed out to save flash, which silently also costs `ns`, `agc` and `high_pass`. | §6.6 |
| `IMP_AO_SendFrame failed` | W | A transient speaker write failure. | |
| `faac frame of %u samples does not fit the %d-sample accumulator -> PCMU` | E | **since v1.9.28**. libfaac reported an unexpected frame size; audio falls back to G.711. | Report it with the libfaac version. |

### 12.9 `OSD` (`src/hal/imp_osd.c`)

| Message pattern | Level | Meaning | Action |
| --- | --- | --- | --- |
| `osd stream %d item %d: rendered %dx%d exceeds usable %dx%d%s - skipped (reduce font_size/text length)` | W | Text does not fit. **since v1.9.28** at most once per 60 s per item; the text is not re-rendered until it or the item changes. | Shorten it or lower `font_size` (8..128). |
| `logo %s (%dx%d) exceeds usable %dx%d%s - skipped` | W | Logo too big. | |
| `logo %s (%dx%d) not loaded` | W | Missing/unreadable/unsupported file. | |
| `stream %d rotated %d: OSD/privacy limited to the top %d px of %dx%d` | W | **T31 rotated streams: OSD/privacy only in a top band.** A libimp range-check timps cannot widen. | Square rotated stream (≤ 704×704), or put the OSD on `ch1`. |
| `CreateGroup %d failed` | E | The OSD group could not be created — no overlays on that stream. | |
| `osd stream %d item %d: CreateRgn failed (region pool exhausted?)` / `osd stream %d privacy %d: CreateRgn failed (region pool exhausted?)` | E | The SDK region pool ran out. | Fewer overlays/masks (max 8 + 4 per stream). |
| `IMP_OSD_RegisterRgn(rgn%d,grp%d) failed - this overlay will stay invisible` | W | The region exists but is not attached. | |
| `IMP_OSD_SetGrpRgnAttr(rgn%d,grp%d) failed - overlay may render with wrong alpha or not at all` | W | Usually alpha/transparency. | |
| `osd updater thread create failed - overlays will not update` | E | Static OSD only from now on. | Restart. |
| `osd item %d: no region on stream %d (disabled at startup) - enable persisted, applies on restart` | W | **An item disabled at boot has no region, so it cannot be enabled live.** | Restart. §2.7 |
| `privacy %d: no region on stream %d (OSD+privacy off at startup) - persisted, applies on restart` | W | **Not** the OSD-item rule. All four privacy regions are pre-created (hidden when disabled) whenever the stream has an OSD group, so masks are normally live. This fires only when the stream has **no group at all** — `osd.enabled = 0` *and* no privacy region enabled at boot — or when `CreateRgn` failed. | Enable OSD or one privacy region in the file and restart **once**; after that every mask is live. §2.7 |
| `stream 0: direct mode, overlays and privacy masks drawn by the ISP OSD` | I | **Since v1.13.1** on T23 (`tx-isp-t23` `direct_mode=1`), **since v1.13.5** on T32/T33 (`IMP_FrameSource_GetDirectMode` > 0); up to v1.13.4 the line read `stream 0: T23 direct mode, ...`. In direct mode stream 0's frames never sit in memory, so its overlays go to the ISP OSD and its masks to the ISP mask blocks (max 8 + 4; masks opaque). Not on a rotated stream 0. | None. Before that (T23 up to v1.13.0, T32/T33 up to v1.13.4) stream 0 had no overlays or masks in direct mode. |
| `stream 0: ISP OSD regions re-sent after the first frame` / `stream 0: ISP OSD regions re-sent 2 s after channel 0 start` | I | **Since v1.13.1.** The driver takes OSD blocks only after channel 0 has streamed, so after a cold boot the first send can be dropped; timps sends all regions again at the first frame and once more 2 s after channel 0 starts. One of each per start is normal. | None. |
| `ISP OSD item %d (%dx%d at %d,%d) not shown` | W | **Since v1.13.1**, direct mode (T23; T32/T33 since v1.13.5): the ISP refused this overlay (`SetOsdRgnAttr`/`ShowOsdRgn`/`UpdateRgnAttrData_ISP` failed). Size and position are in the line. | Move or shrink the item; if every item fails right after boot, check for the re-send lines above. |
| `ISP mask %d on stream 0 not applied` | W | **Since v1.13.1**, direct mode (T23; T32/T33 since v1.13.5): `IMP_ISP_Tuning_SetMaskBlock` failed for privacy region %d. | Check the region lies inside the frame; up to 4 masks. |

### 12.10 `MOTION` (`src/hal/imp_motion.c`)

| Message pattern | Level | Meaning | Action |
| --- | --- | --- | --- |
| `IMP_IVS move detection not available in this build - motion detection disabled` | W | The SDK has no move API. | Nothing to configure. §7.1 |
| `all %d cells privacy-masked - motion not started` | W | Every grid cell is under a privacy region. | Shrink the masks or the grid. |
| `CreateGroup failed` / `CreateMoveInterface failed` / `CreateChn failed` / `RegisterChn failed` / `Bind FS->IVS failed` / `StartRecvPic failed` | E | IVS bring-up failed. | §7.1 |
| `motion thread create failed` | E | Out of memory. | §5.5 |
| `no IVS move results for over %dms - cycling the move channel to recover` | E | A stall; `motion.stalled` goes to 1. | §7.2 |
| `IVS StartRecvPic failed during stall-recovery cycle` | E | Recovery failed. | Restart. |
| `IMP_IVS_GetParam failed - falling back to full IVS rebuild` / `IMP_IVS_SetParam failed - falling back to full IVS rebuild` | W | A live sensitivity change could not be applied in place. | Cosmetic. |
| `on_motion '%s' cannot be executed - is the script installed and executable?` | W | Missing, not `+x`, bad interpreter — **or not an absolute path** (since 1.9.10). | §7.4 |
| `on_motion '%s' killed by signal %d (out of memory?)` | W | The hook was killed. | §5.5 |
| `on_motion: %d '%s' hooks still running - skipping this event; the hook outlives motion.cooldown_ms` | W | **Events are being dropped** because all `MOTION_HOOK_MAX` = 8 concurrent hook slots are in use — not merely because one run exceeded the cooldown. | Raise `motion.cooldown_ms` (floor 250 ms) or speed up the script. §7.4 |
| `on_motion: cannot launch '%s': %s - motion event dropped (the hook itself is fine; the board is out of memory)` | W | OOM. | §5.5 |

### 12.11 `DAYNIGHT` (`src/daynight.c`)

Every one of these is discussed in §3.3–§3.6; the table is the index.

| Message pattern | Level | Meaning |
| --- | --- | --- |
| `%s is not readable, using %s instead` | I | The configured ISP dump path does not exist; the known alternative is in use. Normal on T20. |
| `no exposure reading from %s - detection idle` | W | **Detection does nothing at all.** Check `daynight.isp_path`. |
| `daynight.day_gain %.0f is above night_gain %.0f - swapped` | W | `day_gain` must be the lower number. |
| `look (%s): lit %.0f dark %.0f bar %.0f k %.2f -> %s` | D | A look and whether it asks for a check. |
| `look (%s) skipped: lit %.0f, bar %.0f` | D | **Since v1.12.0.** A look that could not find day, not run (§3.3). |
| `check (%s): day, exposure %.0f < %.0f` / `check (%s): night, exposure %.0f` | I | The day pipeline's verdict; the exposure is what `day_gain` is compared with. |
| `ISP did not follow the switch to %s - one cycle` | W | The ISP latch; one real transition. §3.4 |
| `ISP is in %s while auto day/night stands on %s - switching back (daynight.enabled = 0 to switch by hand)` | W | **Since v1.13.0.** A standing ISP desync (hand-run board script) re-switched once after 10 s. |
| `boot: no exposure reading - asserting %s (image.running_mode in the file)` | W | No measurement at boot. |
| `'%s %s' failed (rc=%d) - is the script installed?` | W | `daynight.switch_cmd` missing. **Without it the IR-cut filter never moves.** §11.2 |
| `'%s %s' failed (rc=%d)` | W | `daynight.irprobe_cmd` missing/failing; two in a row turn looks off. |
| `illuminator could not be switched back on after a look (%d %s) - it may stay off until the next switch` | W | The hook failed twice. |
| `'%s %s' (pid %d) did not finish in time - killing it. A board hook must not block the detection thread` | W | The hook is too slow. |
| `'%s %s' (pid %d) survived SIGKILL - abandoned, hook stuck in the kernel` | E | A kernel-level wedge. |
| `waitpid('%s %s') failed: %s` | W | Child reaping failed. |
| `daynight: fork failed: %s` / `irprobe: fork failed: %s` | W | Out of memory. §5.5 |
| `mode=schedule needs time_night_start/time_day_start or sun_latitude/sun_longitude, and a set clock` | W | No calendar or no clock: schedule mode forces nothing. §3.5 |
| `trace_path %s is not under /tmp, /run or /dev/shm - tracing to flash wears it out` | W | Trace to tmpfs. §3.6 |
| `cannot open trace_path %s: %s - tracing disabled until the path changes` | W | Bad path. |
| `trace rotate %s -> %s failed: %s` | W | Trace file rotation failed. |
| `cannot start detection thread` | W | Day/night is off for this run. |
| `detection thread silent for %d s - day/night does not switch` | E | **Since v1.11.0.** No tick for 10 × `interval_ms` (at least 60 s), logged once; usually a kernel oops in a proc read. Restart timps, read `dmesg`. |
| `%s is not read on the vendor T21 driver (its proc read corrupts the kernel heap): exposure from IMP only` | I | **Since v1.11.0**, vendor T21 only. Expected. |

### 12.12 `RTSP` (`src/rtsp/rtsp.c`)

| Message pattern | Level | Meaning | Action |
| --- | --- | --- | --- |
| `cannot bind rtsp port %d` | E | **No RTSP at all.** | Port in use — another streamer? §8.6 |
| `RTSPS requested but TLS context failed - plain RTSP only` | E | RTSPS is silently not active. | Fix the cert/key. |
| `cannot bind rtsps port %d` | E | Same; plain RTSP keeps serving. | |
| `RTSPS requested but built without USE_TLS` | W | Rebuild with `BR2_PACKAGE_TIMPS_TLS`. | |
| `client limit (%d) reached, rejecting %s[, oldest unauthenticated connection dropped] (%u more suppressed)` | W | `RTSP_MAX_CLIENTS` = 8, at most once a minute. The client sees a bare `503`. | §4.1 |
| `too many unauthenticated connections from %s, rejecting (%u more suppressed)` | W | Per-peer pre-auth cap (3 older than 1 s), only once half the RTSP slots are taken. | §4.1 |
| `subscribe failed (source full), closing session=%s` | W | `HUB_MAX_SUBS` = 16 on that source. | Close viewers. |
| `session=%s idle >%ds (client gone without TEARDOWN), reaping` | W | Normal cleanup after 120 s, UDP transports only. | Ignore. |
| `control request incomplete after %llds, closing` | W | 10 s without a complete request. | Client or proxy problem. |
| `session=%s: send failed after %llds (%s) - dropping client; the write is torn mid-frame/mid-interleave` | W | The client stopped reading; `SO_SNDTIMEO` 15 s. The peer logs a truncated tail — expected. | Network. |
| `session=%s chn=%d: send queue overflowed, dropping frames (client/network too slow) - details at DEBUG` | W | `MS_RTSP_QCAP` = 64. | Lower `videoN.bitrate`, use TCP. §4.1 |
| `send_resp: response too large (hdr=%d body=%d cap=%d), dropping` | E | Practically unreachable. | Report as a bug. |
| `no PLAY within %llds of connecting, closing` | W | **since v1.9.28**. A connection must reach PLAY within 60 s; this frees a slot held by an idle or scanning client. | Normal for scanners; check the client if a real one hits it. |
| `SDP for chn%d exceeds %d bytes - refusing DESCRIBE` | W | **since v1.9.28**. The SDP would not fit; the client gets a 500 instead of a truncated SDP. | Report it (parameter sets unusually large). |
| `%d client thread(s) still live after a %lld ms drain - leaking tls_ctx/server rather than risking a use-after-free` | W | **since v1.9.28**. Shutdown only; deliberate, like the HTTP one. Until v1.9.27 it read `… - proceeding to teardown` and the TLS context was then freed under the live thread. | None. |

### 12.13 `HTTP` (`src/mp4/httpd.c`)

| Message pattern | Level | Meaning | Action |
| --- | --- | --- | --- |
| `cannot bind http port %d` | E | **No HTTP, no `/control`, no WebUI bridge.** | Port in use. §8.6 |
| `first snapshot: request at %d.%03d s, JPEG +%d ms, sent +%d ms` | I | **Since v1.13.5.** Logged once per start: the first `/snapshot.jpg` served (monotonic clock). | None; start-up timing. |
| `http.https=%d: TLS setup failed (cert %s, key %s) - refusing port %d` | E | **Fail-closed: the listener is never bound**, so every client gets a connection refusal. | Fix the cert/key, or `http.https = 0`. §8.4 |
| `http.https=%d but no USE_TLS in this build - port %d serves PLAIN HTTP` | E | The one deliberate asymmetry — the operator cannot fix it without a different binary, so it serves rather than dies. | Rebuild with TLS. |
| `audio.talk_ws=1 needs TLS, port %d is plaintext%s - /talk off` | W | `/talk` will answer 426. | Enable TLS on the http port, or set `audio.talk_ws = 2` to accept plain `ws://` deliberately (the browser then needs a secure-context override to reach its microphone). §6.4 |
| `connection limit (%d) reached[, oldest unauthenticated connection dropped], rejecting client %s (%u more suppressed)` | W | `HTTP_MAX_CLIENTS` = 16, at most once a minute. Each preview tab holds 3+. | §4.2 |
| `too many unauthenticated connections from one peer, rejecting client %s (%u more suppressed)` | W | Per-peer pre-auth cap (4 older than 1 s), only once 8 HTTP slots are taken. | §4.2 |
| `sse client limit (%d) reached, rejecting` | W | `events.max_clients`, default 8. | |
| `sse %s event too large, dropped` | W | One event overflowed its buffer. | |
| `no video params, abort mp4` | W | No SPS/PPS within 2 s. On v1.9.27 **the connection is closed with no HTTP response**, so the browser reports a network error; **since v1.9.28** the client gets `503` `no video`. | §2.2 |
| `no AAC within warmup -> video-only mp4` | W | Audio was configured but produced nothing in time. | §6 |
| `mp4 chn=%d: no packets for %llds - encoder stall, dropping this client` | W | 60 s with nothing from the encoder. | §2.2 |
| `mp4 chn=%d: no audio for %llds while video flows - dropping client` | W | 5 s audio gap after the `moov` declared an audio track. Usually `audio.mute = 1`. | One reconnect, then video-only. |
| `mp4 chn=%d: send queue overflowed, dropping frames (client/network too slow) - details at DEBUG` | W | `MS_MP4_QCAP` = 64. With `http.adaptive_drop = 1` this client alone freezes to the next keyframe. | §4.2 |
| `mjpeg: no frames for %llds - encoder stall, dropping this client` | W | Same 60 s rule. `MS_MJPEG_QCAP` is only 2 — deliberately. | |
| `dropped a corrupt %s fragment (OOM?)` | W | Memory pressure. | §5.5 |
| `%s=%d: send failed after %llds (%s) - dropping client; the write is torn mid-frame, so the peer logs a truncated tail` | W | `SO_SNDTIMEO` 15 s. **Not a data-path bug** — every byte sent before the cut was valid. ffmpeg reports `Stream ends prematurely` / `Invalid NAL unit size`. | Network. |
| `%d connection thread(s) still live after a %lld ms drain - leaking tls_ctx/h` | W | Shutdown-time; deliberate. | Ignore. |
| `refused cross-origin POST %.64s` | W | **since v1.9.28**. A POST authenticated by Basic/Digest came from a page on another host (CSRF guard; token and localhost requests are exempt). | Use the `X-Timps-Token`/`?token=` from the WebUI, or post from the camera's own host. |

### 12.14 `REC` (`src/record.c`) and `TL` (`src/timelapse.c`)

| Message pattern | Level | Meaning | Action |
| --- | --- | --- | --- |
| `record.min_free_mb=%d unreachable (%lldMB free, %lldMB max) - not recording` | W | Deliberate refusal (since 1.9.8; before that it emptied the archive). | Lower `record.min_free_mb`. §5.1 |
| `unsafe record.dir/name ('..' or absolute name), not recording` | E | `record.name` must be relative and contain no `..`. | §5.1 |
| `open %s: %s` / `fdopen %s: %s` | E | The segment file could not be created. `open` repeats at most once a minute for the same errno. | Mount/permissions. |
| `segment name collision, wrote %s instead` | W | Two segments resolved to the same name. | Add `%S` to `record.name`. |
| `write %s: %s` / `segment write failed (%s), closing` / `segment flush failed (%s), closing` | E | The volume went away or filled. | §5.2 |
| `segment close/sync failed: %s (tail may be truncated)` | E | **The last seconds of that file may be unreadable.** | §5.2 |
| `dropped a corrupt %s fragment while recording (OOM?)` | W | Memory pressure; that fragment is missing. | §5.5 |
| `chn=%d: record queue overflowed, dropping frames (storage/consumer too slow) - details at DEBUG` | W | **since v1.9.19.** Once per subscription: the recorder's own queue evicted packets, so the segment freezes and resumes at the next keyframe. Sustained drops are summarised by `HUB` once per 60 s (§12.17). | Faster storage, a lower `record.channel` bitrate, or a local card instead of a network share. §5.2 |
| `record.pre_roll_s=%d not held: ~%.0fs max for ch%d (%d kbps, %d fps, %d pkts/%d MB)` | W | The ring is bounded by packets and bytes, not seconds. The byte cap is 4 MB — at a high `pre_roll_s` that is 11 % of a 37 MB board. | Lower `record.pre_roll_s`. |
| `record.audio=1 but audio codec is %s - recordings are video-only; AAC (build with USE_FAAC=1) required` | W | fMP4 carries AAC. | `audio.codec = aac`. §5.3 |
| `thread` | E | The recorder (or timelapse) thread could not start. | §5.5 |
| `clip busy, skipped %s` | W | A clip was already being written. **since v1.9.28** the request is refused (counted in `rejected`) instead of waiting. | Space the requests out. |
| `clip open %s: %s` / `clip write failed (%s), dropping` / `clip close %s: %s` | W/E | Clip I/O failed. | Storage. |
| `clip: no frames for %s` | W | The window contained no frames — the encoder was idle. | §2.1 |
| `unsafe timelapse.dir/name ('..' or absolute name), skipping shot` | E | Same path rule. | §5.4 |
| `open %s: %s` / `write %s: %s` (TL) | E | Storage problem. | §5.4 |
| `no frame from src=%d within %d ms - retrying in %ds` | W | **The JPEG source produced nothing.** | Enable `videoN.jpeg`; check the JPEG channel. §5.4 |
| `record.dir %s is on the root filesystem (card not mounted?) - not recording` / `timelapse.dir %s is on the root filesystem (card not mounted?) - skipping shots` | E | **since v1.9.28**. The dir (or its nearest existing parent) lives on the flash rootfs, typically an SD mount point with no card. Logged once per episode. | Mount the card / fix the dir. `/tmp` is allowed. |

### 12.15 `TLS` (`src/tls.c`) and `WEBRTC` (`src/webrtc/`)

| Message pattern | Level | Meaning | Action |
| --- | --- | --- | --- |
| `ctr_drbg seed failed` | E | No entropy source (also in `dtls.c`). | |
| `cannot parse cert %s` / `cannot parse key %s` | E | Wrong file/format/empty (also in `dtls.c`). | Regenerate. |
| `ssl config defaults failed` / `dtls config defaults failed` | E | mbedTLS build problem. | |
| `cert/key pair rejected (%s / %s)` | E | The key does not belong to the certificate (also in `dtls.c`). | Regenerate both together. |
| `session ticket setup failed - no resumption on this listener` | W | Harmless; handshakes are just slower. | |
| `handshake failed with %s: fatal alert -0x%x (+%u suppressed) - client rejects our cert` | W | **Read it literally: the browser refused the cert.** | §8.5 |
| `handshake failed with %s: -0x%x (+%u suppressed)` | W | The generic twin. | §8.5 |
| `dtls-srtp profile list rejected` / `certificate fingerprint failed` | E | DTLS context could not be built → `/webrtc/whep` answers 404 `disabled`. | |
| `webrtc.enabled=1 but no usable DTLS certificate (%s / %s) - /webrtc/whep stays disabled` | E | **WebRTC needs a certificate even on a plaintext port.** | Generate one. §4.3, §11.6 |
| `dtls handshake failed (-0x%x)` | W | DTLS negotiation failed. | §4.3 |
| `peer presented no DTLS certificate` | W | The browser sent none. | |
| `peer negotiated no usable SRTP profile (%u)` | W | No common SRTP suite. | |
| `peer requested an SRTP MKI (%u bytes) - unsupported` | W | MKI is not implemented. | |
| `no transform after handshake - cannot export srtp keys` / `srtp keying material export failed (-0x%x)` | W | Key export failed. | |
| `%s: peer certificate does not match the offer's a=fingerprint - dropping` | W | MITM, or a renegotiating browser. | |
| `%s: DTLS up but media setup failed` | W | Media path setup failed after a good handshake. | |
| `%s: no ICE/DTLS completion within %llds - closing` | W | ICE never completed. timps is **ICE-lite, one host candidate, no STUN/TURN** — it only works on a directly reachable LAN path. | §4.3 |
| `offer has no usable sha-256 a=fingerprint` | W | Malformed offer → 400. | |
| `offer wants a=setup:%s - we can only be passive` | W | The offer must be `actpass` or `active`. | |
| `video%d is not H264 - WebRTC carries H264 only` | W | **Set that channel's `videoN.codec = h264`.** | §4.3 |
| `no SPS/PPS for video%d - cannot answer` | W | Parameter sets not ready → 503. | Retry. |
| `offer carries no H264 with packetization-mode=1` | W | Browser/offer limitation → 400. | |
| `cannot bind udp port %d-%d: %s` | E | The media port range is exhausted or in use → 503 `busy`. | Widen `webrtc.port`…`webrtc.port_max`. |
| `cannot start session thread` | E | OOM → 503. | §5.5 |
| `%s: DELETE marked the session but it has not finished yet` | W | DELETE returns 200 after waiting up to 600 ms. | Harmless. |
| `%d session(s) still running at stop - leaving the DTLS context allocated` | W | Shutdown-time; deliberate. | Ignore. |

### 12.15a `WEBTORRENT` (`src/webtorrent/wt.c`)

No message carries the share key or the link.

| Message pattern | Level | Meaning | Action |
| --- | --- | --- | --- |
| `announced on %s` | I | Connected and in the room on that tracker. | |
| `%s: unreachable` / `TLS setup failed` / `TLS handshake failed` / `no WebSocket upgrade` / `WebSocket accept key wrong` / `WebSocket upgrade timed out` / `out of memory` / `announce not sent` / `connection closed` / `silent for 75 s` ` (retrying quietly)` | W | First failure after a working connection; later retries log at DEBUG. Error 602. | §4.3a |
| `%s: certificate not valid for this host (retrying quietly)` | W | Error 603. | §4.3a |
| `%s: CA bundle /etc/ssl/certs/ca-certificates.crt missing, refusing an unverified connection (webtorrent.tls_verify = 0 overrides) (retrying quietly)` | W | Error 604. | §4.3a |
| `%s: plain ws://, the tracker path is not encrypted` | W | A `ws://` tracker URL (local test tracker). | Use `wss://` outside a test. |
| `tracker URL '%s' not usable (wss://host[:port][/path])` | W | Bad `webtorrent.tracker` entry. | Fix the list. |
| `%s refused the announce: %s (+%u)` | W | Tracker `failure reason`, error 607; rate-limited. | |
| `STUN server %s:%d does not resolve` | W | DNS for `webtorrent.stun_server` failed; answers get no srflx candidate. | |
| `no reply from the STUN server: answering with the host candidate only, remote viewers behind NAT may not connect (+%u)` | W | Rate-limited; `counters.stun_fail`, error 605; the address is resolved again within 30 s. | §4.3a |
| `offer via %s rejected: not signed with the share key (+%u)` | W | Rate-limited; `counters.bad_auth`. | Old link or wrong key. |
| `offer via %s not answered: %s (+%u)` | I | `webtorrent.max_sessions reached or no free WebRTC slot`, `no running H264 stream`, or `offer not usable`. | §4.3a |
| `answered an offer via %s (session %s, %zu bytes)` | I | Answer sent; the WEBRTC lines of that session follow. | |
| `answer via %s not sent` | W | The tracker connection broke while sending; the session is dropped. | |
| `webtorrent.enabled = 1 needs WebRTC (webrtc.enabled and a DTLS certificate)` | W | Error 601. | §4.3 |
| `webtorrent.share_key must be 8 to 26 characters 0x21..0x7e` | W | Error 606. | |
| `closed %d remote session(s): share key changed` / `remote viewing off` | I | Rotate or disable ended running remote viewers. | |
| `share key not saved to the config file: the link changes after a restart` | W | The config file could not be written. | |
| `tracker URL of %zu characters skipped (max 95) (+%u)` / `webtorrent.tracker lists no usable URL (+%u)` / `cannot start the tracker thread for %s (+%u)` | W/E | No tracker connection for that entry. | Fix `webtorrent.tracker`. |
| `generated a share key (POST /control {"webtorrent":{"action":"share"}} returns the link)` | I | First enable with an empty key; the key was written to `/etc/timps.conf`. | |
| `tracker settings changed, reconnecting` / `stopped` | I | Live change of `tracker`/`tls_verify`, or disabled. | |
| `%d tracker thread(s) still running at stop` | W | A thread was in DNS or a TLS handshake at shutdown. | Ignore. |
| `webtorrent: share key rotated` / `generated` | I | (`CTRL`) after the share/rotate action. | |

### 12.16 `SRT` (`src/srt.c`)

| Message pattern | Level | Meaning | Action |
| --- | --- | --- | --- |
| `audio.enabled=1 but codec is %s - SRT/MPEG-TS carries AAC only, stream is video-only` | W | | `audio.codec = aac`. §4.4 |
| `AAC rate %d Hz has no ADTS index, SRT audio disabled` | W | Non-standard AAC rate. | Use a standard rate. |
| `chn=%d: no packets for %llds - encoder stall, dropping this client` | W | 60 s stall rule. | §2.2 |
| `SRTO_PASSPHRASE rejected (need 10-79 chars): %s - refusing to run unencrypted` | E | **timps refuses rather than falling back to plaintext.** | Use a 10–79 character passphrase. |
| `rejecting caller with missing/wrong streamid` | W | `srt.streamid` mismatch. | Set `streamid=` in the client URL. |
| `srt_startup failed` / `create_socket` / `create_socket: %s` | E | libsrt could not initialise. | |
| `bind/listen on %d failed: %s` | E | Port in use. Only SRT dies. | |
| `client limit (%d) reached, rejecting` | W | `SRT_MAX_CLIENTS` = 8, enforced after accept — the client sees an accepted-then-closed connection. | |
| `connection to %s:%d lost - reconnecting (quiet retries, backoff up to %ds)` | W | Caller mode. Retries are quiet by design. | Fix the destination. |
| `connect to %s:%d failed: %s - retrying (quiet retries, backoff up to %ds)` | W | Same. | |
| `unknown srt.mode '%s' - using listener` | W | Valid: `listener`, `caller`. | |
| `srt.mode=caller but srt.host is empty - SRT disabled` | E | | Set `srt.host`. |
| `%d client thread(s) still in libsrt after the drain - proceeding to srt_cleanup()` | W | Shutdown-time. | Ignore. |
| `SRT port %d has NO access control - set srt.passphrase (10-79 chars)` | W | **since v1.9.28**. Listener mode without a passphrase serves video to anyone, whatever RTSP/HTTP require. | Set `srt.passphrase`. |

### 12.17 Smaller modules

| Module | Message pattern | Level | Meaning |
| --- | --- | --- | --- |
| `HUB` | `chn=%d %s: %u queue overflow%s in the last %llds (consumer too slow)` | W | **since v1.9.19** (until v1.9.20 it ended `(consumer too slow, IDR re-requested)`). The only line `HUB` emits above DEBUG. `%s` is the consumer kind — `rec`, `rtsp`, `mp4`, `webrtc` or `srt` — and the line is rate-limited to one per 60 s per (kind, stream). Same events as `queue_drops` in `GET /control`. §2.3 |
| `AAC` | `unsupported AAC samplerate %d Hz, using 16k index fallback` | W | The ASC/ADTS index could not be derived; the stream is tagged 16 kHz. Use a standard rate. |
| `bc` | `AACInitDecoder failed` | W | The AAC backchannel decoder could not start (`USE_BC_AAC` builds). |
| `talk` | `refused: unsupported rate=%.*s` | W | **since v1.9.28**. Until v1.9.27 `refused: unsupported rate= in %s`, which logged the whole query string, token included. `?rate=` must be 8000/16000/24000/32000/44100/48000. iOS Safari commonly forces 48000. |
| `talk` | `refused: cross-origin upgrade` | W | The `Origin` host must match the `Host` host (ports are not compared). `Origin: null` is refused. §6.4 |
| `talk` | `another talker holds the speaker - closing` | W | Speaker contention; close code 1008. The owner is stolen only after 10 s of silence. |
| `talk` | `speaker unavailable - closing` | W | **Since v1.15.1.** The audio output cannot be opened; close code 1011. |
| `spk` | `play: cannot open %s: %s` / `play: bad WAV header in %s` / `play: op_open_file(%s) failed (%d)` | W | The sound file is missing or not a supported format. |
| `spk` | `play: %s is Opus but USE_PLAY_OPUS not built` | W | Rebuild with `BR2_PACKAGE_TIMPS_PLAY_OPUS`, or use WAV. |
| `spk` | `backchannel owner idle >%llds - releasing speaker for queued playback` | W | Normal reclaim after 10 s. |
| `spk` | `mkfifo %s failed: %s - play queue disabled` / `open %s failed: %s - play queue disabled` / `cannot start play-FIFO thread` | W | `/run` is full or read-only. |
| `events` | `daynight history: cannot allocate %u samples, keeping %u` | W | `daynight.history_s` is too large for available RAM (cap 48 h). Lower it. |
| `HAL_SIM` | `cannot open sim video %s` / `cannot open sim audio %s` / `cannot open sim jpeg %s` | E | Host-simulator builds only. |
| `HAL_SIM` | `no memory for sim AU buffer` | E | Simulator OOM. |
| `HAL_SIM` | `sim.video%d not set, skipping` / `video%d.jpeg set but sim.jpeg missing` | W | Simulator config incomplete. |
| `LOG` | `debug_modules: %d name(s) over %d chars ignored` / `debug_modules: at most %d names, %d ignored` | W | `general.debug_modules` takes a bounded list of short names. |
| `TRACE` | `send-pipeline tracing ENABLED (mask=0x%x: %s%s%s%s) threshold=%dms - debug only` | W | A `TIMPS_TRACE=1` build with `general.trace` set. **Not for production images.** |
| `TRACE` | `%s/%s chn=%d: trace attached` | W | A trace probe attached to a consumer. |
| `TRACE` | `%s/%s chn=%d %s%s %zuB gap=%lld.%dms age=%lld.%dms send=%lld.%dms (wr=%lld.%dms/%lldw cpu=%lld.%dms)%s` | W | Per-AU trace line. Developer output. |
| `TRACE` | `%s/%s chn=%d %llds: au=%u slow=%u tx=%lluKiB max gap=%lld.%dms age=%lld.%dms send=%lld.%dms write=%lld.%dms (writes=%lld tot=%lld.%dms)%s` | W | Periodic trace summary. |

### 12.18 `LIBIMP` (`src/hal/libimp_check.c`)

**Since v1.10.0.** Logged at start, before the config is read.

| Message pattern | Level | Meaning | Action |
| --- | --- | --- | --- |
| `libimp mismatch: this timpsd is built for OpenIMP (USE_OPENIMP=1) but %s is the Ingenic vendor libimp - install the vendor-flavour timpsd (USE_OPENIMP=0) or the OpenIMP libimp` | E | OpenIMP build on a vendor libimp. Exit 78. | §1.11 |
| `libimp mismatch: this timpsd is built for the Ingenic vendor libimp (USE_OPENIMP=0) but %s is OpenIMP - install the OpenIMP-flavour timpsd (USE_OPENIMP=1) or the vendor libimp` | E | Vendor build on OpenIMP. Exit 78. | §1.11 |
| `libimp lacks %s - %s does not fit this timpsd` | E | A required IMP function is missing. Exit 79 (unless a mismatch already set 78). | §1.11 |
| `not starting: the libimp does not fit this build (exit %d)` | E | Last line before exit 78/79. | §1.11 |
| `dlopen(libimp.so): %s - libimp check skipped` | W | libimp could not be opened by name; no verdict, the daemon starts. | Harmless; report it. |
| `no IMP function resolves in %s - libimp check skipped` | W | The lookup found none of the 24 names; no verdict, the daemon starts. | Report it; the start will likely crash. |

Under tag **`timps`** (from `S95timps`, not the daemon):
`timpsd not started (exit %d): libimp does not fit this timpsd build` (E) and
`timpsd --check-libs exited %d, starting anyway: %s` (W). §1.11

---

## 13. Misconfiguration gallery

Real `key = value` lines that are accepted, look right, and do the wrong
thing. Each entry: **what was written → what actually happens → what to
write instead.**

### Image and ISP

| # | Wrong | What happens | Correct |
| --- | --- | --- | --- |
| 1 | `image.anti_flicker = 2` on 50 Hz mains (or `1` on 60 Hz mains) | 2 means **60 Hz**. Rolling horizontal bands under LED/fluorescent light. Up to v1.9.33 `2` was the built-in default and thingino's template wrote it explicitly, so a 50 Hz camera set up before v1.10.0 still has it; since then the default is `1`, which is wrong in 60 Hz regions after a fresh flash or reset. | The mains frequency: `1` = 50 Hz, `2` = 60 Hz (§3.1) |
| 2 | `image.running_mode = 0` posted by hand to "get colour back" at night | The ISP renders the day pipeline while the IR-cut filter is still out and the IR LEDs are on → **purple/magenta image**. | Let day/night do it, or drive `daynight.switch_cmd` as well. |
| 3 | `image.brightness = 255` | A blown-out white picture. Usually left behind by an interrupted QA run rather than typed. | `image.brightness = 128` |
| 4 | `image.wb_rgain = 32767` / `image.wb_bgain = 32767` | A magenta image. Also a classic interrupted-QA leftover. **Since v1.10.0** such values are clamped (255 on T10/T20/T30, 4095 on T21/T23/T31), still far off neutral. Unity is **128** on T10/T20/T30 (Q7) and **256** on T21/T23/T31 (Q8). | Copy `image.wb_live` (the gains AWB uses now), or `image.core_wb_mode = 0` for auto. |
| 5 | `image.defog_strength = 200` on a T21 | Accepted, persisted, echoed back — and **ignored**, because the SoC has no defog. | Check `caps.image` first. |

### Video and encoder

| # | Wrong | What happens | Correct |
| --- | --- | --- | --- |
| 6 | `video0.rotation = 180` on anything but T40/T41 | Coerced to 0 with a warning. | `image.hflip = 1` + `image.vflip = 1` |
| 7 | `video0.rotation = 1` (meaning "true") | `1` is the legacy libimp enum for **90°**. | `0` to disable. |
| 8 | `video0.rotation = 90` at `1280x720` on T23 (OpenIMP) | Over the 704×576 pixel cap (or `video0` refused when the OpenIMP reports no limits) — stream runs **unrotated**. Vendor-libimp T23 builds have no rotation at all (**since v1.12.0**). | Rotate a sub stream with 16-aligned dims, e.g. `640x368`. |
| 9 | `video0.rotation = 90` with `1920x1080@25` on T31 | Exceeds the vendor FS-rotate cap (≤1280×704, ≤15 fps) → **unrotated**. | Rotate the substream, or drop to 1280×704 @15. |
| 10 | `video0.codec = h265` on T10/T20/T23 | Coerced to `h264` — deliberately, because before v1.8.1 it streamed H.264 **mislabelled as H.265** and broke players. | `h264` |
| 11 | `video0.bitrate = 25000` at `fps = 25` | ~1 MB keyframes against a 1 MB AU buffer → **every keyframe dropped, no client ever decodes**. The warning fires above **~839 × fps kbps**, i.e. ~21 Mbps at 25 fps. | Anything under that; 3000–4096 kbps at 25 fps is the fleet norm. |
| 12 | `video0.rc_mode = fixqp` plus a carefully chosen `bitrate` | `fixqp` **ignores** `bitrate` entirely; the rate is whatever the QP produces. | `cbr` if the number matters. |
| 13 | `video0.max_gop = 60` | Reserved and **ignored**; warns once. | `video0.gop = 60` |
| 14 | `video0.min_qp = 40` to "improve quality" | A raised QP **floor** is a bitrate **ceiling**. Reported on T31: 20→40 cut delivered bitrate 229 → **25** kbps **(unverified — no measurement record in this repo backs those two numbers; the direction of the effect is not in doubt)**. | Leave at the default 20 unless you want that. |
| 15 | `video0.qp = 30` under `rc_mode = cbr` | Only consumed under `fixqp`. No effect, no warning. | Use the rate-control knobs. |
| 16 | `video0.buffers = 3` on a T31 with `isp_ch0_pre_dequeue_time > 0` | `EnableChn` fails → **channel 0 dead**. And writing the default `2` back does **not** fix it: `buffers_explicit` is set by the key's *presence*, which suppresses the HAL's safety clamp. | **Delete the `video0.buffers` line entirely.** |
| 17 | `video0.fps = 0` | Clamped to **1**. One frame per second, not "unlimited". | A real number, 1..120. |
| 18 | `video0.fps = 30` with `sensor.fps = 15` | `fs_create()` passes `outFrmRateNum = video0.fps` to IMP unconditionally, and `GET /control` echoes **30** — but the framesource can only decimate, never interpolate, so you actually get 15 **(unverified — the hardware behaviour is inference; nothing in `src/` detects or reports the shortfall)**. | Match the sensor, or raise `sensor.fps` (restart-only). Since v1.9.19 the `sensor fps: requested …, driver holds …` line says what the sensor took; note the **auto** value is capped at 30, so above that `sensor.fps` has to be explicit. §1.10 |
| 19 | `video0.quality_lvl = 7` on a T31 | Classic-SoC knob; **no equivalent field** in the new-API encoder. Warned once, ignored. | On T23 it is a real lever: `quality_lvl` 2→7 moved the mean 1709 → 1243 kbit/s, **−27 %** (`dev_notes/T23_RATECONTROL_INVESTIGATION_2026-08-21.md`). The −41 % figure sometimes quoted is `cbr` → `vbr@7`, i.e. a rc-mode change as well. |
| 20 | `sensor.model = gc2053` on a board running sc4336p | Overridden by the kernel registry with a warning — the configured value would make the ISP divide by zero **in the kernel**. | Match the loaded driver, or leave `sensor.model` unset. |

### Audio

| # | Wrong | What happens | Correct |
| --- | --- | --- | --- |
| 21 | `audio.samplerate = 48000` | Capture accepts **8000 and 16000 only**; falls back with a warning. | `16000` |
| 22 | `audio.codec = pcmu` and then "why is the browser preview silent?" | fMP4 carries **AAC only**. | `audio.codec = aac` |
| 23 | `audio.codec = aac` and then "why does WebRTC have no sound?" | WHEP carries **G.711 only**. | Add `audio.codec2 = pcmu` |
| 24 | `audio.codec = opus` on a build without `USE_STREAM_OPUS` | Not an error — an unknown word, which falls through to the default **AAC**. Silently not Opus. | Check `GET /control` read-back. |
| 25 | `audio.channels = 2` with `audio.codec = pcmu` | Stays mono; G.711 has no standard stereo. (And "stereo" here is a duplicated mono mic anyway.) | `audio.codec = aac` |
| 26 | `audio.talk_ws = 1` on a port with `http.https = 0` | At request time `/talk` answers **`426 Upgrade Required` / `tls required`**. The word "disabled" comes from the *boot* WARN (`… - /talk stays disabled`), so do not expect a 404. | Enable TLS, or `audio.talk_ws = 2` and accept plain `ws://`. |
| 27 | `POST /control {"audio":{"backchannel":1}}` | Accepted and persisted — and `/talk` keeps answering **404** because `bc_available()` is a boot-time fact. | Restart `timpsd`. |
| 28 | `audio.aec = 1` on a camera with push-to-talk | `IMP_AI_EnableAec` brings up the vendor's full WebRTC audio chain on the **mic** (AGC `kFixedDigital` +15 dB, NS `kHigh`, configured by `/etc/webrtc_profile.ini`, not by any timps key); the mic stays audibly noisier until a restart, and `aec = 0` does not undo it. Root-caused and documented in `dev_notes/AEC_NOISE_AFTER_TALK_2026-09-08.md` — understood, not fixed. | Leave `audio.aec = 0` unless echo is a real problem. |
| 29 | `audio.high_pass = 1` posted live, expecting an immediate change | POST-able but **not live** — libimp would race its own record thread. | Restart. |

### Recording, motion, day/night

| # | Wrong | What happens | Correct |
| --- | --- | --- | --- |
| 30 | `record.min_free_mb = 4096` on a 2 GB card | Since 1.9.8: **refuses to record** and says so in `last_error`. Before 1.9.8 it deleted the entire archive and still missed the target. | Well under the card size, e.g. `200`. |
| 31 | `record.name = /mnt/sd/%Y%m%d.mp4` | Absolute path → `unsafe record.dir/name … not recording`. `record.name` is relative to `record.dir`. | `record.name = %Y%m%d/%H/%Y%m%dT%H%M%S` |
| 32 | `record.mode = motion` with `motion.enabled = 0` | Nothing is recorded **while no manual latch is set**. A `POST {"record":{"active":1}}` does *not* hit this: the manual start latch is checked first in `want_write()` and wins over mode and motion, so the camera then records **continuously** — which is its own surprise if the user expected motion clips. | `motion.enabled = 1` for motion-gated recording; clear the latch (`active` omitted or `<0`) to return to config mode. |
| 33 | `record.audio = 1` with `audio.codec = pcmu` | Recordings are **video-only**; fMP4 carries AAC. | `audio.codec = aac` |
| 34 | `record.pre_roll_s = 60` at 6 Mbps | The ring is bounded by packets and bytes, not seconds, and it holds the **smaller** of the two: `RING_MAX_BYTES × 8 / bitrate` = **~5.6 s** here, against `RING_CAP` (256) / fps ≈ 10 s at 25 fps. The byte cap binds above ~3.3 Mbps; the 256-packet cap only binds below it. 4 MB is also 11 % of a 37 MB board. | `3` (the default) is what the fleet uses. |
| 35 | `motion.cols = 10` and `motion.rows = 10` | `cols × rows` is clamped to `MOTION_CELL_LIMIT` (52). You get far fewer cells than you asked for. | `7 × 7 = 49`, or the default `5 × 5`. |
| 36 | `motion.on_motion = timps-motion` | Since v1.9.10 the launcher is `posix_spawn`/`execve` — **no PATH search**, so the exec fails. Not silent: the child `_exit(127)`s and every event logs `on_motion 'timps-motion' cannot be executed - is the script installed and executable?`. | `/usr/sbin/timps-motion` |
| 37 | `motion.cooldown_ms = 100` | Floored to **250**, so the hook cannot be re-exec'd on every frame. | `1000` or more if the hook is slow. |
| 38 | `motion.sensitivity = 130` changed to `140` | Both map to SDK level **2** (`sensitivity × 4 / 255`). No observable change. | Move in steps of ~64. |
| 39 | `daynight.day_gain = 5000` with `daynight.night_gain = 3000` | Swapped. timps warns and swaps them back. | `day_gain` is the **lower** number. |
| 40 | `daynight.night_gain = 7000` on a camera whose **day** pipeline rails at 6166 | Day mode's exit is `s > night_gain \|\| dn_clipped(headroom)`. The first half the day meter can never physically reach; the second — the AE-clip exit — is present *unless* the ISP dump reports no gain ceilings, in which case `dn_clipped()` treats unknown headroom as usable and that exit disappears too → **stuck in day, railed dark, for hours**. (Reported on a T20 in a windowless basement: 88 minutes; **the duration is unverified in this repo**.) | Do **not** raise `night_gain` above what the day pipeline can read. Revert to `4096`. |
| 41 | `daynight.day_gain = 300` indoors | 300 ≈ 1.17× the gain floor (the scale is `256` = 1.0×), i.e. "day only when the day pipeline needs essentially no gain" — unreachable in a lit room, where **2–3× is typical (unverified — a fleet observation, not a figure derived from `src/`)**. Camera never leaves night. | `768` (the current default), or above the exposure of the `check (…): night, exposure N` lines. |
| 42 | Both `daynight.time_night_start` **and** `daynight.sun_latitude` set | The **time window wins** and the sun settings are silently ignored. | Configure exactly one. |
| 43 | `daynight.mode = schedule` on a camera with no NTP | No usable clock → nothing switches, ever. | Fix time sync first, or use `auto`. |
| 44 | `daynight.trace_path = /etc/dn-trace.log` | Warns: tracing to flash wears it out. | `/tmp/...`, `/run/...` or `/dev/shm/...` |
| 45 | `daynight.probe_jump_pct = 40` | Retired: the 1.10.1 engine uses `daynight.jump_pct` (default 20, a different meaning: the lit level below the last look). | Delete the line; tune `jump_pct` if needed. |

### OSD, network and transport

| # | Wrong | What happens | Correct |
| --- | --- | --- | --- |
| 46 | `osd0_0.enabled = 0` in the file, then `POST {"osd0_0":{"enabled":1}}` | **Two faults.** (a) `osd0_0` is not a key at all — `osd_key()` wants dots (`osd0.0.enabled`), so the file line is an unknown key that is logged and dropped, and the POST section name matches nothing. (b) Even spelled right, an OSD **item** disabled at boot has no IMP region, so the POST persists and changes nothing visible. (Privacy masks are different — §2.7.) | `osd0.0.enabled = 1` in the file + restart; over HTTP, `{"osd0":{"0":{"enabled":1}}}`. |
| 47 | `osd0.0.font_size = 200` | Clamped to **128** (the ceiling was lowered from 256 because a 255-character item at 256 px could transiently allocate ~14 MB). | ≤ 128 |
| 48 | `osd0.0.text = Kamera #2` hand-edited, unquoted | The unquoted `#` opens an inline comment. The value is correct **until the next reboot**, then it is `Kamera`. | `osd0.0.text = "Kamera #2"` |
| 49 | `http.https = true` intending strict TLS | Since v1.9.11, `1` means **both schemes**; plaintext is accepted on the same port. | `http.https = 2` |
| 50 | `http.https = strict` (or `ture`, or `enabled`) | Parsed as **0** — plaintext. Warned since v1.9.12; before that, silent. | `0`, `1` or `2` |
| 51 | `http.port = 8080` | Clashes with `onvif_srvd`, which also listens there; whichever binds first wins, so ONVIF may fail to start. The default moved 8080 → 8880 in **v1.5.0** for exactly this reason (`CHANGELOG.md`). | `http.port = 8880` |
| 52 | `rtsp.mtu = 1400` for a camera reached over a VPN | Fragmentation and drops. 1200 is already the VPN-safe value; 1400 is a LAN-only optimisation. | `rtsp.mtu = 1200` |
| 53 | `rtsp.tls = 1` and assuming RTSPS is now active | Unlike HTTPS, RTSPS is **not fail-closed**: a broken cert or a failed bind leaves plain RTSP serving, with only a log line. | Check the boot log for `RTSPS requested but …`. |
| 54 | `srt.passphrase = secret` (6 characters) | libsrt requires **10–79**; timps refuses to run SRT at all rather than run it unencrypted. | A 10–79 character passphrase. |
| 55 | `srt.mode = caller` with `srt.host` unset | `srt.mode=caller but srt.host is empty - SRT disabled`. | Set `srt.host`. |
| 56 | `webrtc.enabled = 1` on a port where TLS is configured, reached over `http://` | Every WHEP POST gets **426**. (`1` was **never** a released default: 1.9.13 shipped `0`, and 1.9.14 went `0` → `1` → **`2`** within the one release. The compiled default today is `2`.) | `webrtc.enabled = 2`, or use `https://`. |
| 57 | `video0.codec = h265` with `webrtc.channel = 0` | WHEP answers **400** — WebRTC here carries H.264 only. | `h264` on the WebRTC channel. |
| 58 | `jpeg.enabled = 0` and `video0.jpeg = false` | `/snapshot.jpg` and `/stream.mjpeg` return **404 `no jpeg`**, and timelapse never gets a frame. | `video0.jpeg = true` with a unique `video0.jpeg_chn`. |
| 59 | `events.max_clients = 0` meaning "unlimited" | `<= 0` falls back to **8**, it does not disable the cap. | A real number. |
| 60 | `general.trace = 1` left on a production camera | Floods the 64 KB syslog ring with per-AU lines and announces itself as a debug build option. | `0` |
| 61 | The same key written twice in `timps.conf` | At load the **last** line wins; at the next rewrite the **first** is replaced and later duplicates are **deleted**. The meaning changes the first time that key is persisted. | Keep one line per key. |
| 62 | No `http.user` and no `rtsp.user`, then `curl` `/control` from a LAN host | **403 `local only`**, and the media endpoints are meanwhile fully public. **But this is not the shipped state** — `package/timps/files/timps.conf` sets `thingino`/`thingino` for both pairs, so a stock camera answers **401** and its media is closed. A 403 means the credentials were cleared by hand. | Use `X-Timps-Token`, or set credentials. |
| 63 | Leaving the shipped `http.user`/`http.pass` and `rtsp.user`/`rtsp.pass` at `thingino`/`thingino` | Every camera on the network shares one password, on RTSP **and** HTTP. Nothing warns about it; `GET /control` does not echo credentials. | Change all four in `/etc/timps.conf` (file-only) and restart. |

---

## 14. What NOT to advise

Plausible-sounding answers that are wrong in this code base. Each was checked
against the source named.

**Configuration**

1. **"The daemon will overwrite your config and eat your comments."** Mostly
   false. `config_write_keys()` (`src/config.c`) copies the file line by line,
   replaces only the lines whose key it owns, appends the rest, and commits
   atomically. **Full-line** comments, ordering and unknown lines survive. The
   one real loss: an **inline** `# comment` sitting on a key's own line is
   discarded when that key is rewritten, because `write_kv_line()` regenerates
   the whole line. Put notes on their own line.
2. **"There is a `/etc/timps.conf.example` that gets seeded on first boot."**
   There is not. `package/timps/timps.mk` installs `/etc/timps.conf`
   directly at build time. `package/timps/README.md` still says otherwise —
   that text is stale. (The repo's own `timps.conf.example` is a
   documentation file in the source tree, not something shipped.)
3. **"Out-of-range values are rejected, so if it was accepted it is valid."**
   Almost nothing is rejected. Numeric keys are **clamped** and enums are
   **coerced**, then the clamped value is persisted and echoed. `fps = 0`
   becomes 1; `codec = h265` on a T23 becomes `h264`.
4. **"`osd.hinting` and `osd.supersample` are config-file-only."** They are
   not. Both carry `F_CTRL` and are POST-able through `/control`; they are
   *restart-required*, which is a different thing. The genuinely file-only set
   is best stated as a **rule**, not a list, because a partial list keeps
   drifting. `POST /control` reaches only these sections:
   `image`, `audio`, `general`, `daynight`, `osd`/`osd<S>`, `video`,
   `privacy`, `sensor`, `motion`, `record`, `timelapse`. Therefore:
   - **Whole sections it never walks — every key in them is file-only:**
     `http.*`, `rtsp.*`, `jpeg.*`, `events.*`, `webrtc.*`, `srt.*`, `sim.*`.
     (That covers all credentials, tokens, ports and TLS paths.)
   - **Individual keys without `F_CTRL` inside a walked section:**
     `general.loglevel`, `general.imp_polling_timeout`,
     `general.osd_pool_size` (only `general.debug_modules` is POST-able);
     `video<N>.imp_chn` / `jpeg` / `jpeg_quality` / `jpeg_fps` / `jpeg_chn`;
     `osd<S>.<N>.logo` / `logo_w` / `logo_h` / `font_path`;
     `motion.on_motion`, `motion.cooldown_ms`;
     `daynight.switch_cmd`, `daynight.isp_path`, `daynight.irprobe_cmd`,
     `daynight.trace_path`.
   - **No table entry at all** (side effects in `set_kv()`), hence file-only:
     `general.syslog`, `general.trace`, `general.trace_ms`.
   - The exception in the other direction is `daynight.mode`: no `F_CTRL`, but
     hand-validated in `control.c`, so a POST does reach it.

   Keys in the second group are **named back** in the reply's `ignored` array,
   so a POST carrying one is not silently swallowed. Same rule in
   `docs/ai/config-keys.md` §1.3.
5. **"Set `videoN.max_gop` to control the keyframe interval."** It is
   reserved and ignored. `videoN.gop` is the key.
6. **"Use `motion.roi_x/y/w/h` to restrict the detection area."** Deprecated
   and ignored since the cell grid replaced them.

**Rotation and image**

7. **"Just set `videoN.rotation = 180` to turn the picture around."** Only on
   T40/T41. Everywhere else it is coerced to 0; use `image.hflip = 1` +
   `image.vflip = 1`.
8. **"90 is clockwise."** On T23/T40/T41 yes; **on T31, 90 is
   counter-clockwise** (kept numerically aligned with prudynt-t/raptor).
9. **"Rotation is just a config change, it applies live."** It is
   restart-required, and the advertised dimensions swap.
10. **"Force `image.running_mode` to fix a wrong-looking night image."**
    This is the documented cause of the purple/IR-tinted picture: it moves
    the ISP colour pipeline without moving the IR-cut filter or the
    illuminator. Drive the board hook instead.
11. **"Raise `daynight.night_gain` so it switches to night sooner."** On
    several SoCs the day and night pipelines rail at *different* ceilings. A
    `night_gain` above what the **day** meter can physically read removes day
    mode's only exit — measured as 88 minutes stuck in a railed-dark day
    mode on a T20.

**Streaming**

12. **"RTSP answers 453 (Not Enough Bandwidth) when the client limit is
    reached."** It answers a bare **503 Service Unavailable**, with no CSeq,
    and closes the socket. Some older documentation and source comments said
    `453`; that was never the behaviour.
13. **"Use multicast RTSP."** Not supported. A multicast-only `Transport:`
    gets `461 Unsupported Transport`.
14. **"Pause the RTSP stream."** `PAUSE` is not implemented; it answers
    `405` with `Allow: OPTIONS, GET_PARAMETER, TEARDOWN` and the media keeps
    running. That is deliberate — better than hanging.
15. **"Add a STUN or TURN server so WebRTC can traverse NAT."** There is
    nowhere to configure one. timps is **ICE-lite with a single host
    candidate**; WHEP only works on a directly reachable path.
16. **"WebRTC works in any modern browser."** **Firefox does not work** and
    that is still open — the answer carries a High-profile `profile-level-id`
    from the live SPS, which Firefox's baseline-only SDP refuses. Chrome and
    Chromium are the tested targets.
17. **"Bind the HTTP server to localhost only with `http.bind`."** There is
    no such key. `net_listen_tcp()` always binds `INADDR_ANY`. Use a
    firewall.
18. **"`http.adaptive_drop = 0` will fix the freezing preview."** It does the
    opposite for everyone else: instead of one slow client freezing on its
    last frame, the queue overflow triggers an IDR request on the **shared**
    encoder, spiking the bitrate for every viewer. The default `1` is the
    hardware-verified behaviour.
19. **"A `queue overflowed` or `AU exceeds max buffer` line means the camera
    is broken."** On a T23 at 1080p with stock defaults an occasional
    `AU exceeds max buffer` is expected — the classic rate controller is
    quality-seeking, so a complex-scene IDR legitimately reaches ~1 MB.
    Recovery is the next scheduled IDR. The lever is `video0.min_qp`.

**Auth and TLS**

20. **"Log out / clear the session cookie / send the CSRF token."** timps has
    **no cookies, no sessions and no CSRF token** (**since v1.9.28** only an
    `Origin` check on Basic/Digest POSTs, §8.1). Authentication is Basic,
    Digest, the `X-Timps-Token` header (or `?token=`), or the hard-coded
    127.0.0.0/8 bypass.
21. **"You are locked out after too many failed logins — wait it out."**
    There is **no lockout and no 429**; a failed login only waits 500 ms
    before its `401`, and `auth_fail_note()` writes a log line. (**since v1.9.28** RTSP drops the *connection* after
    5 rejected logins; reconnecting works immediately.) A `<N> failed login attempts` warning means
    someone is scanning, not that anything was blocked.
22. **"Set `auth_bypass`."** No such key exists.
23. **"The handshake warning means your certificate or TLS settings are
    broken."** For the `fatal alert … client rejects our cert` variant the message says
    the opposite in so many words: the **client** rejected our certificate.
    The usual cause is a self-signed cert whose SAN carries only the `.local`
    name while the user connects by IP.
24. **"Trust the certificate once in the WebUI and the preview will work."**
    Browsers track self-signed trust **per origin — scheme + host + port**,
    and a `fetch()`/XHR failure offers no click-through at all in Safari.
    That is why the init script symlinks timps's cert/key to uhttpd's.
25. **"Get a Let's Encrypt certificate for the camera."** Structurally
    impossible here: public CAs cannot issue for private IPs or `.local`
    names, HTTP-01 needs per-camera public exposure, and on a T31L rootfs
    with ~12 KB headroom even uacme does not fit. A private fleet CA is the
    documented alternative.
26. **"Enable the HTTP→HTTPS redirect."** `BR2_PACKAGE_THINGINO_UHTTPD_HTTP_REDIRECT`
    is a **dead Kconfig symbol**, and `S60uhttpd`'s "redirects to HTTPS"
    startup line is aspirational text — port 80 verifiably answers `200`.

**Operations**

27. **"If `timpsd` dies something will restart it."** **Nothing will.**
    `/etc/inittab` has no respawn line and `S95timps` is start/stop only.
28. **"Keep power-cycling until it comes up."** After the one-shot recovery
    reboot has been spent, timps says so explicitly and stays down. That
    message means the board needs looking at, not another reboot.
29. **"`S95timps restart` is safe."** Its wait-for-stop guard is defeated by
    its own unconditional pidfile delete, so a slow IMP/rmem teardown is
    followed immediately by a start on top of a still-exiting instance —
    exactly the ISP-init failure the guard exists to prevent. Worse, plain
    **`S95timps stop` can leave an orphaned, still-exiting `timpsd` with its
    pidfile already deleted**: `status` then reports "not running" while the
    ISP is still held, and the next `start` is refused by the singleton lock.
    Check `pidof timpsd`, not the pidfile. Prefer stop, wait, start — or
    reboot.
30. **"`scp` the page from `package/timps/files/www/` onto the camera."**
    Those files are **un-assembled** (~300 lines). `assemble_plugins.py` runs
    only at target-finalize and is what injects the plugin script tags. Copy
    from `$(O)/target/var/www/` instead.
31. **"`rm` the stale file in `$(TARGET_DIR)` and rebuild."** Target-finalize
    re-applies the per-package trees over it.
32. **"`make <pkg>-dirclean <pkg>` rebuilds the package properly."** It does
    not update `target/`. Use `make CAMERA=… IP=… rebuild-timps`, which adds
    `-reinstall` and `target-finalize`.
33. **"Edit `.config` to change a build option."** `force-config` deletes it,
    and `rebuild-%` depends on `force-config`. Use
    `user/<camera>/local.fragment`.
34. **"Flash with `ota-rootfs`, it is faster."** It writes the data partition
    with **no size check at all** and refuses an oversized rootfs only after
    remounting `/` read-only. After a from-scratch build, use full `make ota`.
35. **"The rootfs partition is N KB, that is the hardware limit."** The
    rootfs partition is **cut to fit the image at U-Boot build time**. The
    number on a given camera is the imprint of whatever image last fully
    flashed it.
36. **"The build failed loudly if the image was too big."** The pack-time
    size checks are `printf` only — the build exits 0 with an oversize
    image — and `ROOTFS PARTITION OVERFLOW` is arithmetically unreachable.
37. **"`GET /control`'s `version` tells you what is running."** It can lie:
    the version is computed from `git describe` against the override source
    directory at parse time, so a non-git override dir makes the binary
    report the pinned tag. There is a recorded incident where the flash tool
    reported success on cameras whose binary had not changed.
38. **"Remove `libgcc_s.so.1`, nothing links it."** uClibc `dlopen()`s it for
    `pthread_cancel` stack unwinding with no `DT_NEEDED` entry. Removing it
    aborts the daemon right after audio init.
39. **"Trust the encoder read-back after a live rate-control POST."** On a
    camera with no client attached, `encoder.<n>.rc` stays frozen forever
    because the channel is not encoding. Attach a client for a couple of
    seconds first.
40. **"`{"record":{"active":1}}` returned 200, so it is recording."** It is
    not a promise. Read `recording`, `write_errors`, `last_error`,
    `motion_gate_enabled` and `manual_off`.

---

## 15. Closing note for the assistant

This code base has one signature failure class, and the project says so
itself: **"accepted, persisted, faithfully echoed back — and silently
ignored."** It has recurred at least ten times. When a user says *"I set X
and nothing happened"*, the first hypothesis should not be that they typed it
wrong. Check, in this order:

1. Is the feature **compiled in**? (`caps`, `*.available`)
2. Is the key **known to this build**? (`GET /control?fields=1`, and the POST
   reply's `ignored` list)
3. Is it **live or restart-required**? (`caps.restart`, `caps.video_live`,
   the POST reply's `deferred_keys`)
4. Is it **supported on this SoC**? (`caps.image`, `caps.rotation`,
   `caps.motion`)
5. Was it **clamped or coerced**? (the POST reply's `applied` echo)
6. Only then: is the value wrong?

And one corollary from the project's own QA notes: *a test that configures a
value the daemon ignores does not fail — it quietly stops testing.* The same
is true of a support answer.

---

## 16. Shipped scripts, CGIs and helpers

Everything the thingino package puts on the camera besides `timpsd` itself
(`package/timps/files/`). Most "timps is broken" reports that are not about
`timpsd` are about one of these. Install rules are in
`docs/ai/config-keys.md` §22.2 and §22.10.

### 16.1 Init scripts and daemonside helpers

| File | What it does | Trigger | On failure | Pitfalls |
| --- | --- | --- | --- | --- |
| `/etc/init.d/S95timps` | `start \| stop \| restart \| status`. Provisions TLS certs, then `start-stop-daemon -S -b -m`. | Boot (runlevel 95), or by hand. | `stop` prints `timpsd still stopping...` and deletes the pidfile anyway. | `wait_stop` is ~5 s **or 50 s** (§11.6); `restart` can start on a still-exiting instance; no `reload`. |
| `/etc/init.d/S96onvif_discovery` | Builds `/etc/onvif.json` from `/etc/timps.conf` (+ a live `GET /control` fallback for auto-detected values) and starts `wsd_simple_server` per interface. | Boot, after S95timps. | Prints `Disabled` and **exits 1** in portal mode; with no reachable gateway yet it retries in the background for up to 10 min. | **Probe-gated install** — absent on an ONVIF-free image. Advertises a `snapurl` only for channels whose `videoN.jpeg` is on. |
| `/etc/init.d/S48webui-config` | Fixes stock `device.motors=true` reporting so a non-PTZ camera does not get a joystick. | Boot. | — | Installed only with `BR2_PACKAGE_THINGINO_WEBUI`; can be lost to the per-package merge (§9.2). |
| `/usr/bin/generate-timps-tls-certs.sh` | Self-signed cert/key generator. | `ensure_tls_certs()` step 5. | `S95timps` logs `TLS cert generation failed: <out>` via `logger -t timps`. | Installed only with `BR2_PACKAGE_TIMPS_TLS`; without it `ensure_tls_certs` silently gives up. |
| `/usr/libexec/agent/adapter.sh` (`agent-adapter`) | thingino-agent backend: reads file-only keys from `/etc/timps.conf` and live ones from `GET /control`. | thingino-agent. | — | Installed **unconditionally**, overwriting thingino-agent's null fallback. |

### 16.2 Day/night and motion

| File | What it does | Trigger | On failure | Pitfalls |
| --- | --- | --- | --- | --- |
| `/usr/sbin/color` | `POST {"image":{"running_mode":0\|1}}` over loopback; mirrors the mode into `/tmp/colormode.txt`. | `/usr/sbin/daynight`, i.e. `daynight.switch_cmd`. | Logs `POST <url> failed - color mode NOT set (timpsd down?)` and returns 1; the mode file is **not** written, so `color status` stays honest. | **No `case` arm for `http.https = 2`** → falls back to `http://`, gets a 426, day/night stops switching (§8.4). |
| `/usr/bin/timps-irprobe` | `light ir940\|ir850\|ir on\|off`, first pin that exists. | `daynight.irprobe_cmd`, the looks (illuminator off for 8 s). | Exits 1 when no switchable illuminator exists; timps then retires the silent probe and falls back to the audible IR-cut probe. | `off` arms a **detached 60 s watchdog** that re-lights the illuminator, nonce-checked through `/run/timps-irprobe.<type>` so a newer `on`/`off` invalidates it. Installed **unconditionally**, not under `DIAG_TOOLS`. |
| `/usr/sbin/timps-motion` | Motion → send2 bridge: snapshot over HTTP + `POST {"record":{"clip":…}}`, then runs the enabled `send2*` services. | `motion.on_motion`. | **Always `exit 0`** — timps never sees a failure. Logs `snapshot fetch failed …` / `clip capture failed …` **once** via `logger -t timps-motion`, gated by `/tmp/.timps-motion-nophoto` / `-noclip` (so once per boot until it recovers). | Returns immediately and **silently** while `/run/motors-active` exists (no log at all) — a PTZ move suppresses motion notifications. `flock -n /run/timps-motion.lock` drops overlapping events. Hardcodes `http://`, so `http.https = 2` breaks it. Installed unconditionally; with `TIMPS_CONTROL=n` the clip POST can never work. |
| `/usr/sbin/{daynight,ircut,light}`, `/etc/init.d/S06ircut` | thingino's board hardware drivers, installed **from the daynightd package**. | `daynight.switch_cmd` chain. | `'<cmd> <arg>' failed (rc=127)` in timps's log. | On an image where these are missing the IR-cut filter never moves — the recorded purple-image incident (§11.2). |

### 16.3 send2 / notifications

| File | What it does | Trigger | On failure | Pitfalls |
| --- | --- | --- | --- | --- |
| `/usr/sbin/send2common` | Shared helpers for the `send2*` services; `copy_photo` fetches a snapshot. | The `send2*` tools. | Silent — the notification goes out without media. | **Hardcodes `http://127.0.0.1:8880`** in `copy_photo`, so a non-default `http.port` *or* `http.https = 2` loses the photo. Installed only with WEBUI + `BR2_THINGINO_DEV_IPCAM` + `TIMPS_CONTROL`. |
| `/usr/sbin/telegram-cam-register` | Registers the camera (id from `soc -s`, else a MAC) under `thingino/cam` for the Telegram bot. | Setup / the Telegram service. | Honours `/etc/telegram-cam-registration.disabled`. | Same install guard as `send2common`. |

### 16.4 Audio

| File | What it does | Trigger | On failure | Pitfalls |
| --- | --- | --- | --- | --- |
| `/usr/sbin/play` | Enqueues `PLAY`/`STOP` onto timps's FIFO `/run/timps/audio_out`. `play stop` clears the queue. | WiFi-portal prompts, the post-upgrade chime, ESPHome/HA media_player. | `set -eu`, so a bad option or a missing FIFO exits non-zero; the caller usually ignores it. | Installed only with `BR2_PACKAGE_TIMPS_PLAY`; without it every one of those integrations is a silent no-op. The **backchannel always preempts** the play queue (§6.5). |

### 16.5 WebUI CGIs (`/var/www/x/`)

All of these `. /var/www/x/auth.sh` and `require_auth` first — they are
reachable by **any authenticated WebUI session**.

| File | What it does | On failure | Pitfalls |
| --- | --- | --- | --- |
| `x/ch0.jpg` (also `ch1`, `dl0`, `dl1`, and the `onvif/image*.cgi` symlinks) | Proxies `/snapshot.jpg?chn=N` over loopback; channel and `Content-Disposition` derive from the invoked name, `?chn=0\|1` overrides. | `502 Bad Gateway` with the body `snapshot unavailable` — deliberately, so an NVR sees a failure rather than a bodyless 200. | Reads `http.port`/`http.https` from the conf, but **no `2` arm** → always 502 on TLS-only (§8.4). |
| `x/timps-heartbeat.sh` + `x/json-heartbeat.cgi`, `x/json-heartbeat-slow.cgi` | The WebUI's live status poll; both CGIs are re-applied by a finalize hook (§9.2). | Empty response → the WebUI status panel goes blank. | Same missing `2` arm as `ch0.jpg`. |
| `x/json-recordings.cgi` | `GET` lists segments under `<record.dir>/<host>/records`; `?file=` streams one; **`?del=` deletes one.** | — | **Any authenticated WebUI session can delete recordings** through `?del=`. Path traversal is guarded (`safe()` + `within_base()`), deletion authority is not. |
| `x/json-timelapse.cgi` | `GET` indexes shot **folders**; `?seq=` lists one folder's frames; `?file=` serves one JPEG. | — | Indexes folders, not frames, on purpose — a 7-day tree at 10 s holds ~60k JPEGs. |
| `x/restart-prudynt.cgi` (also installed as `restart-timps.cgi`) | Backgrounds `/etc/init.d/S95timps restart`. | **Always answers `{"status":"ok"}`** before the restart even runs — the JSON says nothing about whether the daemon came back. | Inherits every `restart` hazard in §11.6. The name is prudynt's because the WebUI calls that URL; an unconditional "remove stock prudynt files" once deleted it (§9.1). |
| `x/timps-imp.cgi` | Generic `/control` POST bridge for WebUI pages. | — | One of the two scripts that **does** handle `http.https = 2`. |
| `x/timps-token.cgi` | Hands the per-boot `/run/timps.token` to the page, plus `port`, `tls` and a `scheme` of `http`/`https`/**`both`**. | When the token file is unreadable it returns `{"error":"no token available", …}` **with HTTP 200** — JS that only checks the status code sees success and then sends `X-Timps-Token: undefined`. | Only the per-boot token is ever exposed; a configured `http.token` never reaches the file. On `scheme: "both"` the page must follow its own protocol (mixed content / self-signed interstitial). |

### 16.6 Motors UI (`/var/www/motors-ui/`)

Installed only when `BR2_PACKAGE_THINGINO_MOTORS` **and**
`BR2_PACKAGE_THINGINO_STREAMER_TIMPS` are both set; `json-motor-token.cgi`
additionally needs `BR2_PACKAGE_THINGINO_MOTORS_WS`.

> **`json-motor.cgi`, `json-motor-params.cgi` and `json-motors-config.cgi` all
> `eval` a string built from request data.** `json-motor.cgi` does
> `eval $(echo "$QUERY_STRING" | sed "s/&/;/g")` — unquoted, so the query
> string is executed as shell. The other two `eval` `KEY="value"` assignments
> that `awk` builds from the POST body, which a `"` or a `$(…)` escapes. All
> three are behind `require_auth`, so this is a **privilege surface for any
> authenticated WebUI user**, not an unauthenticated one — but it is worth
> saying plainly rather than describing these as ordinary CGIs.

### 16.7 Diagnostics (`BR2_PACKAGE_TIMPS_DIAG_TOOLS`, default **n**)

| File | What it does | Pitfalls |
| --- | --- | --- |
| `/usr/bin/timps-selftest` (`timps-selftest.sh`) | End-to-end probe of the live daemon. | **It mutates the camera**: it toggles privacy regions 0 and 3 and starts/stops recording. A run killed part-way **leaves a privacy mask on the picture**. Handles `http.https = 2` correctly. Its `RESULT:` line is ANSI-coloured, so `grep -q "^RESULT:"` never matches on WARN/FAIL. |
| `/usr/bin/timps-dn-isp-log` | Periodic day/night + ISP sample logger (`dnlog.isp_syslog`). | **No cron entry is shipped** — nothing calls it. |
| `/usr/bin/timps-logcat-ship` | Ships the syslog ring somewhere. | Same: no cron entry, nothing calls it. |
