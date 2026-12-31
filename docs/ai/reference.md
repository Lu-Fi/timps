# timps — Reference for a thingino Community Support Assistant

**Audience: an AI assistant answering thingino user questions in Discord.**
This document describes `timps`, one of the streamer choices in thingino
firmware. Everything here is verified against the `main` branch of
<https://github.com/Lu-Fi/timps> and against `package/timps/` in a thingino
firmware tree.

Applies to timps v1.15.0 (source: `main`, 2026-12-15)

A statement marked **since vX** is new in that release — on an older camera
describe the previous behaviour. Changes of v1.11.0, v1.11.1 and v1.12.0 in `CHANGELOG.md` are marked
**since v1.11.0** / **since v1.11.1** / **since v1.12.0**.

## Where to find what

| Question | Document |
| --- | --- |
| "What is the exact default / range / apply mode of key `X`?" | **`docs/ai/config-keys.md`** — every config key, verified key by key against `src/config.c`. It owns the key tables; this file only summarizes them. |
| "What does this log line mean?" / "Why is the camera doing X?" | **`docs/ai/troubleshooting.md`** — log dictionary, error/status codes, misconfiguration gallery, and a "what NOT to advise" list of plausible-but-wrong answers. |
| Feature background and design rationale | **`docs/wiki/`** — the human wiki (`Configuration-Reference.md`, `Day-Night.md`, `Audio.md`, `Motion-Detection.md`, `Rate-Control-*.md`, …). |
| Everything else — what timps is, how it is built and gated, how to answer a user | this file. |
| OpenIMP or open-tx-isp itself (vendor vs open per SoC, open-stack-only features, env vars, module parameters) | the open stack's own assistant docs: [OpenIMP `AGENTS.md`](https://github.com/Lu-Fi/openimp/blob/next/AGENTS.md), [OpenIMP `docs/ai/`](https://github.com/Lu-Fi/openimp/tree/next/docs/ai), [open-tx-isp `AGENTS.md`](https://github.com/Lu-Fi/open-tx-isp/blob/next/AGENTS.md); live state in the [feature matrix](https://lu-fi.github.io/openimp/feature-matrix.html). |

If this file and `config-keys.md` disagree about a key, `config-keys.md` wins;
if either disagrees with the source, the source wins.

Rules for using this document:

- Prefer quoting exact key names, paths, endpoints and Kconfig symbols from
  here over paraphrasing. Wrong key names are the most common way to send a
  user on a dead end.
- Features in timps are **build-gated**. Before telling a user "do X", check
  whether X exists in their build. The camera answers that itself:
  `GET /control` → the `caps` object and the `*.available` flags. Always
  recommend that check instead of guessing from a version number.
- If a user's camera runs **prudynt-t** (the thingino default streamer), none
  of the config keys below apply. prudynt uses `/etc/prudynt.cfg`, a different
  format and a different control interface. Ask which streamer is installed
  (`ls /usr/bin/timpsd` or "does your WebUI show a timps version?") before
  giving timps-specific instructions.

---

## 1. What timps is

`timps` = "Tiny IMP Streamer". A single-binary (`/usr/bin/timpsd`), pure-C
RTSP / fragmented-MP4 / MJPEG streamer for Ingenic-SoC IP cameras, written
directly against the vendor `libimp` library. No live555, no libconfig, no
libwebsockets, no libschrift. Stripped binary is roughly **360 KB** (mipsel)
(unverified — depends on the enabled `USE_*` set; measure the actual build).

- Source: <https://github.com/Lu-Fi/timps>
- Docs (in-repo wiki, `docs/wiki/`): `Home.md`, `Architecture.md`,
  `Building.md`, `Configuration-Reference.md`, `HTTP-Control-API.md`,
  `Streaming-Protocols.md`, `Day-Night.md`, `Audio.md`, `Motion-Detection.md`,
  `Recording-Timelapse.md`, `Rate-Control-Bandwidth.md`,
  `Rate-Control-Parameters.md`, `Logging.md`, `Testing-QA.md`,
  `Platform-SDK-Support.md`. Also `docs/rotation.md` and
  `docs/sdk-feature-gaps.md`.
- Config file: `/etc/timps.conf`, plain `key = value`
- Init script: `/etc/init.d/S95timps` (start/stop/restart)
- Command line: `timpsd [-c <config>] [-v] [-V|--version] [--check-libs]`.
  `-v` is **verbose** (DEBUG level), not version: it starts the daemon.
  `-V`/`--version` (**since v1.10.0**) prints `timps <version>` and
  exits; `--check-libs` (**since v1.10.0**) checks the libimp and
  exits (§11). An unknown argument exits 2 (since v1.9.30).
- Per-boot control token: `/run/timps.token`
- Default HTTP port **8880**, RTSP **554**, RTSPS **322** (when enabled)

### Why a user might choose timps over prudynt-t

