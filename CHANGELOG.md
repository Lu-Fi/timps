# Changelog

All notable changes to timps are documented here. The format is based on
[Keep a Changelog](https://keepachangelog.com/), and the project aims to follow
semantic versioning.

## [Unreleased]

### Tests

- dn-replay (Lu-Fi/openimp#2663): the noise driver wakes on the daemon's read instead of a fixed
  sleep, so draw n+1 is in place for read n+1 on a loaded host. The pendulum rule counts day/night
  flips only; same-mode re-switches of an ISP that keeps falling back are judged on the back-off of
  `daynight.c` (each gap longer than the one before, until the 16 min cap), a new `pumping` check
  that is red on a daemon without the back-off. No time limit was changed.

### Added

- Encoder ROI on H.265 streams on T31 with OpenIMP 2026-12-28 or later
  (Lu-Fi/openimp#2601). timps probes the libimp when the channel starts; an
  older libimp keeps `caps.roi.streams[S]` = `h265`. Measured on a T31X,
  640x360 H.265 CBR, window 640x64: detail in the window +4 % at -10, -18 % at
  +12, -64 % at +25, the rest unchanged; d6c0cb8 showed no change at +25.

### Fixed

- Day/night: a `daynight.switch_cmd` hook that runs into the 10 s timeout is
  ended with its whole process group. Before, only its shell was killed; a
  left-over helper kept the script's name and the thingino `daynight` script
  refused every later switch until a reboot (Lu-Fi/openimp#2622).
- Day/night: night no longer sticks with the lamps on when the light changed
  around a check (light box, Eufy T40: 18 of 20 lamp cycles). A check that
  finds night at the dark reading that gave day within the hour learns no bar
  (the lamp went off during it), and a look over 4 x darker than the look that
  learnt the bar after a boot or guarantee check learns it again (a lamp lit
  before that look). Two replay families cover both (Lu-Fi/openimp#2622).
- Day/night: a light that comes on while a check or a look is being read is
  read again once (8 s more) instead of judged by the smoothed value still on
  its way down; a first look after a boot check that saw the light arrive
  judges it instead of learning it as the night scene. Before, a lamp lit in
  those seconds could keep night until the next timer look (replay only, not
  yet run on a camera).
- Day/night: a bar set by a railed check (the lamp went off during the check)
  is learnt again by a later look that reads over 4 x darker, like the bar of
  a learning look. The debug line of a check that drops the bar now says
  "no bar learnt" instead of "bar kept".
- Day/night: a light that comes back 10 to 20 s after the switch to night no
  longer keeps night. It was learned as the night reference, so no jump
  followed (T21, T32 and T33 in a cellar: 26 min of night with the light on).
  A lit level under `day_gain` now starts one look 90 s after the switch,
  without an illuminator one check, not repeated at a level that found night.
  A night that reads above `day_gain` is unchanged. Three replay
  families cover it (Lu-Fi/openimp#2646).
- Recording: a write error (full card) no longer leaves an empty `.mp4` per
  GOP. A segment without video is deleted and the next open waits 5 s (#9).
- RTSP: a request sent right after `PLAY` in the same packet is answered
  instead of dropped. RTSPS control reads are bounded by the socket timeout,
  so a slow-dripped TLS record no longer outlasts the control-phase deadlines.
  UDP sessions drain all their server sockets, at most 64 datagrams per socket
  per pass (#8).
- RTP/SRTP: the random start sequence number is taken from the lower half, so
  a session never starts just below the 16-bit wrap (#10).
- Recording and timelapse before the first NTP sync: thingino boots on the
  firmware build time, which passed the old "before 2025 = unsynced" test.
  Files written before the sync (`/run/sync_success` or a clock step > 2 s)
  now count as newest for pruning, their mtimes are moved by the step, and a
  timelapse shot no longer replaces an existing file of the same name before
  the sync (#5).
- `image.max_again` / `image.max_dgain` on T10..T31 and C100: the defaults
  160/80 now mean the sensor bin's caps and are never written. Before, boot
  wrote 160 and the first day/night switch left the bin's cap (e.g. 220 on
  IMX307), and a configured 160 was not re-applied after a switch. Any other
  value is re-applied after each switch; returning to the default writes the
  bin value back (#14).
- RTSP on a link that keeps overflowing (weak Wi-Fi): recovery IDRs back off
  from 1 s to 8 s per stream while overflows repeat, and a client that lost
  frames skips the rest of that GOP instead of sending P-frames it cannot
  decode (Lu-Fi/openimp#1611). Other consumers of the same stream, WebRTC
  PLIs included, then wait up to one GOP for their keyframe.
- Saving a `/control` change no longer replaces `/etc/timps.conf` with only
  the changed keys when the file exists but cannot be opened (EMFILE, EIO);
  the change stays live and is reported as not persisted.
- WebRTC: a STUN request is rejected when FINGERPRINT is not its last
  attribute, and USERNAME is compared before the HMAC. Before, a datagram
  with hundreds of FINGERPRINTs cost one CRC over the message each, from
  any sender.
- Privacy masks: the dedicated `jpeg.*` channel (`jpeg.enabled = 1`, off by
  default) has no OSD and served unmasked `/snapshot.jpg`, MJPEG and
  `jpeg.snapshot_path` pictures. While a privacy region is enabled it now
  hands out nothing and deletes the last unmasked `jpeg.snapshot_path` file;
  the piggyback encoders (masked) are used instead.
- `daynight.mode = schedule` switched by the firmware build time before the
  first NTP sync. It now waits for `/run/sync_success` or a clock step.
- Recording: directories emptied by `record.min_free_mb` pruning are removed
  on the next prune walk. Before, the default name left 24 empty directories
  a day, and every walk got slower with the camera's age.
- RTSP: in the play phase, header lookups no longer read the CSeq or Session
  of a pipelined next request; UDP sockets of a session that mixes TCP and
  UDP tracks are drained; a lone `client_port=65535` gets `461` instead of
  RTCP to port 0.
- `/talk`: when the speaker cannot be opened (`audio.spk_enabled = 0`, AO
  failure) the WebSocket closes with 1011 `speaker unavailable` instead of
  counting the audio as accepted.
- HTTP: header lookups stop at the end of the request head (a header in the
  body was found before); a head over 4095 bytes gets `431`; a head ending in
  bare `\n\n` is served at once instead of after the 5 s deadline.
- HTTP: a wrong `?token=` / `X-Timps-Token` is delayed 500 ms and counted in
  the failed-login report like a wrong password.
- HTTP and RTSP: one peer can no longer bypass the pre-auth cap with
  connections it closes before they are 1 s old (at most 2x the cap of any
  age).
- Log lines replace control bytes from peer text (Host, paths) with `?`.
- `/talk` over TLS keeps its message deadline inside a TLS record read.
- WebRTC: the idle timer is refreshed only by authenticated STUN, SRTP and
  SRTCP, not by any DTLS-looking datagram from the peer address; a WebTorrent
  offer that outlives `webrtc_stop()` no longer starts a session; a released
  session also wipes the viewer's ICE password, tiebreaker and fingerprint.
- SRT: shutdown no longer waits for a caller thread stuck in
  `getaddrinfo()`; the listener's wrong-streamid and client-limit lines are
  rate-limited.
- `/control` and the config writer: a POST of an unchanged value that is not
  in the file yet (failed or pending write, earlier `"persist":false`) writes
  it; a numeric key with a non-number (`true`, `"3M"`) is rejected with 101
  instead of applied as 0, and so is an unknown `daynight.mode`; a failed
  `speaker.play` enqueue counts as rejected; alias lines of `videoN.*`,
  `osd<S>.<N>.*`, `privacy<S>.<N>.*` and `roi<S>.<N>.*` keys are replaced; a
  line with a NUL byte or over 510 characters is copied through instead of
  gluing onto or eating the next one; a long last line without newline no
  longer swallows an appended key.
- `/control` lock waits use the monotonic clock, so an NTP step no longer
  stretches or skips them; `caps.play.sounds` stays within its byte budget
  and lists only valid UTF-8 names.
- The startup-reboot marker is also cleared once it is 24 h old by its own
  file time, so a camera restarted more often than daily does not keep it
  for good.
- Motion: an IVS poll or read that fails at once no longer spins a core.
- OSD: when `IMP_OSD_SetRgnAttr` fails the previous picture stays (vendor
  libimp could show a freed buffer); the warning is rate-limited.
- Shutdown stops the test-pattern thread before day/night and IMP exit.
- T41 AutoZoom: a failed encoder restart after the window cycle no longer
  leaves the video thread marked as receiving.
- Timelapse: `keep_days` prunes the shots of the current run on a camera that
  never syncs its clock; after a failed shot write (full card) the wait
  doubles per failure up to 5 min (or one interval, if that is longer).
- Recording: a failed delete in the pruner (read-only card) is logged once a
  minute and retried after 5 s instead of a full walk twice a second; when
  `min_free_mb` is unreachable the log names other host directories under
  `record.dir`.
- Day/night: re-enabling `daynight.enabled` clears the Idle-Dark hook
  verdict; the idle linger counts from each night entry.
- Privacy masks: a POST that moves a zone (x and y, or the size or
  `enabled` together with the position) is applied once at the end of the
  request. Before, each key was applied on its own and 2-9 frames showed the
  zone at the new x and the old y, leaving parts of both places uncovered
  (Lu-Fi/openimp#2510).
- `build.sh` refuses to reset a dependency directory that is not its own git
  clone (it could `git reset --hard` the timps checkout).

### Changed

- `sensor.model` and `sensor.i2c_addr` are file-only: a POST reports them as
  `ignored` (error 103). A wrong value persisted over `/control` made every
  start fail before the HTTP server came up.
- HTTP answers built by the server carry `Cache-Control: no-store` (was
  `no-cache`) and `X-Content-Type-Options: nosniff`.
- `make` stops with an error for an unknown `PLATFORM` unless `IMP_INC` is
  set; before, it built against the T31 headers.

## [1.15.0] - 2026-12-15

### Added

- WebTorrent remote viewing: talk-back from the viewer page's Talk button to
  the camera speaker, as raptor has it. New key `webtorrent.talk` (default `0`,
  live; `0` also stops it on running sessions). With it, a backchannel build
  (`USE_BACKCHANNEL`), `audio.backchannel = 1` and the speaker on, a remote
  viewer whose audio is PCMU gets the audio answered `sendrecv`; timps
  decrypts the browser's SRTP (tag check, 64-packet replay window), decodes
  the mu-law and plays it through the backchannel speaker path, one talker at
  a time with RTSP backchannel and `/talk`. A writer thread per talking
  session does the speaker writes, so the video does not wait for the AO open
  or close; accepted audio is capped at 200 ms ahead of the clock and audio
  that waited more than 100 ms is dropped. Part
  of the optional WebTorrent build only; LAN WHEP is unchanged. Whoever has the
  link can then also speak through the camera. `GET /control` `webtorrent.talk`
  shows the effective value. Host test `make test-wt-talk` (DTLS-SRTP from
  openssl s_client, PCMU into a file-backed sim speaker). Tested on a T31
  (OpenIMP) over a local tracker with a scripted client and with Chrome
  (speaker muted): talk-back plays, the speaker is given back; opening the AO
  takes ~240 ms and closing it ~175 ms, once per talk burst, now on the
  writer thread (3-11 of ~365 packets dropped per 15 s burst). Not
  yet tested over the public trackers or with vendor libimp. About +4.5 KB
  code (+1.6 KB xz) on T31 in a WebTorrent + backchannel build.

- WebRTC (WHEP and WebTorrent share): lost video packets are resent on a
  generic NACK when the offer has `a=rtcp-fb:<pt> nack` (browsers do). Each
  session keeps about 3 s of sent SRTP video in a ring of 256 KB-1 MB, sized
  from the stream bitrate; the same packet is not resent within 40 ms. Video
  is paced at 2.5x the stream bitrate (at least 1 Mbit/s, a frame spread over
  at most 200 ms); resends are skipped while a session is more than 100 ms
  behind. Before, one lost packet froze the picture until a PLI keyframe
  (about 3.5 s on a phone). The session-end log line counts resends and the
  longest video send. Tested on a T31 over a share link with a phone: lost
  packets 633 -> 0, NACKs per minute halved; the freezes that remained came
  from the access point (ath10k skipping beacons every 20 s, "SWBA
  overrun"), not from timps. LAN WHEP uses
  the same code but was tested only by the host tests. About +2.9 KB code
  (text) on T31; RAM 256 KB-1 MB per session with NACK.

### Fixed

- Day/night: with `daynight.enabled = 1` and `image.running_mode = 0`, timps
  now runs `daynight.switch_cmd day` as soon as the automaton starts, before
  the boot check, instead of only at the boot check. The ISP starts in day
  mode, but after a restart at night the IR-cut filter was still out, so the
  IR scene showed in colour (magenta) for 14-24 s (measured on T10, T21 and
  T23, vendor libimp the same; openimp#1354). The boot check then skips its
  own day switch, so the filter does not move more often than before.

### Changed

- WebTorrent remote viewing is no longer labelled experimental (docs, wiki,
  project page). Since the v1.14.0 notes it was also tested from a phone on a
  mobile network (T23 camera behind a home-router NAT with outbound TCP 443 and
  UDP allowed): the STUN (srflx) candidate and the hole punch carried the
  session. `docs/ai/feature-list.md` now lists the feature.

## [1.14.0] - 2026-12-10

### Added

- Remote viewing through public WebTorrent trackers, experimental, off at
  build (`USE_WEBTORRENT`, implies `USE_WEBRTC`; thingino Kconfig
  `BR2_PACKAGE_TIMPS_WEBTORRENT`, default n) and at run time (`webtorrent.enabled = 0`). The viewer page at
  viewer.thingino.com plays a timps camera as it plays a raptor camera: same
  room hash, signed SDP (HMAC-SHA256), link format and `webtorrent.*` key names
  as raptor `rwd` c807eae. Media goes directly camera <-> browser over the
  WebRTC path; the trackers relay only the signed offer and answer. Compared
  with rwd: both default trackers at once (the viewer uses whichever answers
  first), WebSocket keepalive (30 s ping, dead after 75 s) and re-announce,
  a STUN query per viewer on that session's socket instead of one at start,
  hole-punch checks every 200 ms until the viewer's checks arrive (max 5 s),
  the key generated once and saved instead of a new one per start,
  `{"webtorrent":{"action":"rotate"}}` re-joins every tracker at once, the
  key and link never in the log or in `GET /control`,
  `webtorrent.max_sessions` (default 2) without evicting LAN viewers, and
  binary ids with a `0x00` byte. The link is the only access control; the
  trackers see the camera's public IP and the SDP, the STUN server the public
  IP. Rotate and `enabled = 0` also close running remote sessions. Audio is
  PCMU from `audio.codec2 = pcmu`, no libopus needed (the relayed offer is
  stripped to Opus, the answer uses PT 0, which the viewer's browser offer has
  because share.js prefers PCMU; PCMA is not in it); without PCMU, Opus in a
  `USE_STREAM_OPUS` build. No TURN, IPv4 only, no talk-back. Status and
  counters in `GET /control` (`webtorrent`), error codes 601-607
  (`caps.err_v` 2). About +32.6 KB code (`size` text) on T31 and T23 with the
  fleet flags (no `USE_STREAM_OPUS`); with those flags a build without
  `USE_WEBTORRENT` has the same size as v1.13.5 (with `USE_STREAM_OPUS` the
  Opus answer below adds code to every WebRTC build). Tested on a host build
  against a local tracker (`make test-wt`, `make test-wt-e2e`) and on a T23
  camera (OpenIMP) with tracker.openwebtorrent.com, tracker.webtorrent.dev and
  viewer.thingino.com in a browser on the same network: video and PCMU audio,
  rotate, off/on, shutdown 0.7 s. Not yet tested from a mobile network or
  behind a NAT that needs the srflx candidate. A camera network that blocks
  outbound TCP 443 (common for IoT VLANs) keeps the trackers unreachable
  (error 602). The host candidate comes from the default route when the
  tracker connection is local (proxy or tunnel).
- WebRTC answers carry Opus when `audio.codec = opus` (`USE_STREAM_OPUS`
  builds), the offer has Opus and no G.711 source matches; before, such an
  audio m-section was answered with port 0. G.711 keeps priority, so WHEP
  answers that worked before are unchanged.

## [1.13.5] - 2026-12-06

### Added

- Two start-up timing lines, logged once per start: `first JPEG chn%d: ...`
  (request, `StartRecvPic`, publish, frame age) and `first snapshot: ...`
  (request to sent). T30 (OpenIMP, IMX307 1080p): the first JPEG is published
  97-232 ms after the request, mostly encode time of a 200-830 KB JPEG.
  T30 OpenIMP binary +1.7 KB code.

### Changed

- T30: `image.hflip`/`image.vflip` and `image.running_mode` are set once per
  pipeline start, as on T20/T21/T31 since v1.13.4: no re-set at each chn0
  idle->active edge, and a `running_mode` change neither re-sets the flip
  (one 120 ms SDK wait less) nor kicks chn0. Measured 2026-12-06 on a T30
  (OpenIMP, IMX307, `general.fs_keepalive = 0`, `hflip = 1`, test build with
  this behaviour switched on at run time): the flip held over 5 chn0
  re-enables and 4 mode switches, and a mode Set latched within 2 s with chn0
  idle. T30 OpenIMP binary -48 B code.

### Fixed

- T32/T33: OSD texts and logos no longer show opaque black boxes. In the
  2.x libimp (vendor and OpenIMP) `gAlphaEn=1` means global alpha only, so
  the pixel alpha was ignored. timps now uses the pixel alpha there and
  folds `transparency` into the pixels (Lu-Fi/openimp#1224).
- T32/T33 in direct mode (`direct_mode=1`): stream 0 had no overlays and no
  privacy masks. They now go to the ISP OSD and the ISP mask blocks, as on
  T23 since v1.13.1. In direct mode timps reserves a 512 KiB ISP OSD
  picture pool (rmem) before `IMP_System_Init`; its default is 1 byte. The log line now reads `stream 0: direct mode, overlays
  and privacy masks drawn by the ISP OSD` (was `stream 0: T23 direct mode,
  ...`) (Lu-Fi/openimp#1227).
- Audio after a fast boot: the vendor OSS driver creates `/dev/dsp` before it
  registers the device, so `IMP_AI_Enable` could still fail right after the
  node appeared and audio stayed off (2 of 24 cold starts on a T30). timps
  now retries for 1 s more after the node appears. No change when `/dev/dsp`
  is there from the start.

## [1.13.4] - 2026-12-05

### Added

- `daynight.jump_hold_s` (default 20, 2..600, live): how long a lit-level
  jump, a near-bar creep or a colour move must hold before the night look.
  Was fixed at 20 s. Shorter gives colour sooner after a light switch at the
  price of more looks and checks for short lights; longer the opposite.

### Fixed

- A jump look no longer starts while the raw exposure reading is already
  back over the line: the smoothed level trails a light that went off by
  a few seconds, so a light only slightly longer than the hold passed it and
  the look found the scene dark again. T31 (OpenIMP) in a garage, one night:
  4 of 11 jump looks started with the lamp already off. Replay family
  `short_lamp` (22 s lamp, 5 times): 6 looks and a failed check (2 clicks)
  before, 2-3 looks and no check after. With `jump_hold_s`: T31 OpenIMP
  binary +232 B code.
- Audio input stayed off until a restart when `/dev/dsp` was not there yet at
  start, e.g. a fast boot that loads the audio module next to timps (codec
  init ~0.7 s). The AI enable is now retried every 100 ms for up to 8 s while
  the device node is missing; a failure with the node present gives up at
  once as before. T20 (OpenIMP), `/dev/dsp` hidden for 2 s after start: no
  audio track in 1 of 1 starts before, audio after 1.4 s in 2 of 2 after.
  T30 (OpenIMP, fast boot): audio ready 1.7 s after the first try. T31
  vendor binary +288 B code.

### Changed

- T20, T21, T31: `image.hflip`/`image.vflip` and `image.running_mode` are set
  once per pipeline start, no longer again at every chn0 idle->active edge,
  and a `running_mode` change no longer re-sets the flip or kicks chn0 for
  500 ms (raptor and prudynt also set the flip once). Measured 2026-12-05 on a
  T20, a T21 and a T31 (OpenIMP, `general.fs_keepalive = 0`): the flip held
  over 10 chn0 edges and 4 mode switches each, a mode Set latched within 2 s
  with chn0 idle, and a `running_mode` POST returns in 0.02-0.06 s instead
  of 0.55-1.06 s. T23 keeps the edge re-apply (openimp#1180) and the kick but
  no longer re-sets the flip after a mode change; T10, T30, C100, T40 and T41
  are unchanged (not measured). T31 OpenIMP binary -208 B code.
- Day/night no longer re-drives `image.running_mode` 8 s and 16 s after a
  switch; it only warns once when the mode did not follow. The re-drive fixed
  none of the documented incidents; the ISP readback verify and its one
  cycle do.
- T20/T30: the flip at the chn0 enable (T30: also after a `running_mode`
  switch) is set with one `IMP_ISP_Tuning_SetISPHVflip` call (one Temper guard and one
  120 ms wait in the SDK instead of two), with the single calls as fallback
  when the libimp lacks it. T20 (OpenIMP), `hflip = 1` + `vflip = 1`, start
  to first `/snapshot.jpg`: 1.16-1.23 s -> 1.03-1.05 s, flip correct in 3 of
  3 starts. T30 (OpenIMP, fast boot): chn0 enable to the chn1 start 241 ->
  121 ms. T20 OpenIMP binary +418 B code (with the audio retry).

## [1.13.3] - 2026-12-05

### Fixed

- T23: `image.hflip`/`image.vflip` from the config were often not applied at
  start (Lu-Fi/openimp#1180). Every FrameSource channel start rewrites the
  scaler register that holds the flip from its active value, and the flip
  set at the chn0 enable only becomes active at the next frame start, so
  the chn1 start ~30 ms later reverted it. timps now sets the flip again
  after every channel's enable edge on T23. Measured on a T23 (OpenIMP,
  vendor-equal driver), `hflip = 1` with stream 1 on: mirrored after 0 of 3
  starts before, 10 of 10 after. T23 OpenIMP binary +80 B code.

### Changed

- Start: httpd/RTSP no longer wait for the 500 ms chn0 latch kick at the end
  of the pipeline start (it only applies with `general.fs_keepalive` off, the
  default except on T23/T40/T41 with OpenIMP), and `image.hflip`/`image.vflip`
  are set once per start instead of twice (each set can wait 120 ms in
  OpenIMP). Lu-Fi/openimp#1170. T20 (OpenIMP), start to first `/snapshot.jpg`:
  1.81-1.90 s -> 1.15-1.17 s with keepalive off, 1.43 -> 1.17 s with it on;
  T23 (OpenIMP, keepalive on): 0.36 s before and after. The earlier first
  JPEG is darker: auto exposure ramps from sensor start, so a well-exposed
  picture comes no sooner (T20: mean luma ~100 at ~2.7 s either way). T30
  OpenIMP binary +96 B code.

## [1.13.2] - 2026-12-02

### Fixed

- fMP4 (`/stream.mp4`): the first client on an idle stream got three IDR
  frames in a row (Lu-Fi/openimp#874). The HAL's own IDR at encoder start
  was not charged to the hub's IDR clock, so the SPS/PPS warmup and the
  client's start request each forced another one. The HAL now stamps its
  IDRs, and the fMP4 start skips its request when a keyframe already reached
  the client's queue. T23 (OpenIMP) first frames before/after: I,I,I /
  I,P,P; T21 (OpenIMP), several IDRs at the first sub-stream start: 2 of 6
  starts / 0 of 6. RTSP, WebRTC and SRT skip the warmup IDR now too, but their own
  start request is unchanged and can still add one IDR about 0.5 s after the
  first. T23 OpenIMP binary +384 B code.

## [1.13.1] - 2026-11-29

### Added

- Audio input: a warning `audio in: N capture gap(s), M ms lost in the last 60s
  (reader too slow)` when captured frames are more than 60 ms apart, i.e. the
  AI ring overran under load. Before, such gaps were audible but not logged.
  T23 OpenIMP binary +512 B code.

- `general.client_queue_kb` (default 2048, 128..8192, file-only): the byte
  budget per client queue, so far the compile-time `FQ_MAX_BYTES`. A client
  that falls behind keeps at most this much video in RAM. Meant for 32 MB
  boards (e.g. 384 in the camera profile, Lu-Fi/openimp#800); a weak Wi-Fi
  client then sees gaps sooner. Default unchanged.

- T21 with OpenIMP: `image.ae_compensation` (0..255, 128 = neutral) through
  `IMP_ISP_Tuning_SetAeComp`, bound weak like `image.dpc_strength`: a vendor
  libimp (1.0.33, no such export) reports the key unsupported, and vendor
  T21 builds are byte-identical. Needs an open-tx-isp with the T21 AE
  target compensation (open-tx-isp `next` since 3ba242db9; an older kernel
  module ignores the value). Measured on
  a T21N/jxf23 at 5000 K: mean luma 99 / 106 / 118 / 129 / 144 / 159 at
  40 / 64 / 96 / 128 / 160 / 200, 4-5 s per step; 230 and 255 not measured
  as single points. OpenIMP T21 binary +4 B.

### Fixed

- RTSP/fMP4/WebRTC video: two frames with the same capture timestamp got
  timestamps 1 us apart, below one 90 kHz RTP tick, so clients saw equal dts
  (ffmpeg/Frigate `non monotonically increasing dts ... A >= A`). The T23
  frame source repeats a frame to hold the stream rate when fewer sensor
  frames arrive; on a loaded QC3 (T23DL, OpenIMP) about 1 frame in 10. A
  repeated or slightly older stamp now advances by half a frame and keeps
  the clock offset; the last-resort step is one tick (12 us).

- RTSP and WebRTC: the RTCP sender report paired each media timestamp with
  the packet's publish time, which includes the capture-to-publish delay. A
  thread that ran late and then published a backlog moved that pairing by
  the backlog, and ffmpeg re-timed the stream on every report ("non
  monotonically increasing dts", up to ~200 ms on audio under load, ~33 ms
  on the T23 sub-stream video without load). The pairing now uses the
  smallest delay seen in the last 5-10 s. Simulated: 91 of 108 reports
  moved the mapping by more than 5 ms before, none after. T23DL with
  OpenIMP, no load, ffmpeg `-c copy` on both RTSP streams for 10 min: 1 + 20
  warnings before, 0 + 0 after. OpenIMP T23 binary +108 B.

- T23 in direct mode (`direct_mode=1`, main stream over IVDC): stream 0 had
  no overlays and no privacy masks, because the IVDC frames never sit in
  memory where the normal OSD draws. timps now draws them with the ISP OSD
  and the ISP mask blocks, as the vendor SDK does (Lu-Fi/openimp#808).
  Text updates keep the region visible (data-only update); a live
  `image.hflip` change redraws every region, because the ISP mirrors the
  OSD with the picture. Tested on a T23DL with OpenIMP: overlays in the H.264
  stream and the JPEG snapshot, no frame without the timestamp in 110 frames,
  a live mask in both, hflip on and off live. Not tested with the vendor
  libimp. T23 binary +4.1 KB. The T23 driver ignores ISP OSD blocks sent
  before channel 0 streams (it checks them against channel limits that are
  set only then) and still returns 0, so the hostname and the logo, which are
  sent once, were missing. timps re-sends all ISP regions and masks once after
  the first channel-0 frame, and again after each channel-0 re-enable (+12 B).
  Tested on the T23DL with OpenIMP: time, hostname, uptime and logo after a
  restart and after an idle period with a new viewer; masks and a live hflip
  not re-tested with the re-send. A second re-send 2 s after channel 0
  starts covers the first snapshot after boot, which used to be that first
  frame and had only the time and the uptime (with `fs_keepalive`, channel 0
  runs from the start without a viewer). Tested after a cold boot on the
  T23DL: a snapshot 4 s after the start had only the time before, and time,
  hostname, uptime and logo after.
- `GET /control?stats=1` `system.mem_avail_kb` on kernels without
  `MemAvailable` (T23 and other 3.10 kernels) now also subtracts `Mapped`
  (at least `MemFree` remains). The page cache there holds the running
  programs on squashfs; counting it as free showed ~7 MB on a 32 MB T23
  that was close to a page-cache thrash. Also used by the recorder's
  `/tmp` clip memory check, which is now stricter on those kernels.

### Changed

- thingino's `S95timps` no longer runs `timpsd --check-libs` before the
  start: the daemon runs the same libimp check itself (same exit codes 78/79,
  lines under `LIBIMP` in syslog). Measured on a T30 with a cold page cache
  (two runs each): the init script returns after 0.8-0.9 s instead of
  2.7-2.9 s, so the init scripts after it start about 2 s sooner. The time
  to the ISP open (first picture) does not improve (2.8-3.5 s against
  2.8-2.9 s): the check process had loaded timpsd and libimp into the page
  cache, and the real start now pays that itself. A dynamic-loader error
  before `main()` is no longer logged by the init script; run
  `timpsd --check-libs` by hand. `scripts/test_s95timps_preflight.sh` is
  removed.

## [1.13.0] - 2026-11-21

### Added

- `/control`: `sensor.fps` applies live (POST, value > 0): the ISP retimes
  the sensor without a timps restart; the AE cap reference is re-learned.
  A top-level `"persist":false` in a POST applies its values without writing
  `/etc/timps.conf` (counted in `not_persisted`), for board scripts such as a
  day/night hook that runs the sensor at 15 fps and a softer sharpness at
  night. Tested on a T30 (OpenIMP) without IR LEDs: a day/night hook
  switched 25 <-> 15 fps live in both directions, the driver took each value
  and nothing was written to the file. The frame-rate conversion of a
  stream configured below the sensor rate is not re-derived (unmeasured).
- T32 and T33 builds (experimental, OpenIMP): `PLATFORM=T32` / `T33`
  compile against the T32 2.2.0 / T33 2.0.2.1 headers (header submodule
  now at gtxaspec/ingenic-headers 5bacc0f, which adds T32 2.2.0), with the
  T41 form of the ISP sensor/tuning API and the classic encoder path with
  their own rate-control structs. `image.max_again`, the day/night reading
  (total gain and integration time) and its AE reserve come from
  `AeExprInfo`, because `/proc` has no AE lines on the open stack;
  `jpeg.quality` maps linearly to `IMP_Encoder_SetJpegQp` (0..98). No ISP
  WB/NR/AE-compensation keys, ALC gain, rotation or ROI. First camera test
  on a T33L (OpenIMP): main and sub stream, snapshot and `/control` work,
  5.5 min without drops; `jpeg.quality` 95 comes out near q78, and the
  day/night reading needs OpenIMP's `AeExprInfo` (Lu-Fi/openimp#527, #531).
  T32 has not run on a camera. T31/T40/T41 binaries are unchanged
  (Lu-Fi/openimp#515).
- Build: a direct `make` adds `-fstack-protector-strong` only when the
  toolchain links it (the thingino uClibc toolchain has no libssp).
- Build: software AAC (`USE_FAAC`) also builds against faac 3.0 (libfaac
  ABI 3): whole-stream `bit_rate`, AAC-LC fixed (ABI 3 would pick HE-AAC by
  itself at low rates), TNS on (cheap since 3.0). faac 2.2, which thingino
  ships, keeps TNS off and is unchanged. The 3.0 path is compile-checked
  against the 3.0 header only; no camera has run it.
- Build: `make target` stops with an error when the IMP headers are missing
  (`$(IMP_INC)/imp/imp_isp.h`, e.g. an override source tree with an empty
  `include/` submodule). Before, the compiler fell back to the sysroot's
  headers without a word; with OpenIMP on T30 that broke the build
  (`IMPISPITAttr` unknown), elsewhere it could build against other structs.

### Fixed

- JPEG: the per-frame limit grows with the picture (0.75 byte/pixel, at least
  the old 1 MiB / 4 MiB on T40/T41). A noisy 1080p night frame (~1.1 MB on a
  T30) was dropped, so snapshot and MJPEG of that stream stayed empty at
  night.
- Startup/watchdog: the one-shot recovery reboot marker is cleared only once
  every enabled stream has delivered frames (or after 24 h), not as soon as
  the pipeline starts. An encoder that dies when its first viewer arrives
  (rmem short) rebooted the camera on every preview before; now it reboots
  once and then stays down with its log.
- Day/night without a working illuminator: a look whose `irprobe_cmd` fails
  now asks the day pipeline at once (one check) instead of waiting for the
  next look 45 min later, and a dark reading with the AE at its limit is a
  valid night reference, so a room light still counts as a jump. Seen on a
  T30 without IR LEDs in a dark basement, which stayed in night with the
  light on. Replay family `railed_dark_no_led`; on that camera a room light
  now switches to day within seconds and back to night when it goes off.
- Audio with the vendor libimp on T31, T40 and T41: `audio.ns`, `audio.agc`
  and `audio.high_pass` had no effect, because the vendor library applies them
  only to AI device 1 and timps recorded on device 0 (Lu-Fi/openimp#605).
  These builds now record on device 1. On that path NS without the high-pass
  filter stopped the audio on T31 and did nothing on T40, so `audio.ns` > 0
  now switches the high-pass filter on as well (log warning). Measured on a
  T40 and a T31X with the vendor stack: device 0 unchanged by any setting;
  device 1 with HPF + NS removes the DC offset (T40: about 21 dB less noise).
  OpenIMP builds and other vendor SoCs keep device 0. AGC on device 1 is
  not measured. The forced high-pass was checked on the T40 (NS alone now
  gives the same result as HPF + NS); the guarded build has not run on a
  T31X.
- Day/night: a camera could stay in night with the lamps on when the first
  look after a failed check read the AE at its limit (railed). That look
  learned no bar, so the next look, the one that saw the lamp, only learned
  and asked nothing. A railed dark reading now learns the bar too. Seen on a
  T10 with the vendor AE graph, where the antiflicker ceiling lands on 895 of
  896 lines in the dark; replay family `railed_dark_then_lamp`: day after
  31-36 s instead of never; the other 85 family pairs unchanged
  (Lu-Fi/openimp#609).
- Day/night: a colour look on a darker scene ("colour moved while the scene
  got darker") now takes the same skip test as every other look and judges
  with a fresh creep flag; before, it blinked the IR even when the lit level
  was already above the bar, and could reuse the dawn bar of an earlier look
  (fleet traces 2026-11-08/09: 23 pointless looks in one night). New replay
  family `ext_ir_cycle`.

- `image.running_mode` is no longer written to `/etc/timps.conf` while the
  automatic day/night engine runs (`daynight.enabled = 1`, `daynight.mode =
  auto`): the board script POSTs it on every switch, which rewrote the flash
  each time and made a restart start from the last mode. It still applies
  live; with a schedule or day/night off it persists as before
  (Lu-Fi/openimp#249). Switching auto off (`daynight.enabled = 0` or
  `daynight.mode = schedule`) writes the current mode to the file, and a
  build without day/night persists it always.

- A non-default `image.max_again` / `image.max_dgain` survives a day/night
  switch: the ISP driver reloads the sensor bin's gain caps on every
  running-mode change, so after the first switch the configured cap was
  silently gone. It is re-applied after each switch, and again from the
  frame path once chn0 delivers, since the mode can latch frames after the
  Set (also after a chn0 enable edge); the defaults (160 / 80) still leave
  the bin's caps in force (Lu-Fi/openimp#254, #4). On T40 the
  `max_again` log line is written only when the ceiling changes (#13).

- Day/night (auto): a standing ISP desync - the board script run by hand
  (`daynight day` while timps stands on night) - is switched back once after
  10 s. Before, `isp_desync = 1` was only reported, and the next look turned
  the IR LED back on into the colour pipeline. Switch by hand with
  `daynight.enabled = 0`. New replay family `hand_switch` (seen
  2026-11-10). It also works in Idle-Dark (which it leaves), not after a
  failed readback cycle, re-arms only on a readback that matches, and
  starts the darker-scene, jump and colour timers afresh (#6, replay
  family `hand_switch_idle`).

- Day/night (auto): the night reference follows a darker scene only when the
  level stays over 1.1 x the reference for 60 s; 3 readings in a row under
  that line (or one under the reference) end the timer. Before, one stretch
  over the line kept the timer running at 1.0-1.1 x, the reference moved
  and the learned day bar was lost, so a weak lamp's colour look only
  learned and the camera stayed in night (T10, 5000 K lamps,
  Lu-Fi/openimp#358, #11). New replay families `lamp_after_wobble`,
  `darker_noisy`.

- Day/night: a look requested with `{"daynight":{"probe":1}}` is no longer
  dropped when a jump or colour look in the same tick is skipped; the
  colour look on a darker scene goes through the same single skip test
  (#7, #13).

- Day/night: a check that has no exposure reading yet (after the ISP
  readback cycle) no longer judges: it waited out its settle during the
  cycle and took `-1` for day (seen on a T55A, 2026-11-11). The cycle
  restarts the settle, and the re-assert no longer POSTs a
  `image.running_mode` that contradicts the engine's own switch.

- Day/night: a look does not ask for a check while the reading without the
  illuminator is above `1.3 × day_gain / min(k, 1)`; 0 of 107 such checks
  found day in the fleet (2026-11-10/14). The skip test
  also runs while the scene bar is still to be learned (after a restart
  in the dark it was off). The desync re-switch backs off
  (10 s, doubling up to 16 min) until the ISP agrees for 60 s. New replay
  families `dawn_twice`, `hand_switch_repeat`; `dawn_ir` allows one more
  failed check (its longest wrong run drops from 331 s to 97 s). Fleet
  review in `dev_notes/FABLE-DN-LOG-REVIEW-2026-11-14.md`.

- Day/night: the boot fallback without any exposure reading now logs
  `asserting <mode> (image.running_mode in the file)`; in auto that file
  value is the last mode set outside auto (#12).

## [1.12.1] - 2026-11-08

### Added

- Project page at <https://lu-fi.github.io/timps/> and the wiki as a
  searchable docs site at <https://lu-fi.github.io/timps/docs/>, both built
  from the repository (`site/`, `mkdocs.yml`, `scripts/build-docs.sh`) by
  GitHub Pages; README and wiki home link them.

### Changed

- Image rotation is always built: the `USE_ROTATE` build option is gone, and
  `caps.rotation` is always reported. `videoN.rotation` still defaults to `0`,
  so nothing rotates unless configured; an SoC or libimp without a rotate path
  still coerces 90/180/270 to 0. Cost: about 1.1-2.8 KB code (0.5-1.3 KB
  compressed) per SoC. The thingino option `BR2_PACKAGE_TIMPS_ROTATE` goes away
  with the package update to this release.

- AI docs: English only (the German feature overview became
  `docs/ai/feature-list.md`), an honesty rule, per-feature availability,
  example Q&A, a bug-report checklist, links to the OpenIMP and open-tx-isp
  assistant docs, and `scripts/check-config-keys.sh` (config keys in
  `src/config.c` vs `docs/ai/config-keys.md`).

## [1.12.0] - 2026-11-07

### Added

- T30: FrameSource rotation 90/270 with OpenIMP (`videoN.rotation`), the same
  path as T10/T20/T21; it needs an OpenIMP whose T30 `SetChnRotate` rotates
  (OpenIMP `next` `17082ed3` or later). OpenIMP's `OpenIMP_Cap_FsRotate` /
  `OpenIMP_FS_RotateLimits`, where exported, replace the stub probe and the
  built-in size table on every SoC with this path (T10/T20/T21: never beyond
  timps' own envelope, see Changed). Current OpenIMP limits, the same for
  every channel, no fps cap: T31 4096x4096 align 2, T10/T20/T21 704x576
  align 16, T23 and T30 1280x720 align 16.

- T30 ISP, with the vendor and the OpenIMP libimp: `dpc_strength`
  (`SetDPStrength`), `drc_strength` (`Get/SetRawDRC`: `0` = off, `128` =
  the attributes read before the first change, other values a manual
  strength) and `defog_strength` (`SetAntiFogAttr`: up to 128 off, 129-170
  weak, 171-212 medium, 213+ strong). `sinter_strength`, `temper_strength`
  and `dpc_strength` map 0..255 onto the T30's 50..150 % (128 = 100 %, the
  vendor picture; before, 128 was written as 128 %). `colorfx` on T30 with
  OpenIMP only. `scene` stays off on T30 (the call is a no-op there); no
  `hue` on T30.

- T30 encoder ROI with OpenIMP: family A (`IMP_Encoder_SetChnROI`),
  `effective` (OpenIMP 03dd0ce3, device-tested by the OpenIMP maintainer).
  Vendor T30 stays `unsupported`.

- T40: `image.ae_compensation` (AE target, as on T41) and `image.max_again`
  (AE analog gain ceiling, 1024 × 2^(value/32)), live, with the vendor and the
  OpenIMP libimp.

- `videoN.mbrc` (T20, default `0`, restart): macroblock QP control via
  `IMP_Encoder_SetMbRC`. The vendor libimp and OpenIMP run it on unless told
  otherwise; at 1080p15 it raised the streamer from ~7 % to ~35 % CPU, so
  timps now turns it off (the first IDR at low bitrate comes out coarser).
  Reported as `video.<N>.mbrc` in `GET /control`.

- `caps.capped_rc` in `GET /control`: `1` when `rc_mode` `capped_vbr`/
  `capped_quality` really run capped, `0` when they run as VBR (classic SoCs,
  OpenIMP T40/T41 without `OpenIMP_Cap_CappedRc`). Report only.

- OpenIMP: a JPEG the library re-delivers while its encoder is busy
  (`OpenIMP_Encoder_StreamIsReused`) is no longer published as a new picture,
  up to 4 in a row and only within 1 s of the last delivered JPEG, so
  `/snapshot.jpg` waits for a fresh one but never more than 1 s. The skip run
  resets when the JPEG channel stops. Counted in `jpeg_reuse` (`available`,
  `reused`, `skipped`) in `GET /control`.

### Changed

- Day/night at dawn: fewer IR looks and failed checks. A look whose lit
  level already sits above the bar is skipped (`look (<why>) skipped`), since
  the scene without the illuminator reads no brighter; this removes about half
  of the morning looks in the fleet logs. A creeping light (no 10 s step of
  more than 15 %) is judged with the jump bar and a failed check's k, also
  when the colour woke the look. Near the bar a creep looks once the last
  dark reading predicts day (`look (near)`). A lamp lit within the settle
  after a check is no longer adopted as the night reference. A check reading
  under 1.5 x `day_gain` waits the 10 s hold before it is called night, and a
  railed check no longer sets k. Replay corpus 77 pairs (six new from the
  measured 2026-11-07 dawns); fleet what-if over 121 mornings: failed checks
  178 -> 94, day on average 5 min later.

- `general.fs_keepalive` defaults to `1` on every SoC: the FrameSources run
  from start to stop, so the AE (and with it day/night) keeps working while
  nobody watches, and no FrameSource edge happens at runtime. `-1`/`auto`
  keeps the old per-build rule (on for OpenIMP T23/T40/T41 only), `0` turns
  it off. An invalid word still parses as `-1`/auto, so with the new default
  a typo turns the keepalive off on every other SoC. Cost: the FrameSource
  buffers stay allocated (about 6.3 MB rmem for a 1080p main stream plus
  0.7 MB for a 640x360 substream; the peak with clients on every stream is
  unchanged).

- `daynight.heartbeat_max_s` defaults to `64800` (18 h, was 12 h). A winter
  night is longer than 12 h, so the guarantee check ran before dawn on every
  camera every morning and always found night (one click pair each).

- Day/night: a look asks for a check only where `k × dark` is within
  4 × `day_gain`. After a railed check the bar was `0.85 × dark`, blind to
  the distance to day; at dawn colour looks asked at 19 × `day_gain` and
  each cost a click pair (fleet: 1-2 per camera and morning).
  `daynight.day_trigger` now publishes the bar actually used (clamped by
  this rule and `k`), so it can be below `day_gain`.

- Day/night: when the lit night picture gets darker while its colour moves
  beyond `daynight.color_pct`, timps still takes the darker exposure as the
  new reference but keeps the colour reference and starts a colour look,
  once the colour change has held for 20 s (as for a colour jump, not one
  tick). A lamp coming on while other cameras' infrared goes off (several IR
  cameras facing one room) left a camera in night until the 6 h timer;
  replay `shelf_lamp`: day after 72 s.

- T40 day/night: while an `image.max_again` cap is set, the AE gain ceiling
  comes from `IMP_ISP_Tuning_GetAeExprInfo`; the `/proc` reading overstates
  the AE reserve under a cap.

- T30 H.265: the live rc keys (`rc_mode`, `bitrate`, `qp`, `min_qp`,
  `max_qp`, `quality_lvl`, `change_pos`, `i_bias_lvl`) apply at once on a
  T30 H.265 stream, with the vendor and the OpenIMP
  libimp. T21 H.265 stays restart-bound; `fps`, `gop` and `codec` stay
  restart keys.

- T23: rotation 90/270 now goes through OpenIMP's
  `IMP_FrameSource_SetChnRotate` like T10/T20/T21 (OSD, privacy and motion
  stay on the rotated stream). The timps-own software path (CPU transpose +
  unbound YUV encode) is removed, and with it the `USE_SW_ROTATE` make knob
  and `BR2_PACKAGE_TIMPS_SW_ROTATE`. T23 with the vendor libimp has no
  rotation. **The direction changes**: the software path turned 90
  clockwise, `SetChnRotate` turns 90 counter-clockwise (`rotTo90` 1, as on
  every other SoC), so a T23 configured with `rotation = 90` must change to
  `270` (and the other way round).

- `video.<N>.rotate_path` never reports `"sw"` any more (`off`/`hw`/`band`);
  error 208 `ERR_ROT_SMALL` is unused.

- T10/T20/T21 rotation stays within timps' own envelope (sub stream only,
  at most 704x576, align 16) even if the libimp reports more (OpenIMP before
  2c9cd7b5 reported 4096x4096 align 2 there). An alignment from
  `OpenIMP_FS_RotateLimits` that is not a power of two is rounded up to the
  next power of two. The refusal lines no longer name OpenIMP `6b7f5ae`:
  `... - UNROTATED (needs an OpenIMP that rotates on this SoC)`, and
  `SetChnRotate refused WxH - UNROTATED` without a suffix.

### Fixed

- T30 with OpenIMP: `videoN.codec = h265` needs a libimp that exports
  `OpenIMP_Cap_H265` (OpenIMP `next` `8913304e` or later) and otherwise falls back to h264 with a WARN; before,
  the encoder channel failed and timpsd exited. The vendor T30 libimp takes
  h265 as configured.

- T40/T41 with OpenIMP: the JPEG thread no longer polls the encoder during
  the 2 s idle linger after a snapshot. OpenIMP encodes JPEG in software
  inside `PollingStream` (~0.15 s per 1080p frame), so every snapshot cost
  about ten discarded encodes. Measured on a T41 with one snapshot every
  10 s: JPEG thread 21 % -> 3 % of a core, snapshot latency unchanged
  (0.2 s).

## [1.11.1] - 2026-10-25

### Added

- Test pattern mode 5 (`{"testpattern":{"mode":5}}`): a still pattern written
  into the middle of the ISP, after sharpening, where the libimp reports it
  through `OpenIMP_TestPattern_Supported(5)` (`caps.testpattern.isp_mid`;
  OpenIMP c5fedf2a+, T23 so far). The WebUI shows it as the ISP stage of the
  test pattern banner.

## [1.11.0] - 2026-10-25

### Added

- Encoder ROI on T40/T41 with OpenIMP: experimental, runtime-detected through
  `OpenIMP_Cap_EncRoi`. Regions are sent as QP deltas. With a T41 libimp
  older than OpenIMP 958f7f3 the encoder ignores them under FixQP; such a
  stream reports `caps.roi.streams[N]` = `"fixqp"` and the WebUI shows the
  ROI editor inactive with the reason. From 958f7f3 FixQP streams take
  regions too.
- Crop (`image.fcrop_*`) on T40/T41 with OpenIMP through the ISP AutoZoom:
  experimental, runtime-detected through `OpenIMP_Cap_AutoZoom`. Live on
  every stream up to the driver's envelope at once (1920x1080 with
  open-tx-isp 9fc513c8, read from `t41_msca_live_max_w/h`; 768x432 with
  older drivers), a larger one restarts its framesource with the encoder
  stopped (about 45 ms gap, new keyframe). No upscaling. T40 with OpenIMP
  takes the same path (live up to 4K, no restart).
- T40/T41 rotation follows the vendor I2D semantics: the framesource stays
  unrotated, only the encoder gets the swapped size; 180 is a real I2D
  rotate. With OpenIMP it needs `OpenIMP_Cap_I2dRotate`, otherwise rotation
  is refused (`caps.rotation` = `[0]`). Width/height must be multiples of 8.
- T41 with OpenIMP: `image.drc_strength`, `image.dpc_strength` and
  `image.defog_strength` (ISP module ratios 2/3/4, 0..255, 128 = vendor
  picture), live.
- `/control` `encoder.<N>.telemetry` on T40/T41 with OpenIMP
  (`OpenIMP_Encoder_GetTelemetry`): frames, bytes, IDR count, delivered fps
  and kbit/s, average and maximum encode time.
- T40: RTSP and fMP4 clients wait up to 5 s (was 2 s) for the first
  parameter sets; the open T40 driver needs about 3.3 s from start to the
  first frame.
- Test pattern (OpenIMP `OpenIMP_Cap_TestPattern`): `{"testpattern":{"mode":0..3}}`
  in `/control`, buttons on the WebUI preview page. Day/night is held in day
  mode while it runs; mode 3 scores the motion detection (hits, misses,
  false alarms, detection delay).
  Mode 4 shows the sensor's own test pattern through the whole ISP, with
  AE/AWB hold switches (`caps.testpattern.sensor`).
- `caps.fcrop.restart`: per stream, 1 = it takes the current window only at
  the next timps start. `caps.fcrop.api`: `frontcrop` or `autozoom`.
- Day/night: a second look trigger at night. When the colour of the
  illuminator-lit picture (global R/G or B/G of the ISP's AWB statistics)
  moves `daynight.color_pct` (new, default 3, 0 = off, live) from its value
  after the last look for 20 s, the camera looks at once. A weak lamp that
  hardly brightens the IR-lit picture (Eufy S350 with a 30 % bulb: exposure
  unchanged, B/G -4 %) now ends the night within about 40 s instead of at
  the next 45-min look. It only starts a look (8 s dark, no click); colour
  looks are at least 5 min apart and the gap doubles up to 45 min until a
  timer look. No colour look while the lit scene is darker than the
  reference; after a colour look that found night, the colour returning to
  its value before the look is no new light. The statistics are read every
  5 s at night (43-123 µs per read). Per-zone AWB statistics are read on T40/T41/T23/T31/C100
  vendor, T10/T20 OpenIMP, and on T23/T31 and T40/T41 OpenIMP where the
  libimp exports `OpenIMP_Cap_AwbZone` / `OpenIMP_Cap_AwbStatistics`;
  elsewhere `GET /control` reports `daynight.color_trigger: "unavailable"`. New status fields
  `daynight.color_trigger` and `daynight.color_dev_pct`.
- FrontCrop: `image.fcrop_upscale_pct` (default -1 = leave the driver's
  value, live) sets the open-tx-isp `fcrop_upscale_pct` on T23/T31 OpenIMP,
  so a crop window smaller than the stream is upscaled; ceiling in the new
  `caps.fcrop.upscale_max` (100 = 2.0x on both, device-tested; T31 at 150
  hard-hangs). Lowering it re-applies the window or returns to the full
  sensor. Elsewhere a POST answers `"unsupported"` (104).
- `GET /control`: `video.<N>.rotate_path` (`off`/`sw`/`hw`/`band`, `USE_ROTATE`
  builds) says how a running stream is rotated, so the WebUI can tell the T23
  software path (text OSD only, no logo or privacy) and the vendor-libimp top
  band from a full-frame rotation.
- `GET /control?stats=1`: a `system` object with load average, total and
  available memory, the machine's CPU % and timpsd's own CPU % and RSS, for the
  WebUI stats card. CPU values are tick deltas since the previous sample
  (held at least 2 s), -1 at first.

### Changed

- T40 with OpenIMP: `general.fs_keepalive` auto is on, like T23/T41. Without
  frames the open T40 driver runs no AE, so day/night read a frozen exposure
  while nobody watched.
- Day/night: the boot check no longer waits up to 2 min for a steady
  exposure. When the first four readings are all above 4x `day_gain` it
  checks at once; otherwise it waits at most 30 s. An open-stack T31 in a
  dark garage showed a black day picture for 2 min after every start.
- Day/night: with a working colour trigger the timer look runs every 6 h instead of 45 min (about 6 instead of 16 dark 8 s looks per night); jump and colour looks still react at once. Without colour statistics it stays at 45 min.
- Day/night: a look taken while the lit level is still moving (a lamp coming
  on, another camera's look) no longer sets the reference
  (`night_baseline`); the next settled level after it does, within 60 s. A
  jump held for 20 s still counts.
- Day/night: a look started by a jump no longer asks below a fixed
  2 × `day_gain`. Every look→check pair teaches `k` (check reading / dark
  look reading, median of the last 5, 0.7..2), and the dark readings of the
  last 4 failed checks are kept across jumps. A jump look now asks below
  0.9 × the lowest failed dark reading (at most 2 × `day_gain`, at least
  `day_gain / k`). Evening lamps and a TV in a living room (cam-wohn: the
  check read 1.4-1.9 × the look) cost a click pair at every jump, about 8 per
  evening; neighbouring cameras' infrared did the same all night on a T10
  in a basement. Now about 2 per evening or night, and a brighter light
  (the morning ceiling light, a 100 % lamp) still asks. `k` is logged in the
  `look (...)` debug line.
- Day/night: light that creeps in (dawn with daylight infrared, a fire)
  asks again only once the k of the failed check predicts day; a sudden
  light still asks at once. A bedroom dawn on replay: 7 -> 3 failed checks.
- Day/night: every stream gets a keyframe 0.8 s after an IR or IR-cut
  switch, once the AE has settled; before, starved P-frames showed the old
  picture until the next GOP keyframe.

### Fixed

- Day/night: the check lockout after failed checks stops doubling at 16 min
  (1, 2, 4, 8, 16, 16 ... min). A T10 among other IR cameras had grown it past
  an hour and stayed in night while its neighbours switched to day. A look
  that predicts day during a lockout now logs `-> locked (N s)` instead of
  `-> check`.
- `daynight.trace_path` rotates to `<path>.1` past 256 KB instead of 1 MB:
  at about 32 KB/h the trace on `/tmp` now holds at most 512 KB of RAM
  (before 2 MB) on 36-42 MB cameras.
- Day/night on vendor T21 no longer reads `daynight.isp_path`: the vendor
  tx-isp-t21 driver corrupts the kernel heap on that proc read, and an oops
  killed the day/night thread. Exposure comes from IMP only there.
- A day/night thread that stops ticking (no tick for 10 x `interval_ms`, at
  least 60 s) is logged as an error once.
- Day/night: a check takes "day" only once the reading has stayed below
  `day_gain` for 10 s after the settle time; "night" is still final at once.
  The open T40 driver reported the night-side exposure for about 14 s after
  the switch, so a check in the dark read "day" and the camera sat in day
  mode with its illuminator off, which also set off every IR camera next to
  it.
- T40/T41: 4K JPEG snapshots larger than 1 MiB were dropped; the JPEG
  buffer cap is 4 MiB there (a 4K frame at q75 is 1.6-3.3 MB).

## [1.10.1] - 2026-10-12

### Security

- HTTP: every non-loopback request must name the camera in its `Host`
  header (IP literal, `localhost`, the hostname, `<hostname>.<domain>`), or
  it gets `421`. Closes DNS rebinding against `/control` with default
  credentials. New file-only key `http.allowed_hosts` for reverse proxies and
  DNS aliases (`*` = off). The PNA preflight consents only for a same-host
  `Origin` or a valid token.
- HTTP Digest: a nonce is only accepted from the peer it was issued to (it
  was stored but never compared), so a sniffed response cannot be replayed
  from another host within the nonce lifetime.

### Added

- Encoder ROI on T23 with OpenIMP: `caps.roi.tier` is `effective` when the
  libimp exports `OpenIMP_Cap_T23HelixRoi` (OpenIMP c271c07, in
  v2026.10.11-rc1), `unsupported` with an older libimp (it drops the regions
  silently) or with `OPENIMP_T23_ROI=0`. Same `SetChnROI` path as T21,
  `qp_delta_eff` -12..13. Vendor T23 stays `unsupported`.
- `/control` error codes: a POST reply carries `"errors":{"<key>":<code>}`
  when a key was refused (101), unknown (102), file-only (103), absent on
  the SoC (104), or a `videoN.rotation` cannot be applied (201) or would be
  refused at the next start (202 main stream, 203 alignment, 204 size,
  205 fps, 206 OpenIMP cannot rotate). `GET /control` gains
  `video.<N>.rotation_state` (why a stream runs unrotated since the last
  start, until now only a log line) and `caps.err_v`. Table and fixes:
  `docs/ai/error-codes.md`.

### Changed

- Day/night: a new, much smaller decision engine (`dev_notes/dn-redesign.md`).
  Night→day: a look with the IR illuminator off for 8 s (silent) every 45 min
  or when the lit level falls `daynight.jump_pct` (new, 20 %) below the last
  look (a level 10 % above it for 60 s becomes the new reference); a check with the day pipeline (one click) when the look reads bright
  enough; failed checks lock out for 1, 2, 4 … min; a check anyway after
  `heartbeat_max_s` without a day reading. Day→night after `day_confirm_s`,
  6 s when very dark. Lamps after a failed check reach day in ≤ 60 s, light
  off reaches night in ≤ 40 s, no pendulum, 0.3 % dark night video. Retired
  (ignored with one warning): `probe_min_gap_s`, `probe_confirm_s`,
  `boot_probe`, `diagnose_thresholds`; the status object no longer echoes
  the old constants. `daynight.o` 43 → 22 KB. The 72-scenario corpus is
  replaced by behaviour families × camera profiles (`make test-dn-replay`).
- Build: link-time optimisation on by default (`USE_LTO=1`, `-flto=auto` on
  compile and link, also with thingino's `CFLAGS`/`LDFLAGS`): stripped
  `timpsd` 24-28 KB (~6 %) smaller on T10-T41. `USE_LTO=0` gives the previous
  binary byte for byte.
- Log: 71 messages longer than 120 characters (mostly day/night and
  `HAL_ING`) now carry only subject, values, key names and a short hint; the
  explanations are in the log-message dictionary of
  `docs/ai/troubleshooting.md`. Log format strings -6.6 KB, `.rodata` -5.7 KB
  on T31/T20 OpenIMP. Tokens the QA scripts and the replay corpus match stay;
  the corpus follows the reworded day/night lines.
- `/control` writes `/etc/timps.conf` at most once per 3 s: the first change
  after a quiet window is written before the reply as before, later ones are
  collected and written when the window ends, at shutdown, or at once with a
  restart-required key. The POST reply gains `pending` (keys queued),
  `GET /control` gains `persist_pending`; `not_persisted` now also counts a
  failed write. Slider drags and automations no longer rewrite the flash
  10-50 times a second. `timps-qa.sh` waits for `persist_pending` 0 before it
  reads or restores the file.

### Fixed

- `/control`: `roi<S>.<N>.*` POSTs are refused (`"unsupported"`) whenever
  `caps.roi.tier` is `unsupported` at run time (libimp without the setter,
  `OPENIMP_T31_ROI=0`), not only in builds without ROI; before, they were
  accepted and persisted but never applied.
- `/control`: a libimp call that never returns no longer freezes the API. A
  POST waits at most 10 s for the one in progress, then gets `503`
  `"reason":"busy"`; a request thread stuck in an apply or a `GET /control`
  for 30 s ends timps through the watchdog path (log `a /control request has
  been inside libimp for N s`, then the one-shot recovery reboot). Checked
  from the main loop's 1 s tick, no new thread.

- Video watchdog: a kept FrameSource (`general.fs_keepalive`, auto on for
  open-stack T23/T41) is no longer disabled/enabled; the encoder alone is
  restarted and 5 failed cycles escalate to the exit + recovery reboot as
  before. 1.10.0 still cycled it, the edge that hangs these SoCs. Video and
  JPEG watchdogs now take that decision from one host-tested rule
  (`fs_ref.h`), and a kept channel refuses a recycle outright.
- HTTP query parameters (`token`, `chn`, `stream`, `boundary`,
  `fields`/`clients`/`stats`/`dn_history`, `since`/`last`/`max`, WHEP `chn`)
  are matched as whole names after `?` or `&` (one `ms_qparam()` for httpd
  and `/talk`); `?xtoken=` or `?foo=chn=9` no longer count.
- `/control` POST: the body may be up to 8 KB whatever the headers in front
  of it; a browser with large cookies on the camera's host could get `413`
  for a normal settings page before (body limit was 4 KB minus the header
  bytes). Bodies that do not fit next to the headers are read into the heap
  like a WHEP offer.
- HTTP and RTSP log a failing `accept()` (once a minute, with the error),
  e.g. `Too many open files`: before, connections just hung in the backlog
  with nothing in the log.
- OSD `{hostname}`: a hostname of 128+ characters could be read past its
  buffer (no NUL guarantee from `gethostname()`).
- Day/night hooks (`switch_cmd`, `irprobe_cmd`) no longer inherit file
  descriptors above 1023 (`RLIMIT_NOFILE` > 1024): the child closes every fd
  the daemon has open, so libimp device fds cannot keep a kernel module
  busy.
- On-demand clips (`record.clip`, send2 video) are written to `/tmp`, i.e.
  RAM: the length is now cut so the clip fits twice into both the free
  `/tmp` and the available memory (`MemAvailable`, or free + reclaimable
  cache on 3.10 kernels), and refused with a WARN when not even 1 s fits. A
  30 s clip at 3-4 Mbit/s (11-15 MB) could OOM a 64 MB board.

## [1.10.0] - 2026-10-11

Encoder ROI (`roi<S>.<N>.*`) and ISP FrontCrop (`image.fcrop_*`) arrive with
per-SoC tiers (`effective`/`experimental`/`unsupported`) reported in
`caps.roi`/`caps.fcrop`; the FrontCrop tier on T23/T31 is detected at start
from the driver. The crop window follows `image.hflip`/`vflip` on OpenIMP.
T40/T41 boards with the sensor off I2C 0 / MCLK0 (Eufy S350) get `sensor.*`
wiring keys. Day/night fixes the plateau rule, IR-lit cellars and an
unreachable `night_gain`, and adds Idle-Dark (off by default). New: the
`openimp` QA profile, `timpsd --check-libs`, the FrameSource keepalive, and
the firmware WebUI ROI and Crop / zoom editor.

### Added

- **T40/T41 sensor wiring keys** `sensor.i2c_adapter`, `sensor.mclk`,
  `sensor.video_interface`, `sensor.default_boot`, `sensor.rst_gpio`,
  `sensor.pwdn_gpio` (file-only, restart; unset = unchanged) for boards that
  wire the sensor off I2C adapter 0 / MCLK0 (Eufy S350 / SC830AI).
  `sensor.video_interface = 1` (MIPI CSI1) exists only on T40; T41 drops it
  with one WARN.
- **QA: `scripts/timps-qa.sh --profile openimp`** (or `--only openimp`), an
  opt-in section that checks FrontCrop and encoder ROI in the picture (NCC of
  the cropped snapshot against the requested window; Laplacian sharpness inside
  vs outside a ROI box on I-frames) plus the OpenIMP-only image keys, per
  `caps` tier, with save/restore of every touched setting. A small effective
  ROI delta (T21) is graded under `fixqp`/`vbr`, the wrong direction is FAIL
  at any delta; the brightness/ae_compensation lift needs two high readings.
- **Encoder ROI: `roi<S>.<N>.*`** (`enabled`, `x`, `y`, `w`, `h`, `qp`,
  `qp_mode`; 4 regions per stream), per-region QP for H.264 via
  `IMP_Encoder_SetChnROI`, live (applied by the encode thread before its next
  frame). timps converts x/y/w/h to the SDK's two inclusive corners, rounds out
  to 16x16 macroblocks, clamps into the picture and clamps qp (absolute 0..51,
  delta -25..25; an absolute QP further than 25 from any picture QP the rate
  control can produce goes out as a clamped delta, see Fixed). H.265 and rotated streams ignore their regions: a file value
  logs one WARN at start, a POST is accepted and persisted but changes nothing
  and logs nothing (`caps.roi.streams` shows the stream state).
  Device-tested by the OpenIMP maintainer (not by timps) on T10, T20 and T21
  with OpenIMP (T10: QP51 -25 % bitrate; T20: QP51 block visible, QP15 clean;
  T21: on by default, libimp env `OPENIMP_T21_ROI=0` turns it off and timps
  reports experimental); vendor T10/T20/T21 are experimental (T21: no effect
  seen). T23 refuses the keys (the vendor encoder only stores the region), as
  do vendor T31, T30, T40, T41 and C100.
- **T31 encoder ROI with OpenIMP** via `IMP_Encoder_SetChnRoiAttr` (the
  T40/T41-family API: 10 windows in x/y/w/h pixels, `DELTA` or `FIXED_QP`).
  The four `roi<S>.<N>.*` regions map onto windows 0..3 (4..9 off), one call
  per apply; the rect is the macroblock-aligned one, clipped to the picture
  (libimp refuses `x+w` past the width). Delta -25..25, live without IDR,
  H.264 only, re-applied after every stream start and recycle like T10..T21.
  Bound weak (with `GetChnRoiAttr`): the vendor T31 libimp and OpenIMP builds
  without it report `unsupported`, as does libimp env `OPENIMP_T31_ROI=0`
  (stored regions are then not sent).
  Device-tested by the OpenIMP maintainer (claude/t31-roi d03ca24,
  claude/roi-qp-clamp fec3e69; neither is on OpenIMP main/next yet, an older
  OpenIMP reports `unsupported`), host-tested in timps only (`make test-roi`).
- **ISP FrontCrop: `image.fcrop_enable`/`fcrop_x`/`fcrop_y`/`fcrop_w`/`fcrop_h`**
  (sensor pixels, x/y = left/top; the SDK orders top, left). Evened, moved
  inside the sensor, at least 64x64, applied once per POST and at start.
  Device-tested by the OpenIMP maintainer on T10, T20 and T21 with OpenIMP
  (T20: downscaled streams only), live. T23 and T31 with OpenIMP are
  effective and live when the driver has the open-tx-isp `fcrop_upscale_pct`
  parameter (T23 164225e5/25b1d8c7, T31 27dc8be4, both in b15ef235), checked
  once at start; without it T31 is experimental, live, and **T23 experimental
  and start-only** (`caps.fcrop.live` 0, a POST persists and applies at the
  next restart; needs open-tx-isp 3cf9bdac+, older drivers hung the pipeline
  on a crop change). Vendor T31 stays experimental. A window the SDK refuses with `-EINVAL` (T23:
  smaller than the stream-0 size) is `caps.fcrop.state` `rejected` with a
  single WARN; other errors stay `failed`. Vendor T23, T40/T41, T30, C100 and
  vendor T10/T20/T21 refuse it.
- **`caps.roi` / `caps.fcrop`** in `GET /control`: the tier (`effective`,
  `experimental`, `unsupported`, `sim`) this build and libimp allow, ROI stream
  states and the FrontCrop state, from the new `src/roi_caps.h`.
  `caps.roi` also carries `api` (`chnroi`/`roiattr`), `slots`, `qp_delta`
  (what is sent), `qp_delta_eff` (what the encoder honours: T21 -12..13),
  `abs_window` (25) and `rejected` (per-stream bitmask of regions outside the
  picture); `caps.fcrop` carries `step`, `min_win` [w,h], `zoom_max`,
  `upscale_pct` (open-tx-isp `fcrop_upscale_pct` on T31/T23, -1 elsewhere),
  and per-stream `zoomable`/`zoomed` (T10/T20/T21 zoom only downscaled
  streams). Both setters
  are weak imports, so a libimp without them reports `unsupported`.
  `make test-roi` covers the validation and the tier matrix of all SoCs.
- **`caps.daynight`** in `GET /control`: `{available, ir_idle}`, whether this
  build has day/night and whether `daynight.ir_idle_off` can act on this start
  (it needs the FrameSource keepalive).
- **WebUI (firmware): "ROI" and "Crop / zoom" tabs on the overlays page**
  (`streamer-overlays.html`, `a/roi-crop.js`): up to four regions per stream,
  moved and resized on the preview, with QP and mode; zoom and position
  sliders for the crop. Both show the tier from `caps.roi`/`caps.fcrop` and
  lock on `unsupported`; the ROI tab says when the stream is H.265 or
  rotated. The OSD tab's arrow-key nudging now acts only in its text pane.
- **`timpsd` refuses a libimp that does not fit the build** instead of
  crashing on it. Before the config, the lock or any IMP call it opens the
  loaded `libimp.so` and exits **78** when the flavour differs (an OpenIMP build
  on the vendor libimp or vice versa; OpenIMP is recognised by its
  `OpenIMP_*` exports) and **79** when one of the 24 IMP functions every start
  calls is missing (`LIBIMP_REQUIRED` in `src/hal/libimp_check.h`), logging
  e.g. `libimp mismatch: this timpsd is built for OpenIMP (USE_OPENIMP=1) but
  /usr/lib/libimp.so is the Ingenic vendor libimp - install the
  vendor-flavour timpsd (USE_OPENIMP=0) or the OpenIMP libimp`. If libimp
  cannot be opened or nothing resolves it warns and starts as before.
  `scripts/check-libimp-required.sh` verifies the table against libimp
  builds and the IMP headers; `make test-libimp-check` covers the decision
  and the dlopen glue. Host-verified only: no device run of the check yet
  (procedure in `dev_notes/LIBIMP_CHECK_DEVICE_TEST_2026-10.md`).
- **`timpsd --check-libs`** runs only that check (no config, no lock, no
  device; exit 0/78/79, and 80 when it could not check). thingino's
  `S95timps` runs it before starting and leaves a mismatched daemon
  unstarted, logging under tag `timps`; on any other exit code, 80 included,
  it logs the first line at `daemon.warn` and starts the daemon
  (`scripts/test_s95timps_preflight.sh`).
  **`-V`/`--version`** prints the version (`-v` stays verbose).
- **T41 with the open stack: `image.temper_strength`.** `SetModule_Ratio`
  entry 1 is temporal denoise, visible only at high gain: frame-to-frame noise
  9.8 at 0 vs 2.5 at 128 (no further change at 255), independent of
  `sinter_strength`. Supersedes the 1.9.33 note that it stays unsupported.
  Only built with `USE_OPENIMP`.
- **`general.fs_keepalive`** (`-1` auto, `0` off, `1` on; file-only,
  restart). On, every video FrameSource (and the dedicated `jpeg.*` one) is
  enabled once at start and held until stop; encoders stay on-demand.
  `caps.framesource` in `GET /control` reports the resolved value. Auto is on
  only for OpenIMP builds on T23 and T41 (see Fixed). Elsewhere `1` is an
  opt-in: its idle CPU/heat/power cost is unmeasured, and the pools stay
  allocated (~6.3 MB rmem for a 1080p main stream, peak unchanged). Also
  takes `auto`, `on`/`true`/`yes` and `off`/`false`/`no`; any other word logs a
  warning and stays auto. T23 SW-rotate streams are exempt.
- **T10/T20/T21 with the open stack: `videoN.rotation` 90/270 on sub streams**
  (OpenIMP FrameSource rotate; 16-aligned, at most 704x576, never `video0`;
  otherwise the stream starts unrotated). Not yet tested on hardware. Needs an
  OpenIMP with T1x rotation: commit `6b7f5ae` (branch `claude/t1x-rotation`,
  not yet in OpenIMP `next` or any thingino `ciao` pin). OpenIMP `6857610`,
  `0c02f45` and `636b6ac` refuse 90/270, and the `9cab219` stub (thingino
  `ciao`) reports success without rotating; timps tells the stub apart with a
  0x0 `SetChnRotate` probe at start, and in both cases the stream starts
  unrotated with a warning naming the OpenIMP to upgrade.
- **Idle-Dark: `daynight.ir_idle_off` / `daynight.ir_idle_linger_s`** (off /
  60 s, live). At night, once no stream, snapshot, recording or motion
  detection has needed a picture for the linger, only the IR illuminator goes
  off (IR-cut and ISP stay in night) and the AE keeps reading the scene
  without it. The next consumer gets the LED at once, or a direct switch to
  day when that reading is already below `day_gain` (and the hook confirms
  the LED is off); `/snapshot.jpg` and timelapse grabs after such a wake wait
  for the AE (up to 5 s). Off by default (the 850 nm glow going out shows
  that nobody watches). Needs the FrameSource keepalive (auto on OpenIMP
  T23/T41) and the firmware's `timps-irprobe` with the new `idle`/`state`
  verbs; without them it reports why in `daynight.ir_idle.reason` and does
  nothing. An AE that does not move without a consumer is detected and the
  LED handed back. The firmware hook's `idle` arms a 15 min failsafe that
  timps renews with every re-assert (8 s, 16 s, then every 10 min): if
  `timpsd` dies while the LED is off, the LED comes back on by itself (not
  when the board has switched to day meanwhile), but nothing restarts the
  daemon. Keep `ir_idle_linger_s` longer than `timelapse.interval_s`, or
  every shot lights the LED once. Host tests: `make test-dn-idle`,
  `make test-hub-hold`, dn-replay scenarios 39-54 (incl. the restart relight
  and the re-assert cadence), `scripts/test_irprobe.sh`,
  `scripts/test_webui_idle.js`.
- **WebUI (firmware): "IR light when idle" card on the Day / Night page** -
  switch, linger and a status chip (`IR off (idle)`, `not available: …` with
  the fix); shown only for a timps that reports `daynight.ir_idle`.

### Changed

- **`image.anti_flicker` now defaults to `1` (50 Hz) instead of `2` (60 Hz).
  Visible change: in a 60 Hz region (most of the Americas, South Korea,
  Taiwan, the Philippines, Saudi Arabia, western Japan) a camera that gets the
  new default shows rolling horizontal bands under LED/fluorescent light
  until you set `2`:** `POST /control {"image":{"anti_flicker":2}}` (live,
  persisted), or `image.anti_flicker = 2` in `/etc/timps.conf`. A camera gets
  `1` from a fresh flash or a factory reset (the thingino template now ships
  `1`), from an upgrade if its `/etc/timps.conf` was never saved, or from any
  config without the key. A camera whose config was saved keeps its value, so
  in a 50 Hz region an existing camera may still have `2` and should be set
  to `1`. Reason: most
  of the world is on 50 Hz, and the old default, the vendor SDK convention,
  let the AE step the exposure in 1/120 s under 100 Hz light: a T23 sc2336p
  on 50 Hz mains showed 1.15 % RMS row ripple at `2`, 0.09 % at `1`. See
  troubleshooting §3.1 for how to verify it in `/proc/jz/isp/isp-m0`.
- **The ISP latch kick no longer disables framesource 0 right away.** After a
  `running_mode` or flip change an idle chn0 still runs 500 ms, but its
  reference is now released through the normal 2 s idle debounce; when chn0
  already runs, the kick only holds it on and no longer waits 500 ms. Before,
  the end of every kick was a `DisableChn`, and at start-up the first
  timelapse shot re-enabled chn0 a few ms later - the edge pattern that hangs
  open-stack T23/T41. On every SoC chn0 still runs at least 500 ms after the
  Set; it is now disabled 2-3 s later.

### Fixed

- **FrontCrop with flips on OpenIMP T10/T20/T21/T23/T31**: `image.fcrop_x/y` are
  picture coordinates; the window is mirrored where the ISP crops before it
  flips (T21/T23/T31 both axes, T10/T20 only `image.vflip`) and re-applied on a
  live change of such a flip.
- **FrontCrop on T10/T20/T21 refused while the sub stream was idle**: the
  driver counts an idle stream's channel as unable to show the window
  (`-EOPNOTSUPP`), so a POST with no viewer on the sub stream read `rejected`
  and a snapshot never applied it. Such a window now reads
  `caps.fcrop.state` `waiting` and is applied on any framesource start
  (stream, snapshot, motion), not only when an encoder stream starts.
  Disabled streams do not count as able to show it, the dedicated JPEG
  channel does. T31 no longer retries a refused or failed window on every
  stream start (one WARN per window).
- **ROI: delta -26 produced invalid H.264** (Wyze T20: Intel VA-API refused
  it, VLC/Firefox/Edge smeared below the region; the jump back at the region
  edge is mb_qp_delta +26). Deltas are clamped to -25..25 on every SoC; a
  stored -26 is sent as -25. An **absolute ROI QP** made the same jump when it
  was more than 25 from the picture QP (T10/T20: QP 15 at a base QP of 42):
  it stays absolute only while |abs - picture QP| <= 25 for every picture QP
  (FixQP: `videoN.qp`; other modes: `min_qp`..`max_qp`), otherwise it goes out
  as the delta to `videoN.qp` (FixQP) or the middle of the QP window, clamped.
  A live change of `videoN.qp`/`min_qp`/`max_qp`/`rc_mode` re-maps the regions
  where the key is live; on T31/C100/T40/T41 `rc_mode`/`qp` are restart-only
  and count from the next restart.
- **A main stream smaller than the sensor showed only its top-left corner on
  T10/T20/T21/T30** when `sensor.width/height` were not in the config: the
  driver's `/proc/jz/sensor` size is filled only once the sensor runs, so the
  start-up read found nothing and video0's size stood in for the sensor
  (FrameSource without scaler, FrontCrop windows in the wrong frame). The HAL
  now reads the size again after `IMP_ISP_EnableSensor`, before any channel
  exists; a still-empty value logs a WARN naming `sensor.width/height`.
- **FrontCrop on T10/T20/T21: a stored window failed at start** (the start
  apply runs before any downscaled stream exists and the driver refused it)
  and **re-saving the same window did nothing**. The window is applied again
  whenever a stream starts while it is not `on`, and a POST of an unchanged
  `image.fcrop_*` value re-applies (without re-persisting) while the state is
  `rejected`/`failed`. Refusals there (-1/`-EOPNOTSUPP`) now read `rejected`;
  the WARN carries errno. At start with `fcrop_enable=0` T10/T20/T21 send the
  full window once, because older drivers kept the last window across timps
  restarts (picture zoomed, WebUI off). T10 refuses windows below 640x360 and
  timps no longer sends them; on T31/T23 a window below the
  `fcrop_upscale_pct` minimum for the largest stream is refused before the SDK
  call (an older T31 driver hung on one).

- **Day/night: the plateau rule now sees the analog cap the AE really stops
  at.** open-tx-isp's `isp-m0` publishes the sensor maximum (`MAX SENSOR
  analog gain : 158` on jxf22) while the AE stops at 128, which `isp_info`
  on the same camera publishes. Device-confirmed on one Wyze Pan v1
  (T20/jxf22, open-tx-isp 3cf9bdac, timps ed60eae): with `boot_probe = 0`
  and a persisted day it stayed in day in the dark, index 3587 constant.
  timps now also reads that line from `isp_info` beside a configured
  `isp-m0` (cached, re-read every ~5 min) and uses the lower of the two for
  the plateau rule and the AE reserve. Scenarios 64 (switches once to night
  after `day_confirm_s`) and 65 (`isp_info` 160: unchanged); not yet run on
  the camera.
- **Day/night: a silent probe no longer calls a cellar lit by other IR
  cameras "day".** r < 2 only says the camera's own illuminator is not what
  lights the night pipeline; another camera's IR does that too, and the
  IR-cut filter removes it. Two cameras, one night each (2026-10-07, soak
  v1.9.33-50-ga006fca): a Wyze Pan v1 (T20/jxf22, OpenIMP) came up in day,
  measured night at boot (day pipeline 3587), then path C fired 20 s later
  against its own day-pipeline level 3489, the probe read lit 401 / dark 483
  (r=1.20) and it stayed in day all night; a SecuPlug SP1 (T10L/jxh42,
  OpenIMP) switched to day on r=1.36 and back to night on `exposure 4179 >
  4096` a minute later. Now a night proven by a measurement stays night while
  the lit level is not below 90 % of the night reference (debug line `… is no
  brighter than the proven night reference …`), and a boot that came up in
  day anchors the reference from the night pipeline after 30 s. A real lamp
  and a dawn still switch to day (scenarios 62, 63). Not yet run on the two
  cameras. `src/dn_proven.h`, `make test-dn-proven`, scenarios 60-63;
  scenarios 21, 22 and 30 now reach their flap/railed paths behind a real
  brightening (their static shape no longer tries day), 59 accepts the gate
  line where its thin veto margin misses under host load.
  Also found: the plateau rule below never fired on that Pan. With the open
  stack its `isp-m0` publishes `MAX SENSOR analog gain : 158` (open-tx-isp's
  compact T20 AE prints the sensor maximum) while the AE stops at 128, so the
  cap is not provably below `night_gain` (derived from the driver source and
  the probe line's `lit_hr=124`). Workaround there: `daynight.night_gain`
  3000 (fixed by the `isp_info` read above).
- **Day/night: a camera whose index cannot reach `night_gain` no longer stays
  in day all night.** The index is gain × integration-time ratio, so an AE
  that stops at its analog cap with the digital gain unused tops out at
  256·2^(cap/32). Measured on one Wyze Pan v1 (T20/jxf22, OpenIMP), one night:
  cap 128 = 4096 = the default `night_gain`, IT 87.6 %, index 3587 all night,
  day mode in a pitch-dark cellar. Where the published cap is `<= night_gain`,
  the analog gain at >= 98 % of it with the digital gain at 0 and the index
  within 95 % of its plateau at the cap, held `day_confirm_s`, now switches to
  night, with one WARN per session naming the numbers. Inert where the cap is
  above `night_gain` or not published; night->day and boot unchanged. Not yet
  tested on the camera. `src/dn_reach.h`, `make test-dn-reach`, scenarios
  55-59 (the harness serves a T20 `isp_info` dump and a GetExpr fixture).
- **An OpenIMP-built `timpsd` no longer crashes at start on a vendor libimp**
  (T10/T20/T21): `SetDPC_Strength` and, on T20, `SetDefog_Strength`/
  `SetDRC_Strength` are weak imports; the key logs once and drops out of
  `caps.image`. `scripts/check-weak-imports.sh` checks a binary against a
  libimp, and that the binary has `BIND_NOW` and every weak IMP import an
  `st_value` of 0 (a MIPS lazy stub would make the NULL check always true).
  The mix itself is now refused at start with exit 78 (see Added).
- **T23/T41 with the open stack: no FrameSource disable/enable at runtime.**
  A FrameSource stopped and restarted while another channel streams can hang
  these SoCs (T41: 3 of 3 attempts within ~200 ms; a T23 hung in a wake
  sequence), and an idle camera produced such pairs for every timelapse shot
  (1440 a day at 60 s), snapshot and day/night kick. `general.fs_keepalive`
  defaults to on there; the JPEG cold-start recovery and the JPEG miss
  watchdog then restart only the encoder (the miss watchdog used to log a
  FrameSource cycle it did not do). Left: one enable per channel at start,
  one disable at stop, the video watchdog's recovery cycle.
  `general.fs_keepalive = 0` restores the old behaviour. Rationale and open
  measurements: `dev_notes/FS_KEEPALIVE_2026-10.md`.
- **T41 with the open stack: day/night knows the AE reserve.** It is read from
  `GetAeExprInfo` (capped gain ceiling); before, it was unknown and every
  `r ~ 1` silent probe escalated to the audible probe. The struct layout the
  read depends on (232 bytes, open-tx-isp's packer) is checked at compile time.
- **Day/night: a tick without a level no longer counts as a brightening.**
  After a probe or reset (`s < 0`) path C could arm the `brightening` trigger
  against the reference while readings were missing; it now needs a real level
  (`src/daynight.c` path C).
- **No upscaling by default.** With `video0.width`/`height` unset, a smaller
  known sensor size (e.g. 1280x720) is now the stream size instead of 1920x1080.
  Visible after the update on cameras with a 720p or 4:3 sensor and no explicit
  size: clients configured for a fixed resolution (Frigate, Home Assistant)
  get the sensor size; set `video0.width`/`height` to keep 1920x1080.
- **`image.wb_rgain` / `image.wb_bgain` clamp to the SoC's register width.**
  T10/T20/T30: 0..255, the kernel register is 8 bit (Q7, 128 = 1.0), so 300
  used to wrap to 44 and tint the picture. T21/T23/T31: 0..4095, the 14-bit
  register (Q8, 256 = 1.0) saturates there, so the echo now matches what is
  applied. Other SoCs keep 0..65535.
- **Firmware `timps-irprobe` darkens every illuminator the board's `daynight`
  script drives** (ir850, ir940, white per `thingino.json`
  `daynight.controls.*`), not just the first IR type: on dual-LED or
  white-light boards the silent probe read lit and judged day. One stamp
  `/run/timps-irprobe` replaces `/run/timps-irprobe.<type>`; the `ir` alias is
  no longer tried (it only resolved to the ir850/ir940 pins anyway). Host test:
  `scripts/test_irprobe.sh`.

## [1.9.33] - 2026-10-05

### Added

- **T41 with the open stack: `image.ae_compensation` and `image.sinter_strength`.**
  OpenIMP serves them through `SetAeScenceAttr` (AE luma target, 0..255, 128 =
  untouched) and `SetModule_Ratio` entry 0 (spatial denoise, 128 = the vendor
  picture); measured on a T41/GC5603: mean luma 8 / 57 / 98 at 40 / 128 / 230,
  Laplacian noise 488 / 351 / 216 at sinter 0 / 128 / 255. `temper_strength`
  stays unsupported (the temper entry changes nothing on this stack). Only built
  with `USE_OPENIMP`; vendor-libimp builds are unchanged.

### Changed

- **Media CORS only where access is controlled.** With `http.user` and
  `rtsp.user` both empty, `/stream.mp4`, `/snapshot.jpg` and the MJPEG stream
  no longer send `Access-Control-Allow-Origin: *`, and their preflight no
  longer grants Private Network Access, unless the request carries a valid
  `?token=` (or comes from loopback): any web page could read the video before.
  On such an open camera, `http.token_file = ""` or a `USE_CONTROL=0` build
  (no token at all) therefore breaks the thingino WebUI's cross-origin
  `fetch()` MSE/RT preview.
- **Integer config keys are decimal; hex needs `0x`.** `08` was read as 0 and
  `010` as 8 (octal). Hex-typed keys (colours) are unchanged.
  `video<N>.imp_chn` and `jpeg.imp_chn` are clamped to 0..7, `motion.hold_ms`
  to 0..60000 and `motion.skip_frames` to 1..100.
- **The "detection idle" warning no longer claims the ISP dump is unreadable.**
  It fired whenever no gain could be parsed - also for a perfectly readable dump
  in a format an older build did not know (the T41 open stack). It now says no
  exposure reading came from the file.
- **The recovery reboot releases the optional open-ISP boot guard first.** `reboot(2)` skips init's stop scripts, so an image with thingino's
  `S10isp-guard` (a crash-loop guard) would have counted timps' own one-shot
  recovery reboot as a failed boot and kept the streamer off after it. Both
  reboot paths (startup give-up and abandoned teardown) now run
  `/etc/init.d/S10isp-guard stop` if it exists (bounded to ~3 s); images
  without the guard are unaffected.

### Fixed

- **`USE_CONTROL=0` builds compile again.** `clients.h` was only included under
  `USE_CONTROL` but `httpd.c` uses it unconditionally (broken since 1.9.27).
- **The recovery reboot after a watchdog give-up no longer races the shutdown
  alarm.** The 4 s alarm was still armed while the reboot path ran (marker,
  syncs, boot-guard release) and could `_exit(0)` after the one-shot marker was
  written but before the reboot. The path now disarms it, a hard exit after a
  watchdog give-up takes the one-shot reboot instead of exiting.
- **The JPEG cold-start recycle and the miss watchdogs start clean.** Their
  counters carried over from an aborted start, which switched the cold-start
  recycle off and counted recoveries without real misses; the video watchdog
  now recycles the framesource with `fs_recycle()` (the unuse/use pair was a
  no-op under the motion pin or a piggyback JPEG), and both watchdogs wait at
  least 4 s since the first miss, so a short `general.imp_polling_timeout` does
  not turn a slow cold start into a recovery cycle.
- **Day/night: an undecided silent probe no longer loops.** When the silent
  probe escalated to the audible one and `daynight.probe_min_gap_s` held that
  back, the illuminator was switched off again every few seconds until the
  gap was over, and the audible probe then re-anchored the old night reference,
  so a dim room light cost an audible day/night pair every `probe_min_gap_s`
  all night. The silent probe now waits for the gap, and the audible probe
  starts from the lit level.
- **Day/night: a silent boot confirmation of night sets `image.running_mode` to
  1** (config and file, like a POST to `/control`); it re-asserted the
  persisted value instead.
- **Day/night: the illuminator is handed back more reliably after a silent
  probe:** one retry when switching it on fails, an "on" after a failed "off",
  and a probe that can no longer be judged (no exposure reading, external mode
  change) switches it back on.
- **Day/night: an ISP readback that stays stuck no longer restarts the switch
  cycle.** After the one forced transition gave up, the standing mismatch was
  adopted as an external change 20 s later and everything began again - a
  night/day/night drive every ~100 s. It is now adopted only after the ISP
  agrees with the decided mode again.
- **Day/night: smaller fixes.** A probe requested with
  `{"daynight":{"probe":1}}` while day, manual or schedule mode is active no
  longer fires at the next night; a sample without the integration time no
  longer switches the exposure index to bare gain for one tick (which could fake
  a night verdict in a silent probe); after a shutdown request no new
  `switch_cmd` runs and the illuminator hand-back is bounded to ~1.5 s, so the
  detection thread stays inside the 4 s shutdown budget.
- **OSD: the region lock is no longer compiled out in `USE_CONTROL=0` builds**,
  where the activation-edge redraw raced the OSD updater thread; and a font
  glyph shorter than its 10-byte header no longer reads past the font buffer.
- **`POST /control` reports a failed config write.** A failed `mkstemp`/`fsync`/
  `rename` answered 200 with `not_persisted:0`, and re-posting the same value
  was "unchanged", so it was never saved. Such keys now count in
  `not_persisted` and every later POST retries them.
- **`POST /control` reads each section only at its own level.** A nested key
  of the same name (`{"record":{"audio":1},"audio":{...}}`) used to shadow the
  whole `audio` section.
- **`POST /control` no longer applies a partial body.** A body shorter than
  `Content-Length` (peer close, deadline) answers `400 body_truncated`; unbalanced
  braces, an unterminated string or trailing data answer `400 not_json`. Methods
  other than GET/HEAD/POST answer 405, and a reply with every list full is no
  longer cut (500 instead of truncated JSON).
- **`last_errors` in `GET /control` stays valid UTF-8** (non-ASCII bytes of a
  stored log message become `?`).
- **A legacy `osdN.*` line no longer reverts a per-stream `osdS.N.*` write after
  a reboot** (or the other way round): the config writer replaces or splits the
  other form's line instead of leaving both.
- **One host can no longer hold every HTTP/RTSP slot with idle connections.**
  Once half the slots are taken, a peer may keep at most 4 (HTTP) / 3 (RTSP)
  unauthenticated connections older than 1 s (a parallel burst from one NVR or
  browser authenticates long before that); with every slot taken the oldest
  such connection (unauthenticated, older than 1 s) is closed so a retry gets
  in; an RTSP connection that has not authenticated within 15 s is closed (was
  60 s until PLAY; a player that prompts the user for a password now has 15 s
  from connect), the HTTP first-byte wait is 3 s, the TLS handshake limit 10 s (was 30 s) with at most two handshakes
  computing at once, and the rejection warnings are rate-limited.
- **Failed logins are slowed down:** each rejected Basic/Digest attempt (HTTP and
  RTSP) waits 500 ms before its `401`.
- **Dead HTTP clients are dropped in about a minute**, not after the ~15 min of
  TCP retransmits (keepalive plus `TCP_USER_TIMEOUT`), and an open `/events`
  stream no longer delays shutdown into the "connection thread(s) still live"
  leak.
- **RTSP over UDP survives transient send errors** (`ENOBUFS`, `EAGAIN`,
  unreachable route): the datagram is dropped instead of ending the session,
  and counted in the new `drops` field of `GET /control?clients=1`.
- **Request parsing:** HTTP request lines are parsed by hand (a leading space
  or an 8+ character method no longer slips past the 414 check or into the
  path), RTSP `Transport:` and the request URL are read from their own line
  only, Digest `uri=` takes up to 511 characters, and `HEAD /` no longer wakes
  the encoder.
- **WebRTC: ICE consent is bound to the peer.** Only STUN checks from the
  session's bound address refresh its idle timer; a remote `ice-ufrag` longer
  than 63 characters answers 400 instead of being cut (it then never matched),
  and SRTP/ICE key material is wiped with stores the compiler cannot drop.
- **Recording and timelapse:** a failing segment `open` logs once a minute (or
  on a new errno) instead of on every packet; the timelapse prune stops at
  once on shutdown and removes `*.jpg.tmp` older than 60 s that a power cut
  left in this camera's own subtree; a hostname that
  is not one safe path component falls back to `camera`; on shutdown the
  recording is finalised first, before SRT and timelapse.
- **Ingenic HAL robustness:** a `GetStream` failure after a successful poll no
  longer spins a core and floods the log (throttled, 10 ms back-off) and counts
  as a miss for the video watchdog, so a persistent one triggers recovery; the video
  idle debounce no longer copies every frame for nobody; the JPEG thread's frame
  pacing sleep wakes for shutdown; the audio watchdog starts a fresh streak after
  an idle spell (a stale one could disable audio on the first miss); a failed
  8 kHz AI re-init disables the AI device again; `fs_unuse()` skips the
  `DisableChn` of a framesource whose enable had failed; and on T23 with SW
  rotation a JPEG-only client (MJPEG/snapshot) now wakes the rotate thread.
- **Makefile feature implications hold on the command line too.**
  `USE_SW_ROTATE` -> `USE_ROTATE`, `USE_WEBRTC` -> `USE_TLS`+`USE_CONTROL`,
  `USE_BC_WS`, `USE_BC_AAC` and `USE_PLAY_OPUS` were plain assignments, which
  make ignores for a variable given on the command line - the way thingino
  passes every `USE_*`.

## [1.9.32] - 2026-10-04

### Fixed

- **First `/snapshot.jpg` after idle sometimes answered 503 on the open-stack
  T23.** A freshly started JPEG channel occasionally stays empty until its
  framesource is cycled; the miss-based watchdog needed ~5 s, the grab gave up
  after 3.0 s. A JPEG channel without a frame 2 s after start is now recycled
  (Disable+Enable of its framesource, also while the piggyback video wake holds
  a second reference), and a snapshot that had to wake the video pipeline waits
  `HUB_JPEG_COLD_EXTRA_MS` (1500 ms) longer.

## [1.9.31] - 2026-10-04

### Changed

- **Keys the SoC/driver cannot apply are no longer persisted.** `POST
  /control` names them in `"unsupported"` (with `"unsupported_reason"`) and
  neither applies nor writes them; a body carrying only such keys answers
  **422** `not_supported_on_soc` with `"ok":false`. Before, they were stored
  and echoed without effect. This includes the audio keys of builds without
  the hardware path: `audio.alc_gain` without `AUDIO_HAS_ALC_GAIN` (CAP_ALC)
  and `audio.spk_volume`/`spk_gain`/`aec` without `USE_PLAY`/`USE_BACKCHANNEL`
  (CAP_SPK) are now `F_NOHW`. Values already in the config file are still
  read and skipped at start.
  `image.colorfx` and `image.scene` are unsupported on every build without
  `USE_OPENIMP` (the 1.9.30 note that they are stored there no longer holds).
  On T40/T41 the image keys without a hook (AE compensation, gain limits,
  WDR/defog/DRC, noise reduction, DPC, highlight, backlight) now answer
  `unsupported` instead of `ok:true` or a silent clamp.

### Fixed

- **Day/night reads the open-tx-isp T41 ISP dump.** That driver prints its own
  spelling (`AeIntegrationTime :`, `AeMaxIntegrationTime :`, `TotalGainDb :` =
  log2 of the total gain in Q16, lower-case `ISP Runing Mode : day`), none of
  which the detection thread knew: it logged "no usable exposure reading" for
  minutes after every start on a camera whose `isp-m0` was readable. The
  total gain comes out as the usual [24.8] value (256 = 1x) and the exposure
  index as before; the AE reserve stays unknown there because the dump has no
  gain ceilings.

### Added

- **OpenIMP motion v2 detail in the `motion` status (`/control` and `/events`).**
  With a `USE_OPENIMP` build on a libimp that exports
  `OpenIMP_IVS_MoveGetResultEx` (OpenIMP `next` from 636b6ac; weak symbol, a
  vendor libimp leaves it NULL), the motion object gains `v2`, `suppress`
  (hold-off reasons: day/night, gain jump, brightness jump) and `objects`
  (id, bounding box in pixels of the monitored stream, strength 0..1000, age).
  A `/events` snapshot is queued when the set of objects or the hold-off
  changes, not for every moving box. Hold-off start and end are logged once
  (`motion v2: ...`). The detection itself needs no timps change: OpenIMP's
  v2 analysis already drives `IMP_IVS_MoveOutput`. Vendor builds are unchanged
  apart from two JSON keys that are absent there.

## [1.9.30] - 2026-10-04

### Changed

- **Motion detection runs on the sub stream by default** (`motion.monitor_stream`
  `0` -> `1`). IVS compares frames on the CPU on every SoC timps supports, so
  its cost follows the pixel count: on a Wyze (T20) timps took ~8 % CPU with
  motion on against ~0.4 % off while feeding IVS the 1920x1080 main stream, and
  the 640x360 sub stream has about a ninth of those pixels. The cell grid is
  relative to the monitored frame, so zones and privacy masks need no
  rescaling, and stream `0` is still used when `video1` is not enabled. A
  camera with an explicit `motion.monitor_stream` line keeps it; set `0` to
  keep detecting on the main stream (finer detail for small, distant objects).

- **Day/night adopts a mode change made from outside.** When the ISP has been
  rendering a different mode than the one timps decided for 20 s (a `color
  on/off`, a `/control` POST of `image.running_mode`), outside any switch
  readback window, timps now takes it as its current mode and lets the
  measurement judge it, as after a boot: a night adopted in daylight is undone
  by the next heartbeat probe, a day adopted in the dark by the exposure
  rule. Nothing is switched or re-asserted. Before, the mismatch was only
  warned about and `isp_desync` stayed `1` until a probe was requested. In
  `daynight.mode = schedule` the calendar still decides and the old warning
  remains. Corpus scenario `28-standing-desync-reported` became
  `28-standing-desync-adopted`.

- **T23: the access-unit buffer is 2 MiB + 64 KiB** (`MS_AU_BUF_MAX`, T23
  build only; every other SoC keeps 1 MiB). A 1080p T23 IDR can exceed 1 MiB,
  and an IDR dropped by timps - an access unit the encoder had delivered as
  valid - left a client without a keyframe until the next GOP (seen as a
  failed mp4 pull after a cold start at night, first IDR 1.09 MB). The buffer
  is allocated on demand and one big buffer is recycled per source, so the
  cost is about 1 MB after the first large IDR. `encoder.<n>.au_drops` still
  counts what is dropped above the new limit.

- **`USE_OPENIMP=1` build switch for the open libimp.** Compile-time only (no
  runtime query): `make USE_OPENIMP=1` defines `-DUSE_OPENIMP`, and thingino's
  `timps.mk` sets it when the OpenIMP package is selected. Under it
  `isp_caps.h` advertises what the open stack implements beyond the vendor SDK
  (device-tested only): `image.dpc_strength` on T10/T20/T21, and
  `image.defog_strength` and `image.drc_strength` on T20, and the new keys
  `image.colorfx` (none, B/W, sepia on T20, negative, vivid) and `image.scene`
  (SDK scene presets) on T10/T20/T21/T23/T31; the WebUI image page gets an
  Effects card and a dead-pixel slider, both shown only where `caps.image`
  lists the key. The two new keys are also read and persisted on vendor
  builds (and appear in `GET /control`, value 0) but not applied there. The vendor headers
  of those SoCs lack the setters, so the OpenIMP prototypes are declared
  under the switch. Without it every object is byte-identical to before
  (checked for T20/T21/T31); with it the text grows by ~110 bytes on T20, ~50
  on T21, ~65 on T10 and is unchanged on T31. The pinned openimp and
  open-tx-isp (Lu-Fi forks) must contain the controls; thingino's pins were
  moved accordingly.

- **WebRTC media queue depth doubles, 16 -> 32.** It was sized for video-only;
  G.711 audio was later put in the same queue without re-sizing it, halving
  the time a burst has to drain into (~640 ms -> ~320 ms at a typical GOP
  cadence), and real overflow events were measured on the fleet. This
  restores the original time budget; it is still the shallowest media queue
  on purpose (RTSP/fMP4: 64, SRT/record: 128).

- **A runtime watchdog give-up takes the one-shot recovery reboot.** A
  video/encode watchdog that exhausted its recovery budget already exited
  cleanly, but nothing restarted the camera afterwards (`S95timps` does not
  respawn), so the exit was permanent until someone noticed. It now shares
  the start-up give-up's one-shot reboot and its marker
  (`/etc/timps-startup-reboot.flag`); either kind of incident spends the one
  reboot, and a later successful start clears it again.

- **`--help` prints usage and unknown arguments exit before start-up.** An
  unrecognized option used to be ignored and the daemon started on the live
  camera; it now exits with status 2.

### Fixed

- **Hooks started by timps no longer inherit libimp's device fds.** The vendor
  and the open libimp keep `/dev/isp-m0` and the frame channels open without
  `O_CLOEXEC`, and the day/night switch command and the motion hook inherited
  them. A background child of such a script (`timps-irprobe`'s 60 s watchdog
  sleeper) then kept the kernel module busy after timps had stopped
  (`rmmod tx_isp_*: busy`). Both spawn sites now close every fd above stderr
  in the child (`dn_spawn` in `daynight.c`, `posix_spawn` file actions in
  `imp_motion.c`).

- **The OSD clock is current in the first frame after an idle period.** The
  text updater sleeps while nobody watches, so the first `/snapshot.jpg` (or
  the first frames of a new stream) showed the time and uptime of the last
  moment anything had been active - minutes to hours old on a camera nobody
  streams from. A source going idle -> active now redraws all text regions once
  before its pipeline delivers frames (`imp_osd_refresh_now()`); while
  streaming nothing changes, and an idle camera still spends no CPU on it.

- **`image.core_wb_mode` accepts the SDK's white-balance presets again** (0..9,
  0..8 on T10/T20/T30). The 2026-08 range audit clamped it to 0..1 as if it
  were auto/manual only, so every preset the WebUI offers (daylight, cloudy,
  incandescent, fluorescent, twilight, shade, warm fluorescent, custom) came
  back as `1` with "outside the allowed range - the streamer applied 1" and
  was persisted as manual. It is the SDK's `isp_core_wb_mode`, passed straight
  to `IMP_ISP_Tuning_SetWB`.
- **Rotated 90/270 streams under OpenIMP no longer clamp OSD and privacy masks
  into the top `width` px.** The clamp mirrors the vendor libimp's range check
  against the pre-rotation picHeight; OpenIMP draws after rotation against the
  rotated frame, so there it pushed a bottom timestamp mid-frame and left the
  lower part of the frame without OSD or privacy mask, and logged a warning
  about a limit that does not exist. OpenIMP is detected through the
  `OpenIMP_P0_GetState` symbol it exports; the vendor libimp is unchanged.
- **`image.ae_it_max_us` can be raised and removed live.** Once a cap was in
  force, `GetExpr` reported it as the sensor mode's maximum, so a higher value
  read as "above the sensor mode's own maximum - nothing to cap" and `0` wrote
  nothing: on cam-01 (T31X/sc4336p) a 10000 µs cap stayed at 454 lines until
  a restart. The HAL now remembers the mode's own, uncapped maximum (read while
  no cap of ours is in force; re-read after an ISP init and after a day/night
  `running_mode` switch) and compares against that. `0`, or a value at or above
  it, writes the uncapped maximum back — `SetAe_IT_MAX(uncapped)` on
  T23/T31/C100; on T10/T20/T21/T30 `SetIntegrationTime(MODE_RANGE)` at the
  uncapped maximum (`MODE_AUTO` only clears the manual flag in libimp 3.12.0
  and would leave the bound). The removal is driven and verified from the frame
  path like the cap itself. `0` on a camera that never wrote a cap still
  touches nothing. Set/raise/lower/remove each log one `INFO` line with lines
  and µs. The boot-time write from `isp_init()` is gone: it ran before
  `sensor.fps` was applied (wrong reference) and into a pipeline that was not
  delivering (ignored anyway); the supervisor makes the first write.
- **`image.ae_it_max_us` works on T10/T20/T21/T30.** It never did on a Wyze
  Cam v2 (T20X/jxf23, stock libimp 3.12.0): `GetExpr` comes back all zero
  there, so every set logged "GetExpr gave no line/max reference … cap not
  applied". The older SDK's reference is now the Apical AE's own limit from
  `GetIntegrationTime` (`max_integration_time`, re-seeded from the sensor on
  every fps change), and when `GetExpr` has no line time it is derived from
  `GetSensorFPS` as 1 s / (fps × that maximum). If no source gives one, the
  warning is logged once per start instead of on every set, and `-v` dumps
  the raw `GetExpr` / `GetIntegrationTime` / `GetSensorFPS` readings. The
  readback that verifies a cap also comes from `GetIntegrationTime` there:
  `GetExpr`'s maximum is the sensor attribute, never moved by a cap, and
  judging by it made the supervisor re-write every few seconds. A readback
  that ignores 3 writes in a row now stops the verification for good (one
  warning) instead of looping.
- **`-v` works.** It raised the level to DEBUG, and `config_load()` lowered it
  straight back to `general.loglevel`, so `-v` only ever covered the config
  parse. The command line now wins.
- **Classic-SoC `jpeg.quality` tables are written in zigzag order** (T20/T21/
  T23/T30). The classic libimp copies the table verbatim into the JPEG DQT
  segment, which T.81 defines in zigzag order; timps handed it natural order,
  so the quantization steps landed on the wrong coefficients.
- **A lone JPEG cold-start poll miss no longer warns.** The first miss of an
  idle JPEG channel is its normal cold start; the throttled warning now fires
  from the second consecutive miss.

## [1.9.29] - 2026-10-01

### Changed

- **Software AAC (`USE_FAAC`) builds against either libfaac ABI.** The
  thingino project plans to move its `faac` package from `knik0/faac`
  (SONAME 1) to `FreewareAdvancedAudio/faac` (SONAME 2), which adds a
  `caller_size` argument to `faac_params_init()`. `src/hal/hal_ingenic.c`
  now picks the right call via `#if FAAC_VERSION_MAJOR >= 2`, resolved
  against whichever `faac.h` the build picks up - no Kconfig switch of our
  own. Every other field, enum constant and function signature the encoder
  uses is unchanged between the two SONAMEs. No user-visible behavior
  change on today's pinned library; verified by cross-building against
  both headers and, on a test camera, by actually linking and running
  against the new SONAME 2 library.

## [1.9.28] - 2026-09-28

A security and reliability hardening pass over the whole daemon (two audit
rounds: bugs, reliability, performance, security).

### Changed

- **`osd.vars_file` is gone; the `{placeholder}` file is fixed at
  `/tmp/timps_osd.vars`.** The key was POST-able, so any `/control` caller
  could point it at `/etc/timps.conf` and render its passwords and tokens into
  the video through a `{placeholder}`. It is no longer a config key at all,
  not even file-only, and `GET /control`'s `osd` object no longer carries it.
  An old `osd.vars_file` line logs `unknown key osd.vars_file` and is dropped
  on the next rewrite; scripts that wrote to the default path need no change.
- **`record.dir` / `timelapse.dir` on the root filesystem are refused.** Both
  are POST-able and took any absolute path, and an SD mount point with no card
  in it silently recorded into flash. A dir (or its nearest existing parent) on
  the rootfs device now logs one `[ERR] record.dir … is on the root filesystem
  (card not mounted?)` (same for `timelapse.dir`) and nothing is written until
  the card is back; the recorder also shows it in `record.last_error`. `/tmp`
  stays allowed.
- **Tighter ranges:** `timelapse.keep_days` is clamped to 0..3650, OSD item
  `x`/`y` and privacy `x`/`y` to -8192..8192, privacy `w`/`h` to 0..8192. All
  were unbounded; the OSD/privacy ones could overflow the edge math (see
  Fixed).
- **Channel wiring is validated at load.** `videoN.imp_chn` must equal `N`
  (it doubles as the hub slot) and is reset to `N` with an `[ERR]` line;
  a `jpeg.imp_chn` or `videoN.jpeg_chn` that collides with another encoder
  channel is moved to the lowest free one (or the JPEG encoder disabled if
  none is free). Before, a wrong `imp_chn` fed another stream's or the audio
  slot, and a collision failed `start()` into its retry/reboot path.
- **Cross-origin POSTs authenticated by Basic/Digest get `403 bad origin`.**
  Browsers re-send cached HTTP credentials on a cross-site form post, so any
  web page could drive `/control` on a camera the viewer had logged into. A
  POST whose `Origin` host differs from the `Host` header's host is refused
  (log: `refused cross-origin POST …`); token and loopback requests, and
  clients that send no `Origin` (curl, scripts), are unaffected. Same rule
  `/talk` already applied.
- **RTSP closes a connection after 5 rejected logins, and one that has not
  reached `PLAY` within 60 s.** One connection allowed unlimited password
  guesses, and since `OPTIONS` needs no auth, eight idle connections sending
  one every <30 s locked RTSP out for everyone.
- **Keyframe requests from starting clients are rate-limited per stream.**
  `hub_request_idr()` was unthrottled, so a reconnect loop or a flood of
  `DESCRIBE`/page loads forced an IDR on nearly every frame (unauthenticated
  on an open camera). A start request within 500 ms of the last forced IDR is
  now coalesced like a recovery request, and `DESCRIBE` and the player page
  ask only when the hub has no parameter sets yet. That cold-stream request
  (also made by the WebRTC offer and a fresh fMP4 `GET`) only captures
  SPS/PPS, so it has its own 500 ms clock and does not arm the start gate:
  charged to the gate, it made the client's own start IDR moments later wait
  out the whole interval. First frame on a cold stream, measured on a camera:
  64 ms for a bare `PLAY`, 137 ms for `DESCRIBE` then `PLAY`.
- **`{"record":{"clip":…}}` no longer blocks every other `POST /control`.**
  The capture held the apply lock for up to `seconds + 5` s. It now runs after
  the lock is released (the POST still returns once the clip is written, which
  send2 relies on); a clip requested while another is still being written is
  refused and counted in `rejected` instead of queueing.
- **Shutdown: one 4 s deadline instead of 3 s re-armed to up to 6 s.** The
  re-arm before the HAL teardown pushed the worst case past `S95timps`' 5 s
  `wait_stop`, which then `SIGKILL`ed mid-teardown anyway. Shutdown also stops
  accepting POSTs (`503`) and waits up to 1 s for one still writing the
  config, which process exit used to cut mid-write, losing the change and
  leaving a stray temp file.
- **Config rewrites keep the file's mode.** Every POST forced `0644` on
  `/etc/timps.conf`, undoing a hand-applied `chmod 600` on a file of
  passwords and tokens; a newly created file is `0600`. A line with an
  embedded NUL byte is now dropped with a warning instead of silently
  truncated, and config warnings name only the key, never a prefix of a
  possibly secret value.
- **SRT timestamps are session-relative, with PCR 300 ms behind PTS.** The
  33-bit MPEG-TS clock wrapped after ~26.5 h of camera uptime mid-session; it
  now wraps after 26.5 h of one session and sets the discontinuity flag when
  it does. PCR equal to PTS signalled zero decode delay, which strict hardware
  demuxers treat as an underflow.
- **SRT warns when the listener has no passphrase but RTSP/HTTP credentials
  are set:** `SRT listener on port N has NO access control …`. `srt.streamid`
  is plaintext, so such a listener serves video to anyone regardless of the
  credentials the other protocols demand.
- **T23 software-rotated OSD: `font_size` is absolute pixels,** as on every
  other path. It used to be scaled by stream height / 1080 (minimum 12), so
  text on a rotated sub-1080 stream now renders at the configured size and
  may need a smaller value.
- **HTTP answers early failures with a status:** `503` for fMP4/MJPEG queue
  OOM and for "no video params" (was a bare close, which kept the WebUI's
  ≥500 retry from ever firing), `400` for an unparsable request line, `414`
  for a request target over 255 characters (was silently truncated, so e.g. a
  Digest `uri=` for a long URL could never match).
- **Digest nonces: 64 slots, at most 4 per peer.** Every 401 minted a nonce
  into a 32-slot ring, so a modest flood of credential-less requests evicted a
  legitimate client's challenge before it could answer; a flooding peer now
  recycles its own.
- **`record.free_mb` / `timelapse.free_mb` in `GET /control` are refreshed
  every 10 s by the recorder/timelapse threads** instead of a `statvfs` on
  every status poll: a wedged SD card or hard-mounted NFS dir blocked every
  `GET /control`. The value can be up to 10 s old.
- **RTSPS video goes out in 16 KB TLS writes instead of one TLS record per
  RTP packet.** A 200 KB IDR was ~170 records, each with its own header, MAC
  and `send()`. mbedTLS has no scatter/gather write, so the packets are copied
  into a 16 KB stage and flushed when it fills and at the end of each access
  unit, trading the memcpy for far fewer records and syscalls. ffmpeg pulling
  RTSPS from the host sim: 1460 -> 514 send syscalls for the same 6 s. On a
  camera, streaming to one RTSPS client cost 13.6% CPU against 7.4% over
  plain RTSP (software AES-GCM). Audio and RTCP still go per packet, and an
  RTCP packet flushes the staged video first so it cannot overtake it.
- **The JPEG encoder no longer assembles frames nobody receives.** During the
  ~2 s idle-stop debounce after the last MJPEG/snapshot consumer leaves, every
  frame was still copied into a pool buffer and published to no one; it is
  now released straight after `GetStream`.
- **The video thread returns the encoder's stream buffer before the hub
  fan-out** rather than after it, as the JPEG thread already did; nothing
  past that point reads it. No measurable change across two QA runs on a
  camera.

### Fixed

- **Timelapse: a large `timelapse.keep_days` deleted the whole archive.** On
  32-bit `time_t` the cutoff `now - days*86400` overflowed into the future
  (e.g. `99999` meant as "keep forever"), so every shot looked expired. The
  cutoff is computed in 64 bits and pruning is skipped when nothing can be
  that old.
- **Pruning deleted the footage from right after a power cut first.** Without
  an RTC, files written before NTP sync carry a ~1970 mtime: the recorder's
  free-space prune took them as the oldest, and the timelapse age prune
  deleted such shots on its first pass. Pre-2025 mtimes now sort as newest and
  are never age-pruned.
- **Motion pre-roll came out anywhere from `pre_roll_s` down to ~0.** The
  time trim dropped the keyframe the pre-roll window starts at; the ring now
  keeps the newest keyframe at or before the cutoff, and a start with no
  buffered keyframe requests an IDR instead of losing up to a GOP of the
  event. While segment opens kept failing (card missing or read-only) the ring
  was frozen, and a later successful open spliced minutes-old pre-roll onto
  live frames; it now keeps rolling.
- **Hook scripts inherited write fds to open SD files,** so unmounting the
  card failed with `EBUSY` until the hook exited. Recording segments, clips,
  timelapse shots and snapshots are opened `O_CLOEXEC`.
- **Recording filled the page cache with footage nobody reads back.** On a
  42-78 MB board that crowds out everything else cached. Each 5 s sync tick
  now drops the range already handed to writeback on the tick before
  (`POSIX_FADV_DONTNEED`), and a closed segment is dropped whole after its
  `fsync`. 12 min of continuous recording on a camera (~80 MB written):
  `Cached` stayed at ~13 MB and timpsd's RSS at 4.4-5.0 MB; segments decode
  clean.
- **`record.clip` followed a symlink in any path component but the last**
  (`O_NOFOLLOW` covers only the last), so a planted `/tmp/x -> /etc`
  redirected the write. The path is walked with `openat(O_NOFOLLOW)`. The
  strftime-expanded `record.name`/`timelapse.name` is vetted for `..` too,
  not just the template.
- **OSD: a FIFO or device as font, logo or vars file blocked the OSD thread
  (or startup, for `font_path`) forever.** Only regular files are opened.
- **OSD/privacy geometry overflow:** an `x` near `INT_MAX` overflowed the
  `x + w > W` check and handed `IMP_OSD_SetRgnAttr` a rectangle past the frame
  buffer. Edge math is 64-bit, on top of the new ranges above.
- **An oversize OSD text was rasterized and WARNed again every tick** —
  every frame on the T23 software-rotate path. A discarded render is latched
  until the text or the item's style changes, its WARN is limited to one per
  60 s, and the size is measured before rasterizing instead of building a
  canvas up to 4096 px wide only to throw it away. On the software-rotate
  path a live style edit (size, colour, outline) now re-renders even when the
  text is unchanged.
- **OSD custom placeholders re-read the vars file once per placeholder per
  render;** it is read at most once per ~0.9 s (up to 4 KB). `{net}` no longer
  shows a wrapped-around rate after an interface counter reset. A crafted font
  could fan composite glyphs out to N^5 components; now capped at 64 per
  glyph.
- **The audio watchdog fired after ~255 s instead of ~5 s.** It counted
  `PollingFrame` misses, each of which blocks up to
  `general.imp_polling_timeout`; it now measures elapsed time.
- **An encoder start that never succeeded retried forever**, logging
  `EnableChn failed` up to 5×/s. Failed starts now count toward the same
  give-up as the stall watchdog (`StartRecvPic kept failing for N attempts -
  … exiting`), and the `EnableChn` error is logged on the 1st and every 20th
  attempt.
- **`image.ae_it_max_us` on T10/T20/T21/T30 could wrap the SDK's 16-bit line
  count** into a tiny cap; it is clamped at 65535 with a warning. The AE cap
  supervisor is driven only by framesource-0 frames: frames of the dedicated
  `jpeg.*` channel alone (a boot snapshot) produced a misleading "cap in
  effect" verdict.
- **An all-empty encoder pack batch was published as a 0-byte access unit**
  (the JPEG path already guarded this). A libfaac frame size the AAC
  re-blocking buffer cannot hold now falls back to PCMU instead of spinning
  (not reachable with AAC-LC today).
- **Day/night calendar:** after the first heartbeat re-arm of a night the
  calendar's dawn pull-in was never applied again (it ran at one of seven
  re-arm sites); a sunrise/sunset offset that crosses solar midnight was
  clipped (Berlin, +240 min: night at 23:07 UTC instead of 00:26) while
  `sun_computed_*` showed the right time; a time window with equal or invalid
  edges was reported as a calendar it could not answer and is now ignored with
  a startup warning; the sun-time memo is locked (the control thread reads
  it); `mode=schedule` leaves `isp_desync` "unknown" after boot.
- **WebRTC under load and on lossy paths:** one datagram per loop pass let a
  UDP flood to the media port tail-drop consent checks, DTLS and RTCP (now up
  to 32 per pass); a lost final DTLS flight was never resent, and the peer's
  `close_notify` now ends the session; a candidate re-nominated before the
  handshake completes is accepted; handshake datagrams are kept under a
  1200-byte MTU instead of relying on IP fragmentation. Offers with `; `
  (space after the semicolon) in `a=fmtp` — legal, and sent by some non-browser
  WHEP clients — were rejected.
- **STUN:** MESSAGE-INTEGRITY is compared in constant time, attributes after
  it (outside the HMAC) other than FINGERPRINT are ignored, and HMAC key
  material and a session's ICE credentials are wiped after use.
- **HTTP over TLS:** a non-application TLS record between requests was taken
  for EOF (spurious `400`/`401`), and a peer trickling a record byte by byte
  renewed the 30 s socket timeout, so the 5 s header deadline did not bound it.
  `Content-Length` / `Transfer-Encoding` are matched only at header line
  starts, not inside another header's value.
- **WebSocket (`/talk`):** reserved opcodes now fail the connection
  (RFC 6455 §5.2), a TLS write waits against one absolute deadline (a peer
  that kept sending restarted it forever), and an oversized fragmented message
  resets reassembly. The rejected-`rate=` log no longer prints the query
  string, which carries the auth token; `HEAD` gets a bodyless `405`.
- **Log hygiene:** the User-Agent is logged verbatim, and only CR/LF were
  stripped, so a client could inject terminal escapes into log viewers; control
  bytes are now `?`. `last_errors` aged a warning captured before NTP sync as
  ~56 years old forever (now `CLOCK_MONOTONIC`). A late byte count from a
  client thread could be credited to the client that reused its slot in
  `?clients=1`.
- **JSON replies could silently show a shortened value:** several escape
  buffers were sized for 2× the raw field, but an invalid byte becomes a
  3-byte U+FFFD.
- **RTSP:** an SDP that outgrew its buffer was sent truncated (now `500`);
  UDP port picks called `rand()` from every client thread.
- **A UDP RTSP client that vanished without a `TEARDOWN`** (power cut, WiFi
  drop, pulled cable: no FIN, no RST) was streamed to for 120 s, until the
  2x session-timeout reaper. RTSP/RTSPS control connections now use TCP
  keepalive (20 s idle, 4 probes 5 s apart), which ends such a session after
  ~40 s. With a client's traffic dropped by iptables, a T31 closed the
  connection after ~34 s.
- **SRT caller: `srt_stop()` could wait out a whole `SRTO_CONNTIMEO`** when
  it ran between socket creation and publication.
- **Shutdown and crash paths:** `rtsp_stop()` freed the TLS context and
  `webrtc_stop()` dropped the DTLS one while client threads were still live
  (both now leak at exit, as `httpd_stop()` does); a stalled JPEG grab in
  timelapse ate up to 3 s of the shutdown budget; a stack overflow in a worker
  thread died without the `/run/timps.crash` record (`sigaltstack` is per
  thread); and after a bring-up teardown had to be abandoned, the one-shot
  reboot could deadlock on a lock the jump left held (the give-up now uses
  async-signal-safe calls only and reports on stderr).
- **A `/control` POST that raced shutdown could be applied and saved but
  reported as failed.** The shutdown wait for an in-flight POST ended when the
  config change was done, and every open connection was force-closed right
  after, cutting off the `200` still being written. Seen for real: a
  `switch_cmd` hook's own loopback POST persisted `image.running_mode` and
  then logged `POST failed`. Shutdown now also waits up to 1 s for the
  response of an applied POST (`a /control response was still being written
  at shutdown` if it gives up).
- **Speaker play queue:** a WAV chunk size of `0xFFFFFFF8` seeked back onto
  its own header forever and a short `fmt ` chunk left fields uninitialized;
  a FIFO line too long for the buffer was truncated without its newline and
  glued onto the next command (now refused).
- Several POST-able fields (OSD items and globals, privacy regions,
  `motion.*`, `videoN.*` including `rtsp_path`, `record.*`, `timelapse.*`,
  `audio.talk_ws`) were read without the config lock by `GET /control`, the
  OSD threads and the HAL; `image.ae_it_max_us`, read per frame, is atomic.
  `eg_ue()` no longer shifts by 32 on a malformed Exp-Golomb code.

### Testing

- `make test-timelapse-prune` (retention cutoff) and `make test-record-ring`
  (pre-roll ring); new cases in `test-config` (channel wiring, embedded NUL,
  file mode), `test-clients`, `test-daynight-sun`, `test-hub-idr` and
  `test-stun`.

## [1.9.27] - 2026-09-27

### Fixed

- **`mode=schedule` with a sunrise/sunset calendar: switched at UTC midnight,
  not at sunset/sunrise, for any location far enough from Greenwich.** The
  calendar day was chosen by flooring to UTC midnight, which falls in the
  evening/afternoon local time west of roughly -75° longitude (and morning
  east of +105°) - so the schedule adopted tomorrow's sunset hours before it
  actually happened, and `wall >= sr` failed immediately: an instant switch to
  night at UTC midnight (17:00 PDT / 16:00 PST for the Vancouver report this
  came from) instead of at the real sunset. Happened every single day west of
  the US Pacific coast and similar longitudes; seasonally further east/west
  in between (e.g. ~223 of 365 days in Chicago). The day is now chosen by
  local solar time (shift by `lon/15` hours before flooring), which can never
  land next to a sunrise/sunset.

## [1.9.26] - 2026-09-26

### Added

- **Client log lines** (module `CLIENT`): `+ rtsp/tcp 192.0.2.17:40904
  chn=0 agent="FFmpeg Frigate/0.17.2"` when a streaming client connects and
  `- … after 8s, 377529 bytes` when it leaves, for every protocol. `/events`
  connections log at DEBUG only, so an open WebUI tab doesn't fill the log.

- **`GET /control?clients=1`: `lat_ms`** — per client, how old a video (or
  MJPEG) frame is when timps sends it: sensor capture (the IMP pack
  timestamp) to send, averaged, for RTSP, WebRTC, fMP4, MJPEG and SRT; `-1`
  for `/events` and before the first frame. Typically 5-25 ms on T31 (ISP +
  encoder + that client's queue). The WebUI shows it as a "Latency" column
  in the client table and, in the preview's status line, adds the browser's
  own share: `delay ≈ N ms` for WebRTC (network, jitter buffer, decode from
  `getStats()`), Real-time (decode + render) and the MSE modes (playback
  buffer), with the breakdown as a tooltip.

### Changed

- **T20: the `isp-m0 is not readable, using isp_info` line is INFO, no longer
  a WARN.** `isp_info` is the normal ISP dump on the older SDK, but as a WARN
  it landed in `last_errors` and the WebUI health tile said "Check · errors:
  DAYNIGHT" on every T20 while day/night worked fine.

## [1.9.25] - 2026-09-26

### Added

- **`GET /control?clients=1`: `bytes`** — the total sent to each client since
  it connected (64-bit, no wrap); the WebUI shows it as "Total".

## [1.9.24] - 2026-09-26

### Added

- **`GET /control?clients=1`** — who is streaming what: one entry per RTSP
  session, fMP4 / MJPEG / `/events` connection, WebRTC session and SRT receiver
  with `ip`, `port`, `proto`, `chn`, `since_s`, `kbps` and the client's
  `agent` (User-Agent, e.g. `FFmpeg Frigate/0.17.2`, `LibVLC/3.0.20`, the
  browser). Rates are measured per client at read time over at least 1 s.
  One-shot requests (`/control`, snapshots) are not listed. Costs ~8 KB of
  static RAM for 40 entries, one plain add per send, and +4 KB binary (T31).

## [1.9.23] - 2026-09-25

### Added

- **`POST /webrtc/whep?chn=N`** — picks the video stream per session, so a
  client can switch main/sub without touching `webrtc.channel`, which stays
  the default when `chn=` is absent. A stream that is out of range, not
  running, or not H.264 gets `400`. `caps.webrtc.chn_select:1` in `GET /control`
  tells a client the daemon honours it.

### Fixed

- **`timps-qa.sh`: UDP loss that overflowed the QA host's own receive buffer
  is no longer blamed on the network.** On cam-02 (T23, 114 Mbit/s WiFi)
  the rtsp_main_udp check reported "4.2 % / ~100 % lost, network degraded";
  every lost packet was exactly the QA host's `RcvbufErrors` (ffmpeg not yet
  reading while it analyses the stream), and 0 with a 4 MB buffer. The check
  now reads `RcvbufErrors` around each capture and reports that share as a
  WARN; the 0.5 % degraded-link line applies to the rest. UDP captures add
  `-fflags +genpts`, so a start-of-stream loss no longer aborts the mkv
  capture after ~2 s. Pacing the sender was measured and rejected: only a
  pace that added up to 1.8 s of IDR delay removed the loss.

## [1.9.22] - 2026-09-25

No functional changes since v1.9.21 — release-only bump so the tag matches
`main` for downstream (thingino-firmware) packaging.

## [1.9.21] - 2026-09-25

### Added

- **`image.wb_live` in `GET /control`** (`src/control.c`, `src/hal/*`) —
  `{"rgain":R,"bgain":B}`, the white-balance gains the ISP applies right
  now (`IMP_ISP_Tuning_GetWB`, same scale as `wb_rgain`/`wb_bgain`). In auto
  mode these are the AWB result, so a client can switch to manual with them
  and the picture does not change. Omitted where `ISP_HAS_WB` is unset.

## [1.9.20] - 2026-09-24

### Fixed

- **`/control` reports live vs. restart correctly** (`src/config.c`,
  `src/control.c`, `src/hal/hal_ingenic.c`) — a new `F_RESTART` field flag
  marks the restart-only keys of the otherwise-live `audio.*` and `osd.*`
  sections (`audio.codec`, `codec2`, `samplerate`, `agc`, `ns`,
  `backchannel*`, …; `osd.enabled`, `font_path`, `supersample`, `hinting`).
  They are now listed in `caps.restart` by full name and come back in the
  POST reply's `deferred_keys`; before, only `video`/`sensor` were ever
  reported, so the WebUI showed these as applied. `audio.codec2` also logged
  "unsupported on this platform" instead of "applies on restart".
- **`video<N>.rtsp_path` is no longer reported deferred** (`src/control.c`) —
  the new path already serves the next DESCRIBE, but the POST reply listed it
  under `deferred_keys`, so the WebUI asked for a needless restart.
- **`osd.monitor_stream` and `osd.vars_file` are graded live**
  (`src/hal/hal_ingenic.c`) — the OSD thread re-reads both on every refresh;
  the HAL logged "persisted, applies on restart" for them.
- **Live rate control on T21/T30 ignores a pending `codec` change**
  (`src/hal/hal_ingenic.c`) — the classic-API re-fill took `codec` and
  `fluc_lvl` from the live config, so after POSTing `codec` without a
  restart, live `bitrate` changes were refused, or an H.264 union was sent to
  a running H.265 channel. Both now come from the boot snapshot.
- **Day/night commands start under memory pressure** (`src/daynight.c`) —
  `daynight.switch_cmd` and `daynight.irprobe_cmd` are launched with
  `vfork()` instead of `fork()`. A `fork()` of the daemon reserves its whole
  writable address space (~100 MB of VM) and can fail with `ENOMEM` on a small
  board; then the IR-cut did not switch, or the silent probe fell back to the
  audible one. Same fix the motion hook got earlier (`posix_spawn`).

- **Drop-recovery requests are no longer lost** (`src/rtsp/rtsp.c`,
  `src/srt.c`, `src/webrtc/webrtc.c`, `src/mp4/httpd.c`) — RTSP, SRT, WebRTC
  and the fMP4 legacy path (`http.adaptive_drop = 0`) each kept a 1 s gate of
  their own in front of `hub_request_idr_recovery()`, so a video eviction
  inside that window was discarded instead of coalesced by the hub: a P-frame
  lost within a second of the previous request left the GOP broken until the
  next natural keyframe. WebRTC shared the gate with PLI/FIR and did not count
  such drops either.
- **A client wedged in `send()` now shows up in `queue_drops`** (`src/hub.c`,
  `src/fanqueue.h`) — each consumer counted its own drops when it next popped
  a packet, so one that never popped again was never counted, and the summary
  WARN never fired for it. The hub now counts at the push that evicts, one per
  published packet, for every consumer alike and audio included (RTSP and SRT
  had counted video evictions only, WebRTC only those outside its PLI window).
  Consumers register their queue with `hub_count_drops()`; the summary line
  now ends `(consumer too slow)`, since a stalled consumer requests no IDR.
  Numbers run higher than on v1.9.19 for the same situation.
- **Auto `sensor.fps` no longer starves a stream configured above 30**
  (`src/config.c`) — the cap is raised to the fastest enabled `videoN.fps`,
  and the log names the registry key the value came from (`max_fps` or
  `fps`).

### Changed

- **WebRTC SRTP is 2.4× faster** (`src/webrtc/srtp.c`) — AES-128
  uses a 1 KB T-table instead of the byte-wise S-box/xtime rounds, and the
  HMAC-SHA1 key pads are absorbed once per session. `srtp_protect_rtp()` on a
  T31: 390 → 165 µs per 1200-byte packet; one WHEP session at 1.2 Mbit/s
  dropped from ~8.6 % to ~5 % of the free CPU, at 4 Mbit/s from ~29 % to
  ~15 %. Output is bit-identical (`make test-srtp`). +1.5 KB `.text`,
  +3 KB `.bss`.

- **`hub_request_idr_recovery()` returns at once while a request is already
  pending** (`src/hub.c`) — no clock read, no lock. The recorder, frozen until
  a keyframe, asks once per packet; each of those was a syscall and a global
  lock for nothing.
- Removed the unused `fanqueue_take_dropped_key()`/`fanqueue_take_dropped()`
  (`fanqueue_pop_ex()` reports the flags) and the always-true
  `ISP_HAS_GET_SENSOR_FPS`.

## [1.9.19] - 2026-09-22

### Changed

- **Auto `sensor.fps` is capped at 30** (`src/config.c`). Left unset, the value
  still comes from the driver's `max_fps`, but no longer above 30 (some
  drivers advertise a rate their clock cannot deliver, e.g. GC2053 reports 40
  on a 30 fps mode). An explicit `sensor.fps` is used as given.
- **The sensor-rate call is now read back and logged** (`src/hal/hal_ingenic.c`,
  `src/isp_caps.h`): `sensor fps: requested N, driver holds n/d, set rc=R`, at
  WARN when the return code is non-zero or the driver holds a different rate.
  `videoN.fps` is documented as the stream rate only, not the sensor rate.
- **Drop-recovery IDR requests are rate-limited per stream, not per consumer**
  (`src/hub.c`, `src/hub.h`, `src/record.c`, `src/rtsp/rtsp.c`,
  `src/mp4/httpd.c`, `src/webrtc/webrtc.c`, `src/srt.c`) — every consumer
  healing an overflow asked for an IDR at its own once-per-second cadence, and
  the encoder is shared, so *N* slow consumers cost *N* IDRs/s. Each forced
  IDR at CBR is the largest frame there is, which lengthens every other
  consumer's queue and provokes the next round of drops. Recovery requests now
  go through `hub_request_idr_recovery()`, which enforces
  `HUB_IDR_RECOVERY_MIN_US` (1 s) across all consumers of a stream; a request
  that loses the race is *coalesced*, not dropped, and issued by the next
  published frame once the interval has passed. Requests a client needs to
  **start** decoding (subscribe, RTSP `DESCRIBE`/`PLAY`, a fresh fMP4 `GET`,
  the WebRTC answer, the pre-first-keyframe probe) still go through
  `hub_request_idr()` and are never delayed. No config key: the interval is
  the cadence every consumer already promised itself, so a single slow
  consumer heals exactly as fast as before.
- **Sustained queue drops are visible at the shipped log level**
  (`src/hub.c`, `src/record.c`) — the consumers WARN once per session on their
  *first keyframe* drop and log everything else at DEBUG, so an operator with
  dozens of drops saw a silent log and only a moving `queue_drops` counter.
  `hub_note_drop()` now takes the reporting consumer's kind and emits at most
  one WARN per 60 s per (consumer kind, stream):
  `chn=0 rec: 12 queue overflows in the last 60s (consumer too slow, IDR
  re-requested)`. It covers P-frame drops and the recorder, which had no WARN
  at all; the existing first-drop-per-session lines are unchanged and the
  recorder gained one to match. `queue_drops` in `GET /control` is unchanged
  in meaning and the key set is byte-identical.
  - A keyframe drop no longer also counts as a P-frame drop on the *next* pop:
    `rec_thread()`/`record_clip()` moved to `fanqueue_pop_ex()`, which reads
    and clears both overflow flags in one critical section the way
    `rtsp.c`/`httpd.c` already did.
- **SRT heals P-frame evictions too** (`src/srt.c`) — it was the one consumer
  still reacting to keyframe drops only, so a mid-GOP eviction on an SRT queue
  was neither counted in `queue_drops` nor healed. It now follows the same
  shape as `rtsp.c`: keyframe drops heal at once, P-frame drops rate-limited.
- **`sensor fps` readback is available on T10 too** (`src/isp_caps.h`) — the
  capability was gated off for T10 on the grounds that no header declared
  `IMP_ISP_Tuning_GetSensorFPS`. Both the T10 header set and the T20 set the
  Makefile maps T10 onto declare it, and the vendored T10 `libimp` exports it.

### Fixed

- **The recorder no longer writes a headless GOP after a queue overflow**
  (`src/record.c` `rec_thread()`, `record_clip()`) — an eviction on the
  recorder's fanqueue leaves every queued P-frame referencing access units
  that are not in the file, and `w_got_key` is per *segment*, so those frames
  were muxed anyway and the recording carried up to a full GOP of decoder
  residue. It now freezes the segment on a drop and resumes at the next
  keyframe, the same shape `http.adaptive_drop` already gave the fMP4 clients.
  Reproduced on cam-01 (T31X, NFS `record.dir`, server blackholed for
  30 s): the frame directly after the 28.4 s hole used to be a P-frame with
  visible OSD ghosting for the following 1.2 s.
  - Audio is frozen with the video (as `mp4/httpd.c` does) so the two tracks
    resume together; the fMP4 muxer's M6 re-anchor turns the hole into a
    forward `tfdt` jump rather than a compressed timeline.
  - Segment rotation is unaffected: it can only fire on a keyframe, which is
    the packet that also ends the freeze, so a segment never starts mid-hole.
  - A drop while buffering motion pre-roll clears the ring — `flush_ring()`
    starts at the oldest buffered keyframe and would otherwise write straight
    across the hole.
- **One overflow no longer costs two forced IDRs** (`src/hub.c`) — a drop
  burst issues one recovery IDR and coalesces the rest of the burst's
  requests. Nothing retired those once the keyframe arrived, so `hub_tick()`
  forced a second IDR an interval later into an encoder whose consumers had
  already resynced — at CBR the largest frame there is, straight back into the
  queues that had just overflowed. A published video keyframe now cancels the
  pending request. Regression-tested by `make test-hub-idr`.
- **An evicted audio packet no longer discards a GOP of good video**
  (`src/fanqueue.c`, `src/fanqueue.h`, `src/record.c`, `src/mp4/httpd.c`,
  `src/rtsp/rtsp.c`, `src/webrtc/webrtc.c`) — the consumers froze (recorder,
  fMP4) or asked for an IDR (RTSP, WebRTC) on `dropped_any`, which an audio
  eviction raises just as a video one does. The queue now reports
  `dropped_video` separately; an audio-only eviction still counts as an
  overflow and still feeds the mute-vs-congestion check, but leaves the video
  path alone.
- **A frozen clip still ends at its deadline** (`src/record.c` `record_clip()`)
  — the freeze path skipped the deadline check, so a clip frozen near the end
  of its requested duration ran up to a GOP long while holding `clip_lock` and
  the `/control` HTTP worker.
- **A drop-summary window is flushed when its stream goes idle** (`src/hub.c`)
  — the summary WARN is emitted by the producer, so a window opened on an
  on-demand stream that then idle-stopped stayed open until the next viewer
  arrived, reporting the burst as `in the last 7200s`. Losing the last
  subscriber now closes and emits it.

### Documentation

- **`image.anti_flicker`** (`docs/wiki/Configuration-Reference.md`,
  `timps.conf.example`) — why the default is `2`, when to use `1` or `0`, and
  the GC2053-at-30 fps caveat that makes neither node a true mains period.

## [1.9.18] - 2026-09-15

### Added

- **`GET /control?stats=1`** (`src/control.c`, `src/control.h`,
  `src/mp4/httpd.c`) — the slow-path complement of the `/events` `stats` push:
  per-stream `gop`/`profile`/`rc_mode` plus the `IMP_Encoder_Query` backlog
  (`left_pics`/`left_stream_bytes`/`left_stream_frames`, and `ave_bitrate`
  where the SoC supplies it). Same sub-object shape as the corresponding parts
  of the full snapshot, so a client can read either source with one code path.
  Third scoped sub-endpoint after `?fields=1` and `?dn_history=1`, with the
  same own-small-buffer treatment (1 KB, returned before `CONTROL_JSON_CAP`
  is allocated) and the same auth/CORS gate.
  - The WebUI preview "Stream stats" card was polling the whole ~8.2 KB
    `/control` document every 5 s for these few hundred bytes. The `daynight`
    and `motion` blocks it also read off that snapshot are deliberately **not**
    here: both are already pushed in full on connect and on every change, so
    the card subscribes to them instead.

## [1.9.17] - 2026-09-15

### Added

- **`caps.webrtc` in `GET /control`** (`src/control.c`) — `{"available":0|1,
  "enabled":0|1|2}`, emitted only on `USE_WEBRTC` builds. `available` folds
  compile-time and runtime state the way `caps.backchannel`'s does (the shared
  DTLS context only exists once `webrtc_start()` built it); `enabled` is the
  resolved signalling requirement with `caps.backchannel.talk_ws`'s 0/1/2
  meaning — `0` off, `1` served but TLS required for the POST, `2` served and
  a plaintext POST accepted. `webrtc.enabled=1` on a port with no TLS
  configured reports `2`, matching what `/webrtc/whep` would actually do.
  The key is **absent** rather than `{"available":0}` on a `USE_WEBRTC=0`
  build: that absence is what separates "no endpoint here" from "compiled in
  but turned off", the one distinction an availability flag alone cannot make
  (same convention as `caps.rotation`).
  - Closes the gap the WebUI had been working around: with no caps field,
    `preview.html` had to `GET` the POST-only `/webrtc/whep` and read its
    `404`/`503`/`426`/`405` as a capability signal. Correct HTTP, but it
    logged a red line in every visitor's DevTools for a request that had
    succeeded, and cost one extra round trip per page load. The WebUI now
    reads this field off the `/control` snapshot it already fetches.

## [1.9.16] - 2026-09-15

### Added

- **`timps-qa.sh` covers `audio.codec2` and `daynight.history_s`** in section
  8b's live field matrix, closing the two field-inventory drift warnings
  8d reported against a v1.9.15 camera. `daynight.history_s` gets a
  dedicated round-trip (it doesn't echo through the normal `GET /control`
  daynight object, only through `?dn_history=1`'s `retain_s`) that always
  restores the original value, never a hardcoded 0. `audio.codec2` round-trips
  unconditionally on every build, since `pacodec2()` accepts `pcmu`/`none`
  regardless of `USE_WEBRTC`.

## [1.9.15] - 2026-09-15

### Added

- **`GET /control?dn_history=1` — the day/night tuning series, kept by the
  daemon** (`src/events.c`, `src/events.h`, `src/daynight.c`, `src/control.c`,
  `src/mp4/httpd.c`, `src/config.c`, `src/config.h`). The WebUI tuning graph
  (`tool-sensor-data`) could only ever plot what arrived while its tab was
  open and focused, and it cannot fix that on its own: the WebUI is plain HTTP
  on a LAN IP, so `navigator.serviceWorker` is `undefined` (Service Workers
  need a secure context) and a hidden or closed tab collects nothing. So the
  series moves into the daemon — a ring the detection thread appends to every
  10 s, which the page pages through with a cursor.
  - **`daynight.history_s`** (new, default `0` = off) sets the retention,
    clamped to a **48 h ceiling** (`172800`). The ring is 16 bytes per sample
    — monotonic timestamp, `total_gain`, the exposure index, `ae_luma`,
    brightness %, mode — so 4 h costs 22.5 KB and the ceiling 270 KB. Heap,
    allocated on the first push and resized in place (carrying the retained
    samples over) when the key changes; at the default `0` the allocation
    never happens, so a camera nobody is watching carries nothing.
  - **Collection is opt-in and decoupled from the page's lifetime.** Merely
    opening the tuning graph does not turn it on: with the ring off the page
    collects live over SSE into the tab, exactly as it did before the ring
    existed. A **"collect in background" switch** is the only thing that POSTs
    the key, and it stays where the user left it — closing the tab, or opening
    a second one, changes nothing. Open the page while the ring IS on and it
    plots the ring instead, which is the point of the daemon holding the
    series. The switch reads the live `retain_s` the endpoint reports, so it
    shows the truth on load rather than a remembered local state, and it
    persists like every other key: an explicit opt-in should survive a reboot.
  - Cursor paging, the same discipline as the motion snapshot ring:
    `?last=N` backfills from the newest N, `?since=S` tails, each response
    carries at most 600 rows plus `head`/`oldest`/`next`/`lapped` so a client
    that fell out of the retained window refetches instead of splicing across
    a hole.
  - Every response pairs `t_now` (the daemon's monotonic second, which the
    samples are stamped with) with `wall_now`. The camera boots without NTP
    and its wall clock steps mid-session; re-deriving labels from that pair on
    each response moves the whole series together instead of tearing it.
  - This **replaces** `?stream=daynight&raw=1` (reverted): an SSE tick and a
    polled ring covering the same series would only create a
    duplicate-vs-discarded-sample seam at the boundary.

- **`daynight.diagnose_thresholds` is reported in `GET /control`**
  (`src/control.c`). POST-able since it was added, but absent from the status
  object, so no client could read back what it had set. Stripped `timpsd`
  unchanged at 360680 B (mipsel).

## [1.9.14] - 2026-09-14

### Added

- **`audio.codec2` — a second, WHEP-only G.711 encode of the same capture**
  (`src/audio.c`, `src/hub.c`, `src/hub.h`, `src/config.c`, `src/config.h`,
  `src/webrtc/webrtc.c`). WHEP carries G.711 only and the fMP4 preview carries
  AAC only, so one daemon-wide `audio.codec` cannot serve both: every fleet
  camera runs `aac`, and every WHEP answer therefore said `m=audio 0`.
  `audio.codec2 = pcmu` encodes the same captured PCM a second time onto its
  own hub source (`HUB_AUDIO_SRC2`), leaving RTSP, the fMP4 preview and
  recording on the untouched primary. It is skipped when `audio.codec` is
  already G.711, and a 16 kHz capture is filtered and halved to G.711's 8 kHz
  clock.

### Changed

- **The `USE_WEBRTC` defaults become ones that actually work out of the box**
  (`src/config.c`). Three steps in one day, and the order matters:
  - `webrtc.enabled` left `0`: the feature was compiled in but still needed an
    explicit config line on every camera to do anything.
  - `audio.codec2` defaults to `pcmu`, mirroring that — without it the default
    AAC-only capture gave every camera a video-only WHEP session. The G.711
    encode is cheap.
  - `webrtc.enabled` then went from `1` to **`2`**. `1` requires TLS for the
    signalling POST, and most cameras have no `http`→`https` redirect
    configured, so the "on" default silently `426`'d the very feature it was
    supposed to turn on. `2` accepts a plaintext POST.

- **`audio.gain` is back to `25`**, reverting the `15` of 1.9.10.

- **`/webrtc/whep` answers `503`, not `404`, when `webrtc.enabled=0`**
  (`src/mp4/httpd.c`). Both cases used to be a plain `404`, so a client could
  not tell "no endpoint exists on this build" from "compiled in but turned
  off". The distinction is what lets the preview page show WebRTC as a
  **disabled** option instead of removing it outright — the camera-side
  capability is worth surfacing even when it is switched off.

## [1.9.13] - 2026-09-13

### Added

- **Optional WebRTC/WHEP endpoint — H.264 (+ G.711) straight into a browser**
  (`src/webrtc/webrtc.c`, `src/webrtc/dtls.c`, `src/webrtc/srtp.c`,
  `src/webrtc/stun.c`, `src/mp4/httpd.c`, `Makefile`). New `USE_WEBRTC` build
  option, off in a plain `make`. `POST /webrtc/whep` takes a browser's SDP
  offer and answers as an **ICE-lite** peer; `DELETE /webrtc/whep/<id>` — the
  `Location` the `201` returned — frees the session slot immediately. Off-LAN
  live view needs a transport that survives NAT and an `https` page, and
  neither RTSP nor the fMP4 preview is one. Built in four steps:
  - **Transport.** ICE that only ever *responds* — no gathering, no
    connectivity checks of our own, the browser does that — and DTLS on the
    mbedTLS `USE_TLS` already links, so the feature stays dependency-free. At
    this point the answer still marked the video m-section `a=inactive`.
  - **Media.** RFC 3711 SRTP/SRTCP (`SRTP_AES128_CM_HMAC_SHA1_80` only), the
    hub feeding `rtsp/rtp.c`'s existing H.264 packetizer, and PLI/FIR wired to
    `hub_request_idr()`. `srtp.c` carries its own AES-128 so `make test-srtp`
    can build it for the host and check it against an independent Python
    implementation plus the RFC 3711 B.3 vectors — this is the piece that
    fails as undecryptable video rather than as a crash. Verified on real
    hardware: **8.7 min continuous 1080p15, 7930 frames and 135 keyframes
    decoded, 0 lost, 0 PLI**, past an SRTP ROC rollover.
  - **Lifecycle and audio.** `DELETE` teardown (a closing tab used to hold one
    of the four session slots for the full 30 s idle timeout), an offered
    audio m-section answered instead of refused outright, and the offer's
    `a=fingerprint` actually checked against the certificate the peer
    presents.
  - **Port range.** One socket per session meant a non-zero `webrtc.port`
    allowed exactly one viewer — the next `bind()` got `EADDRINUSE`.
    `webrtc.port_max` tops the range and defaults to `webrtc.port + slots - 1`.
  - Config keys: `webrtc.enabled`, `webrtc.port`, `webrtc.port_max`,
    `webrtc.channel`. `USE_WEBRTC=0` builds stayed byte-identical throughout.
  - **Known limitation, measured at the time and unchanged since: Firefox will
    not play it.** The answer's `profile-level-id` comes from the live SPS and
    `videoN.profile` defaults to `2` (High); Chrome offers no High-profile
    H.264 in its own SDP but accepts the answer anyway and decodes, because a
    receiver initialises its decoder from the in-band SPS. Firefox is
    baseline-only in its SDP and refuses the answer outright. Chrome/Chromium
    is the tested target. Documented in README's "WebRTC / WHEP" section,
    along with a fixed `webrtc.port` being a range and the signalling wanting
    HTTPS off a trusted LAN.

### Fixed

- **The SRTP rollover counter and the SRTCP replay index are keyed per SSRC**
  (`src/webrtc/srtp.c`). A bundled peer numbers each of its SSRCs
  independently, so one shared `roc`/`last_seq` turned every video/audio
  interleave into a sequence wrap, and one shared "highest seen" let whichever
  source was ahead swallow the other's reports (RFC 3711 3.3.2).

- **DTLS asks for the peer certificate** (`src/webrtc/dtls.c`). `VERIFY_NONE`
  sends no `CertificateRequest`, so there was nothing to check the offer's
  `a=fingerprint` against.

- **mbedTLS 3.6 crashed every WebRTC handshake** (`src/webrtc/dtls.c`). It
  defers freeing the handshake transform on DTLS, so its keying-material
  exporter dereferenced a `NULL` `ssl->transform` — a `SIGSEGV` per session.
  Worked around locally.

- **A plaintext WHEP `POST` is refused with `426` where the HTTP port has TLS**
  (`src/mp4/httpd.c`). The offer's fingerprint and the answer's ICE password
  are the whole session's security, so a rewritable exchange hands the session
  over. Same gate `/talk` already applies — but only where TLS is actually
  configured, since plaintext WHEP does work in a browser and a camera without
  https keeps working. `webrtc.enabled=2` opts out.

- **The Private Network Access preflight is answered** (`src/mp4/httpd.c`).
  Browsers enforcing the header form of PNA refuse a cross-address-space fetch
  unless the preflight answers `Access-Control-Allow-Private-Network`; echoed
  only when asked.

### Testing

- **`timps-qa.sh`: `video1.max_qp` no longer false-FAILs.** RC3c starved to
  0.15x of the wide-open baseline, but P-frames can already be at the skip
  floor by then, leaving the target above what the scene costs — neither
  ceiling can bind, and the probe read that as a differential-too-small FAIL.
  The starve is now anchored to RC3b's already-measured cost at a comparable
  QP, keyframe size is a second grader (P-frames at the skip floor leave only
  I-frames for the ceiling to act on), and a starve that still was not deep
  enough is a WARN rather than a FAIL. Verified live on Jooan: the same scene
  **passes at 6.1x** instead of false-failing at 1.12x.

## [1.9.12] - 2026-09-12

A memory and wakeup pass, driven by `dev_notes/REVIEW_2026-09-12.md` and
`dev_notes/PERFORMANCE_REVIEW_2026-09-12_av-network.md`.

### Changed

- **Recording gather-writes fMP4 fragments instead of copying whole access
  units** (`src/record.c`). `seg_write()` now uses
  `fmp4_video_fragment_iov()` + `writev()`, the conversion `httpd.c` had
  already made. The fragment buffer's 256 KB soft cap drops to 4 KB, so it no
  longer sits at the high-water IDR size for the process lifetime: **VmRSS
  -55 KB at fleet bitrate, -170 KB at 4.5 Mbps 1080p**. Audio keeps the
  contiguous path, and an `fflush` barrier keeps stdio and the raw fd in
  order.

- **The always-resident audio decode buffers shrink** (`src/speaker.c`,
  `src/backchannel.c`). `SPK_DEC_FR` 4096 → 1024 (**24 KB BSS → 6 KB**, an
  8 KB stack buffer → 2 KB, and the `g_lock` quantum 512 ms → 128 ms), and the
  backchannel's `g_pcm` 8192 → 4096 samples (**-8 KB BSS**). The
  `SPK_RS_MAX`/`g_pcm` coupling had been only a comment; it is now
  `BC_PCM_SAMPLES` plus a static assert. The locking architecture is
  untouched.

- **Pooled encode borrows are sized to the real frame** (`src/audio.c`).
  `faac_max` was computed and then only logged, while the AAC borrow
  hardcoded 8192. AAC now borrows `faac_max` (floor 1024), Opus 1500 (RFC 7587
  puts the maximum at 1275) and G.711 the clamped sample count — **~45 KB less
  pinned pool heap**.

- **`seg_open()` retries are backed off, and test `vparam` before touching the
  card** (`src/record.c`). It ran once per incoming packet (**~31/s measured**)
  on every failure, each one a full prune/mkdirs/open plus an unrate-limited
  `LOGE`. Retries are gated at 500 ms, and testing `vparam` readiness first
  means the cold-start window no longer creates and unlinks a file per packet.

- **The SRT caller reconnect backoff is stop-gated** (`src/srt.c`) — the last
  of the P-02 poll loops. The 10 Hz `usleep` poll of `g_run` is gone and
  `srt_stop()` wakes the wait instantly instead of within 100 ms: **160 → 0**
  100 ms sleeps over a 30 s outage window (`make sim USE_SRT=1`, dead
  receiver). A dead zero-length `memmove` in the TS stuffing path goes with
  it.

- **SSE writes are coalesced into one `send()` per pass**, and `stream_mjpeg`
  moves to `fanqueue_pop_ex` (`src/mp4/httpd.c`).

### Fixed

- **A TLS transport EOF without `close_notify` is treated as closed**
  (`src/tls.c`). `mbedtls_ssl_read()` returns `0` on transport EOF;
  `ms_tls_read()` passed that straight through and `ws.c` mapped it to
  `EAGAIN` — a busy-spin on a socket that had already been FIN'd.

- **`http.https` and `rtsp.tls` warn on an unparseable value**
  (`src/config.c`). Both clamp to `0` = plaintext, so a typo silently
  downgraded the transport with no log line at all. New `F_SECVAL` flag, these
  two keys only.

## [1.9.11] - 2026-09-11

### Changed

- **The HTTP port serves `http://` and `https://` at the same time, chosen per
  connection** (`src/mp4/httpd.c`, `src/config.c`, `src/config.h`,
  `src/control.c`). `http.https=1` used to make port 8880 TLS-*only*, and that
  is unworkable for what this port is actually for: the preview stream is
  `fetch()`ed by a WebUI page whose scheme is decided by a **different** server
  (uhttpd on :80/:443). Page on `http://` + stream on `https://` fails outright
  — a self-signed certificate cannot be click-through-trusted for a subresource
  fetch, Safari only ever says "Load failed" — and the reverse is blocked as
  mixed content. Neither side can fix it alone, so the port now stops taking
  sides: `conn_thread` peeks (`MSG_PEEK`, so the byte stays put) at the first
  byte of each connection, hands `0x16` (the TLS handshake record type) to
  `ms_tls_accept()` and everything else — always an HTTP method letter — to the
  plain path. Same technique thingino-motors uses for `ws://`+`wss://` on its
  single PTZ port.
  - **`http.https` is now a tri-state**: `0` plaintext only (unchanged
    default), `1` **both** schemes, `2` TLS only — plaintext gets a
    `426 Upgrade Required` and is closed. `2` is the old meaning of `1`, kept
    as a deliberate opt-in; `true`/`on`/`yes` still parse as `1`. Either
    on-value still fails **closed** when the cert/key will not load: the
    listener is never bound, never silently downgraded.
  - A connection that says nothing at all is dropped after `MS_HTTP_SNIFF_MS`
    (5 s, the same magnitude as the header-block deadline that follows) instead
    of committing a thread to a handshake or a header read.
  - The connection-cap `503` now decides plaintext-vs-close from a
    **non-blocking** peek at that connection rather than from "is the listener
    TLS", so a plain HTTP client still gets the parseable `503` its retry logic
    needs while a mid-ClientHello peer still gets the honest bare close.
  - `USE_TLS=0` builds are byte-identical in behaviour: the peek helper and the
    whole sniff are inside `#ifdef USE_TLS`, and `http.https=0` never reaches
    them even in a TLS build.
  - `GET /control`'s `tls.https` is the raw tri-state: a client must read `1` as
    "dial it with the page's own scheme", not as "force https".

- **`control.c`'s scratch space moves from `static __thread` to a stack-local
  struct passed by pointer** (`src/control.c`). T21's toolchain fails
  `R_MIPS_TLS_TPREL_HI16`/`LO16` relocation pairing on `__thread` statics;
  T31 and T41 link fine, so the locality is kept and handed around explicitly
  rather than given up. The dead T21 `-ftls-model=local-exec` build flag goes
  with it: no `__thread` variables remain in `src/`, and the flag never fixed
  that link error anyway.

## [1.9.10] - 2026-09-09

### Changed

- **`audio.high_pass` defaults to on** (`src/config.c`) — it removes
  low-frequency rumble with no downside. `timps.conf.example`'s "live"
  annotations on `high_pass`/`agc`/`ns`/`aec` were wrong (all four are
  restart-required or next-AO-open, never live) and are corrected, and the
  AEC-leaves-the-mic-noisy-until-restart behaviour found on cam-01 is now
  documented rather than rediscovered.

- **`audio.gain` defaults to `15`** (`src/config.c`). `31` (max) clipped hard
  on a T20 that already ran hot at `25`; `15` was A/B-tested across T20, T23
  and T31 and preferred on all three over both of the louder settings.
  *(Reverted to `25` in 1.9.14.)*

### Fixed

- **`motion.sensitivity` read back stale, and a same-level change was lost on
  the next reboot** (`src/control.c`). Two independent bugs in the same place:
  - `GET /control` served `motion.sensitivity` from the live IVS status
    struct, which `imp_motion_stop()` leaves at its last running value. A POST
    that set sensitivity and disabled motion in one request — the settings
    page's save, and `timps-qa.sh`'s motion probe — persisted the new value
    but kept reporting the old one until motion was re-enabled, so the WebUI
    slider snapped back on every refresh. It reports the configured value now,
    the same contract `hold_ms`/`skip_frames` already had.
  - The same-IVS-level quantization guard (128 → 129 has no effect on the
    SDK's 0..4 range) returned early *after* `config_apply_kv()` had already
    written the new raw value into `g_cfg`, skipping the persist, the echo and
    the change tracking below it — so a same-level change left `g_cfg` ahead
    of `/etc/timps.conf` until the next reboot silently reverted it. Only the
    IVS work is skipped now, never the persist.
  - Confirmed on real hardware (Vanhua T55A): `timps-qa.sh`'s standard profile
    went from one persistent FAIL to **PASS=119 WARN=3 FAIL=0**.

- **The `on_motion` hook is launched with `posix_spawn()`, not `fork()`**
  (`src/imp_motion.c`). The double-fork copied `timpsd`'s full address space —
  **~97 MB across ~40 threads** — twice per motion event. On a 29 MB board (a
  T41LQ's rmem/nmem split leaves ~29.6 MB for Linux) that returned `ENOMEM`
  under load, and when it *succeeded* the two extra copies pushed the box into
  the OOM killer, which then killed `timpsd` itself. uClibc-ng's `posix_spawn`
  takes the `vfork()` path when no spawn attributes are set, sharing the
  address space until `execve` instead of copying it — confirmed against the
  actual uClibc-ng source and A/B tested live: the `fork` build failed to
  launch the hook even with zero memory pressure, the `posix_spawn` build
  launched it every time under the same conditions.
  - Also fixes the misleading "cannot be executed" warning, which collapsed
    `fork()` `ENOMEM`, exec `ENOMEM` and a genuinely broken hook into the same
    exit code 127 and blamed the script for all three. The verdict now comes
    from `posix_spawn()`'s return value (a resource failure) versus the
    child's exit status, so each failure mode gets its own accurate log line —
    and a transient failure no longer permanently mutes a hook that might
    break for real later.

- **T40/T41 sensor GPIO defaults, and the OSD pool size**
  (`src/hal/hal_ingenic.c`). `memset(0)` left `rst`/`pwdn`/`power_gpio` at
  `0` — which is `GPIO_PA(0)`, a real pin — on T40/T41, unlike the
  unsigned-short "invalid" sentinel the other SoCs use; they default to `-1`
  (no pin) now, like every vendor driver's own sentinel. And
  `IMP_OSD_SetPoolSize` was skipped entirely for T40/T41: on T41 that pool
  **is** the IPU's OSD scratch buffer, default **1 byte**, so every OSD
  composite silently failed with "ipu buffer too small" and no overlay was
  ever drawn. Confirmed live on a Vanhua T55A (T41LQ + GC5603).

### Testing

- **`timps-qa.sh` touches the stream before trusting an `encoder.<n>.rc`
  readback.** Those fields reflect the encoder's LIVE rate-control state,
  which only refreshes when the channel actually encodes a frame — not when
  the IMP setter is called — and timps stops a channel entirely after its idle
  timeout with no subscriber. So on a camera nobody is watching, a live `rc`
  POST was invisible in the readback forever: RC2/RC3 read a frozen register
  and reported it as the live-apply having failed, or worse as a cross-channel
  bug. Measured on a T41LQ (Vanhua T55A): `min_qp` posted four different
  values with no client attached and the register stayed frozen through 35 s
  of polling; 2 s of RTSP and it followed immediately, every time. Not
  T40/T41-specific — RC4 already documented and worked around the same effect
  for bitrate, but wrongly carved out `min_qp`/`max_qp`/`i_bias_lvl` as fields
  that update synchronously. They do not; the T31 run that seemed to confirm
  they do just had a permanent RTSP client attached throughout. New
  `rc_touch_stream()` (a 2 s ffmpeg pull) runs before every QP-bound readback
  in RC2, RC3 and RC9, whose own baseline capture needed the same treatment.

## [1.9.9] - 2026-09-07

See `dev_notes/SESSION_2026-09-06_fleet_incidents_and_fixes.md` for the
session these came out of.

### Added

- **`image.ae_it_max_us` — an opt-in cap on the AE integration time**
  (`src/image.c`, `src/hal/hal_ingenic.c`, `src/config.c`, `src/config.h`,
  `src/video.c`). Bounds motion blur at night by capping how long the AE may
  expose. Microseconds, not sensor lines: a line is a property of the sensor
  mode and frame rate, so the HAL converts via the SDK's own
  `one_line_expr_in_us` and clamps into the sensor's real `[min,max]`. Default
  `0` = off, i.e. exactly what every camera does today. Two SDK spellings are
  wired — `IMP_ISP_Tuning_SetAe_IT_MAX` on T23/T31/C100 and
  `SetIntegrationTime(MODE_RANGE)` on T10/T20/T21/T30 — `MODE_RANGE` rather
  than `MANUAL`, so the AE keeps ranging and the key shapes auto-exposure
  instead of replacing it. T40/T41 have neither, so it is `F_CAP`-gated out
  there.
  - The header documents no unit for `SetAe_IT_MAX`. Measured on cam-01
    (T31X/sc4336p): it is sensor **lines** — 16000 µs → 727 lines, and
    `GetExpr` reads back exactly 727 (15994 µs).
  - **The trade is exact and there is no free version.** cam-01 streaming
    a dark scene, cap off vs 8000 µs: exposure **1496 lines (32912 µs) → 363
    lines (7986 µs)**, 4.1x shorter; analog gain 126 → 126 (already railed at
    its 127 maximum); ISP digital gain 7 → 72, about 2 stops; total gain
    **4657 → 19192**, also 4.1x; `ae_luma` unchanged at 52-55, i.e. the same
    brightness. 4.1x less blur for 4.1x more gain, all of it digital because
    analog had nothing left. On a camera whose gain is *already* near its
    ceiling the picture simply gets darker rather than grainier — the usual
    "less blur, more grain" framing assumes headroom that is not always there.
  - **It moves daynight's exposure index**, which is gain x (it/it_max): on
    cam-01 4657 → 19192 with the cap on, across that camera's own
    day<10000 / night>15000 thresholds — enough to flip the decision. Any
    camera turning this on needs its daynight thresholds re-checked rather
    than inherited. That, plus the boot-time caveat below, is why it ships
    default-off.
  - **The cap only sticks when the SDK write lands while frames are genuinely
    being delivered**, which the first cut got wrong:
    `isp_ae_it_max_latch()` faked an active pipeline with `fs_use(0)` + a
    sleep, and that only *enables* the framesource — nothing consumed from it,
    so the boot-time cap never took (measured: boot config plus 40 s of a real
    RTSP client still left max IT at 1496 lines). It is now driven from the
    real frame path: `video`/`jpeg`/`sw-rot` call `ae_it_max_on_frame()` right
    after publishing a frame they really pulled from the encoder, which writes,
    then verifies by `GetExpr` readback (30 s settle — the readback lags a
    write that DID take by 20-30 s), rechecks every 60 s while the cap holds,
    and backs off to 5 min with one warning if a SoC never honours it. After
    the fix: **1496 → 545 lines (11990 µs) within ~30 s** of the client
    reconnecting. `fs_use()`'s chn0 enable edge arms it too, which closes the
    previously-undocumented gap of a cap lost to an idle→active recycle. A
    live POST is unchanged (545 → 363 lines within 4 s) and no longer blocks
    the `/control` thread for ~900 ms.
  - **Within one process the cap only ratchets DOWN**: once capped, `GetExpr`
    reports the cap as the sensor maximum, so raising it again reads as
    "nothing to cap", and `0` has no restore call. Only a restart clears it —
    hence the qa allowlist entry, since POSTing this key in an unattended run
    cannot be undone.
  - Whole feature: **+1984 B `.text`, +28 B `.data`, +32 B `.bss`**
    (308927→310911 / 7124→7152 / 189932→189964, T31 `-Os`), about 0.65% of the
    binary.

### Changed

- **Day/night takes its exposure maximum from IMP when the `/proc` scrape only
  has an estimate** (`src/daynight.c`, `src/hal/hal_ingenic.c`). A comment in
  `daynight.c` claimed there was no IMP accessor for the sensor's maximum
  integration time, so the integration-time half of the exposure index came
  from scraping `/proc/jz/isp/isp-m0`. The comment was simply wrong:
  `IMP_ISP_Tuning_GetExpr` is declared on every classic-tuning SoC
  (T10..T31, C100 — only T40/T41's reworked API lacks it), with an identical
  `IMPISPExpr` layout, and it publishes the integration time, its minimum and
  its **maximum**, plus `one_line_expr_in_us`.
  - It landed as a decision-free **shadow measurement** first — recorded,
    logged once, and appended to the trace CSV as
    `ratio_imp`/`imp_it`/`imp_it_max`/`imp_line_us`/`imp_expr_us`, fed into
    nothing — because every daynight threshold in the fleet was tuned against
    the scrape, and swapping the measurement underneath them needs a real dusk
    and dawn compared side by side, not a header reading. On cam-01, where
    the scrape does publish a maximum, the two agreed exactly (ratio 1.0000
    both ways) and the two independent SDK paths cross-checked to within 1%
    (32912 µs of line arithmetic against `GetEVAttr`'s 33244 µs reported
    directly). **+1277 B `.text`** (307650→308927, T31 `-Os`).
  - It then became the source of `o->ratio` **only where the scrape never got
    a real published maximum** (`mit_real == false` — currently the two T20
    cellar cameras, which fall back to a high-water mark of the longest
    exposure ever seen, an under-estimate by construction). Live on
    cam-07: right after a restart the high-water ratio reads **1.0000**,
    falsely "full daylight", for the first ~2.5 minutes, while `GetExpr` gives
    an accurate **0.8350** from the very first sample. Once the high-water
    mark has seen one near-maximum exposure the two agree to within 0.1%, so
    this changes behaviour only in that boot-time window. The ten T31/T23
    cameras, which do publish a real maximum, are untouched.

- **The frame pool now recycles the oversized buffers too — every IDR and every
  1080p JPEG** (`src/frame.c`, `src/frame.h`, `src/hub.c`, `src/hub.h`,
  `src/hal/hal_ingenic.c`). Closes R-01 from the 2026-08-07 P-01 review, which
  asked for a soak measurement that was never taken. A buffer that grew past
  `HUB_POOL_KEEP_CAP` (96 KB) used to be `free()`d on its last unref rather
  than pooled — and the frames above that line are not the "one-off large IDR"
  the comment assumed: `video0.jpeg` defaults to on at the video stream's
  resolution, so a WebUI preview produces 1080p JPEGs at 5 fps, measured today
  at 224 KB at night and documented at 800-820 KB in detail-heavy daylight.
  - `pkt_pool` keeps **one** such buffer per source, and hands it out **only**
    to borrows that are themselves over the split. That second rule keeps
    `cap ≈ len` on every published packet: `fanqueue`'s `FQ_MAX_BYTES` and
    `record.c`'s `RING_MAX_BYTES` account `->len`, so a small frame carried in
    an IDR-sized buffer would be memory the backstops cannot see — the hazard
    `hal_ingenic.c` already documents for the T23 SW-rotate publish path.
  - New `hub_pool_trim(src)` / `pkt_pool_trim()`, called from `video_thread`
    and `jpeg_thread` where they shut the encoder down for a sustained idle
    period, so an idle source does not sit on an IDR-sized buffer and the old
    `max_free * keep_cap` idle ceiling is restored.
  - Measured on a T31 camera's own uClibc-ng: this allocator starts using
    `mmap` between 192 KB and 256 KB, so above that a frame took one minor
    fault **per page** — 201 for an 800 KB JPEG — and cost 2.7x what writing it
    costs. Recycling saves **326 µs at 256 KB, 401 µs at 300 KB, 994 µs at
    800 KB** per frame, i.e. ~0.5% of a core for a daylight 1080p MJPEG viewer,
    and 12-23 µs per frame below the threshold.
  - **No change at the fleet's current settings**: 1200 kbps at 15 fps puts an
    IDR near 80 KB, under the split, where buffers already recycled. The win is
    the JPEG/MJPEG path and any camera above ~1.5 Mbps.
  - New `make test-hub-pool` (60085 checks; also `SAN=asan` / `SAN=tsan`, both
    clean) covers the retention, the size-matched dispatch in both directions,
    the trim, the unchanged freelist and refcount behaviour, a 20k-frame
    randomised fan-out and a concurrent producer/consumer/trim run.
    **+356 B `.text`, +8 B on flash.** See
    `dev_notes/FRAME_POOL_BIG_2026-09-05.md`.

- **fMP4 HTTP streaming no longer copies the access unit, and no longer keeps
  a frame-sized buffer per client** (`src/mp4/fmp4.c`, `src/mp4/fmp4.h`,
  `src/mp4/httpd.c`). 1.9.4 removed the second of two per-frame copies in the
  fMP4 mux (`4741bd6`) and left the first, described in the code as
  unavoidable. It was not: `csendv()`, the gather-write helper, landed in the
  same review round for MJPEG, and with it the fragment never has to be
  contiguous.
  - New `fmp4_video_fragment_iov()` builds only moof + the 8-byte mdat header
    (~120 B) and returns iovecs pointing straight at the caller's access unit
    - `{head, len0, nal0, len1, nal1, …}`, at most 65 entries, well under
    `IOV_MAX`. `stream_mp4()` sends the lot with one `csendv()`. This is the
    same lifetime contract `rtsp.c` has relied on for RTP since the sinks went
    zero-copy: the consumer holds its `ms_pkt` reference across the send, so
    the payload cannot be recycled underneath the iovecs.
  - The bigger win is memory, not the copy. `ms_buf_reserve` grows by powers
    of two, so a 300 KB IDR fragment pinned 512 KB per client (a 1440p one,
    1 MB), and `ms_buf_reset`'s shrink needs 64 consecutive sub-cap resets -
    which every GOP's IDR restarted, so it never shrank. The per-connection
    buffer's soft cap drops from 256 KB to 4 KB on this path. Measured with 8
    concurrent 1080p clients: **546 KB → 136 KB of RSS per client**, and
    **~12% less daemon CPU** under the same load. `HTTP_MAX_CLIENTS` is 16.
  - The NAL-indexing walk is now shared (`index_nals()`) between the
    contiguous and gather-write builders, so they cannot disagree about the
    trun sample length - a disagreement there is unrecoverable for the client.
  - Unchanged on purpose: **HTTPS** clients (TLS has no scatter/gather write;
    `csendv()` serialises per iovec, which would emit up to 65 tiny TLS
    records - `sink_send()` splits for RTSPS for the same reason), **audio**
    fragments (a few hundred bytes, nothing to save), and `record.c` (writes
    to a file, where contiguous is right). An AU with more than 32 NALs falls
    back to the contiguous mux inside the new function and is returned as a
    single iovec, so the caller keeps one send path.
  - Verified byte-for-byte against the previous mux by a new host unit test
    (`make test-fmp4`, 11 cases incl. H.265, 3-byte start codes, the
    NAL-overflow fallback and resume, and the M6 re-anchor), which was itself
    checked against three injected bugs. End-to-end over a real socket, the
    mdat payloads of a 10 s capture are byte-identical to the baseline's.
    `+876 B .text` on T31. See
    `dev_notes/FMP4_ZEROCOPY_2026-09-05.md`.

- **`HTTP_MAX_CLIENTS` doubles to 16** (`src/util.h`). `preview.html` alone
  holds 3+ slots per open tab (the stream plus two SSE subscriptions), so 8
  left room for barely two simultaneous viewers before the connection-cap
  `503` started rejecting legitimate new tabs.

- **The MJPEG client queue is capped at 2 frames** (`src/mp4/httpd.c`). MJPEG
  has latest-frame semantics, so a deep queue only makes a slow viewer's
  picture older. New `make test-fanqueue` covers the overflow contract.

- **The T40/T41 headers are pinned to the libimp versions thingino actually
  ships** (1.3.1 and 1.2.6, `Makefile`). The Makefile had pinned the 1.2.0 set,
  and T40 1.2.0's `IMPEncoderStream` lacks the trailing `isVI` field 1.3.1
  added — so `IMP_Encoder_GetStream` in `video_thread()` wrote one word past
  the struct on every frame, the same bug class as the earlier T23 `fcrop`
  header mismatch. Not hit by any deployed camera (no T40/T41 in the fleet
  yet); fixed pre-emptively, with a `(void)st.isVI` compile-time tripwire so a
  future header regression fails the build instead of corrupting memory
  silently.

### Fixed

- **Idle framesources are no longer disabled twice at teardown**
  (`src/hal/hal_ingenic.c`). `ing_stop()` unconditionally called
  `IMP_FrameSource_DisableChn` on every video/JPEG channel, but the producer
  threads' own exit path (`fs_unuse()`) had usually already idled a channel
  with no subscriber, and libimp rejects the second disable — so
  `teardown: 2 IMP call(s) failed (FrameSource_DisableChn rc=-1)` fired on
  **100% of clean shutdowns, fleet-wide**, a warning that cried wolf on every
  restart and defeated the diagnostic it was added for. New `fs_teardown(chn)`
  is gated on the existing `g_fs_enabled[]` refcount — the single source of
  truth for hardware state everywhere else in the file — and resets it for the
  in-process start-retry path. Verified live on cam-01: three
  `S95timps restart` cycles, zero false warnings, both RTSP streams recovered
  each time.

- **The backchannel owner is elected only on real audio packets**
  (`src/backchannel.c`). `bc_elect_locked()` ran *before* the RTP
  header/payload-type validation in `bc_feed_rtp()`, so any packet from the
  current owner — a muxed RTCP RR, a malformed datagram — re-stamped the
  staleness timer, and a client holding the backchannel open with keepalives
  while never actually talking blocked the 10 s staleness re-election forever.
  Validation happens first now (it touches no shared state) and the election
  runs under the lock only on confirmed audio. Also corrects doc drift, with
  no code change: `audio.talk_ws` and `audio.spk_enabled` are live (read at
  the next `/talk` request and the next AO open respectively), not
  restart-only as documented.

- **The connection-cap `503` sends `Access-Control-Allow-Origin`**
  (`src/mp4/httpd.c`). Every other response path already sent CORS headers,
  but this one fires as a bare `503` before per-request CORS handling starts —
  so a same-origin-but-different-port page (`preview.html` on :80 reaching
  timpsd on :8880) saw an opaque CORS failure instead of the real status, and
  the `>=500` retry logic in both players never triggered. Found and
  live-verified via connection-cap saturation.

### Testing

- **`timps-qa.sh` no longer leaves tmpfs artifacts that cause a false OOM
  diagnosis.** A QA-induced camera crash was initially blamed by the script
  itself on a live-DSP-toggle use-after-free; the actual `dmesg` was a plain
  kernel OOM kill. Five earlier runs against the same camera (a T23 with
  ~38 MB total RAM) had been launched without `--ssh`, so the `record.clip`
  test's cleanup — which lives in the SSH-only branch — never ran, leaving
  five 2 MB clips in tmpfs; a sixth plus normal daemon RSS was enough to tip
  the system over, and the OOM killer took the largest RSS process, which
  happened to be `timpsd`. No leak in timpsd itself (verified by fuzzing
  `audio.agc` with 20 rapid concurrent `/control` writes: ~300 KB transient
  RSS, freed correctly). Preflight now reports tmpfs headroom and clears stale
  `/tmp/timps_qa_*.mp4`, the clip test no longer POSTs a clip at all without
  `--ssh` (it cannot clean up after itself either way), and the OOM grading
  distinguishes "already dead before the stress ran", "OOM-killed during
  stress" and a real use-after-free instead of assuming the worst label.

## [1.9.8] - 2026-09-03

### Changed

- **`audio.talk_ws` becomes a tri-state, and `USE_BC_WS` no longer requires
  `USE_TLS`** (`src/config.c`, `src/config.h`, `src/mp4/httpd.c`,
  `src/control.c`, `Makefile`). 1.9.6 shipped `/talk` as TLS-only, enforced
  twice: an `$(error)` refusing to build without `USE_TLS`, and a `426` on any
  plaintext connection. The reasoning was that `getUserMedia()` is refused
  outside a secure context, so a plaintext camera could never be fed by a
  browser anyway - true of the browser's default policy, but not of the
  operator, who can grant an origin a secure context by hand
  (`chrome://flags/#unsafely-treat-insecure-origin-as-secure`, a trusted
  tunnel, localhost) for a camera they own. The daemon was refusing a
  connection the browser was already willing to make.
  - `audio.talk_ws` now takes `0` (off), `1` (on, TLS required) or `2` (on,
    TLS preferred but a plain `ws://` upgrade accepted too). **`1` keeps its
    exact 1.9.6 meaning** - it is still strictly TLS-only, so nothing that
    already has it becomes more permissive, and it stays the value the
    Buildroot package presets. `2` is only ever set by hand: the microphone
    audio and its `?token=` then cross the network in the clear. The old
    boolean spellings (`true`/`on`/`yes`) still parse, as the strict `1`.
  - `httpd.c` checks `talk_ws < 2` instead of `!c->tls`, and answers `404`
    before `426` so a disabled endpoint no longer advertises itself.
    `talk_ws_serve()` already took a `NULL` tls handle; `ws.c`'s every
    mbedTLS-facing line was already behind `#ifdef USE_TLS`. Nothing in the
    WebSocket or talk path needed changing.
  - `caps.backchannel.talk_ws` in `GET /control` reports the same `0`/`1`/`2`
    as a resolved verdict rather than a raw config echo: `1` on a plaintext
    port resolves to `0`, because `/talk` would `426` and a UI must not offer
    a button for it. The WebUI now derives its `ws://` vs `wss://` scheme from
    the `tls` field it already reads, instead of hardcoding `wss://`.
  - A `USE_TLS=0` build can never satisfy `audio.talk_ws=1`, so `httpd_start()`
    logs one warning naming `audio.talk_ws=2` as the fix and serves nothing,
    rather than 426-ing silently forever.
  - The flat `audio` object in `GET /control` echoes `talk_ws` alongside the
    other speaker/backchannel fields, which 1.9.6 had missed.
    `caps.backchannel.talk_ws` is deliberately a resolved verdict, not a
    config echo, so without this a UI could read what `/talk` would do right
    now but never what the camera is actually set to.

- **Recording refuses the segment when `record.min_free_mb` can never be
  reached, instead of emptying the archive chasing it** (`src/record.c`).
  `prune_free()` deleted the oldest files and re-checked `statvfs` until the
  target was met, with no test for whether the target was *meetable*. Set
  `min_free_mb` above what the card can ever offer - larger than the card, or
  larger than its free space plus every recording on it - and the loop deleted
  every existing recording, one `PRUNE_BATCH` walk at a time, still did not
  reach the target, and `seg_open()` then recorded onto the card it had just
  emptied. The archive was the thing being protected. `prune_free()` now
  returns a verdict instead of `void`: on its first walk it compares
  `min_free_mb` against `free + the total bytes of the records tree` and, if
  even deleting everything would fall short, deletes nothing, warns once, and
  returns -1 - which fails `seg_open()`, so nothing is recorded either. A
  reachable target prunes exactly as before.
  - The refusal is surfaced through the same `write_errors` / `last_error`
    fields of `record_get_status()` a write failure uses. Otherwise a client
    that just POSTed `record.active=1` gets its 200, watches `recording`
    never turn true, and has nothing to read that explains why.
  - Refusals are rate-limited to one real evaluation per 5 s. While nothing
    is open, `seg_open()` runs once per incoming packet (~31/s measured on a
    stuck camera) and each refusal would otherwise re-walk the whole records
    tree to re-derive the same answer; inside the backoff a retry costs the
    one `statvfs` that was already done. Space appearing by some other route
    (a manual delete, a config fix) is still noticed within the window, and
    the already-satisfied fast path is never gated by the backoff at all.
  - The tree total the check needs is accumulated inside `collect_oldest()`'s
    existing `lstat` walk rather than measured by a second one, which keeps
    1.9.5's one-walk-per-rotation property in the steady state where the card
    sits at `min_free_mb` and every rotation prunes.

- **NAL start-code scanning skips payload runs with `memchr()` instead of a
  byte-at-a-time loop** (`src/codec/nal.c`). `find_start()` sits on the hot
  path of every consumer that iterates an access unit - the RTP packetizer,
  the fMP4 muxer and the recorder each walk every NAL of every frame - and
  its inner loop read one byte at a time across the long, entropy-coded,
  essentially never-zero payload runs between start codes. Every start code
  begins with a `0x00`, so that skipping is now libc's job. Candidates are
  still confirmed byte by byte: a lone `0x00` is not a start code, and a
  `00 00 00 00 01` run must report the start code at the LAST of its leading
  zeros, not the first.

### Fixed

- **A slow peer could hold a TLS handshake or a WebSocket frame read open
  indefinitely** (`src/tls.c`, `src/ws.c`). Two independent instances of the
  same slow-loris shape `mp4/httpd.c`'s head-read loop was fixed for: a
  timeout that a *successful* read renews rather than spends.
  - `ms_tls_accept()` bounded the handshake with `SO_RCVTIMEO`, which bounds
    one `recv()`, not the exchange - and on a blocking fd
    `mbedtls_ssl_handshake()` does every one of those `recv()`s inside a
    single call, so a peer sending one byte just before each timeout expires
    pins the accepting thread pre-auth for as long as it likes. The handshake
    now runs NON-blocking against one 30 s wall-clock deadline
    (`MS_TLS_HANDSHAKE_S`), doing its own `poll()` on
    `WANT_READ`/`WANT_WRITE`. The fd is put back to blocking on both exit
    paths, because `ms_tls_write()` retries `WANT_WRITE` with a bare
    `continue` and would busy-spin a core on a non-blocking one.
  - `ws.c`'s `read_exact()` took a `budget_ms` that was only zeroed when a
    poll timed out; a read that returned data cost nothing, so a peer
    trickling one byte per poll slice renewed the whole budget on every
    iteration and held a frame read open forever. It now takes an ABSOLUTE
    deadline, and `ws_read_message()` sets one for the entire message,
    continuation frames included - `ws_handshake_read()` likewise.

- **The UDP backchannel and the RTCP liveness drain accepted datagrams from
  the peer's address regardless of source port** (`src/rtsp/rtsp.c`). Both
  now also require the port the client named in `SETUP` - the `client_port`
  RTP half for the backchannel, the sink's RTCP destination for the liveness
  drain; in both cases the socket we already send back to, and so the one a
  conforming client sends from. Without that half of the test, anyone sharing
  the client's IP (a second host behind the same NAT) or spoofing it could
  talk out of the camera's speaker, or keep a dead session alive past the
  120 s idle reaper by feeding it RTCP. Each test is skipped when no port was
  recorded, so nothing that worked before stops working.

- **`/control` answered 422 to a `record.active` or `speaker` command that had
  actually run** (`src/control.c`). The response grading answers 422 when a
  body leaves `accepted` at 0, and only `apply_ctrl_fields()` counts - which
  sees settings, not commands. A body carrying nothing else, e.g. the WebUI
  control bar's stop request `{"record":{"active":0}}`, or
  `{"speaker":{"stop":true}}`, therefore got an error back for an action that
  had been performed. `record.active` and a successful speaker play/stop now
  count themselves as accepted (a `play` whose path is rejected counts as
  rejected, and a recognised-but-falsy `"stop":false` as an accepted no-op) -
  the same fix `daynight.probe` already had.

- **A POST body's field names ignored config aliases, silently dropping the
  shipped WebUI's photosensing sliders** (`src/control.c`). The `/control`
  POST path matched `tbl[i].name` only, never `.alias`, deliberately
  preserving what the old hard-coded arrays happened to accept. But an alias
  exists for exactly one reason - an older spelling has to keep working - and
  the WebUI posts two of them: `total_gain_day_threshold` /
  `total_gain_night_threshold`, the pre-rename names of
  `daynight.day_gain`/`night_gain`. They got a 200 back and nothing was
  saved. An alias now counts as a name here as it already does in the
  config-FILE parser (`field_find()`); the canonical name wins when a body
  carries both, and what is applied, persisted and echoed is always the
  canonical one. `ign_note()` gets the same test in the same edit, so the
  ignored-fields report stays exactly dual to the accept test rather than
  reporting an aliased field as ignored while it is being applied.

- **An abandoned day/night probe left the illuminator off** (`src/daynight.c`).
  A silent IR probe turns the illuminator off to read the ambient level, and
  the verdict block was the only place that ever turned it back on. Every
  path that leaves a probe behind without reaching a verdict - detection
  switched off at runtime, the mode switched to `schedule`, the thread
  stopping - therefore left a night camera dark. A new `dn_probe_abandon()`
  relights and clears the probe state, and all three paths go through it (the
  shutdown one re-reading `irprobe_cmd` under the config string lock, the
  loop-scoped snapshot being gone by then). No-op when no probe is in flight.

- **The software-rotate OSD path read `osd.vars_file` without the config
  string lock** (`src/hal/hal_ingenic.c`). `sw_osd_compose()` snapshotted the
  OSD item under `config_str_lock()` and then handed the live
  `g_hcfg->osd.vars_file` straight to `osd_expand()`, although that string is
  POST-settable too - the one lock-free live-mutable-string read this path
  had left. It is now copied in the same critical section as the item, which
  is what `imp_osd.c`'s `refresh_text()` had already been fixed to do.

- **The record pre-roll was capped at roughly one GOP whatever
  `record.pre_roll_s` said** (`src/record.c`). `flush_ring()` scanned the ring
  newest-first for a keyframe to start the segment at, and so always found the
  most recent one. It now scans oldest-first and starts at the OLDEST keyframe
  still buffered - the decodable start as far back as `pre_roll_s` allows,
  which is what the ring is trimmed to hold (`ring_push`) and what
  `rec_thread`'s cap warning measures.

- **A font declaring `numberOfHMetrics = 0` read 4 bytes before the `hmtx`
  table** (`src/hal/msttf.c`). Zero is malformed - the spec requires at least
  one metric - and it made `msttf_load()`'s `hmtx` room check vacuous while
  leaving `advance()`'s last-metric fallback indexing `hmtx[-1]`. Floored to
  1, the same value the no-`hhea` case already fell back to.

### Documentation

- **Per-browser secure-context instructions for `/talk` on a plain-`http://`
  camera** (`docs/wiki/Audio.md`, `README.md`). `audio.talk_ws=2` removes the
  *server's* TLS requirement; the *browser* separately refuses
  `getUserMedia()` - and, unrelated to audio, the thingino WebUI's WebCodecs
  preview, gated on `window.VideoDecoder` - on an insecure origin, and no
  browser treats private/LAN IP ranges as trustworthy by default. So the
  tri-state is only half the answer, and the other half now has a
  step-by-step: Chrome / Edge / Brave's
  `chrome://flags/#unsafely-treat-insecure-origin-as-secure` (stored
  browser-wide, flips `isSecureContext` itself, so it unlocks WebCodecs too),
  Firefox's `dom.securecontext.allowlist` (hostnames only, no scheme or port;
  likewise unlocks both) versus the older, global, audio-only
  `media.devices.insecure.enabled` + `media.getusermedia.insecure.enabled`
  pair that does NOT flip `isSecureContext`, and Safari's Develop -> WebRTC ->
  Allow Media Capture on Insecure Sites (`getUserMedia()` only - Safari has no
  host allowlist, so its WebCodecs preview stays unavailable regardless). Each
  claim checked against the Chromium/Firefox/WebKit source rather than
  folklore. None of it is needed against `http://localhost` or an `ssh -L`
  tunnel that makes the camera appear there. The README's `/talk` section
  shrinks to a summary plus a link, since the protocol detail it duplicated
  now lives in the wiki page beside these overrides.

### Testing

- **`timps-qa.sh` section 8f FAILed a healthy ISP when it ran too soon after a
  restart.** Every daemon restart makes `daynight.c` run its boot probe
  (`daynight.boot_probe` defaults to 1), which drives the camera into the day
  pipeline with the illuminator OFF - in a dark room, a black picture for the
  length of the probe. On 2026-09-02 8f started 4 s after 8g's
  restore-restart, both flip reference frames came back black, and the PSNR
  taken between two featureless frames FAILed the hflip check. `rot_restart()`
  now stamps when the daemon answered again and 8f sits out a 30 s
  `DN_BOOT_WINDOW_S` from that stamp; independently, a new `luma_spread()`
  measures each reference frame's 10th..90th-percentile luma range and
  downgrades the flip verdicts to WARN when there is no structure in the
  picture to compare. Percentiles and not `YMIN`/`YMAX`, because every
  snapshot this script takes carries the white OSD timestamp, which pins
  min/max at 0/255 and would call a pitch-dark frame full-range.

- **`timps-qa.sh` covers `audio.talk_ws`** in section 8b's live field matrix
  (`int 0 2`) and in `TESTED_audio`, and whitelists the benign vendor-ISP
  `tisp_netlink_init` boot line in `DMESG_BENIGN_RE`, which the dmesg check
  was otherwise flagging.

## [1.9.6] - 2026-09-01

### Added

- **Browser-microphone "talk": the audio backchannel gains a WebSocket
  transport at `/talk`** (`src/rtsp/talk_ws.c`, `src/ws.c`, `src/sha1.c`,
  `src/rtsp/backchannel.c`, `src/mp4/httpd.c`, `src/control.c`,
  `src/config.c`). Until now backchannel audio could only originate from an
  ONVIF/RTSP caller: a browser cannot speak RTSP/RTP, so the speaker was
  unreachable from the preview page that every other camera function is
  driven from. `/talk` serves the same speaker path over an RFC 6455
  WebSocket instead - the page captures the visitor's microphone with
  `getUserMedia()`, encodes G.711 mu-law and sends 20 ms binary frames; timps
  decodes them with the `g711.c` the backchannel already builds and hands the
  PCM to a new `bc_feed_pcm()`, which arbitrates against any RTSP talker
  exactly as an incoming RTP packet would. No new library: framing and
  handshake are `ws.c`/`sha1.c` vendored from thingino-motors, riding the
  connection `httpd.c` has already TLS-terminated. Roughly 8 KB of text.
  - **The TLS shim exists because timps' own mbedTLS wrapper inverts POSIX's
    read/write return convention** that `ws.c` was written against: a `0`
    means "retry" in timps and "peer closed" in `ws.c`'s contract, so
    `io_read`/`io_write`/`io_pending` translate between the two - including
    setting `errno=EIO` explicitly on write failure, since `ms_tls_write()`
    never sets it and `ws.c`'s retry logic branches on `errno==EAGAIN`.
    Sockets stay **blocking**, unlike motors' own WS listener, because
    `ms_tls_write()`'s `WANT_READ`/`WANT_WRITE` handling is a bare `continue`
    that would busy-spin on a non-blocking fd.
  - **`bc_elect_locked()` splits the backchannel lock boundary** rather than
    letting the new producer re-enter it. The RTP path keeps decoding inside
    the lock as before; the WS path decodes into a caller stack buffer
    entirely outside any lock and takes it only briefly to run the same
    election. That requires-not-takes split is what avoids both a double-lock
    deadlock and a decoder use-after-free when an AAC-decoder steal happens
    mid-feed.
  - **A backlog guard, which is the one thing TCP does not give for free.**
    RTP over UDP self-regulates - a network stall drops packets and the
    backchannel recovers on its own. A WebSocket drops nothing: a 2 s WiFi
    stall buffers 2 s of audio, delivers it in a burst, and `hal_ao_write()`
    (blocking by design, the AO ring being the playback clock) then plays
    every sample, so latency would step up and never come back down. `/talk`
    tracks how far ahead of the wall clock the audio it has *accepted*
    reaches and drops a frame that would put it more than 400 ms ahead,
    without advancing the accumulator, so the schedule slides back to real
    time by itself; a gap over 2 s re-anchors instead (push-to-talk released,
    tab backgrounded). Every exit path runs `bc_release()`, whose
    `ao_drop(0)` discards the queued tail rather than waiting it out - that
    discard is what bounds accumulated latency to a single press.
  - **Auth is the `/events` gate, applied in `httpd.c` before `talk_ws.c` is
    entered**: localhost, a valid per-boot `?token=`, or configured
    credentials. The query form is structural, not a shortcut - a browser's
    `WebSocket` constructor cannot set request headers, exactly like
    `EventSource`. `talk_ws.c` deliberately authenticates nothing itself.
    What it *does* police is the origin, because a WebSocket upgrade is not
    covered by CORS and the `http_cors()` headers on `/talk` protect nothing:
    a present `Origin` must have the same host as `Host` (ports deliberately
    not compared - the WebUI is served by uhttpd on :443 while timps listens
    elsewhere by construction), an absent one is a non-browser client that
    had to present a token anyway, and an empty or `null` one is refused as
    unmatchable. Defence in depth for a token that leaked into a referrer or
    a proxy log.
  - **Session hygiene:** a `PING` every 3 s so an idle-but-live client has
    something to answer, close after 10 s with nothing received at all
    (`ws.c` stamps every complete frame, so this measures liveness, not
    talkativeness - it catches a half-open TCP after a WiFi drop). A session
    the election refuses for 50 consecutive frames (~1 s - another talker
    holds the speaker) is closed with 1008 rather than left decoding into a
    void. The client declares its capture rate as `?rate=`; 8000 (mu-law's
    native rate) is the default and 16000/24000/32000/44100/48000 are also
    accepted, because a browser `AudioContext` may decline the rate the page
    asked for and impose the hardware one - iOS Safari commonly forces 48000.
    Anything else is refused with 400 rather than guessed at. The server
    answers with one hello text frame (`{"ok":1,"codec":"pcmu","rate":N}`),
    which turns "no audio" into a diagnosable state on the browser side.
  - **Gated twice, and off both times by default.** At build time by
    `USE_BC_WS` / `BR2_PACKAGE_TIMPS_BC_WS`, which implies `USE_BACKCHANNEL`
    and `USE_CONTROL` and *requires* `USE_TLS`. The control endpoint is a
    hard dependency for the auth story above: the whole token path
    (`http_header`/`http_check_token`/`http_cors` and the `tok_ok` that
    unlocks the global gate) compiles only under `USE_CONTROL`, so without it
    `/talk` still builds but 401s every browser on a camera that has
    credentials. TLS is an explicit `$(error)` rather than a silent implication
    because it needs a library that may be absent, and because
    `getUserMedia()` is refused outside a secure context - a plaintext build
    could never be fed by a browser at all, which is also why `/talk` answers
    426 on a plaintext listener instead of upgrading a connection that cannot
    work. At runtime by `audio.talk_ws` (default 0, restart-required, same
    class as `backchannel` itself): this is a path from a visitor's
    microphone to the camera's speaker, so it is opt-in twice.
  - `GET /control` reports `caps.backchannel.talk_ws`, a second flag on the
    existing `backchannel` entry rather than a new one - `/talk` is not a
    separate feature, it is another way into this one. Like `available` it
    folds compile-time and boot-time state into a single number ("httpd would
    serve `/talk` right now"), so a UI can hide its talk button on one test.
  - Live-verified on a T31 camera: 18/18 `timps-qa.sh` section 2e PASS
    (handshake, auth gate, mask enforcement, real mu-law frames, clean
    `bc_release()` teardown) and a clean overnight syslog across 9 real
    sessions with zero dropped frames. `scripts/talk-ws.py` is a standalone
    client that speaks the protocol without a browser (`--secs` streams
    mu-law silence, `--unmasked`/`--method`/`--rate` exercise the refusal
    paths) and prints machine-greppable result lines for the QA script.

- **`timps-qa.sh` now version-checks the motors daemon too** (`motors
  --version`), the same stale-flash check it already ran against `timpsd`.

### Fixed

- **A stable AE-meter clip now seeds both the day/night trend pair and the
  night reference** (`src/daynight.c`). On a board whose true dark rest state
  *is* a clip - 0 units of headroom, e.g. cam-07's T20 - both detection
  paths could get permanently stuck: `ref` refused to anchor from a clip at
  all (to keep a still-ramping boot sample from being read as a "dawn"), and
  the trend EMA pair was frozen while clipped. On a camera that rests at the
  rail nearly all night, neither ever fired and the only surviving detector
  was the 12 h heartbeat. Both now share one measurement: a clip counts as
  valid data once it has held stable (`stable_n`) for `DN_STABLE_MAX_MS` -
  past that bound it is the camera's rest state, not a transient. Below the
  bound nothing changes. Also, an unanchored `ref` no longer defers the
  heartbeat, which is how a permanently clipped meter managed to silence the
  one bound meant to survive every other failure mode. Live-verified on
  cam-07: `ref` anchors at the true 8171 dark baseline ~150 s after
  night entry instead of sitting at -1 all night, and a real light-on event
  fires the fast jump trigger (~20-25 s, IR-ratio confirmed) rather than only
  the 3-minute trend fallback. Corpus: 35/35 dn-scenarios pass, cost-neutral
  or better - one scenario drops from 16 forced probes to 2, now that the
  heartbeat's flat/moved check has a working reference to test against.

- **Build break with `USE_CONTROL=1 USE_DAYNIGHT=0`** (`src/daynight.c`,
  `src/daynight.h`). `daynight_request_probe()` was declared only inside the
  `USE_DAYNIGHT` guard, but `control.c`'s probe command - added after the
  `!USE_DAYNIGHT` stub section already existed - calls it under `USE_CONTROL`
  alone. `BR2_PACKAGE_TIMPS_DAYNIGHT` is user-deselectable while
  `TIMPS_CONTROL` defaults on, so the combination is reachable from
  menuconfig, not merely theoretical; found by an automated
  flag-completeness audit. The declaration moves below the `#endif` (matching
  the always-linkable status functions beside it) and gets a stub returning
  -1, which `control.c` already reports as "this build cannot probe".

## [1.9.5] - 2026-08-29

### Added

- **`timps-qa.sh --profile longrun` (section 15c): long-run reliability
  testing for RTSP, fMP4 and MJPEG concurrently**, not just RTSP. Sections
  15 (soak) and 15b (drift) only ever opened the RTSP main stream, so a
  degradation confined to the HTTP fMP4 or MJPEG serving path was
  unreachable no matter how long those ran. The new section holds one
  session per protocol open at once for a shared window (default 2h,
  `--longrun-dur`/`--longrun-seg`/`--longrun-protos`) and judges each on a
  protocol-appropriate trend: A/V drift + delivery pacing for RTSP/fMP4
  (sharing 15b's verdict ladder), frame-rate/gap/JPEG-validity for MJPEG
  (which has no audio track, so drift is reported N/A rather than silently
  skipped). Also fixes a `printf`-locale bug (`LC_NUMERIC` mis-formatting
  numbers under non-`C` locales), extends the shared decode-warning pattern
  to catch truncated/corrupt JPEG frames, and closes a vacuous-PASS gap
  where a session that never received data could still report success.

### Changed

- **HTTPS now shares the web UI's TLS certificate instead of presenting a
  second, different self-signed one** (`src/config.c`, `timps.conf.example`;
  the thingino side is `package/timps/files/S95timps` and
  `generate-tls-certs.sh`). The `http.tls_cert`/`http.tls_key` defaults move
  from `/etc/ssl/certs/httpd.crt` + `/etc/ssl/private/httpd.key` to
  `/etc/ssl/certs/timps.crt` + `/etc/ssl/private/timps.key`, and `S95timps`'
  `ensure_tls_certs()` now resolves them in priority order: an existing
  non-empty pair is left alone; otherwise, if the web UI's
  `/etc/ssl/certs/uhttpd.crt` + `/etc/ssl/private/uhttpd.key` exist and are
  non-empty, the configured paths are **symlinked** to them; only otherwise is
  a self-signed pair generated as before.

  Why this is a correctness fix and not a tidy-up: a browser records trust for
  a self-signed certificate per **origin**, i.e. scheme+host+**port**. The web
  UI on :443 earns that trust the first time someone clicks through the
  interstitial on a top-level navigation. timps on :8880 never can, because
  the preview reaches it from JavaScript - and Safari, iOS Safari in
  particular, offers **no** click-through for a `fetch()`/XHR failure. The
  page just reports `Load failed` with no recoverable action, which is exactly
  how this surfaced: an iPhone user enabled `http.https=1` and got a silent,
  generic stream error. Presenting the identical certificate on both ports
  makes the single trust decision cover both. Confirmed on a camera with
  `openssl s_client` against :443 and :8880 - matching SHA256 fingerprints.

  The old default was already *meant* to do this: its comment read "reuse
  thingino's httpd cert (mbedtls-certgen writes it here)", but nothing has
  written `/etc/ssl/certs/httpd.crt` since uhttpd replaced the old httpd, so
  the path quietly degraded into "timps' own certificate under a misleading
  name". The rename makes the generated file honest, and the resolution now
  lives in the init script because that is the only layer that knows whether
  a given image ships a web UI at all - `config.c` cannot: a headless build
  has no `uhttpd.crt`, so hardcoding that path as the compiled-in default
  would leave those cameras with no certificate and no HTTPS listener. A
  symlink rather than a copy, because `S02ssl` regenerates uhttpd's cert
  whenever it goes missing (after a flash, for instance) and a one-time copy
  would silently go stale and desynchronise the two ports again.

  Note for anyone who set `http.tls_cert` by hand: nothing changes while that
  file exists. Only a *missing* configured cert now resolves to the web UI's,
  and that is logged (`TLS: sharing the web UI certificate ...`) rather than
  done silently.

- **OSD TrueType rasterization: 39% less CPU per render, measured on a T31
  camera** (`src/hal/msttf.c`). Two independent changes to the glyph
  rasterizer that re-draws every OSD text item from scratch, once a second,
  per stream:
  - The innermost scanline-fill loop (contour segments x supersampled
    scanlines x glyph rows, the hottest loop in the file) indexed the far
    end of each edge as `p[(j+1) % pl->n]`. It now starts on the closing
    edge and carries the previous point forward, which drops both the
    per-segment integer division and one of the two point loads. Same edges
    in the same orientation, only rotated by one, and the crossings are
    sorted immediately afterwards, so the output is **bit-identical** -
    verified as such over 1920 renders (4 fonts x 8 strings incl. full
    ASCII x pixel_h 8/12/16/20/24/32/48/64/96/128 x supersample 1/2/4 x
    outline on/off), byte-for-byte equal to the old code. On a T31 camera a
    32px clock string went 6.50 -> 5.51 ms (-15%). Note for the next person
    who reads this loop: the obvious alternative, replacing the `%` with an
    `if (jn == n) jn = 0` branch, measured ~5% *slower* than the modulo on
    that T31 (6.50 -> 6.83 ms) even though it is 31% faster on a desktop -
    the divider overlaps the surrounding float work there, the branch does
    not. Host timings do not decide this one.
  - `quad()` emitted a fixed 8 line segments per quadratic bezier no matter
    how large the glyph was on screen, which over-tessellates the 12px
    sub-stream OSD and under-tessellates a 128px one. Since the control
    points reach it already in device pixels, it now solves the
    uniform-subdivision error bound `|a-2c+b| / (8n^2) <= 0.02px` for the
    segment count directly (clamped to 2..16). That tolerance is 1/25th of
    a supersample cell at the default `osd.supersample=2`. Not bit-exact by
    construction; measured against a 64-segments-per-curve reference
    rendering, the new flattening changes 0.6% of ink pixels versus the old
    fixed 8 (max delta one supersample step, i.e. 64/255 alpha, no pixel
    changed inside a glyph body, total alpha mass -0.05%), and at 96-128px
    it is *closer* to the reference than the fixed 8 was. T31: 5.51 ->
    3.95 ms for the same 32px clock string; 6.50 -> 3.95 ms for both
    changes together (-39%), and -25% over a full 8-string/10-size sweep.
    Host x86-64: 0.52 -> 0.20 ms (-62%).
  - Consequence for the opt-in autohinter (`USE_OSD_HINTING`, compiled in
    on several fleet cameras and on by default there via `osd.hinting`):
    it used a fixed 2px edge-length gate to tell real stems from
    flattened-bezier chords, which only worked while chords were short.
    That assumption was already breaking above ~50px with the fixed 8
    segments (a chord is ~0.04*pixel_h long there), where the snapper was
    chunking up round glyphs, and adaptive stepping makes chords longer
    still. Contour points now carry a flag marking the ones `quad()`
    emitted, so the hinter skips chord edges exactly, at any size, and the
    2px gate goes back to filtering only tiny serif nubs - hinted output at
    the sizes this hinter was tuned for (<=12px) is unchanged in its
    stem snapping, and at 96/128px it is much closer to an ideal hinted
    rendering than before (pixels off by more than one supersample step:
    1056/2485 -> 172/193).
  - Cost: `msttf.o` `.text` +244 B (+264 B with hinting compiled in),
    `timpsd` `.text` 993786 -> 994084 B on T31, i.e. +0.03%. Checked with
    ASan/UBSan/LeakSan over the whole render matrix plus six
    byte-corrupted fonts, hinting on and off.

- **`/events` `stats` push now skips ticks where nothing actually changed**
  (`src/mp4/httpd.c`). Previously it re-sent every enabled stream's
  subs/fps/kbps/dims/codec/drop-counters on every `events.stats_ms` tick
  unconditionally - unlike the `motion`/`daynight` events beside it, which
  already only push on a real change. Split the old single `stats_json()`
  into `stats_collect()`/`stats_render_json()`/`stats_changed()` so the SSE
  loop can compare against the last-sent snapshot before paying for the
  `snprintf`+emit: subs/dims/codec/drop counters are exact-match (a drop
  bump means a client's link is actively struggling, worth reporting
  immediately rather than up to `events.stats_ms` late), fps/kbps get a
  noise threshold (0.1fps / 5%) so measurement jitter alone doesn't trigger
  a push. `uptime_s` is deliberately excluded from the comparison - it
  changes every tick by definition. A connection that opens still gets an
  immediate baseline push; an idle, unchanging stream now sends one instead
  of one every 2s.

- **The per-frame keyframe test no longer scans the whole access unit**
  (`src/hal/hal_ingenic.c`, `src/codec/vparam.c`). `au_is_key()` ran on the
  video producer thread for every encoded frame of every stream and walked
  the AU to its end whenever it found no IDR NAL - i.e. for the ~96% of
  frames that are P-frames, it read the entire frame just to answer "no".
  It now walks start codes and stops at the FIRST VCL NAL: an access unit
  carries exactly one coded picture, so all of its slices agree on
  IDR-/IRAP-ness, and the parameter-set/SEI/AUD NALs that may precede them
  are a few dozen bytes. Same answer, a couple of dozen bytes read instead
  of up to 1 MB. `vparam_update()` gets the matching treatment on the
  keyframe path: it stops once the access unit has supplied the complete
  set (VPS+)SPS+PPS instead of walking the several-hundred-KB IDR slice
  behind them - and it does that while `hub_prepare_locked()` holds the
  source lock that subscribe/unsubscribe and the `/events` stats tick also
  contend for. An AU that carries no parameter sets, or refreshes only part
  of the set, is still scanned to the end exactly as before.

  Deliberately NOT taken from `IMPEncoderPack`'s own NAL-type field, which
  every vendored SDK header does expose (`nalType.h264NalType`/`h265NalType`
  on T31/C100/T40/T41, `dataType.h264Type`/`h265Type` on T20/T21/T23/T30,
  with T20's union missing the H.265 arm entirely): the field describes a
  libimp bitstream *section*, which is not guaranteed to be one NAL, so
  believing it would trade a per-SoC-verifiable byte test for an unverified
  per-libimp-version assumption - and the SW-rotate path
  (`IMP_Encoder_YuvEncode`) has no pack array at all. With the early exit
  there is nothing measurable left to win. `+160 B` .text on T31/`-Os`.

- **Recording's free-space prune now walks the records tree ONCE per
  rotation instead of once per deleted file** (`src/record.c`). A card that
  has reached `record.min_free_mb` - the steady state of continuous
  recording, not an edge case - made every single `seg_open()` enter the
  prune loop, and each iteration did a full recursive
  `opendir`/`readdir`/`lstat` sweep of the whole tree just to identify the
  one oldest file, unlinked it, then swept the entire tree again for the
  next victim. With thousands of segments on the card that is seconds of
  synchronous I/O inside `seg_open()`, while encoded frames pile into the
  record fanqueue - so the cost was not confined to recording: an overflow
  there drops a keyframe and re-requests an IDR on the shared encoder, which
  every RTSP and SRT viewer pays for. `find_oldest()` is replaced by
  `collect_oldest()`, which gathers the 32 oldest files in one walk into a
  bounded insertion-sorted array; `prune_free()` unlinks from that list and
  re-checks `statvfs` between each unlink, stopping the moment there is
  enough space, and only re-walks in the rare case the batch is exhausted
  and the card is still short. A batch covers a normal rotation many times
  over, so the steady state is now one walk per rotation. Deliberately not
  keyed on the day/hour directory buckets that `record.name` produces by
  default: that pattern is runtime-mutable via `/control`, so a
  layout-agnostic oldest-by-mtime scan stays correct for a flat or
  custom-strftime naming scheme too.

- **Timelapse retention pruning is rate-limited to hourly** (`src/timelapse.c`).
  `prune()` ran after *every* successful shot, recursively `lstat`-ing every
  kept JPEG under the timelapse tree - at a 10 s interval and a multi-day
  `keep_days` that is a full-tree walk six times a minute, forever, to
  re-evaluate a cutoff whose granularity is days. It kept the SD card busy
  around the clock for no benefit, which also defeats the point of the
  just-in-time frame grab that otherwise leaves the pipeline idle between
  shots. A monotonic (`ms_now_us`) guard now skips the walk unless an hour
  has passed - still ~24x finer than the cutoff actually moves. The guard
  starts unset so the first shot after a start/restart prunes immediately,
  which is the one moment the backlog can be arbitrarily old.

- **`timps.conf.example`'s OSD section brought back in sync with the actual
  compiled default** (`timps.conf.example`, `src/config.c`). The shipped
  example bundled `{hostname}` into the same item as the live clock (forcing
  an unchanging value to re-rasterize every second alongside it) and had no
  `{uptime}`/logo entries at all - `config_defaults()` has set the intended
  time / hostname / uptime / logo 4-item layout (`src/config.c:307-336`,
  added 2026-07-11) as the real default all along; the example file had just
  drifted from it. Re-derived the example's `osd0.*`/`osd1.0.*` block from
  that function so both agree byte-for-byte (10px margins, same
  `/usr/share/images/thingino_100x30.bgra` - installed fleet-wide by the
  `thingino-logo` package, confirmed present in every camera profile's build
  output, not a timps-specific asset). Also lowered the `font_size` clamp
  256->128 (`src/config.c`): a 255-char item (the `txt[]` cap) at 256px could
  still transiently allocate a ~14 MB rasterizer canvas inside one
  `msttf_render()` call before `refresh_text()` discarded it for exceeding
  the frame - no legitimate OSD text needs to be that tall, and 128 keeps the
  worst case a quarter of that.

- **TCP-interleaved RTSP now batches a whole access unit into one
  `sendmsg()`** (`src/rtsp/rtsp.c`). The UDP path has batched into `sendmmsg`
  since P3; TCP was left at one `net_sendmsg_all()` per RTP packet, so a
  200 KB IDR fragmented into ~170 FU-A packets was ~170 syscalls serialized
  on that client's thread - the transport ffmpeg/Frigate/go2rtc default to.
  A byte stream needs no per-packet framing beyond the 4-byte `'$'` prefix,
  so the same `rtp_batch` now stages `{prefix + RTP header}` (one iovec, one
  segment, as before) plus a payload iovec pointing into the access unit, and
  the play loop's existing flush barrier pushes up to `RTP_BATCH_N` packets
  per `sendmsg()`. Measured on the host sim with a 1080p/6 Mbit source over
  RTSP/TCP: 3498 -> 346 `sendmsg` calls for a 5 s session. The zero-copy
  payload-lifetime contract is unchanged (`rtp_out_fn`, rtp.h) - the barrier
  that already covered the UDP batch covers this one by construction, and
  `sink_discard()` drops staged pointers on the error path. An interleaved
  RTCP packet flushes the batch before it is written rather than being
  staged, so it can never jump ahead of RTP bytes already queued on the
  stream. RTSPS sinks get no batch and keep one TLS record per packet:
  mbedTLS has no scatter/gather write. (Superseded in 1.9.28 above: RTSPS
  video is now copied into 16 KB staged TLS writes, trading the memcpy for
  far fewer records and `send()`s.)

- **The RTCP liveness drain is throttled to 1 Hz instead of running per
  media frame** (`src/rtsp/rtsp.c`). Every UDP-transport session did a
  non-blocking `recvfrom()` on both RTCP sockets on every iteration of the
  stream loop - ~50/s on a 25 fps video+audio session, essentially all of
  them `EAGAIN` - to feed `last_act_us`, whose reaping threshold is 120 s
  and whose real input (the peer's receiver reports) arrives every few
  seconds at most. Gated on the loop's existing `now` snapshot, matching the
  P-04 control-poll throttle a few lines above; the socket buffers hold
  whatever accumulates between drains. 6 s UDP session on the sim: 511 -> 137
  `recvfrom`, of which 486 -> 112 were `EAGAIN`.

- **The fMP4 mux no longer copies every video access unit twice** (`src/mp4/
  fmp4.c`). `trun` has to record the sample length before any `mdat` byte is
  written, which is why `fmp4_video_fragment()` built the whole AVCC sample
  in a per-thread scratch `ms_buf` and then copied it again into the caller's
  fragment buffer - once per client per frame, plus once for the recorder.
  The Annex-B walk now *indexes* the AU's NALs (offset+length, skipping
  parameter sets) in the single pass it already had to make, which yields
  both the total length for `trun` and the pointers the `mdat` body is then
  written from - straight into `out`. `fragment()` is split into
  `fragment_head()` (moof + the mdat box header, byte-for-byte unchanged) and
  the body write; the audio path keeps the old contiguous-sample signature as
  a thin wrapper. Deliberately NOT done as a length-only pre-pass:
  `nal_iter`/`find_start` is a byte-at-a-time start-code scan, so a second
  walk of a 200 KB IDR would have cost more than the word-wise `memcpy` it
  saved - indexing is what makes one pass enough. Also removes the
  `pthread_key` scratch machinery entirely, i.e. one frame-sized persistent
  buffer per fMP4 client thread and per recorder. An AU with more than
  `FMP4_NAL_IDX` (32) non-parameter-set NALs falls back to re-scanning via
  the old `annexb_to_sample()`. Verified byte-identical against the previous
  implementation on three H.264 sources, with the index cap forced to 2 to
  exercise the fallback as well.

- **MJPEG sends one frame in one syscall instead of three**
  (`src/mp4/httpd.c`). The part header, the JPEG body and the boundary
  delimiter were three separate `csend()`s - and with `TCP_NODELAY` set,
  three TCP segments - for every frame. A new `csendv()` wraps
  `net_sendmsg_all()` for the plain path (the HTTPS path keeps the sequential
  writes: mbedTLS has no gather write, and it is not the per-frame-cost
  case). `http_send_ex()` and `snapshot_jpg()`, the same header+body shape at
  much lower frequency, use it too. Wire output is byte-identical, boundary
  framing included.

- **`jpeg_thread` releases the IMP encoder stream before the snapshot file
  write, not after** (`src/hal/hal_ingenic.c`). Order was `GetStream` ->
  assemble into the pooled packet -> `fopen`/`fwrite`/`fclose`/`rename` the
  snapshot JPEG -> publish -> `ReleaseStream`, so a card doing wear-levelling
  (hundreds of ms, occasionally seconds) held one of the encoder's stream
  buffers checked out for the whole stall, with the next frame having nowhere
  to land. `enc_assemble_packs()` has already copied every pack into
  `pk->data` by then and nothing after that point reads `st`, so the release
  simply moves up.

- **The SRT TS mux stops copying payload a byte at a time, and builds each
  packet straight into the send batch** (`src/srt.c`). `send_pes()` filled
  the PES header and payload into its 188-byte packet with three scalar
  `while` loops, then `ts_send()` `memcpy`'d that stack buffer into
  `m->batch` - so every byte of every access unit went through a per-byte
  loop and then a second copy. The loops become `memcpy`/`memcpy`/`memset`,
  and `ts_slot()`/`ts_commit()` let `send_pes()` write directly into the next
  free batch slot (the PSI writers keep `ts_send()`: they build their packet
  before they know it will be sent). Output verified bit-identical to the
  previous mux across 16 payload sizes spanning the 188- and 1316-byte
  boundaries, video (with PCR + random-access adaptation field) and audio.

- **`GET /control` no longer walks the sounds directory on every request**
  (`src/control.c`, `USE_PLAY` builds). Building `caps.play.sounds` meant an
  `opendir`/`readdir` walk plus one `stat()` per candidate - up to
  `SOUNDS_LIST_MAX` (96) of them - on every single GET *and* every `/events`
  snapshot, for a directory that ships with the firmware image and
  essentially never changes at runtime. The rendered list is cached and
  rebuilt only when `SOUNDS_DIR`'s own mtime moves (one `stat()` on the
  directory, not on its contents). Guarded by its own mutex because the
  callers are concurrent httpd worker threads, and held across the append so
  the buffer cannot be reallocated under a reader. Directory mtime has 1 s
  granularity, so a file dropped in during the same second as a build can be
  missed until the next change - immaterial for a picker list, and the `play`
  POST re-validates the chosen name against the real directory anyway.

  Size: `+201 B` .text / `-12 B` .data / `-16 B` .bss on the default T31
  `-Os` build for all of the above (`+280 B` .text and `+48 B` .bss more in a
  `USE_PLAY` build, `+50 B` .text for `srt.c`). Heap moves the other way: TCP
  RTSP clients gain a ~1.1 KB batch each, while every fMP4 client thread and
  the recorder lose a frame-sized (up to a few hundred KB) scratch buffer.

- **TLS listeners now offer session resumption via RFC 5077 tickets**
  (`src/tls.c`, `USE_TLS` builds). Every HTTPS/RTSPS connection previously
  paid for a full handshake - an RSA/ECDHE signature on a 1 GHz MIPS core -
  even when the same browser reconnected seconds later, which the WebUI does
  constantly. `ms_tls_ctx_new()` now sets up an `mbedtls_ssl_ticket_context`
  (AES-256-GCM) fed by the DRBG the context already seeds, and hands its
  write/parse callbacks to the config; httpd's HTTPS listener and rtsp's
  RTSPS listener each build their own `ms_tls_ctx`, so they keep their
  separate ticket keys rather than sharing one.

  Tickets only - deliberately not `mbedtls_ssl_conf_session_cache()`, whose
  `f_get_cache` hook mbedTLS 3.6 references only from `ssl_tls12_server.c`:
  this build's `PRESET_DEFAULT` reaches TLS 1.3, where every current browser
  lands and where the cache does nothing. Server-side wiring is
  `mbedtls_ssl_conf_session_tickets_cb()`; `mbedtls_ssl_conf_session_tickets()`
  is the client-only, TLS-1.2-only knob and is not used here.

  The ticket key lifetime is a real 12 h (`MS_TLS_TICKET_LIFETIME`), never 0:
  mbedTLS rotates the ticket key only when the lifetime is non-zero, so 0
  would pin one key for the whole uptime of a camera that runs for months,
  and a single key compromise would then retroactively decrypt every session
  ever resumed under it. 12 h keeps that window short while still covering a
  WebUI session, and stays well under the 7 days TLS 1.3 allows. Note that a
  *resumed* session is not forward-secret for the life of the ticket key
  (full handshakes keep their ECDHE forward secrecy either way) - now stated
  in `timps.conf.example`'s TLS section, since it is a user-visible property
  and not just an implementation detail.

  All of it sits behind `MBEDTLS_SSL_SESSION_TICKETS && MBEDTLS_SSL_TICKET_C`,
  so an mbedTLS trimmed for flash still compiles and simply runs without
  resumption, and a runtime `mbedtls_ssl_ticket_setup()` failure warns and
  keeps the listener rather than killing it. `mbedtls_ssl_ticket_free()` runs
  after the config (which points at the ticket context) and before the DRBG
  (which the ticket context points at). `+208 B` .text in `tls.o` on the T31
  `-Os` cross build, byte-identical to before with tickets compiled out.

- **One clock read per published frame instead of three** (`src/hub.c`,
  `src/hub.h`, `src/hal/hal_ingenic.c`, `src/hal/hal_sim.c`). There is no vDSO
  on this target, so every `ms_now_us()` is a real `clock_gettime` syscall -
  and the publish path made three of them for what is, to microseconds, one
  instant: the producer took one for `pts_sanitize()`, `hub_publish*()` took
  another for the packet's `enq_us` stamp, and `hub_prepare_locked()` took a
  third *while holding the source lock* that subscribe/unsubscribe and the
  `/events` stats tick contend for. `hub_publish()`/`hub_publish_take()` now
  take the producer's reading as a `now_us` argument and thread it through,
  so each published access unit costs exactly the one syscall its producer
  already had to make. Applies to the audio publish path too, which had the
  same three-deep pattern in each of its AAC/Opus/G.711 branches. The same
  fix in `src/srt.c`'s `stream_run()`: one reading per loop iteration now
  serves the link-stats tick, the encoder-stall bound, the arrival stamp and
  the PAT/PMT cadence, instead of three per received packet - and it is read
  *after* the pop, so it is the arrival instant rather than one that predates
  a wait of up to 200 ms.

- **The per-client fanqueue is locked once per frame, not four or five
  times** (`src/fanqueue.c`, `src/fanqueue.h`, `src/rtsp/rtsp.c`,
  `src/mp4/httpd.c`). Both streaming loops asked their queue a series of
  one-line questions immediately around every `fanqueue_pop()` - is it
  closed, did an overflow lose a keyframe, did it lose any packet, how deep
  is the backlog - and each was its own lock/unlock cycle on the very mutex
  the producer thread contends for on every push. New `fanqueue_pop_ex()`
  answers all of them inside the pop's own critical section and hands back an
  `fq_status`. The overflow flags are read-and-cleared exactly as their
  `take_*` functions did, but ONLY on a pop that returns a packet: an
  overflow always leaves its packet queued behind it, so the flags travel
  with that packet and a timed-out pop cannot swallow a signal it has no
  packet to deliver alongside. `dropped_audio` is deliberately left out - its
  read-and-clear timing is what lets `httpd.c` tell a real mute apart from a
  congestion eviction (2026-08-22, cam-01), and folding it in would have
  cleared it on every pop and re-broken exactly that. Both loops also stopped
  needing a second clock read: the iteration's `now` is now taken after the
  pop, which is where the trace's `t_pop` wanted it anyway.

- **`fanqueue_push()` only signals the condvar when the queue was empty**
  (`src/fanqueue.c`). Single consumer, so a waiter can only be parked when
  the queue is empty; once a client has any backlog at all - which is
  precisely the state a struggling client sits in - every push was paying for
  a `pthread_cond_signal()` that could not wake anybody. `fanqueue_close()`
  still broadcasts unconditionally.

- **`pkt_pool_get()` no longer copies the previous frame when it grows a
  pooled buffer** (`src/frame.c`). The borrow starts at `len == 0`, so the
  old contents are the last frame's bytes - which the caller is about to
  overwrite and nobody will read - yet `realloc()` faithfully copied them on
  every grow (the ~1/GOP oversized IDR). `free()` + `malloc()` skips the copy
  and lets the allocator pick a better-fitting chunk instead of having to
  extend or move this one.

- **Audio frames are encoded straight into a pooled hub packet**
  (`src/hal/hal_ingenic.c`). Video and JPEG have used
  `hub_pkt_get()` + encode-in-place + `hub_publish_take()` since P-01; audio
  was still on the old `pkt_new()` path, encoding into a `__thread` scratch
  buffer and then paying a `malloc` plus a full-frame copy out of it, per
  frame, forever. All three encoder branches (faac, Opus, G.711) now take the
  pooled buffer as their output target directly; a borrow that yields no
  frame (faac priming, an encoder error, OOM) is handed back with
  `pkt_unref()`. Small in bytes - 320 B to 1.5 KB at 25-50 frames/s - but it
  also retires the 8 KB AAC and 4 KB Opus scratch buffers, dropping the audio
  worker's thread-local footprint by ~12 KB.

- **`ms_buf_reset()` stopped realloc-ing the recorder's fragment buffer down
  and back up once per GOP** (`src/util.c`, `src/util.h`). The shrink-back
  exists to release a ONE-OFF outlier, but it fired the instant a single
  payload fit under the cap again - so a stream whose payloads *routinely*
  exceed it paid a shrink-realloc plus a grow-realloc every time one arrived.
  At 4-6 Mbit with a 2 s GOP that is every IDR fragment against the 256 KB
  cap `record.c` and the fMP4 client loop in `mp4/httpd.c` both pass: a
  realloc pair per GOP, per recorder and per fMP4 client, for the life of the
  process. The capacity is now handed back only after `MS_BUF_SHRINK_RUN`
  (64) consecutive resets have stayed under the cap - i.e. the big payload
  really was the exception and not the shape of this stream. A genuine
  outlier is still released, a couple of seconds later; the memory bound is
  unchanged.

- **T23 software rotation: the inner loop no longer recomputes a destination
  index per byte** (`src/hal/nv12_rot.c`). This is the highest-frequency loop
  in the daemon when it runs - ~21 MB/s of plane bytes at 720p15 - and each
  byte cost a direction ternary, a multiply and an add to locate its
  destination. `x` enters that index only through the `x*dw` /`(sw-1-x)*dw`
  term, so within a source row the destination advances by a CONSTANT `±dw`
  elements: the whole computation collapses to one pointer add, and the
  1-byte (Y) versus 2-byte (CbCr pair) test is hoisted out of the innermost
  loop with it. Verified byte-for-byte against the previous implementation
  over both directions at 12 frame geometries, including odd and
  smaller-than-a-tile ones.

- **OSD templates without a `%` skip the whole time-formatting stage**
  (`src/hal/osd_vars.c`). `osd_expand()` ran the strftime whitelist pass plus
  `localtime_r()`+`strftime()` unconditionally - once per OSD item, per
  refresh tick - including for pure `{var}` templates and static labels that
  contain no strftime directive at all. It now copies through and returns as
  soon as stage 1 comes out without a `%`. A `{var}` whose *value* contains a
  `%` still goes through the whitelist exactly as before.

- **The day/night ISP scrape parses prefix-anchored, stops when it has
  everything, and remembers which `/proc` path works** (`src/daynight.c`).
  This loop runs every `daynight.interval_ms` forever - ~43,000 times a day
  at the 2 s default - and did three avoidable things on every pass.

  It matched each of its nine fields with `strstr()` (scan the whole line for
  the prefix, anywhere) and then re-matched the same prefix with `sscanf()`
  to extract the value. The dump's value lines all start at column 0 and the
  `sscanf` formats were anchored there anyway - a scanf literal only ever
  matches at the current position - so an indented line already yielded
  nothing despite `strstr()` matching it. One `strncmp()` plus `strtol()`
  therefore accepts exactly the same lines for one comparison instead of two
  scans, with `strtol`'s "no number there -> leave the target alone" rule
  preserving the `-1` absent-markers. The `MAX ...` prefixes keep their place
  ahead of the plain ones they contain. Verified against the old chain on 12
  dumps: the two real fleet layouts (T31/T23 `isp-m0`, T20 `isp_info`), the
  replay harness's, and the empty/garbage/indented/duplicate-substring edge
  cases - identical field-for-field. The loop also stops once all nine fields
  have been supplied rather than reading out the rest of the register dump.

  And on a T20 the *first* `fopen()` was guaranteed to fail: `isp-m0` does
  not exist in that SDK and never will, so the configured-path-then-fallback
  probe order cost one ENOENT syscall pair on every single tick of those
  cameras' lives. The working path is now remembered and tried first, with
  the configured one re-probed whenever the cached path stops opening and
  once every `DN_ISP_REPROBE_TICKS` (~5 min) regardless - so "the configured
  path came back", or was corrected via `/control`, is still picked up.

- **Schedule mode computes sunrise/sunset once a day, not once every 2 s**
  (`src/daynight.c`). `mode=schedule` with a lat/lon calendar ran the full
  sunrise equation on every tick: `gmtime_r` plus ~10 double-precision libm
  calls (`sin`/`cos`/`asin`/`acos`/`fmod`) on a soft-float SoC, ~43,000 times
  a day, to re-derive two instants that are constant for the whole UTC day by
  construction. `dn_sun_times()` now memoizes on `(UTC day, lat, lon)`, so a
  coordinate change via `/control` still takes effect on the next tick, while
  the sunrise/sunset OFFSETS are applied by the callers afterwards and need
  no invalidation at all. Two slots, because `dn_secs_to_dawn()` asks for
  today and tomorrow within one call and one slot would thrash between them.
  Verified identical (return value and both instants) against the uncached
  form over 400 consecutive days at six locations including polar day and
  polar night, with the today/tomorrow interleave. The `HH:MM` window mode's
  per-tick `sscanf` was left alone: its cache key would be the config string
  itself, and comparing that costs about what parsing it does.

- **Backchannel resampling dropped its per-sample floating-point divide**
  (`src/codec/resample.c`). `ms_resample()` computed `pos = i / ratio` for
  every output sample - a soft-float divide per sample on the two-way-talk
  path. It now walks a fixed-point cursor with one add per sample. Q32, not
  Q16: the step is truncated so its error accumulates across the call, and at
  Q16 a 3x upsample of a full 16 K-sample buffer walks off by ~0.1 sample,
  which is visible against the reference; Q32 puts that at 1e-5 samples.
  Measured against the old double implementation across 8/16/44.1/48 kHz
  conversions in both directions: identical sample counts, maximum deviation
  2 LSB out of ±32768 (~-84 dBFS), which is the truncate-toward-zero versus
  floor rounding difference and not error.

  Sizes for all of the above, T31 `-Os` cross build, `.text` per object:
  `daynight.c +656 B` (the inlined constant-prefix `strncmp`s are bigger than
  the `strstr` calls they replace, and the sun memo adds a lookup),
  `fanqueue.c +116 B`, `osd_vars.c +52 B`, `util.c +48 B`, `nv12_rot.c +32 B`,
  `resample.c +20 B`, `hub.c +4 B`, `frame.c ±0`, against `hal_ingenic.c
  -48 B`, `httpd.c -40 B` and `rtsp.c -36 B` - `+804 B` net. `srt.c` is not
  in that count (its build needs libsrt headers); its change is a few
  removed calls.

### Fixed

- **HTTP connection cap: a TLS listener no longer answers "busy" in
  plaintext** (`src/mp4/httpd.c`, `accept_thread()`). The
  `http_max_clients` check runs before the TLS handshake - deliberately, so
  that turning a client away costs nothing - but it then wrote a plaintext
  `HTTP/1.1 503 Service Unavailable` onto a socket whose peer had just sent a
  ClientHello and was waiting for a ServerHello. To a TLS client that is not
  a status line at all, just a malformed record, so the connection aborts as
  a TLS error. Two consequences, both observed on a live camera with
  `http.https=1`: the browser cannot distinguish "camera is busy, retry
  shortly" from "TLS is broken", and the preview page's own
  `res.status >= 500 -> retry with backoff` handling never fires, because no
  parseable status ever arrives. The 503 is now sent only when the listener
  is actually plaintext; a TLS listener closes the connection instead. A bare
  close is still a blunt signal, but it is an honest transport-level refusal
  rather than a protocol violation that masquerades as a TLS fault - sending
  a real 503 inside TLS would mean completing a handshake purely to say
  "busy", spending the CPU and the slot the cap exists to protect.

- **TLS: handshake-failure warnings said the opposite of what the common
  case means, and never named the peer** (`src/tls.c`, `hs_fail_warn()`).
  Every non-noise handshake failure was logged as "rejected/expired cert or
  TLS config problem?", pointing the operator at the camera's own
  certificate and configuration. But the failure that dominates in practice,
  `MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE` (`-0x7780`), means the exact
  opposite: the *peer* sent *us* a fatal alert, i.e. the client refused our
  certificate and hung up, with nothing wrong on our side. On these cameras
  that is the ordinary consequence of the generated self-signed cert, whose
  SAN carries only the `.local` hostname - a browser reaching the camera by
  IP gets a name mismatch, and a certificate exception granted to the web UI
  on `:443` does not extend to timps on `:8880`, which is a separate origin.
  The message now distinguishes that case explicitly and says our config is
  not at fault, and both variants log the peer address (via `getpeername()`,
  no API change), so one browser tab without an exception can be told apart
  from a scanner. This wording had already sent one investigation down the
  wrong path.

- **fMP4: a transport stall longer than 10 s no longer desyncs audio from
  video for the rest of the connection** (`src/mp4/fmp4.c`,
  `pts_track_time()`). The video track's `tfdt` is a running sum of emitted
  sample durations, and each duration comes from the real PTS delta - but
  only while that delta is under a 10 s sanity clamp; beyond it the sample
  fell back to the *nominal* one-frame duration. Nothing then recovered the
  lost time, because a duration accumulator has no way to notice it is
  behind. So a delivery gap longer than the clamp - a weak-WiFi client whose
  `csend()` blocks while its fanqueue evicts, then `stream_mp4()`'s adaptive
  drop draining the backlog to the next keyframe - was silently subtracted
  from the video timeline *permanently*: every later frame stayed that much
  behind real time, while the audio track re-anchored to true capture time
  via the M2 branch two lines below and stayed correct. The two tracks
  ended up at a fixed A/V offset equal to the stall, for the whole
  remaining session, with no drift and no error anywhere - the shape that
  makes it look like a clean stream that is simply out of sync.
  Reproduced exactly against the real muxer: a 24 s gap yields a dead-flat
  +23.99 s skew (`cam-02`, 2 h `--profile longrun` on
  2026-08-28: ~0.03 s skew for 45 minutes, one WiFi stall, then 24.0 s flat
  for the remaining 65 minutes, `FAIL longrun fmp4 LEVEL/TREND`). RTSP over
  the same link at the same moment was unaffected, because RTP timestamps
  are absolute and simply resume in the right place - which is why only the
  fMP4 leg failed. The fix gives the video track the same re-anchor the
  audio track already had: a PTS delta the clamp rejects now falls through
  to the offset-from-shared-base branch instead of silently keeping
  `nominal`, so the timeline jumps forward once to true media time and
  lip-sync is preserved. The `off > dts + 2 * nominal` threshold keeps every
  normal frame on the continuous accumulator - the muxed byte stream is
  **bit-identical** for gaps of 0 - 9.99 s (verified byte-for-byte over 15
  gap sizes), and for a gap past the clamp only the resuming track's `tfdt`
  values change, with `tfdt` monotonicity intact on both tracks. Also
  applies to the SD recorder, which muxes through the same function. `-72 B`
  `.text` (`fmp4.o`, `-Os`, identical on T20/T23/T31/T40/C100).

- **A hung `daynight.switch_cmd`/`irprobe_cmd` no longer freezes day/night
  switching AND daemon shutdown** (`src/daynight.c`). Both board hooks are
  `fork()`+`execlp()`'d from the detection thread and were then reaped with a
  plain blocking `waitpid()`, so a script that never returns - stuck I2C, a
  script on a mount that stopped answering, a shell waiting on a pipe nobody
  writes - parked that thread inside the kernel forever. Day/night stopped
  switching, and because `daynight_stop()` `pthread_join()`s the same thread,
  so did shutdown: the daemon had to be killed. The new `dn_reap()` polls
  `waitpid(WNOHANG)` on the thread's own stop gate (the `ms_stopgate` idiom
  the sample loop already sleeps on, so a shutdown is noticed within one
  20 ms slice rather than at the deadline), `SIGKILL`s a hook still running
  after 10 s (`switch_cmd`) / 5 s (`irprobe_cmd`), and bounds the reap after
  that kill too - a child wedged in uninterruptible sleep survives `SIGKILL`,
  and waiting on it would be the same hang one step later, so it is
  abandoned with an ERROR line instead. When shutdown is already requested
  the deadline shortens to 1 s: long enough that a healthy script finishes
  the switch it started (verified - a fast hook still returns its real exit
  status during shutdown), short enough that a wedged one cannot hold the
  join. The cost on the normal path is up to one 20 ms poll slice per hook
  invocation, i.e. twice a day for `switch_cmd`.

- **`find_field()` no longer matches a key name inside a string VALUE**
  (`src/control.c`). Its sibling `find_obj()` has always skipped over string
  literals while brace-matching; `find_field()` swept the object's byte range
  with a raw `memcmp`, so the bytes of a member name occurring inside an
  earlier string value bound the lookup to that substring. A `/control` POST
  of `{"osd":{"0":{"text":"hi"x":999","x":10}}}` set `osd0.x` to **999**
  instead of 10 - the value came out of the middle of the text field. Only an
  authenticated client can reach it and it only misapplies that client's own
  request, but it is a real field-N-takes-field-M's-value bug. The scan now
  steps literal to literal and skips the contents of every one it does not
  match, the same discipline `find_obj()` uses. Well-formed JSON is
  unaffected either way (`\"` escapes never produced a raw match); the
  reachable case is the lenient parser's tolerance of unescaped quotes.

- **The `{ip}`/`{mac}`/`{net}` OSD placeholders no longer latch a failed
  interface probe for the rest of the session** (`src/hal/osd_vars.c`).
  `resolve()` cached the `getifaddrs()` result on the FIRST call and set the
  cache flag even when the probe failed - and on these cameras the first OSD
  tick routinely runs before DHCP has answered (no RTC, network comes up
  asynchronously). A camera that booted that way burned `{ip}`=`0.0.0.0`,
  plus a guessed `eth0` for `{mac}`/`{net}`, into its video until the next
  restart. Only a genuinely resolved interface is cached now; a failure keeps
  the fallback strings but stays unresolved and re-probes on the same ~1 s
  TTL the rest of the file's readers use (not per call - that is the cost the
  caching exists to avoid).

- **`osd_vars.c`'s shared caches are no longer written from two threads
  without synchronization** (`src/hal/osd_vars.c`). `g_fps`/`g_bitrate` and
  the `cached[]`/`last_us` pairs in `get_mac`/`get_uptime`/`get_net_tx`/
  `get_cpu`/`get_mem` are reached by imp_osd.c's OSD updater thread and, on
  T23 with software rotation, by one `sw_rot_thread` per rotated channel - a
  mixed config runs both at once. The `double`s are torn reads on 32-bit
  MIPS and the string caches could be read mid-`snprintf`. Worst case was one
  garbled OSD value for one tick rather than a crash, but it is UB. One
  file-local mutex now covers all of it; the protected regions are a string
  copy or a once-per-second `/proc` read and never call back out of the file,
  and `resolve()` copies the interface name out from under the lock before
  calling the `get_*()` helpers, so the lock can never be taken recursively.

- **`serve_player()` answers 500 instead of shipping a truncated player page
  as 200 OK** (`src/mp4/httpd.c`). Every other `snprintf` overflow guard in
  this file refuses; this one clamped `n` and sent the cut-off HTML as a
  success, which is a page severed mid-`<script>` and a dead `<video>` with
  no reason given. It now mirrors the `/control` JSON guard beside it. The
  rendered page is ~3.0 KB against the 4 KB buffer, so this is a tripwire for
  a future edit rather than a live failure.

- **`config_write_keys()` says so when it drops keys past its 64-key
  tracking array** (`src/config.c`). The clamp is unreachable from the only
  caller (`/control` batches at most `CTRL_MAX_CHG` = 48), but it was the one
  shape of persist failure that cannot be noticed: the values are live in
  `g_cfg` and read back correctly, and the loss only surfaces at the next
  restart. It now logs which key the tail starts at. The array is left at a
  fixed 64 - sizing it by `n` would put a caller-controlled allocation on a
  path that today has no caller able to reach it.

- **A fragmented G.711 packet records its own timestamp for the RTCP SR**
  (`src/rtsp/rtp.c`). The fragment loop stamped each RTP header with
  `ts + off` but handed `emit()` the base `ts`, so `last_rtp_ts` - which the
  Sender Report extrapolates from - lagged by up to one fragment offset.
  Unreachable today (a 320-byte G.711 frame never exceeds the MTU), fixed
  because it is a one-line correction to a value the SR depends on.

  Sizes, T31 `-Os` cross build, `.text` per object: `daynight.c +928 B`
  (`dn_reap()` plus its log strings), `osd_vars.c +416 B`, `config.c +156 B`,
  `control.c +80 B`, `httpd.c ±0`, `rtp.c ±0` - `+1580 B`, `+1.7 KB` in the
  linked binary.

## [1.9.3] - 2026-08-23

### Changed

- **Day/night boot now MEASURES before it decides, and asserts the answer on
  the board once** (`src/daynight.c`, `src/daynight.h`, `src/config.c`,
  `docs/wiki/Day-Night.md`, `docs/wiki/Configuration-Reference.md`). The old
  boot path committed the persisted `image.running_mode` to the ISP
  immediately and only *optionally* verified it afterwards, and it
  deliberately never ran `switch_cmd` at all. Two things were wrong with
  that. The persisted value has no bounded age - a camera that sat powered
  off for a year boots carrying a year-old opinion about the light - and
  because nothing forced a physical assertion, a boot that *confirmed* the
  persisted value left the board untouched. That is the 2026-08-22 IR/ircut
  desync: five fleet cameras rebooted after dark, adopted `night` in
  software, and spent the night with the IR LEDs off, because
  `/run/thingino/daynight_mode` is tmpfs, resets to `day` on every reboot,
  and is only ever written by an actual `daynight day|night` call that never
  came.

  Boot is now: wait for the AE to converge (unchanged bounds -
  `DN_BOOT_SETTLE_S`, `DN_STABLE_N`, hard-capped at `DN_STABLE_MAX_MS`), run
  **one ordinary probe** into the day pipeline - the same `dn_switch`, the
  same `DN_PROBE_SETTLE_S` verdict, the same ISP readback gate a runtime
  probe uses, no second measurement mechanism - read it against `day_gain`,
  and assert the answer. Cost, counted honestly: **one `switch_cmd`
  invocation when the answer is day** (the probe's own drive *is* the
  assertion) **and two when it is night**; on a board that comes up in its
  reset day position the first moves nothing and the second is the movement
  the camera actually needs. `daynight.boot_probe=0` now opts out of the
  *measurement* only - the persisted value is adopted, then still asserted on
  the board once - and a railed AE (0 units of reserve) overrides the opt-out
  exactly as before, except that with `boot_probe=1` the measurement *is* the
  real transition that re-tunes the meter, so the T23 railed-boot case is
  subsumed rather than special-cased.

  Three things the boot probe deliberately does NOT do, each of them a scar:
  it never takes the **silent** route (the ratio divides a lit reading by an
  unlit one, and at boot nothing has established that the illuminator was
  ever on - in a dark room that lands on "pegged, therefore night", the right
  mode with no assertion, which is precisely how the desync went unnoticed);
  it never arms the repeating **running_mode re-assert** (the re-assert
  re-drives whatever `image.running_mode` says, which at boot is still the
  persisted guess, and it would land `DN_REASSERT_MS` in - right on the boot
  verdict - which is the 2026-08 "switch to day overwritten twice, eight
  seconds apart" living-room incident verbatim); and it keeps its pre-probe
  level as the night-reference candidate rather than deferring the anchor to
  `DN_REF_DELAY_S`, because an anchor sampled 30 s after a boot can land
  inside a lighting transition - which is incident f8a7b21, and scenario 02
  reproduced it immediately when that was tried. For the same reason the boot
  probe charges `probe_min_gap_s` like any other probe: exempting it let the
  very next transient re-anchor the reference it had just set correctly.
  Post-boot transitions, their re-assert timers and their readback
  enforcement are untouched.

  If no usable exposure reading appears within `DN_STABLE_MAX_MS` of start-up
  there is nothing to measure: boot falls back to the persisted value, still
  asserts it on the board once, and says so with a `WRN`.

  Corpus (`scripts/dn-scenarios/`, `scripts/dn-replay.py`): every changed
  scenario carries a dated note saying what moved and why. Click budgets
  re-derived for the boot pair (19-23, 25-28); the two boot-probe log names
  updated (04, 07); and four scenarios genuinely retimed rather than
  re-budgeted, because a boot that always performs a real transition consumed
  the setup they depended on - 19 runs to t=780 so the darkness ratio verdict
  it asserts comes from the post-light-off heartbeat probe instead of from
  boot; 25 pins `probe_min_gap_s` at its 60 s floor so its light-on event is
  still reachable (it is not a scenario about rationing); 26 moves its phase-1
  `filter_cost` measurement from the boot silent probe to a runtime path-C
  probe, without which phase 2's projection branch was never reached and the
  scenario was quietly testing nothing; and 27's `isp_sticky` gained a `from`
  key plus an honestly dark pre-light day curve, because a stuck-from-boot ISP
  has its release edge eaten by the boot transition and the readback drama
  would have played out at t=24 instead of at the runtime probe the incident
  actually happened on. Full corpus: 28/28. Worth knowing before trusting a
  single run: `03-noisy-night` came back 6 switches against a budget of 5 on
  two consecutive runs - one of them a pre-change baseline - and 4 on the
  third, so it is flaky on harness timing rather than on this change.

### Fixed

- **A real restart can no longer strand the daemon dead on a start-stage
  encoder alloc failure** (`src/main.c`) - root cause of the 2026-08-22 T31
  fleet incident (5 of 12 cameras down after `--test-encoder`'s
  restore-restart, manual reboot needed). After `S95timps restart`, the
  previous instance's rmem carve-out (22 MB on the T31 boards) is not always
  released by the time the new instance runs: `wait_stop()` only proves the
  PID is gone, while the kernel-side ISP/encoder release lags (measured 4 s+
  after a *clean* teardown, longer/possibly never when the 3 s shutdown
  guillotine cut `g_hal->stop()` short). The bring-up handled this
  asymmetrically: `g_hal->init()` failures retried forever (backoff loop +
  the `IMP_System_Init` 5x1s retry), but a single `g_hal->start()` failure
  exited the process permanently - and on low-RAM T31 boards it is precisely
  start's big contiguous `Codec_Encode_Create` alloc that fails while
  init's small allocs squeak through. The QA evidence matches exactly: the
  five dead cameras were each observed minutes later still alive with 2
  threads/0 listeners (parked in the init retry loop), then gone for good
  (the one unguarded start-failure exit); cam-01 recovered because its
  pool drained before start ran. `start()` failure now unwinds via
  `g_hal->stop()` (safe: `ing_start`'s fail path already leaves no channels,
  and `ing_stop`/`imp_osd_stop` tolerate empty state) and re-enters the same
  retry loop. Additionally the shutdown path re-arms the hard-exit alarm
  right before `g_hal->stop()`, so the vendor IMP teardown always gets the
  full `MS_SHUTDOWN_ALARM_S` budget instead of whatever the recorder/server
  stops left over - shrinking the window in which a guillotined teardown
  leaves the pool dirty for the next instance in the first place.
  Hardware-verified same evening on cam-04: the daemon stayed
  alive and kept retrying instead of dying, though on that board the
  rmem carve-out needed a real reboot to actually clear rather than
  clearing on its own within ~9 minutes of retries - which is why the
  next entry adds a bound.
- **A `start()` failure loop that never clears no longer retries forever**
  (`src/main.c`) - discovered immediately by the hardware verification of
  the fix above: retrying every 60 s is only an improvement over dying if
  the retries eventually succeed, and on a board whose rmem genuinely will
  not clear without a reboot they do not. `start()` failures are now capped
  at `MS_STARTUP_MAX_START_FAILS` (10); past that the daemon logs clearly
  and exits, matching the existing `MS_VIDEO_WATCHDOG_MAX_RECOVERIES`
  convention in `hal_ingenic.c` (give up loudly, let a human/scheduler
  restart it, rather than spin forever looking alive while serving nothing).
  `init()` failures are unaffected and still retry forever - a
  misconfiguration is a different failure class, meant to wait for a human
  to fix the config rather than a bounded resource race.
- **Exhausting the start() retry budget now escalates to one real reboot
  before giving up** (`src/main.c`) - retries alone did not fix
  cam-04' incident, a real `reboot` did, every time this class of
  problem occurred tonight. A persistent marker file
  (`/etc/timps-startup-reboot.flag`, survives the reboot unlike anything in
  `/run`) makes the escalation exactly one-shot per incident: if the SAME
  problem is still failing after the reboot, the daemon gives up for good
  instead of rebooting again, so this cannot become a boot loop. The marker
  clears the moment `start()` next succeeds, so a later, unrelated incident
  gets its own fresh attempt. Hardware-verified on cam-04 by
  deliberately reproducing the stuck state again: counted 1/10 through
  9/10 over ~8 minutes, escalated to a real reboot at attempt 10, back to
  serving within ~15s with no manual intervention, marker file cleared.

### Added

- **GET /control now reports the rate-control attrs the encoder ACTUALLY
  holds** (`src/hal/hal.h`, `src/hal/hal_ingenic.c`, `src/control.c`): each
  `encoder.<n>` status object gains an `rc` sub-object read live via
  `IMP_Encoder_GetChnAttrRcMode` - per channel, read-only, present on every
  supported SoC. This is the missing diagnostic from the T23 rate-control
  investigation (`dev_notes/T23_RATECONTROL_INVESTIGATION_2026-08-21.md`):
  timps has always written these attrs at bring-up and never verified they
  arrive unaltered, and two header-derived hypotheses about the controller
  already failed against measurement. Keys reuse the `videoN.*` names where
  they mean the same thing, so written and held values can be diffed
  directly; the object is deliberately separate from the configured `video`
  block. On the ENC_NEW_API SoCs this also makes `uMaxBitRate`, `iIPDelta`,
  `iPBDelta`, `eRcOptions`, `uMaxPictureSize` and `uMaxPSNR` readable for the
  first time (raw SDK values, units unverified - that open question is one of
  the things the readback exists to answer). Channels without a queryable
  encoder (disabled stream, T23 sw-rotate path, host sim) omit the object,
  matching the stats behaviour.

- **`videoN.fluc_lvl` exposes the H265 flucLvl knob** (0..4, default 0 = the
  previous literal, so an untouched config produces the same stream;
  `src/config.h`, `src/config.c`, `src/hal/hal_ingenic.c`, `src/control.c`,
  `timps.conf.example`). It was the last classic-path rc literal with a
  documented domain ("bitrate fluctuation relative to the average") and is
  the H265 counterpart to `i_bias_lvl`. H265 only: the H264 rc structs have
  no such field, and the T23 sw-rotate path stays H264-only. `staticTime`
  (2), `frmQPStep` (3), `gopQPStep` (15) and `gopRelation` (0) deliberately
  stay hardcoded - the SDK headers document no range for any of them, and a
  key without defensible bounds is an invitation to misconfigure. Per
  channel like every other `videoN.*` key. Both status-JSON branches in
  `control.c` were extended (the drift trap that bit in 8f3c84c).

- **The rate-control keys apply LIVE to the running encoder** where the
  SoC's SDK allows it - per channel, no daemon restart, effective at the
  next IDR/GOP (`src/enc_caps.h` new, `src/hal/hal_ingenic.c`, `src/hub.h`,
  `src/hub.c`, `src/control.h`, `src/control.c`, `src/mp4/httpd.c`,
  `timps.conf.example`). What is live per platform (from the vendored
  headers, 2026-08-21):
  - classic T10..T30 incl. T23: `rc_mode`, `bitrate`, `qp`, `min_qp`,
    `max_qp`, `quality_lvl`, `change_pos`, `i_bias_lvl` - one
    `IMP_Encoder_SetChnAttrRcMode` call re-derives the whole rc union from
    the config via the same fill bring-up uses (now factored into
    `classic_rc_fill()`), so the encoder never sees a half-updated struct.
    H264 streams only; the SDK marks the call H264-only.
  - T31/C100: `bitrate` (SetChnBitRate), `min_qp`/`max_qp`
    (SetChnQpBounds), `qp` under fixqp (read-modify-write via
    Set/GetChnAttrRcMode), `i_bias_lvl` (SetChnQpIPDelta).
  - T40: as above minus `i_bias_lvl`; T41: only `bitrate` and QP bounds
    (no rc-mode setter in that SDK at all).
  - `SetChnBitRate` takes bit/s while `videoN.bitrate` is kbps - converted,
    and the target:max ratio the channel currently holds is preserved (raw
    readback quotient, so it is unit-safe) instead of flattening the SDK's
    `uMaxBitRate` default.
  Everything is graded honestly, per request: `hub_control()` now returns
  whether a key reached the running pipeline, GET /control advertises the
  platform's live set as `caps.video_live` (empty on the sim), and every
  POST reply carries `deferred`/`deferred_keys` listing the changed
  video/sensor fields that did NOT apply live (channel not running, classic
  H265, rejected IMP call) and therefore wait for a restart. The
  `control.h` persist-only contract is updated accordingly; all other
  sections keep their documented semantics. Verified against the
  simulator (grading, caps, clamping, per-channel isolation); the actual
  IMP runtime calls need hardware verification against the new
  `encoder.<n>.rc` readback.

- **`videoN.i_bias_lvl` is wired on T31/C100** via
  `IMP_Encoder_SetChnQpIPDelta`, applied after `RegisterChn` the same way
  the QP bounds are (the 0a8bb9f pattern), non-fatal on rejection
  (`src/hal/hal_ingenic.c`). Only a non-default value is written, so the
  SDK's own `iIPDelta` stays untouched otherwise; the effective value is
  readable as `encoder.<n>.rc.ip_delta`. The classic `iBiasLvl` and the new
  `iIPDelta` are close relatives, not proven identical in sign/scale - the
  value is passed through 1:1 and should be checked against the rc readback
  on hardware before the mapping is trusted.

- **`videoN.bitrate`'s per-SoC meaning is documented instead of unified**
  (`timps.conf.example`). Classic path: the value lands in
  `maxBitRate`/`outBitRate`, a hard ceiling under vbr/smart. New API: it is
  `uTargetBitRate`, a target, while the real cap `uMaxBitRate` stays at the
  SDK default. Decision recorded in the file: NOT unified via
  `IMP_Encoder_SetChnBitRate` at bring-up, because that would change the
  fielded behaviour of every new-API camera on header-only knowledge - the
  new rc readback is the tool to measure first. Related decision on the
  other unreachable new-API attrs (`uMaxPSNR`, `uMaxBitRate`, `eRcOptions`,
  `uMaxPictureSize`): they become READABLE via `encoder.<n>.rc` but stay
  unwritable - `uMaxPSNR` is the knob `capped_quality` is named after, yet
  everything known about these fields is header-derived and unverified on
  hardware, so exposing setters would repeat the exact
  header-reads-convincingly failure the investigation documented twice.

- **The silent `smart` -> `capped_quality` substitution on the new API warns
  once** (`src/hal/hal_ingenic.c`). The classic path has always warned when
  it substitutes `capped_vbr`/`capped_quality` with `vbr`; the mirror-image
  substitution in the other direction ran without a log line, so a T31
  configured with `rc_mode = smart` gave no hint it was running
  capped_quality.

- **The new-API rc-knob warning now tells the truth per key**
  (`src/hal/hal_ingenic.c`). The 8f3c84c wording claimed
  `quality_lvl/change_pos/i_bias_lvl` "have no effect on this SoC", implying
  impossibility for all three. In fact only `quality_lvl`/`change_pos` (and
  now `fluc_lvl`) have no equivalent field in the new-API rc structs;
  `i_bias_lvl` has a runtime call that the T31/C100 SDKs ship (now wired,
  above) and the T40/T41 SDKs genuinely lack. The warning is split
  accordingly: "no equivalent field in this SoC's encoder API" vs "this
  SoC's SDK has no IMP_Encoder_SetChnQpIPDelta".

- **Three classic-SoC rate-control knobs are now config keys**
  (`videoN.quality_lvl` 0..7, `videoN.change_pos` 50..100,
  `videoN.i_bias_lvl` -3..3; `src/config.h`, `src/config.c`,
  `src/hal/hal_ingenic.c`, `src/control.c`). They were literals in the VBR/CBR
  attribute fills, duplicated across the H264, H265 and T23 sw-rotate paths.
  `qualityLvl` in particular was not cosmetic: the vendor SDK derives
  `minBitRate = bitrate * quality[lvl]` from it, so the hardcoded 2 imposed an
  invisible floor at 60% of the configured bitrate. Measured on a T23 with a
  static scene: 2091 kbit/s under cbr and 1715 under vbr, against 278 kbit/s
  for the same scene at a fixed qp - the encoder could always encode it
  cheaply, the floor would not let it. Defaults are the previous literals
  (2/80/0), so an untouched config produces the same stream as before.
  The ENC_NEW_API SoCs (T31/C100/T40/T41) have no equivalent fields and now
  warn once when these keys deviate from the defaults, instead of accepting
  them and doing nothing - the failure mode that hid the `min_qp`/`max_qp` gap
  until 0a8bb9f.

- **`POST /control` names the fields it ignored** (`src/control.c`,
  `src/control.h`, `src/mp4/httpd.c`, `scripts/timps-qa.sh`,
  `docs/wiki/HTTP-Control-API.md`): the reply gains an `ignored` array listing
  the field names the request carried that this build did not apply - a typo, a
  key from another section, a key gated out of this binary, or one with no
  `/control` write path. A body carrying ONLY unknown keys has always been
  visible (`422 unknown_fields`); a body mixing one good key with one typo
  answered `200 accepted:1` and dropped the typo without a word, which is the
  shape a real client actually produces. Nothing about what is applied changes
  and no count moves - `{"quality_lvl":7,"quality_level":5}` still applies the
  first key, it just no longer looks like a clean success. Built by walking the
  request body and testing each member against the SAME table+`F_CTRL` rule the
  apply path uses, so the two cannot drift; names are `ms_json_esc`-escaped
  (they are client data) and `ignored_truncated` flags a short list, the same
  contract as `applied`/`deferred_keys`. Scope is unknown fields inside known
  sections: an unknown top-level section, an out-of-range stream/item index and
  an object-valued member are not fields and are not listed.

- **`{bitrateN}` OSD placeholder** (`src/hal/osd_vars.c`, `src/hal/osd_vars.h`,
  `timps.conf.example`, `README.md`,
  `docs/wiki/Configuration-Reference.md`): the per-channel counterpart to
  `{fpsN}`, e.g. `osd1.1.text = {fps1} fps {bitrate1} kbit/s`. `{bitrate}`
  without a number reads `osd.monitor_stream` and therefore prints the SAME
  figure on every stream's overlay; `{bitrateN}` prints stream N's own
  measured encoder output. `hub_get_bitrate()` has taken a per-channel hub
  source since it was written - only the placeholder was missing, forgotten
  when `{fpsN}` was added. It inherits that getter's 2 s staleness guard, so
  an on-demand stream with no viewer shows 0 rather than a frozen rate.

### Changed

- **day/night: the config surface is consolidated, ten keys smaller**
  (`src/daynight.c`, `src/daynight.h`, `src/config.h`, `src/config.c`,
  `src/control.c`, `docs/wiki/Configuration-Reference.md`,
  `docs/wiki/Day-Night.md`, `docs/wiki/HTTP-Control-API.md`,
  `dev_notes/TODO.md`, `timps.conf.example`). Two different reasons, two
  different treatments:

  **`daynight.learn`/`daynight.state_path` are removed outright.** The
  learning subsystem recorded each confirmed day's lowest exposure reading
  and, with `learn=1`, let the median of the last 8 raise `day_gain` when the
  configured value turned out to be unreachable for a scene - the failure
  that had three cameras stuck in night on 2026-08-16. In practice its own
  safety clamp (never raise the threshold past `night_gain/2`) could not
  raise it far enough for the cameras that actually needed it: the live
  fleet measurements show `cam-05`/`cam-09` need `day_gain` up
  around 2528-3238 while the clamp caps a raised value at `night_gain/2` =
  2048 under their current `night_gain`
  (`private/fleet/camera-fleet.md`, "Konsequenz für die Schwellwerte"). A
  mechanism that cannot fix its own motivating incident is not worth the
  config surface, the state file, or the daily "learned:" log line it cost
  to keep around. `daynight.diagnose_thresholds` covers the same failure
  mode today - it names the value to raise `day_gain` above instead of
  trying to raise it automatically, which is the honest version of what
  `learn` was attempting.

  **Eight more fields become fixed internal constants**: `probe_jump_pct`,
  `probe_settle_s`, `ref_delay_s`, `ir_ratio_night`, `ir_ratio_day`,
  `ir_min_headroom`, `boot_settle_s`, `transition_s` (now `DN_PROBE_JUMP_PCT`
  etc in `src/daynight.h`, the one place all eight live so `control.c`'s
  status JSON and `config.c`'s grace-period warning can't drift apart). Every
  one of these was already documented in code as camera-invariant: the
  `ir_ratio_*` pair is a dimensionless ratio (`r = D(illuminator off) /
  D(illuminator on)`) that "needs no per-camera calibration" by construction,
  re-derived from a twelve-camera dusk-to-dawn campaign where anything in
  1.8..2.2 gave identical verdicts across the whole night; the settle-time
  floors (`ref_delay_s`/`boot_settle_s`/`transition_s`) and the probe
  economy's own bar/settle time (`probe_jump_pct`/`probe_settle_s`) are AE
  and IR-LED physics, not per-installation tuning. A config key nobody ever
  needed to change per camera is not a config key.

  Both groups keep a config-file **grace period**: a `timps.conf` that still
  sets one of the ten old keys is parsed and the line is ignored rather than
  landing in the generic "unknown key" warning, so an old config does not
  read like it has a typo. `learn`/`state_path` warn unconditionally (the
  mechanism they controlled is gone); the eight hardcoded fields warn only
  when the configured value differs from the constant it became, since the
  constant's value equals the field's old default - a config that never
  touched one of these is silently unaffected, matching its default exactly.
  All eight remain visible read-only in `GET /control`'s `daynight` status
  object for diagnostics; they are simply no longer POST-able or
  config-file-tunable.

### Fixed

- **`hub_get_fps()` reports 0 for an idle stream instead of a frozen number**
  (`src/hub.c`, `src/hub.h`). `hub_get_bitrate()` has expired its measurement
  after 2 s since `eda8302` - "so an idle on-demand stream shows 0 rather than
  a frozen rate" - and its fps twin never got the same guard, so the two
  disagreed on the same OSD overlay: `{bitrate}` at 0 next to a `{fps}` still
  showing whatever the last closed 1 s window happened to hold. Since video
  encoding is on-demand (`MS_IDLE_STOP_US`), the window right before an
  idle-stop is exactly the atypical one to freeze. Affects `{fps}`/`{fpsN}` in
  the OSD and the `fps` field of the HTTP `/stats` payload, both of which now
  match their bitrate counterparts. **Not confirmed** as the explanation for
  the one field report that prompted this (`dev_notes/TODO.md`, an OSD reading
  13 instead of ~25 on cam-04); the check that would have decided it
  was never run, and the fps ceiling on those cameras turned out to have a
  driver-level cause. Applied because a frozen reading on an idle channel is
  wrong on its own terms.

- **`video<N>.qp` no longer claims a live apply it cannot make** on the
  new-API SoCs (`src/enc_caps.h`, `src/hal/hal_ingenic.c`, `src/control.h`,
  `scripts/timps-qa.sh`, `docs/wiki/Rate-Control-Parameters.md`,
  `docs/wiki/HTTP-Control-API.md`). Measured on cam-01 (T31X, substream in
  `fixqp`): a live POST is answered `deferred:0` and `encoder.<n>.rc.qp`
  echoes the new value, while the encoded bitstream does not move at all - the
  same QP pair applied at boot spans 6.4x. `IMP_Encoder_SetChnAttrRcMode`
  stores `attrFixQp.iInitialQP` where the next `Get` reads it back and never
  re-programs the running channel, so the readback is complicit and only a
  bitstream measurement can see it. `qp` is therefore out of `ENC_LIVE_KEYS`
  for T31/C100 and for T40, which shares that code path untested; it is graded
  restart-bound, which is what it always was. `caps.video_live` on T31/C100 is
  now `bitrate,min_qp,max_qp,i_bias_lvl` and T40 matches T41 exactly. Nothing
  about what gets applied changes - only what the reply promises.
  `IMP_Encoder_SetChnQp()` (T31 1.1.5+ / C100 headers only) is the candidate
  for a real live `qp` there and stays unwired until it is measured.

## [1.9.2] - 2026-08-21

### Added

- **A standing disagreement between the decided mode and the ISP is now
  reported - and deliberately never enforced** (`src/daynight.c`,
  `src/control.c`, `src/mp4/httpd.c`). The readback gate below covers one
  direction with a bounded window: "I commanded X and the ISP did not
  follow within 18 s." The field morning of 2026-08-21 produced the other
  direction by hand: while unsticking cam-09 the operator drove the
  board script to day while timps stood on night, and afterwards nothing
  said that the two disagreed - the automaton would simply have flipped the
  ISP back at its next opportunity. That case must NOT be enforced: outside
  the gate window a mismatch may be exactly the manual override the
  operator just made, and forcing it back would clobber it (the same
  reasoning that keeps the re-assert divergence check WARN-only). What was
  missing is the report. The automaton now compares its decided mode
  against the ISP readback every tick it is idle (outside the verify
  window, after boot, both sides known); a mismatch standing
  `DN_DESYNC_MS` (20 s - well past any switch transient) earns ONE WARN
  naming both sides and the resolution path that worked in the field, a
  requested probe (`POST /control {"daynight":{"probe":1}}`, after which
  timps re-measured, decided day at r=0.98 and the two agreed). One WARN
  per episode, not one per tick; an INFO marks the episode's end when the
  two agree again, and only then can a new episode report. The debounced
  state rides along on `/control` and `/events` as `daynight.isp_desync`
  (-1 unknown, 0 in sync, 1 standing), so a dashboard can alert on it
  without log scraping.
  This also makes the second latch defect class from `hal_ingenic.c`
  visible: a value that DID latch and then silently REVERTED long after
  the gate's window closed (observed on cam-L 2026-08-09, flip reverting
  across a chn0 idle/active cycle). Such a revert now stands out as a
  mode mismatch within 20 s and is warned once - still not enforced,
  `fs_use()`'s chn0-edge re-apply remains the self-heal; what was missing
  was any line saying it happened. Corpus scenario
  `28-standing-desync-reported` (new harness key `isp_override`: the served
  ISP mode forced from outside, the operator's hand): one WARN with the
  probe hint, one INFO on agreement, zero board switches - the click budget
  of 0 is the proof that this reports rather than enforces.

### Fixed

- **A mode switch only counts once the ISP confirms it - and a stuck ISP is
  now unstuck by the one thing that acts on it, a real transition**
  (`src/daynight.c`, `scripts/dn-replay.py`). Field incident, cam-10
  (cinnado_d1_t31l, T31L), 2026-08-21: at 10:29:07 the automaton decided day
  ("IR ratio 0.97"), `switch_cmd` ran with rc=0, the board hook chain POSTed
  `running_mode=0`, both post-switch re-asserts fired - and
  `/proc/jz/isp/isp-m0` kept reporting "ISP Runing Mode : Night" until past
  11:00, half an hour of black-and-white video in broad daylight, with
  `/control` reporting day the whole time and not one warning anywhere.
  Root cause is structural: the machine kept three mode registers - its own
  decision (`cur`), the config (`image.running_mode`), and the hardware
  (the isp-m0 readback) - and only ever compared the first two (the
  re-assert divergence check, WARN-only). The one register that is ground
  truth was parsed by `dn_read()` every tick and thrown away; `dn_switch()`
  checked the script's exit code, which only proves the script ran, and the
  re-asserts pushed `SetISPRunningMode` with a value the driver already
  believed - which the latch defect class documented in `hal_ingenic.c`
  (T23/T31, rc=0 with chn0 idle, queued and never applied; or latched and
  silently reverted) turns into a no-op. Field repair confirmed the rule:
  `daynight night` then `daynight day` - a genuine edge - fixed it in 18 s;
  re-asserting the same value had done nothing for half an hour.
  The fix is a readback gate. Every commanded mode (each `dn_switch`, and
  the boot assert) arms a verify deadline of `DN_VERIFY_MS` (both re-asserts
  plus 2 s = 18 s, so the cheap existing chain always gets its full chance
  first). The gate confirms early and silently (DEBUG) the moment the
  readback matches. If the deadline expires unmatched, it forces exactly ONE
  transition through the counter mode and back (5 s hold), re-arming the
  verify; while the forced cycle is in flight all decisions and a pending
  probe verdict are held, because the optics are deliberately wrong. If even
  the forced cycle does not take, it gives up loudly (WARN naming the
  mismatch) until the next commanded mode change - one cycle is the cap
  because a second identical cycle has no new mechanism to offer, and a
  permanently stuck ISP must not turn the gate into a click generator.
  Cost accounting, since every filter movement is wear (see 2026-08-17):
  on a healthy camera the gate costs nothing - the readback matches within
  a tick or two and the confirmation is a DEBUG line. It spends 2 extra
  movements only on a camera that has already eaten a lost switch, where
  the alternative is unbounded hours of wrong mode (the heartbeat never
  catches this: the machine believes it is in the right mode, so no trigger
  is even armed - the day branch sat content at exposure 900 all morning).
  Worst case, an ISP that never follows: 2 extra movements per legitimate
  switch, bounded by the same dwell/gap config that bounds switches
  themselves, plus one WARN per occurrence.
  Relation to the railed-boot cycle (2026-08-21, scenario 24): same rule -
  "re-asserting a believed value is a no-op to the ISP, only a transition
  acts" - but disjoint detectors, so they cannot merge: the boot defect
  shows the CORRECT mode with railed tuning (caught by AE reserve == 0,
  readback matches throughout), this one shows the WRONG mode (caught by
  readback, reserve says nothing). The repair they share is the forced
  transition.
  Harness: new scenario key `isp_sticky` - switches away from the stuck mode
  are recorded but not rendered until one switch TO the stuck mode arrives
  (the driver-view edge), and the mode assertions then judge the rendered
  timeline instead of the switch log, which is exactly the pair that
  diverges. Corpus scenario `27-isp-does-not-follow`, built from the
  cam-10 morning; pre-fix it reproduces the incident (1 switch, night for
  the rest of the run, 110 s past the wrong-mode bound), post-fix it passes
  with the exact field click count: 1 dropped + 2 for the cycle = 3.

## [1.9.1] - 2026-08-21

### Fixed

- **A silent-probe escalation actually reaches the audible probe now**
  (`src/daynight.c`). All three verdict branches that escalate ("no usable
  reading", "reserve unknown", "inconclusive between the thresholds") set
  `want_probe` - and the commit block then handed that straight back to the
  silent path, same tick, with `d_lit` freshly cleared: the next verdict read
  `r=-1`, fell into "no usable reading", and the loop silently probed forever
  without ever consulting the day pipeline it kept asking for. Never seen in
  the field or the corpus because the shipped thresholds
  (`ir_ratio_day == ir_ratio_night == 2.0`) make the inconclusive branch
  unreachable and the other two need a broken read - it surfaced the moment
  scenario 25 exercised the new unknown-reserve escalation (35 silent probes
  in 600 s, zero audible). Escalating branches now set the same
  one-tick `no_silent` latch the railed boot uses, so the audible probe fires
  that tick, subject to its own gap and dwell gates as ever.
- **The filter-cost projection verdict lowers the reference like every other
  night verdict** (`src/daynight.c`). The projection branch ("the room
  supplies the light, but day mode would read above `night_gain` - staying
  night", added with the `21-ir-ratio-flap` fix) is a proven night verdict at
  a level below the probe bar, and it left the reference standing. On a scene
  resting below the bar the jump trigger therefore re-armed and fired every
  `probe_confirm_s`, indefinitely - measured on cam-06 on the morning of
  2026-08-21: reference 5753, scene at 1040, `verdict=night` every 26 seconds,
  each one dimming the image for the 8 s settle. The verdicts themselves were
  CORRECT (day mode had been measured at 5.6x that same morning and re-learned
  steeper on a later flap; 1040 x cost was still above `night_gain`, so
  switching would only have bounced) - what was missing was the same lowering
  rule scenario 23 established for the `r >= ir_ratio_night` branch: a silent
  probe answering night below the bar is proof the reference describes a
  scene that no longer exists. It now lowers to the lit level there too, so
  each re-fire needs a further genuine halving. Also explains the "rising"
  reference (2337 -> 5753) that looked like a ratchet violation: it was not
  the ratchet but re-anchoring - every reverted day excursion discards the
  reference and (3a) re-anchors at the then-current night reading, AE
  transients included. Corpus scenario `26-projection-verdict-no-way-down`,
  built from the camera's own morning numbers.
- **A camera without gain ceilings says so, and stops calling everything
  night** (`src/daynight.c`). When the ISP dump lacks the `MAX SENSOR analog
  gain` / `MAX ISP digital gain` lines, the AE reserve is unknown (`hr=-1`).
  Two consequences were silent. First, the entire clip protection above is
  absent on such a camera - unknown must count as usable, or it would never
  anchor a reference at all - and nothing said so; an operator would have had
  to notice `hr=-1` in a DEBUG probe line and know what it implies. Now
  warned once per session (`dn_ceiling_check()`, sibling of the path-C
  blindness notice; three consecutive misses arm it so a torn /proc read
  cannot). Second, and worse: in the silent-probe verdict an unknown reserve
  fell into the `room < ir_min_headroom` branch (-1 is less than everything),
  i.e. was treated as *proof* of a meter pegged at the dark end. On a
  ceiling-less camera every low ratio therefore answered "staying night",
  the brightening trigger was swallowed on every fire, and the ratio path
  could never reach day - a structural stuck-night with a log line claiming
  evidence it did not have. Unknown reserve now escalates to the audible
  probe instead: r ~= 1 from a lit room and from a railed meter look
  identical, only the reserve separates them, and without it the day
  pipeline is the one honest judge left. That is exactly the pre-redesign
  behaviour for these cameras, at the pre-redesign cost. Fleet data shows
  the case is rarer than assumed - both T20s (jxf22/jxf23) do publish
  ceilings, with *different* ISP digital maxima (45 vs 32) on the same SoC,
  which also rules out ever hard-coding a fallback ceiling. Corpus scenario
  `25-no-ceilings-unknown-reserve`; the harness learned a `no_ceilings` key
  for it, because its synthetic camera always declared its limits and the
  whole point here is a camera that does not - the old code passes every
  other scenario and sits in stuck-night on this one.
- **A reading the automaton itself calls worthless can no longer enter its
  long-term memory** (`src/daynight.c`). Measured on a galayou_y4_t23n,
  22 seconds after boot: the T23 ISP comes up with 128 units of digital gain
  nobody asked for, the exposure index reads its rail (131072) with **0 units
  of AE reserve**, and the silent boot probe correctly diagnosed it - "the
  meter is pegged at the dark end" - then the automaton anchored its night
  reference on exactly that value 22 seconds later. From there the probe bar
  stood at 65536 and a twentyfold-too-dark night was declared normal. This is
  one instance of a class: the trustworthiness signal (`headroom`, the AE
  reserve) existed and was used for the *verdict*, but none of the places
  that persist a measured value beyond the current tick checked it. The rule
  now applied uniformly (`dn_clipped()`): a reading from a railed AE - the
  reserve is known and below `ir_min_headroom` - is a **clip, not a level**.
  It may still justify a verdict (a meter pegged at the dark end cannot
  happen in daylight, so it *is* night evidence), but it may not be
  remembered. Concretely gated: the post-entry reference anchor (waits,
  logging "night reference deferred", until the meter is off the rail; the
  configured absolute thresholds and the heartbeat carry the automaton
  meanwhile - the steady-state probe cadence of a permanently railed camera
  is unchanged, because the heartbeat deferral never depended on the
  reference being set); the revert ratchet (a probe that found night leaves
  the reference unset rather than anchoring a clipped pre-probe level); the
  `filter_cost` learning in the day branch (a clipped day reading understates
  the cost and re-opens the flap that factor closes); `probe_best` (else the
  threshold diagnostic advises raising `day_gain` above a clip); and the
  trend memory (a railed boot seeded `ema_slow` at the rail, and the repair
  then read as a dawn - one wasted probe per boot). The silent-probe verdict
  additionally records the AE reserve of the *lit* reading (`lit_hr` in the
  structured probe line): the same night's data shows `r=1.00` from a railed
  meter and `r=16.10` from the same scene once repaired - a ratio of two
  clips carries no information, so it now answers "staying night" instead of
  feeding any of the branches that compare it against thresholds. The
  reference-lowering path and the ratio-day verdict are downstream of that
  check and therefore only ever see a trusted lit level. NOT covered:
  platforms whose isp dump has no gain-ceiling fields report headroom as
  unknown, and unknown must count as usable or those cameras would never
  anchor at all - they keep the old exposure.
- **A railed boot is repaired by one real mode transition, not by
  re-assertion** (`src/daynight.c`). The 2026-08-20 fix pushed
  `image.running_mode` into the ISP at boot; measured tonight, that cannot
  work: the ISP already holds the persisted value, so writing the same value
  back is a no-op, and the camera still read the rail 25 minutes later. What
  demonstrably re-tunes the AE is a genuine transition through the other
  mode: `day` had the index moving within 12 s, `night` again read 5720
  within another 12 s - factor 23, the magnitude the original incident
  documented. So when boot finds the persisted mode NIGHT and the AE
  hard-railed (0 units of reserve - the state in which every reading is a
  clip and even the silent probe is structurally blind), the automaton now
  fires the audible boot probe directly, skipping the silent path that
  cannot answer there. If the scene is actually day, the probe confirms it
  and the single movement was the right one anyway; if it is night, the
  revert re-tunes the ISP and the reference then anchors from the first
  honest reading. This deliberately revisits the 2026-08-20 decision that a
  filter movement per boot is "a mechanical cost the evidence does not ask
  for": for a *healthy* boot that is still true and nothing changes
  (`boot_probe` semantics untouched, including `boot_probe=0`); for a railed
  boot the alternative is a camera that is blind all night, poisons its
  reference, and burns probes against a bar derived from a clip - one click
  per railed boot is the cheaper side of that trade, and it fires only in
  the state where the meter proves it cannot measure. A persisted-DAY boot
  needs no special case: its honest pipeline forces the night switch, which
  is already a real transition. Corpus scenario
  `24-pegged-boot-poisoned-reference` replays the full night: railed boot,
  cycle, deferred-then-honest anchor, and a light at t=600 that must still
  reach day - which the poisoned bar of 65536 would have deferred
  indefinitely.
- **The C++ runtime is actually linked statically now** (`Makefile`). The
  build carried a comment stating that SRT builds link the final binary with
  g++ "so libstdc++ is resolved and static-linked (-static-libstdc++, passed
  via IMPLIBS) reliably". `-static-libstdc++` appeared nowhere but in that
  comment: `IMPLIBS` was `-l:libimp.a -l:libalog.a -l:libsysutils.a`, and the
  firmware build overrides it in any case. Every SRT build therefore shipped
  `libstdc++.so.6` - 2130 KB in the target, the single largest file in a 5 MB
  rootfs, larger than `libimp.so`, the ISP driver or busybox, and more than
  three times `timpsd` itself. Its only other consumer was
  `libaudioProcess.so`, which nothing links and which was not mapped in any
  process on a running camera. `USE_SRT=1` now links with
  `-static-libstdc++ -static-libgcc`: `timpsd` grows 683744 -> 1278396 bytes
  and drops `libstdc++.so.6` from its `NEEDED` list, which with the shared
  library gone is a net 581632 bytes off the packed image. Do **not** extend
  this to `libgcc_s.so.1` - uClibc dlopens it for `pthread_cancel` unwinding
  with no `DT_NEEDED` entry, so a link-time dependency scan cannot see the
  requirement, and removing it aborts the daemon right after audio init with
  "libgcc_s.so.1 must be installed for pthread_cancel to work". Measurements
  and the full method are in `docs/flash-footprint-srt-2026-08-20.md`.
- **libsrt is built with section granularity** (firmware
  `package/libsrt/libsrt.mk`). timps compiled its own sources with
  `-ffunction-sections -fdata-sections` and linked with `--gc-sections`, but
  `libsrt.a` was built without them, so the linker could only discard whole
  object files while timps uses a small slice of libsrt's C API. Worth 28672
  bytes on the packed image at no functional cost.
- **A low IR ratio no longer switches to day on its own** (`src/daynight.c`).
  The silent probe answers "is the illuminator earning its keep". Switching to
  day also closes the IR-cut filter, which is a separate cost, and on a dim
  interior it is the binding one. Measured on a bedroom-class scene with one
  dimmed lamp: the probe reported `r = 1.27`, the automaton switched to day,
  the day pipeline read 11480 against a `night_gain` of 4096, the absolute
  rule sent it straight back, and the cycle repeated - eight audible round
  trips in one evening. The automaton now measures what the filter costs the
  first time a ratio verdict is undone that way (3.27x in that scene) and
  requires the projected day reading to clear `night_gain` before acting on a
  ratio again. One exploratory switch remains unavoidable; the repeats are
  gone. At real dawn the night reading falls and the switch happens by itself,
  with no special case. The factor is measured per scene rather than
  configured, and is re-measured after a restart rather than persisted.
  Corpus scenarios `21-ir-ratio-flap-cam-05` and `22-ir-ratio-flap-t20`, both
  built from measured numbers, hold this to two switches where the unguarded
  automaton spent twelve.
  The factor may be **below** 1, and the first version of this guard rejected
  that as nonsense. Measured on a T20 whose illuminator contributes nothing
  (`r = 1.00`), the day pipeline read 6166 against a night level of 8171 - and
  still above `night_gain`, so the loop ran anyway while the guard never armed.
  The camera flapped 11 times in a day. What is learned is not what the filter
  costs but what day mode actually reads here, and that is meaningful in both
  directions. Twenty scenarios did not find this; one camera did, an hour
  after the first version shipped to it.
- **An illuminator command that does not work retires the silent probe**
  (`src/daynight.c`). Every failed attempt fell back to the audible IR-cut
  probe, so a board that cannot switch its LEDs separately paid a motor
  movement for each try - worse than never having tried. Two consecutive
  failures now retire the silent probe for the session, and the trend trigger
  goes with it, leaving the jump trigger and the heartbeat. That is the
  fallback the design describes and the code did not enforce; it only became
  visible once the probe shipped enabled.
- **The replay harness clears `daynight.irprobe_cmd` for scenarios that do
  not model an illuminator** (`scripts/dn-replay.py`). It set the key when a
  scenario had a `night_gain_noir` curve but relied on the compiled default
  being empty otherwise. Once that default became a real command, legacy
  scenarios armed the trend path with nothing to feed it: two of them lost
  their click budget to probes the scenario could not answer.

### Added

- **Per-module debug logging** (`src/log.c`, `general.debug_modules`). There
  was one global level, so reaching a single subsystem's debug lines meant
  raising everything - on a device whose syslog ring is 64 KB and recycles in
  minutes under load, which loses the very lines it was raised for. Names, not
  a bitmask: a mask in a config file quietly means something else the day a
  module is added, and nothing warns. `general.debug_modules = HAL_ING` is 10
  extra lines; the same reach used to cost the whole ring.
- **Every silent probe logs its measurement in columns** (`src/daynight.c`):
  `probe: r=1.05 lit=3350 dark=3520 hr=199 verdict=day mode=night ref=12098
  why=brightening`. `lit` and `dark` are the two readings the probe compares -
  with the illuminator and without - which is exactly what the 2026-08-17
  campaign collected by hand, except this runs wherever timps runs instead of
  needing a script installed on each camera. That campaign died silently when
  its script stopped being called, and nobody noticed until a morning needed
  explaining and had no curve. One line at the point where all five verdict
  branches meet, rather than a tail on each: they word themselves differently,
  and five places to keep in step is how a parser ends up knowing four.
- **The day/night switch line ends in a machine-readable tail**
  (`src/daynight.c`): `[mode=night exp=6182 ref=-1 bar=768]`. Everything in it
  is already in the prose, but the dashboards count these lines with a grep,
  and a reworded sentence would empty them without a word - the same silence
  the exposure series had when it stopped collecting.

### Fixed

- **`osd.*` globals no longer depend on where they sit in the JSON**
  (`src/control.c`). The walk stopped at the first `{`, so
  `{"osd":{"0":{..},"enabled":false}}` had its `enabled` thrown away and
  answered 200 - not accepted, not rejected. Descending into the items would
  be wrong (`osd_item` has its own `enabled`), so the globals are now read in
  the segments between the nested objects. Object order carries no meaning in
  JSON; our own WebUI happens to emit the globals first, and nobody else has
  to.
- **A POST says when it changed more than it could persist**
  (`src/control.c`, `src/mp4/httpd.c`): the response carries `not_persisted`.
  Past the 48-key persist list the values were applied and dropped from the
  file with only a LOGW, so the caller learned about it after the next reboot,
  by way of missing settings.
- **A renamed key replaces its old spelling in the config file**
  (`src/config.c`). `config_write_keys()` matched the exact string, so a file
  holding a pre-rename alias kept that line and got the canonical key appended
  instead. The loaded result was right - the later line wins - but the stale
  line stayed forever, and editing it by hand did nothing, which is a good way
  to lose an afternoon.
- **`osd.hinting` says so when the build cannot do it** (`src/config.c`). It
  parsed, clamped, persisted and echoed on every build, but the rasterizer's
  hinting pass is compiled out unless `USE_OSD_HINTING` - the only clue was
  that the text looked exactly as before. Warns once per session, like
  `max_gop`.
- **`general.*` is readable, and appears in `/control?fields=1`**
  (`src/config.c`, `src/control.c`). Making `debug_modules` POST-able exposed
  an invariant that had held across every table until then: `F_CTRL` and
  not-readable are mutually exclusive. Broken, the change detection can never
  fire, so every POST of the same value rewrites `/etc/timps.conf` with an
  fsync - the flash wear that detection exists to prevent - and the field-drift
  watchdog that QA section 8d diffs against was blind to the section.
- **The persisted mode is asserted into the ISP at boot** (`src/daynight.c`).
  Adopting a persisted mode set the automaton's own state and armed a probe,
  but never told the hardware anything: the re-assert that follows a switch
  was the only path that ever pushed `image.running_mode`. A T23 came up that
  way after every single boot with 128 units of ISP digital gain and an
  exposure index of 131072 where the scene was worth 6100 - twenty times too
  dark, and indistinguishable in the numbers from a genuinely dark night. It
  was only visible in the picture. Re-asserting the running mode is what
  repaired it; `switch_cmd` is deliberately **not** run, because the board was
  already right (illuminator on, ISP reporting Night) and a filter movement
  per boot is a mechanical cost the evidence does not ask for. Eight corpus
  scenarios failed their click budget when it did.
  The first version of this fix pushed `running_mode` the same way a switch
  does: once immediately, then armed the same repeating re-assert
  (`DN_REASSERT_COUNT`/`DN_REASSERT_MS`) a switch arms, to cover a lost
  fire-and-forget POST. At boot that repeat is wrong - the boot probe can
  decide within seconds, and the pending re-asserts then overwrote that fresh
  decision with the stale persisted value a second and third time, eight
  seconds apart. Measured on a camera in a living room: the switch to day was
  overwritten twice and the room stayed in night mode through daylight. Boot
  now pushes `running_mode` once, directly, and does not arm the repeat; a
  switch still arms its own.
- **The night reference can come down** (`src/daynight.c`). It only ever
  ratcheted upward, on proof from a day probe that came back dark, so a
  reference anchored while the ISP was misbehaving could never be corrected. A
  silent probe answering "night" at a level *below* the probe bar is the same
  kind of proof pointing the other way: the reference predicted a brightening
  worth spending a look on, and the look said night. The camera above then
  fired the jump trigger every fourteen seconds - seventeen probes in a row,
  each eight seconds with the illuminator off, which reads from outside as an
  IR lamp that keeps switching itself off. Corpus scenario
  `23-stale-reference-no-way-down`.
- **The exposure and probe logs roll over instead of ending the series**
  (`scripts/dn-isp-log.sh`, `scripts/dn-irprobe.sh`). Both capped their CSV
  at a line count meant to bound what the file costs an SD card, but exiting
  once the cap was hit stopped the measurement for good rather than bounding
  it - seven of twelve cameras had quietly stopped logging exposure after
  about 66 hours, and `dn-irprobe.sh` stopped after about eight nights. The
  cap sat above the syslog copy in both scripts, so hitting it silenced the
  central collection as well, which has no line limit of its own. Both now
  trim to the newest half and carry on. `dn-isp-probe.sh`, a frozen duplicate
  of the exposure logger that an install run would have overwritten the fix
  with, is gone; the installer reads the one canonical script.

### Added

- **A failed HAL init retries instead of ending the process** (`src/main.c`).
  Nothing supervises this daemon: `S95timps` starts it with
  `start-stop-daemon -b`, busybox init does not respawn, and no watchdog
  covers it - so `HAL init failed` meant the camera stayed dark until someone
  logged in. Observed once: after a restart the vendor ISP was still held four
  seconds after a *clean* teardown, past the five one-second attempts in the
  HAL. The init path unwinds fully on failure, so a retry costs only the wait;
  it backs off 5s -> 60s and stays there. A genuine misconfiguration now
  retries forever, which is log noise rather than harm, and recovers by itself
  once the config is fixed.
- **A shutdown says which way it ended** (`src/main.c`). `hard_exit()` writes
  one constant string with `write()` - the only thing safe in that context -
  and the clean path logs `teardown complete - exiting`. Until now both ended
  after "shutting down" with whatever subsystem happened to log last, so the
  guillotine and a normal exit were indistinguishable. Any change to the 3s
  alarm or the 5s HAL wait would have been guesswork without this.
- **`/control` can ask for a probe on demand** (`src/control.c`,
  `src/daynight.c`): `{"daynight":{"probe":1}}` arms one for the next tick.
  The probe previously only fired on the jump trigger, the trend or the
  heartbeat, so confirming that a camera could see daylight meant waiting up
  to `heartbeat_s` - which is what it took to find three cameras that had sat
  in night mode all afternoon. It is counted as a command, like
  `record.clip`, not as a setting. The request only ever arms the silent
  probe, never the audible one, and is rejected outright on a camera with no
  `daynight.irprobe_cmd` configured or whose silent probe has retired itself
  for the session - a reported rejection rather than a silent no-op, since
  otherwise "nothing happened" would be indistinguishable from "it ran and
  found nothing".

### Changed

- **`logcat-ship.sh` ships the event's own timestamp** (`scripts/`). It used
  `logcat` plain, which prints no time, so every line arrived stamped with the
  minute it was forwarded - up to 60s late, and in one measured case over two
  hours, because the whole buffer ships at once after a restart. `logcat -t`
  prefixes each line with its epoch time; that timestamp is now also the
  incremental marker, which replaces the line-count-plus-text scheme and
  survives a ring wrap, a truncation and a reboot on its own. The script got
  smaller doing it.

- **The silent probe ships enabled** (`src/config.c`): `daynight.irprobe_cmd`
  now defaults to `timps-irprobe`, so a camera gets the cheap probe without
  per-camera configuration. Boards that cannot drive the illuminator
  separately retire it themselves, see above.

### Documentation

- **The silent probe is documented** (`docs/wiki/Day-Night.md`,
  `docs/wiki/Configuration-Reference.md`, `timps.conf.example`).
  `irprobe_cmd`, `ir_ratio_night`, `ir_ratio_day` and `ir_min_headroom` were
  absent from both the reference table and the example config - tolerable
  while the feature shipped switched off, and not once it became the default.

## [1.9.0] - 2026-08-19

### Changed

- **RTSP: RTP payloads are sent straight out of the packet** (`src/rtsp/rtp.c`,
  `src/rtsp/rtsp.c`). The TCP-interleaved path built each packet by copying the
  payload into a scratch buffer; it now hands `sendmsg` three iovecs pointing at
  the header, the interleave prefix and the payload where it already lies. TLS
  keeps the copying path deliberately - its API has no scatter/gather - so the
  branch is explicit rather than accidental.
- **The video and JPEG threads share one packet-assembly loop**
  (`src/hal/hal_ingenic.c`, new `enc_assemble_packs()`). Both copied the vendor
  stream's packs identically apart from whether Annex-B start codes are wanted.
  The duplication mattered because only one copy carried the evidence for a
  libimp-version-specific assumption about the stream buffer not wrapping; the
  other made the same assumption silently. Costs 16 bytes of `.text`.
- **`build.sh` refuses to link against another SoC's vendor libraries**.
  `3rdparty/install/lib` is shared state: `deps` copies one SoC's libimp there,
  a later `deps` overwrites it, and `timps` linked against whatever was present.
  `deps` now stamps what it installed and `timps` refuses a mismatch. Between
  closely related SoCs the link succeeds and the mismatch only shows up as wrong
  behaviour on the camera.
- **One home for the helpers `record.c` and `timelapse.c` each had a copy of**
  (`src/util.c`, `src/util.h`). Security-relevant: the `..` path-traversal check
  existed twice, so a fix to one copy left the other behind.
- **day/night: redesigned around four independent paths and one rate limit**
  (`src/daynight.c` 2030 -> 1290 lines, `src/daynight_probe.h` (732 lines)
  deleted). Design: `dev_notes/DAYNIGHT_REDESIGN_2026-08-17.md`; evidence:
  `docs/wiki/Day-Night-Design-Notes.md` (kept, now marked historical).

  **The diagnosis.** The old machine had **one** path from night to day (the
  probe) and **nine rules rationing it** - backoff, failure ratchet, anchor
  override, passive-evidence skip, `probe_max_skip_s`, trend suspension,
  brightening hold, oscillation breaker, verify deadlines. Each was correct
  and each was bought with a real incident, but because they all gated the
  *same* path their failures multiplied instead of cancelling: the 2026-08-14
  camera rendered IR video in broad daylight for four hours while a service
  restart fixed it in ten seconds. The redesign's construction rule is that
  **a rationing rule may only be applied while the independent trigger it
  defers to is working** - and that is now a runtime predicate
  (`dn_c_sighted()`), not a design intention.

  **The metric changed, and this is the load-bearing part.** The decision now
  runs on an *exposure index*, `total_gain * integration_time /
  max_integration_time` (higher = darker), not on bare gain. `total_gain` has
  a hard floor at 256 (1.0x), so once the AE rails there any further
  brightening of the scene is **invisible** - which is why a camera resting at
  256-268 under its own IR (`a5dae07` cam-J, `14a1d61` cam-H)
  could never have its brightening detected no matter how the probe was
  scheduled, and why a good part of the rationing apparatus existed at all.
  The AE keeps shortening the exposure once the gain bottoms out, so the
  product carries the signal across the whole range. In a dark scene the
  integration time is railed at max and the index **equals** `total_gain`, so
  every threshold keeps its historic calibration and the whole scenario corpus
  keeps its meaning; when the integration-time fields are unreadable the index
  degrades to bare gain, i.e. to the old behaviour. Both fields come from the
  `isp_path` scrape, so that scrape is back on every decision tick - paid for
  by `interval_ms` 500 -> 2000.

  **The four paths.** (A) day->night is a plain measurement on the honest day
  pipeline, `night_gain` held for `day_confirm_s`. (C) night->day is *only*
  ever probe-mediated, asked for when the index falls below `probe_jump_pct`%
  of the night reference for `probe_confirm_s` - this is the path that carries
  cameras with no location data, which is most of a fleet, and it is what makes
  "light on -> colour in ~25 s" work without a special case. (B) a flat
  `heartbeat_s`/`heartbeat_max_s` probe, sensor-independent, the only bound on
  a wrong night - deliberately **not** a multiplying backoff, since a doubling
  interval is exactly how the previous design turned a bounded guarantee into
  an unbounded one. (D) at boot the persisted mode is measured rather than
  believed: persisted day costs nothing (we are already in the honest
  pipeline), persisted night costs one probe (`boot_probe`). That makes the
  design notes' *restart-equivalence* invariant literal at t=0 and replaces
  dead-zone adoption, both verify deadlines and the still-brightening
  extension outright.

  **One night reference instead of five.** `ref` is the level at which night
  was last *proven* - by entering it from day, or by a probe that found
  darkness. It never drifts. It replaces `night_baseline` (drifting),
  `smooth_tg`, `probe_fail_smooth`, `min_smooth_since_probe` and
  `brighten_ref`, and the failed-probe assignment *is* the entire ratchet. A
  reference anchored too high now costs one self-correcting probe instead of
  looping forever every 25 minutes (`a5dae07`); one anchored too low costs
  path C until the next heartbeat re-anchors it. The oscillation breaker is
  gone with no replacement: an IR-reflection feedback loop needs a threshold
  crossing to flip night->day, and no threshold can do that any more.

  **Calendar demoted to a scheduler.** `time`/`sun` no longer decide anything
  in `auto` mode - they can only pull the heartbeat in to the next sunrise.
  This is what keeps basements, windowless rooms and artificially lit spaces
  correct, and why a camera without location data loses scheduling sharpness
  rather than correctness. `daynight.mode` is now `auto`|`schedule`; the old
  `sensor`/`time`/`sun` tokens still parse.

  **Measured cost.** On the target architecture (`mipsel-linux-gcc -Os`, the
  `make target` flags): **22,636 -> 18,748 bytes of text, i.e. 3,888 saved
  (17%)**. Notably *less*
  than the ~12 KB estimated during design - the bulk of `.text` turns out to
  be log/format call sites and the sun math, which scale with the number of
  messages rather than with the complexity of the algorithm, and cutting
  further would mean cutting the log lines every one of the twelve incident
  diagnoses rested on. BSS is unchanged
  at 360 bytes and the thread locals drop from ~30 scalars plus three ring
  buffers to 15 scalars and none, so **there is no meaningful RAM saving here
  and the change should not be justified with one**. The win is the state
  space and the bounded click budget.

  **Validated against the corpus, which is what made the redesign admissible
  at all** - the design notes' "no rewrite" verdict was explicitly conditional
  on there being no executable oracle, and there is one now. All 15 scenarios
  pass. The behavioural assertions (`expected_mode`, `max_wrong_mode_s`,
  `max_switches`, `restart_equivalence_s`, `monotonicity`) survived the
  rewrite untouched; what had to be restated is documented per scenario, and
  falls into two kinds. Log assertions naming machinery that no longer exists
  were retargeted at the line carrying the same behaviour. And **two `mode_at`
  assertions were encoding the latency of the bug rather than a requirement**:
  `04-deadzone-boot` asserted NIGHT at t=200 because the old machine adopted a
  stale persisted night and could only correct itself when a verify deadline
  came due; `07-stale-day-boot` asserted DAY at t=200 for the mirror-image
  reason. The boot probe measures instead of adopting, so both are corrected
  within ~3 s, and both now assert that.

  The corpus also found three defects in the redesign before it shipped, which
  is the argument for having built it: (1) the heartbeat's "has anything
  happened" test was noise-naive in the first draft - `03-noisy-night`'s ±25%
  AGC jitter defeats a running minimum and `11-dim-lightson`'s permanent 12.5%
  step defeats a max/min range test, so the sustained-minimum tumbling window
  from the old design had to be carried over deliberately; (2) the "path C is
  blind on this camera" notice fired from only one of the two places a night
  reference is set, caught by `05-inverted-regime`; (3) the unreachable-
  threshold diagnostic, originally emitted from the daily learning line, would
  have left a misconfigured camera silent for 24 h - it now waits for three
  consecutive failed probes instead, which arrives in minutes and still cannot
  be produced by one unlucky measurement.

  Two scenarios are new and exist as a pair: `09-dawn-ramp` (unchanged input,
  no integration-time channel, so the metric degrades to bare gain and its
  night curve floors at 260) versus `15-dawn-ramp-exposure-index` (the same
  dawn with the integration-time channel). Same scene, same thresholds,
  same ground truth: **2926 s of wrong mode against 9 s**. That difference is
  the entire argument for changing the metric, written as an assertion instead
  of a claim.
- **day/night: default `total_gain_day_threshold` 300 -> 768, and
  `total_gain_night_threshold` 3000 -> 4096** (`src/config.c`, renamed to
  `daynight.day_gain` / `daynight.night_gain` by the redesign above; the old
  names remain as aliases). Both are now
  expressed as multiples of the [24.8] gain floor (256 = 1.0x), which is the
  scale the decision actually lives on: **day is confirmed when the day
  pipeline can hold the scene at <= 3x gain, night is entered when it needs
  > 16x.** 300 was 1.17x - it asserted "day only when the day pipeline needs
  essentially no gain", i.e. outdoor daylight, which indoors is simply wrong: a
  normally-lit room in daytime needs 2-3x, so `tg < total_gain_day_threshold`
  could never come true, every probe reverted, and the camera sat in night mode
  in daylight. Five of twelve fleet cameras needed a manual override on
  2026-08-16 (800..5000); the two diagnosed in detail measured 531 (2.07x) and
  2505 (9.79x) as the best their day pipelines managed. 3x is deliberately
  modest and does **not** pretend to fix the extreme end - it clears the
  marginal cases a default can reasonably cover (cam-E 2.07x, cam-D
  ~2.7x) and leaves genuinely dim rooms like cam-F (9.79x) as
  explicit per-camera overrides. Picking the fleet's lowest observed override
  (800) would be fitting to five samples; 3x is a statable premise about indoor
  light that happens to cover them. The night default moves with it to keep the
  hysteresis band sane - 768..4096 is 5.3x, against 300..3000's 10x: narrower,
  but still over two stops of dead-zone, and 16x is a defensible "colour is
  hopeless" point. **Every corpus scenario now pins the two thresholds
  explicitly at the historical 300/3000** (under their new names since the
  redesign, except scenario 01 which keeps the old spelling to cover the
  aliases), so
  each keeps reproducing its own incident rather than silently tracking a
  moving default - which is also what made this change safe to measure.

### Added
- **day/night: the TREND trigger (path T) - a dawn is a ramp, and the step
  trigger structurally cannot see one** (`src/daynight.c`, `DN_TREND_*`;
  decision and evidence: `dev_notes/DAYNIGHT_DECISION_2026-08-17.md`, section
  "What shipped - 2026-08-18"). Night now keeps two further EMAs of the
  exposure index - a fast one (tau 3 min) that follows the scene and a slow
  one (tau 60 min) that remembers it - and asks for a probe when `fast/slow`
  falls below **75 %** and holds there for `probe_confirm_s`. This is the
  trigger the 2026-08-17 decision note specified and the 2026-08-17
  implementation did not carry: the silent probe and its ratio verdict
  shipped, the trigger that was supposed to fire it did not, so for a day the
  fleet's mornings were found by the heartbeat or not at all.

  **Why the existing trigger cannot do it.** Path C fires when the reading
  drops below `probe_jump_pct` (50 %) of the level night was last *proven* at.
  Natural twilight does not do that for a long time: measured on
  `cam-C`, the dawn of 2026-08-18 fell 11839 -> 5312 over two hours, a
  factor of 2.23, and did not reach the 50 % bar until 07:31 - 67 minutes
  after sunrise. `ref` answers steps, `fast/slow` answers ramps, and neither
  subsumes the other, which is why `ref` and its proof-only ratchet **stay**
  (they are what makes the `0f5fc80` flap loop and the `b4a54f0` repeat-dip
  impossible, and a drifting 60-minute EMA is a memory, not a proof).

  **Measured, not guessed** (sweep over the fleet night of 2026-08-17/18: 12
  cameras, 181 camera-hours *actually in night mode*, `scripts/dn-trend-eval.py`):

  | tau fast/slow | bar | dawns found | false fires per camera-hour |
  |---|---|---|---|
  | 3 / 60 min | **75 %** | **10 of 12** | **0.22** |
  | 3 / 60 min | 70 % | 9 of 12 | 0.15 |
  | 3 / 15 min | 75 % | 8 of 12 | 0.19 (and 30-70 min later) |
  | 3 / 10 min | 75 % | 6 of 12 | 0.13 |

  Shorter memories fire later and find fewer, because they track the twilight
  instead of noticing it. The two cameras nobody finds are the permanently
  dark room and one whose AE never leaves its rail - both heartbeat-carried
  by construction. A **third, medium (~10 min) constant** was proposed after
  that night and is **not** implemented: the event that motivated it (a
  bedroom light inside the ongoing dusk, a factor of 1.54) bottoms at 0.87
  against a 10-minute memory, still short of the bar, and the ~88 % bar it
  would take sits inside the +-25 % AGC noise band, doubles the false-fire
  rate to 0.44/camera-hour, and still finds fewer dawns than 3/60 alone.

  **Armed only where the probe is silent** (`daynight.irprobe_cmd` set). That
  is the affordability argument, not a portability detail: 0.22 false fires
  per camera-hour is a few seconds of dimmer image each when the illuminator
  can be switched on its own, and about 2.6 audible **motor movements** per
  12-hour night when it cannot - worse than the 2 clicks a day this design
  exists to reach. Boards without separately switchable LEDs keep jump plus
  heartbeat, i.e. exactly their previous behaviour.

  Costs three scalars (14 -> 17, still no ring buffers), two appended trace
  columns (`trend_fast`, `trend_slow`) and **432 bytes of `.text` on MIPS**
  (`mipsel-linux-gcc -Os`, 21,620 -> 22,052; `.bss` unchanged at 272), most of
  it the two new log call sites. New corpus scenario
  **20-dawn-trend-cam-c**, built on that measured dawn: the pre-change
  build spends **2570 virtual seconds in the wrong mode**, the post-change
  build **0**, for one audible click either way.
- **day/night: `daynight.learn` (default 0) - opt-in threshold learning with a
  daily log line either way.** Every confirmed day records its lowest exposure
  reading; the median of the last 8 says how bright this scene actually gets.
  With `learn=1` that median raises the effective `day_gain` when the
  configured value turns out to be unreachable for the room - the failure that
  had three cameras stuck in night on 2026-08-16, each needing an SSH session
  to diagnose - and persists to `daynight.state_path` (change-only, at most
  one write an hour, atomic rename; a state file that does not parse is
  discarded silently). Two rules keep it from becoming the next incident
  generator: it may only ever **raise** the threshold (a too-generous
  `day_gain` produces a false day, which the honest day->night measurement
  corrects within `day_confirm_s`, while a too-strict one makes day
  unconfirmable, which is the failure with no bound), and it is clamped below
  `night_gain/2` so the two thresholds cannot cross and oscillate.
  Deliberately **off by default**, but the values are collected and logged
  **once a day regardless**, so the numbers can be read off a running camera
  before deciding to switch it on. Deliberately *not* persisted: the night
  reference (re-anchored in 30 s anyway, and a stale one would disable the
  spontaneous trigger) and the mode (measured at boot, not believed).
- **day/night config keys** (see
  `dev_notes/DAYNIGHT_REDESIGN_2026-08-17.md` section 7.3 for the mapping):
  new `day_confirm_s`, `probe_min_gap_s`, `probe_jump_pct`, `probe_confirm_s`,
  `probe_settle_s`, `ref_delay_s`, `heartbeat_s`, `heartbeat_max_s`,
  `boot_probe`, `learn`, `state_path`. Retired, and now parsed with a
  one-line warning naming the replacement rather than a bare "unknown key":
  `day_gain_pct`, `baseline_delay_s`, `boot_settle_max_s`, `boot_stable_pct`,
  `night_reconfirm_s`, `probe_max_skip_s`, `threshold_low`, `threshold_high`,
  `hysteresis`. The brightness-percentage fallback is no longer a decision
  path at all - it was a second, cruder view of the same two ISP fields the
  exposure index now uses properly, and keeping it meant writing every
  decision rule twice; `dn_brightness()` survives only to feed the WebUI
  readout.
- **day/night: `exposure` in the `/control` and `/events` status object** -
  the value the decision actually runs on. Plot this rather than `total_gain`
  when diagnosing: they are identical in a dark scene and only `exposure` has
  range in a bright one. `night_baseline`/`day_trigger` keep their key names
  (existing photosensing pages bind to them) but now carry the proven night
  reference and the probe bar.
- **day/night: `daynight.diagnose_thresholds` (default 0)** - the unreachable-
  threshold warning added earlier this session is now **opt-in**. The condition
  it reports is a real misconfiguration and the line is worth having (it turned
  three 2026-08-16 incidents from an SSH session each into a one-line fix), but
  it is a WARN that repeats, forever, until a human edits the config: on a
  correctly-configured fleet that is pure log growth on flash-backed syslog,
  and on a misconfigured camera it makes the point many times over. Same
  reasoning as
  `daynight.trace_path` - a diagnostic you switch on when you are diagnosing.
  Unlike `trace_path` it is safe on the `/control` surface (it names no path
  and writes no file), so it can be toggled live without a restart. Corpus
  scenario 13 carries the key and asserts the message; new scenario 14 is its
  default-off twin and asserts the silence, so if the gate is ever removed 13
  keeps passing and only 14 notices. **Restated by the 2026-08-17 redesign:**
  a single failed probe cannot distinguish "the room is dark" from "the
  threshold is too strict", so the warning is now emitted from a day's worth
  of evidence (in the daily learning line) rather than per probe, and says
  which of the two it might be instead of assuming.
- **day/night: a warning when `total_gain_day_threshold` is set below anything
  the scene's day pipeline can produce** (`src/daynight.c`,
  `src/daynight_probe.h`; three live cameras on 2026-08-16 - cam-D in
  the morning, then cam-E 192.168.1.100 and cam-F
  192.168.1.100 the same afternoon). Observability only, no behaviour change.
  `total_gain_day_threshold` is a config bar rather than a derived one, so the
  generator-C guard never looked at it - but it fails identically. Set below
  what a room's day pipeline actually reads, `tg < total_gain_day_threshold`
  can never come true: every probe lands ambiguous, the verify expires, the
  camera reverts, and it spends one audible IR-cut pair per reconfirm interval
  sitting in night mode in daylight. Measured: cam-E's day pipeline ran
  700 -> 591 -> 531 against a threshold of 300 (best reading 1.77x the bar);
  cam-F's ran 3299 -> 2629 -> 2250 against 450 (5.0x). The machine's
  behaviour is correct in every case - the day pipeline is the trustworthy
  judge, it judged "not day", night is the recoverable side - but the revert
  logged only "unverified day, gain N" and never named the threshold that made
  it unverifiable, so all three diagnoses cost an SSH session and a hand-read
  of day-pipeline gains out of syslog. The daemon now tracks the best (lowest)
  day-pipeline reading of each day excursion and, at an unverified revert,
  warns with the number to change the config to. Gated on
  `DN_DAY_THR_UNREACHABLE` (1.5x) so a dawn ramp stays quiet - a ramp's best
  reading sits just above the threshold and crosses it a probe or two later,
  while a mis-set threshold is missed by a wide factor - and latched once per
  excursion so it cannot spam. Corpus 09/08/06 are the negative controls (zero
  emissions); new corpus scenario 13 is the positive one.

### Fixed

- **Shutdown left the stream threads running and tore their state down anyway**
  (`src/rtsp/rtsp.c`, `src/mp4/httpd.c`, `src/hub.c`, `src/util.c`). The stop
  paths only WAITED for their detached per-client threads - 500 ms for HTTP, 1 s
  for RTSP - and then freed what those threads were still using. Measured with a
  client attached: teardown took 20.5 s and the threads outlived it. A live
  client registry now wakes them, and `/snapshot.jpg`'s grab is reachable by it
  too; the same teardown is 26-30 ms. On a TLS build the freed context was one
  the threads were still reading from.
- **SRT: a blocked `srt_sendmsg2` outlived the shutdown drain** (`src/srt.c`).
  Client sockets are now closed before the drain rather than after it, so a
  sender parked in the SRT library cannot survive teardown.
- **fMP4: an init segment could ship with an empty codec configuration box**
  (`src/mp4/fmp4.c`). When SPS/PPS were not yet known the `avcC` came out empty
  and the segment was sent regardless, which a browser accepts and then renders
  as a permanently black stream with no error anywhere. The init segment now
  fails instead.
- **The QA harness attested tests it had never run** (`scripts/timps-qa.sh`).
  Its attestation check was one-directional, so a field the script never posted
  still counted as covered. It is now bidirectional, and what it writes to
  `timps.conf` is quoted.
- **SW rotate: the unbound rotate/encode thread processed the SENSOR frame rate,
  not `videoN.fps`, so everything downstream of it ran at double the configured
  rate** (`src/hal/hal_ingenic.c`, `sw_rot_thread`; measured on cam-H,
  T23/sc2336, libimp 1.3.0, profile
  `cinnado_d1_t23n_sc2336_atbm6012bx`, 2026-08-18). `fs_create()` set
  `outFrmRateNum` to the configured fps and `IMP_Encoder_YuvInit` was told the
  same (so SPS and container correctly advertised 15), but the framesource rate
  divider turns out to be honoured only for a **bound** consumer - not for the
  user-mode `IMP_FrameSource_GetFrame` consumer this unbound path uses. Same
  class of gap as the missing HW OSD / privacy / piggyback-JPEG here. With
  `video1 = 640x480@15 rotation=90` (eff 480x640) the stream delivered **29.37
  fps** while the bound channel 0 delivered its configured 25 (24.67 measured)
  at the same moment, and the daemon's own instrumentation now names the split
  outright: `framesource delivered 29.85 fps, encoded 14.97 fps (target 15)`.

  Four things rode on that. The NV12 transpose and the software encode ran at 2x
  (`sw_rot_thread` at **39.4%** of the lone core); CBR/VBR was parameterised for
  15 fps and fed 30, so the rotated stream ran **708 kbps against a configured
  384**; the safe envelope in `sw_rot_start` gates on the *configured* fps and
  therefore did not bound what the thread actually did; and delivery came in
  bursts under load.

  Fix: a cadence gate immediately after `GetFrame` and **before**
  `nv12_rotate90`, so a surplus frame costs one GetFrame/ReleaseFrame pair and
  nothing else - transpose, software encode, OSD composite, JPEG and publish all
  move to the configured rate. There is no SDK call to reach for instead: T23
  1.3.0 exports no `IMP_FrameSource_SetFrameRate`, and `SetChnAttr`'s
  `outFrmRateNum` is precisely the field already proven not to reach this
  consumer. The gate keys off the **capture** timestamp (so kept frames are
  evenly spaced in the media time the published pts is derived from, with
  `ms_now_us()` substituting when libimp leaves `timeStamp` at 0, as
  `pts_sanitize()` already does for the same field) and advances a **fixed
  grid** by exactly one period per kept frame, so the long-run rate is capped at
  exactly `videoN.fps` even when the source ratio is not an integer. A
  quarter-period tolerance absorbs capture jitter - without it a frame arriving
  a few hundred us early is dropped and its successor lands a full source
  interval late, halving the rate in bursts. Two re-anchors keep a bad clock
  from wedging the gate shut (a ts more than 1 s behind the deadline is a
  reset/wrap; a deadline still in the past after the advance means the source
  stalled). It is a ceiling and never a source of latency: if a future libimp
  honours the divider for this consumer, nothing arrives early and the gate
  simply stops dropping.

  **Verified on the hardware above**, A/B with two binaries built from an
  identical tree differing only in this gate, two RTSP clients (rotated ch1 +
  bound ch0), 65 s per run:

  | | before | after |
  |---|---|---|
  | ch1 delivered fps (configured 15) | 29.37 | **14.96** |
  | ch1 video bitrate (configured 384 kbps) | 708 kbps | **429 kbps** |
  | `sw_rot_thread` CPU | 39.39% | **20.21%** |
  | daemon total CPU | 61.84% | **41.52%** |
  | ch1 non-monotonic DTS (ffmpeg) | 8 | **0** |
  | ch0 control (configured 25 fps) | 24.67 fps / 2160 kbps | 24.70 fps / 2191 kbps |

  With **five** concurrent clients on the rotated stream: 29.09-29.10 fps each
  and 20 non-monotonic DTS across the five before, against 14.97 fps each and
  **zero** after (thread 39.78% -> 20.35%, daemon 66.50% -> 44.28%). The rotate
  thread's share halved exactly as predicted. Stream metadata is unchanged and
  now truthful (`480x640`, `avg_frame_rate=15/1`); a snapshot confirms the
  picture is still correctly rotated with the OSD text upright and anchored to
  the rotated frame's top edge (the compose-order guard at the YuvEncode call
  still holds); and a client reconnect after churn resumes at 14.98 fps with
  zero DTS warnings. NOT reproduced: the finding's ~14.6 non-monotonic DTS/s
  under 5 clients - this baseline showed only 0.03-0.10/s per client, so that
  particular burst magnitude was situational, though its direction (20 -> 0) is
  confirmed.
- **RTSP: a partially received control request had no deadline, so a
  byte-trickling client could hold a client slot for hours** (`src/rtsp/rtsp.c`;
  found while assessing an external review, 2026-08-18). The control loop's
  only bound was `SO_RCVTIMEO` (30 s, set once on accept) - but that timer
  limits a *single* `recv()` and re-arms on every byte that arrives. A client
  sending one byte every 29 s therefore never trips it and never completes a
  request: the 4 KB buffer fills after ~34 h, and eight such connections occupy
  all `RTSP_MAX_CLIENTS` slots for that long, locking out every legitimate
  client without sending a single malformed packet. `mp4/httpd.c` had closed
  exactly this hole with its 5 s `hdr_deadline`; RTSP had not, and none of the
  four prior reviews flagged it. Fix: `RTSP_REQ_TIMEOUT_US` (10 s) bounds how
  long an **incomplete** request may stay pending, measured from the arrival of
  its first byte and re-armed whenever a complete request is consumed. Idle
  time *between* complete requests is deliberately left unbounded - gaps are
  normal on a control connection, and a peer that goes fully silent is already
  covered by `SO_RCVTIMEO`. Verified on the host sim: a 1-byte-per-2 s client
  is dropped after 12 s with a logged reason, while a connection idling 15 s
  between two complete `OPTIONS` requests is unaffected.
- **digest auth: the client's `realm` was used as a hash input without being
  checked against the realm the server advertises** (`src/auth.c`, both
  `auth_rtsp_digest()` and `auth_http_digest()`; raised by an external review,
  2026-08-18). `realm` was parsed from the `Authorization` header and fed
  straight into HA1 = MD5(`user:realm:pass`), while the server's own
  `AUTH_REALM` ("timps") was only ever *sent* in the 401, never compared
  against. This was **not** exploitable: HA1 is derived from the cleartext
  password on every request, so a forged realm changes both sides of the
  comparison alike and the client still needs the password - and the
  per-session nonce check blocks replay independently. It was nonetheless the
  server's value to state rather than the client's to choose. Fix: reject any
  response whose `realm` is not `AUTH_REALM`. Legitimate clients echo what the
  401 offered, so this is compatible by construction; verified against the host
  sim (correct realm authenticates, `realm="evil"` with an otherwise valid
  digest is rejected with 401).
- **day/night: the unsatisfiable-bar guard checked a different number from the
  gate it guards, so it stayed silent on the one camera it was written for**
  (`src/daynight_probe.h`, `src/daynight.c`; live incident cam-D
  192.168.1.100, 2026-08-16 ~10:03-11:28; design-notes generator C). The
  brightening hold compares `smooth_tg` against
  `baseline * (100+day_gain_pct)/200 * DN_BRIGHTEN_MARGIN`.
  `dn_bar_check()` was handed that expression **without** the margin. At
  `baseline = 326` the nominal bar is 260.8 - over the 256 sensor floor, so the
  guard said nothing - while the operative gate is 252.98, under it, so the
  sustained-brightening path was structurally dead. The camera sat in night
  mode in daylight for an hour with **zero diagnostic output**, and was
  recovered by hand by raising `total_gain_day_threshold` to 700 for that
  camera. The silent dead band is exactly `baseline` in [320.0, 329.9), and the
  guard fired correctly on either side of it (at 315 after a restart the
  nominal bar is 252 and it warned) - which is why this read as a camera quirk
  rather than an off-by-one multiplication. Fix: `dn_hold_gate()`, one
  definition of the value the hold actually compares against, called by the
  schedule *and* by both guard call sites - the arithmetic error was only
  possible because the guard re-derived the bar itself and so was free to drift
  from it. The log line now names the operative quantity ("brightening probe
  gate"). Refusing to plant an unsatisfiable baseline outright was considered
  and rejected with a measured reason - `night_baseline <= 0` makes the skip
  gate's `can_judge` false, so every periodic reconfirm would fire a physical
  probe, which on exactly the near-floor cameras this would target
  (cam-J and the closet, resting 256-268) re-creates the audible-clicking
  complaint the skip gate exists to fix; see the design notes.

- **day/night: `min_smooth_since_probe` was a running minimum, which defeated
  the reconfirm backoff entirely on a static scene** (`src/daynight_probe.h`,
  `src/daynight.c`; regression in the same-day fix below). A running minimum is
  an **order statistic** and, uniquely in this file, has no noise rejection at
  all: its expected depth grows without bound in the number of samples, so on a
  perfectly static dark scene it descends until it crosses the 0.97 anchor bar
  and suspends the backoff. The sample count is set by the reconfirm interval,
  which is precisely what the backoff lengthens, so the error is
  self-reinforcing in the wrong direction - longer backoff, more samples,
  deeper spurious minimum, suspension fires, backoff defeated. Measured on a
  static 3500 gain with realistic stochastic AGC noise and a real 3600s
  `night_reconfirm_s`: an audible IR-cut probe **every hour, all night**, 7
  board switches against a budget of 4, on a camera watching a room where
  nothing changed - and emitting log lines structurally identical to the ones
  corpus scenario 10 asserts as proof the fix works. Fix: a reading only enters
  the minimum once the gain has held there for `DN_BRIGHTEN_CONFIRM_MS`,
  implemented as a tumbling window whose *maximum* is what becomes eligible, so
  a value counts only if the gain stayed at or below it for the whole window.
  O(1) state, no ring buffer, same debounce shape and same constant the hold
  already uses. Durability is unchanged, so property 3 says exactly what it
  said before. A 5s AGC trough can no longer latch anything; corpus 10's dip
  spans ten windows. Note the sensitivity floor this implies and which the
  previous behaviour only appeared to beat: a dip must now be deeper than the
  scene's own noise band to count, so the real cam-H 23:21 dip (1599 vs
  a 1653 anchor, 3.3%) would not latch under realistic AGC noise. That is the
  correct trade - the alternative is no working backoff on any camera - and the
  periodic reconfirm still bounds recovery at one `night_reconfirm_s`.

### Changed
- **replay harness: the noise model is stochastic** (`scripts/dn-replay.py`).
  `noise_factor()` was a bounded sum of two sinusoids. A deterministic periodic
  signal has a fixed, finite set of extremes, so any running minimum over it
  converges after one period and then stops moving: **any defect whose
  behaviour depends on a statistic of a window of samples was structurally
  inexpressible**, at any `noise_pct`, for any duration. That is how eleven
  green scenarios reported zero click regressions while the reconfirm backoff
  was inoperative. Replaced with seeded gaussian noise (sigma = `noise_pct`/2)
  plus an AR(1) term for the short autocorrelation real AGC hunting has -
  genuinely stochastic so window statistics drift as they do in the field,
  seeded so a corpus failure can still be bisected. New optional `noise_seed`
  scenario key. Scenarios 11 and 12 carry a realistic 10-12%; scenario 10 stays
  at 3% and says why (the frozen-reference band it discriminates is at most
  `DN_HOLD_REF_LEAD` = 6% wide by construction, so it cannot both demonstrate
  that mechanism and carry fleet-level noise - scenario 12 is the noise
  scenario).
- **replay corpus: new scenario 12, the null hypothesis**
  (`scripts/dn-scenarios/12-static-night-null.json`). A static dark scene,
  stochastic noise, real 3600s reconfirm, four hours, asserting a **click
  floor** plus a `forbid_log` on the suspension line. Every other scenario
  asserts that *changed* evidence is eventually acted on; not one asserted the
  converse, and that gap shipped a bug. This is the only scenario in the corpus
  that fails when the machine becomes too *eager*, which is the direction every
  fix in this subsystem's record pushes.

- **day/night: turning a room light on took up to a full `night_reconfirm_s`
  to be noticed, instead of the ~30s the sustained-brightening path exists to
  deliver** (`src/daynight_probe.h`, `src/daynight.c`; cam-H
  2026-08-16, the third gate; design-notes generator D). With the two fixes
  below the mode did recover - but through the periodic reconfirm, i.e. up to
  an hour on a real camera's 3600s default. The fast path never fired, and the
  reason is generator D in its fastest-acting form yet:
  the hold's bar is `(100+day_gain_pct)/200` of the **live** `night_baseline`,
  and `night_baseline` drifts toward `smooth_tg`. So the instant a light comes
  on, the bar starts converging on the very reading it exists to detect. The
  bar is only 22.4% away and `DN_BASELINE_ALPHA` closes 22.4% in about **25s**,
  against a `DN_BRIGHTEN_CONFIRM_MS` of **30s** - the debounce loses that race
  by construction, for every event whose size is comparable to the bar itself.
  Traced tick by tick on the replay: a 23% light-on left the margin test 2.2%
  short at the instant the step completed and *falling* from there, so it never
  opened on any tick; 25s later the bar had dropped straight *through*
  `smooth_tg`, which takes the `>= bar` branch - and that branch re-arms and
  clears the hold. A permanently brighter room therefore read as "nothing has
  changed" from then on. Not merely slow: **erased**.
  Fix: `brighten_ref`, a frozen snapshot of the baseline taken while the scene
  is still at rest, which the hold's bar is derived from instead. Three details
  are load-bearing and each is pinned by a named property-test case:
  * It freezes at the 3% `DN_BRIGHTEN_MARGIN` band, not at the bar. Freezing
    at the bar is far too late - the bar is 22.4% away, so by the time the
    scene reaches it the baseline has been chasing for tens of seconds;
    measured, that late freeze captured 2353 where the true pre-event rest
    level was 2397, and 1.8% of contamination was itself enough to keep the
    margin shut.
  * The reference is the **max** of the frozen value and the live baseline.
    Without the max a stale-low reference hands a brighter scene a *lower* bar
    than a dimmer one gets - brighter evidence buying a later probe, the exact
    shape of `0f5fc80`/`14a1d61`. The property test finds it immediately: 228
    monotonicity violations.
  * The freeze is released once it leads the live baseline by more than
    `DN_HOLD_REF_LEAD` (6%). Frozen indefinitely it reintroduces `fad4f40`'s
    pre-dawn probe volley - the bar stands still, a dawn ramp walks into it,
    the probe fails, the baseline replants lower, the reference re-freezes
    there, repeat. Corpus scenario 09 caught that on the first run: six
    sustained-brightening pairs down one ramp, 14 board switches against a
    budget of 9. The release is the step-vs-ramp discriminator and the two
    numbers separate cleanly - a step contaminates the reference by 2.3%, a
    ramp the baseline can track separates them by 10-15%. Expressed as a
    divergence rather than a timer, which it is otherwise equivalent to (the
    drift rate is fixed, so "how far has it led" and "how long has it been
    frozen" are the same measurement), so `dn_next_probe()` still reads no
    clock but `now_ms`.
  Measured on corpus scenario 10: day at **t=2685, 35s** after the light-on
  completes, against t=3089 (489s) without it; the gate-reverted build fails
  `mode@2750` and runs 353s of wrong mode. Nothing about the debounce is
  relaxed - the arming edge, the 30s confirm, the failure ratchet, the
  `transition_s` dwell and the oscillation breaker are untouched, so a passing
  headlight is rejected exactly as before, and a named property case asserts
  that a scene returning to its resting level discards an in-progress hold
  rather than banking it. What the fix does *not* claim is recorded too: a
  fast, large light-on from a settled dark room (27% over 10s) was already
  caught before this change - the freeze **widens** the catchable band rather
  than creating it, and the band it adds is exactly where real room lights sit.
  New corpus scenario 11 pins the other side, a light-on too small for the
  fast path (12.5%), which must still recover via the reconfirm inside one
  `night_reconfirm_s` and must *not* fire the hold (`forbid_log`).

- **day/night: the camera did not react to a room light being switched on**
  (`src/daynight_probe.h`, `src/daynight.c`; live test, cam-H
  2026-08-16; design-notes generators E and the newly named F). Someone turned
  a room light off and back on in front of a deployed camera while the raw
  sensor register was polled over SSH. The sensor saw both edges perfectly -
  analog gain 85 -> 100 and back to 86, each reached in ~5 s and then held
  flat, which is `total_gain` 1614 -> 2233 -> 1649 (gain registers are log2,
  32 units per stop, so a 15-unit move is a **38%** `total_gain` move, not a
  15% one). The decision logic did not react to either edge in any way: no
  baseline-drift line, no brightening hold, no backoff suspension, no probe -
  and, traced through the schedule afterwards, would not have done for another
  eleven hours, when `probe_max_skip_s` came due. Two independent defects, both
  in `dn_next_probe()`:
  1. **The trend suspension forgot evidence it had already been shown.**
     `dn_trend_falling()` compared the *instantaneous* smoothed gain against
     the frozen `probe_fail_smooth` anchor, so it un-fired as readily as it
     fired. On the incident night it suspended an x4 backoff at 23:21:08 (gain
     1599 against a 1653 anchor) and pulled the reconfirm in from 03:12 to
     00:12 - and then the room dimmed on its own, the predicate went false,
     and the four hours came straight back, long before the deadline it had
     pulled in. The scene had been measured brighter than confirmed night; the
     schedule simply did not keep it. Fix: the evidence struct carries
     `min_smooth_since_probe`, the lowest smoothed gain since that anchor was
     frozen, and both `dn_trend_falling()` and the skip gate's ratchet-anchor
     override read it instead of the current tick. "The scene has been
     measurably brighter than confirmed night" is now a fact about the
     interval rather than about this instant, which is what the sentence always
     meant. Still a measurement rather than scheduler state, so
     `dn_next_probe()` stays pure and generator D's frozen-anchor rule still
     holds.
  2. **The failure ratchet borrowed a threshold calibrated for something
     else.** Its bar was `day_gain_pct`% (60%) of the anchor - but 60% is the
     day/night *pipeline* discriminator, 0.74 stops, sized for IR-cut
     transitions that move `total_gain` by orders of magnitude. The ratchet
     asks a different question ("is this new evidence, distinguishable from
     the evidence that already failed?"), which is a noise question. Cost,
     measured: the anchor latched at 1653 - simply where that room rests at
     night, which is where a failed reconfirm always latches it - so the bar
     demanded 992, i.e. analog gain 62 from a room that lives between 85 and
     100 all night. The bar sat below the entire scene's nightly range, so the
     sustained-brightening path was dead until dawn for any indoor-light-sized
     event. `dn_bar_reachable()` could not catch it: 992 clears the 256 sensor
     floor comfortably. Fix: a dedicated `DN_RATCHET_MARGIN`, one quarter stop
     (0.84), ~5x the 3% `DN_BRIGHTEN_MARGIN` noise bar and far outside the
     jitter in the fleet traces, but well inside what a light switch does. The
     incidents the ratchet exists for are all *same-level* re-fires (the
     pre-dawn tangent re-cross at 4898 against a 4906 bar; the cam-J
     dawn dip returning to the ~820 it was latched at) and remain blocked.
  Verified end to end by new replay-corpus scenario 10
  (`scripts/dn-scenarios/10-roomlight-20260816.json`), built against a copy of
  the current tree with the fix hunks reverted: pre-fix the machine never
  leaves night inside the run (4 board switches, longest wrong-mode run
  3100 s, `probe_max_skip_s` left at its 43200 default so the backstop cannot
  mask it); post-fix it recovers 489 s after the light comes on, inside one
  `night_reconfirm_s`. All nine pre-existing scenarios keep their **exact**
  pre-fix board-switch counts, including 03-noisy-night at 25% noise, so
  neither change costs a click. `tests/dn-probe-props.c` gains
  `assert_dip_monotone()` - the sequence property the old snapshot-only
  properties could not state ("evidence once measured is never worth less
  later") - plus the two `cam-H` cases by name; the sweep is unchanged
  at ~2.0 M assertions, 0 violations.

- **day/night: the reconfirm backoff kept stretching the probe interval while
  the scene was measurably getting brighter** (`src/daynight_probe.h`,
  `src/daynight.c`; design-notes generator E). A failed probe doubles the
  periodic-reconfirm interval, x1 -> x2 -> x4, on the premise that the
  darkness it just measured is confirmed and there is no point clunking the
  IR-cut hourly. That premise is a LEVEL test with no notion of direction, so
  it survived evidence contradicting it: on cam-L 2026-08-14 the backoff
  hit its x4 cap at 05:58 *while the gain was falling through three orders of
  magnitude*, and that cap is what turned a bad revert into a four-hour
  wrong-mode window; on a dim outbuilding 2026-08-13 the same cap put the recovering
  probe 4 h out while the baseline chased a day-level gain down. Fix: while
  the smoothed gain sits below `DN_BRIGHTEN_MARGIN` (97%) of
  `probe_fail_smooth` - the gain frozen at the instant a physical probe last
  *measured* genuine night, the same frozen anchor 14a1d61 introduced - the
  multiplier is SUSPENDED and the deadline falls back to one plain
  `night_reconfirm_s` after it was armed. Deliberately a suspension, not a
  retry ladder (design notes section 7: do not add escalation timers): it can
  only ever SHORTEN a deadline, never below `night_reconfirm_s`, so it cannot
  manufacture an extra probe beyond the un-backed-off schedule - it restores
  exactly the bound `night_reconfirm_s` was introduced (b3eec71) to provide.
  It costs **zero** additional IR-cut clicks in the case the backoff exists
  for: an unchanging dark scene sits at or above its own `probe_fail_smooth`,
  the trend test is false, and the multiplier applies unchanged. (Amended
  2026-08-16, when the test moved to a running minimum: the anchor is a single
  sample of a noisy signal while a minimum over a whole night is an
  extreme-value statistic, so a static-but-noisy scene *can* eventually hold
  the suspension on. The bound that survives is the one above - never more
  often than the un-backed-off schedule - and the measured cost on the corpus
  is still zero clicks.) Measured on
  the replay corpus (scenario 08, one 900 s reconfirm interval): recovery at
  t=1276 s instead of t=3976 s, longest wrong-mode run 174 s instead of
  2426 s, same number of board switches.

- **day/night: an unverified day was reverted to night mid-dawn, because the
  verification judged a gain LEVEL at one instant and was blind to the
  direction that level was travelling** (`src/daynight.c`; live incident
  cam-L, T23/SC2336, 2026-08-14). An unverified day - adopted at boot, or
  landed on by a reconfirm probe whose day-pipeline reading fell inside the
  dead-zone - is re-read once at its deadline and reverted to night if the
  reading is still ambiguous. That rule cannot tell the scene it exists to
  protect against (a camera booted after dark on a stale persisted day,
  rendering black) from a scene in free fall through the dead-zone toward
  daylight, and dawn is exactly the second one. Live: four probes down the
  dawn ramp read day-pipeline gain 9024 -> 4813 -> 2425 -> 708, the last two
  landing in the dead-zone and reverting five minutes later at 1436 and 452 -
  each a 36-41% FALL since the reading that armed the deadline, i.e.
  unmistakably dawn. Each revert is additionally accounted as a failed probe,
  so it doubled the reconfirm backoff and latched the brightening ratchet
  lower; the second one latched it at 315, putting its bar (189) below the
  sensor's own night-pipeline gain floor (~256 = 1.0x) where no reading can
  ever satisfy it. With the brightening path dead and the backoff at its x4
  cap, the next periodic reconfirm was 4 h out and the camera rendered IR-mode
  video in broad daylight from 06:20 until a manual service restart at 08:07 -
  a restart that re-decided from scratch and read *day* immediately off the
  very same gain (257), i.e. the machine was holding a belief a cold start
  contradicts instantly. Fix: at the deadline, revert only once the
  improvement has STOPPED. If the metric has moved at least
  `DN_DAY_VERIFY_FALL` (10%) better than the reading that armed the deadline,
  re-arm for another `min(night_reconfirm_s, 300 s)` and re-anchor on the new
  reading instead. It can only ever DELAY a revert - it never causes a switch
  and costs zero IR-cut clicks (strictly fewer than before: the incident's
  second probe pair never happens at all); a darkening scene cannot buy an
  extension, and a genuinely dark one rails above
  `total_gain_night_threshold`, which is tested first and reverts within the
  ordinary hysteresis regardless of any deadline. The anchor ratchets down on
  every extension, so noise cannot sustain it, and the rule is
  self-terminating rather than merely bounded: each extension moves the metric
  >=10% closer to the day threshold, at most ~22 of them from the top of the
  dead-zone at the default thresholds. Mirrored into the brightness-fallback
  path. Verified in `timpsd-sim` against both shapes: a dawn ramp through the
  dead-zone (2383 -> 1387 -> 807 -> 450 -> 279) now extends three times and
  confirms day with **zero** board switches, while a static dead-zone reading
  still reverts to night on the first deadline exactly as before.
- **day/night: periodic reconfirm's skip gate kept re-arming instead of
  probing while a failure ratchet was outstanding, because "solidly night"
  was judged against a baseline the same failed probe was busy dragging
  down** (`src/daynight.c`; live incident, a dim outbuilding T31/SC2336, 2026-08-13).
  A sustained-brightening probe failed at gain 284, latching
  `probe_fail_smooth=284`; over the next 2.5 h the camera was visibly
  daytime (gain 257-266) but the periodic reconfirm's skip gate kept
  silently re-arming instead of firing a real probe, because
  `night_baseline` drifts toward the current (wrongly-classified) gain
  every tick, unconditionally - two independent "verify before trusting"
  mechanisms (the ratchet and the passive-evidence skip) ended up
  validating each other instead of either being the other's escape hatch.
  Only a manual service restart (replanting the baseline from scratch)
  recovered it; the 12 h `probe_max_skip_s` backstop was the sole
  remaining net, well inside its bound but a poor substitute for the
  hourly-scale reconfirm that should have caught this. Fix: while a
  ratchet is outstanding, also require gain to not have moved meaningfully
  brighter than `probe_fail_smooth` - a frozen snapshot from the moment a
  probe last physically checked and found genuine night, immune to the
  baseline's ongoing chase. Reuses `DN_BRIGHTEN_MARGIN`, no new tunable; a
  flat/dark scene still sits at or above its own `probe_fail_smooth` and
  keeps skipping exactly as before - only genuine further brightening past
  the last-checked point loses the skip.
- **day/night: switching felt sluggish - the sustained-brightening confirm
  halved, 60 s -> 30 s** (`src/daynight.c`, `DN_BRIGHTEN_CONFIRM_MS`).
  Since b4a54f0 removed the direct adaptive night->day switch, this hold
  *is* the entire night->day latency for the everyday "a light came on"
  case: the smoothed gain reaches the probe bar within ~2-11 s of the
  step, so the 60 s confirm was ~85% of the wait. The hold does two jobs
  and only one is load-bearing at this duration: transient rejection (a
  30-60 s brightening now buys one probe pair where it bought none,
  bounded by the same ratchet to at most one pair per night entry, same
  as at 60 s) and letting `smooth_tg` converge to the dip floor before the
  ratchet latches on it - the EMA residual is 0.9^N, so 30 s = 60 ticks is
  99.8% converged (on the cam-J dawn numbers the ratchet latches at
  838 instead of ~820, a 2% shift in a bar that sits at 60% of it).
  Deliberately unchanged: `night_reconfirm_s`, which governs only the
  worst-case self-heal backstop, not everyday switching.
- **day/night: dawn-time flip pairs surviving the adaptive baseline fix
  below, because the direct night->day switch was still reachable AFTER
  the baseline plants** (`src/daynight.c`; observed live on cam-J
  the morning after deploying the fix above: resting night gain a stable
  10856 for hours, then dawn dipped it to ~820 - under the adaptive day
  trigger 6514 - which fired the direct switch after just 5 s hysteresis,
  preempting the sustained-brightening probe 4 s into its 60 s confirm.
  The day pipeline then read gain 8192 (still dark) and reverted; because
  both flips were genuine (non-probe) the revert took the branch that
  RESETS the failure ratchet instead of latching it, so the identical pair
  repeated on every dawn fluctuation - 5 audible IR-cut pairs in one
  morning, each >60 s apart so the oscillation breaker never tripped). The
  night/IR pipeline is structurally unreliable here regardless of baseline
  freshness: with the IR-cut open the sensor sees visible+NIR, so a level
  reading "day" through it can read solidly "night" through the closed-
  IR-cut day pipeline. Fix: in the adaptive regime (`0 < day_gain_pct <
  100`) night->day is now exclusively probe-mediated, before *and* after
  the baseline plants - routing dawn through the 60 s brightening hold
  lets `smooth_tg` converge to the true dip floor, so a failed probe
  latches `probe_fail_smooth` at that floor and the ratchet then requires
  a strictly deeper dip to re-fire, so the same dawn fluctuation can't
  repeat (at most one audible probe pair per dawn, zero if the dip is
  under 60 s). `day_gain_pct<=0` keeps the legacy fixed-threshold direct
  switch; `day_gain_pct>=100` (where the brightening probe is gated off)
  keeps the old post-baseline direct switch so that edge doesn't lose its
  night->day path. Cost: adaptive night->day latency goes from 5 s to the
  probe's 60 s confirm - the same price the pre-baseline window and the
  marginal brightening band already pay.
- **day/night: perpetual flip loop + oscillation-breaker freeze cycle on
  cameras whose IR-lit night gain is at/below the static day threshold**
  (`src/daynight.c`; observed live on cam-J, T20/jxf22, in a
  genuinely dark room with very strong IR return - resting night gain
  ~256-268 vs the default `total_gain_day_threshold` 300, breaker firing
  every ~25 min indefinitely, latterly 13 s flip cycles at every 600 s
  freeze expiry). Three compounding causes, three fixes:
  1. the adaptive night **baseline was planted mid-AE-descent** (fixed 30 s
     delay; the log showed baselines of 10856/5148 while the gain was still
     collapsing toward ~800), putting the derived day trigger above the
     resting level - the plant is now additionally gated on the existing
     `dn_ae_stable()` ring, bounded by `baseline_delay_s +
     boot_settle_max_s` (and `boot_stable_pct=0` keeps the old behaviour);
  2. `dn_day_trigger()` **floored the adaptive trigger at the static day
     threshold even when that floor sat ABOVE the measured baseline**,
     which is a perpetual false "day" verdict - the floor now applies only
     while it is below the baseline; in the inverted regime the trigger
     stays purely adaptive and day detection is owned by the probe
     machinery (the 2026-08-02 too-low-baseline concern the floor was
     built for is covered by exactly those probes);
  3. before the baseline exists, a night-pipeline gain under the static
     threshold is ambiguous between "lights on" and "strong IR return in
     darkness" - the **full switch in that window is replaced by a probe**
     (real light sticks in day within seconds; darkness reverts cheaply,
     outside the oscillation-breaker's flip count, and the
     `probe_fail_smooth` ratchet blocks an identical re-fire on the next
     night entry), so the loop terminates after at most one probe pair.
  NOT a state-machine timer bug: the suspicious "confirming 60s one second
  after the baseline" log line marks the *start* of the 60 s brightening
  hold (target duration), not its completion, and every brighten/probe/
  smooth state is correctly reset on each switch - the flips came from the
  trigger paths above. The breaker itself worked as designed; its
  "IR-reflection" wording is its generic hypothesis text. Physical note:
  gain ~1x under IR in a dark room means the sensor receives a LOT of IR -
  after this camera's recent disassembly/reassembly, internal reflection
  (lens smudge, baffle/IR-cut seating) is the likely physical amplifier
  and worth a hands-on check, but the state machine must not loop on it
  regardless. `day_gain_pct=0` disables all three changes (legacy plain
  thresholds).
- **Follow-up to the RTCP SR clock fix below: the SR anchor wobbled by the
  fanqueue latency, re-timing ffmpeg's RTCP-driven timeline once per SR**
  (`src/rtsp/rtsp.c` anchor call sites, `src/hub.c`): the first version of
  the fix paired each sent packet's media timestamp with the sender loop's
  ITERATION-TOP clock read. On a healthy session those coincide, but during
  a TCP-backpressure drain the packets being sent were captured hundreds of
  ms earlier, so each SR sent mid-drain advertised a differently-shifted
  NTP<->RTP mapping. ffmpeg re-times the stream on every SR: the result was
  "Non-monotonic DTS" warning waves on the plain TCP audio+video path -
  one overshot packet, then real timestamps climbing back to the bogus
  peak - with wave amplitude matching the capture's max delivery gap
  (rtcpfix-camC: 4 warnings; rtcpfix-camA: 17, waves of ~370 ms
  against a 0.43 s max gap; this path had been warning-free on every prior
  run because the OLD bug's error was near-constant and receivers absorb a
  constant offset silently). The anchor now uses the packet's hub publish
  stamp (`p->enq_us`, stamped unconditionally in hub_publish/_take now -
  one clock read per published frame per SOURCE, ~25-40/s, not per
  subscriber), which is the instant the media timestamp was actually
  current, immune to how long the packet later sat in the queue. A/B on
  timpsd-sim with induced reader stalls (SIGSTOP bursts): pre-fix binary
  reproduces the Non-monotonic warnings, fixed binary is clean, the benign
  one-per-session "Timestamps are unset" line is unchanged in both.
- **RTCP SR paired its NTP timestamp with an RTP timestamp computed on the
  wrong clock** (`src/rtsp/rtp.c` `rtcp_wr_sr()`; regression shipped in
  v1.8.5, 365162d): the stale-pairing fix was right to re-sample NTP fresh,
  but its RTP side (`now_us - t->pts0`) assumed hub pts values live on
  `ms_now_us()`'s clock. They do not - `hal_ingenic` publishes
  `pts_sanitize()` output (which leads/lags the monotonic clock while the
  sanitizer slews, perpetually on sensors whose real fps differs from the
  configured one, e.g. cam-L's 25.42 vs 25), and `hal_sim` publishes
  g_epoch-relative values. The SR then contradicted the media timestamps by
  exactly that offset; ffmpeg's RTCP NTP-sync path (active whenever
  audio+video are both SETUP) rebased the stream timeline once the SRs
  arrived and invalidated already-queued video AUs to NOPTS. With audio
  muxed alongside that is survivable, but a video-only (`-an`) matroska
  `-c copy` client dies fatally ("Can't write packet with unknown
  timestamp") when a NOPTS AU lands after the first cluster opened - QA
  13b's "isolation not holding" FAIL: both healthy clients aborted within
  ~1 s, 4/4 deterministic across two cam-L runs, while the stalled client
  was innocent (T31/T20 boards with well-behaved pts passed the same
  phase). The SR now extrapolates from the last sent packet's media
  timestamp paired with the sender loop's monotonic stamp
  (`rtp_sr_anchor()`, both subtractions within a single clock each), so it
  is fresh AND consistent with the media timeline, across send stalls too.
  Reproduced and verified against `timpsd-sim` (pre-fix: ffmpeg reported a
  video start_time equal to host uptime, 41756 s; post-fix: sane 0-based
  timelines, and 2 healthy `-an` clients ran a full 30 s beside a
  deaf/stalled interleaved client with zero errors). The single benign
  "Timestamps are unset for stream 0" first-AU warning that predates
  v1.8.5 remains - it is inherent ffmpeg receiver behavior for any
  two-stream RTSP server and harmless. +29 bytes `.text` (sim build).
- **`videoN.gop` ran at DOUBLE the configured value on every new-API SoC**
  (`src/hal/hal_ingenic.c`, `enc_create()` `ENC_NEW_API` path - T31, C100,
  T40, T41): the keyframe interval was accepted, clamped, persisted and
  faithfully echoed by `/control`, while the encoder quietly used `2 * gop`.
  `IMP_Encoder_SetDefaultParam()`'s `uMaxSameSenceCnt` argument is not a
  "same scene" hint - every vendored new-API `imp_encoder.h` documents it as
  `GOPLength = uGopLength * uMaxSameSenceCnt, Default is 2`, so passing the
  documented default 2 alongside `uGopLength = v->gop` doubled it. Measured on
  a T31 (`cinnado_d1_t31l_sc2336`, `video1.gop=50` @ 25 fps): IDRs landed
  exactly 4.000 s apart (100 frames) instead of 2.000 s, on both the main and
  the sub stream (the path is shared by every stream). Now passes 1 and
  re-asserts `gopAttr.uGopLength` / `gopAttr.uMaxSameSenceCnt` explicitly, so
  the effective GOP no longer depends on how a given libimp build folds the
  argument into the struct. Classic-API SoCs (T10..T30) were never affected -
  they set `rcAttr.maxGop = v->gop` directly. **Note:** cameras will now emit
  twice as many keyframes as they did before, i.e. the delivered bitrate rises
  toward the configured target; that is the configured behaviour, but raise
  `videoN.gop` if you were unknowingly relying on the doubled interval.
  Found by the new `--test-encoder` QA section (v1.8.5), +8 bytes `.text`.

- **fMP4 clients could receive corrupted mid-GOP video after a queue
  eviction** (`src/mp4/httpd.c`, `stream_mp4()`): the adaptive-drop resync
  only triggered on an evicted *keyframe* or on the slot-count high-water
  mark, but a fanqueue can evict without tripping either - the `FQ_MAX_BYTES`
  byte budget binds below `MS_MP4_DROP_HIWAT` slots during a bitrate spike
  (2 MB / 48 slots = ~43 KB/frame, an ordinary 1080p motion burst), and an
  eviction hole shorter than one GOP need not contain a keyframe. The client
  then resumed on mid-GOP P-frames referencing AUs it never received - the
  silent-corruption case adaptive drop was built to prevent, and the same
  defect rtsp.c already heals via `fanqueue_take_dropped()`. Observed in the
  cam-L (T23, weak atbm6062 WiFi) QA capture 2026-08-11: three ~1.4-1.6 s
  eviction holes each resuming on a non-keyframe. Any eviction now arms the
  adaptive freeze-until-keyframe (and, with `http.adaptive_drop=0`, a
  rate-limited IDR request, mirroring rtsp.c). Sim binary size unchanged
  (193616 -> 193616 bytes).

- **day/night: silent decision/ISP desync when the board hook chain fails**
  (`src/daynight.c`, re-assert block): timps by design never writes
  `image.running_mode` itself - the board `switch_cmd` script backgrounds the
  `color` script, which curls a POST back to `/control` (fire-and-forget,
  output discarded). A lost/failed POST left `daynight.mode` and the ISP
  silently disagreeing until the next transition, with nothing in the logs.
  The post-switch re-assert (8 s after a switch, long past the ~1 s hook
  latency measured on real T20+T31 boards) now WARNs when `running_mode`
  still contradicts the switched mode, naming the hook chain. Deliberately
  WARN-only: re-running `switch_cmd` there would clobber a legitimate manual
  override, which the re-assert intentionally honours. Combined `.text`
  delta for this + the fMP4 eviction fix above: +471 bytes (sim build).

### Testing
- **Scenario `16-shed-light-measured` asserted a capability it deliberately
  withholds, and so failed on every build.** It demanded a switch to day on a
  measured lit-shed event, but supplies no `night_gain_noir` curve - so the
  harness leaves `daynight.irprobe_cmd` unset and the machine's only route out
  of night is the audible probe judged against the absolute `day_gain`. The
  measured day pipeline reads ~3700 against a 768 threshold, so that judgement
  can only ever come back "night". That is a scenario defect, not a daemon
  defect, and it was failing *before* the trend work as well. It is now the
  **negative control** of the pair 16/19 on the same measured event: without a
  third optical state, staying night is the only verdict the evidence
  supports, and the machine must reach it quietly (2 switches, the boot
  verification, and `probe confirmed day` forbidden). Scenario 19 hands the
  same event a `night_gain_noir` curve and gets the opposite, correct answer
  out of the same code - which is the whole value of the ratio, and is only
  legible because 16 keeps the third curve away.
- **`scripts/dn-replay.py`: a scenario that threw before its first assertion
  reported `RESULT: PASS`.** `emit()` runs from a `finally`, and the
  `aborted` flag only covered the virtual-clock handshake (which raises
  `SystemExit`); anything else - a sim binary that could not be spawned, for
  instance - printed a green scenario with no assertions under it. A run with
  zero checks is now reported as `ABORTED` and fails. Related: the trace
  parsers tested `len(p) == 10` for a row, so appending a diagnostic column to
  `daynight.trace_path` would have turned every trace into "empty" and every
  monotonicity check into a vacuous pass; both now test `>=`.
- **`scripts/dn-trend-eval.py` measured half a verdict.** It reported the
  false-fire floor of the two-EMA detector but never whether it *detects*
  anything - and a threshold of zero has a perfect false-fire rate. It also
  counted fires while the camera was in day mode, which the daemon never does,
  and defaulted to `--slow 15`, a value the design had already rejected. It
  now models path T as shipped (same `dt/tau` coefficient as
  `dn_ema_alpha()`, same 3/60 constants, same 75% bar), counts fires only over
  night-mode samples, and reports dawn detections beside the false-fire rate.
- **`dn_next_probe()` is now property-tested** (`tests/dn-probe-props.c`,
  `make dn-props`, run as corpus entry `00` by
  `scripts/dn-replay.py --all`). Collapsing the probe schedule into one pure
  function over one typed evidence struct makes the counterfactual reachable
  - "what would this build have done had the scene been slightly brighter at
  that instant" - which is what every stuck-mode incident in this subsystem
  turned on and which a replay can never ask, because a running machine only
  visits the evidence its own decisions produce. Two properties over ~217 k
  evidence points / ~1.0 M assertions per run, exhaustive rather than random
  so it is reproducible: **monotonicity** (brighter evidence must never buy a
  *later* correction - violated by `0f5fc80`, `14a1d61` and the 2026-08-14
  incident alike) and the **reconfirm bound** (once the frozen anchor says
  the scene is brighter than the night a probe actually measured, the
  correction may not land later than one un-backed-off `night_reconfirm_s`
  after the deadline was armed - monotonicity alone is satisfied by a
  schedule that is uniformly four hours late). Runs in well under a second,
  needs no HAL, no config and no threads.
- **The replay corpus is now shown to discriminate, not assumed to.** Each of
  the two scenarios whose fix is a *decision* rule rather than a new log line
  was re-run against a build with exactly that rule disabled, and must fail
  it on BEHAVIOURAL assertions: `08-baseline-chase-14a1d61` without the
  ratchet-anchor override never leaves night (wrong-mode 4450 s vs the 900 s
  bound) and without the trend suspension recovers only at the x4 deadline
  (2426 s); `09-dawn-ramp-20260814` without 19dcd74's still-brightening
  extension holds night for 3518 s past the point the day pipeline reads
  daylight. Scenario 08's bounds are tightened from backoff-cap-aware
  (3800 s) to the design notes' actual invariant, T = one `night_reconfirm_s`
  (900 s), now that the backoff is no longer trend-blind.
- **`scripts/dn-replay.py` refuses to run a sim binary that ignores the
  virtual clock** (`SimRun.check_clock`, plus the scale banner the sim now
  prints at startup). A tree older than `e06bf41` has no `MS_CLOCK_SCALE`
  hook, silently drops `SIM_CFLAGS` and runs in REAL time while the harness
  keeps feeding the scenario 60x faster than the machine experiences it: no
  deadline is ever reached, the incident cascade cannot occur, and the run
  comes back green on every behavioural assertion. That false negative reads
  exactly like "this scenario does not discriminate" and has already been
  mistaken for it once. The handshake is now a hard error naming the correct
  way to build a negative control - revert the fix's hunk in a copy of the
  CURRENT tree, which keeps the clock/trace contract while isolating the
  behaviour under test.
- `scripts/timps-qa.sh` **13b (`--test-hostile`)**: the verdict now
  distinguishes healthy-client DEATH from STARVATION - a fatal ffmpeg muxer
  abort zeroes the frame counts exactly like starvation, but means the
  server delivered data with a broken timestamp and the client gave up. The
  2026-08-11 cam-L FAIL read "fell to 0.0 fps because ONE client stopped
  reading" while both clients had aborted in ~1 s on the RTCP SR regression
  above; a WARN naming the abort (and pointing at timestamp anomalies
  first) now precedes the fps verdicts whenever the client logs show one.
- `scripts/timps-qa.sh` `analyze_stream()`: the ffmpeg-warning verdict for
  **UDP** captures now separates `RTP: missed N packets` lines (inherent
  transport loss - UDP RTSP has no retransmission by design) from real
  decode/timestamp warnings, which keep the strict zero-tolerance ladder on
  every transport. Loss is judged as a RATE against the estimated datagram
  count (capture bytes / the 1200-byte default `rtsp.mtu`; undercounting
  small audio packets errs strict): <=0.5% -> WARN naming it ordinary
  residual WiFi loss, above -> still FAIL (genuinely degraded path).
  Grounded in the cam-A 2026-08-11 run: 8 single-packet, evenly scattered
  losses over ~6100 datagrams (0.13%) with every other metric clean and the
  TCP capture from the same run at zero warnings - TCP retransmit masks the
  identical underlying loss, UDP correctly surfaces it; a sender burst/
  pacing defect would instead lose multi-packet runs clustered at IDR
  bursts. Previously any 4th lost packet in 30s hard-FAILed the run.
- `scripts/timps-qa.sh` **8h (`--test-daynight`)**: the first two hardware
  runs (T31, a dim outbuilding + T20, cam-K, 2026-08-11) each produced one FAIL -
  seemingly "night direction broken, day fine" on both - and BOTH were test
  artifacts, differently caused:
  - *cam-K*: the camera sat in genuine night when the test began
    (`control.json` at run start: `daynight.mode=1`), so the forced-night
    phase confirmed an already-night camera vacuously - no transition, no
    hook run - and the hook-count check FAILed a working chain. 8h now
    reads the LIVE starting state and, when already night, forces a fresh
    DAY state first so both directions are real edges; the hook-count
    baselines are taken after that precondition switch.
  - *a dim outbuilding*: the `image.running_mode` read-back was a single-shot read
    taken as little as ~0.2 s after `daynight.mode` flipped, racing the
    asynchronous board hook chain (~0.3-1.5 s when idle, more under QA
    load, up to curl's 5 s timeout legitimately) - a coin-flip false FAIL.
    Both directions now poll `running_mode` for up to 10 s before ruling,
    report the observed latency on PASS, and the FAIL text explains that
    timps never writes `running_mode` itself and points at the on-camera
    chain (`switch_cmd` script, `thingino.json` `daynight.controls.color`,
    `/usr/sbin/color`). The day-direction verdict is also no longer
    vacuous: if night never reached `running_mode=1`, the day phase's
    0-read is reported as "not a real edge, no verdict" instead of PASS.
  Also fixed: the hook-count delta now requires the *baseline* logread
  samples too (an empty baseline plus stale history could fabricate an
  invocation), and the restore no longer posts empty `time_night_start`/
  `time_day_start` strings for cameras that had none (the server ignores
  empty, which silently left the TEST windows persisted - visible in both
  runs' post-reboot thread banners).
- `scripts/timps-qa.sh` `av_skew()` + the A/V-skew verdict in
  `analyze_stream()`: a transport dropout hole overlapping the 2 s warmup
  boundary could fake a seconds-large "A/V skew". The start reference was
  each track's *own* first post-warmup packet, so the two references could
  land on opposite sides of a delivery hole - packets that were never
  contemporaneous. Observed on cam-L 2026-08-11: a lone keyframe at 2.060 s
  inside a startup dropout vs audio resuming at 3.558 s read as
  `start=1.498s end=0.014s drift=-1.484s` -> a false `[FAIL] out of sync /
  growing` on a stream whose tracks were locked (0.014 s) wherever both
  flowed; the real finding (fanqueue eviction dropouts on a weak link) was
  already correctly WARNed by the max-gap checks. The start reference is now
  the first post-warmup *audio* packet paired with the *video packet nearest
  to it in time* (end/drift stay last-minus-last, so genuine rate divergence
  is still fully visible), and the verdict distinguishes the two shapes:
  PTS are wall-locked, so dropouts shrink neither track's span while real
  divergence opens a span difference of about the drift's size - a large
  drift with agreeing spans plus a >1 s max-gap now downgrades to a WARN
  naming the dropout instead of a bogus out-of-sync FAIL. Healthy-stream
  values are unchanged (verified against the same run's three RTSP captures).
- `scripts/timps-qa.sh` **8g (`--test-encoder`)**: the bitrate check now
  measures what the substream actually delivers *before* changing anything and
  then aims the new target *below* that. A bitrate target is a ceiling, so
  raising it cannot move a stream that is already quality- or content-limited
  (`videoN.min_qp` floor on a static scene) - the old "is the measured value
  closer to the new number or the old one?" heuristic hard-FAILED a perfectly
  healthy T31 encoder for that reason. A lowered ceiling always binds, so the
  verdict is now sharp in both directions; the un-measurable upward fallback
  can only WARN. The cbr-vs-vbr variance comparison gained the same guard.
- `scripts/timps-qa.sh` **13b (`--test-hostile`)**: the isolation verdict now
  compares the healthy clients against the baseline phase measured moments
  earlier instead of against nominal fps. Isolation is a differential
  question; comparing to nominal re-reported section 3's "this SoC does not
  sustain its configured fps" finding as a bogus isolation FAIL (observed:
  baseline 18.2 fps -> 18.1 fps with a stalled client attached, i.e. isolation
  was holding).

## [1.8.5] - 2026-08-10

### Fixed
- **RTCP Sender Report pairs a stale RTP timestamp with a fresh NTP
  timestamp** (`src/rtsp/rtp.c`): players that reconstruct wall-clock PTS from
  RTCP SR data (ffmpeg, mpv) could see the video/audio timeline jump backward
  or forward - a universal burst on every fresh connection, plus recurring
  jumps roughly every 15-25s during playback, worse on cameras with large or
  frequent IDR frames (noisy night scenes especially). Root cause: a 2026-08-07
  perf change (single `ms_now_us()` read per `stream_loop()` iteration) made
  the RTP-timestamp side of the SR use a `now_us` value that could be seconds
  stale by the time it was written - the AU send earlier in that same
  iteration can block for a while under TCP backpressure on a large IDR -
  while the SR's NTP field was still sampled fresh. `rtp_maybe_sr()` now
  re-samples the monotonic clock immediately before writing the SR, once one
  is actually due, so both halves of the pairing are sampled back-to-back
  again. The server's own RTP timestamps were never wrong; only the SR's
  internal NTP<->RTP mapping was. Root-caused via a live report of mpv
  repeatedly self-pausing, confirmed with raw TCP-interleaved packet capture,
  independently reviewed before shipping.

### Testing
- `scripts/timps-qa.sh`: fixed a QA-script bug that let the above regression
  through every prior QA/soak run undetected - the "no ffmpeg decode/timestamp
  warnings" check grepped for `non-monotonous`, but ffmpeg's actual muxer
  wording is `Non-monotonic` - the pattern never matched, so this whole class
  of warning was silently invisible in every `analyze_stream` call (stream
  integrity, fMP4, SRT, and the long-running soak section all reuse it).

## [1.8.4] - 2026-08-09

### Fixed
- **hflip/vflip/running_mode reverting mid-run, no reboot involved**
  (`hal_ingenic.c`): a camera could silently flip back to unflipped (or the
  wrong day/night mode) hours after boot, with `/control` still reporting the
  correct config the whole time - only a live re-POST of the same value (or a
  full daemon restart) fixed the image, since nothing had actually changed the
  config. Observed live on a T23/sc2336 board after a normal idle-viewer
  reconnect cycle (chn0 going idle when no one is watching, then re-enabling
  for a later viewer) with no crash or reboot in between. `fs_use()` now
  self-heals: every genuine framesource-chn0 enable edge re-applies
  hflip/vflip/running_mode, and a running_mode change now also re-asserts
  hflip/vflip as a belt-and-braces measure in case a day/night switch alone
  can trigger the same reset mid-stream. The existing boot-time and
  `/control`-POST latch kicks (v1.8.2/v1.8.3) remain for the separate
  "apply while chn0 is genuinely idle" case; this closes the "value already
  applied but silently lost" gap they didn't cover.

## [1.8.3] - 2026-08-09

### Fixed
- **Audio idle-resume A/V skew** (`hal_ingenic.c`): unlike the video encoder,
  the audio input is never stopped while idle - it keeps capturing into its
  FIFO the whole time. Draining that stale backlog on resume could ratchet
  the v1.8.2 audio pts sanitizer ahead of real time with no way back, showing
  up as several seconds of A/V skew on a fresh `/stream.mp4` connection
  (RTSP was unaffected). Fixed by flushing the stale AI backlog on
  idle-to-active resume (mirroring the video encoder's own idle teardown)
  and hardening the pts sanitizer's fallback so it can never run ahead of
  the wall clock.
- **hflip/vflip not taking effect at boot** (`hal_ingenic.c`, T23): a camera
  configured with `image.hflip=1`/`image.vflip=1` could boot with the image
  unflipped despite the correct config, only "fixing itself" after a live
  `/control` toggle. Root cause: like `image.running_mode` (fixed earlier),
  the ISP only latches a pending hflip/vflip change while framesource
  channel 0 is actively delivering frames - and on the on-demand pipeline,
  chn0 is idle at boot before any client connects, so the boot-time apply
  never took effect. Generalized the existing running_mode latch-kick
  mechanism to also cover hflip/vflip, both at boot and on every live
  `/control` change.
- **Non-self-correcting A/V drift after a capture stall** (`hal_ingenic.c`):
  the v1.8.2 pts sanitizer's accept path could lock permanently to a
  hardware-clock offset that had drifted from the wall clock by any amount
  under its threshold - and since video and audio use different thresholds,
  a real stall could leave one track locked to the drift while the other
  resynced, producing a persistent A/V skew (observed as 0.9s+ after a
  real-hardware capture stall). Added a slow, bounded self-correction
  (NTP-style slew) so any accepted drift converges back toward zero over
  time instead of freezing in place, without affecting legitimate
  multi-second gap preservation or introducing visible per-frame jitter.

## [1.8.2] - 2026-08-09

### Fixed
- **Video RTP/fMP4/SRT timestamps** (`hal_ingenic.c`): the video publish path
  stamped every frame with `ms_now_us()` (wall-clock time at the moment the
  publish thread happened to run) instead of the encoder's actual per-frame
  capture timestamp. This carried publish-thread scheduling jitter and, after
  any encoder-poll hiccup, burst several frames with near-identical stamps as
  the backlog drained - non-monotonic timestamps that made mpv report "No
  video PTS! Making something up" / "Invalid video timestamp" over RTSP
  (reported against `cinnado_d1_t31l_sc2336_atbm6031`). New `pts_sanitize()`
  reprojects the encoder's real capture clock (`IMPEncoderPack.timestamp` /
  `IMPFrameInfo.timeStamp`) onto the existing `ms_now_us()` timebase via a
  per-stream offset, so RTCP SR / fMP4 tfdt / SRT PES see no timebase shift,
  only jitter removal - with a monotonicity + wall-clock-skew sanity check
  and safe fallback when the hardware value looks bad.
- **Audio timestamps, same bug class**: audio was also stamped with
  `ms_now_us()` at publish time. RTP's audio timeline is sample-count-driven
  and unaffected, but the gap-repair heuristics that consume the publish
  pts (`audio_gap_resync()`, fMP4's M2 audio re-anchor) reacted to the
  jittery stamp - a publish-thread stall that lost no samples (the AI FIFO
  buffered and burst them) looked like a gap and inserted phantom samples,
  drifting the audio timeline over long uptimes. Now uses the same
  `pts_sanitize()` helper with its own per-channel state and a tighter,
  FIFO-sized skew tolerance.
- **Audio idle-resume A/V skew**: fixing the above surfaced a real
  regression, caught by hardware QA: unlike the video encoder (which stops
  capturing while idle), the audio input is never stopped while idle - it
  keeps capturing into its FIFO the whole time. On resume, draining that
  stale backlog as a fast burst could ratchet the sanitized audio pts ahead
  of real time with no way back, showing up as several seconds of A/V skew
  on a fresh `/stream.mp4` connection (RTSP was unaffected - each RTP track
  re-anchors to NTP independently). Fixed by flushing the stale AI backlog
  on idle-to-active resume (mirroring the video encoder's own idle
  teardown) and hardening `pts_sanitize()`'s fallback so the sanitized pts
  can never run ahead of the wall clock.
- **`act_wait()`**: the only `CLOCK_REALTIME` condition-variable wait with no
  predicate loop in the codebase (everywhere else uses `CLOCK_MONOTONIC` for
  exactly this reason). Closed a lost-wakeup race on the stream-start path
  and removed a window where an NTP step (common shortly after boot, exactly
  when the first viewer often connects) could stretch the 1s idle-wait
  timeout, adding up to a second of avoidable latency when opening a live
  view from idle.
- **WebUI live-preview reconnect** (`mp4/httpd.c`): the fMP4/MSE preview
  player had no reconnect logic at all. The server's 15s `SO_SNDTIMEO`
  correctly kills an idle connection when a backgrounded browser tab
  throttles the muted-autoplay `<video>` element and stops draining it, but
  the player stayed dead until a manual page reload. Added
  `connect()`/`teardown()`/`retry()` plus a `visibilitychange` handler,
  mirroring the auto-reconnect the `/events` SSE endpoint already had.

## [1.8.1] - 2026-08-09

### Added
- **`GET /control?fields=1`** (`control.c`/`control.h`, wired in
  `mp4/httpd.c`): the authoritative inventory of every `F_CTRL`-flagged
  config field, grouped by section, walking the exact same `cfg_fields_*()`
  accessors `apply_ctrl_fields()` already uses (never a second hand-written
  list). Exists so `scripts/timps-qa.sh` can diff its own hand-maintained
  "fields I test" list against the daemon's real one and flag drift loudly
  instead of silently - the same bug class (a field landing in `config.c`
  but never reachable from a hand-written array) recurring one layer up, in
  the QA script's own coverage. New section 8d does that diff on every run.
- **`GET /control`'s `version` key**: exposes the existing `MS_VERSION`
  compile-time string (git describe tag+commit+dirty flag, already used by
  `timpsd -v`/the startup log line) over the API. Prompted by a fleet
  incident where `fw_ota.sh`'s flash script logged "Firmware flashed
  successfully" on multiple cameras whose running binary had demonstrably
  NOT changed post-reboot - the flash script's own success signal only
  proved a reboot happened, not that the new binary came back up. QA
  section 1b now surfaces this prominently, early, alongside the local
  checkout's own `git describe` for a quick manual eyeball-diff.
- **`GET /control`'s `srt` status block**: `{"available","enabled","port",
  "channel"}` for `USE_SRT` builds (`{"available":0}` otherwise) - there was
  previously no way to discover SRT capability/state from the outside at
  all. Backs the new QA section 4b below.
- **`scripts/timps-qa.sh`**, informed by a coverage-gap review:
  - Section 1b: build-identity check (see `version` above).
  - Section 4b: SRT stream integrity, gated on both the host's `ffmpeg`
    having `srt://` support and the camera's own `srt` capability/enabled
    state; reuses the existing `analyze_stream` core rather than a parallel
    analysis path. Previously zero SRT coverage despite `srt_fields`/
    `srt.c` existing.
  - Section 8b: added live/persist-only coverage for fields that were
    F_CTRL-POST-able but never tested - `osd.*` globals (`monitor_stream`/
    `font_path`/`vars_file` live; `enabled`/`supersample`/`hinting`
    persist-only), `motion.hold_ms`/`skip_frames`, and 14 previously-untested
    `audio.*` persist-only keys (`enabled`, `samplerate`, `channels`,
    `bitrate`, `high_pass`, `agc`, `ns`, `agc_target_dbfs`,
    `agc_compression_db`, `force_stereo`, `spk_enabled`, `backchannel`,
    `backchannel_codec`, `backchannel_rate`).
  - Section 8d: field-inventory drift check against the new
    `GET /control?fields=1` endpoint, with a documented allowlist of
    deliberately-untested fields (`sensor.*`, `motion.cols`/`rows`,
    `record`/`timelapse` enable/mode/channel, risky `video.*` geometry/
    codec/identity fields, `osd_item.enabled`/`type`, and the legacy
    brightness-only `daynight` fallback fields) - any *other* gap now warns
    by name instead of staying silent.
  - Section 8e: 5 negative-case POSTs against `control.c`'s hand-rolled
    JSON parser (truncated JSON, unterminated string, an overflow-prone
    number, an unknown top-level section, a wrong-type value) - asserts the
    daemon stays alive and answering, not a specific error-response shape.
  - Section 9 (`/events`): now POSTs a harmless `image.brightness` toggle
    mid-window and asserts the corresponding `config` SSE event actually
    arrives, instead of passively waiting and soft-warning "may be idle"
    forever regardless of whether the push path works.
  - Section 14b + an always-on preflight check (opt-in `--test-crash`,
    DESTRUCTIVE): sends a real `SIGSEGV` to the running `timpsd` over SSH to
    exercise the production fatal-signal handler end-to-end (no special
    build flag needed - `sigaction()` catches externally-sent signals the
    same as a genuine fault), asserts `/run/timps.crash`'s exact format,
    then restarts the daemon for real and confirms `/control` answers
    again. Separately, preflight now always checks for a *stale*
    `/run/timps.crash` left over from before this run (evaluated before the
    opt-in test above can create a fresh one) and renames it after
    reporting so it won't re-trigger.

### Fixed
- **`scripts/timps-qa.sh` section 8d (Fable review of the field-inventory
  drift check above)**: a pre-708ea08 daemon doesn't recognize `?fields=1`
  at all and just serves the normal `GET /control` status document instead
  (200 OK, non-empty, so the existing "can't even fetch it" guard never
  fired). That document has a totally different shape from
  `control_fields_json()`'s output - a top-level `"caps"` key the
  field-inventory doc never has, and per-section values that are *objects*
  (`"image":{"brightness":..}`, `"video":{"0":{...}}`) rather than flat
  arrays of field names. Section 8d's diff didn't detect the mismatch and
  happily iterated the normal document's object keys as if they were
  `F_CTRL` field names, producing bogus drift warnings - confirmed: 32 false
  warnings against a real camera on an older build, misreporting read-only
  status keys like `motion.available`/`video.0` as "POST-able". Added a
  shape guard (`"caps"` absent and `"image"` is an array) before the diff
  runs; on mismatch it now `skip`s cleanly with an explanatory message,
  same "older build lacks this capability" pattern already used for SRT
  (section 4b) and ONVIF above.
- **`scripts/timps-qa.sh` section 9 (`/events`)**: the `image.brightness`
  poke used to provoke a `config` SSE event had no interruption protection,
  unlike every other round-trip test in this script. A run interrupted
  between the poke and its restore (external kill, SSH drop, a colliding
  `--test-crash` run) stranded the extreme value on the real camera -
  confirmed: `image.brightness` left at 255 (blown-out image) on cam-A
  (192.168.1.100) until fixed by hand. Section 9 now uses the same
  `LV_PENDING`/`trap EXIT INT TERM` pattern section 8b's live-settings test
  already uses (added after the 2026-08-02 cam-K WB-rgain/bgain=32767
  incident): the pending restore body is tracked and flushed from an
  EXIT/INT/TERM trap, not just the normal fall-through path.

### Fixed
- **`videoN.rc_mode=fixqp` crashed the streamer** (reported on Discord
  against v1.7.8): `IMP_Encoder_SetDefaultParam()`'s `iInitialQP` argument
  was hardcoded to `-1` ("auto") regardless of `rc_mode`. Fine for the
  rate-controlled modes, fatal for FIXQP, which has no rate control to fall
  back on. `videoN.qp` (already exposed via `/control`, previously
  documented as "RESERVED/no-effect - no HAL consumer") now feeds
  `iInitialQP` when `rc_mode=fixqp`, default 35 if unset. Extended to the
  older manual-attribute SoCs (T20/T21/T23/T30), which had the same gap but
  silently ran CBR instead of crashing, and to the T23 software-rotate
  encoder path, which was missed in the first pass.
- **Classic-path H265 CBR/FixQP filled the wrong union member on T30**:
  `IMPEncoderAttrH265CBR`'s layout differs from H264's (`staticTime` sits
  between `minQp` and `outBitRate`, `flucLvl` replaces two H264-only bools)
  - an H265 channel was getting the bitrate written into `staticTime` and
    garbage into `outBitRate`. Now branches on `v->codec`.
- **`min_qp`/`max_qp` had no effect on T31/C100/T40/T41**: wired
  `IMP_Encoder_SetChnQpBounds()` into the ENC_NEW_API path (only the
  classic and T23 sw-rotate paths applied these before).
- **`rc_mode=vbr/smart/capped_vbr/capped_quality` silently ran as CBR on
  classic SoCs**: only `fixqp` was wired up going into this cycle. `vbr`/
  `smart` now use their real classic-SDK modes; `capped_vbr`/
  `capped_quality` (no classic equivalent) fall back to `vbr` with a
  one-time warning instead of a silent CBR substitution.
- **`codec=h265` on T10/T20 silently encoded H264 while advertising it as
  H265** (no H265 encoder exists on those SoCs) - RTSP/SDP and the
  keyframe detector both keyed off the config value, not the real stream,
  producing a mislabeled, broken stream with no warning. Now coerced to
  H264 at config-apply time, same pattern as the existing `rotation=180`
  unsupported-SoC coercion.
- **`jpeg.quality`/`videoN.jpeg_quality` had no effect on classic-API
  SoCs**: `IMP_Encoder_SetJpegeQl()` takes a full quantization table, not a
  scalar - synthesized one from the standard JPEG Annex-K base tables via
  the IJG/libjpeg quality formula. Covers T20/T21/T23/T30; T10 is
  deliberately excluded (matching prudynt-t's own T10 special-case: a
  custom table measurably degrades JPEG quality there, not just unverified).
- **`IMP_AI_EnableAec`/`DisableAec` raced the audio capture thread (UAF
  class)**: same free-while-recording-thread-runs hazard already documented
  for AGC/NS/HPF (why those are boot-only), but AEC was toggled live on
  every backchannel hangup/play completion with no lock. Now serialized
  under `g_ai_lock` against `audio_thread`'s frame fetch.
- **AAC→G.711 AI re-init raced live `/control` volume/gain writes**: the
  disable/re-enable sequence ran without `g_ai_lock`, so a write that just
  passed a liveness check could land on a channel mid-rebuild. Now locked.
- **HTTP shutdown drain only ran under `USE_TLS`**: non-TLS builds had no
  wait for in-flight `/control` handler threads before `g_hal->stop()`'s
  full IMP teardown - a narrow, exit-time-only crash window (backstopped by
  the existing 3s hard-exit alarm, but not otherwise closed). The ~500ms
  bounded drain now runs unconditionally.
- **`motion.hold_ms`/`skip_frames` live `/control` POSTs were silently
  dropped**: both are F_CTRL but only actually took effect via a full
  `motion_sync` rebuild, which nothing triggered on their own. Now routed
  through the same deferred-resync path the geometry keys already use.
- **`IMP_OSD_CreateRgn`'s return value was never checked**: a pool-
  exhaustion failure would proceed to call `RegisterRgn`/`SetGrpRgnAttr`/
  `ShowRgn`/`SetRgnAttr` against an invalid (-1) handle before any later
  guard caught it. Now checked immediately, logged, and that region's setup
  is skipped on failure.
- **`scripts/timps-qa.sh` section 8e's overflow-number robustness test
  stranded `image.brightness=255` on a real camera**: `{"image":
  {"brightness":99999999999999999999999999}}` is well-formed JSON that
  `control.c` actually applies (clamped to 255) - unlike the test's other 4
  cases, which are all rejected outright. `mb_check()` is a liveness check
  by design and never restores anything, so the camera was left at 255
  with a full PASS and nothing in the log to explain it. This was the
  actual, final source of a brightness-255 incident that recurred across
  this whole release cycle even after two earlier (real, but incomplete)
  fixes to `ov_clamp_test()` and section 9. Now captures and restores the
  value itself, with its own dedicated pending-var + EXIT/INT/TERM trap so
  it works standalone via `--only 8e` too.
- **`scripts/timps-qa.sh`'s `OUTDIR` default collided across cameras run
  in parallel**: only second-resolution-timestamped, no camera/PID tag - a
  fleet-wide QA invocation launching multiple cameras' runs within the
  same second shared one output directory and clobbered each other's
  recordings, surfacing as bogus "non-monotonic timestamp" failures with
  no real regression behind them. Tagged with the camera IP and PID now;
  `--out` still overrides.
- **`ov_clamp_test()`'s restore was fire-and-forget**: the restore POST's
  result was discarded and never re-verified, unlike `lv_section`'s
  restore. Now re-fetches after posting, retries once, and warns (with the
  actual HTTP code) if it still didn't land.

## [1.8.0] - 2026-08-08

### Added
- **Fatal-signal handler for SIGSEGV/SIGBUS/SIGFPE/SIGABRT (`main.c`)**, closing
  the gap flagged by a crash-surface research pass: timpsd links closed-source
  Ingenic vendor libraries (`libimp.so`, `libaudioProcess.so`) with documented
  crash modes already noted elsewhere in this codebase's own hardening
  comments (a `libaudioProcess.so` UAF on channel-teardown races, a
  `libimp`/encoder div-by-zero SIGFPE from a bad QP, ...). Previously a hit
  took the whole process down silently — only SIGINT/SIGTERM/SIGPIPE had
  handlers, and there is no core-dump story on this embedded target, so a
  vendor-library crash left literally zero diagnostic trail. The new handler
  installs via `sigaltstack()` (so it still runs on a stack-overflow fault)
  and, on any of the four signals, writes to both stderr and a new
  `/run/timps.crash` flat file (same `/run` convention as the singleton lock
  and `/control` token file — survives the dying process for a respawn
  supervisor to pick up, since the init script normally backgrounds timpsd
  and its stderr is otherwise discarded): the signal number, `siginfo_t`'s
  faulting address, the faulting PC (MIPS o32 `uc_mcontext.pc` — confirmed
  against this project's actual T31/T23 cross-toolchain `sys/ucontext.h`,
  not assumed), and a `/proc/self/maps` dump plus a classification of
  whether the fault address falls inside `libimp.so`, `libaudioProcess.so`,
  or timps's own code — the single most useful post-mortem fact for triage.
  Entirely hand-rolled on `open`/`read`/`write`/`close`/`signal`/`raise`/
  `sigprocmask` (no malloc, no `LOGx` — `log.c`'s `log_printf()` uses
  `vsnprintf`/a `pthread_mutex`/`syslog()`, none async-signal-safe). Never
  attempts to continue past the fault: restores the signal's default
  disposition, unblocks it, and re-raises so the kernel does its normal
  thing; `_exit()` is a last-resort fallback that should never execute.
  Verified with a standalone test harness (real SIGSEGV/SIGFPE/SIGABRT
  triggers) confirming the handler fires, logs correctly, classifies the
  fault address, and the process actually terminates (128+signum exit,
  core dumped) rather than looping or hanging; cross-compiled `main.c`
  clean against both the real T31 and T23 toolchains to confirm the MIPS
  `ucontext_t` field access. Adds ~2.8 KB `.text` and ~80 KB `.bss` (the
  altstack + a static `/proc/self/maps` scratch buffer — RAM only, not
  flash-resident) to the target binary.
- **`_Static_assert(MOTION_MAX_CELLS <= MOTION_STATUS_MAX, ...)` in
  `imp_motion.c`**: `MOTION_MAX_CELLS` is taken straight from whichever IMP
  SDK header a build compiles against (52 on most, 4 on the old T10/T20
  3.9.0 SDK), while every status array in `imp_motion.h` is fixed at
  `MOTION_STATUS_MAX` (64) slots. A future SDK bump that raised
  `IMP_IVS_MOVE_MAX_ROI_CNT` past 64 would have silently turned the
  existing runtime clamps into an out-of-bounds write instead of failing to
  build; this makes that a compile error instead.

### Changed
- **`GET /control`'s `caps.image`/`caps.audio` no longer hand-list field
  names in a second place either** (the caps-list half of the follow-on
  architecture finding flagged alongside the `F_CTRL` consolidation above):
  `control.c`'s `IMG_CAPS[]`/`AUD_CAPS[]` arrays re-typed every `image.*`/
  `audio.*` key name a third time, under their own copy of `isp_caps.h`'s/
  `audio_caps.h`'s `#ifdef` platform gates — the same "typed three times,
  one gets forgotten" shape as the field-name duplication `F_CTRL` just
  fixed, just in the capability-advertisement layer instead of the
  POST-apply layer. Added a second flag, `F_CAP`, to `cfg_field` (alongside
  `F_NOGET`/`F_ATOMIC`/`F_CTRL`): `config.c`'s `image_fields[]`/
  `audio_fields[]` tables now carry it directly, gated by the exact same
  `ISP_HAS_*`/`AUDIO_HAS_*`/`USE_PLAY`/`USE_BACKCHANNEL` macros the old
  arrays used, and `control_get_json()` builds `caps.image`/`caps.audio` by
  walking `cfg_fields_image()`/`cfg_fields_audio()` for entries carrying
  **both** `F_CTRL` and `F_CAP`, instead of the removed `IMG_CAPS[]`/
  `AUD_CAPS[]` arrays.
  - `F_CAP` is a **separate axis from `F_CTRL`, not a refinement of it**:
    every `image.*`/`audio.*` field is `F_CTRL` (POST-able) on every build,
    but `F_CAP` is compile-time platform/feature gated. For `image.*` it is
    a pure hardware-capability gate (identical to `isp_apply_image()`'s own
    guards in `hal_ingenic.c`). For `audio.*` it is narrower still: several
    fully POST-able, fully persisted fields (`codec`, `samplerate`,
    `bitrate`, `channels`, `enabled`, `force_stereo`, `spk_enabled`,
    `backchannel`/`_codec`/`_rate`, `high_pass`, `agc`, `ns`,
    `agc_target_dbfs`, `agc_compression_db`) deliberately never get `F_CAP`
    on **any** platform — not because the hardware lacks them, but because
    they are restart-required or persist-only (libimp runs several of them
    on its own vendor thread and frees state unlocked, so a live toggle
    would race it), matching the old `AUD_CAPS[]` array's explicit
    exclusions exactly.
  - Verified by building a standalone harness against `config.c`'s
    `cfg_fields_image()`/`cfg_fields_audio()` accessors under every
    `PLATFORM_T10`/`T21`/`T23`/`T31`/`T40`/`T41` macro (with and without
    `USE_PLAY`) and diffing the emitted name **set** against the old
    hand-written arrays' `#ifdef` conditions by hand for each platform:
    identical for every platform tested. The only difference found is
    cosmetic — `caps.audio`'s JSON array now emits `mute` before
    `spk_volume`/`spk_gain`/`aec` (table order) instead of after (the old
    array's order); the array is a membership list, not positionally
    consumed, so this reorders nothing observable. `make sim` builds clean
    with the new `F_CAP`-gated tables.
  - **Left alone, deliberately**: `src/hal/hal_ingenic.c`'s `isp_apply_image`/
    `ai_apply_key` strcmp dispatch chains still hand-list field names a
    third(now fourth) way, to route each one to its actual
    `IMP_ISP_Tuning_Set*`/`IMP_AI_Set*` call. Unifying that would need a
    real per-field dispatch mechanism (function pointers or tags covering
    genuinely different SDK calls and value transforms per field), which is
    a materially bigger, riskier change than relocating an existing,
    already-correct set of `#ifdef` conditions — not something to invent
    and land unreviewed in the same pass as this consolidation. The
    duplication risk there is unchanged: a future new image/audio field
    still needs a human to remember to wire it into `hal_ingenic.c` by
    hand.

- **`src/control.c`'s `/control` POST handling no longer hand-lists field
  names in a second place** (architecture-audit catch): 11 hand-written
  string arrays (`IMG`, `AUD_LIVE`, `AUD_REST`, `OSD`, `OSD_GLOBAL_KEYS`,
  `VID_REST`, `SENSOR`, `DN_KEYS`, `MOTION_KEYS`, `MOTION_RESTART_KEYS`,
  `REC_KEYS`, `TL_KEYS`, `PRIV_KEYS`) re-listed ~100 field names already
  present in `src/config.c`'s `cfg_field` tables — the confirmed root cause
  of the "nine orphaned fields" bug fixed just above (a field added to
  config.c's table but forgotten in control.c's matching array silently
  never applied over HTTP). Added one flag, `F_CTRL`, to `cfg_field`
  (alongside the existing `F_NOGET`/`F_ATOMIC`); config.c's tables are now
  the single source of truth for "is this field POST-able", exposed to
  control.c via eleven `cfg_fields_*()` accessors (image/audio/sensor/osd/
  osd_item/motion/record/timelapse/daynight/video/privacy). control.c's new
  generic `apply_ctrl_fields()` walks a section's table and applies any
  entry present in the POSTed JSON with `F_CTRL` set, reusing
  `timps_apply_setting()` exactly as before — the live-apply funnel itself
  is untouched.
  - `F_CTRL` is a deliberate, mandatory-per-field **security allowlist**,
    not a walk-everything default: fields the arrays never exposed keep no
    `F_CTRL` and stay silently unreachable via POST, matching prior
    behavior exactly — `motion.on_motion`/`cooldown_ms` (fork()+execlp()
    hook / re-exec floor), `daynight.switch_cmd`/`isp_path` (exec'd
    command / scraped proc path), every `rtsp.*`/`http.*` credential and
    token, the `videoN.imp_chn`/`jpeg`/`jpeg_quality`/`jpeg_fps`/`jpeg_chn`
    internal channel-wiring fields, and the OSD item's `logo`/`logo_w`/
    `logo_h`/`font_path` (never in the old per-item `OSD[]` array either).
  - Genuinely special cases stayed hand-written, unchanged: `speaker.play`/
    `stop` (transient actions), `record.active`/`record.clip` (actions),
    the legacy `force_mode` alias, `daynight.mode`'s reject-on-garbage
    validation (deliberately stricter than `config_apply_kv`'s own
    coerce-to-sensor-and-persist), and the nested/indexed structural loops
    for `osd`/`osd<S>`/`video`/`privacy` (each loop now calls the generic
    per-field walker once it has located the right sub-object/sub-table,
    rather than the top-level dispatch itself being generic across nesting
    shapes). The `osd.enabled`/`motion.enabled`/`daynight.enabled` and
    `daynight.time_night_start`/`time_day_start` hand-written special cases
    were removed as genuinely redundant (their truthy-string pre-conversion
    duplicated what `pbool()`/`copystr()` already do) rather than kept.
  - Verified against `timpsd-sim`: representative fields from each of the
    11 old arrays still apply/persist/round-trip identically; all 13
    fields fixed by the immediately-preceding "nine orphaned entries + osd
    item type" commit still work; a nested/indexed case (`osd0.0.type`)
    still applies; and every security-excluded field above still returns
    `{"ok":true}` with **no** `[CTRL] set` log line and **no** config-file
    write, confirmed both by daemon log inspection and a `GET /control`
    diff. Cross-compiled clean for T31 against real Ingenic headers/libs
    (zero new warnings); the resulting binary is 1312 bytes smaller
    (`.text` -940 B, `.data` -372 B, `.bss` unchanged) than before this
    change on an otherwise-identical build.

### Fixed
- **Boot-order gap left over from the 7th rotation-effective-dims site fix
  (`cb4c7de`)**: independent review of that fix found it correct but
  incomplete. `imp_osd.c`'s `osd_rotated()` asks the hub for a stream's
  ACTUAL post-refusal dims to tell a genuinely-applied 90/270 rotation apart
  from one refused by the T23 SW-rotate / T31 FS-rotate safe-envelope check,
  falling back to the raw (pre-refusal) computation only if the hub isn't
  populated yet for that stream — documented as "shouldn't happen in
  practice" because the OSD refresh thread only starts after every stream's
  `hub_set_video_params()` call. True for the refresh thread, but
  `hal_ingenic.c`'s `ing_start()` also calls `imp_osd_setup()` itself
  **before** that same stream's `hub_set_video_params()` call, and
  `imp_osd_setup()` performs the first OSD text/logo/cover render
  synchronously. So on every boot the hub-not-populated-yet fallback fired
  for that first render, and on a *refused* rotation the boot-time render
  used the pre-refusal (wrong) `rotated`/`hlim` — the exact oversized-bound
  scenario `cb4c7de` targeted — for one render pass. Text self-heals via the
  OSD updater (~1 s later); privacy covers are pre-clamped to width/height
  regardless (harmless); a boot-configured **logo** with `logo_h` in
  `(height, width]`, though, would pass the defeated H5 size check in
  `setup_logo()` and never get re-checked until a later `/control` write.
  Fixed by reordering `ing_start()` (`src/hal/hal_ingenic.c`) so
  `hub_set_video_params(i,...)` for a stream is published as soon as its
  effective (post-refusal) dims are known — right after
  `ms_vstream_eff_dims()` — instead of after `imp_osd_setup()` and its
  binds; `imp_osd_setup()`'s first render for that stream now always sees
  the correct, final `osd_rotated()` answer instead of the stale fallback.
  Confirmed safe: `hub_set_video_params()` is a pure mutex-protected struct
  store with no dependency on OSD/bind state, the published dims are
  already final at the new call site (computed post rotation-refusal
  retarget), and nothing reads the hub for that stream until after
  `ing_start()` returns. No behavior change for the accept path (dims are
  identical either way) or for text/covers (already self-healing/harmless);
  only the boot-logo edge case is closed. `imp_osd.c`'s `osd_rotated()`
  comment updated to match. Cross-compiled clean (zero new warnings) for
  T31 (`USE_ROTATE=1`) and T23 (`USE_ROTATE=1 USE_SW_ROTATE=1`) against
  their real Ingenic headers/libs.
- **Nine `cfg_field` table entries were silently unreachable via `POST
  /control`** (audit catch, not intentional design like their neighbors):
  each existed as a real, validated, clampable entry in `src/config.c` and
  was correctly settable by hand-editing `/etc/timps.conf`, but the
  hand-written per-section JSON handlers in `src/control.c` were never
  extended to cover them — a POST returned `{"ok":true}` with zero effect
  (no `[CTRL] set` log line, no config-file write, no live apply). None of
  the nine carry an `F_NOGET`/exclusion marker, unlike the fields that
  *are* deliberately excluded in the same tables (`motion.on_motion`,
  `motion.cooldown_ms`, `daynight.switch_cmd`, `daynight.isp_path` — all
  stay file-only, unchanged by this fix).
  - `osd.monitor_stream`/`font_path`/`vars_file`/`supersample`/`hinting`:
    added to the `osd` section's master-switch handler (same
    restart-required class as the already-POST-able `osd.enabled` —
    `imp_osd_setup()` only builds the OSD groups once at startup) and to
    `GET /control`'s `osd` object.
  - `osd<S>.<N>.type` (text vs. logo): added to the per-item POST key list
    (it was already GET-readable and every sibling field — `text`/`x`/`y`/
    `font_size`/`color`/etc. — was already POST-able). Persists and is
    pushed through the existing live-reapply call, but `imp_osd_apply()`'s
    render dispatch is fixed at region-creation time, so switching an
    existing item's type needs a restart to actually change what's drawn
    — same restart-required class as `enabled`.
  - `daynight.transition_s`/`interval_ms`/`threshold_low`/`threshold_high`/
    `hysteresis`: added to the `daynight` section's key list and to its
    `GET`/`/events` JSON — same live class as every other numeric
    `daynight.*` key (the detection thread polls `g_cfg` directly, no HAL
    call involved).
  - `motion.hold_ms`/`skip_frames`: added to the `motion` section's key
    list and to its `GET`/`/events` JSON. Unlike their already-POST-able
    neighbors (`enabled`/`cols`/`rows`/`sensitivity`/`monitor_stream`,
    which trigger a live IVS grid rebuild), these two only feed
    `IMP_IVS_MoveParam`/`g_hold_ms` at grid *create* time
    (`imp_motion.c`), so a POST persists and takes effect at the next
    such rebuild or a daemon restart, not immediately — documented as
    such rather than force-added to the live-rebuild path.
  - Verified end-to-end against `timpsd-sim`: for one field per section
    (`osd.hinting`, `daynight.transition_s`, `motion.skip_frames`), POSTed
    the value, confirmed the `[CTRL] set <key> = <value>` log line, the
    `CONFIG persisted ... setting(s)` write to the conf file, and the
    clamped/persisted value round-tripping back through `GET /control`;
    also re-verified `daynight.switch_cmd`/`motion.cooldown_ms` remain
    silently unreachable (no log line, no config-file write) and that an
    out-of-range `daynight.hysteresis` POST still clamps to its
    documented bound. `docs/wiki/Configuration-Reference.md` and
    `docs/wiki/HTTP-Control-API.md` updated to match (File-only →
    Restart-only/Live per field, per the corrected POST-able-key lists).
- **`osd.hinting` autohinter could erase thin stems instead of sharpening
  them** (adversarial review catch on the autohinting feature added above,
  fixed on the second attempt after the first repair was itself caught in
  re-review): the feature as first landed snapped each stem-side edge
  independently to `floorf(mid + 0.5)` (nearest pixel column/row). For a
  stem thinner than 1px in device pixels - which is exactly what the shipped
  `/usr/share/fonts/default.ttf` (correctly identified below as UbuntuMono
  **Regular**, not "Roboto Bold" as originally claimed above) produces for
  its ~0.98px-wide vertical strokes at the 12px OSD default - the two edges'
  independently-rounded columns could land on the very same integer (one
  edge at -0.49px displacement, the other at +0.49px, both floor to the same
  column), collapsing the stem to zero width, and a zero-width path renders
  as nothing: 'I' lost its entire vertical stem at 12px, "IlIlIl" at 8px
  lost stems wholesale - the exact failure the feature was meant to fix,
  made worse instead. Root cause: only tested against a Bold-weight
  substitute font, whose stems are wide enough that this collision is
  structurally unreachable, hiding the bug. A first repair attempt (sort
  the candidate edges by pre-snap position, push apart ADJACENT pairs whose
  snaps collided) was geometrically wrong and never shipped past review:
  sorted adjacency doesn't establish that two edges bound the same stroke,
  so it forced apart edges that were legitimately collinear (the aligned
  caps of H/U/N/M's twin stems, split segments of one stem side - new
  regressions at sizes that had been fine), mis-paired stems whose sides
  interleave with bar/bowl edges in sort order (57/89 sub-pixel stem pairs
  in the shipped font still collapsed, e.g. 'b' at 8px lost its left stem),
  and tore '+''s crossbar onto different rows at 11-13px.
  The final fix (`src/hal/msttf.c`: `autohint_glyph()`/`resolve_snaps()`,
  replacing the per-contour pass) pairs edges by actual stroke geometry
  instead. Candidates are collected across the WHOLE glyph (a bowl wall is
  bounded by one outer-contour and one counter-contour edge) together with
  their traversal direction and perpendicular extent, and two edges form a
  stroke pair only if ALL of: opposite traversal direction (a consistently
  wound outline walks the two sides of one stroke in opposite directions),
  overlapping perpendicular extents (they face each other along the stroke),
  and ink between them (even-odd midpoint test on the pre-snap outline,
  same fill rule as the rasterizer - rejects sub-pixel counters/gaps, whose
  bounding edges also satisfy the first two conditions). Only such pairs
  whose independent snaps collided are touched: the lower edge keeps its
  snap, the upper is pushed out by the pair's own measured pre-snap width
  rounded (floored at 1px). Edges at near-equal positions are recognized as
  already merged (never separated), and if a push moves one segment of a
  split edge line its near-equal siblings follow (keeps '+'-style split
  crossbars on one row). Everything the collision pass doesn't touch keeps
  its plain independent snap bit-for-bit. For width>=1px, `floor(x+0.5)`
  and `floor(x+w+0.5)` are always different (a half-open interval of
  length>=1 contains an integer boundary), so thick stems never enter the
  collision branch at all. No font- or size-specific constants: widths and
  separations are measured per pair at render time; the only epsilons are a
  0.05px float-identity tolerance and a 0.25px degenerate-overlap gate in
  device pixel space.
  Re-verified against the actual shipped font (byte-identical via md5 to
  `package/thingino-fonts/files/UbuntuMono-Regular2.ttf`, TTF `name` table
  family "UbuntuMono" subfamily "Regular") plus 5 other fonts spanning
  Regular-to-Black weights (Roboto Regular/Bold/Black, DejaVu Sans
  Regular/Bold) via an ink-verified white-box sweep (even-odd inside test
  against the pre-hint outline, so only pairs with real ink between them
  count) over every ASCII glyph at every size 8-40px plus 48/64/96/128/192/
  256px: 4568-5274 ink-verified stroke pairs per font, 0 collapse to zero
  width (89/89 pairs that collided under independent snapping in the
  shipped font are preserved; 70-71/70-71 and 4/4, 2/2, 0/0 in the others),
  0 collinear splits torn apart, 0 thin strokes over-widened. Regression
  gate at thick sizes: rendering all 94 ASCII glyphs at 32/48/64/96/128px
  through the real `msttf_render()` path, the new pairing logic is
  byte-for-byte identical to plain independent snapping (the pre-repair
  semantics) in all 470 renders - and byte-identical to the ORIGINAL
  feature commit for H/U/N/K at every thick size and every glyph at
  32/48px except where that commit's own in-place snapping mutated later
  edges' inputs mid-pass (a defect the collect-then-apply restructure
  removed). Spot-verified renders: 'I'@12px full stem, "CAM-K-CAM-H"
  @12px and "IlIlIl"@8px keep every stroke, 'b'/'K'/'P'/'d'/'g'/'p'/'q'/
  'u'@8px and 'B'/'D'/'K'/'R'/'h'@10px all keep their stems (alpha-coverage
  on/off ratios 0.87-1.41, no collapse signature), '+'@11-13px crossbar
  symmetric on every row. Fuzzing: 300k ASan+UBSan iterations of a direct
  degenerate-input driver against the new pairing code (0/1/odd candidate
  counts, all-identical positions, .5-boundary straddles, +/-1e9
  coordinates, capacity-overflow contours) plus the 1200-mutant malformed-
  font corpus (bit flips/truncation/zero-fill/0xFF-fill of 3 seed fonts)
  with hinting forced on: 0 crashes/UB.
- **Double-instance ISP collision hardening**, root-caused after a real
  incident: a manually-launched foreground `/tmp/timpsd` test build was still
  running when `/etc/init.d/S95timps restart` fired in another shell.
  busybox's `start-stop-daemon -S -x /usr/bin/timpsd` matches "already
  running" by executable PATH, not by process identity, so it never saw the
  `/tmp/timpsd` process and started a second `/usr/bin/timpsd`. That second
  process's `IMP_ISP_Open`/sensor-init reset the shared ISP kernel driver
  state out from under the first, destroying its FrameSource channels; the
  first process then spun in its encoder watchdog's recovery cycle forever
  (every attempt "succeeded" per `StartRecvPic` but the hardware was
  genuinely gone) producing zero video for 2+ minutes with no way to
  self-recover and no mechanism to hand off to init supervision. Two
  independent fixes:
  - `src/main.c`: an exclusive `flock()` on `/run/timps.lock`, taken before
    any ISP/HAL initialization. A second instance that loses the race logs a
    clear fatal error and exits immediately, never touching the shared
    hardware in the first place - this closes the actual race, independent
    of how the double-start happens. The fd is opened `O_CLOEXEC` (Fable
    review catch): `imp_motion.c`'s `on_motion` hook double-forks a detached
    grandchild that `execlp()`s a long-lived clip-capture/upload script -
    without `O_CLOEXEC` that grandchild would inherit the lock fd and keep it
    held after timpsd itself exits, permanently blocking the next instance
    from ever acquiring it.
  - `src/hal/hal_ingenic.c` (`video_thread`): the encoder watchdog's forced
    recovery cycle (`fs_unuse()`/`fs_use()`/`StartRecvPic`) now tracks
    consecutive cycles that never actually yielded a frame (via
    `IMP_Encoder_GetStream`, not just a "successful" `StartRecvPic`). After
    `MS_VIDEO_WATCHDOG_MAX_RECOVERIES` (default 5, ~25 s of total dead time)
    it logs FATAL and raises `SIGTERM` on itself so the existing orderly
    shutdown path exits the process, instead of retrying forever - this
    firmware has no process supervisor/respawn beyond a console getty, so the
    camera stays down until a manual/scheduled restart, but that is still
    strictly better than the prior silent, unbounded zero-video hang.
    `jpeg_thread` had the identical infinite-retry gap; it now gives up on
    just its own channel after the same number of failed cycles
    (`MS_JPEG_WATCHDOG_MAX_RECOVERIES`), mirroring how `audio_thread` already
    disables itself alone rather than taking the whole process down for a
    non-primary stream.
- **Piggyback JPEG (`/snapshot.jpg`, `/stream.mjpeg`) broke when a 90/270
  rotation was refused by the SW-rotate safe envelope.** On a T23 build with
  `USE_ROTATE`/`USE_SW_ROTATE`, requesting a rotation that exceeds the safe
  envelope (e.g. a full-res `1920x1080@25` main stream) is correctly refused
  by `sw_rot_start()` — the video/RTSP path falls back to running UNROTATED.
  But `jpeg_attach()` re-read the *raw* `cfg->video[vi]` (rotation still 90)
  instead of the caller's post-refusal effective config, so it sized the JPEG
  encoder channel from the rotated dims (e.g. `1080x1920`). That width is not
  16-aligned, so `IMP_Encoder_CreateChn` failed ("JPEG CreateChn N failed")
  and `/snapshot.jpg?chn=N` returned the literal `no frame` on every affected
  channel, even though video streamed fine. `jpeg_attach()` now takes the
  effective `const ms_vstream_cfg *` the caller actually brought the video
  channel up with, so the JPEG channel always shares the video channel's true
  post-refusal dimensions. This also covers the analogous T31
  (`ROT_HAS_FS_ROTATE`) FS-rotate fallback path, which had the same defect.
  Pre-existing bug (introduced with the JPEG-piggyback + rotation plumbing in
  July; unrelated to the recent C11-hardening / frame-pool changes).
- **IVS motion detection also used raw rotated dims after a refused 90/270
  rotation** — the sibling defect flagged during the review of the JPEG fix
  above, same root cause: `imp_motion.c`'s `imp_motion_start()` re-derived the
  monitored stream's geometry from the raw `cfg->video[mon]` instead of the
  effective post-refusal config. When the monitored stream's 90/270 request
  was refused by a safe-envelope check and the stream came up UNROTATED, the
  config still said 90, so on T31 (`ROT_HAS_FS_ROTATE`) IVS was created with
  swapped `frameInfo` dims (e.g. `1080x1920` against a framesource really
  delivering `1920x1080`), and on T23 (`ROT_HAS_SW_90`) the ROI grid was
  inverse-rotation-mapped for a rotation that was not happening — grid cells
  (and the privacy-mask exclusion, which is compared in displayed-frame space)
  landing transposed/mirrored relative to the frame the user actually sees.
  Fix follows the `jpeg_attach()` precedent: `ing_start()` now records the
  rotation it ACTUALLY applied per stream (`g_eff_rot[]`; the refusal decision
  only exists in `hal_ingenic.c`, and `videoN.rotation` is restart-only so the
  boot-time record stays valid), and `motion_sync()` hands
  `imp_motion_start()` an effective copy of the monitored stream's config
  built from `g_cfg_boot.video[mon]` + that recorded rotation. Sourcing the
  geometry from `g_cfg_boot` (per the `config.h` WHY block) also stops a live
  `/control` write to restart-only `videoN.*` geometry from leaking into a
  later motion-grid rebuild against the still-running old pipeline. Verified:
  `make sim` clean; `gcc -fsyntax-only -Wall -Wextra` of `hal_ingenic.c` +
  `imp_motion.c` against the vendored SDK headers for T31 (1.1.6, with and
  without `USE_ROTATE`) and T23 (1.3.0, with and without
  `MS_ENABLE_SW_ROTATE`). Needs an on-device check on a T31 with
  `motion.enabled=1` and a refused rotation (e.g. `1920x1080@25` + rotation
  90) confirming the IVS grid tracks the unrotated frame.
- **The identical raw-vs-effective-rotation-dims bug (see the `jpeg_attach()`
  fix and the IVS fix directly above, commits `8cc8987` and `efe94b9`) was
  still live in every OTHER consumer of a stream's post-rotation geometry**:
  `record.c`'s fMP4 track (`tkhd`) dims (both the continuous recorder's
  `seg_open()` and the on-demand clip muxer in `record_clip()`),
  `mp4/httpd.c`'s live-MP4 mux dims in `stream_mp4()` AND its `/events` SSE
  `stats` payload's `video[].width/height`, `rtsp.c`'s SDP `a=framesize`
  attribute in `gen_sdp()`, and `/control` GET's `eff_width`/`eff_height`
  fields all called `ms_vstream_eff_dims()` on the RAW configured rotation
  instead of the ACTUAL post-refusal geometry - so on any T23 SW-rotate /
  T31 FS-rotate safe-envelope refusal (the common case at typical
  main-stream resolutions/framerates - confirmed on cam-H and
  cam-L, both flashed with rotation enabled tonight), a recorded MP4, a
  live-MP4 stream, the `/events` stats feed, RTSP SDP negotiation, and the
  `/control` status could all advertise swapped W/H for a stream that is
  actually running unrotated. Root cause: `hal_ingenic.c` already tracks the
  real per-stream rotation (`g_eff_rot[]`) and already pushes the
  correspondingly correct effective width/height into the hub via
  `hub_set_video_params()` (both the SW-rotate accept path and the bound
  FS-rotate/no-rotate path push from the post-refusal `v`), but nothing
  could read that back out. Added `hub_get_video_params(int src, int
  *vcodec, int *w, int *h, int *fps)` (`src/hub.c`/`hub.h`) as that missing
  getter; all five originally-flagged call sites plus the SSE stats block
  now call it first and only fall back to the raw `ms_vstream_eff_dims()`
  computation when the hub hasn't been populated yet (stream never started
  - the getter returns 0). `/control`'s GET needed one extra bit of care:
  its `eff_width`/`eff_height` describe the live (persist-only, possibly
  POSTed-but-not-yet-restarted) config, not necessarily the boot config, so
  it only trusts the hub when the live rotation/width/height still match
  `g_cfg_boot` (i.e. nothing pending); otherwise it keeps the raw preview
  swap, preserving `scripts/timps-qa.sh --test-rotation`'s existing
  pending-config-preview contract. `ms_vstream_eff_dims()` itself is
  untouched and still used for its original purpose inside
  `hal_ingenic.c`'s pre-refusal setup (`sw_rot_start()`'s envelope checks,
  `enc_create()`, `fs_create()`) where the raw computation is exactly what's
  needed before the accept/refuse decision has been made. Verified: `make
  sim` clean (`hal_sim.c` never refuses rotation, so its raw-computed hub
  push already always equals the effective dims - no change needed there
  for consistency); cross-compiled `hal_ingenic.c`/`record.c`/`mp4/httpd.c`/
  `rtsp.c`/`control.c`/`hub.c` clean (`-Wall -Wextra`, zero warnings) against
  the real vendored SDK headers for T31 1.1.6 (`USE_ROTATE=1`) and T23 1.3.0
  (`USE_ROTATE=1 USE_SW_ROTATE=1`), using tonight's already-built
  `wuuk_y0510_t31x...`/`camL_y4_t23n...` cross toolchains (link step not
  attempted - the vendor `libimp.a`/`libalog.a`/`libsysutils.a` stubs aren't
  vendored in this checkout, only the headers). Not verified on real
  hardware: cam-H (192.168.1.100) and cam-L (192.168.1.100) were
  both reachable tonight, but a live redeploy onto production cameras mid-
  incident was judged too risky to rush safely - this relies on header-level
  type-checking plus manual tracing of both the SW-rotate and FS-rotate
  refusal paths instead.
- **OSD read live `videoN.rotation` instead of the boot snapshot** (audit A2):
  `imp_osd.c` read `g_cfg.video[si].rotation` in the text/logo/privacy placement
  paths. `videoN.rotation` is restart-only, so a `/control` write to it would
  immediately re-place the OSD for a rotation the running encoder is not
  producing (overlay wrong until restart). All rotation reads now use
  `g_cfg_boot`, which also removes them from the C11 data-race class below.
- **`imp_osd.c` was the 7th site of the raw-vs-effective-rotation-dims bug**
  (see `jpeg_attach()`/IVS/hub-getter fixes above, commits `8cc8987`,
  `efe94b9`, `9f71b41` - found by independent review of the latter): the
  rotated-IPU-OSD-path gate in `refresh_text()`, `setup_logo()`,
  `setup_cover()` and `osd_rot_place()` (text/logo/privacy placement, plus the
  H5 oversize check and `osd_even_pad()`) all decided `rotated` from the RAW
  `g_cfg_boot.video[si].rotation`, not whether rotation was actually applied.
  On a refused 90/270 (T23 SW-rotate / T31 FS-rotate safe-envelope refusal -
  stream runs unrotated, OSD still active on the bound path), `rotated` was
  wrongly computed `true`: the H5 size check used `hlim = s->width` (the
  narrower, rotated-frame limit) against a bitmap sized for the real, wider
  unrotated frame, defeating the very check whose own comment warns IMP_OSD
  "writes past the frame buffer" on several SoCs - plus needless even-padding
  and top-band placement clamping. Fixed by a new `osd_rotated(s)` helper,
  used at all four sites, that asks `hub_get_video_params()` for the dims the
  HAL is ACTUALLY running and compares them against the raw configured
  (unrotated) dims: swapped relative to raw = rotation genuinely applied,
  unswapped despite a 90/270 request = refused. Falls back to the raw
  `ms_vstream_eff_dims()` computation only if the hub hasn't been populated
  yet for that stream (matches the other sites' fallback; in practice
  unreachable here since `ing_start()` calls `hub_set_video_params()` for
  every stream before starting the OSD updater thread). Verified: `imp_osd.c`
  is not part of `make sim` (confirmed via the Makefile's `SIM_SRC` list, same
  as `hal_ingenic.c`); cross-compiled clean (`-Wall -Wextra`, only pre-existing
  unrelated warnings) against the real vendored SDK headers for T31 1.1.6
  (`USE_ROTATE=1`) and T23 1.3.0 (`USE_ROTATE=1 USE_SW_ROTATE=1`) using
  tonight's already-built cross toolchains; traced the refused-rotation +
  active-OSD scenario by hand, confirming `osd_rotated()` now returns `false`
  and every site behaves as the non-rotated (identity) case.
- **`sensor.*` numerics were POST-able and persisted but unclamped** (config
  audit F-01, high severity): `sensor.i2c_addr/fps/width/height` had no clamp,
  so a garbage `/control` POST (e.g. `sensor.width=70000`) survived a reboot and
  could feed the ISP init a value that crash-loops the camera. Now clamped like
  `videoN.*` (`fps` 0–120, `width`/`height` 0–8192, `i2c_addr` 0–0x7F; `0` still
  means "auto").
- **Completed the C11 data-race sweep started in v1.7.8** (audit A1 / config
  audit F-02/F-03): several background threads and the `GET /control` path still
  read live-mutable `g_cfg.*` ints/enums/floats lock-free while the `/control`
  connection thread mutates them under `config_str_lock()`. Fixed with the
  daynight per-iteration whole-section snapshot pattern (or a point-of-use
  lock+copy where a loop snapshot doesn't fit):
  - `record.c`: `rec_thread` now snapshots the whole `record` section once per
    pass and threads it through `want_run`/`want_write`/`motion_recent`/
    `seg_open`/`prune_free`; `record_clip` and `record_get_status` snapshot the
    live ints under the lock. (Strings were already correctly locked.)
  - `timelapse.c`: same per-pass snapshot for `enabled/channel/interval_s/
    keep_days`; `timelapse_get_status` reads its ints under the lock.
  - `rtsp/speaker.c` (`ao_ensure`) and `hal_ingenic.c` (`hal_ao_open` AEC):
    cold reads of `spk_enabled/spk_volume/spk_gain` and `audio.aec` now under
    the lock.
  - `rtsp/rtsp.c`: SDP/PLAY reads of `audio.bitrate_kbps/samplerate/channels`
    now under the lock (video fields already used `g_cfg_boot`).
  - Status/GET accessors: `daynight_get_status`/`daynight_sun_status` (incl. the
    tearable `sun_latitude/longitude` floats), the sim `motion_get_status` stub,
    and the numeric parts of `control_get_json`/`control_daynight_json` plus
    `motion.monitor_stream` now snapshot under the lock.
  - **Concurrent POSTs are now serialized**: `control_apply_json` runs its whole
    apply-and-notify body under a single mutex so two simultaneous POSTs can no
    longer interleave a partially-applied config (`hub_control()` still runs
    after each field's `config_str_unlock()` as before).
- **Doc drift** (config audit F-10): `record.post_roll_s` range is 1–300, not
  0–300 (wiki + QA spec fixed); `general.osd_pool_size` is in KB, not bytes
  (wiki fixed); `timps.conf.example` `osd_pool_size` now shows the real default
  (1024).

### Changed
- **Clamp the remaining unclamped live/persist config fields** (config audit
  F-09): `image.running_mode` 0–1, `image.anti_flicker` 0–2, `image.core_wb_mode`
  0–1, `audio.samplerate` 8000–96000.
- **`videoN.qp` and `videoN.max_gop` marked reserved / no-effect** (config audit
  F-04): both are parsed, clamped, persisted and echoed for compatibility but no
  HAL consumes them — the encoder's keyframe interval comes from `videoN.gop`
  (`rcAttr.maxGop = v->gop`) and there is no separate init/fixed-QP wiring (the
  pre-T31 attribute path is CBR-only). Wiring them up cleanly would need a
  rate-control redesign that cannot be hardware-verified here, so they are
  documented as reserved like `motion.roi_*`, with a one-shot warning when a
  non-zero value is set. Use `videoN.min_qp`/`max_qp` + `videoN.rc_mode` for
  quality control.
- **Removed the `cmfc`/`cmf2` CMAF brands from the fMP4 `ftyp`** (audit A3):
  CMAF (ISO/IEC 23000-19) requires one track per file, but this muxer always
  writes combined video+audio into a single `moov`, so advertising CMAF
  conformance was wrong for the A/V case (the strict validators the brands were
  meant to satisfy would flag it). Browsers ignore compatible-brands, so this
  was cosmetic; reverting the v1.7.8 addition.
- **Halve `FQ_MAX_BYTES` on the small-RAM SoCs** (perf audit P-08): T10/T20/T21
  builds now compile with `-DFQ_MAX_BYTES=1048576` (2 MB → 1 MB per queue), so
  the all-stalled worst case (8 HTTP + 8 RTSP + 8 SRT) is ~24 MB instead of
  ~48 MB. Added a `PLATFORM_CFLAGS` hook to the Makefile for the affected
  platforms.
- **RTSP play-loop syscall trimming** (perf audit P-03/P-04): `stream_loop` now
  reads `ms_now_us()` once per iteration and reuses it (no vDSO on this MIPS
  target — each call was a real syscall, 3–5×/iteration), and gates the
  nonblocking control-socket poll to ~50 ms instead of once per media frame
  (backchannel sessions still poll every iteration so interleaved speaker audio
  is not delayed). Teardown latency stays well under the RTSP keepalive window.

### Performance
- **Single-copy frame publish via `hub_publish_take()` + a per-source packet
  pool** (perf audit P-01, previously deferred): every published frame used to
  be copied twice - once when `video_thread`/`jpeg_thread` assemble the IMP
  packs into a scratch buffer (necessary: Annex-B start-code fix-up across
  scattered packs), then a SECOND time when `hub_publish()` -> `pkt_new()`
  malloc'd and copied the whole access unit into a refcounted `ms_pkt` (plus a
  `free` after the last `unref`). At 25 fps x 2 streams that was ~50 malloc/free
  pairs/s and up to ~1.5 MB/s of redundant memcpy, and frame-sized heap churn
  (4 KB-400 KB) is the classic fragmentation source on the 32 MB SoCs.
  - New `frame.c` primitives: an `ms_pkt` now carries `cap`/`pool` fields; a
    tiny per-source recycling `pkt_pool` (`pkt_pool_get`/`pkt_pool_init`, and a
    pool-aware `pkt_unref` that returns the buffer to the pool instead of
    `free`ing it on the last reference). `pkt_new()` (copy constructor) is
    unchanged, so every existing sink (fanqueue, the recorder pre-roll ring,
    RTSP/SRT/HTTP) is byte-for-byte unaffected.
  - New `hub_pkt_get(src, cap)` + `hub_publish_take(src, pkt, ...)`: the
    producer assembles the AU DIRECTLY into a pooled buffer and hands ownership
    to the hub - no second copy. `hub_publish()` and `hub_publish_take()` share
    one under-lock helper, so the two invariants are provably preserved: (a) the
    0-subscriber skip does NOT cause a per-frame malloc/free - a 0-sub publish
    just returns the buffer to the pool (borrow+return of the same buffer while
    idle); (b) `vparam_update()` still reads the AU under `s->lock` at the same
    point in the sequence, before any push/hand-off.
  - Pools are process-lifetime statics (a slow subscriber can hold a packet long
    after the producer stopped), sized `HUB_POOL_MAX_FREE=4` idle buffers with a
    `HUB_POOL_KEEP_CAP=96 KB` ceiling so a one-off large IDR is freed rather than
    pinned idle (idle pool memory bounded to ~384 KB/source). Beyond the pool
    (recorder pre-roll pinning many frames, or a slow client) it falls back to
    malloc/free - never worse than before.
  - Converted producers: the hardware `video_thread` and dedicated `jpeg_thread`
    (`hal_ingenic.c`) and both `make sim` producers (`hal_sim.c` video + JPEG,
    so the new path is actually exercised host-side). Left on the copy path
    deliberately: the three audio producers (tiny `__thread`-static frames whose
    per-frame copy is negligible and whose no-heap-churn design is intentional)
    and the opt-in T23 software-rotate video/JPEG path (`ROT_HAS_SW_90`,
    untestable here and flagged as extra risk by the audit). `hub_publish()`
    stays a first-class API for those.
  - Verified: clean `make sim`; an ASan+UBSan host build driven with concurrent
    multi-client RTSP (TCP+UDP) fan-out, snapshot hammering and motion recording
    (pre-roll ring pinning pooled packets) reported zero leaks / use-after-free /
    UB across subscribe/publish/unsubscribe churn and shutdown; and
    `hal_ingenic.c` type-checks clean against both the T31 headers (converted
    paths) and the T23 headers (untouched sw-rotate path). Still wants the
    on-hardware soak the audit called for before fleet rollout.
- **Idle-wakeup consolidation via a stop-condvar** (perf audit P-02, previously
  deferred): the periodic worker threads stayed responsive to shutdown by
  slice-sleeping (usleep in 100-300 ms chunks, re-checking a stop flag each
  chunk), waking ~25x/s in aggregate even fully idle. New reusable `ms_stopgate`
  primitive (`util.c`, same CLOCK_MONOTONIC condvar pattern as `fanqueue`/
  `events`): a worker now blocks on one `pthread_cond_timedwait` per real
  interval and wakes immediately on stop.
  - Converted: `daynight.c` (200 ms slices -> one wait per detection interval),
    `record.c` and `timelapse.c` (disabled-idle poll 300 ms -> 1 s, only bounds
    how fast a `/control` enable is noticed from the fully-idle state; motion/
    continuous recording is unaffected - it runs in the `fanqueue_pop` path),
    and the `imp_osd.c` updater (ten 100 ms slices -> one 1 s wait; a plain
    stop-gate, NOT the `hub_set_activity_cb` wake the audit floated, since that
    couples the OSD updater into the untestable HAL on-demand path for only a
    sub-second first-connect timestamp-freshness nicety). Idle wakeups drop from
    ~25/s to <5/s.
  - `main.c`'s `while (g_run) sleep(1)` is intentionally left as-is: `sleep()`
    already returns immediately on the shutdown signal (EINTR), and a condvar
    cannot be signalled from an async signal handler.
  - Shutdown safety (the highest priority for this item): `ms_stopgate_stop()`
    sets the flag and broadcasts under the SAME mutex the waiter tests its
    predicate under, and the waiter checks the predicate both before and inside
    the wait loop - so a stop requested before OR during the wait can never be
    missed. Traced by hand for all four threads and verified live: idle,
    recording and mid-stream SIGTERM all shut down in 0.14-0.34 s (well under
    the 3 s watchdog `alarm()`), ASan-clean.

### Added
- **Opt-in geometric autohinting for the OSD TrueType rasterizer** (`osd.hinting`,
  default `0` = off), addressing a research finding that substream OSD text
  (12px default, `src/config.c`) looks visibly less crisp than the main
  stream: `msttf.c`'s from-scratch `glyf` rasterizer scales outlines by a
  plain float factor with 2x2 supersampled coverage AA but never interpreted
  the font's embedded TrueType hint bytecode, so unhinted glyphs land at
  inconsistent sub-pixel positions and show uneven stroke widths between
  characters at small sizes - a real, well-known font-rendering problem, not
  imagined, and confirmed present in the shipped `/usr/share/fonts/default.ttf`
  (UbuntuMono Regular - corrected below; originally misidentified as "Roboto
  Bold" in this entry). Considered two fixes: (a) a true TrueType instruction
  interpreter (stack-based VM executing the font's own hint bytecode -
  genuinely correct, but real interpreter-writing work with a real
  correctness/security surface for bytecode running on-device with no
  sandboxing) vs (b) a lightweight geometric autohinter (snap long,
  near-vertical/near-horizontal flattened outline edges - typical letter
  stems/serifs - to the pixel grid before rasterizing, skipping bytecode
  execution entirely). Chose (b): this is a from-scratch, deliberately minimal
  rasterizer in a security/stability-sensitive embedded daemon, not a
  general-purpose font library, and a modest, safely-bounded improvement beats
  a more "authentic" but real bytecode-execution surface. `msttf_set_hinting()`
  (mirrors the existing `msttf_set_ss()` pattern) gates a new autohint pass
  (now `autohint_glyph()`; see the stem-collapse fix above for the final
  algorithm) that runs after `parse_glyph()` flattens a glyph's
  contours to device-pixel-space polylines: any edge longer than ~2px and
  within ~11 degrees of vertical/horizontal has both endpoints forced to a
  common rounded pixel column/row. A length gate excludes the short chords
  `quad()` emits per flattened bezier (8/curve), so round glyphs ('O', 'o')
  are provably untouched (verified bit-identical alpha-sum before/after in
  testing below) while stems ('l', 'I', '1', 'i') snap cleanly. Purely
  geometric, no bytecode execution, no new attack surface. Wired up as
  `osd.hinting` (bool, default 0) next to the existing `osd.supersample` in
  `config.c`'s `osd_fields`/`ms_osd_cfg` (not `general.*`: it's the same
  category of global TTF-rasterizer tunable as supersample, and unlike
  `general.*` the `osd.*` section is readable via `GET /control`). Same
  File-only/restart-only handling as `supersample`: applied once via
  `msttf_set_hinting()` in `imp_osd_setup()`, which only runs at startup, so
  it needs a restart to take effect - no live-apply plumbing added. Default
  off: zero behavior/output change for any existing install. Verified: `make
  sim` clean; a standalone host-side test (`msttf.c` has no external
  dependencies, so it links directly with a small driver) rendered strings at
  12px with hinting off/on against a real glyf-outline TTF (DejaVu Sans Bold -
  the shipped font's actual identity, UbuntuMono Regular, wasn't confirmed at
  the time and a Bold-weight substitute was used instead; see the follow-up
  fix below for why testing only a Bold weight hid a real bug) confirming: no
  crash, no all-zero/degenerate output, canvas size stable within 2px, alpha
  coverage within a 0.5-2x sane band; round glyphs ("OoOo0") bit-identical
  alpha sum on vs off; a repeated-stem string ("IlIlIlIl") showed edge
  "fuzziness" (partial-alpha-coverage variance at each stem's boundary
  columns, the direct signature of sub-pixel-phase inconsistency) drop from
  0.038 to exactly 0.0 with hinting on, i.e. every stem instance became fully
  sharp-edged regardless of its accumulated sub-pixel phase; multi-word test
  strings at 12px and 32px stayed fully legible with no garbling in both
  modes. Caveats for review: this is a heuristic approximation, not real
  hinting - it does not reproduce the font's authored hint intent and cannot
  guarantee exact stem-width preservation the way a bytecode interpreter
  would; the angle/length thresholds were tuned against one real font at OSD
  text sizes (8-32px) and are untested against other TTF files if a user
  swaps `osd.font_path`; `imp_osd.c`/`config.c`/`config.h` changes (the
  `msttf_set_hinting()` call site and the new `hinting` field) could not be
  cross-compiled in this pass (no vendored IMP SDK headers available in the
  sandbox) and still need an on-device or cross-toolchain build check.
- **QA coverage for previously-untested live-settable fields** (config audit
  F-08, `scripts/timps-qa.sh` section 8b): the daynight TIME/SUN path
  (`daynight.mode` + `time_night_start`/`time_day_start`/`sun_latitude`/
  `sun_longitude`/`sun_sunrise_offset_min`/`sun_sunset_offset_min`), the speaker
  keys `audio.spk_volume`/`spk_gain`/`aec` (gated on `caps.audio`, skipped
  cleanly when no AO pipeline is compiled in), and the path-traversal-sensitive
  live strings `record.dir`/`timelapse.dir`.

### Documentation
- **`timps.conf.example` brought back in sync with the code** (config audit
  F-05/F-06/F-07): added the 12 missing `daynight.*` keys (`mode`, the
  `time_*`/`sun_*` keys, `boot_settle_s`/`boot_settle_max_s`/`boot_stable_pct`,
  `night_reconfirm_s`, `probe_max_skip_s`) with example values and comments;
  corrected `http.adaptive_drop` (default is `1`, hardware-verified, not the
  stale "EXPERIMENTAL, default 0" text); fixed the audio/speaker block (there IS
  an AO pipeline on USE_PLAY/USE_BACKCHANNEL builds — `spk_enabled` gates the
  physical speaker and `spk_volume`/`spk_gain` are live), added the missing
  `audio.aec` key, and added `opus` to the `audio.codec` list.
- Fixed the stale doctrine comment in `config.c` that still claimed live int
  reads "need no lock" (it contradicted the correct `config.h` doctrine and was
  the likely root cause of the recurring F-02/F-03 class), and the stale
  `control.c` comment that described `on_motion` as `system()` when it is
  `fork()+execlp()`.

### Deferred (audited, not done this pass)
- **Perf P-01 and P-02 are now done** (see the Performance section above) - the
  dedicated session with a "cam-A" (Wuuk/T31-class) camera earmarked for the
  soak test made it reasonable to attempt them. The T23 software-rotate publish
  path and the three audio producers were deliberately left on the copy path
  (rationale in the Performance section); those remain available follow-ups if a
  T23 with rotation is ever soak-tested.
- **SDK feature-gap items #5 (`GetChnEvalInfo`) and #6 (exposure ceiling)** were
  skipped: both are new IMP features that cannot be verified without live
  hardware.

### Changed
- **De-duplicated JPEG source selection + cold-wake grab** between
  `mp4/httpd.c` (`/snapshot.jpg`, `/stream.mjpeg`) and `timelapse.c`.
  `timelapse.c` hand-mirrored `httpd.c`'s `jpeg_src_from_path()` and
  `snapshot_jpg()`'s two-phase piggyback-wake grab ever since timelapse
  gained just-in-time subscription (`32ac430`, explicitly "ported
  snapshot_jpg's pattern") - and every later fix to that logic had to be
  remembered twice: `26afbee` (gethostname hardening) and `51d9325` (read
  restart-only `videoN.*` from the boot snapshot) both touched both files.
  Both are now `hub_pick_jpeg_src(cfg, chn, strict)` and
  `hub_grab_jpeg(src, wait_ms, busy)` in `hub.c`/`hub.h` - hub-source-index
  logic, so it lives with the rest of the hub source abstraction rather than
  a new standalone file. `httpd.c` now does only HTTP response framing
  around the grabbed packet; `timelapse.c` does only the file write.
  Preserved a real behavioral difference between the two callers as an
  explicit `strict` parameter: an explicit `/snapshot.jpg?chn=N` never falls
  back to a different channel (404s instead), while timelapse's configured
  channel always falls through to the dedicated `jpeg.*` channel / any
  piggyback stream, same as before. Also preserved `snapshot_jpg()`'s
  distinct 503 "busy" (subscribe failed - source full) vs. "no frame"
  (grab timed out) responses via an optional `busy` out-param, since
  `timelapse.c`'s copy never made that distinction and a naive merge would
  have silently collapsed it for HTTP callers. No functional change to
  either call site; verified with `make sim` and against `timpsd-sim`
  (both a live timelapse capture cycle and `/snapshot.jpg`,
  `/snapshot.jpg?chn=0`, an invalid `?chn=1`, and `/stream.mjpeg?chn=0`).

## [1.7.8] - 2026-08-06

### Fixed
- **C11 data races on runtime-mutable config**: several live-settable fields
  were read by a different thread than the `/control` writer without any
  synchronization against it — a data race regardless of whether the plain
  int read ever visibly "tears".
  - `audio.mute`: the per-frame audio worker read it lock-free on every
    captured frame. It's now `_Atomic int`, and a new `F_ATOMIC` field flag in
    `config.c` routes `field_set()`/`field_get()` through `atomic_store`/
    `atomic_load` instead of a plain assignment.
  - **daynight thread**: was reading individual `g_cfg.daynight.*` fields
    (and `image.running_mode`) lock-free once per ~500 ms poll. It now
    snapshots the whole `ms_daynight_cfg` struct plus `running_mode` under
    `config_str_lock()` once per iteration — the same whole-struct pattern
    `imp_osd.c` already used — and threads that local snapshot through
    `dn_day_trigger()`/`dn_status_update()`/`dn_switch()` instead of each
    re-reading global state.
  - **OSD `.enabled`**: the updater loop checked it lock-free before calling
    `refresh_text()`; the check now happens inside `refresh_text()`, after its
    own under-lock item snapshot.
- **`aac_asc()`** now logs a warning when handed a samplerate outside the
  standard AAC table instead of silently falling back to the 16 kHz index.

### Added
- **fMP4 CMAF brands** (`cmfc`, `cmf2`) added to the `ftyp` compatible-brands
  list for stricter CMAF validators (Bento4, some HLS/DASH tooling).
- **QA script** (`scripts/timps-qa.sh`):
  - New section 8c: an SSH-based round-trip test of the `osd.vars_file`
    custom-placeholder mechanism.
  - Section 8b: added the missing `probe_max_skip_s` live-setting coverage,
    and a new persist-clamp regression test (`ov_clamp_test`) that POSTs
    out-of-range values and asserts the read-back is the clamped boundary,
    not the raw input.

### Documentation
- Documented the `osd.vars_file` custom-OSD-placeholder mechanism
  (Configuration Reference), including its non-atomic-write concurrency
  caveat and the atomic-replace mitigation.
- Documented that empty `rtsp.user`/`http.user` credentials (the shipped
  default) leave the media endpoints open to anyone on the network while
  `/control`/`/events` stay loopback-gated (Configuration Reference, HTTP
  /control API Reference, `timps.conf.example`).
- Documented a deferred RTP/RTCP timestamp overflow after ~2.8-3 years of
  continuous uptime ("L13", Streaming Protocols § Known limitations).

## [1.7.7] - 2026-08-05

### Fixed
- **Day/night reconfirm probes were themselves the visible "periodische
  Tag/Nacht-Umschaltungen."** Every probe switch clunks the IR-cut relay,
  kills the IR LEDs and shows ~7–9s of dark colour video before reverting —
  so on a genuinely dark, unchanging night the hourly `night_reconfirm_s`
  probe flapped 8–12× per camera per night while learning nothing, and on a
  slow pre-dawn ramp the v1.7.4 sustained-brightening probe added another
  2–6 (each failed probe re-sampled a *lower* baseline, so the continuously
  declining gain kept re-crossing the freshly-lowered bar every 10–40 min to
  sunrise; fleet logs all 11 cameras 2026-08-03/04). Three pure
  probe-scheduling measures in `daynight.c`, no config/schema change:
  - **exponential backoff** — a probe that fails (reverts within 30s,
    `DN_PROBE_FAIL_WINDOW_MS`) doubles the periodic interval ×1→×2→×4
    (`DN_PROBE_BACKOFF_MAX`), bounded by `max(night_reconfirm_s,
    DN_PROBE_BACKOFF_CAP_S=4h)`; a camera keeps its first-hour self-healing
    probe but then stops clunking hourly. Any genuine transition (or a probe
    that sticks in day) resets the multiplier.
  - **brightening arming margin** (`DN_BRIGHTEN_MARGIN`, 0.97) — the hold
    starts only clearly below the probe bar, never on a tangent graze (fleet
    logs showed holds starting 0.2% under the bar).
  - **failure ratchet** — after a failed probe, a new brightening hold must
    additionally undercut `day_gain_pct`% of the level that just failed (a
    whole further trigger-worth of new brightening), so a slow ramp can no
    longer re-fire on a drifted bar; a real light-on step (20–35% gain drop)
    still passes immediately. Latched on failure, cleared on any genuine
    transition.

  Verified in `timpsd-sim` (fake-ISP harness): backoff intervals stretch
  15→30→60→60s (×2,×4,cap) under constant darkness; a clean 66% step still
  brightening-probes and sticks in day on the first try; a forced probe
  failure latches `backoff x2, ratchet < N`; a below-margin/above-ratchet
  gain produces no new hold (the volley cycle); and a gain that undercuts the
  ratchet is allowed a fresh probe again.
- **The periodic reconfirm probe still physically clunked the IR-cut on a
  schedule even when nothing had changed.** Backoff cut the *frequency* of the
  probe but not its *invasiveness*: on a camera sitting in genuine, unchanging
  darkness (cam-K, closet, 2026-08-04: "das klacken der IR blende nervt …
  nachts andauernd") every backed-off probe still drove the board's IR-cut
  relay — an audible mechanical click — only to read railed night gain and
  revert. The periodic probe is now **gated on passive evidence**: before it
  fires, the smoothed night gain is compared against the same probe bar the
  sustained-brightening hold uses; if the gain is still solidly deep in night
  (≥ `DN_BRIGHTEN_MARGIN` of the bar), the physical switch is **skipped** — no
  `dn_switch`, no IR-cut click — and the probe silently re-arms on the same
  backoff schedule. This is not weaker self-healing: a *false* night latch
  (actually daytime behind an engaged IR pipeline) reads low gain, which is
  exactly the evidence that fires the probe; only a genuinely-dark scene, where
  a probe could only fail, is skipped. The first probe after each night entry
  still always fires (so the stuck-forever class stays covered within the first
  interval), and a `DN_PROBE_MAX_SKIP_S` outer bound (12h) forces a probe
  regardless of gain once that long has passed since the last *actual* physical
  probe — the trust-nothing safety net for a permanently-flat reading that
  evidence alone can never clear. Net effect under permanent darkness: at most
  ~2 physical clicks/day (vs up to 6/day at the 4h backoff cap before). Verified
  in `timpsd-sim`: constant deep-night darkness fires one first probe then skips
  every subsequent scheduled probe (zero further `switching to day`); and with
  a lowered outer bound the skips interleave with a forced probe every bound
  period, proving the safety net is never silently disabled.
- **IR-reflection feedback loop could flip day/night every few seconds
  indefinitely.** A camera mounted very close (~30 cm) to a reflective object
  hits a *physical* loop the probe-economy logic above cannot see, because it
  happens on the PRIMARY threshold crossings, not on a probe: night → IR LED
  on → the LED reflects intensely off the close object → AGC gain reads very
  low ("bright") → genuine night→day crossing → IR LED off + colour pipeline →
  but it is actually still dark → gain rails back up → genuine day→night
  crossing → IR LED on again → repeat, clunking the IR-cut every few seconds.
  Added a general **oscillation breaker** in `daynight.c` (a backstop for ANY
  fast day/night oscillation, not IR-specific detection): it counts *genuine*
  (non-probe) mode flips in a rolling window (`DN_OSC_WINDOW_MS`, 60s) and, if
  `DN_OSC_FLIPS` (3) of them land inside it, logs one warning
  (`possible IR-reflection feedback loop detected (N flips in Ms) - camera may
  be mounted too close to a reflective object; freezing in <mode> for Ts`) and
  FREEZES the last-decided mode for `DN_OSC_FREEZE_MS` (10 min), suppressing
  both switches and probes so the loop cannot continue; after the cooldown it
  resumes and re-detects if the condition persists. Probe fire/revert flips are
  deliberately NOT counted — a reconfirm/brightening probe cycle is a normal,
  intentional 2-flip event under the probe-economy design above and can never
  trip the breaker. These are compile-time `#ifndef`-overridable constants (like
  the other `DN_*` tunables), non-configurable at runtime by design. Verified in
  `timpsd-sim` (fake-ISP harness): a gain swing across both thresholds every ~7s
  trips the breaker on the third genuine flip, holds the mode for the whole
  cooldown while the gain keeps swinging (zero switches), then lifts and
  re-detects; and — proving no regression — the reconfirm-probe fire/fail/backoff
  scenario (reconfirm=15s, constant darkness, a probe cycle every 15–60s) never
  emits the oscillation warning, because its flips are all probe-driven.
- **`/control` persisted (and echoed) the raw pre-clamp POST value instead of
  the clamped one.** In `timps_apply_setting()` (`control.c`, the single funnel
  every `/control` key passes through) the clamped/canonical value read back
  from `g_cfg` (`config_get_kv`) was computed but used *only* for change
  detection: the live HAL call, the `/events` "config" SSE echo and the value
  written to `/etc/timps.conf` all used the raw string. Posting an out-of-range
  numeric (e.g. `daynight.probe_max_skip_s` below its 3600 floor, or
  `image.brightness` above 255) left the daemon's in-memory value correctly
  clamped — `GET /control` reads `g_cfg`, so it was always right — but wrote the
  raw out-of-range text to the config file and pushed it over SSE. The file then
  disagreed with reality indefinitely (a reboot re-clamps in memory on load but
  never rewrites the file), and other open WebUI tabs showed the bogus value.
  Not a live-safety bug (the running daemon is governed by the clamped in-memory
  struct; `ing_control` re-reads `g_cfg` and only used the raw string for a log
  line), purely a persistence/display inconsistency. Fixed by feeding the
  canonical read-back value (exactly what `GET /control` reports) to all three
  consumers. The read-back is now taken unconditionally after the write (not
  gated on the *before*-write readability flag) so the legacy `osdN.*`
  all-streams keys — unreadable while per-stream item sets have diverged, but
  re-converged by the write — also persist their clamped value.
  Edge case ruled out: keys whose clamp happens but whose value is *not*
  read-back-able (`F_NOGET` fields `jpeg_quality`/`jpeg_fps`/`logo_w`/`logo_h`,
  and clamped ints inside `noget` sections `jpeg`/`srt`/`rtsp`/`http`/`events`/
  `general`/`sim`) would keep the old raw-value behaviour — but none of those
  keys are settable through `control_apply_json`, so the residual gap is
  unreachable in practice. Verified in `timpsd-sim`: for several ranged keys the
  `GET /control` read-back, the on-disk config bytes and the `/events` config
  push now all agree on the clamped value; QA section 8b (every live-settings
  round-trip: image/audio/osd/privacy/motion/daynight/record/timelapse, the
  persist-only `video0.bitrate` and `audio.codec` checks) stays 15 PASS / 0
  WARN / 0 FAIL, and the unchanged-value skip, the `image.running_mode`
  re-assert-without-persist and the `motion.sensitivity` quantization skip are
  behaviourally unchanged.

### Changed
- **`daynight.probe_max_skip_s` (the passive-evidence-skip outer bound above)
  is now a live-configurable setting** instead of a compile-time-only
  `DN_PROBE_MAX_SKIP_S` constant, requested after confirming the skip fix on
  real hardware overnight. Default unchanged (43200s/12h); range 3600–604800s,
  deliberately floored at 1h in `config.c`'s validation table and clamped
  rather than accepted below it — this stays a safety net, not a switch to
  turn the self-healing check off outright.

## [1.7.6] - 2026-08-03

### Fixed
Comprehensive audit for the same bug class as the v1.7.5 day/night fix — a
thread reaching a state with (1) healthy-looking continued execution, (2)
zero log output, (3) no reachable recovery path — across the rest of the
codebase, followed by fixes for every confirmed instance:

- **Motion detection could silently stall forever with `motion.enabled`
  still reporting true.** `imp_motion.c`'s IVS poll loop treated every
  `PollingResult`/`GetResult` failure as a bare retry with no counter, no
  log, and no recovery: a driver/SDK wedge left the thread ticking at the
  poll rate while `/control` kept claiming motion was live and the last
  "active" grid snapshot froze in place — silently killing motion-triggered
  recording downstream. Added a stall watchdog (10s of consecutive misses)
  that cycles the IVS channel and surfaces a new `motion.stalled` status
  field instead of failing silently.
- **RTSP sessions could become immortal.** The idle-reap exemption keyed off
  `session.tcp`, a flag latched at SETUP time and never cleared — but
  several real transport combinations (UDP video + TCP-only backchannel, a
  transport-switch re-SETUP, a SETUP-but-never-published TCP audio track, an
  encoder wedge before the first frame) set that flag while never actually
  writing a byte over TCP, so neither the idle reaper nor `SO_SNDTIMEO` could
  ever catch an ungracefully-dead client on that session. The exemption now
  tracks real per-sink TCP write success instead of the latched transport
  choice.
- **HTTP fMP4/MJPEG and SRT streaming loops could spin forever on an
  encoder stall.** Disconnect detection was entirely data-driven (piggybacked
  on send/receive of media), so a stalled encoder combined with a TLS client
  (whose non-blocking recv can never observe an orderly close) or a client
  that vanished without a clean TCP close left the loop spinning at its poll
  cadence indefinitely, pinning a client slot. Added a 60s no-packet idle
  bound to all three loops. The `stream.mp4`/`stream.mjpeg` pre-keyframe
  discard state also only ever requested one IDR and never re-checked for a
  disconnected client; it now retries the IDR request and probes for
  disconnect every ~1s while waiting.
- **Audio watchdog could never trip on a persistently failing `GetFrame`.**
  The miss-streak counter was reset unconditionally right before calling
  `IMP_AI_GetFrame`, so a GetFrame that kept failing after a successful
  `PollingFrame` reset its own watchdog on every tick — audio died silently
  and permanently (with a busy-loop risk, since that path had no `usleep`
  either) instead of tripping the existing 500-miss teardown.
- **JPEG (snapshot/MJPEG) encoder thread had no stall watchdog at all**,
  unlike the video encoder thread, despite being able to pin the
  framesource 24/7 once wedged. Added the same PollingStream-miss-counter +
  framesource recycle cycle video_thread already had.
- **Framesource `EnableChn` failures were never retried** once the
  refcount left them at ≥1 (e.g. motion detection holding a pin) — every
  subsequent user believed the channel was enabled. `fs_use()` now retries
  the real hardware enable independent of the refcount transition, closing
  this for the common single-holder case (co-holder cases are a documented
  partial gap, tracked as a follow-up rather than rushed in without
  hardware validation).
- **Backchannel/speaker ownership had no inactivity release.** A session
  that talked once and then went quiet (but kept its RTSP connection open)
  held the backchannel decode election and the physical speaker
  indefinitely — every other client's talk audio was silently dropped and
  the play-clip queue never played. Both now re-elect/release after 10s of
  silence from the current owner.
- **SRT client threads had no liveness check at all** when the source
  stopped publishing (`if (!p) continue;`), unlike the equivalent HTTP
  path. Added the same 60s idle-stall bound.
- Lower-severity visibility/config-trap fixes found in the same pass:
  `record.post_roll_s=0` made motion-triggered recording silently record
  nothing, ever (config minimum raised to 1); `/control`'s `record` status
  now exposes whether the motion gate backing motion-mode recording is
  actually available/enabled, and whether a manual recording override is
  latched; the OSD updater thread's create-failure path now logs (matching
  every sibling thread); the day/night "ISP unreadable" idle path is now a
  visible one-shot warning instead of debug-only.

Every fix independently reviewed by a second model pass against the actual
diff (not just the diagnosis) before landing; one review finding (a
`hal_ingenic.c` comment overclaiming the framesource-recycle fix under a
co-holder) was corrected to accurately describe the remaining gap. Verified
via `make sim` and a real T31 cross-build; deployed and QA-tested on one
camera before fleet rollout.

## [1.7.5] - 2026-08-03

### Fixed
- **Day/night thread could get permanently stuck at boot with zero self-
  healing.** From `DN_UNKNOWN`, the decision silently stays put while gain
  sits inside the day/night dead-zone (300..3000 default) — by original
  design. But a camera can boot with the ISP already in a *persisted* mode
  and a dead-zone reading (e.g. a restart in daylight with a stale night
  config), and both self-healing probes (periodic reconfirm, sustained
  brightening) are gated on `cur==DN_NIGHT` — which `DN_UNKNOWN` never
  satisfies. Result: a camera could render night video (or day, in the
  inverse case) indefinitely after a reboot, with a perfectly healthy
  thread producing zero log lines, only discovered live on a T31 that
  restarted at 09:23 in broad daylight and stayed dark for hours.
  Once the boot-settle window ends still undecided, the thread now adopts
  the persisted `image.running_mode` as its internal state (the ISP is
  already running it, so nothing switches) so the normal in-mode triggers
  and probes arm. Since an adopted night is a guess rather than a
  measurement, its first day-pipeline verify probe fires within 5 minutes
  (or sooner if `night_reconfirm_s` is set lower) — once, even when
  periodic reconfirm is disabled. Pre-existing gap, not a v1.7.4
  regression; v1.7.4 only happened to be the build running when a restart
  finally landed in the dead-zone. Verified in `timpsd-sim` replaying the
  exact incident (adopts, verifies, and reaches day in ~25s versus
  indefinitely stuck before) plus a one-shot-probe-with-reconfirm-disabled
  case and two clean (non-dead-zone) boots showing zero adoption noise.

## [1.7.4] - 2026-08-03

### Fixed
- **Day/night baseline drift ratcheting into an overnight flap loop.** The
  v1.7.3 hardening's upward-only EMA baseline drift tracked raw gain ticks;
  noisy night AGC ratcheted the baseline to its noise ceiling, causing
  night↔day to flap every few minutes to every hour, all night, on real
  cameras — worse than the bug it was meant to fix. Replaced with a
  night-only smoothed gain driving a slow, symmetric baseline drift, an
  edge-armed brightening probe that disarms after a failed attempt, and an
  8s post-probe AE-stability gate so a lit room's exposure-convergence
  transient can't kill a legitimate probe. Verified against the exact
  logged flap pattern in `timpsd-sim`: zero flaps over 3 minutes where
  v1.7.3 flapped every 1-2 minutes.

## [1.7.3] - 2026-08-02

### Fixed
- **Adaptive night→day threshold too strict for a real light source.** Two
  live incidents: a basement whose only light dropped gain to 65% of a
  cleanly-sampled night baseline (never crossing `day_gain_pct`'s 60% bar),
  and a room whose baseline was sampled mid-lighting-transition
  (unrepresentatively low). The trigger is now floored at
  `total_gain_day_threshold`, the baseline drifts toward observed gain
  instead of staying fixed, and a "sustained brightening" probe forces an
  early day-pipeline recheck instead of waiting up to `night_reconfirm_s`.
  (Superseded by the fix in 1.7.4 above once this introduced its own
  regression.)
- `night_baseline`/`day_trigger` (the adaptive values currently in effect)
  are now exposed read-only in `GET /control` and the `/events` SSE push.

## [1.7.2] - 2026-08-02

### Fixed
- `boot_settle_s`/`boot_settle_max_s`/`boot_stable_pct`/`night_reconfirm_s`
  (new in 1.7.1) were live-settable but never actually appeared in the
  `GET /control` status JSON — a separate hand-written serializer had its
  own hardcoded field list, unrelated to the settings path.

## [1.7.1] - 2026-08-02

### Fixed
- **False night-mode latch surviving a reflash into broad daylight.** A
  fixed 5s post-boot settle window was too short for a cold/freshly-
  reflashed sensor's AE to converge, so a transient gain spike could
  commit straight to night regardless of real daylight and never recover.
  `boot_settle_s`/`boot_settle_max_s`/`boot_stable_pct` now wait for
  several consecutive gain readings to actually stabilize before trusting
  the first decision, and a new `night_reconfirm_s` periodically forces a
  real day-pipeline probe so an already-latched false night self-heals
  instead of requiring a manual `/control` override.

## [1.7.0] - 2026-08-02

### Added
- **HTTP Digest authentication** (RFC 7616 `qop=auth` + legacy RFC 2069)
  alongside the existing Basic auth, for both the HTTP preview endpoints
  and RTSP.
- **Read-only encoder telemetry** via `IMP_Encoder_Query`: per-channel
  queue/buffer stats (`registered`, `left_pics`, `left_stream_bytes`,
  `left_stream_frames`, `cur_packs`, `work_done`) and, on T31,
  `ave_bitrate` from `IMP_Encoder_GetChnAveBitrate`, exposed as a new
  `"encoder"` object in `GET /control`.
- **Per-client adaptive fMP4 frame-dropping** on weak links: a slow
  `/stream.mp4` client freezes on its last frame and resumes cleanly at
  the next keyframe instead of stalling every subscriber, with drop stats
  (fps/kbps/resolution/drops) visible in status. Defaulted on once
  hardware-verified.
- **Live IVS motion sensitivity** via `IMP_IVS_SetParam` (no grid rebuild
  needed for a sensitivity-only change), and opt-in AEC
  (`IMP_AI_EnableAec`) for the backchannel.
- `USE_RECORD`/`USE_TIMELAPSE` compile-time flags to shrink SD-less builds;
  `{fpsN}`/`{bitrate}` OSD placeholders for a specific stream's measured
  throughput.

### Changed
- **`rotation=180` removed on classic-API SoCs** (T10/T20/T21/T23/T30/T31/
  C100), since it's mechanically identical to `image.hflip`+`image.vflip`
  there — then **restored specifically for T40/T41**, which have a genuine
  per-channel I2D-based 180° distinct from their (global) hflip/vflip
  registers. Final `caps.rotation`: T31 `[0,90,270]`, T40/T41
  `[0,90,180,270]`, no-rotation SoCs `[0]`.
- `sendmmsg`-batched UDP video RTP per access unit, table-driven
  `/control` key lookup (~17KB smaller `.text`), explicit per-thread-type
  stack sizes, and a just-in-time timelapse hub subscription (was held
  24/7) — all throughput/footprint work with no behavior change.

### Fixed
- **T31 FS-rotate / T23 SW-rotate crash safety.** A rotation request
  outside the vendor-safe envelope (64-aligned & ≤1280x704 & ≤15fps for
  T31; 16-aligned & ≤704x576 & ≤15fps for T23) used to silently fall back
  to an oversized/misaligned software path that then failed encoder
  bring-up and took the **entire multi-stream pipeline** down — reproduced
  live via a rotation the `/control` API had itself accepted and
  persisted. Both platforms now refuse an out-of-envelope rotation and
  bring that one stream up unrotated instead; a `SetChnRotate`/
  `YuvInit` failure is likewise isolated to the affected stream rather
  than aborting the whole daemon.
- **A batch of RTSP/RTP/RTCP/SDP conformance fixes** found across several
  review rounds: `SET_PARAMETER` answered as a keepalive (200, RFC 2326
  §10.9) instead of 405; idle TCP backchannel-only sessions reaped after
  the standard timeout (previously immortal, since they never trip the
  media-write timeout other TCP sessions rely on); `Content-Length`
  request bodies actually consumed so the byte stream stays framed;
  `rtsps://` scheme stripped so TLS clients resolve the right stream;
  unsupported `Require:` feature-tags answered 551; Digest `uri=`
  verified against the real request-target; orphaned UDP sessions reaped
  at 2x the advertised timeout; `CSeq` echoed on every error response;
  `HEAD` answers `GET`'s headers with no body (RFC 7231 §4.3.2); plus
  fixes for SDP truncation/`Content-Length` mismatches, `FD_CLOEXEC` on
  accepted sockets, and several `/control` JSON-encoding hardenings
  (control-char/UTF-8 handling, `\uXXXX` decoding, failing closed instead
  of shipping truncated JSON).
- **Motion detection**: IVS grid now uses pre-rotation frame dimensions
  with a transposed grid on the T23 SW-rotate path (was building the grid
  in the wrong orientation), sensitivity changes that map to the same IVS
  level are deduped, and `cooldown_ms` is floored and persisted correctly.
- **Day/night**: a queued ISP `running_mode` change is now actively
  latched (`fs_kick_running_mode`) instead of only taking effect on the
  next unrelated encoder event; a pre-switch hysteresis window (raptor-
  style) replaced blind reassertion; a transient reading during the AE
  settle window is now ignored instead of seeding a false decision.
- **Recording/timelapse**: `record.audio` toggles the hub subscription
  live; a dropped packet (not just a missed keyframe) now requests a
  rate-limited IDR; `gethostname()` results are NUL-terminated before use
  in path templates.
- Video/JPEG AU buffers now size from the actual frame instead of a fixed
  estimate (fixes both the 1.6.1 sub-stream stall class and an analogous
  JPEG/snapshot/MJPEG stall once a scene crosses a detail threshold — see
  below), audio speaker/backchannel gating and resampling edge cases, and
  a `/control` re-POST of an unchanged `image.running_mode` now still
  re-drives the ISP (some SoCs need the write even when the value didn't
  change).

## [1.6.4] - 2026-07-29

### Added
- **`{bitrate}` OSD text placeholder.** Reports the live measured
  throughput (kbit/s) of the monitored stream, mirroring the existing
  `{fps}` placeholder's mechanism and style. Shows `0` when the encoder
  has no active consumer rather than a frozen last-seen value.

### Fixed
- **JPEG snapshot/MJPEG/WebUI preview going permanently dark once a scene
  crosses a detail threshold.** `jpeg_thread()`'s buffer starts at a
  ~0.5 byte/pixel estimate, bounded to `[MS_JPEG_BUF_MIN, MS_JPEG_BUF_MAX]`
  — same class of bug as the `[1.6.1]` AU buffer fix, but unlike a video
  frame, nothing here shrinks a JPEG scene back down once it crosses the
  estimate (e.g. daylight bringing out more detail than a dawn/dusk
  scene), so every frame overflowed and got dropped forever from that
  point on: snapshots returned "no frame", MJPEG and the WebUI preview
  went dark, while day/night switching and RTSP video kept working fine
  (different codec/buffer entirely) — easy to mistake for a day/night bug
  from the WebUI. Now sums the pack lengths before assembly and grows the
  buffer (bounded by `MS_JPEG_BUF_MAX`) to fit the real frame, same as the
  AU buffer. Verified on real hardware (cam-L Y4, T23n): `/snapshot.jpg`
  went from HTTP 503 "no frame" with continuous buffer-overflow log spam
  to a valid ~450KB daytime JPEG, no overflow since.

## [1.6.3] - 2026-07-28

### Fixed
- **1-3s browser preview lag behind the physical camera (noticeable during
  PTZ).** Two independent contributors on the encoder→browser path:
  - The embedded MSE player JS (`src/mp4/httpd.c`) only corrected its
    live-edge position once it drifted more than 6s behind, jumping back
    to just 1s behind even then. With `autoplay`, the browser starts
    playback wherever it first had enough buffered data (typically 1-3s)
    and then plays at a flat 1x forever — that initial gap never shrunk on
    its own. Replaced the dead-zone jump with active drain:
    `playbackRate` now scales 1.0→1.3x with how far behind live the
    player is, settling at a steady-state ~0.5s behind live (kept as
    jitter margin), with a hard seek reserved for a large post-stall
    drift (>4s).
  - The HTTP/fMP4 listener never set `TCP_NODELAY` (the RTSP listener
    already did) — Nagle's algorithm held small fragments until the prior
    write was ACKed, adding up to ~200ms of pure transport latency per
    fragment, compounding across every video/audio fragment sent.
  GOP size/B-frames/rate-control and the encoder polling loop were
  reviewed and ruled out: no B-frames are used (no look-ahead latency),
  the poll timeout only bounds idle-wait and never delays an
  already-produced frame, and the fanqueue has no steady-state queuing
  delay. GOP interval affects only startup/post-drop recovery, not
  in-progress PTZ framing, so it was left unchanged (shrinking it further
  would trade bandwidth/quality for no benefit here). Verified on real
  hardware (Cinnado D1 T31L x2).

## [1.6.2] - 2026-07-28

### Fixed
- **Video encoder permanent stall when a framesource enable silently
  fails.** `fs_use()` never checked `IMP_FrameSource_EnableChn()`'s return
  value, and the enable only fires on the 0→1 user-count edge. If it fails
  once — or "succeeds" without actually arming the channel, a failure
  class this file already documents twice (the AI watchdog, and the T31
  `nrVBs` case) — `video_thread()`'s `StartRecvPic` still reports success
  and `PollingStream` spins at `rc=-1` forever: the encoder never produces
  another frame. With a client still subscribed, the idle-stop debounce
  never fires, so the framesource never gets a fresh enable attempt — a
  permanent stall recoverable only by restarting the daemon. Observed live
  on a T31L main channel (`nrVBs=1`, i.e. no buffer slack) after streaming
  correctly for hours; the sub-stream (independent framesource, ≥2
  buffers) kept working the whole time. Now mirrors the existing AI
  watchdog for video: after `MS_VIDEO_WATCHDOG_ITERS` (~5s) consecutive
  `PollingStream` misses, force a real Stop/Disable/Enable/Start cycle
  instead of spinning; `EnableChn` failures are now logged instead of
  silently swallowed. Verified on real hardware (Cinnado D1 T31L): full QA
  pass (77 PASS / 0 FAIL) after the fix, including 20/20 clean TCP and
  20/20 clean UDP reconnect cycles through the previously-fragile
  enable/disable edge.

## [1.6.1] - 2026-07-28

### Fixed
- **Sub-stream permanent stall on a large (e.g. complex-scene) IDR frame.**
  `video_thread()`'s AU assembly buffer starts at a ~0.5 byte/pixel
  estimate, clamped to `[MS_AU_BUF_MIN 128KB, MS_AU_BUF_MAX 1MB]`. For a
  small sub-stream (e.g. 640x360) that estimate sits at the 128KB floor,
  which a complex-scene IDR can exceed. The overflow handler used to drop
  the oversized frame and force a fresh IDR — but an IDR is the *largest*
  frame type, so the forced replacement overflowed too, forced another
  IDR, overflowed again: a permanent self-reinforcing stall that delivered
  zero decodable video on that stream from the first oversized frame
  onward (found as "only one stream works" — main stayed fine on its
  larger 1MB cap). Now sums the pack lengths before assembly and grows the
  buffer (bounded by `MS_AU_BUF_MAX`) to fit the real frame instead of
  truncating it; the `IMP_Encoder_RequestIDR()` call on the (now
  last-resort, >1MB-AU-or-failed-realloc-only) overflow path is dropped,
  since forcing an IDR there was the actual cause of the stall — a dropped
  frame already recovers via the existing
  `fanqueue_take_dropped_key`/`hub_request_idr` path on a real client.
  Verified on real hardware (cam-L Y4, T23n): the sub stream went from
  zero video across 20+ minutes and every reconnect to streaming
  correctly (640x360 h264@25+aac, IDR ~99KB) alongside the main stream,
  with zero overflow events since boot.

## [1.6.0] - 2026-07-27

### Added
- **Native speaker output (`IMP_AO`) — timps now owns the camera speaker
  directly, no more `/bin/iac`.** New `src/rtsp/speaker.c` is the sole
  `IMP_AO` owner and arbitrates two producers: the ONVIF **backchannel**
  (live RTP → PCM, always preempts) and a **system-sound play queue**
  driven by a FIFO at `/run/timps/audio_out` taking `PLAY url=<path>
  [vol= gain= rate= format= loop= delay=]` / `STOP` lines — the same
  protocol prudynt/raptor's `/usr/sbin/play` wrapper already speaks, so
  the WiFi captive-portal prompts, the post-upgrade chime and the ESPHome
  `media_player`/TTS integration all get a working speaker on a timps
  image for free. The play queue decodes Ogg-Opus (`opusfile`, gated on
  new `USE_PLAY_OPUS` like `USE_BC_AAC` gates the AAC backchannel), WAV,
  raw PCM16 and G.711 µ/A-law. New `USE_PLAY`/`USE_PLAY_OPUS` build flags
  (off by default; `USE_BACKCHANNEL` no longer needs `/bin/iac` present at
  all — `bc_available()` is always true once built in). New
  `hal_ao_open/write/close/set_vol/set_gain` in the HAL mirror the
  existing `IMP_AI` bring-up (rate-fallback loop, lazy open/close); a new
  `src/codec/resample.c` (extracted from `backchannel.c`) is shared by
  both producers.
- **Live speaker volume/gain + WebUI-driven system-sound play.**
  `audio.spk_volume`/`spk_gain` were parsed and persisted but never
  actually reached the hardware before; now every `IMP_AO` open applies
  them, and `POST /control {"audio":{"spk_volume":..,"spk_gain":..}}`
  writes through live (`caps.audio` gains the two keys, gated on an AO
  pipeline being compiled in). `GET /control` gains
  `caps.play={available,sounds:[...]}`, enumerated from
  `/usr/share/sounds` (`.wav` always listed since the µ-law/PCM decoder
  needs no library; `.opus` only when `USE_PLAY_OPUS` is actually built,
  so the list never offers a file this exact build can't decode).
  `POST {"speaker":{"play":"<file>"}}` / `{"stop":1}` enqueues on the FIFO
  after validating the name against that directory (rejects `/`, `..`,
  non-regular files) — this is what drives the thingino WebUI's
  test-sound dropdown and live speaker volume slider.
- **Day/night: time-window and sunrise/sunset override modes.** The
  native detector could previously only decide from the ISP sensor
  (`total_gain`/brightness). `daynight.mode` (`sensor`/`time`/`sun`, a
  string token) adds two sensor-independent modes: **`time`** forces by
  the local wall clock — a fixed `[time_night_start .. time_day_start]`
  `"HH:MM"` window, wrapping past midnight (e.g. night 20:00, day 06:30).
  **`sun`** forces by today's real sunrise/sunset for
  `sun_latitude`/`sun_longitude` via the standard low-precision sunrise
  equation (pure math, UTC epoch throughout), each edge shiftable by
  `sun_sunrise_offset_min`/`sun_sunset_offset_min` (negative allowed);
  polar day/night degenerate cases fall back to permanent day/night
  instead of NaN. `sensor` stays the default and its gain/brightness
  branch is untouched; `time`/`sun` reuse the existing switch + minimum-
  dwell machinery, and `daynight.enabled=0` (manual) still suppresses
  forcing in all three modes. `GET /control` exposes the new config
  fields plus today's computed sunrise/sunset (`sun_computed_sunrise`/
  `sunset`, local `"HH:MM"`) so a UI can sanity-check the configured
  lat/long before trusting it.
- **T31(L) `nrVBs` buffer-count override** (`video.buffers`, raptor-style):
  the T31 non-scaled-channel safety clamp (see Fixed below) now only
  applies to the *default* buffer count — an explicit `buffers=` in
  `timps.conf` is trusted as-is (with a warning, since a bad value fails
  silently down in the kernel/dmesg), letting a board/sensor combination
  that doesn't hit the constraint opt out without patching code.

### Fixed
- **Play-file tail no longer cut short on normal end-of-clip.** Two
  layered bugs, both in `hal_ao_close()`'s drain path: (1) it
  unconditionally discarded the AO ring buffer (`IMP_AO_ClearChnBuf`) on
  every close, including a clip finishing normally, not just on
  stop/preempt — a `drain` flag now distinguishes the two, discarding
  immediately only on stop/preempt/backchannel-takeover. (2) the drain
  path's fixed sleep (one `MS_AI_FRM_NUM`-period ring's worth, ~0.24 s)
  assumed that was the whole story, but the IMP AO keeps its own
  playback cache on top of that ring — the real residual is ~0.7 s, so
  the fixed sleep still closed the channel ~0.5 s early (e.g.
  "Configuration portal is down" stopped after "portal"). Now uses
  `IMP_AO_FlushChnBuf`, the SDK's "wait for the last segment to finish
  playing" primitive, which blocks until the whole cache has actually
  reached the DAC regardless of depth. Verified acoustically via RTSP
  mic loopback across clips from 0.6 s to 2.7 s, before/after audible
  span matched against each source clip's real content window.
- **T31(L) `nrVBs=1` clamp scoped to `PLATFORM_T31` only.** The non-
  scaled-channel buffer-count safety clamp in `fs_create()` (shared
  across every SoC family) fired for any chip's channel requesting >1
  buffer at native sensor resolution, but the kernel constraint requiring
  it was only ever observed on T31(L) — T10/T20/T21/T23/T30/T40/T41/C100
  now keep their untouched 2-buffer default.

## [1.5.0] - 2026-07-26

### Changed
- **Default `http.port` moved 8080 → 8880.** Port 8080 clashed with the
  ONVIF daemon (`onvif_srvd`), which also listens there; whichever bound
  first won, so ONVIF could fail to start when timps grabbed 8080. timps now
  defaults to `8880`, leaving 8080 to ONVIF. The port is still configurable
  via `http.port`; the WebUI reads the live port from `/x/timps-token.cgi`,
  so browser pages follow automatically.
- **Sub-stream OSD default `font_size` 24 → 12 px.** Better fit on typical
  sub-stream resolutions; still an absolute px value, not auto-scaled — see
  `osd1.*` in `timps.conf.example`.

### Added
- **Optional image rotation** (`USE_ROTATE`/`USE_SW_ROTATE` build flags,
  `videoN.rotation` config key: `0|90|180|270`). 180° works on every SoC;
  hardware 90/270 on T31/T40/T41; software 90/270 (CPU transpose + SW
  JPEG/OSD) on T23. Restart-required; downstream (encoder, RTSP SDP,
  fMP4/MP4, OSD, snapshots) all use the post-rotation dimensions via one
  helper. Off by default, ~0.2 KB when disabled. Known limitation: on T31,
  90/270 can't carry a hardware OSD/privacy overlay (libimp IPU-OSD stride
  bug) — see `docs/rotation.md`.
- **Optional ONVIF audio backchannel** (`USE_BACKCHANNEL`/`USE_BC_AAC` build
  flags, `audio.backchannel`/`backchannel_codec`/`backchannel_rate` config
  keys, `caps.backchannel.available`). Implements ONVIF Profile T two-way
  audio: an RTSP client streams RTP audio (PCMU/PCMA pure-C, or AAC via
  libhelix-aac) to the camera; timps decodes + resamples it to PCM16 and
  pipes it to `/bin/iac -s` (thingino's `ingenic-audiodaemon`) — timps itself
  never opens `IMP_AO`, so it works identically on every SoC as long as the
  audiodaemon is installed. See `docs/backchannel.md`.
- **Optional HTTPS + SRT (compile-time gated).** New `USE_TLS` (mbedTLS) and
  `USE_SRT` (libsrt) build flags, auto-enabled by the buildroot package
  selection (`BR2_PACKAGE_MBEDTLS` / `BR2_PACKAGE_LIBSRT`) - if the lib isn't in
  the image nothing changes. `USE_TLS`: a small mbedTLS wrapper (`src/tls.c`)
  behind which the HTTP server can run **HTTPS** (`http.https` + `http.tls_cert`
  / `http.tls_key`); the httpd I/O now goes through a TLS-aware send/recv layer
  that is byte-for-byte the old plain path when `USE_TLS` is off. `USE_SRT`:
  MPEG-TS over SRT output in listener mode (`src/srt.c`, `srt.enabled`/`port`/
  `channel`/`latency_ms`/`streamid`/`passphrase`) served from the hub like the
  recorder. Config keys for RTSPS (`rtsp.tls`/`rtsp.tls_port`) are parsed and
  reserved. NOTE: the TLS and SRT code paths cannot be built in the x86 sim
  (no mbedTLS/libsrt) - the default build stays verified; the TLS/SRT paths and
  the hand-rolled TS muxer need on-device verification.
- **Local recording to SD** (`record` section + `/control` action): records one
  video stream (+AAC audio) to `<dir>/<hostname>/records/<strftime>.mp4` as
  fragmented MP4, reusing the `/stream.mp4` muxer (`src/record.c`). Modes:
  `continuous` or `motion` (pre-roll ring from the keyframe before the trigger +
  `post_roll_s` after the last motion). Segments rotate every `record.segment_s`
  at a keyframe; oldest files are pruned to keep `record.min_free_mb` free.
  `GET /control` reports a `record` status object (recording/channel/mode/bytes/
  free_mb/file) and `caps.record`; `{"record":{"active":1|0}}` is a manual
  start/stop override (the WebUI record button). thingino path defaults
  (`/mnt/mmcblk0p1`, `<host>/records/` tree). Verified end-to-end in the x86 sim
  (valid MP4 segments via ffprobe).
- **Privacy cover masks** (`privacy` section, `/control` + config): solid filled
  rectangles per video stream (`privacy<S>.<N>.{enabled,x,y,w,h,color}`, up to
  `MS_MAX_PRIVACY` per stream) that black out sensitive areas, implemented as IMP
  OSD cover regions in the per-stream OSD group. Applied LIVE (create/show/hide/
  move without a restart, as long as OSD or a privacy region was on at startup)
  and persisted. `GET /control` dumps the `privacy` tree and advertises
  `caps.privacy = {available, max_regions}`. Replaces the prudynt-era WebUI
  privacy page's dependency on the `json-prudynt.cgi` bridge. NOTE: the IMP cover
  region call in `imp_osd.c` uses the common SDK form and needs on-device
  verification against the exact `<imp/imp_osd.h>` coverData layout.
- **Token now also unlocks HTTP media viewing** (`USE_CONTROL` builds): the
  `/control` token (per-boot `http.token_file` + optional persistent
  `http.token`, same constant-time check) is accepted on `/stream.mp4`,
  `/stream.mjpeg` and `/snapshot.jpg` (incl. `?chn=N`) as `?token=` — the
  only form an `<img>`/`<video src>` can use — or `X-Timps-Token`. This lets
  the thingino WebUI previews load the streams DIRECTLY from the HTTP port
  (no on-device proxy CGIs) even with `http.user` set. Media access is now
  localhost ∨ token ∨ Basic ∨ open-when-no-user — the existing rules are
  unchanged, the token is a pure addition; it still never unlocks RTSP, and
  non-media paths (`/` player, bogus paths) are NOT unlocked by a token.
  The media endpoints also answer the CORS `OPTIONS` preflight now, and
  `/stream.mjpeg` + `/snapshot.jpg` responses carry
  `Access-Control-Allow-Origin: *` like `/stream.mp4` always did, so
  cross-origin `fetch()`es of all three work. Caveat as with `/events`: a
  query token can end up in access logs — accepted on a LAN.
- **`GET /events` SSE push stream** (`USE_CONTROL` builds): a long-lived
  `text/event-stream` that PUSHES JSON state instead of being polled —
  `event: motion` (the `/control` motion object, emitted when the active
  grid/enabled/geometry/sensitivity changed), `event: daynight` (the
  `/control` daynight object, on a mode flip or ≥1 % brightness / ≥5 % gain
  move) and a periodic `event: stats`
  (`{"uptime_s","clients","video":[{"chn","subs","fps"},…]}`, every
  `events.stats_ms`). `?stream=motion,daynight,stats` filters the types
  (default all). Same auth as `/control` (localhost / token / Basic, CORS +
  OPTIONS preflight); the token is also accepted as `?token=` because
  EventSource cannot send headers. On connect: `retry: 3000`, a
  `: connected` comment and the full current state once; afterwards
  per-connection dedup (last-sent snapshot per event type) plus a `: ping`
  keepalive (~12 s) that doubles as dead-client detection. New tiny notify
  hub `src/events.c/.h` (generation counter + `CLOCK_MONOTONIC` condvar):
  `events_notify()` is called from the IVS result thread (grid changed,
  start/stop), the day/night sampler (real changes only) and `/control`
  writes to `motion.*`/`daynight.*`/`image.running_mode`; it is a no-op stub
  without `USE_CONTROL`, so every build permutation still links. Config:
  `events.enabled` (default 1), `events.stats_ms` (default 2000, 0 = off),
  `events.max_clients` (default 8; beyond → `503`, so an /events flood
  cannot exhaust the HTTP connection threads). The status-object JSON is
  built by shared helpers (`control_motion_json`/`control_daynight_json`),
  so `/control` and `/events` emit identical shapes by construction. The
  thingino WebUI preview overlay now subscribes to `?stream=motion` (with a
  4 Hz `/control` polling fallback) instead of polling.
- **Grid motion detection (IMP_IVS)**: the single detection ROI became a
  configurable `motion.cols` × `motion.rows` GRID of IMP_IVS move-ROIs laid
  evenly over the `motion.monitor_stream` frame (integer pixel split, the last
  row/column absorbs rounding; cell index row-major = `row*cols+col`).
  `cols*rows` is clamped to the SDK's compile-time `IMP_IVS_MOVE_MAX_ROI_CNT`,
  taken from the `imp_ivs_move.h` being built against via the new
  `motion_caps.h` (`MOTION_AVAILABLE`/`MOTION_MAX_CELLS`): 52 on most SDKs,
  **4** on the old T10/T20 3.9.0 SDK (grid defaults 5×5, 2×2 on 4-cell SDKs).
  The UI sensitivity 0..255 maps to IMP's 0..4 normal-camera range (one global
  value for all cells for now). SDKs without the move API compile a no-op stub
  and report the feature unavailable. The IVS group is now explicitly bound to
  the monitor stream's FrameSource (FS→IVS, unbound on stop) and the move
  interface is released via `IMP_IVS_DestroyMoveInterface` (both were missing).
- **Live motion control + status**: `motion.enabled`/`sensitivity`/`cols`/
  `rows`/`monitor_stream` are settable via `/control` and applied LIVE — the
  HAL cleanly stops and recreates the IVS channel (move params are create-time
  attributes). `cooldown_ms`/`on_motion` stay config-file only (`on_motion`
  runs through `system()`). `GET /control` gained `caps.motion`
  (`available`, `max_cells`) and a read-only `motion` status object:
  `{"available","enabled","cols","rows","max_cells","sensitivity",
  "monitor_stream","active":[0/1,... row-major, length cols*rows],
  "last_ms"}` (`last_ms` = ms since the last motion event, -1 = never). The
  thingino WebUI polls it directly on `:8880` with the `/control` token to
  draw a live grid overlay on the preview.

- **Token auth for `/control`**: the endpoint now allows any one of localhost
  (unchanged), a valid token, or HTTP Basic (unchanged). Tokens travel as an
  `X-Timps-Token:` header (preferred) or `?token=` query parameter, are
  compared in constant time and only unlock `/control` — never the streams.
  A random 128-bit per-boot token is generated from `/dev/urandom` and
  published to `http.token_file` (default `/run/timps.token`, mode 0640,
  `""` disables) so a local privileged helper (the thingino WebUI) can hand it
  to its authenticated browser session; an optional persistent `http.token`
  secret is also accepted for remote automation and is never written to the
  token file.
- **CORS on `/control`**: `OPTIONS` preflight (204, answered before auth — a
  preflight carries no credentials) and reflection of the request's `Origin`
  (+ `Vary: Origin`, `Access-Control-Allow-Headers: X-Timps-Token,
  Content-Type`, methods, max-age) on `/control` responses, so a browser page
  on another port (WebUI on `:80`) can call `:8880/control` directly with the
  token. `Access-Control-Allow-Credentials` is deliberately never sent.

### Fixed
- Target builds now pass `-I$(IMP_INC)/imp` too: the T10/T20 3.12.0 IVS
  headers include `<imp_ivs.h>` without the `imp/` prefix and did not resolve
  with `-I$(IMP_INC)` alone.
- **Command injection hardening**: `daynight.switch_cmd` (day/night switch
  script) and `motion.on_motion` (motion-trigger script) now run via
  `fork()`+`execlp()` instead of `system()` — no shell, so a value containing
  shell metacharacters just fails to exec instead of running as injected
  commands. Both keys were already config-file-only (never settable via
  `/control`), but this closes the gap for anyone with config-file write
  access. See `dev_notes/SECURITY_AUDIT_2026-07-23.md`.
- **Value clamping**: `audio.gain` now clamps to the IMP-documented mic PGA
  range (0..31, was 0..100); `audio.volume`/`alc_gain`/`spk_volume`/
  `spk_gain` and OSD `logo_w`/`logo_h`/`outline` are clamped against their
  real IMP/rendering limits so out-of-range `/control` values can't wrap or
  blow up an allocation.
- `hal_get()`'s return value is now NULL-checked before its first use at
  startup (previously dereferenced once, in the startup log line, before the
  existing check further down).

## [1.2.0] - 2026-07-11

### Added
- **Full ISP image control via `/control`**: the `image` section now covers the
  complete tuning set — brightness, contrast, saturation, sharpness, hue, h/v
  flip, running_mode, anti-flicker, AE compensation, max analog/digital gain,
  sinter & temper (noise), DPC, defog, DRC (WDR), highlight-depress (tone),
  backlight compensation and white balance (mode + R/B gain) — applied live via
  the matching `IMP_ISP_Tuning_*` call. A compile-time per-SoC capability matrix
  (`isp_caps.h`, T10–T41 + C100) is reported as `caps.image` so a UI can grey
  out what a given SoC cannot do; unsupported keys still persist.
- **Full audio control via `/control`**: live mic volume, gain, ALC gain,
  high-pass filter, AGC (+ target level / compression), noise-suppression, and a
  **live mic mute** (`audio.mute` — captured frames are dropped before the
  encoder/hub, no restart). Capability matrix in `audio_caps.h` → `caps.audio`.
  Codec / sample-rate / bitrate / channels persist and apply on restart.
  Speaker & forced-stereo have no IMP-AO path and are reported unsupported.
- **Full encoder & sensor control** (persist + restart): `video.N` accepts the
  whole per-stream key set (codec, width, height, fps, bitrate, rc_mode, gop,
  max_gop, profile, qp, min/max_qp, rotation, buffers, enabled, rtsp_path) and a
  new `sensor` section (model, i2c_addr, fps, width, height). These never touch
  the running pipeline; `GET /control` flags them in `caps.restart` and dumps
  the current values so a UI can populate.
- **Per-stream OSD**: every video stream has its own independent overlay set
  (`osd.items[stream][item]`). Canonical keys `osd<S>.<N>.<field>` (e.g.
  `osd0.0.text`, `osd1.2.x`); legacy `osd<N>.<field>` keys still load and mirror
  onto every stream. `/control` accepts `"osd0"/"osd1"` objects (live via
  `imp_osd_apply(stream,item)`) and still the shared legacy `"osd"` object.
- **OSD text outline/stroke**: new per-item `outline` (width px, 0 = off,
  default) and `outline_color` (`0xAARRGGBB`, default black). The TTF and
  embedded-bitmap rasterizers dilate the glyph coverage and blend the stroke
  under the fill; the region grows by the outline width. `caps.osd` lists the
  new leaves.
- **Day/night measurement exposed** (`daynight_get_status()`): the detection
  thread derives the **total gain** from the isp-m0 gain fields (IMP log2 units)
  converted to the `GetTotalGain` [24.8] linear scale (256 = 1×, matching what
  prudynt/raptor report), keeps sampling in manual mode, and `GET /control`
  reports `daynight: {enabled, mode, brightness%, total_gain}` (−1 = unknown; a
  stub answers unknowns without `USE_DAYNIGHT`).
- **System log output**: timps now also logs to syslog (tag `timpsd`) so
  messages appear in `logread` (the init script backgrounds timpsd, so its
  stderr is otherwise discarded). On by default; disable with
  `general.syslog = false`.

### Changed / Fixed
- **Idle CPU** (~19 % → ~0 with no clients): on-demand now stops the
  `IMP_FrameSource` channel (not just the encoder) once a stream has no
  subscribers — an enabled FrameSource kept capturing/piping frames through the
  FS→OSD→encoder groups in the libimp worker threads. Producer threads now block
  on a condition variable instead of a poll loop, and the OSD updater only
  renders while a stream has viewers. Reactivation is immediate; the monitored
  FrameSource is pinned while motion detection is enabled.
- **`GET /control` capabilities** now report `caps.{image,audio,osd,restart}` so
  UIs can present exactly what this build/SoC supports.

## [1.1.0] - 2026-07-11

### Added
- **Live control API** (`POST`/`GET /control`, compile flag `USE_CONTROL`, on by
  default). A nested JSON blob changes settings live *and* persists the changed
  keys back to the config file (atomic tmp+rename, comments/order preserved).
  Supported: `image` (brightness, contrast, saturation, sharpness, hue, hflip,
  vflip, running_mode), `audio` (volume, gain), `osd.N` overlays, `video.N`
  bitrate (persisted only — applies on restart). The legacy flat form and
  `{"force_mode":"day"|"night"}` still work. Requests from localhost bypass
  auth; remote access requires configured HTTP/RTSP credentials.
- **Native automatic day/night** (compile flag `USE_DAYNIGHT`, on by default). A
  background thread reads ISP brightness from `/proc/jz/isp/isp-m0` and applies
  threshold + hysteresis + transition-delay logic (ported from thingino's
  `daynightd`), switching via the board's `daynight day|night` script (IR-cut /
  IR-LEDs / colour). Runtime toggle through `/control`
  (`{"daynight":{"enabled":true|false}}`). New `daynight.*` config keys
  (`enabled`, `threshold_low`, `threshold_high`, `hysteresis`, `interval_ms`,
  `transition_s`, `switch_cmd`, `isp_path`).
- **Live OSD apply** (`imp_osd_apply`): OSD overlay changes made through
  `/control` are re-rendered on the running streams.
- `config_get_kv()` — read a config value back as a normalized string
  (used for change detection).

### Fixed / Hardened
- **`/control` change detection**: a value that does not actually change is no
  longer re-applied to the ISP nor rewritten to the config file. This stops
  clients that poll and re-post the same value every few seconds from hammering
  the ISP and, worse, rewriting the config on flash over and over.
- **`/control` input validation**: invalid values (`null`, `undefined`, empty)
  are rejected instead of being stored and parsed to `0`.
- **Config-injection defense**: persisted values are stripped of control
  characters and double quotes before being written to the flat config file.

### Build
- `USE_DAYNIGHT` added to the Makefile (target and host-sim recipes); both
  `USE_CONTROL` and `USE_DAYNIGHT` default on and can be disabled independently
  (`USE_CONTROL=0` / `USE_DAYNIGHT=0`), compiling the feature out entirely.

## [1.0.0]

### Added
- Initial import: Tiny IMP Streamer — pure-C RTSP + fragmented-MP4 + JPEG/MJPEG
  streamer for Ingenic SoC cameras, built straight on the vendor `libimp`
  (no live555 / libconfig / libwebsockets / libschrift). On-demand encoding,
  TrueType OSD, motion detection, RTSP-Digest / HTTP-Basic auth. Ingenic
  headers via the `ingenic-headers` submodule.

[Unreleased]: https://github.com/Lu-Fi/timps/compare/v1.15.0...HEAD
[1.15.0]: https://github.com/Lu-Fi/timps/compare/v1.14.0...v1.15.0
[1.14.0]: https://github.com/Lu-Fi/timps/compare/v1.13.5...v1.14.0
[1.13.5]: https://github.com/Lu-Fi/timps/compare/v1.13.4...v1.13.5
[1.13.4]: https://github.com/Lu-Fi/timps/compare/v1.13.3...v1.13.4
[1.13.3]: https://github.com/Lu-Fi/timps/compare/v1.13.2...v1.13.3
[1.13.2]: https://github.com/Lu-Fi/timps/compare/v1.13.1...v1.13.2
[1.13.1]: https://github.com/Lu-Fi/timps/compare/v1.13.0...v1.13.1
[1.13.0]: https://github.com/Lu-Fi/timps/compare/v1.12.1...v1.13.0
[1.12.1]: https://github.com/Lu-Fi/timps/compare/v1.12.0...v1.12.1
[1.12.0]: https://github.com/Lu-Fi/timps/compare/v1.11.1...v1.12.0
[1.11.1]: https://github.com/Lu-Fi/timps/compare/v1.11.0...v1.11.1
[1.11.0]: https://github.com/Lu-Fi/timps/compare/v1.10.1...v1.11.0
[1.10.1]: https://github.com/Lu-Fi/timps/compare/v1.10.0...v1.10.1
[1.10.0]: https://github.com/Lu-Fi/timps/compare/v1.9.33...v1.10.0
[1.2.0]: https://github.com/Lu-Fi/timps/compare/v1.1.0...v1.2.0
[1.1.0]: https://github.com/Lu-Fi/timps/compare/v1.0.0...v1.1.0
[1.0.0]: https://github.com/Lu-Fi/timps/releases/tag/v1.0.0