Grounded differences (do not oversell — these are the ones verifiable from
timps's own source/docs):

| Aspect | timps |
| --- | --- |
| Config format | flat `key = value` in `/etc/timps.conf` (prudynt uses a libconfig-style `/etc/prudynt.cfg`) |
| Control API | `POST`/`GET /control` JSON over plain HTTP + `GET /events` SSE push |
| Dependencies | libimp + pthread only; AAC/TLS/SRT/Opus are optional links |
| Day/night | built in (`USE_DAYNIGHT`), replaces thingino's separate `daynightd` |
| Recording | built-in fMP4 segment recording to SD + native JPEG timelapse |
| WebRTC | optional WHEP endpoint (`/webrtc/whep`), LAN/VPN only |
| SRT | optional MPEG-TS over SRT, listener or caller |
| Speaker | owns `IMP_AO` natively — no `/bin/iac` / ingenic-audiodaemon needed |
| Per-stream OSD | independent overlay set per video stream, own TrueType rasterizer |

Do **not** claim timps is faster/better than prudynt in general terms; stick to
feature presence and the config/API differences above.

### Supported SoCs

**T10, T20, T21, T23, T30, T31, T40, T41, C100**, plus **T32 and T33**
(experimental, OpenIMP only, since v1.13.0).

The Buildroot package has one hard exclusion: `depends on !BR2_SOC_FAMILY =
"a1"` (no Ingenic A1). Everything else is a capability difference, not an
exclusion:

- Encoder API split: "new" (`IMP_Encoder_SetDefaultParam`) on **T31, C100,
  T40, T41**; "classic" (manual `IMPEncoderChnAttr`) on **T10, T20, T21, T23,
  T30**. This is why `videoN.bitrate` means different things (see §7).
- ISP tuning API split: `ISP_NEW_TUNING_API` only on **T40/T41** — several
  `image.*` knobs do not exist there (highlight depress, sinter/temper NR,
  max again/dgain, manual WB, ISP hflip/vflip). Exception: T41 built with
  OpenIMP (`USE_OPENIMP`) has `ae_compensation` and sinter NR (since v1.9.33)
  and temper NR (since v1.10.0). T40 has `ae_compensation` and `max_again`
  since v1.12.0, with the vendor and the OpenIMP libimp.
- T30 (since v1.12.0, vendor and OpenIMP libimp): `sinter_strength`,
  `temper_strength` and `dpc_strength` map 0..255 onto 50..150 % (128 = 100 %),
  `drc_strength` (RawDRC, 0 = off) and `defog_strength` (AntiFog modes);
  `colorfx` only with OpenIMP; no `scene`, no `hue`. Encoder ROI is
  `effective` on T30 with OpenIMP. H.265 on T30: vendor as configured,
  OpenIMP only with `OpenIMP_Cap_H265` (else h264 with a WARN).
- `audio.alc_gain` (analog PGA) exists only on **T21, T31, C100**.
- Rotation: hardware I2D on **T40/T41**, FrameSource rotate on **T31** and,
  with OpenIMP only, on **T10/T20/T21** sub streams (since v1.10.0) and on
  **T23/T30** (since v1.12.0); each needs an OpenIMP that rotates on that
  SoC, see `config-keys.md`. None on **C100** or with the vendor libimp on
  T10/T20/T21/T23/T30.
- A host build with no `PLATFORM_*` macro (`make sim`) reports every
  capability, so the WebUI can be exercised without hardware.

This list is the v1.12.0 state and changes per release. On a camera the live
answer is `GET /control` `caps`; per-SoC overview:
[`docs/wiki/Platform-SDK-Support.md`](../wiki/Platform-SDK-Support.md); OpenIMP
state: <https://lu-fi.github.io/openimp/feature-matrix.html>.

---

## 2. Enabling and building timps

timps is a Buildroot package, **`package/timps`**, in the thingino firmware
tree.

Select it in `make menuconfig`: **Streamer Packages → Streamer → timps**
(Kconfig symbol `BR2_PACKAGE_THINGINO_STREAMER_TIMPS`; the streamer is a
`choice`, so selecting timps deselects prudynt/raptor/strero). That enables
`BR2_PACKAGE_TIMPS`. Then `make` and flash as usual.

### Kconfig options → `USE_*` build flags

`package/timps/timps.mk` translates each Kconfig bool into a `USE_*` make
variable. **If a feature is compiled out, no config key can turn it on.**

| Kconfig symbol | Build flag | Default | Gates |
| --- | --- | --- | --- |
| `BR2_PACKAGE_TIMPS_FAAC` | `USE_FAAC` | y | AAC audio encode via libfaac. Without it `audio.codec = aac` is unavailable; use `pcmu`/`pcma`. |
| `BR2_PACKAGE_TIMPS_CONTROL` | `USE_CONTROL` | y | `/control` and `/events` endpoints, the token machinery, live settings + persistence (~15 KB). |
| `BR2_PACKAGE_TIMPS_DAYNIGHT` | `USE_DAYNIGHT` | y | The automatic day/night thread. Off → status reports `enabled=0` and `image.running_mode` is whatever was last set. |
| `BR2_PACKAGE_TIMPS_RECORD` | `USE_RECORD` | y | SD recording + `/control` clip capture (~11 KB). Off → `caps.record.available=0`. |
| `BR2_PACKAGE_TIMPS_TIMELAPSE` | `USE_TIMELAPSE` | y | Periodic JPEG timelapse (~4 KB). Off → `caps.timelapse.available=0`. |
| `BR2_PACKAGE_TIMPS_TLS` | `USE_TLS` | y | HTTPS (`http.https`) + RTSPS (`rtsp.tls`) via mbedTLS. Selects `BR2_PACKAGE_MBEDTLS`. Off → `tls.available=0` in `GET /control` and TLS keys are inert. |
| `BR2_PACKAGE_TIMPS_WEBRTC` | `USE_WEBRTC` | y | `POST /webrtc/whep`. **Depends on `TIMPS_TLS` and `TIMPS_CONTROL`**, selects `BR2_PACKAGE_MBEDTLS_DTLS_SRTP`. Off → `caps.webrtc` key is **absent** from `GET /control`. |
| `BR2_PACKAGE_TIMPS_WEBTORRENT` | `USE_WEBTORRENT` | n | **Since v1.14.0.** Remote viewing through public WebTorrent trackers (§8a). Implies `USE_WEBRTC`. Off → `caps.webtorrent` **absent**. |
| `BR2_PACKAGE_TIMPS_SRT` | `USE_SRT` | n | MPEG-TS over SRT (libsrt). Off → `srt.available=0`. |
| `BR2_PACKAGE_TIMPS_STREAM_OPUS` | `USE_STREAM_OPUS` | n | `audio.codec = opus` for RTSP/RTP (links bare libopus, not opusfile). |
| `BR2_PACKAGE_TIMPS_BACKCHANNEL` | `USE_BACKCHANNEL` | n | ONVIF audio backchannel (RTSP client → speaker), native `IMP_AO`. |
| `BR2_PACKAGE_TIMPS_BC_AAC` | `USE_BC_AAC` | n | AAC decode on the backchannel (libhelix-aac). Depends on BACKCHANNEL. G.711 always works without it. |
| `BR2_PACKAGE_TIMPS_BC_WS` | `USE_BC_WS` | **y on TLS builds**, else n | Browser-microphone WebSocket at `/talk` (~8 KB). Depends on BACKCHANNEL + CONTROL. |
| `BR2_PACKAGE_TIMPS_PLAY` | `USE_PLAY` | n | System-sound play queue + `/usr/sbin/play` (FIFO at `/run/timps/audio_out`). WAV/PCM16/G.711. |
| `BR2_PACKAGE_TIMPS_PLAY_OPUS` | `USE_PLAY_OPUS` | n | Ogg-Opus decode in the play queue (opusfile). Needed for thingino's stock `.opus` sounds. |
| `BR2_PACKAGE_TIMPS_OSD_HINTING` | `USE_OSD_HINTING` | n | Compiles the OSD geometric autohinting pass (~2 KB). |
| `BR2_PACKAGE_TIMPS_DIAG_TOOLS` | — | n | Installs `timps-selftest`, `timps-logcat-ship`, `timps-dn-isp-log`. |
| `BR2_PACKAGE_TIMPS_DROP_LIBSTDCPP` | — | n | Target-finalize hook that removes `libstdc++.so.6` when nothing links it (flash saving on small rootfs). |

Up to v1.12.0 there was also `BR2_PACKAGE_TIMPS_ROTATE` (`USE_ROTATE`, default
n) for `videoN.rotation`; since v1.12.1 rotation is always built.

There is also an **"Audio backchannel preset"** choice bundling the
interdependent audio knobs:

- `..._AUDIO_PRESET_MANUAL` (default) — set the individual options yourself.
- `..._AUDIO_PRESET_FULL` — BACKCHANNEL + BC_AAC + PLAY + PLAY_OPUS +
  thingino-sounds in Opus. ~395 KB of extra libraries; fits T31-family flash,
  too large for a ~5 MB T20 rootfs.
- `..._AUDIO_PRESET_MINIMAL` — BACKCHANNEL + PLAY with G.711 sounds only, no
  extra codec libraries. Confirmed on a T20 with a ~5 MB rootfs.

### Standalone cross-compile (no firmware tree)

```sh
git clone --recurse-submodules https://github.com/Lu-Fi/timps
cd timps
make PLATFORM=T31 CROSS_COMPILE=mipsel-linux-
make strip PLATFORM=T31 CROSS_COMPILE=mipsel-linux-
```

`PLATFORM ∈ {T10 T20 T21 T23 T30 T31 T32 T33 T40 T41 C100}` (T32/T33
experimental, OpenIMP only). Link-time optimisation
is on by default (`USE_LTO=1`, `-flto=auto`, needs GCC 10+, since v1.10.1);
`USE_LTO=0` builds per file. IMP headers come from the
`gtxaspec/ingenic-headers` git submodule under `include/` — a clone without
`--recurse-submodules` will fail to build (fix: `git submodule update --init`).

Host simulation without hardware: `make sim` → `./timpsd-sim -c timps.conf`,
fed by `sim.video0` / `sim.video1` / `sim.audio` / `sim.jpeg` file paths.

**Important caveat to relay:** a standalone `build.sh`/`make` binary and the
firmware package binary are usually **not compiled with the same feature set**
(the firmware package links mbedTLS, a plain `make` does not). The version
string cannot tell them apart. Use `GET /control`'s `tls.available`,
`srt.available` and the `caps.*` flags.

---

## 3. The config file

**Path: `/etc/timps.conf`. Format: flat `key = value`, `#` comments,
sections are just key prefixes.** No nesting, no JSON, no libconfig.
`timps.conf.example` in the repo is the fully commented reference.

Changes made through `POST /control` are written back into this file (only the
changed keys, atomic tmp+rename). Hand edits need a restart:
`/etc/init.d/S95timps restart`.

The thingino package ships a **trimmed** `/etc/timps.conf` (about 46 active
keys) — most keys are absent and the compiled-in defaults apply. Notably it
ships `rtsp.user`/`rtsp.pass` and `http.user`/`http.pass` all set to
**`thingino`/`thingino`**, `motion.on_motion = /usr/sbin/timps-motion`, and
`general.debug_modules = daynight`.

### Section map

| Prefix | Governs |
| --- | --- |
| `general.` | Log level, per-module debug, syslog, IMP polling timeout, OSD pool size |
| `sensor.` | Sensor model / I²C address / fps / width / height (all optional — auto-detected from `/proc/jz/sensor/sensor0/`) |
| `image.` | ISP tuning: brightness, contrast, NR, WB, flips, day/night running mode, FrontCrop window (`image.fcrop_*`, **since v1.10.0**; `image.fcrop_upscale_pct` **since v1.11.0**) |
| `video0.` / `video1.` | Per-stream encoder: codec, geometry, fps, bitrate, rate control, GOP, QP, rotation, RTSP path, piggyback JPEG |
| `jpeg.` | The dedicated JPEG/MJPEG encoder channel (`/snapshot.jpg`, `/stream.mjpeg`) |
| `osd.` and `osd<S>.<N>.` | Global OSD settings, and per-stream overlay items |
| `privacy<S>.<N>.` | Privacy cover rectangles per stream |
| `roi<S>.<N>.` | Encoder ROI regions (per-region QP) per stream — **since v1.10.0**, tiered per SoC |
| `audio.` | Mic capture, codecs, DSP, speaker, backchannel, `/talk` |
| `rtsp.` | RTSP server: enable, port, MTU, credentials, RTSPS |
| `http.` | HTTP server: enable, port, preview channel, credentials, token, TLS cert paths, `http.https` |
| `webrtc.` | WHEP endpoint gating and UDP media ports |
| `srt.` | SRT output mode, port, latency, streamid, passphrase |
| `events.` | `/events` SSE: enable, stats period, client cap |
| `motion.` | IVS motion grid, sensitivity, hook |
| `record.` | Local SD recording |
| `timelapse.` | Periodic JPEG timelapse |
| `daynight.` | Automatic day/night detection |
| `sim.` | Host-simulation file inputs (ignored on device) |

### Key reference with real defaults

A **summary** only. `docs/ai/config-keys.md` is the exhaustive, code-verified
table (default, range, apply mode, and what each key actually does) and is the
one to quote when a user asks about a specific key.

**`general.`**
```
general.loglevel            = 2      # 0 err, 1 warn, 2 info, 3 debug
general.debug_modules       =        # comma list, max 8; raises those modules to DEBUG
general.syslog              = 1      # also log to syslog (visible in `logread`)
general.imp_polling_timeout = 500    # ms
general.osd_pool_size       = 1024   # KB
general.fs_keepalive        = 1      # 1/on (default since v1.12.0), -1/auto (on: open-stack T23/T40/T41), 0/off; restart
```
Module tags for `debug_modules`: `MAIN CONFIG CTRL DAYNIGHT HAL_ING HTTP HUB
MOTION OSD REC RTSP SRT TL HAL_SIM TLS AAC bc spk TRACE WEBRTC talk events
CLIENT`. This key is live over
`/control` — no restart needed, which matters because raising the global level
destroys the 64 KB syslog ring you were trying to read.

**`sensor.`** — `model`, `i2c_addr`, `fps`, `width`, `height`. All optional;
omitted values are read from the kernel sensor registry. A configured value
always wins. T40/T41 and the host sim have no registry, so set them there.

**`image.`** (all 0..255 unless noted, 128 = neutral; all live-applicable)
`brightness`, `contrast`, `saturation`, `sharpness`, `hue`, `hflip`, `vflip`,
`anti_flicker` (0 off / 1 = 50 Hz / 2 = 60 Hz; default 1 since
v1.10.0, 2 up to v1.9.33 — match the mains frequency, see
`troubleshooting.md` §3.1), `running_mode` (0 day, 1 night),
`ae_compensation`, `max_again` (160), `max_dgain` (80), `sinter_strength`
(spatial NR), `temper_strength` (temporal NR), `dpc_strength`,
`defog_strength`, `drc_strength`, `highlight_depress` (0), `backlight_compensation`
(0), `core_wb_mode` (0 = auto), `wb_rgain`, `wb_bgain`, `ae_it_max_us`
(opt-in cap on AE integration time), `fcrop_enable`/`fcrop_x`/`fcrop_y`/
`fcrop_w`/`fcrop_h` (FrontCrop window), `fcrop_upscale_pct` (**since
v1.11.0**, -1 = leave the driver's value, at most `caps.fcrop.upscale_max`;
T23/T31 OpenIMP only).
`wb_rgain`/`wb_bgain` (manual WB, `core_wb_mode = 1`): **since
v1.10.0** clamped per SoC — 0..255 on T10/T20/T30 (Q7, unity 128), 0..4095 on
T21/T23/T31 (Q8, unity 256), 0..65535 elsewhere.
**since v1.9.21** `GET /control` also returns read-only
`image.wb_live` = `{"rgain":R,"bgain":B}`, the gains in effect right now (in
auto: what AWB picked). POSTing them with `core_wb_mode=1` switches to manual
without a visible change. Missing where `ISP_HAS_WB` is unset (T40/T41).
Which of these the SoC really supports is listed in `caps.image`. A key outside
it is not applied and not persisted by `POST /control`; the reply names it in
`"unsupported"` (422 `not_supported_on_soc`, `"ok":false`, when nothing else
was accepted). A value already in the config file (for example left from
another libimp or build) is read and silently skipped, so switching back to a
vendor libimp is safe.

**`video0.` / `video1.`**
```
videoN.enabled   = 1
videoN.codec     = h264            # h264 | h265
videoN.width/height/fps          # 1920x1080 / 640x360; unset: a smaller known
                                  #   sensor size instead (no upscale, since v1.10.0)
videoN.bitrate   = 3000 / 512      # kbps (meaning differs per SoC, see §7)
videoN.rc_mode   = cbr             # cbr|vbr|fixqp|smart|capped_vbr|capped_quality
videoN.gop       = 50
videoN.profile   = 2               # 0 baseline, 1 main, 2 high
videoN.qp        = 35              # fixqp only
videoN.min_qp    = 20
videoN.max_qp    = 45
videoN.quality_lvl / change_pos / i_bias_lvl / fluc_lvl   # classic SoCs only
videoN.mbrc      = 0               # T20 only, restart: macroblock QP control (CPU-heavy)
videoN.rotation  = 0               # 0|90|270 (+180 T40/T41), per-SoC, restart
videoN.buffers   = 2
videoN.rtsp_path = /ch0 | /ch1
videoN.imp_chn   = 0 | 1
videoN.jpeg      = true            # piggyback JPEG encoder at this resolution
videoN.jpeg_quality / jpeg_fps / jpeg_chn
```

**`jpeg.`** — `enabled` (**compiled default 0**; the shipped example file sets
it to 1), `width` 640, `height` 360, `quality` 75, `fps` 5, `imp_chn` 2,
`snapshot_path` (optional periodic file dump). With the dedicated channel off,
`/snapshot.jpg` and `/stream.mjpeg` without `?chn=` fall back to the first video
stream that has `videoN.jpeg = true` (which defaults to on), so they still work
— just at that stream's resolution rather than `jpeg.width`×`jpeg.height`.

**`rtsp.`** — `enabled` 1, `port` 554, `mtu` 1200 (548–1472), `user`, `pass`,
`tls` 0, `tls_port` 322.

**`http.`** — `enabled` 1, `port` 8880, `preview_chn` 1, `adaptive_drop` 1,
`user`, `pass`, `token` (empty), `token_file` `/run/timps.token`,
`https` 0 (tri-state), `tls_cert` `/etc/ssl/certs/timps.crt`, `tls_key`
`/etc/ssl/private/timps.key`.

**`webrtc.`** — `enabled` (**default 2 on `USE_WEBRTC` builds**), `port` 0,
`port_max` 0, `channel` 0.

**`srt.`** — `enabled`, `port` 9000, `mode` (`listener` default | `caller`),
`host` (caller), `channel` 0, `latency_ms` 120, `streamid`, `passphrase`.
Without a passphrase a listener is open to anyone — `streamid` is plaintext;
**since v1.9.28** timps says so at start when RTSP/HTTP credentials are set.

**`events.`** — `enabled` 1, `stats_ms` 2000 (0 = no stats events),
`max_clients` 8. Startup-only, deliberately not settable via `/control`.

**`audio.`** — `enabled` 1, `codec` `aac` (aac|pcmu|pcma|opus|none),
`codec2` (`pcmu` default on `USE_WEBRTC` builds, else off), `samplerate` 16000,
`channels` 1, `bitrate` 32, `volume` 80, `gain` 25, `alc_gain` 0,
`high_pass` **1**, `agc` 0, `agc_target_dbfs` 10, `agc_compression_db` 0,
`ns` 0, `mute` 0, `aec` 0, `talk_ws` 0, `force_stereo` 0,
`spk_enabled` 1, `spk_volume` 80, `spk_gain` 25, `backchannel` 0,
`backchannel_codec` `pcmu`, `backchannel_rate` 16000.

**`osd.`** — `enabled` 1, `monitor_stream` 0, `font_path`
`/usr/share/fonts/default.ttf` (empty = built-in bitmap font),
`supersample` 2 (1–4), `hinting` 1. Items:
`osd<S>.<N>.{enabled,type,text,x,y,font_size,color,transparency,
outline,outline_color,logo,logo_w,logo_h,font_path}`. `type` is `text` or
`logo`. Position convention: `0` = centered on that axis, positive = from
left/top, negative = from right/bottom. Text placeholders: strftime tokens plus
`{hostname} {ip} {mac} {fps} {bitrate} {uptime}`, stream-scoped `{fpsN}` /
`{bitrateN}`, and any `{name}` written into `/tmp/timps_osd.vars`
(`name = value` lines). **since v1.9.28** that path is fixed and `osd.vars_file` no
longer exists (see `docs/ai/config-keys.md` §8); on v1.9.27 the key still
works.
`font_size` is absolute pixels and is **not** auto-scaled per stream.
Legacy `osd<N>.<field>` keys still load and apply to every stream.

**`privacy<S>.<N>.`** — `enabled`, `x`, `y`, `w`, `h`, `color` (0xAARRGGBB).
Max 4 regions per stream (`caps.privacy.max_regions`).

**`motion.`** — `enabled` 0, `monitor_stream` 0, `sensitivity` 128 (0–255,
mapped to the SDK's 0–4), `cols` 5, `rows` 5, `cooldown_ms` 5000, `hold_ms` 800,
`skip_frames` 5, `on_motion` (path to an executable, run without a shell and
without arguments).

**`record.`** — `enabled` 0, `channel` 0, `mode` (`continuous` | `motion`,
default motion), `dir` `/mnt/mmcblk0p1`, `name`
`%Y%m%d/%H/%Y%m%dT%H%M%S`, `segment_s` 60, `pre_roll_s` 3, `post_roll_s` 10,
`min_free_mb` 200, `audio` 1. Files land in `<dir>/<hostname>/records/`.
**since v1.9.28** a `record.dir`/`timelapse.dir` on the root filesystem (the SD
mount point with no card) is refused instead of recording into flash; `/tmp`
is allowed.

**`timelapse.`** — `enabled` 0, `channel` 0, `dir` `/mnt/mmcblk0p1`, `name`
same strftime pattern, `interval_s` 60, `keep_days` 7 (0..3650 **since v1.9.28**). Files land in
`<dir>/<hostname>/timelapses/`.

**`daynight.`** — `enabled` 1, `mode` `auto` (|`schedule`), `day_gain` 768,
`night_gain` 4096, `day_confirm_s` 30, `jump_pct` 20 (**since v1.10.1**),
`color_pct` 3 (**since v1.11.0**, 0 = off),
`heartbeat_s` 14400, `heartbeat_max_s` 64800, `interval_ms` 2000,
`switch_cmd` `daynight`, `irprobe_cmd` `timps-irprobe`, `isp_path`
`/proc/jz/isp/isp-m0`, `history_s` 0 (max 172800), `trace_path` (tmpfs only),
plus the optional calendar: `time_night_start` / `time_day_start` (HH:MM),
`sun_latitude` / `sun_longitude`, `sun_sunrise_offset_min` /
`sun_sunset_offset_min`.

**Keys that are file-only (never settable over HTTP)** — say so if a user
reports a POST being ignored (the common ones; `config-keys.md` marks every
key): `general.loglevel`, `general.imp_polling_timeout`,
`general.osd_pool_size`, `motion.cooldown_ms`,
`motion.on_motion`, `daynight.switch_cmd`, `daynight.isp_path`,
`daynight.irprobe_cmd`, `daynight.trace_path`, `events.*`, `rtsp.*`, `http.*`,
`srt.*`, `webrtc.*`, `jpeg.*`. By contrast `osd.supersample` and `osd.hinting`
**are** POST-able on current `main`, but are restart-required (read once at OSD
setup), so a POST that "does nothing" there is expected until a restart.

**Retired `daynight.*` keys** (a user's old config may still contain them;
they parse but are ignored, with one warning each): `probe_min_gap_s`,
`probe_confirm_s`, `boot_probe`, `diagnose_thresholds` (**since v1.10.1**),
`probe_jump_pct`, `probe_settle_s`, `ref_delay_s`, `ir_ratio_night`,
`ir_ratio_day`, `ir_min_headroom`, `boot_settle_s`, `transition_s`, `learn`,
`state_path` and the older ones listed in `config-keys.md`.

**Aliases that still work**: `videoN.mode` → `rc_mode`, `record.segment` →
`segment_s`, `osd0.0.stroke` → `outline`,
`daynight.total_gain_day_threshold` → `day_gain`,
`daynight.total_gain_night_threshold` → `night_gain`, and the legacy flat
`/control` form `{"force_mode":"night"|"day"}` → `image.running_mode`.

---

## 4. Stream endpoints — and which to recommend

| Endpoint | Notes |
| --- | --- |
| `rtsp://<ip>:554/ch0` | Main stream, video + audio. Path is `video0.rtsp_path`. |
| `rtsp://<ip>:554/ch1` | Sub stream (`video1.rtsp_path`). |
| `rtsps://<ip>:322/chN` | Only when `USE_TLS` and `rtsp.tls = 1`. |
| `http://<ip>:8880/` | Browser preview page (fMP4 over MSE). |
| `http://<ip>:8880/stream.mp4` | Fragmented MP4 — works in ffplay/VLC and browsers. |
| `http://<ip>:8880/snapshot.jpg` | Latest JPEG frame. |
| `http://<ip>:8880/stream.mjpeg` (alias `/mjpeg`) | MJPEG multipart. |
| `…?chn=N` | Selects a video stream. On `/snapshot.jpg` and `/stream.mjpeg` it is **strict** — it picks that stream's piggyback JPEG encoder and 404s if `videoN.jpeg` is off, with no fallback. On `/stream.mp4` and the player page `/` it falls back to `http.preview_chn`, then to `0` if that stream is boot-disabled. |
| `…?embed` | Player page only: any path containing the substring `embed` renders without the heading, for an `<iframe>`. |
| `/stream.mjpeg?boundary=X` | Overrides the multipart boundary (to match what a proxy already announced). Sanitised to `[A-Za-z0-9_-]`, other bytes become `_`; default and empty-result fallback is `msmjpeg`. |
| `http://<ip>:8880/control` | JSON control API (`USE_CONTROL`). |
| `http://<ip>:8880/events` | SSE push stream (`USE_CONTROL`). |
| `wss://<ip>:8880/talk` | Browser mic → camera speaker (`USE_BC_WS`). |
| `http://<ip>:8880/webrtc/whep` | `POST` SDP offer (`?chn=N` picks the stream, default `webrtc.channel`); `DELETE /webrtc/whep/<id>` (`USE_WEBRTC`). |
| `srt://<ip>:9000` | MPEG-TS over SRT listener (`USE_SRT`, `srt.enabled = 1`). |

**Which transport to recommend:**

- **NVR / Frigate / Home Assistant / long-term reliability** → RTSP.
- **A browser tab, any browser, tolerant of a second or two of latency** →
  `/stream.mp4` (fMP4/MSE). This is the WebUI's default player.
- **Low latency in a browser, on the LAN or a VPN** → WebRTC/WHEP — but only
  Chromium-family browsers are a safe recommendation (see §8).
- **A still image for automation** → `/snapshot.jpg` (on-demand, cheap).
- **Contribution over an unreliable/NAT'd link to a remote receiver** → SRT in
  `caller` mode.

**RTSP path matching is forgiving, not strict.** `find_video_by_path()`
(`src/rtsp/rtsp.c`) tries each **boot-enabled** stream's `rtsp_path` as a
prefix, and if none matches **falls back to the first boot-enabled stream**.
So `rtsp://<ip>/anything` serves `ch0`, and `rtsp://<ip>/ch1` on a camera with
`video1.enabled = 0` also serves `ch0` — silently, at ch0's resolution.
`404 Not Found` on DESCRIBE/SETUP means **no video stream is enabled at all**,
not "that path is wrong". A user who insists they are watching the substream
and sees main-stream dimensions has usually hit this.

**On-demand encoding:** every stream is only captured and encoded while at
least one client is attached. There is nothing to configure. Two consequences
worth telling users: idle CPU is near zero, and **a live `encoder.<n>.rc`
readback will look frozen on a camera nobody is watching** — attach a client
for a couple of seconds before trusting it.

**`HEAD` for health checks.** Three different behaviours, and the difference
matters if a monitoring system polls the camera:

| Path | `HEAD` behaviour |
| --- | --- |
| `/snapshot.jpg` | **Grabs a real frame** and returns its true `Content-Length`, body suppressed. This *does* wake the JPEG pipeline — it is a full snapshot minus the bytes. |
| `/stream.mp4`, `/stream.mjpeg` | Headers only (including the MJPEG boundary). **No encoder wake-up**, no subscription. |
| `/events` | Headers only, **no SSE body and no client slot consumed** — it does not count against `events.max_clients`. |
| `/control` | Same as `GET`: the JSON is built and its `Content-Length` reported, then the body is suppressed. |

So a `HEAD /stream.mp4` liveness probe is free, while a `HEAD /snapshot.jpg`
probe costs a frame every time.

---

## 5. Authentication and access control

One gate covers `/control`, `/events`, and the HTTP media endpoints
(`/stream.mp4`, `/stream.mjpeg`, `/snapshot.jpg`, `?chn=N` forms). A request
passes if **any** of these holds:

1. **Loopback** — peer is `127.0.0.0/8`. This is how an on-device WebUI always
   works without a password.
2. **A token** — the random **per-boot token** written to `http.token_file`
   (`/run/timps.token`, mode 0640), or the optional persistent secret
   `http.token` (never written to the token file). Send it as
   **`X-Timps-Token: <token>`** (preferred) or **`?token=<token>`** (the only
   form `<img>`, `<video src>` and `EventSource` can use). **A token never
   unlocks RTSP.**
3. **HTTP Basic or Digest** — `http.user`/`http.pass`, falling back to
   `rtsp.user`/`rtsp.pass`. The 401 challenge offers Digest first, then Basic.

**The token list is exactly these paths**, and nothing else:
`/stream.mp4`, `/snapshot.jpg`, `/stream.mjpeg`, `/mjpeg`, `/control`,
`/events`, `/talk` (`USE_BC_WS`) and `/webrtc/…` (`USE_WEBRTC`). **The player
page `/` and `/index.html` are deliberately not on it.** With `http.user` set,
`http://<cam>:8880/?token=…` answers **401** while
`http://<cam>:8880/stream.mp4?token=…` works — the page is reachable only from
loopback or with Basic/Digest. A WebUI that embeds the player in an
`<iframe>` therefore needs real credentials, not a token; embedding
`/stream.mp4?token=…` in a `<video>` does not.

**CORS and preflight.** The same path list gets `Access-Control-Allow-Origin`
reflection and answers `OPTIONS` with `204` **before any auth** (a preflight
carries no credentials by design). Two details worth knowing:

- **Private Network Access.** When a browser sends
  `Access-Control-Request-Private-Network: true` (Chrome's PNA, for a page
  hosted off the LAN reaching a LAN device), the preflight echoes
  `Access-Control-Allow-Private-Network: true`. It is echoed **only when
  asked**, never volunteered, and **since v1.10.1** only when the `Origin`
  host equals the `Host` header's host (the camera's own WebUI) or the URL
  carries a valid `?token=`: a foreign page is no longer let into the LAN
  just because the camera still has default credentials. On the media paths of an open
  camera (no `http.user`/`rtsp.user`) neither the PNA grant nor any CORS header
  is sent unless the URL carries a valid `?token=`.
- The WHEP `201 Created` adds
  `Access-Control-Expose-Headers: Location`, so the browser can actually read
  the session id it has to `DELETE` later.

**RTSP accepts Basic *and* Digest.** `rtsp_check_auth()` tries
`auth_rtsp_digest()` and then `auth_http_basic()`, and the `401` offers both
challenges — so `rtsp://user:pass@<ip>/ch0` works with Basic-only clients and
embedded NVRs, not just Digest-capable ones. Digest is additionally bound to
the nonce issued on **that connection**, so a sniffed Digest header cannot be
replayed; a sniffed Basic header can, which is the reason to prefer RTSPS on
an untrusted segment. Auth is enabled by setting `rtsp.user`/`rtsp.pass`.
**since v1.9.28** an RTSP connection is closed after **5 rejected logins**, and one
that has not reached `PLAY` within **60 s** of connecting — not a lockout, a
client can reconnect. Since v1.10.0 a connection that has not
authenticated within **15 s** is closed too (a player that prompts the user
for the password has 15 s from connect), each failed Basic/Digest attempt
(RTSP and HTTP) waits 500 ms before its `401`, and once half the slots are
taken one peer may hold only 3 (RTSP) / 4 (HTTP) unauthenticated connections
older than 1 s (**since v1.15.1** also at most 6 / 8 of any age); with every
slot taken the oldest such connection is closed so the next client's retry
gets in. **Since v1.15.1** a wrong `?token=` / `X-Timps-Token` is treated like
a wrong password (500 ms, counted in the failed-login report); up to v1.15.0
it got its `401` at once and without a log line. A browser tab still holding
the per-boot token of an earlier timpsd run is counted the same way.

### The empty-credentials case (important for security questions)

While **both** `http.user` and `rtsp.user` are empty:

- The **media** endpoints and the RTSP stream are reachable by anyone on the
  network with **no authentication**. This is deliberate ("an unconfigured
  camera streams on the LAN out of the box").
- `/control` and `/events` are **not**: a non-loopback request is refused with
  `403` when no credentials are configured. So config state cannot be read or
  changed off-device without credentials or a token.

The thingino package ships `thingino`/`thingino` for both, so most fielded
cameras are not in the empty case. Advise users to change these.

CORS: media endpoints send `Access-Control-Allow-Origin: *` only when
credentials are configured, a valid token was presented, or the peer is
loopback (on an open camera any web page could otherwise read the video);
`/control` and
`/events` reflect the request `Origin` (with `Vary: Origin`, allow-listing the
`X-Timps-Token` header, no credentials). `OPTIONS` preflight is answered `204`
before auth runs.

**since v1.9.28** a `POST` authenticated by Basic/Digest whose `Origin` host differs
from its `Host` header's host is refused with `403 bad origin` (CSRF: browsers
re-send cached HTTP credentials on cross-site form posts). Token and loopback
requests, and clients that send no `Origin` (curl, scripts), are unaffected.
Ports are not compared.

**since v1.10.1** every non-loopback HTTP request is checked against
DNS rebinding: its `Host` header must be an IP literal (any address, v4 or
`[v6]`), `localhost`, the camera's hostname, `<hostname>.<anything>`
(`garage.local`, `garage.fritz.box`) or an entry of the file-only key
`http.allowed_hosts` (reverse proxies; `*` turns the gate off). Otherwise the
answer is `421 Misdirected Request` with the body `host not allowed`, and a
rate-limited WARN names the refused host. Requests without a `Host` header
pass; `timps-qa.sh` and tools using `http://<ip>:8880` are unaffected. If a
user reaches the camera by a DNS alias that does not start with its hostname,
add that name to `http.allowed_hosts` and restart.

Useful shell snippet for a user on the camera or a LAN host:

```sh
T=$(ssh root@<cam> cat /run/timps.token)
curl -s -H "X-Timps-Token: $T" http://<cam>:8880/control
```

---

## 6. The `/control` API

### `GET /control`

Returns the full in-memory config plus read-only status as one JSON document
(~8 KB). Top-level keys:

`version`, `persist_pending`, `caps`, `image`, `audio`, `sensor`, `video`, `osd`, `osd0`, `osd1`,
`privacy`, `daynight`, `motion`, `encoder`, `jpeg_reuse`, `queue_drops`, `record`,
`timelapse`, `srt`, `tls`, `last_errors`.

- `version` is the compiled-in git-describe string of the running binary. This
  is the reliable way to check "did the new firmware actually come up", which a
  flash tool's success message does not prove.
- `persist_pending` (**since v1.10.1**) — changed keys not yet written to
  `/etc/timps.conf` (see the rate limit under POST). Wait for `0` before
  reading or replacing the file.
- `last_errors` holds the last WARN/ERROR per module — useful when the syslog
  ring has already recycled.

#### Read-only status leaves

Everything above is echoed config *except* these. None of them is settable;
several answer a support question no other endpoint can. (`GET /control` can
answer **`500 control json too large`** if the document overruns its 22 528-byte
cap — see the POST limits below.)

| Object | Leaves | Notes |
| --- | --- | --- |
| `encoder.<N>` | `registered`, `left_pics`, `left_stream_bytes`, `left_stream_frames`, `cur_packs`, `work_done`, `au_drops`, `ave_bitrate` **on T31 only**, and `telemetry` (`frames`, `bytes`, `idr`, `fps`, `kbps`, `encode_us_avg`, `encode_us_max`) **on T40/T41 with OpenIMP** (`OpenIMP_Encoder_GetTelemetry`, cumulative since the channel was created) | Straight from `IMP_Encoder_Query`. A channel whose query fails (stream disabled, host sim) is **omitted entirely** rather than reported as zeros. **`au_drops` = producer-side drops** (oversized AU, pool OOM in the encode thread) — the only exact count, since the log throttles those to every 20th event. Distinct from the top-level **`queue_drops[]`, which counts consumer-queue evictions.** |
| `encoder.<N>.rc` | `rc_mode`, then whichever of `bitrate`, `max_bitrate`, `qp`, `min_qp`, `max_qp`, `i_bias_lvl`, `change_pos`, `quality_lvl`, `static_time`, `frm_qp_step`, `gop_qp_step`, `adaptive_mode`, `gop_relation`, `fluc_lvl`, `ip_delta`, `pb_delta`, `max_psnr`, `rc_options`, `max_picture_size` the current mode and SDK actually carry | What the encoder **holds right now**, read back from `IMP_Encoder_GetChnAttrRcMode` — deliberately separate from the configured `videoN.*` block so written and held values can be compared. Fields the mode/API does not carry are omitted, not zeroed. On new-API SoCs `bitrate`/`max_bitrate` are raw SDK values (**unit unverified**). Frozen on a camera with no client attached (see §4). |
| `jpeg_reuse` | `available`, `reused`, `skipped` | **Since v1.12.0.** `available` = 1 on a `USE_OPENIMP` build whose libimp exports `OpenIMP_Encoder_StreamIsReused`. While the JPEG encoder is busy (or rmem is short) OpenIMP hands out the channel's last picture again (up to 5 s old, current timestamp); `reused` counts those, summed over all JPEG channels since start. timps does not publish up to 4 of them in a row (`skipped`), so `/snapshot.jpg` waits for a fresh picture; the 5th goes out so MJPEG never stalls. `reused` climbing steadily = the JPEG path is starved by the video encoders (lower `jpeg_fps` / resolution). Always 0 on vendor libimp. |
| `srt` | `enabled`, `port`, `channel`, `mode` (`listener`/`caller`), `connected`, `stats_age_s`, `rtt_ms`, `bw_mbps`, `rate_mbps`, `retrans`, `loss`, `drop` | **`stats_age_s = -1` means no receiver has been connected long enough for a sample** — the other numbers are then meaningless, not zero-valued facts. |
| `timelapse` | `count`, `last_t`, `free_mb`, `last_file` | **since v1.9.28** `free_mb` is refreshed every 10 s by the timelapse thread (`-1` until the first sample), not measured per request. |
| `record` | `recording`, `write_errors`, `last_error`, `last_error_age_s`, `motion_gate_enabled`, `manual_off`, `bytes`, `free_mb`, `file` | `last_error_age_s = -1` = no error recorded. `manual_off` is the manual stop latch (§6 commands). **since v1.9.28** `free_mb` is refreshed every 10 s by the recorder thread, so a wedged card no longer stalls `GET /control`. |
| `motion` | `active[]`, `last_ms`, `max_cells`, plus the echoed grid config | **`active[]` is row-major**: index = `row * cols + col`, length `cols * rows`. **`last_ms = -1` means "never"**, not "just now". `max_cells` is the SDK budget, the same number as `caps.motion.max_cells`. With OpenIMP motion v2 (a `USE_OPENIMP` build whose libimp exports `OpenIMP_IVS_MoveGetResultEx`) three more keys appear while its analysis runs: `v2`:1, `suppress` (hold-off reasons: 1 day/night, 2 gain jump, 4 brightness jump, 0 none) and `objects` = `[{id,x0,y0,x1,y1,strength,age}]` in pixels of the monitored stream (strength 0..1000). |
| `daynight` | `mode` (**int** 0 = day / 1 = night) *and* `dn_mode` (**string**), `brightness` (%), `total_gain`, `exposure`, `ae_luma`, `night_baseline`, `day_trigger`, `sun_computed_sunrise`, `sun_computed_sunset`, … | `total_gain` is the IMP `[24.8]` linear scale (**256 = 1.0×**). **`exposure` is the value the decision actually runs on** — `total_gain` scaled by the AE integration-time ratio, so it equals `total_gain` in a dark scene and drops far below it in a bright one. Quote `exposure`, not `total_gain`, when answering a day/night question; `total_gain` is kept for continuity with existing pages. `night_baseline` is the illuminator-lit night level at the last look (or the darker level it followed after 60 s 10 % above it), `day_trigger` the bar the reading **without** IR must fall below to ask for a day check (since v1.10.1 both are always published). **Since v1.12.0** `day_trigger` is the bar actually used, after the near-day rule and `k`, so it can be below `day_gain`. **Since v1.11.0** `color_trigger` (`"on"`, `"off"` = `color_pct` 0, no switchable illuminator, schedule or disabled, `"unavailable"` = this libimp gives no per-zone AWB statistics) and `color_dev_pct` (the lit picture's colour change since the last look in %, `-1` without a reference, e.g. in day or the first seconds after a look) belong to `daynight.color_pct`. `sun_computed_*` read `"--:--"` where the sun does not rise or set (polar latitudes). It also echoes the settable keys (`day_gain`, `night_gain`, `day_confirm_s`, `jump_pct`, `jump_hold_s` (since v1.13.4), `color_pct`, `heartbeat_s`, `heartbeat_max_s`, `interval_ms`, the Idle-Dark and calendar keys). The frozen-constant echoes of v1.10.0 (`ir_ratio_*`, `probe_settle_s`, …) are gone with the 1.10.1 engine. |
| `last_errors` | `{"<MOD>": {"level","age_s","count","msg"}}` | One entry per module that has logged, with the most recent message and how many times it repeated. Useful once the 64 KB syslog ring has recycled. On v1.9.27 an entry captured before NTP sync shows an `age_s` of ~56 years; **since v1.9.28** ages are monotonic. |
| `video.<N>.rotation_state` | int | **Since v1.10.1** (up to v1.12.0 only in `USE_ROTATE` builds). `0` = stream runs as configured at the last start; else the `2xx` code why it runs unrotated (table in [`error-codes.md`](error-codes.md)). Refers to the running pipeline, not to a POSTed-but-not-restarted rotation. |
| `video.<N>.rotate_path` | string | **Since v1.11.0** (up to v1.12.0 only in `USE_ROTATE` builds). How the running stream is rotated, i.e. in which frame overlays live: `"off"` = not rotated (also a refused rotation); `"hw"` = OSD/privacy over the whole rotated frame (OpenIMP, and T40/T41 `180`); `"band"` = vendor libimp 90/270: OSD/privacy in rotated coordinates but only within the top `eff_width` rows (lower ones are moved up). OSD, privacy and the motion grid always use `eff_width`×`eff_height` coordinates. Absent = timps before 1.11.0. `"sw"` (the removed T23 software rotate) only from timps ≤ 1.11.1. |
| `osd<S>.<N>.type` | `"text"` or `"logo"` | Read back as a **word**, unlike `record.mode` and `audio.backchannel_codec`, which read back as numbers. |

### The `caps` object — capability announcement

**This is the mechanism that tells a client what this specific build on this
specific SoC supports.** Always steer a user (or a UI) to branch on `caps`,
never on a version number, because the same version string can be two
differently-compiled binaries.

| `caps` field | Meaning |
| --- | --- |
| `caps.err_v` | **Since v1.10.1.** Version of the numeric error-code table ([`error-codes.md`](error-codes.md)), currently `1` |
| `caps.image[]` | The `image.*` keys this SoC actually supports. **Since v1.10.0** an OpenIMP-only key whose setter the running libimp does not export is left out (see §11, mixed installs) |
| `caps.audio[]` | The `audio.*` keys this build/SoC supports |
| `caps.osd[]` | The OSD item fields that apply **live** (`text,x,y,font_size,color,transparency,outline,outline_color`) |
| `caps.restart[]` | Restart-only keys: the sections `"video"`/`"sensor"` (except `rtsp_path` and `caps.video_live`), plus — since v1.9.20 — every `F_RESTART` key of `audio.*`/`osd.*` as `"audio.codec"`, `"osd.font_path"`, …. v1.9.19: `["video","sensor","osd.enabled"]` |
| `caps.video_live[]` | The `videoN.*` keys this build can push to a running encoder |
| `caps.capped_rc` | **Since v1.12.0.** `1` = `rc_mode` `capped_vbr`/`capped_quality` run as capped modes (vendor T31/C100/T40/T41, OpenIMP T31, OpenIMP T40/T41 exporting `OpenIMP_Cap_CappedRc`); `0` = they run as plain VBR (classic SoCs T10–T30, OpenIMP T40/T41 without the symbol). Report only, nothing changes. On an OpenIMP T40/T41 build started on a vendor libimp it reads `0` although the vendor runs them capped. Sim: `1` |
| `caps.rtsp_max_clients` / `http_max_clients` / `events_max_clients` | Concurrent-client ceilings (refusal points: RTSP, HTTP and events all answer `503`) |
| `caps.motion` | `{available, max_cells}` — `available` = build has the IMP_IVS move API |
| `caps.privacy` | `{available, max_regions}` — `available` reflects whether an OSD group actually exists in the running pipeline |
| `caps.rotation[]` | Applicable rotation values, e.g. `[0,90,180,270]`; `[0]` on an SoC without a rotate path. Always present since v1.12.1; up to v1.12.0 absent when `USE_ROTATE=0` |
| `caps.record` / `caps.timelapse` | `{available: 0|1}` |
| `caps.backchannel` | `{available, talk_ws}` — `talk_ws` is the *effective* mode: 0 not served, 1 served TLS-required, 2 served plaintext-ok |
| `caps.play` | `{available, sounds:[...]}` — enumerates playable files |
| `caps.webrtc` | `{available, enabled, chn_select}` — same 0/1/2 meaning as `talk_ws`; `chn_select:1` = the POST honours `?chn=N`. **Key absent entirely** when `USE_WEBRTC=0` |
| `caps.framesource` | `{keepalive, cfg}` — **since v1.10.0.** `keepalive` = 1 when this start resolved `general.fs_keepalive` to on (video FrameSources held enabled until stop), `cfg` = the raw `-1`/`0`/`1`. On the sim it reports the resolution only (no FrameSource there). |
| `caps.roi` / `caps.fcrop` | **Since v1.10.0.** Encoder ROI and ISP FrontCrop: `tier` = `effective` (device-tested), `experimental` (call returns 0, effect unverified), `unsupported`, or `sim`. `caps.roi` adds `regions`, `align:16`, the QP ranges and `streams[]` (`ok`/`off`/`h265`/`rotated`/`unsupported`); `caps.fcrop` adds `live`, `min:64`, `sensor:[w,h]`, `state` (`off`/`on`/`rejected`/`failed`/`unsupported`), `min_win`, `zoom_max`, `upscale_pct` (the driver's current value) and **since v1.11.0** `upscale_max` (ceiling of `image.fcrop_upscale_pct`: 100 on T23/T31 OpenIMP with the driver parameter, else -1). T10/T20/T21 ROI and FrontCrop and, **since v1.12.0**, T30 ROI with OpenIMP are `effective` (device-tested by the OpenIMP maintainer, not by timps); T23 ROI with OpenIMP is `effective` when the libimp exports `OpenIMP_Cap_T23HelixRoi`, else `unsupported` (since v1.10.1); T23/T31 FrontCrop (OpenIMP) is `effective` and live when the driver has `fcrop_upscale_pct`, otherwise `experimental` (T23 with `live` 0, start-only); tier table in config-keys.md §10a. |
| `caps.daynight` | `{available, ir_idle}` — **since v1.10.0.** `available` = built with `USE_DAYNIGHT`; `ir_idle` = 1 when `daynight.ir_idle_off` could act on this start (it needs the FrameSource keepalive). |

The tier and SoC notes in this table are the v1.12.0 state; the `caps` of the
running camera always win, and the OpenIMP side is tracked at
<https://lu-fi.github.io/openimp/feature-matrix.html>.

Note the deliberate convention: a key that is **absent** (`caps.webrtc`;
`caps.rotation` up to v1.12.0) means "this binary has no such endpoint/feature at all", which
`{"available":0}` could not distinguish from "compiled in but switched off".

`GET /control` also carries `tls:{available,https,rtsps,rtsps_port}` and
`srt:{available,...}` as top-level objects with the same "was this binary built
with it" semantics.

### Scoped GET sub-endpoints

| Query | Returns |
| --- | --- |
| `?fields=1` | Inventory of every POST-able config field, grouped by section. Generated from the same tables the POST walks, so it cannot drift. |
| `?stats=1` | Small object: per-stream `gop`/`profile`/`rc_mode` + `IMP_Encoder_Query` backlog. Exists so a stats card does not poll the whole document. **Since 1.11.0** also `system`: `ncpu`, `load` (`/proc/loadavg` 1/5/15 min), `mem_total_kb` / `mem_avail_kb` (`MemAvailable`, or `MemFree+Buffers+Cached-Shmem-Mapped`, at least `MemFree`, on pre-3.14 kernels), `cpu_pct` (whole machine busy %, all cores together) and `timps_cpu_pct` (timpsd's own share of the whole machine on the same scale, so it is ≤ `cpu_pct`; `top` per-core % = this × `ncpu`), `timps_rss_kb` (resident set). The two CPU values are integer `/proc/stat` tick deltas since the previous sample (HZ=100: ~0.5 % steps on one core over 2 s): a sample is held for at least 2 s, so concurrent or quicker polls get the same value; `-1` on the first request and after a gap over 30 s. Computed on request, no thread. |
| `?clients=1` | Connected streaming clients: `ip`, `port`, `proto` (`rtsp/udp`, `rtsp/tcp`, `rtsps`, `fmp4`, `mjpeg`, `events`, `webrtc`, `srt`), `chn`, `since_s`, `kbps` (per client, measured at read time), `bytes` (total sent since connect, since 1.9.25), `lat_ms` (sensor capture -> send per client, averaged; all media protocols, -1 for `events`; since v1.9.26), `drops` (media packets dropped on send; as of v1.12.0 only RTSP/UDP counts them, on `ENOBUFS`/unreachable; since v1.10.0), `agent` (User-Agent; Frigate sends `FFmpeg Frigate/<ver>`). Snapshots and `/control` itself are not listed. Since 1.9.24. **Since v1.9.26** the log has the same per client: `[CLIENT] + <proto> <ip>:<port> chn=N agent="…"` on connect and `- … after Ns, N bytes` on disconnect (`/events` only at DEBUG) — `logread \| grep CLIENT` answers "who was connected when" after the fact. |
| `?dn_history=1[&last=N\|&since=S][&max=N]` | Day/night decision series from the in-RAM ring sized by `daynight.history_s`. Rows are arrays `[t, gain, exposure, luma, bright%, mode]`; ≤600 rows/response, cursor paging via `next`/`head`/`oldest`/`lapped`. |

### `POST /control`

Nested JSON, sections matching the config prefixes. Every recognized key is
applied to the in-memory config, live-applied via the HAL where a path exists,
pushed to other `/events` subscribers as a `config` event, and persisted back
to `/etc/timps.conf` in one batched atomic write.

```sh
curl -X POST http://127.0.0.1:8880/control -d '{
  "image": {"brightness":140,"running_mode":1},
  "audio": {"volume":90,"gain":30},
  "video": {"0":{"bitrate":3500}},
  "motion": {"enabled":1,"sensitivity":140,"cols":5,"rows":5},
  "daynight": {"day_gain":1200}
}'
```

Non-setting **commands** that also go through POST:

- `{"record":{"active":1|0}}` — manual start/stop override
- `{"record":{"clip":"/tmp/x.mp4","seconds":6}}` — one-shot fMP4 clip (this is
  what send2/Telegram motion videos use). Constraints, all in `record_clip()`:
  the path **must start with `/tmp/`** and must contain no `..` component;
  `seconds <= 0` becomes **6** and `seconds > 30` is clamped to **30**; only
  one clip at a time. **The POST blocks for roughly `seconds`** — it runs the
  capture on the HTTP worker thread — so a client timeout below that looks like
  a failure on a clip that was actually taken. A refused clip counts as
  `rejected`, so a body carrying nothing else answers **409**, not 200.
  On v1.9.27 the capture held the apply lock, so every other `POST /control`
  (and a second clip) waited behind it for up to `seconds + 5` s.
  **since v1.9.28** it runs after that lock is released: other POSTs proceed, and a
  clip requested while one is still being written is refused (`clip busy,
  skipped …`, counted in `rejected`). A symlink in **any** component of the
  path is refused, not just in the last one.
- `{"daynight":{"probe":1}}` — arm one look (illuminator off for 8 s) on the next tick;
  **rejected** (not silently ignored) if the camera has no `daynight.irprobe_cmd`
- `{"speaker":{"play":"chime_1.wav"}}` / `{"speaker":{"stop":1}}` — play queue
  (`USE_PLAY`), file validated against the sounds directory

Response body (same shape whatever the status):

```json
{"ok":true,"accepted":2,"changed":1,"rejected":0,"not_persisted":0,"pending":0,
 "deferred":0,"deferred_keys":[],"ignored":[],
 "applied":{"image.brightness":"255"}}
```

- `accepted` — known fields applied, including no-op rewrites and clamped
  writes, plus commands carried out.
- `changed` — the subset that differed and was persisted.
- `rejected` — known keys with refused **values**, plus failed commands.
- `not_persisted` — applied live but not written: the request changed more
  keys than the 48-slot persist list holds, or the file write failed (full or
  read-only `/etc`). Tell the user to split the request or fix `/etc`; those
  values are gone after a reboot. **Since v1.13.0** also every
  changed key of a request with a top-level `"persist":false` (or `0`): it is
  applied and announced on `/events` like any other, but `/etc/timps.conf` is
  not touched, so a restart brings back the file value. Meant for board
  scripts (a day/night hook setting `sensor.fps` or `image.sharpness` for the
  night). A restart-only key posted this way is stored in memory only and so
  never takes effect.
- `pending` (**since v1.10.1**) — changed keys queued for the rate-limited
  write. timps rewrites `/etc/timps.conf` at most once per 3 s: a change after
  a quiet 3 s is written before the reply (`pending` 0), further changes
  inside the window are written together when it ends (≤ ~4 s), at shutdown
  (`S95timps stop/restart`, `reboot`) and at once when the request carries a
  restart-required key (`deferred` > 0). Only a power cut inside the window
  loses them. A dragged slider no longer rewrites the flash on every step.
- `deferred` / `deferred_keys` — changed keys persisted but not applied to the
  running pipeline this request: `videoN.*`/`sensor.*` (never `rtsp_path`, which
  is live), and since v1.9.20 the restart-only `audio.*`/`osd.*`
  keys too.
- `ignored` — key names this build did not apply (typo, wrong section, gated
  out, or no write path). Fully prefixed, e.g. `"video1.quality_level"`.
- `applied` — echo of the **effective** value after clamping.
- `errors` (**since v1.10.1**) — `{"<key>":<code>}`, **present only when
  non-empty**: a numeric reason per key that was refused (`101`), unknown
  (`102`), file-only (`103`), absent on this SoC (`104`), or a
  `videoN.rotation` this build cannot apply (`201`) or the next start would
  refuse (`202`..`206`; stored anyway). `errors_truncated: true` = list
  short. Full table with fixes: [`error-codes.md`](error-codes.md).
- `truncated` / `deferred_truncated` / `ignored_truncated` — present and `true`
  when the matching list overran its buffer (`applied` 512 B, `deferred_keys`
  1024 B, `ignored` 512 B). **The counts stay exact; only the lists are
  short.** When one of these flags appears, do not reason from the list —
  re-read the state with `GET /control`.

**Request size limits.** The request line and headers must fit one
**4096-byte** connection buffer (**since v1.15.1** a larger head gets
`431 Request Header Fields Too Large`; before, it was served truncated, and a
head ending in bare `\n\n` waited out the 5 s deadline); **since v1.10.1** the body may be up to
**8192 bytes** regardless of them (before: 4096 minus the header bytes,
roughly 3.5 KB, less with big cookies). A larger declared
`Content-Length` is refused with **`413 Payload Too Large` / `body too large`**
rather than silently truncated and half-applied. A full OSD or privacy batch
can reach this; split it. A request using **`Transfer-Encoding`** instead of
`Content-Length` gets **`411 Length Required`** — this catches some proxies and
Python `requests` called with a generator body. A POST with no
`Content-Length` at all has an empty body and answers **`400` / `not_json`**
(the 411-on-missing-length rule is the WHEP endpoint's, not `/control`'s). In the other direction,
`GET /control` answers **`500` / `control json too large`** if the response
overruns its 22 528-byte cap.

Status codes and their `reason` discriminators:

| Status | `reason` | Meaning | Advice to the user |
| --- | --- | --- | --- |
| 200 | — | At least one known field applied (partial success is still 200) | Check `rejected` and `ignored` |
| 400 | `not_json` | Body was not one balanced JSON object (also: no `Content-Length`, trailing data) | Client bug |
| 400 | `body_truncated` | Since v1.10.0: fewer body bytes than `Content-Length` arrived; nothing applied | Resend |
| 405 | — | Since v1.10.0: a method other than GET/HEAD/POST (OPTIONS is the preflight) | Use POST |
| 500 | `reply_too_large` | Since v1.10.0: the reply did not fit its buffer; the change was applied | Re-`GET`, report it |
| 422 | `unknown_fields` | Parsed, but **no key this build knows** | Check spelling **and** whether the feature is compiled in (`caps`) — retrying identically will never work |
| 409 | `values_rejected` | Keys were all known, all values refused | Key names were right, fix the values |
| 411 | — | `Transfer-Encoding` instead of `Content-Length` | Send a fixed-length body |
| 413 | — | Body over 8192 bytes (since v1.10.1; before: headers + body over 4096) | Split the request |
| 503 | `oom` | Allocation failure | Retry; not a client error |
| 503 | `busy` | **since v1.10.1**: another POST has held the apply lock for 10 s (a libimp call that does not return) | Retry later; if it persists the supervisor restarts timps within ~30 s (`a /control request has been inside libimp for N s`) and the one-shot recovery reboot follows |
| 503 | `shutting_down` | **since v1.9.28**: the daemon is shutting down and no longer accepts POSTs | Not a client error; the next boot will |
| 421 | — (plain-text body `host not allowed`) | **since v1.10.1**: any path, the `Host` header names neither an IP, the camera's hostname nor an `http.allowed_hosts` entry (DNS-rebinding guard) | Use the IP or hostname, or add the name to `http.allowed_hosts` |
| 403 | — (plain-text body `bad origin`) | **since v1.9.28**: a Basic/Digest-authenticated POST from a page on another host (CSRF guard) | Use the token, or post from the camera's own host |

#### Test pattern (since v1.11.0)

`{"testpattern":{"mode":0..5, "obj_size":N, "obj_contrast":N, "obj_speed":N, "obj_cell_x":N, "obj_cell_y":N, "ae_hold":0|1, "awb_hold":0|1}}`
switches the OpenIMP test pattern: 0 off, 1 static pattern (ramps,
checkerboard, colour bars, logo), 2 moving square + frame counter, 3 motion
test (objects in an 8x6 grid), 4 the sensor's own test pattern through the
whole ISP (OpenIMP next 736b0f7+; `ae_hold` 1 = AE frozen while it runs,
default; `awb_hold` 1 = fixed WB gains; both restored on leaving), 5
(**since v1.11.1**) a still pattern written into the middle of the ISP, after
sharpening, so colour processing, scaler and encoder handle it and the OSD is
drawn on top: only where `OpenIMP_TestPattern_Supported(5)` says so
(`caps.testpattern.isp_mid` = 1; OpenIMP c5fedf2a+, T23 so far), otherwise
rejected.
`caps.testpattern.sensor` = 1 (with `sensor_name`, `sensor_desc`) when the
running sensor has a table entry; otherwise mode 4 is rejected. A command, never persisted. Only where the
libimp exports `OpenIMP_Cap_TestPattern` (`caps.testpattern.available`);
elsewhere it is rejected. While a pattern runs, day/night is held in day mode
(IR-cut in, illuminator off) and starts over with its boot check when it is
switched off. `GET /control` reports `testpattern` = `{mode, frames,
objects_shown, objects_active, eval:{motion, objects, hits, misses,
false_alarms, lat_avg_ms, lat_max_ms}}`; in mode 3 every object appearance is
matched against the motion detection (needs `motion.enabled`): a motion cell
over the object's grid cell turning active while it is shown or up to 1.5 s
after is a hit, a rising cell while no object is up a false alarm, an object
without one a miss; cells that stay active (frame counter, OSD clock) count
for nothing. Without object parameters mode 3 runs timps' own script: 16
moving 32 px objects, one every 6 s, each in another cell (OpenIMP motion v2
ignores objects that only appear, and learns a spot that repeats); the score
is complete after about 100 s. Measured on a T23 with OpenIMP: 15/16
detected, 0 false alarms, about 1.1 s delay.

### `GET /events` (SSE)

```sh
curl -N "http://<cam>:8880/events?stream=motion,daynight,stats&token=$T"
```

Event types: `motion`, `daynight`, `stats`, `config`. `?stream=` selects a
subset (default: all four). `motion` and `daynight` emit their full current
state once on connect. The stream opens with the preamble
`retry: 3000` followed by the comment `: connected`, and a `: ping` comment
arrives whenever nothing else has gone out for ~12 s.
`events.enabled = 0` → the endpoint answers `404`; above `events.max_clients`
→ `503 busy`. Browsers must use `?token=` because `EventSource` cannot set
headers.

**One `/events` connection per page.** Browsers allow only 6 HTTP/1.1
connections per host:port, and each SSE subscriber, `/stream.mp4` and
`/stream.mjpeg` holds one for its lifetime. A page that opens several
`EventSource`s (or several tabs on the same camera) runs out, and its
`/control` and `/snapshot.jpg` requests then hang as "pending" in the browser,
not in timps. Use one connection with the union of the types,
`/events?stream=motion,daynight,stats`, and dispatch by event type; the
thingino WebUI does this through `timps-api.js` (firmware pages of 1.11.0).

**`stats` is change-gated, not periodic.** `events.stats_ms` is the *sampling*
period; an event is emitted only when `stats_changed()` says something moved:
`clients`, the channel count, or per channel `chn`, `subs`, `width`, `height`,
`codec`, `drop_frames`, `drop_bytes` (all **exact** comparisons), `fps` by
**≥ 0.1**, or `kbps` by **≥ 5 %** (floor 8 kbps when the previous value was 0).
**On an idle camera you therefore get one `stats` on connect and then nothing
but `: ping`** — that is not a stalled stream, and a client must not treat the
gap as a liveness failure. Payload:

```json
{"uptime_s":1234,"clients":2,
 "video":[{"chn":0,"subs":1,"fps":25.0,"kbps":2980,"width":1920,"height":1080,
           "codec":"h264","drop_frames":0,"drop_bytes":0}]}
```

**`config` reports another client's `/control` writes**, one event per key:

```json
{"key":"image.brightness","value":"140"}
```

`value` is **always a JSON string**, even for numbers and booleans — parse
accordingly. The key/value table holds **24 slots**; if a bulk save evicted a
key this client had not seen yet, it first receives
`{"resync":true}`, which means *the incremental stream lapsed — re-read
`GET /control`* rather than assuming the missed key is unchanged.

---

## 7. Rate control and bitrate (a frequent confusion)

`videoN.bitrate` means **different things per SoC generation**, deliberately:

- **Classic (T10–T30, incl. T23):** written into `maxBitRate`/`outBitRate` —
  under vbr/smart it is a **hard ceiling** the controller works below.
- **New API (T31/C100/T40/T41):** passed as `uTargetBitRate` — a **target**;
  the real cap `uMaxBitRate` stays at the SDK default.

So a T23-calibrated "ceiling" intuition does not transfer to a T31.

Measured on a T23: the classic controller is **quality-seeking** — it encodes
the best quality `min_qp` allows and the bitrate follows. `min_qp` is the
operative lever (sweeping 20/30/38 under vbr gave 1743/1181/235 kbit/s);
`quality_lvl` moves the operating point gently (2→7 ≈ −27 %); `change_pos`
measurably did nothing. Treat per-SoC behavior as measured-on-T23, not
guaranteed everywhere.

Classic-SoC-only keys (warn once if set on T31+): `quality_lvl` (0–7; the SDK
header suggests a hard lower bound `minBitRate = bitrate × quality[lvl]`, but
the project's own T23 measurements never found that floor binding at any
setting measured — what the key does do is shift the whole operating point
uniformly, 2→7 ≈ −27 %), `change_pos` (50–100), `i_bias_lvl` (−3…3, also CBR),
`fluc_lvl` (H.265 only).

Live-applicable rate-control keys by SoC (the rest need a restart):

| SoC | Live keys |
| --- | --- |
| T10–T30 (incl. T23) | `rc_mode`, `bitrate`, `qp`, `min_qp`, `max_qp`, `quality_lvl`, `change_pos`, `i_bias_lvl` (H.264 streams; on T30 also H.265 streams **since v1.12.0**, vendor and OpenIMP; T21 H.265 stays restart-bound) |
| T31 / C100 | `bitrate`, `min_qp`, `max_qp`, `i_bias_lvl` |
| T40 | `bitrate`, `min_qp`, `max_qp` |
| T41 | `bitrate`, `min_qp`, `max_qp` |

`qp` (fixqp) is **not** live on any new-API SoC (T31/C100/T40/T41) — deliberately:
measured on a T31X (2026-08-22) the boot path spans 6.4× across qp 25 vs 42
while the live path does not move the bitstream at all. Setting `qp` there
needs a restart.

Verify against `caps.video_live`, and read back `encoder.<n>.rc` in
`GET /control` — that object is what the encoder actually holds, as opposed to
what was configured. **It only refreshes while the channel is encoding**, so
attach a client first.

---

## 8. WebRTC / WHEP specifics

Answer template for "how do I get WebRTC on my camera":

1. **Build:** `BR2_PACKAGE_TIMPS_WEBRTC` (defaults **y** in thingino). It
   requires `BR2_PACKAGE_TIMPS_TLS` and `BR2_PACKAGE_TIMPS_CONTROL`, and
   selects `BR2_PACKAGE_MBEDTLS_DTLS_SRTP`. Turning it on in an existing
   output directory needs an mbedTLS dirclean/rebuild, because it changes the
   mbedTLS build.
2. **Runtime:** `webrtc.enabled` — `0` off, `1` on but the signalling POST must
   arrive over https, `2` on and a plaintext POST is accepted. **Default is 2**
   on `USE_WEBRTC` builds.
3. **Check from outside:** `GET /control` → `caps.webrtc`. Absent = not built.
   `{"available":1,"enabled":2}` = ready.
4. **Audio:** WHEP carries G.711, and (since v1.14.0) Opus when `audio.codec =
   opus` in a `USE_STREAM_OPUS` build and the browser offers Opus. On the usual
   `audio.codec = aac` camera, `audio.codec2 = pcmu` (the `USE_WEBRTC` default)
   runs a second independent G.711u encode so WHEP gets audio while
   RTSP/fMP4/recording keep AAC. Without it, the answer contains `m=audio 0` — a
   video-only session.
5. **Certificate:** the DTLS identity is the `http.tls_cert` / `http.tls_key`
   pair. `S95timps` makes sure a usable pair exists before `timpsd` starts.

Known limits to state plainly:

- **WHEP is LAN or VPN only** — one host candidate, no STUN/TURN, no NAT
  traversal, no IPv6, no trickle ICE. From outside the LAN see §8a.
- No AAC, no H.265 over WebRTC, and no transcoding. Opus only as above.
- Generic NACK (when offered, as browsers do): about 3 s of sent video is kept
  per session (256 KB-1 MB, from the stream bitrate) and lost packets are
  resent. Video is paced at 2.5x the stream bitrate (at least 1 Mbit/s); a
  resend that would put the session more than 100 ms behind is skipped. No
  RTX stream, no FEC, no congestion control; PLI/FIR ask for a keyframe.
  Viewers share one encoder, so a slow viewer cannot lower the bitrate.
- **Firefox will not play it at the default `videoN.profile = 2` (High).**
  Firefox offers Baseline only and re-checks the answer's `profile-level-id`,
  so it refuses the answer outright at `setRemoteDescription()` ("Answer had no
  codecs in common with offer"). Fix: set `videoN.profile = 0` on the
  `webrtc.channel` stream. Chrome/Chromium/Edge accept any profile (they
  initialize the decoder from the in-band SPS) and are the tested target.
  Safari is untested.
- **Max 4 concurrent sessions**; a 5th offer gets `503`. An incomplete session
  is reclaimed after 30 s.
- **A fixed `webrtc.port` is the bottom of a range**, not one port: each
  session binds its own UDP socket from `webrtc.port` up to `webrtc.port_max`
  (default `webrtc.port + 3`). `webrtc.port = 0` = one ephemeral port per
  session.
- Access rules are `/control`'s (localhost / token / Basic-Digest).
- Status codes the endpoint gives: `404` = not built, or built and enabled
  but no DTLS certificate could be loaded (body `disabled`), `503` =
  `webrtc.enabled=0` or all slots taken, `426` = plaintext POST on a
  TLS-capable port with `webrtc.enabled=1`, `405` = wrong method.

### 8a. Remote viewing via WebTorrent trackers (since v1.14.0)

What it is: the camera side of the thingino viewer page
(viewer.thingino.com), wire-compatible with raptor's `rwd`. Camera and viewer
meet in a room on public WebTorrent trackers; the tracker relays the signed
SDP offer and answer, the media then goes directly camera <-> browser over the
WebRTC path above. Reference: `docs/ai/config-keys.md` §18a.

1. **Build:** `USE_WEBTORRENT=1` (implies `USE_WEBRTC`); thingino Kconfig
   `BR2_PACKAGE_TIMPS_WEBTORRENT` (default n). Needs `/etc/ssl/certs/ca-certificates.crt` in the image
   unless `webtorrent.tls_verify = 0`.
2. **Runtime:** WebRTC running (`webrtc.enabled`, DTLS certificate), then
   `POST /control {"webtorrent":{"enabled":1}}` (live). The first enable
   generates and saves a share key.
3. **Link:** `POST /control {"webtorrent":{"action":"share"}}` →
   `{"key":..,"url":..}`. Revoke with `{"action":"rotate"}` (also closes the
   running remote sessions). The link key is
   `<4-char prefix>_<webtorrent.share_key>`, as raptor derives it.
4. **Check:** `GET /control` → `webtorrent.state`, `webtorrent.trackers[]`,
   `webtorrent.counters`; troubleshooting §4.3a.

State plainly:

- **The link is the only access control.** Whoever has it can watch while the
  feature is on.
- The trackers are third-party servers: they see the camera's public IP, the
  room hash and the SDP (local and public IPs). The STUN server (default
  Google) sees the public IP. With the generated key (20 characters of
  `[a-zA-Z0-9]`) they cannot derive the key or forge an offer. A hand-set key
  may be as short as 8 characters; the room hash is one unsalted SHA-256 of
  `"raptor:" + key` (raptor's wire format), so a short or guessable key can
  be searched offline by a tracker operator. The tracker also relays the ICE
  password, and DTLS runs without HelloVerifyRequest, so a tracker operator
  can point a session's DTLS server flight at another address for up to 30 s
  per answered offer (no media follows: the fingerprint check fails).
- No TURN: a symmetric NAT (some mobile networks, CGNAT) can prevent the
  direct path; nothing relays media.
- Audio is PCMU from `audio.codec2 = pcmu` (the WebRTC default), no libopus
  needed. The relayed offer is stripped to Opus; the answer uses the static
  PT 0, which the browser's full offer has because share.js prefers PCMU. PCMA
  is not in that offer, so `audio.codec = pcma` gives video only. Without PCMU:
  Opus if built, else video only.
- Talk-back (since v1.15.0): `webtorrent.talk = 1` (default 0, live) in a
  build with the backchannel, `audio.backchannel = 1` at boot and
  `audio.spk_enabled = 1` answers the audio
  `sendrecv`; the viewer's Talk button then sends PCMU to the camera speaker.
  Whoever has the link can then also speak through the camera. Host-tested
  (`make test-wt-talk`) and tested on a T31 (OpenIMP) over a local tracker
  with Chrome; not yet over the public trackers or with vendor libimp.
- Differences from raptor `rwd` c807eae (wire format unchanged): both default
  trackers at once, WebSocket keepalive and re-announce, a fresh STUN query per
  viewer, repeated hole-punch checks, a persisted key, rotation that re-joins
  at once, no key in the log, `max_sessions` without evicting LAN viewers, and
  binary ids with a `0x00` byte handled (see the accuracy note in §12).
- Tested on a host build against a local tracker (`make test-wt`,
  `make test-wt-e2e`) and on a T23 camera (OpenIMP) with the two public
  trackers and viewer.thingino.com in a browser on the same network, and from a phone
  on a mobile network (camera behind a home-router NAT that allows outbound
  TCP 443 and UDP): the srflx candidate and the hole punch carried the session.
  A camera network that blocks outbound TCP 443 keeps the trackers
  unreachable (602).

---

## 9. TLS / HTTPS specifics

`http.https` is a **tri-state**, and the meaning of `1` changed in v1.9.11 —
this is a common source of confusion:

- `0` — plaintext only (default).
- `1` — **both schemes on the same port**. Each connection is classified by its
  first byte (`0x16` = TLS handshake record; an HTTP method starts with a
  letter), so `http://<ip>:8880/` and `https://<ip>:8880/` both work. This
  exists because the preview stream is fetched by a WebUI page whose scheme is
  decided by a *different* server (uhttpd on :80/:443) — page on http + stream
  on https fails (a self-signed cert cannot be click-through-trusted for a
  subresource fetch; Safari just says "Load failed"), and the reverse is blocked
  as mixed content.
- `2` — TLS only; a plaintext request gets `426 Upgrade Required`. This is what
  `1` used to mean.

Either on-value **fails closed**: if the cert/key cannot be loaded, the listener
is not bound at all rather than silently downgraded to plaintext. `rtsp.tls` is
a plain boolean (RTSPS on `rtsp.tls_port`, default 322).

`S95timps` handles certificates before `timpsd` starts:
1. an operator-supplied pair at `http.tls_cert`/`http.tls_key` is never
   second-guessed;
2. otherwise, on an image with the WebUI, it **symlinks** them to uhttpd's own
   `/etc/ssl/certs/uhttpd.crt` + `/etc/ssl/private/uhttpd.key` so `:443` and
   `:8880` present the *identical* certificate (browsers track self-signed trust
   per host **and port**);
3. otherwise it generates a self-signed pair.

On an image without the WebUI, the user must visit `https://<ip>:8880/` once to
accept the certificate.

TLS session resumption (RFC 5077 tickets) is always on; the ticket key rotates
every 12 h.

**"HTTPS does nothing / my TLS keys are ignored"** → check `tls.available` in
`GET /control`. `{"available":0}` means this binary has no mbedTLS
(`USE_TLS=0`) and every TLS key is inert however it is set. The only other
symptom is a log line `RTSPS requested but built without USE_TLS`.

---

## 10. Day/night — the concepts a support answer needs

timps replaces thingino's separate `daynightd` (the package disables
`S97daynightd` when `USE_DAYNIGHT` is on).

**What timps does and does not drive.** A thread decides day vs night; on a
change it runs `<daynight.switch_cmd> day|night` (default script name
`daynight`) via `vfork()+execlp()` — never `system()`. **The board script** flips
the physical IR-cut filter and IR LEDs, then calls back with
`POST /control {"image":{"running_mode":0|1}}`. So a camera that switches IR
hardware but stays colour-tinted usually has a board-script problem, not a
timps one — and vice versa.

**The metric is the exposure index, not raw gain:**

```
D = total_gain × (integration_time / max_integration_time)      higher = darker
```

`total_gain` alone floors at **256 (= 1.0×)**; once the AE rails there, further
brightening is invisible. The AE keeps shortening exposure instead, so the
product carries signal across the whole range. In a dark scene the integration
time is railed and `D == total_gain`, which is why the thresholds keep their
historic calibration.

**The two thresholds** — both evaluated on the **day pipeline** only:

- `daynight.day_gain` (default **768** = 3×) — index below this = day.
  "Day is confirmed when the day pipeline can hold the scene at ≤ 3× gain."
- `daynight.night_gain` (default **4096** = 16×) — index above this (while in
  day) = night. "Colour is hopeless."

Old names `total_gain_day_threshold` / `total_gain_night_threshold` still work.

**The asymmetry** (explain this when a user asks why it "keeps clicking" or
"won't go back to colour"): in day (IR-cut closed, illuminator off) the reading
is an honest measure of ambient light, so day→night is a plain measurement
(above `night_gain` or the AE at its limit for `day_confirm_s`, 6 s when very
dark). In night the camera partly measures **its own IR**, so **since v1.10.1**
it **looks**: illuminator off for 8 s (silent), every 45 min and at once when
the lit level falls `jump_pct` (20 %) below the last look for 20 s
(**since v1.11.0** also when its colour moves `color_pct`, 3 %, for 20 s: a
weak lamp that hardly brightens the IR-lit picture). If the
scene without the illuminator is below the bar (`day_gain`, the jump bar
learnt from failed checks after a jump, or a bar learnt from a failed check),
it **checks**: switches to the day pipeline (one click) and stays day below
`day_gain`, else goes back (a second click). Failed checks lock further checks
out for 1, 2, 4 … min.

**At dawn (since v1.12.0):** a look whose lit level already sits at the bar
(lit × 0.9 ≥ bar) is skipped (`look (<why>) skipped: lit L, bar B`): the
illuminator stays on and the lit level becomes the reference; timer and
requested looks always run. A light without a 10 s step of more than 15 %
creeps (dawn, a fire) and is judged with the jump bar and, within 1 h of a
failed check, that check's `k`, also when the colour started the look. Near
the bar a creep looks once the last dark reading predicts day (`look (near)`),
without a `jump_pct` step. A check reading under 1.5 × `day_gain` waits 10 s
before it is called night. Fleet what-if over 121 mornings: failed morning
checks 178 → 94, day on average 5 min later. Rules: `config-keys.md` §14.

**The guarantee:** no day-pipeline reading for `heartbeat_max_s` (18 h) → a
check regardless of looks or lockouts. Cameras without a switchable
illuminator (`irprobe_cmd` empty or failing) do not look; they check when the
night level halves and every `heartbeat_s` (4 h).

**The early question (next release):** a light that comes back before the
night reference is learned becomes the reference, so no jump follows. A lit
level under `day_gain` is therefore asked about once, 90 s after the switch to
night: `look (early)` with an illuminator, `check (early)` without one. A
check that finds night there (another camera's infrared) is not repeated until
the level halves.

**Tuning guidance for a user stuck in night mode during the day:** the
historical default 300 (1.17×) asserted "day only when the day pipeline needs
essentially no gain" — outdoor daylight. Indoors a normally lit room needs 2–3×,
so the comparison could never come true. The default was raised to 768 (3×),
which clears marginal indoor cases; genuinely dim rooms (one measured camera's
best day-pipeline reading was 9.79×) still need an explicit per-camera
`daynight.day_gain` raise. Steps to give a user:

1. `curl .../control` and read the `daynight` object: `total_gain`, `exposure`,
   `night_baseline` (night level at the last look, or the darker level it
   followed), `day_trigger` (the bar a
   look must read below), `day_gain`, `night_gain`, `isp_desync`. Every check
   logs `check (<why>): night, exposure N` - N is the day-pipeline reading.
2. Set `daynight.history_s = 14400` (or use the tuning page's "collect in
   background" switch) and read `GET /control?dn_history=1&last=600`, or use
   the WebUI's `tool-sensor-data` page, to see where the index actually sits.
3. Raise `daynight.day_gain` toward (but well below) `night_gain` until the day
   reading clears it.
4. `general.debug_modules = daynight` (live over `/control`, no restart) gives
   per-look lines like `look (timer): lit 249 dark 284 bar 768 -> check`.
   **Since v1.11.0** a lamp that a look should have caught shows in
   `color_dev_pct`; a look it started logs `look (color)`. **Since v1.12.0**
   `look (<why>) skipped: lit L, bar B` is a look that could not find day
   (expected at dawn), `look (near)` one a creep close to the bar started.

**Stuck in day all night in a dark room** (the opposite case): the index is
gain × integration-time ratio, so an AE that stops at its analog cap with the
digital gain unused can never exceed 256·2^(`MAX SENSOR analog gain`/32) — 4096
for a cap of 128, the default `night_gain`. Measured on one Wyze Pan v1
(T20/jxf22, OpenIMP): index 3587 all night. **Since v1.10.1** the AE at its
limit (analog gain ≥ 98 % of the lower published cap of `isp-m0`/`isp_info`,
integration time ≥ 80 %, no digital gain) counts as dark like `night_gain`.

`daynight.mode = schedule` hands the decision to the calendar outright (no
sensor, no looks) — a reasonable fallback for a camera whose optics defeat the
measurement. `daynight.enabled = 0` is full manual (`image.running_mode` or the
WebUI toggle).

An external change of the ISP mode (`color on/off`, a POST of
`image.running_mode`) is **not** adopted **since v1.10.1**: `isp_desync = 1`
reports it, and the engine's next switch (a check or a night switch) brings
the board back to the decided mode.

**Idle-Dark (`daynight.ir_idle_off`, since v1.10.0, off by default):**
switches only the IR illuminator off at night while no stream, snapshot,
recording or motion detection needs a picture (after
`daynight.ir_idle_linger_s`, default 60 s); IR-cut and ISP stay in night. The
AE keeps measuring under the FrameSource keepalive, a look that lasts: a
reading below the bar for 30 s runs a check (one click, nobody is watching);
the first consumer gets the LED at once. Snapshots right after such a wake
wait up to ~3.5 s for the AE (max 5 s); streams start dark or settling for a
few seconds. Off: POST `{"daynight":{"ir_idle_off":0}}` (LED back on at once).
The status is `daynight.ir_idle` in `GET /control` and `/events`:
`{cfg, available, reason, dark, watched, linger_left_s}`; `reason` is
`disabled`, `schedule`, `keepalive` (needs `general.fs_keepalive` on: the
default `1` since v1.12.0; auto is on only for OpenIMP T23/T40/T41), `no_illuminator`, `white_light`, `hook` (the
firmware's `timps-irprobe` lacks the `idle` verb) or empty. WebUI: Day / Night
→ Settings → card "IR light when idle" (switch, linger, status chip; hidden
on a timps without `ir_idle`, and while `caps.daynight.ir_idle = 0` unless
the key is on). The page's own preview counts as a viewer. Details:
`docs/wiki/Day-Night.md` → "Idle-Dark".

---

## 11. Troubleshooting playbook

### First three questions for any timps report

1. **Which streamer?** `ls -l /usr/bin/timpsd`; if absent, this is prudynt/raptor.
2. **Which build?** `curl -s http://<cam>:8880/control` (from the camera:
   `curl -s http://127.0.0.1:8880/control`) and read `version`, `caps`,
   `tls.available`, `srt.available`.
3. **What does the log say?** `logread | grep -i timps` (works because
   `general.syslog = 1`; the init script backgrounds `timpsd`, so its stderr is
   discarded). Also read `last_errors` in `GET /control` — the 64 KB syslog ring
   recycles within hours.

### "Feature X isn't working"

Distinguish **compiled out** from **misconfigured**:

| Symptom | Likely cause | Check |
| --- | --- | --- |
| `POST /control` returns `422 unknown_fields` | The key does not exist in this build | `GET /control?fields=1`, and the relevant `caps.*` |
| Key accepted (`200`) but nothing happens | Restart-required key, or live path unavailable | `caps.restart`, `caps.video_live`, the POST reply's `deferred_keys` |
| `caps.webrtc` missing entirely | `USE_WEBRTC` = 0 | Rebuild with the Kconfig option |
| `caps.rotation` missing entirely | timps up to v1.12.0 built without `USE_ROTATE` (always built since v1.12.1) | Update timps |
| `record.available = 0` | `USE_RECORD` = 0 | Rebuild with `BR2_PACKAGE_TIMPS_RECORD` |
| `tls.available = 0` but `http.https = 1` in the config | Binary has no mbedTLS | Rebuild with `BR2_PACKAGE_TIMPS_TLS` |
| `/talk` answers 426 | `audio.talk_ws = 1` on a plaintext port | Either enable `http.https`, or set `audio.talk_ws = 2` (understanding that mic audio and the token then cross the network in clear) |
| `/webrtc/whep` answers 404 | Not built | See §8 |
| `/webrtc/whep` answers 503 | `webrtc.enabled = 0`, or all 4 session slots busy | — |
| `/events` answers 404 | `events.enabled = 0` or `USE_CONTROL=0` | — |
| A WebUI page or own client hangs with requests "pending" | The browser's 6 connections per host:port are held by `/events` and stream connections (§6 `GET /events`) | Close other tabs on the camera; a client uses one `/events?stream=a,b,c` |
| `daynight.color_trigger` = `"unavailable"` (since v1.11.0) | This libimp gives no per-zone AWB statistics (vendor T10/T20/T21, T21 OpenIMP, T30, or an OpenIMP without `OpenIMP_Cap_AwbZone`/`_AwbStatistics`) | Nothing to fix; lamps are caught by `jump_pct` and the 45-min look. `"off"` = `color_pct` 0, no `irprobe_cmd`, `schedule` or disabled |
| `image.fcrop_upscale_pct` POST → `"unsupported"` / 104 (since v1.11.0) | Not T23/T31 OpenIMP, or the driver lacks the `fcrop_upscale_pct` parameter (`caps.fcrop.upscale_max` = -1) | — |
| IR LED off at night until someone connects; first seconds of a stream dark, `/snapshot.jpg` slow | `daynight.ir_idle_off = 1` (Idle-Dark), working as designed | `daynight.ir_idle.dark` in `GET /control`; turn it off with POST `{"daynight":{"ir_idle_off":0}}` (LED back on at once) |
| Setting is accepted then reverts after reboot | `not_persisted > 0` in the POST reply (more than 48 changed keys, or a failed write), a file-only key, or (since v1.10.1) a power cut within ~4 s of a `pending` change | Split the request; hand-edit `/etc/timps.conf` for file-only keys; check `persist_pending` is `0` before pulling power |
| Log: `IMP_ISP_Tuning_Set… not in this libimp - image.… unavailable (persisted only)` | An OpenIMP build (`USE_OPENIMP`) on a vendor libimp, see below | Flash a consistent image |
| Daemon gone right after start, log: `[LIBIMP] libimp mismatch: …` or `libimp lacks …`, exit **78**/**79** | `timpsd` and `libimp.so` come from different stacks, see below | Flash a consistent image |

### `timpsd` exits 78 or 79: the libimp does not fit the build

**Since v1.10.0.** A `timpsd` is built for exactly one libimp stack:
`USE_OPENIMP=1` for OpenIMP (thingino `BR2_PACKAGE_OPENIMP`, the open stack of
the `aperto` branch), `USE_OPENIMP=0` for the original Ingenic vendor libimp
(every other branch, linked with `-limp -lalog -lsysutils`). Before it reads
the config, takes `/run/timps.lock` or makes any IMP call, `timpsd` asks the
loaded `libimp.so` (through `dlopen`/`dlsym`, `src/hal/libimp_check.c`):

| Exit | Log line (module `LIBIMP`, level E) | Meaning |
| --- | --- | --- |
| **78** | `libimp mismatch: this timpsd is built for OpenIMP (USE_OPENIMP=1) but /usr/lib/libimp.so is the Ingenic vendor libimp - install the vendor-flavour timpsd (USE_OPENIMP=0) or the OpenIMP libimp` | OpenIMP build on a vendor libimp |
| **78** | `libimp mismatch: this timpsd is built for the Ingenic vendor libimp (USE_OPENIMP=0) but /usr/lib/libimp.so is OpenIMP - install the OpenIMP-flavour timpsd (USE_OPENIMP=1) or the vendor libimp` | vendor build on OpenIMP |
| **79** | `libimp lacks <IMP_function> - /usr/lib/libimp.so does not fit this timpsd` (one line per name) | The libimp lacks one of 24 functions every start calls (`LIBIMP_REQUIRED` in `src/hal/libimp_check.h`) |
| — | `not starting: the libimp does not fit this build (exit 78)` | Last daemon log line (78 or 79) |

The flavour is read from the library: OpenIMP exports `OpenIMP_P0_GetState`,
`OpenIMP_AVC_Create` and `OpenIMP_Tuning_Create`, no vendor libimp exports any
`OpenIMP_*` symbol. The check fails open: if `libimp.so` cannot be opened or
none of the 24 names resolves, it logs a warning
(`dlopen(libimp.so): … - libimp check skipped` /
`no IMP function resolves in … - libimp check skipped`) and starts as before;
`--check-libs` exits **80** then (could not check).

**The init script no longer runs the check** (thingino, since 2026-11-21):
the daemon's own check gives the same verdict. On a T30 the init scripts
after `S95timps` now start about 2 s sooner; the time to the first picture
is unchanged, because the check process had warmed the page cache for the
real start. Older images ran
`timpsd --check-libs` in `S95timps start` first, logged 78/79 under tag
**`timps`** (`timpsd not started (exit 78): libimp does not fit this timpsd
build`) and did not start the daemon. Now the daemon starts and exits 78/79
with the `LIBIMP` lines above in syslog. A dynamic-loader error before
`main()` (such as `can't load library 'libalog.so'`) reaches no log either
way now: run `timpsd --check-libs` by hand to see it.

`timpsd --check-libs` can be run by hand: it reads no config, takes no lock and
opens no device. It prints `timpsd: libimp OK (vendor build, /usr/lib/libimp.so)`
and exits 0, or the lines above (prefixed `timpsd: `, on stderr) and 78/79,
or a `… - libimp check skipped` warning and 80.

**What to tell the user:** the image is mixed — typically a `timpsd` copied
from another build, or a firmware built with the wrong stack. Flash a
consistent image (or install the `timpsd` built for the libimp that is on the
camera). Do not suggest `LD_PRELOAD` or copying libraries around.

**OpenIMP-built `timpsd` on a vendor libimp (mixed install), before
v1.10.0.** It crashed at start on T10/T20/T21 (a NULL call into
`IMP_ISP_Tuning_SetDPC_Strength`, on T20 also `SetDefog_Strength` /
`SetDRC_Strength`). Those setters are weak imports now: the key logs once,
stays persisted only and drops out of `caps.image` — reachable only when the
flavour check is skipped. The combination is unsupported either way: the
OpenIMP flavour links only `libimp.so`, and a vendor libimp needs
`IMP_Log_Get_Option`/`imp_log_fun` from `libalog.so`, which nothing then
loads. `scripts/check-weak-imports.sh <timpsd> <libimp.so>` lists strong
imports a given libimp lacks; `scripts/check-libimp-required.sh
[--expect vendor|openimp] <libimp.so>…` checks a libimp against the table
above (`-H`: against the IMP headers of every SoC).

### Streaming problems

- **No video at all, but the daemon runs** — remember on-demand encoding: the
  encoder starts when a client attaches. Check `videoN.enabled`, then
  `encoder.<n>` in `GET /control` (a failing/absent channel is omitted from
  that object rather than reported as zeros).
- **A browser preview stalls/freezes for one viewer** — `http.adaptive_drop`
  (default 1) is working as designed: that client alone freezes on its last
  frame and resumes at the next keyframe, instead of being fed a headless GOP.
- **`queue_drops` climbing** — some consumer is behind and the shared encoder is
  being asked for extra IDRs on its behalf, which spikes bitrate for everyone.
  **since v1.9.19:** those recovery IDRs are rate-limited per
  *stream* (1 s) rather than per consumer, a coalesced one is cancelled by the
  keyframe that satisfies it (so one drop burst costs one IDR, not two), and
  the log names the culprit once a minute —
  `chn=0 rec: 12 queue overflows in the last 60s (consumer too slow)` (on
  v1.9.19 the line ended `(consumer too slow, IDR re-requested)`), with the
  kind being `rec`/`rtsp`/`mp4`/`webrtc`/`srt`. On v1.9.18 the only trace was
  the counter itself. **since v1.9.20** the hub counts the
  eviction itself, so a client wedged in `send()` shows up too - before, a
  consumer that never popped again was never counted. No config key either
  way. **since v1.15.1:** on a link that keeps overflowing, the recovery
  interval doubles from 1 s up to 8 s (back to 1 s after a quiet 5 s + the
  interval); the state is per stream, so other consumers and WebRTC PLIs wait
  for it too, at most one GOP. An RTSP client skips the rest of a GOP it lost
  frames from until the next keyframe (Lu-Fi/openimp#1611).
- **A recording has a gap, then a second of smeared picture** — up to v1.9.18
  the recorder muxed the headless GOP after a queue overflow.
  **since v1.9.19** it freezes and resumes at the next keyframe,
  so the gap is slightly longer and clean.
- **"The camera won't do more than 30 fps"** — **since v1.9.19** an
  *autodetected* `sensor.fps` is capped at 30 (**since v1.9.20**
  at the fastest enabled `videoN.fps` if that is higher); set `sensor.fps`
  explicitly to go higher, and read the `sensor fps: requested N, driver holds n/d` line to
  see what the driver actually took. `videoN.fps` is the stream rate only.
- **RTSP over a VPN drops or fragments** — lower `rtsp.mtu` (default 1200 is
  already the VPN-safe value; 1400 is the LAN-only optimization).
- **A UDP client loses 100-400 packets in its first seconds** — its own
  receive buffer overflowed while it wasn't reading yet (its `RcvbufErrors`
  grow by the same count), not the network. Use a bigger client buffer
  (ffmpeg `-buffer_size 4194304`) or TCP; timps deliberately doesn't pace.
- **RTSP refuses a client with `503 Service Unavailable`** —
  `caps.rtsp_max_clients` reached (a compile-time bound, `-D`-overridable per
  board; low-RAM boards often build with 4). `src/rtsp/rtsp.c` sends no other
  refusal code for this; `453` does not appear in it at all.
- **MJPEG/snapshot at a stream's resolution 404s** — needs `videoN.jpeg = true`
  and a unique `videoN.jpeg_chn`.

### Camera hangs (T23 / T41 with the open stack)

**Symptom:** the camera freezes completely — no RTSP, no HTTP, no SSH, nothing
more in the central syslog — and only a power cycle brings it back. The last
lines before the silence show FrameSource activity with nobody watching:
`framesource 0 enabled` / `framesource 0 disabled (idle)` pairs, a timelapse
shot, a day/night switch, `re-asserting running_mode` or a probe. It is
reported on **T23 builds with OpenIMP/open-tx-isp** and reproduced on **T41**
(3/3): one FrameSource channel disabled and re-enabled within ~200 ms while
another channel kept streaming hangs the SoC. A driver fix is in progress
upstream of timps.

**What timps does about it (since v1.10.0):**
`general.fs_keepalive = -1` (`auto`, the default until v1.11.1; **since v1.12.0
the default is `1`, on everywhere**) resolves to **on** for `USE_OPENIMP`
builds on T23, T40 and T41: every video FrameSource is enabled once at start and
never disabled until the daemon stops, so timelapse shots, snapshots,
day/night kicks and client churn no longer touch it. Encoders stay
on-demand. On every other SoC/stack auto is **off**. Separately, on all SoCs
the day/night/flip latch kick no longer disables chn0 right after its 500 ms
wait (2 s debounce instead).

**Check:**
1. `GET /control` → `caps.framesource`: `{"keepalive":1,"cfg":1}` with the
   default (since v1.12.0; `"cfg":-1` on v1.10.0-v1.11.1). `keepalive:0` means
   the key was set to `0` (or `off`/`false`/`no`), or it runs auto
   (`"cfg":-1`) outside open-stack T23/T40/T41. An unknown word logs `is not
   a valid value, using -1 (auto)`, so a typo can turn the keepalive off.
2. `logread | grep 'framesource'`: once per start
   `framesource keepalive on (general.fs_keepalive=1)` (with auto:
   `general.fs_keepalive=-1, auto`) and one
   `framesource N enabled` per stream, then **no** `disabled (idle)` until a
   stop. Still normal: `video chnN idle` (the encoder idles).
3. Remaining edges with the keepalive on: start/stop (up to v1.11.1 also a
   T23 software-rotated stream). The video
   watchdog (**since v1.10.1**; v1.10.0 still cycled the FrameSource), the
   JPEG cold-start recycle and the JPEG miss watchdog only restart the
   encoder (`... (framesource kept alive)`); 5 video cycles without a frame
   end in the exit + one-shot recovery reboot.

**Switching it:** edit `/etc/timps.conf` (file-only, not POST-able), then
`/etc/init.d/S95timps restart`. `general.fs_keepalive = 1` (the default since
v1.12.0) keeps it on on every SoC; its idle CPU/heat/power cost is unmeasured and it keeps
~6.3 MB (1080p FS0) + ~0.7 MB (640×360 FS1) of rmem allocated permanently
(peak unchanged). `general.fs_keepalive = 0` turns it off on T23/T40/T41 —
only to diagnose, since that brings the hang pattern back.

A hang on a **vendor** (non-OpenIMP) build, or with the keepalive confirmed on,
is not explained by this; collect the central syslog around the last line and
the kernel log and escalate.

### Audio problems

- **No audio in the browser preview** — `audio.codec` must be `aac` for fMP4;
  AAC needs `USE_FAAC`. G.711 does not play in the MSE preview.
- **No audio in a WHEP session** — see §8 item 4 (`audio.codec2 = pcmu`).
- **`high_pass`/`agc`/`ns`/`aec` POST succeeds but nothing changes** — these are
  **not live** despite being POST-able; they take effect at the next AI bring-up
  (restart) or next AO open. libimp would race its own record thread otherwise.
- **Mic sounds noisy after using talk-back** — known: `IMP_AI_EnableAec` brings
  up the vendor's full WebRTC audio-processing chain on the mic (configured by
  `/etc/webrtc_profile.ini`, not by timps's settings) and has been observed to
  leave the mic audibly noisier until `timpsd` is restarted.
- **Speaker silent** — `audio.spk_enabled` is the master gate; on a build
  without `USE_PLAY`/`USE_BACKCHANNEL` there is no AO pipeline at all. Note the
  camera must physically have a speaker wired.
- **`getUserMedia()` refused on the talk page** — the browser requires a secure
  context. Either serve the page over https, or use the browser's own
  insecure-origin override; `audio.talk_ws = 2` only tells *timps* to accept
  plain `ws://`, it cannot lift the browser's rule.

### Motion problems

- `motion.enabled = 0` is the default — it must be turned on.
- `cols × rows` is clamped to the SDK ROI budget (`caps.motion.max_cells`,
  usually 52).
- `motion.on_motion` is **config-file only** (run without a shell, no
  arguments); `motion.cooldown_ms` likewise. They are deliberately not
  POST-able.
- `motion.stalled = 1` in the status means IVS stopped delivering results and a
  recovery cycle ran.
- For snappier detection lower `motion.skip_frames` (2–3); for cheaper, raise it.
- The grid overlay missing single-frame motion → raise `motion.hold_ms`.

### Recording problems

- `{"record":{"active":1}}` returning `200` is **not** a promise that recording
  started. If `record.min_free_mb` cannot be reached even by deleting every
  existing recording, the recorder refuses to open a segment: `recording` stays
  `0`, `write_errors` increments, and `last_error` reads
  `min_free_mb=<N> unreachable (max <M>MB)`. That is the deliberate behaviour —
  better than deleting everything and still missing the target.
- `mode = motion` also requires `motion.enabled = 1`; the status distinguishes
  this via `motion_gate_enabled`.
- `manual_off` in the status is a manual-stop latch that overrides the config.

### Rotation problems

- Rotation is always built since v1.12.1; up to v1.12.0 it was the
  build option `USE_ROTATE`, **off by default**, and without it any non-zero
  `videoN.rotation` was coerced to 0 with a warning.
- `rotation = 180` is a real per-channel capability **only on T40/T41**.
  Everywhere else use `image.hflip = 1` + `image.vflip = 1`.
- `90`/`270` do not exist on C100 at all, nor on T10/T20/T21/T23/T30 with
  the vendor libimp. **Since v1.12.0** T23 and T30 OpenIMP builds rotate
  through the same FrameSource path as T10/T20/T21 (needs OpenIMP `next`
  `17082ed3` or later; current limits T23 and T30 1280x720, align 16, from
  `OpenIMP_FS_RotateLimits`); OSD, privacy and motion stay on the rotated
  stream. **Since v1.10.0** T10/T20/T21 OpenIMP builds rotate
  sub streams (not `video0`; 16-aligned, at most 704x576, e.g. 640x368,
  whatever the libimp reports), but only with an OpenIMP that rotates on
  T1x (first in commit `6b7f5ae`; the older thingino `ciao` OpenIMP pins
  do not). Any other OpenIMP: the stream starts unrotated with a warning
  naming the reason (`SetChnRotate is an OpenIMP stub` = the `9cab219`
  stub, `SetChnRotate refused` = a refusing OpenIMP). Not yet tested on
  hardware.
- The T23 CPU-transpose path and its `USE_SW_ROTATE` knob were removed in
  v1.12.0. The FrameSource rotate turns `90` the other way (counter-clockwise;
  the software path turned it clockwise): a T23 configured with `90` needs
  `270` now, and the other way round.
- Direction is not uniform: on T40/T41, 90 = clockwise; on T31 and
  T10/T20/T21/T23/T30 (same `SetChnRotate` enum), 90 = counter-clockwise (kept
  numerically aligned with prudynt-t/raptor).
- Overlays on a rotated stream (**since v1.11.0** `video.<N>.rotate_path`):
  OSD, privacy and the motion grid are placed in the rotated
  `eff_width`×`eff_height` frame. With the vendor libimp at 90/270 (T31, and
  timps applies the same clamp on vendor T40/T41) hardware OSD/privacy work,
  but only in the top `eff_width` rows (`band`): on a portrait 704×1280 the
  top 704 px; lower items are moved up, a square stream is not limited.
  OpenIMP draws over the whole frame (`hw`).
- Rotation is restart-required; the advertised dimensions swap
  (`eff_width`/`eff_height` in `GET /control`).
- **Since v1.10.1** the refusal is visible without the log:
  `GET /control` → `video.<N>.rotation_state` is the reason code a stream
  runs unrotated since the last start (`0` = as configured), and a POST that
  touches a stream's rotation or geometry answers
  `"errors":{"videoN.rotation":<code>}` when the next start would refuse it.
  Codes and fixes: [`error-codes.md`](error-codes.md) (203 = not aligned,
  204 = too large, 205 = fps, 202 = main stream on T10/T20/T21, 206 = OpenIMP
  cannot rotate).

### ROI and crop/zoom problems (since v1.10.0)

- First read `caps.roi.tier` / `caps.fcrop.tier`. `experimental` means the SDK
  accepts the call but nobody has seen it work on that SoC (vendor T10/T20/T21
  ROI; OpenIMP T21 ROI with `OPENIMP_T21_ROI=0` in the environment) — do not
  promise an effect. Vendor T23 ROI is refused (its encoder only stores the
  region); **since v1.10.1** OpenIMP T23 ROI is `effective` when the libimp
  exports `OpenIMP_Cap_T23HelixRoi` (OpenIMP v2026.10.11-rc1 or newer),
  otherwise `unsupported` and a POST is refused. T31 ROI needs OpenIMP
  (`SetChnRoiAttr`).
- ROI regions only act on unrotated H.264 streams (`caps.roi.streams[S]`) and
  are rounded out to 16×16 macroblocks.
- FrontCrop on **T23** works only with OpenIMP. With a driver that has the
  `fcrop_upscale_pct` parameter (open-tx-isp 164225e5/25b1d8c7, e.g. agg-34
  b15ef235) it is `effective` and live; without it only at start (needs
  open-tx-isp 3cf9bdac or newer, older drivers hung the pipeline on a crop
  change): a POST is persisted and needs `/etc/init.d/S95timps restart`. T31
  OpenIMP is `effective` with the parameter (27dc8be4+), else experimental.
  The start log says which: `image.fcrop: <tier>, live|start-only (… present|absent)`. On T20 only the downscaled streams show the
  crop. `caps.fcrop.state = "rejected"` means timps refused the window (under
  64×64) or the SDK returned `-EINVAL` (no stream can show it; on T23 a window
  smaller than the stream-0 size), logged once, no retry; `"failed"` means any
  other SDK error.
- "The crop window cannot be smaller than the stream" on T23/T31 OpenIMP:
  **since v1.11.0** `image.fcrop_upscale_pct` (live, -1 = driver value, up to
  `caps.fcrop.upscale_max` = 100) lets the scaler upscale, so a window down to half the stream size per
  axis is accepted (`caps.fcrop.min_win` follows). Never above 100: T31 at 150
  hard-hangs until the hardware watchdog resets the camera. Lowering it with a
  window that no longer fits drops back to the full sensor (WARN
  `the active WxH window no longer fits`).
- A crop does not move privacy masks, OSD or ROI regions: they stay at their
  stream-frame position while the scene moves under them.

### Diagnostics to ask a user for

```sh
# from a LAN host, with the token
T=$(ssh root@<cam> cat /run/timps.token)
curl -s -H "X-Timps-Token: $T" http://<cam>:8880/control          # full state
curl -s -H "X-Timps-Token: $T" 'http://<cam>:8880/control?fields=1'
# on the camera
logread | tail -n 200
/etc/init.d/S95timps restart
```

Live per-module debug without a restart (and without drowning the syslog ring):

```sh
curl -s -X POST -H "X-Timps-Token: $T" http://<cam>:8880/control \
     -d '{"general":{"debug_modules":"daynight"}}'
```

There is also a QA harness in the repo:
`scripts/timps-qa.sh --cam <ip> [--profile quick|standard|load|soak|drift]`.

---

## 12. Accuracy notes for the assistant

- **WebTorrent ids with a `0x00` byte.** `info_hash`, `peer_id` and `offer_id`
  are 20-byte binary strings; a `0x00` byte travels as `\u0000`. timps carries
  it (tested in `make test-wt`). Read from raptor c807eae's source, not tested
  there: raptor builds these ids as C strings, so a `0x00` cuts them short. If
  that holds, about 7.5 % of share keys (a `0x00` in the first 20 hash bytes)
  put a raptor camera in another room than the viewer, and about 7.5 % of
  viewer offers are refused as a bad `offer_id`. Do not quote this as fact
  about raptor without a test there.

- **`webrtc.enabled` default is `2`** on `USE_WEBRTC` builds (set in
  `src/config.c`). Some older help text in the Buildroot `Config.in` still says
  `1` or `0` — the source is authoritative.
- **`jpeg.enabled` compiled default is `0`**, although `timps.conf.example`
  shows it as `1`. Per-stream piggyback JPEG (`videoN.jpeg`) defaults to on.
- **`osd.hinting`**: the runtime default is `1`. The Buildroot `Config.in` help
  text still says "default 0 (off) either way" — that text is stale. Either way
  it does nothing unless `BR2_PACKAGE_TIMPS_OSD_HINTING` compiled the pass in.
  It and `osd.supersample` are POST-able but restart-required.
- **`image.anti_flicker` default is `1` (50 Hz) since v1.10.0**,
  `2` (60 Hz) up to v1.9.33. Existing thingino cameras usually still have an
  explicit `2` in `/etc/timps.conf`, because the shipped template wrote one.
  Never infer a camera's value from the default: read `GET /control`, and
  ask which mains frequency the user has (troubleshooting §3.1).
- **The token header is `X-Timps-Token`** (or `?token=` in a URL). No other
  spelling works — `X-Auth-Token` in particular is not recognized.
- **The speaker is native `IMP_AO`** — timps owns the audio-output device and
  needs no `/bin/iac` (ingenic-audiodaemon). The `src/config.h` comment on
  `audio.backchannel_rate` still calls it the rate "fed to iac"; that wording
  is stale.
- **`general.fs_keepalive` — what is measured and what is not.** Measured /
  observed: the T41 hang (3/3 repros of a stop/restart within ~200 ms while the
  other channel ran), the T23 hang at a wake sequence, the wake sequence itself
  in the central syslog, and the 6 266 880 B FS0 pool from a T23 log. Assumed,
  not measured: that the keepalive prevents the hang (it removes the pattern;
  there is no soak result yet), that `running_mode`/flip latch with the
  FrameSource running but no encoder consumer, that AE statistics stay fresh
  in that state (so day/night measures without a client), the FS1 rmem
  (~0.7 MB, arithmetic), and every CPU/heat/power figure. Do not quote a CPU
  cost; say it is unmeasured. Up to v1.11.1 the default was auto (on only for
  open-stack T23/T40/T41), a deliberate decision, not a capability limit;
  **since v1.12.0** the default is `1` on every SoC.
- **`daynight.color_pct` (since v1.11.0) is device-tested only on the Eufy
  S350 (T40 vendor) and the Wyze Pan (T20 OpenIMP).** The other AWB paths
  (T23/T31/C100/T41, OpenIMP T23/T31/T40/T41 behind their cap symbols) are
  code paths, not measurements: do not promise that a weak lamp ends the night
  there; `color_dev_pct` at night shows whether the colour moves.
- **Vendor T21 never reads `daynight.isp_path` since v1.11.0** (the vendor
  driver's proc read corrupted the kernel heap). Advice to "check
  `/proc/jz/isp/isp-m0`" does not apply to day/night there.
- **Rotation and overlays:** older text claimed hardware OSD/privacy fail on a
  rotated T31 stream; that was fixed 2026-07-23. The limit is the top band
  (`video.<N>.rotate_path` = `band`), see the rotation problems above.
- **T23 in direct mode** (`tx-isp-t23` `direct_mode=1`): up to v1.13.0 stream 0
  has no overlays and no privacy masks. **Since v1.13.1** timps draws
  them with the ISP OSD and the ISP mask blocks (max 8 + 4, masks opaque);
  tested on a T23DL with OpenIMP, not with the vendor libimp.
- When unsure whether a feature exists on a user's camera, say so and ask for
  `GET /control` output rather than guessing. The `caps` object is designed
  exactly for that question.
- **Out of scope for this document (do not discuss):** any dual-sensor
  support. It exists only as an unshipped, hardware-unverified prototype on a
  development branch and is not part of what a user can run or be supported on.
