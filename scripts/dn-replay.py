#!/usr/bin/env python3
"""dn-replay.py - day/night replay harness (design-notes section 6).

Drives a host-built timpsd-sim through synthetic or recorded gain traces and
asserts on the decisions it makes. Two modes, per the design notes' honest
statement of the two-pipeline problem (a faithful replay needs the gain of
BOTH pipelines at each instant, because which one gets read depends on the
decision the machine under test makes - and only one is ever observable in
the field):

  (a) REGRESSION replay on synthetic two-pipeline scenarios (the workhorse):
        ./scripts/dn-replay.py <scenario>.json
        ./scripts/dn-replay.py --all <dir>
      (scripts/dn-families/run.py generates the scenarios of make test-dn-replay)
      The scenario declares a day-pipeline curve AND a night-pipeline curve;
      the driver serves whichever one the machine's active mode selects
      (fake isp-m0 scrape file + a switch_cmd stub that records every board
      drive). Fully faithful, because the counterfactual reading exists.

  (b) INCIDENT replay on a recorded field trace (daynight.trace_path CSV):
        ./scripts/dn-replay.py --incident /path/trace.csv [--config k=v ...]
      Faithful only up to the first point where the machine's decision
      diverges from the recorded one - the recorded gain past that point
      belongs to a pipeline the machine under test may no longer be in. So
      it STOPS and reports "diverged at T" rather than continuing on
      invented data. Limited, but it answers the question every daynight
      fix commit answered by hand: would this build have diverged from the
      recorded behaviour, and when?

      Fidelity scales with trace density. Even a sub-grace probe-timing
      wobble makes the replayed machine read the OTHER pipeline for a few
      seconds around a probe, and any verify anchor latched from such a
      reading is corrupted - observed concretely: a 5 s-cadence trace of
      the 09-dawn-ramp scenario shifted the replayed brightening probe 30
      virtual seconds early, anchoring its verify on a night-pipeline 354
      instead of the recorded day-pipeline 523 and flipping the extension
      decision. For sim-recorded traces, record densely:
          make sim SIM_CFLAGS="-DMS_CLOCK_SCALE=60 -DDN_TRACE_EVERY=1 \
                               -DDN_TRACE_MAX_BYTES=8000000"
      Field traces at the default 5 s cadence remain usable, but treat a
      divergence verdict within one probe pair of a recorded probe as
      timing noise, not as a behavioural finding.

Time compression: the sim binary must be built with the virtual clock -
    make sim SIM_CFLAGS="-DMS_CLOCK_SCALE=<scale>"
and the harness must be told the same factor (per-scenario "scale" key /
--scale). All scenario times are VIRTUAL seconds; see MS_CLOCK_SCALE in
src/util.h for why no DN_* constant needs compressing. The binary's actual
scale is verified against the scenario's at startup (SimRun.check_clock) and a
mismatch is fatal - a binary that ignores the flag runs in real time and
passes everything vacuously, which reads exactly like "this scenario does not
discriminate". Read check_clock()'s comment before bisecting a historical fix.

Scenario JSON (all times virtual seconds, all gains IMP [24.8] linear):
  name, incident, description   - bookkeeping (incident = commit/date)
  scale                         - MS_CLOCK_SCALE the binary was built with
  duration_s                    - run length
  initial_mode                  - "day"|"night" (persisted image.running_mode)
  config                        - {"daynight.<key>": value, ...} overrides
  day_gain / night_gain         - [[t, gain], ...] breakpoints per pipeline
  no_ceilings                   - OPTIONAL bool: omit the MAX gain lines from
                                  the fake isp-m0 dump, so the daemon's AE
                                  reserve stays unknown (hr=-1). Models the
                                  dump variant without ceiling fields, where
                                  every clip protection is structurally
                                  absent - the case dn_ceiling_check() warns
                                  about.
  t41_dump                      - OPTIONAL bool: serve the open-tx-isp T41
                                  dump instead (AeIntegrationTime/AeAGain/
                                  AeMaxAGain/TotalGainDb, lower-case mode).
                                  Its AeMaxAGain is the uncapped sensor
                                  maximum, which the daemon must not take as
                                  the AE ceiling, so without ae_cap_gain the
                                  reserve stays unknown (hr=-1).
  ae_cap_gain                   - OPTIONAL linear [24.8] gain (t41_dump only):
                                  the AE gain cap. Served gains are clamped
                                  to it, and the sim's GetAeExprInfo stand-in
                                  (TIMPS_SIM_AE_INFO) reports it as AeMaxAGain,
                                  so the reserve is known.
  no_max_int                    - OPTIONAL bool: publish the integration time
                                  but NOT its maximum, so the daemon falls
                                  back to its own high-water mark (dn_read's
                                  g_int_hwm). This is what both fleet T20s do
                                  - isp_info, the older SDK naming - and the
                                  path on which the integration-time half of
                                  the AE-reserve test cannot be trusted.
                                  Requires day_int_ratio/night_int_ratio to
                                  have any effect. See scenario 29.
  isp_sticky                    - OPTIONAL {"stuck": "day"|"night",
                                  "from": <t>}: the ISP
                                  refuses to leave the stuck mode. switch_cmd
                                  still runs (the click is still recorded),
                                  but the served "ISP Runing Mode" - and the
                                  served pipeline - stay stuck until one
                                  switch TO the stuck mode arrives; after
                                  that edge the ISP follows normally. The
                                  harness form of the latch defect class
                                  (hal_ingenic.c): re-asserting a believed
                                  value is a no-op, only a real transition
                                  acts - cam-10 2026-08-21. With isp_sticky
                                  the mode_at / expected_mode assertions
                                  judge the RENDERED timeline (what was
                                  served), not the switch log, because with a
                                  stuck ISP the two are exactly what differ.
                                  "from" (default 0) is WHEN the ISP gets
                                  stuck; drives before it are followed
                                  normally. Needed since 2026-08-22: boot now
                                  performs a real transition of its own, and
                                  a model stuck from t=0 has its release edge
                                  consumed by the boot sequence before the
                                  runtime defect can occur. The field
                                  incident was a runtime transition, so this
                                  is also the more faithful model.
  day_lag_s                     - OPTIONAL seconds: after a switch to day the
                                  exposure keeps reading the last night-side
                                  value this long (T40 open driver: 554 read
                                  8 s after the switch, 22117 at 22 s; Eufy
                                  2026-10-25).
  isp_override                  - OPTIONAL [[t, "day"|"night"|null], ...]:
                                  from t on, the served "ISP Runing Mode"
                                  (and pipeline) is FORCED to the given mode
                                  regardless of switch_cmd; null releases the
                                  force. Models an operator driving the board
                                  script by hand while the daemon stands on
                                  its own decision - the cam-09
                                  reverse-desync of 2026-08-21. Overrides win
                                  over isp_sticky while active; like sticky,
                                  the mode assertions judge the rendered
                                  timeline.
  isp_manual                    - OPTIONAL [[t, "day"|"night"], ...]: the
                                  board script run by hand at t (cam .21
                                  2026-11-10): the ISP renders that mode until
                                  the daemon's next switch; mode assertions
                                  judge the rendered timeline.
  night_gain_noir               - OPTIONAL [[t, gain], ...]: the NIGHT pipeline
                                  with the IR illuminator switched OFF. This is
                                  the third optical state the 2026-08-17
                                  decision turns on - the daemon briefly kills
                                  the illuminator and compares, so a scenario
                                  that does not supply this curve cannot
                                  exercise the ratio path at all - and so the
                                  harness does not enable it there: without
                                  this curve daynight.irprobe_cmd is left
                                  unset and the scenario tests the audible
                                  IR-cut path it was written for. Supplying
                                  the curve is what opts a scenario in.
  t20_dump                      - OPTIONAL {"again_max": 128, "idg_max": 32,
                                  "it_max": 2246}: serve the T20 isp_info dump
                                  (SENSOR/ISP gain fields with their MAX
                                  lines, integration time WITHOUT its
                                  maximum) plus the sim's GetExpr stand-in
                                  (TIMPS_SIM_EXPR) with it_max, as on the
                                  OpenIMP Wyze Pan v1. Served gains are
                                  clamped to again_max and the ISP digital
                                  gain stays 0: the AE that stops at its
                                  analog cap. See scenario 55.
                                  "again_pub": the MAX SENSOR analog gain
                                  the dump publishes when it is not the
                                  clamp (open-tx-isp compact AE: the sensor
                                  maximum, 158 on jxf22, while the AE stops
                                  at 128); "isp_m0": true also publishes
                                  SENSOR Max Integration Time, as the open
                                  stack's isp-m0 does. See scenario 60.
                                  "isp_info_max": also serve isp_info next
                                  to isp-m0 publishing this MAX SENSOR
                                  analog gain (open-tx-isp dumps both; on
                                  the Pan isp_info says 128, the AE's cap,
                                  while isp-m0 says 158). See scenario 64.
  awb_lit                       - OPTIONAL [[t, rg, bg], ...] (step): the
                                  AWB colour statistics of the lit night
                                  picture (TIMPS_SIM_AWB). Without it the
                                  sim has none (color_trigger
                                  "unavailable"). The illuminator off and
                                  the day pipeline serve a far different
                                  colour, so a reading taken there shows.
  awb_noise_pct                 - OPTIONAL +-% uniform noise on awb_lit,
                                  seeded, redrawn every 2 virtual s
  day_int_ratio / night_int_ratio
                                - OPTIONAL [[t, ratio], ...] integration-time
                                  ratio (integration/max, 0..1) per pipeline.
                                  Omitted = the isp-m0 dump carries no
                                  integration-time fields at all, which is
                                  what the pre-2026-08-17 harness produced and
                                  what makes the exposure index degrade to
                                  bare gain - so every scenario written before
                                  the redesign keeps feeding exactly what it
                                  always fed. Supply it to exercise the range
                                  the index has BELOW the 256 gain floor, i.e.
                                  the IR-saturated scenes bare gain cannot
                                  see. The decision metric is gain * ratio.
  consumers                     - OPTIONAL [[t_on, t_off], ...]: picture
                                  consumers (Idle-Dark). The driver writes
                                  their count to the file TIMPS_SIM_WATCH
                                  names; the sim reads it as
                                  hal_image_pinned() and kicks the day/night
                                  thread when it rises, like a hub subscribe.
  switch_drives_led             - OPTIONAL bool: the switch_cmd stub lights the
                                  illuminator on "night" and darkens it on
                                  "day", like the board script. With
                                  switch_led_delay_s the LED follows that many
                                  virtual seconds later (the script's `&`).
  ir_hook_rc                    - OPTIONAL int or {"<verb>": rc}: exit code of
                                  the irprobe stub (int: every verb). The stub
                                  knows on/off/idle (= off; the hook's
                                  watchdogs are not modelled, see
                                  max_idle_gap_s) and
                                  state (prints the LED state); an unknown verb
                                  exits 2. {"idle": 2, "state": 2} is a hook
                                  from before Idle-Dark, {"idle": 3} a board
                                  whose white light is in the switched set, 1
                                  a board with nothing to switch.
  led_external                  - OPTIONAL [[t, "on"|"off"], ...]: someone else
                                  (WebUI, cron) sets the LED at t.
  restart_at                    - OPTIONAL [t, "term"|"kill"]: restart the sim
                                  at t; "kill" loses the state with the LED as
                                  it was.
  interp                        - "log" (default, geometric - gain ramps are
                                  exponential), "linear" or "step"
  noise_pct                     - stochastic +-% AGC jitter (2 sigma), seeded.
                                  The draw is indexed by the DAEMON's sample
                                  number (inotify on the served isp-m0, see
                                  IspReads), not by scenario time, so the
                                  sequence it sees is the same on an idle host
                                  and a loaded one. A time-keyed draw is not
                                  reproducible however carefully it is seeded -
                                  read noise_factor() before changing this.
  noise_seed                    - PRNG seed (default 0); vary to re-roll a run
  expect:
    mode_at                     - [[t, "day"|"night"], ...]
    expected_mode               - ground-truth timeline [[t, "day"|"night"|
                                  "any"], ...]; "any" = transition window,
                                  no wrong-mode accrual
    max_wrong_mode_s            - max CONTINUOUS wrong-mode run
    max_switches                - click budget: every dn_switch (probe fire,
                                  revert, genuine flip) is one audible board
                                  drive; this is a first-class requirement
    restart_equivalence_s       - bound T for the restart-equivalence oracle
                                  (null = skip); see check_restart_equiv()
    monotonicity                - "enforce"|"warn" (default)|"skip"; see
                                  check_monotonicity()
    expect_log / forbid_log     - regexes the sim log must / must not match
    expect_log_count            - {"<regex>": n}: the sim log matches it
                                  exactly n times
    expect_config               - {"<key>": "<value>", ...} the sim's config
                                  file must hold at the end of the run (what
                                  the daemon persisted, e.g. via /control)
    ir_state_at                 - [[t, "on"|"off"], ...] illuminator state at t
                                  (the stubs' record; starts "on")
    max_led_toggles             - max illuminator state changes in the run
    led_on_within_s             - every consumer arriving at night with the LED
                                  off sees it on within this many seconds
    max_led_on_unwatched_s      - max continuous LED-on time at night with no
                                  consumer (the linger counts; set the bound
                                  above it)
    led_on_in                   - [[t0, t1], ...] the illuminator is on at
                                  some point in each window
    max_idle_gap_s              - every "idle" hook call is followed by the
                                  next idle/on/off call or a board switch
                                  within this many seconds (the end of the run
                                  counts): the hook's idle watchdog (900 s)
                                  relights on its own after that

Exit code 0 iff every run scenario passed. Output is plain text, no ANSI.
"""
import argparse
import io
import json
import math
import os
import re
import shutil
import signal
import subprocess
import threading
import sys
import tempfile
import time

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


class ClockCheckFailed(SystemExit):
    """the startup clock handshake failed (see SimRun.check_clock)"""

# ---------------------------------------------------------------- gain plumbing

# Ceilings of the synthetic sensor, in isp-m0 log2 units (32 = one stop).
# 320 units is ten stops of analog range, comfortably more than any scene in
# the corpus needs, so a scenario only runs out of reserve when its own curve
# is written to rail - which is exactly how the real pegged cameras behave.
MAX_AGAIN, MAX_IDGAIN = 320, 64


def gain_to_units(gain):
    """linear [24.8] gain -> isp-m0 log2 units (32/stop), clamped at the
    physical floor (256 linear = units 0). The clamp IS the sensor's gain
    floor: the synthetic driver can therefore never serve a reading the
    hardware could not produce, which is what makes unsatisfiable-bar
    scenarios honest."""
    if gain <= 256.0:
        return 0
    return round(32.0 * math.log2(gain / 256.0))


def units_to_gain(units):
    return 256.0 * (2.0 ** (units / 32.0))


def interp_gain(points, t, mode):
    """piecewise interpolation over [[t, gain], ...] breakpoints."""
    if t <= points[0][0]:
        return points[0][1]
    if t >= points[-1][0]:
        return points[-1][1]
    for i in range(1, len(points)):
        t0, g0 = points[i - 1]
        t1, g1 = points[i]
        if t <= t1:
            if mode == "step" or t1 == t0:
                return g0
            f = (t - t0) / (t1 - t0)
            if mode == "linear":
                return g0 + (g1 - g0) * f
            # log (default): geometric - light ramps are exponential
            return g0 * ((g1 / g0) ** f)
    return points[-1][1]


def noise_factor(idx, pct, seed=0):
    """STOCHASTIC AGC noise, +-pct% (1 sigma ~ pct/2), seeded so a run is still
    reproducible. `idx` is the DAEMON's sample number - see IspReads and the
    determinism note below, and never a wall-clock or virtual TIME.

    This was a bounded sum of two sinusoids until 2026-08-16, and that choice
    silently disarmed the corpus against a whole class of defect. A deterministic
    periodic signal has a fixed, finite set of extremes: the running minimum of
    anything derived from it converges after one period and then stops moving.
    So any bug whose behaviour depends on an ORDER STATISTIC over a long window
    - "the lowest value seen since X" - cannot be exhibited at all, no matter how
    long the scenario runs or how high noise_pct goes. min_smooth_since_probe
    shipped with exactly that bug (35af4c9): on real hardware its running minimum
    descends without bound in the number of samples, defeating the reconfirm
    backoff completely on a static scene, and the corpus reported zero click
    regressions across all eleven scenarios while it did so.

    Two properties matter for a replacement and both are deliberate:
      - it must be genuinely stochastic (fresh draws, unbounded tails) so
        window-dependent statistics can drift the way they do in the field;
      - it must be reproducible, or a corpus failure cannot be bisected. Hence a
        seeded PRNG keyed on the sample index rather than random.random().

    INDEXED BY THE DAEMON'S READ, not by time (2026-08-28). Keying the draw on
    a 500 ms grid of the driver's virtual clock looks reproducible and is not:
    the daemon samples on ITS own wall-clock schedule, so which grid point each
    of its reads lands on is decided by host scheduling. Measured on
    03-noisy-night (25% noise, 3600 virtual s at scale 60): the daemon's tick
    cadence runs 1980 virtual ms rather than the configured 2000 (interval/scale
    is an integer division in ms_stopgate_wait) and each 5-tick trace gap
    wobbles between 9924 and 10632 virtual ms, so consecutive runs of the SAME
    binary agreed on only 10-30% of their index-aligned gain samples. That is
    not jitter around one realisation, it is a different realisation each run,
    and a scenario whose assertion rides an order statistic of it - here
    sust_min against DN_MOVED_MARGIN - then decides by coin flip. Indexing on
    the read makes "the daemon's n-th sample" the unit of the process: the
    sequence it sees is now the same sequence every run, whatever the host is
    doing. It is also the more faithful model, since an AGC redraws per readout
    rather than per wall-clock instant.

    The AR(1) term gives it the short autocorrelation real AGC hunting has (an
    ISP does not redraw its gain independently every sample), which is what makes
    the EMA smoother see something realistic rather than white noise it can
    trivially average away."""
    if not pct:
        return 1.0
    # deterministic per-(seed, sample) draws: splitmix64-style avalanche
    idx = int(idx)
    def draw(k):
        x = (idx * 0x9E3779B97F4A7C15 + k * 0xBF58476D1CE4E5B9
             + seed * 0x94D049BB133111EB) & 0xFFFFFFFFFFFFFFFF
        x ^= x >> 30; x = (x * 0xBF58476D1CE4E5B9) & 0xFFFFFFFFFFFFFFFF
        x ^= x >> 27; x = (x * 0x94D049BB133111EB) & 0xFFFFFFFFFFFFFFFF
        x ^= x >> 31
        return x / float(1 << 64)        # uniform [0,1)
    # Box-Muller -> gaussian, sigma = pct/2 so +-pct is about 2 sigma
    u1 = max(draw(1), 1e-12)
    u2 = draw(2)
    g = math.sqrt(-2.0 * math.log(u1)) * math.cos(2.0 * math.pi * u2)
    # AR(1) with the previous grid point, rho ~ 0.6: short-memory hunting
    u1p = max(draw(3), 1e-12)
    gp = math.sqrt(-2.0 * math.log(u1p)) * math.cos(2.0 * math.pi * draw(4))
    g = 0.6 * gp + 0.8 * g
    return 1.0 + (pct / 100.0) * 0.5 * g


def noise_unit(k, j, seed=0):
    """uniform [0,1) for (k, j), reproducible"""
    x = (k * 0x9E3779B97F4A7C15 + j * 0xBF58476D1CE4E5B9
         + seed * 0x94D049BB133111EB) & 0xFFFFFFFFFFFFFFFF
    x ^= x >> 30; x = (x * 0xBF58476D1CE4E5B9) & 0xFFFFFFFFFFFFFFFF
    x ^= x >> 27; x = (x * 0x94D049BB133111EB) & 0xFFFFFFFFFFFFFFFF
    x ^= x >> 31
    return x / float(1 << 64)


class IspReads:
    """Counts the daemon's opens of the served isp-m0 file.

    This is what makes a noisy scenario reproducible: the driver advances the
    noise draw once per observed read, so the daemon's n-th sample always gets
    draw n regardless of when, in host time, that sample happened. See
    noise_factor() for the measurement that forced it.

    inotify on the RUNDIR rather than on the file, because serve() publishes by
    rename: a watch on the file follows the old inode out of the directory after
    the first write and then reports nothing. A directory watch names the file
    in every event, so IN_OPEN + name == "isp-m0" is exactly the daemon's read -
    the driver's own writes go to isp-m0.tmp and are not counted.

    ctypes rather than a dependency: the harness already only runs on Linux (it
    replays a /proc scrape into a host build), and inotify has been in libc
    since 2005. Construction failure is fatal for a scenario that declares
    noise_pct - falling back to a time-keyed draw would restore exactly the
    silent flakiness this class exists to remove."""

    IN_OPEN = 0x00000020

    def __init__(self, directory, name="isp-m0"):
        import ctypes
        self._name = name.encode()
        self._libc = ctypes.CDLL("libc.so.6", use_errno=True)
        fd = self._libc.inotify_init1(os.O_NONBLOCK)
        if fd < 0:
            raise OSError(ctypes.get_errno(), "inotify_init1 failed")
        self.fd = fd
        wd = self._libc.inotify_add_watch(fd, directory.encode(), self.IN_OPEN)
        if wd < 0:
            err = ctypes.get_errno()
            os.close(fd)
            self.fd = -1
            raise OSError(err, "inotify_add_watch(%s) failed" % directory)
        self.count = 0

    def poll(self):
        """drain the queue, return the cumulative read count."""
        while True:
            try:
                buf = os.read(self.fd, 8192)
            except BlockingIOError:
                return self.count
            except OSError:
                return self.count
            if not buf:
                return self.count
            i = 0
            # struct inotify_event { int wd; u32 mask; u32 cookie; u32 len; }
            while i + 16 <= len(buf):
                ln = int.from_bytes(buf[i + 12:i + 16], sys.byteorder)
                nm = buf[i + 16:i + 16 + ln].split(b"\0", 1)[0]
                if nm == self._name:
                    self.count += 1
                i += 16 + ln

    def wait(self, timeout):
        """sleep up to timeout seconds, but wake the moment the daemon opens the file: the driver then
        publishes the next draw at once, so the time it has for it is the daemon's whole sample interval,
        not what is left of a fixed sleep (the lock-step of draw n+1 with read n+1, no wall-clock race)"""
        import select
        if self.fd >= 0:
            select.select([self.fd], [], [], timeout)
        else:
            time.sleep(timeout)

    def close(self):
        if self.fd >= 0:
            os.close(self.fd)
            self.fd = -1


class FifoServe:
    """Lock-step serving of the fake isp-m0 for noisy scenarios (#2663).

    The file is a FIFO: the daemon's open() blocks until this thread has a draw for it, and the n-th open gets
    draw n by construction, so no host load can make the daemon read a draw twice or skip one (the former
    inotify counter raced the daemon in wall-clock time).  The thread keeps the latest base state (gain without
    noise, mode, ratio) that the driver loop sets; the noise of draw n is applied here."""

    def __init__(self, path, sim, noise, nseed):
        self.path, self.sim, self.noise, self.nseed = path, sim, noise, nseed
        if os.path.lexists(path):
            os.unlink(path)
        os.mkfifo(path)
        self.count = 0
        self.state = None
        self.provider = None
        self.stop_ev = threading.Event()
        self.lock = threading.Lock()
        self.th = threading.Thread(target=self.run, daemon=True)

    def set(self, gain, mode, ratio):
        with self.lock:
            self.state = (gain, mode, ratio)

    def poll(self):
        return self.count

    def wait(self, timeout):
        time.sleep(timeout)

    def run(self):
        while not self.stop_ev.is_set():
            try:
                fd = os.open(self.path, os.O_WRONLY | os.O_NONBLOCK)
            except OSError:
                time.sleep(0.0005)       # no reader yet (ENXIO)
                continue
            if self.provider:
                _m, _ir, g, r = self.provider()
                m = _m
            else:
                with self.lock:
                    g, m, r = self.state
            g = max(g * noise_factor(self.count, self.noise, self.nseed), 256.0)
            try:
                os.write(fd, (self.sim._t20_text(g, m, r) if self.sim.t20 else self.sim._plain_text(g, m, r)).encode())
            except OSError:
                pass
            os.close(fd)
            self.count += 1

    def close(self):
        self.stop_ev.set()
        self.th.join(timeout=2)

# ---------------------------------------------------------------- sim lifecycle

class SimRun:
    """One timpsd-sim process in a private rundir with the fake isp-m0 file,
    the switch_cmd stub and the trace recorder wired up."""

    def __init__(self, binary, scale, initial_mode, config, keep=False,
                 model_illuminator=False, no_ceilings=False,
                 no_max_int=False, watch_reads=False, t41_dump=False,
                 ae_cap=None, switch_drives_led=False, switch_led_delay=0.0,
                 ir_hook_rc=None, consumers=False, t20=None, awb=False, fifo_noise=None):
        self.t20 = t20
        self.fifo = None
        self.no_ceilings = no_ceilings
        self.no_max_int = no_max_int
        self.t41_dump = t41_dump
        self.ae_cap = ae_cap
        # short prefix: daynight.switch_cmd is a 64-byte field on the target
        self.dir = tempfile.mkdtemp(prefix="dnrp-")
        self.keep = keep
        self.scale = scale
        self.initial_mode = initial_mode          # "day"|"night"
        self.isp = os.path.join(self.dir, "isp-m0")
        self.ae_info = os.path.join(self.dir, "ae-info")
        self.expr = os.path.join(self.dir, "expr")
        self.awb = os.path.join(self.dir, "awb") if awb else None
        self.switch_log = os.path.join(self.dir, "switch.log")
        self.mode_file = os.path.join(self.dir, "mode.txt")
        self.trace = os.path.join(self.dir, "trace.csv")
        self.log = os.path.join(self.dir, "sim.log")
        # every illuminator state change, from any stub: "<epoch> on|off <who>"
        self.led_log = os.path.join(self.dir, "led.log")
        self.ir_file = os.path.join(self.dir, "ir.txt")
        self.watch = os.path.join(self.dir, "watch") if consumers else None
        self._watch_n = None
        stub = os.path.join(self.dir, "switch.sh")
        with open(stub, "w") as f:
            f.write("#!/bin/sh\n"
                    "# board day/night script stub: record every physical\n"
                    "# drive (one line = one audible IR-cut click pair)\n"
                    "echo \"$(date +%s.%N) $1\" >> " + self.switch_log + "\n"
                    "echo \"$1\" > " + self.mode_file + "\n")
            if switch_drives_led:
                led = ("echo $v > %s; echo \"$(date +%%s.%%N) $v switch\" >> %s"
                       % (self.ir_file, self.led_log))
                f.write("case \"$1\" in night) v=on ;; *) v=off ;; esac\n")
                if switch_led_delay > 0:
                    f.write("( sleep %.3f; %s ) >/dev/null 2>&1 &\n"
                            % (switch_led_delay / float(scale), led))
                else:
                    f.write(led + "\n")
        os.chmod(stub, 0o755)
        # The illuminator stub. Deliberately a SEPARATE script from switch.sh:
        # on real hardware these are different mechanisms - the IR-cut is a
        # motor and audible, the illuminator is a GPIO write and silent - and
        # conflating them in the harness would hide exactly the cost difference
        # the redesign turns on. Every call is logged with its argument, so a
        # scenario can assert "n silent probes, m audible clicks" separately.
        self.ir_log = os.path.join(self.dir, "irprobe.log")
        irstub = os.path.join(self.dir, "irprobe.sh")
        rc = ir_hook_rc if isinstance(ir_hook_rc, dict) else (
            {v: ir_hook_rc for v in ("on", "off", "idle", "state")}
            if ir_hook_rc else {})
        with open(irstub, "w") as f:
            f.write("#!/bin/sh\n"
                    "echo \"$(date +%s.%N) $1\" >> " + self.ir_log + "\n"
                    "case \"$1\" in\n")
            for verb, code in sorted(rc.items()):
                if code:
                    f.write("%s) exit %d ;;\n" % (verb, int(code)))
            f.write("on | off | idle)\n"
                    "  v=$1; [ \"$v\" = idle ] && v=off\n"
                    "  echo $v > " + self.ir_file + "\n"
                    "  echo \"$(date +%s.%N) $v $1\" >> " + self.led_log + " ;;\n"
                    "state) cat " + self.ir_file + " ;;\n"
                    "*) exit 2 ;;\n"
                    "esac\n")
        os.chmod(irstub, 0o755)
        with open(self.ir_file, "w") as f:
            f.write("on\n")
        base = {
            "rtsp.enabled": 0, "http.enabled": 0, "audio.enabled": 0,
            "video0.enabled": 0, "video1.enabled": 0, "jpeg.enabled": 0,
            "record.enabled": 0, "timelapse.enabled": 0, "motion.enabled": 0,
            "daynight.enabled": 1,
            # The per-probe diagnostics (ratio verdicts, the structured probe
            # line, the exposure-vs-reference note) are LOGD: an end user has
            # no use for a line per tick. Scenario expect_log patterns match
            # several of them, so the harness turns the module on explicitly
            # rather than raising the global level and pulling in every other
            # module's debug output.
            "general.debug_modules": "daynight",
            # No boot_settle_s here: it became the fixed DN_BOOT_SETTLE_S=5 on
            # 2026-08-22 and can no longer be overridden. The line that used to
            # set 2 kept being parsed, kept being ignored, and only added a
            # config WRN to every scenario's sim.log.
            "daynight.isp_path": self.isp,
            "daynight.switch_cmd": stub,
            "daynight.trace_path": self.trace,
            "image.running_mode": 1 if initial_mode == "night" else 0,
        }
        # The illuminator command is only handed to the daemon when the
        # scenario actually models what happens when the light goes off.
        # Enabling it otherwise is not a neutral default: the driver would
        # keep serving the ordinary night curve, the ratio would come back
        # exactly 1.0, and - with AE reserve available - that reads as "the
        # room supplies the light", so every legacy scenario would switch to
        # day on its first probe. A scenario without a night_gain_noir curve
        # is not modelling a pegged camera, it is modelling nothing at all,
        # and must therefore exercise the audible path it was written for.
        # Setting it is not enough: since the compiled default became a real
        # command, an unset key inherits it, and a legacy scenario would arm
        # path T with nothing to feed it. Clear it explicitly.
        base["daynight.irprobe_cmd"] = irstub if model_illuminator else ""
        base.update(config or {})
        self.conf = os.path.join(self.dir, "run.conf")
        with open(self.conf, "w") as f:
            for k, v in base.items():
                f.write("%s = %s\n" % (k, v))
        self.binary = binary
        self.proc = None
        self.t0 = None
        # Armed before the process exists, so not one read can be missed: the
        # very first sample the daemon takes must consume draw 0 or the whole
        # sequence is off by one in a way that depends on spawn latency.
        self.reads = None
        if watch_reads and fifo_noise and not t41_dump:
            # lock-step: the file is a FIFO served draw by draw (FifoServe)
            self.fifo = self.reads = FifoServe(self.isp, self, *fifo_noise)
        elif watch_reads:
            try:
                self.reads = IspReads(self.dir)
            except (OSError, AttributeError) as e:
                raise SystemExit(
                    "this scenario declares noise_pct, which needs inotify to "
                    "index the noise on the daemon's own reads (see "
                    "noise_factor): %s. Without it the draw would be keyed on "
                    "the driver's clock and the run would silently stop being "
                    "reproducible." % e)

    def serve(self, gain, isp_mode, ratio=None):
        """write the fake isp-m0 scrape file atomically (rename: the scraper
        sees old or new, never a torn file).

        ratio=None deliberately omits the integration-time fields entirely,
        which is what this harness always did: the exposure index then equals
        total_gain and every pre-2026-08-17 scenario keeps its meaning. A
        ratio drives the other half of the metric - MAX_INT is a round 1000
        "lines" so the served ratio is exact to a part in a thousand."""
        if self.t41_dump:
            return self.serve_t41(gain, isp_mode, ratio)
        if self.t20:
            return self.serve_t20(gain, isp_mode, ratio)
        if self.fifo is not None:
            self.fifo.set(gain, isp_mode, ratio)
            return
        tmp = self.isp + ".tmp"
        with open(tmp, "w") as f:
            f.write(self._plain_text(gain, isp_mode, ratio))
        os.replace(tmp, self.isp)

    def _plain_text(self, gain, isp_mode, ratio):
        u = gain_to_units(gain)
        f = io.StringIO()
        if True:
            f.write("ISP Runing Mode : %s\n" % ("Night" if isp_mode == "night"
                                                else "Day"))
            f.write("SENSOR analog gain : %d\n" % u)
            # The ceilings. Without them the daemon cannot compute how much
            # room the AE still has, and the ratio verdict has no way to tell
            # "the room supplies the light" from "my meter is pegged and
            # cannot answer" - the two look identical (r ~= 1). A synthetic
            # camera therefore has to declare its limits like a real one -
            # unless the scenario is ABOUT a camera that does not
            # (no_ceilings, scenario 25).
            if not self.no_ceilings:
                f.write("MAX SENSOR analog gain : %d\n" % MAX_AGAIN)
                f.write("MAX ISP digital gain : %d\n" % MAX_IDGAIN)
            if ratio is not None:
                mx = 1000
                it = max(1, min(mx, int(round(ratio * mx))))
                f.write("SENSOR Integration Time : %d lines\n" % it)
                # The maximum. Both fleet T20s publish the integration time
                # and NOT its maximum (isp_info, the older SDK naming), which
                # sends the daemon to its high-water-mark fallback - the case
                # scenario 29 is about. The served ratio then still means what
                # the scenario wrote, because the highest ratio the curve ever
                # reaches sets the mark: write the curve so its own peak is
                # the intended 1.0 if the index is to be faithful.
                if not self.no_max_int:
                    f.write("SENSOR Max Integration Time : %d lines\n" % mx)
        return f.getvalue()

    def serve_awb(self, rg, bg):
        tmp = self.awb + ".tmp"
        with open(tmp, "w") as f:
            f.write("%d %d\n" % (max(1, round(rg)), max(1, round(bg))))
        os.replace(tmp, self.awb)

    def t20_units(self, gain):
        return min(gain_to_units(gain), self.t20.get("again_max", 128))

    def serve_t20(self, gain, isp_mode, ratio):
        """/proc/jz/isp/isp_info of the T20 SDK, plus the GetExpr fixture"""
        if self.fifo is not None:
            # isp-m0 is served draw by draw by the FIFO; the side files follow the draw the driver has seen
            self.fifo.set(gain, isp_mode, ratio)
            gain = max(gain * noise_factor(self.fifo.count, self.fifo.noise, self.fifo.nseed), 256.0)
        else:
            tmp = self.isp + ".tmp"
            with open(tmp, "w") as f:
                f.write(self._t20_text(gain, isp_mode, ratio))
            os.replace(tmp, self.isp)
        u = self.t20_units(gain)
        mx = self.t20.get("it_max", 2246)
        it = max(1, min(mx, int(round(ratio * mx)))) if ratio is not None else 0
        self._t20_side(u, it, mx, ratio)

    def _t20_text(self, gain, isp_mode, ratio):
        """the isp-m0 text of the T20 SDK"""
        u = self.t20_units(gain)
        mx = self.t20.get("it_max", 2246)
        it = max(1, min(mx, int(round(ratio * mx)))) if ratio is not None else 0
        f = io.StringIO()
        if True:
            f.write("****************** ISP INFO **********************\n")
            f.write("SENSOR NAME : jxf22\n")
            if ratio is not None:
                f.write("SENSOR Integration Time : %d lines\n" % it)
                if self.t20.get("isp_m0"):
                    f.write("SENSOR Max Integration Time : %d lines\n" % mx)
            f.write("ISP Runing Mode : %s\n" % ("Night" if isp_mode == "night"
                                                else "Day"))
            f.write("SENSOR analog gain : %d\n" % u)
            f.write("MAX SENSOR analog gain : %d\n"
                    % self.t20.get("again_pub", self.t20.get("again_max", 128)))
            f.write("SENSOR digital gain : 0\n")
            f.write("MAX SENSOR digital gain : 0\n")
            f.write("ISP digital gain : 0\n")
            f.write("MAX ISP digital gain : %d\n" % self.t20.get("idg_max", 32))
            f.write("ISP AE strategy: AE_SPLIT_BALANCED\n")
        return f.getvalue()

    def _t20_side(self, u, it, mx, ratio):
        if "isp_info_max" in self.t20:
            info = os.path.join(self.dir, "isp_info")
            with open(info + ".tmp", "w") as f:
                f.write("SENSOR analog gain : %d\n" % u)
                f.write("MAX SENSOR analog gain : %d\n"
                        % self.t20["isp_info_max"])
                f.write("MAX SENSOR digital gain : 0\n")
                f.write("MAX ISP digital gain : 32\n")
            os.replace(info + ".tmp", info)
        tmp = self.expr + ".tmp"
        with open(tmp, "w") as f:
            if ratio is not None:
                f.write("%d %d 17\n" % (it, mx))
        os.replace(tmp, self.expr)

    def t41_gain(self, gain):
        """the gain a T41 AE can apply: clamped at its cap"""
        return min(gain, self.ae_cap) if self.ae_cap else gain

    def serve_t41(self, gain, isp_mode, ratio):
        """the open-tx-isp T41 dump (driver/t41 isp-m0 seq_printf), plus the
        GetAeExprInfo fixture when the scenario declares a gain cap"""
        g = self.t41_gain(gain)
        again = max(1024, int(round(g * 4.0)))           # Q10
        tg = max(0, int(round(65536.0 * math.log2(g / 256.0))))
        mx = 1000
        it = max(1, min(mx, int(round(ratio * mx)))) if ratio is not None else 0
        tmp = self.isp + ".tmp"
        with open(tmp, "w") as f:
            f.write("ISP Runing Mode : %s\n" % isp_mode)
            f.write("********* Ae Expr Info *********\n")
            if ratio is not None:
                f.write("AeIntegrationTime : %d\n" % it)
            f.write("AeAGain : %d\n" % again)
            f.write("AeMinIntegrationTime : 1\n")
            if ratio is not None:
                f.write("AeMaxIntegrationTime : %d\n" % mx)
            f.write("AeMaxAGain : 63443\n")              # sensor max, uncapped
            f.write("TotalGainDb : %d\n" % tg)
        os.replace(tmp, self.isp)
        if self.ae_cap:
            tmp = self.ae_info + ".tmp"
            with open(tmp, "w") as f:
                f.write("%d 1 %d %d %d %d\n" % (it, mx if ratio is not None else 0,
                                                again, int(round(self.ae_cap * 4.0)),
                                                tg))
            os.replace(tmp, self.ae_info)

    def start(self, first_gain, first_ratio=None):
        self.serve(first_gain, self.initial_mode, first_ratio)
        if self.fifo:
            self.fifo.th.start()
        if self.watch:
            self.set_watch(0)
        self._spawn("w")
        self.t0 = time.monotonic()
        self.check_clock()

    def _spawn(self, mode):
        logf = open(self.log, mode)
        env = dict(os.environ)
        if self.ae_cap:
            env["TIMPS_SIM_AE_INFO"] = self.ae_info
        if self.t20:
            env["TIMPS_SIM_EXPR"] = self.expr
        if self.awb:
            env["TIMPS_SIM_AWB"] = self.awb
        if self.watch:
            env["TIMPS_SIM_WATCH"] = self.watch
        self.proc = subprocess.Popen([self.binary, "-c", self.conf],
                                     stdout=logf, stderr=subprocess.STDOUT,
                                     cwd=self.dir, env=env)

    def restart(self, kind):
        """stop ("term": orderly, "kill": state and LED left as they are)
        and start again on the same rundir; the log is appended to"""
        if self.proc:
            if kind == "kill":
                self.proc.kill()
                self.proc.wait()
            else:
                self.proc.send_signal(signal.SIGTERM)
                try:
                    self.proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    self.proc.kill()
                    self.proc.wait()
        self._spawn("a")

    def set_watch(self, n):
        if n == self._watch_n:
            return
        tmp = self.watch + ".tmp"
        with open(tmp, "w") as f:
            f.write("%d\n" % n)
        os.replace(tmp, self.watch)
        self._watch_n = n

    def set_led(self, state):
        with open(self.ir_file, "w") as f:
            f.write(state + "\n")
        with open(self.led_log, "a") as f:
            f.write("%.6f %s external\n" % (time.time(), state))

    def leds(self):
        """[(t_virtual, 'on'|'off')] - every illuminator state write"""
        out = []
        try:
            with open(self.led_log) as f:
                for line in f:
                    p = line.split()
                    if len(p) >= 2 and p[1] in ("on", "off"):
                        out.append((self._real_to_virtual(float(p[0])), p[1]))
        except (OSError, ValueError):
            pass
        return sorted(out)

    def check_clock(self):
        """Verify the binary actually applies the virtual clock we are driving
        it at. THIS CHECK IS LOAD-BEARING, not hygiene. A binary built without
        the -DMS_CLOCK_SCALE hook (any tree older than e06bf41, which is every
        pre-fix tree a negative test would want to build) silently ignores
        SIM_CFLAGS and runs in REAL time, while this driver keeps feeding the
        scenario `scale` times faster than the machine experiences it. The
        machine then never reaches a single one of its own deadlines - the
        heartbeat, the probe verdict, the confirmation windows (and on a
        pre-2026-08-17 tree, night_reconfirm_s and the backoff) - so the
        incident cascade the scenario exists to reproduce cannot occur, and the run
        comes back GREEN on every behavioural assertion. That false negative
        is indistinguishable by eye from "this scenario does not discriminate",
        and it has already been mistaken for exactly that once. The tell was
        visible but subtle (first switch at t=451s instead of t=8s: 7.5 real
        seconds of boot settle multiplied by a scale the binary never
        applied), so we do not rely on anyone spotting it - the sim announces
        its scale in its startup banner (see MS_CLOCK_SCALE in src/main.c) and
        a mismatch is a hard error."""
        want = "MS_CLOCK_SCALE=%d" % self.scale
        # The scale line is logged right AFTER the "starting (backend=" line,
        # so a read between the two must not count as "no scale line". Only a
        # complete line after the banner (or a quiet grace) proves its absence.
        t_end = time.monotonic() + 20.0
        banner_at = None
        while time.monotonic() < t_end:
            try:
                with open(self.log) as f:
                    text = f.read()
            except OSError:
                text = ""
            if want in text:
                return
            m = re.search(r"MS_CLOCK_SCALE=(\d+)", text)
            if m:
                raise ClockCheckFailed(
                    "sim binary %s was built with MS_CLOCK_SCALE=%s but the "
                    "scenario asks for %d - rebuild, or pass --scale %s"
                    % (self.binary, m.group(1), self.scale, m.group(1)))
            i = text.find("starting (backend=")
            if i >= 0:
                if banner_at is None:
                    banner_at = time.monotonic()
                nl = text.find("\n", i)
                later = nl >= 0 and "\n" in text[nl + 1:]
                if later or time.monotonic() - banner_at > 2.0:
                    raise ClockCheckFailed(
                        "sim binary %s runs on the REAL clock - it was built "
                        "without -DMS_CLOCK_SCALE, so SIM_CFLAGS was silently "
                        "dropped (no such hook before e06bf41). Driving it at "
                        "scale %d would replay the scenario %dx faster than the "
                        "machine experiences it: every deadline becomes "
                        "unreachable, the incident never reproduces, and the run "
                        "comes back falsely green. Rebuild with:\n"
                        "  make sim SIM_CFLAGS=\"-DMS_CLOCK_SCALE=%d\"\n"
                        "To bisect a historical fix, revert the fix's hunk in a "
                        "copy of the CURRENT tree instead of building the old "
                        "tree - that keeps the clock/trace contract the harness "
                        "depends on while isolating the behaviour under test."
                        % (self.binary, self.scale, self.scale, self.scale))
            # 1 ms: every millisecond here is one in which the daemon could
            # take a sample the driver has not caught up with yet (IspReads).
            time.sleep(0.001)
        raise ClockCheckFailed("sim binary %s produced no startup banner "
                               "within 20s" % self.binary)

    def vnow(self):
        return (time.monotonic() - self.t0) * self.scale

    def ir_on(self):
        """Is the illuminator currently lit, per the stub's own record?"""
        try:
            with open(self.ir_file) as f:
                return f.read().strip() != "off"
        except OSError:
            return True

    def ir_probes(self):
        """[(t_virtual, 'off'|'on')] - every silent illuminator drive."""
        out = []
        try:
            with open(self.ir_log) as f:
                for line in f:
                    ts, _, arg = line.strip().partition(" ")
                    out.append((self._real_to_virtual(float(ts)), arg))
        except (OSError, ValueError):
            pass
        return out

    def cur_mode(self):
        try:
            with open(self.mode_file) as f:
                m = f.read().strip()
            return m if m in ("day", "night") else self.initial_mode
        except OSError:
            return self.initial_mode

    def stop(self):
        if self.proc:
            self.proc.send_signal(signal.SIGTERM)
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
            self.proc = None

    def switches(self):
        """[(t_virtual, mode), ...] - every physical board drive."""
        out = []
        try:
            with open(self.switch_log) as f:
                for line in f:
                    parts = line.split()
                    if len(parts) == 2:
                        out.append((self._real_to_virtual(float(parts[0])),
                                    parts[1]))
        except OSError:
            pass
        return out

    def _real_to_virtual(self, epoch):
        # switch.log carries wall-clock epoch; anchor on our own spawn stamp
        if not hasattr(self, "_epoch0"):
            self._epoch0 = None
        if self._epoch0 is None:
            self._epoch0 = time.time() - (time.monotonic() - self.t0)
        return (epoch - self._epoch0) * self.scale

    def cleanup(self):
        if self.reads:
            self.reads.close()
        if self.keep:
            print("  rundir kept: %s" % self.dir)
        else:
            shutil.rmtree(self.dir, ignore_errors=True)

# ---------------------------------------------------------------- mode timeline

def mode_timeline(initial_mode, switches, end_t):
    """[(t_from, t_to, mode), ...] covering [0, end_t]. Before the first
    dn_switch the ISP renders the PERSISTED mode (that is what adoption
    encodes), so the initial segment is initial_mode."""
    segs = []
    cur, t = initial_mode, 0.0
    for st, sm in switches:
        st = max(st, t)
        if st > t:
            segs.append((t, st, cur))
        cur, t = sm, st
    if end_t > t:
        segs.append((t, end_t, cur))
    return segs


def mode_at(segs, t):
    for a, b, m in segs:
        if a <= t < b:
            return m
    return segs[-1][2] if segs else None


def expected_at(timeline, t):
    cur = timeline[0][1]
    for tt, m in timeline:
        if t >= tt:
            cur = m
        else:
            break
    return cur

# ---------------------------------------------------------------- checks

class Report:
    def __init__(self, name):
        self.name = name
        self.lines = []
        self.failed = False
        self.aborted = False    # harness precondition failed: no verdict at all
        self.checks = 0

    def check(self, ok, label, detail, warn_only=False):
        self.checks += 1
        if ok:
            self.lines.append("  PASS  %-24s %s" % (label, detail))
        elif warn_only:
            self.lines.append("  WARN  %-24s %s" % (label, detail))
        else:
            self.lines.append("  FAIL  %-24s %s" % (label, detail))
            self.failed = True

    def note(self, label, detail):
        self.lines.append("  info  %-24s %s" % (label, detail))

    def emit(self):
        if self.aborted or not self.checks:
            # a precondition failed: there is no verdict to report, and
            # printing a bare "RESULT: PASS" with zero checks under it would
            # be actively misleading. `aborted` covers the virtual-clock
            # handshake, which raises SystemExit; the zero-check test covers
            # everything else that can throw out of the run - emit() is called
            # from a finally, so a sim binary that could not even be spawned
            # used to report a green scenario with no assertions in it.
            print("scenario %s: ABORTED, no assertions ran" % self.name)
            return False
        print("scenario %s" % self.name)
        for line in self.lines:
            print(line)
        print("RESULT: %s %s" % ("FAIL" if self.failed else "PASS", self.name))
        return not self.failed


def wrong_mode_runs(segs, expected, samples):
    """max continuous wrong-mode run and total, sampled on the driver grid.
    'any' expected windows accrue nothing."""
    max_run = total = run = 0.0
    prev_t = None
    for t in samples:
        exp = expected_at(expected, t)
        m = mode_at(segs, t)
        dt = 0.0 if prev_t is None else t - prev_t
        prev_t = t
        if exp != "any" and m is not None and m != exp:
            run += dt
            total += dt
            max_run = max(max_run, run)
        else:
            run = 0.0
    return max_run, total


def check_restart_equiv(rep, day_at, segs, samples, day_thr, night_thr, T):
    """Restart-equivalence oracle (design-notes section 3): if a cold start
    on the present evidence would decide mode M unambiguously, the running
    machine must converge to M within a bounded time T.

    Rewritten 2026-08-17 to ask the question DIRECTLY. Since the redesign a
    cold start is a defined, mechanical act - boot into the day pipeline
    (persisted day: read it; persisted night: probe it) and compare the
    DAY-pipeline exposure against day_gain/night_gain - so the oracle can
    evaluate exactly that counterfactual at every instant from the
    scenario's own day-pipeline curve, which the harness has and the field
    never does. That removes the previous version's ratchet-margin fudge,
    which existed only to stop the oracle flagging inverted-regime cameras
    where the NIGHT-pipeline reading it was forced to use was misleading.
    The day-pipeline curve is not misleading, so no fudge is needed:

      cold-start verdict at t = day  if day_curve(t) < day_thr
                                night if day_curve(t) > night_thr
                                (in between: not unambiguous, accrues nothing)

    day_at: callable t -> the day-pipeline exposure at t."""
    run_start = None
    worst = (0.0, None)
    for t in samples:
        g = day_at(t)
        verdict = ("day" if g < day_thr else
                   "night" if g > night_thr else None)
        if verdict and verdict != mode_at(segs, t):
            if run_start is None:
                run_start = t
            if t - run_start > worst[0]:
                worst = (t - run_start, run_start)
        else:
            run_start = None
    ok = worst[0] <= T
    rep.check(ok, "restart-equivalence",
              "longest decisive divergence %.0fs (bound %.0fs)%s"
              % (worst[0], T,
                 "" if worst[1] is None else ", from t=%.0fs" % worst[1]))


def check_monotonicity(rep, trace_path, policy):
    """Probe-time monotonicity (design-notes section 5): within one
    continuous night dwell, strictly brighter evidence must never be granted
    a LATER correction.

    Since the redesign there is exactly ONE schedule to observe - the
    heartbeat deadline - instead of the previous verify/backoff/ratchet
    tangle, so this reads (smoothed exposure, seconds until the next
    heartbeat) at every fresh re-arm and asserts the pairs are ordered. The
    old pure-function property test that used to be the authority here
    (tests/dn-probe-props.c over dn_next_probe) is gone with the function it
    tested: the schedule is now three predicates over four scalars, and the
    thing actually worth asserting is the end-to-end behaviour this observes.
    It is therefore promoted from a sanity observer to the check, though the
    default stays "warn" because a trajectory can only visit the evidence its
    own decisions lead it to."""
    if policy == "skip":
        rep.note("monotonicity", "skipped by scenario")
        return
    try:
        rows = []
        with open(trace_path) as f:
            next(f)
            for line in f:
                p = line.strip().split(",")
                if len(p) >= 10:          # see load_trace(): columns append
                    rows.append(p)
    except (OSError, StopIteration):
        rep.note("monotonicity", "no trace (binary without recorder?) - skipped")
        return
    events = []     # (dwell_id, evidence, granted delay s)
    dwell = 0
    prev_cur, prev_in = None, None
    for p in rows:
        cur, smooth, hb_in = int(p[1]), float(p[5]), int(p[9])
        if cur != prev_cur:
            dwell += 1
            prev_in = None
        prev_cur = cur
        if cur == 1 and hb_in >= 0 and smooth > 0:
            if prev_in is None or hb_in > prev_in + 2:   # fresh (re-)arm
                events.append((dwell, smooth, hb_in))
            prev_in = hb_in
        else:
            prev_in = None
    viol = []
    for i in range(len(events)):
        for j in range(i + 1, len(events)):
            if events[i][0] != events[j][0]:
                continue
            _, e1, d1 = events[i]
            _, e2, d2 = events[j]
            if e2 < 0.98 * e1 and d2 > d1 * 1.05 + 10:
                viol.append("evidence %.0f->%.0f but delay %ds->%ds"
                            % (e1, e2, d1, d2))
    rep.check(not viol, "probe-monotonicity",
              "%d re-arm events, %d violations%s"
              % (len(events), len(viol),
                 (": " + viol[0]) if viol else ""),
              warn_only=(policy != "enforce"))

def check_idle_gap(rep, exp, hooks, switches, dur):
    if "max_idle_gap_s" not in exp:
        return
    ends = sorted([t for t, v in hooks if v in ("idle", "on", "off")] +
                  [t for t, _ in switches])
    idles = [t for t, v in hooks if v == "idle" and t < dur]
    worst = 0.0
    for t in idles:
        nxt = next((e for e in ends if e > t), dur)
        worst = max(worst, min(nxt, dur) - t)
    rep.check(bool(idles) and worst <= exp["max_idle_gap_s"], "idle-gap",
              "%d idle calls, longest unrenewed %.0fs (bound %.0fs)"
              % (len(idles), worst, exp["max_idle_gap_s"]))

def check_led(rep, exp, leds, segs, dur, consumers, watchers_at, samples):
    """Idle-Dark assertions on the illuminator timeline (see expect:)."""
    keys = ("ir_state_at", "max_led_toggles", "led_on_within_s",
            "max_led_on_unwatched_s", "led_on_in")
    if not any(k in exp for k in keys):
        return
    changes, cur = [], "on"
    for t, st in leds:
        if t >= dur:        # the stop's hand-back
            break
        if st != cur:
            changes.append((t, st))
            cur = st

    def led_at(t):
        st = "on"
        for tt, s in changes:
            if tt <= t:
                st = s
            else:
                break
        return st
    rep.note("led", "%d changes: %s" % (len(changes), ", ".join(
        "%.0f %s" % c for c in changes[:12]) + (" ..." if len(changes) > 12 else "")))
    for t, want in exp.get("ir_state_at", []):
        got = led_at(t)
        rep.check(got == want, "led@%ds" % t, "want %s, got %s" % (want, got))
    for t0, t1 in exp.get("led_on_in", []):
        lit = led_at(t0) == "on" or any(
            t0 <= tt <= t1 and s == "on" for tt, s in changes)
        rep.check(lit, "led-on@%d-%ds" % (t0, t1), "never on" if not lit else "on")
    if "max_led_toggles" in exp:
        rep.check(len(changes) <= exp["max_led_toggles"], "led-toggles",
                  "%d changes (budget %d)" % (len(changes), exp["max_led_toggles"]))
    if "led_on_within_s" in exp:
        worst, n = 0.0, 0
        for a, b in consumers:
            # an arrival answered with day keeps the LED off by design
            if (a >= dur or mode_at(segs, a) != "night" or led_at(a) == "on"
                    or mode_at(segs, a + exp["led_on_within_s"]) != "night"):
                continue
            n += 1
            on = next((tt for tt, s in changes if tt >= a and s == "on"), None)
            lat = (on - a) if on is not None else dur - a
            worst = max(worst, lat)
        rep.check(worst <= exp["led_on_within_s"], "led-on-latency",
                  "%d dark arrivals, worst %.1fs (bound %.1fs)"
                  % (n, worst, exp["led_on_within_s"]))
    if "max_led_on_unwatched_s" in exp:
        run = mx = 0.0
        prev = None
        for t in samples:
            dt = 0.0 if prev is None else t - prev
            prev = t
            if (mode_at(segs, t) == "night" and led_at(t) == "on"
                    and not watchers_at(t)):
                run += dt
                mx = max(mx, run)
            else:
                run = 0.0
        rep.check(mx <= exp["max_led_on_unwatched_s"], "led-on-unwatched",
                  "longest %.0fs (bound %.0fs)" % (mx, exp["max_led_on_unwatched_s"]))

# ---------------------------------------------------------------- regression

def run_regression(scn, binary, keep=False, scale_override=None):
    rep = Report(scn["name"])
    scale = scale_override or scn.get("scale", 30)
    dur = scn["duration_s"]
    interp = scn.get("interp", "log")
    noise = scn.get("noise_pct", 0)
    nseed = scn.get("noise_seed", 0)
    exp = scn.get("expect", {})
    consumers = scn.get("consumers")
    sim = SimRun(binary, scale, scn["initial_mode"], scn.get("config"),
                 keep=keep,
                 model_illuminator=bool(scn.get("night_gain_noir")),
                 no_ceilings=bool(scn.get("no_ceilings")),
                 no_max_int=bool(scn.get("no_max_int")),
                 watch_reads=bool(noise), fifo_noise=(noise, nseed) if noise else None,
                 t41_dump=bool(scn.get("t41_dump")),
                 ae_cap=scn.get("ae_cap_gain"),
                 switch_drives_led=bool(scn.get("switch_drives_led")),
                 switch_led_delay=float(scn.get("switch_led_delay_s", 0)),
                 ir_hook_rc=scn.get("ir_hook_rc"),
                 consumers=consumers is not None,
                 t20=scn.get("t20_dump"),
                 awb=bool(scn.get("awb_lit")))

    def watchers_at(t):
        return sum(1 for a, b in (consumers or []) if a <= t < b)

    ext_led = list(scn.get("led_external", []))
    restart = scn.get("restart_at")
    def ratio_at(mode, t):
        c = scn.get("night_int_ratio" if mode == "night" else "day_int_ratio")
        return None if not c else max(0.0, min(1.0, interp_gain(c, t, "linear")))

    def awb_at(t, mode, ir):
        rg, bg = scn["awb_lit"][0][1:]
        for p in scn["awb_lit"]:
            if t >= p[0]:
                rg, bg = p[1:]
        pct = scn.get("awb_noise_pct", 0)
        if pct:
            k = int(t // 2)
            rg *= 1.0 + pct / 100.0 * (2.0 * noise_unit(k, 1) - 1.0)
            bg *= 1.0 + pct / 100.0 * (2.0 * noise_unit(k, 2) - 1.0)
        if mode != "night":
            return rg * 1.3, bg * 0.7
        if not ir:
            return rg * 0.8, bg * 1.25
        return rg, bg

    sticky = scn.get("isp_sticky")           # {"stuck": "day"|"night"}
    day_lag = float(scn.get("day_lag_s", 0))
    last_night_g = None
    override = scn.get("isp_override")       # [[t, "day"|"night"|null], ...]
    manual = scn.get("isp_manual")           # [[t, "day"|"night"], ...]

    def override_at(t):
        v = None
        for tt, mm in (override or []):
            if t >= tt:
                v = mm
        return v

    def isp_mode_now():
        """The mode the ISP actually renders. Without isp_sticky that is
        simply the last switch_cmd drive. With it, switches AWAY from the
        stuck mode are dropped until one switch TO the stuck mode has been
        seen - only a transition acts on a stuck ISP.

        `from` (default 0) is when the ISP GETS stuck; drives before it are
        followed normally. It became necessary on 2026-08-22, when boot
        started performing a real transition of its own: a model that is
        stuck from t=0 has its release edge consumed by the boot sequence,
        so the runtime defect the scenario exists to reproduce can never
        happen. The field incident was an ISP that got stuck at a runtime
        transition, and `from` is how a scenario says so."""
        ov = override_at(sim.vnow())
        if ov:
            return ov                        # forced from outside
        now = sim.vnow()
        hand = [x for x in (manual or []) if x[0] <= now]
        if hand and not any(st > hand[-1][0] for st, _ in sim.switches()):
            return hand[-1][1]
        if not sticky:
            return sim.cur_mode()
        stuck = sticky["stuck"]
        frm = sticky.get("from", 0)
        mode, released = sim.initial_mode, False
        for st, mm in sim.switches():
            if st < frm:
                mode = mm                    # not stuck yet: the ISP follows
            elif released:
                mode = mm
            elif mm == stuck:
                released, mode = True, stuck
            else:
                mode = stuck                 # dropped: the ISP holds
        return mode

    fs_lock = threading.Lock()

    def frame_state(t):
        """(isp mode, illuminator, base gain without noise, ratio) of scenario time t: the curve side of one
        served frame; the FIFO thread asks it at the moment the daemon opens the file"""
        nonlocal last_night_g
        with fs_lock:
            m = isp_mode_now()
            # THREE optical states, not two. The illuminator is independent of
            # the IR-cut filter, so a camera in night mode with the IR switched
            # off is a third thing entirely - and it is the state the whole
            # ratio decision reads. Serving the ordinary night curve there
            # would make every probe return r == 1 and quietly render the
            # redesign untestable.
            ir = sim.ir_on()
            if m == "night" and not ir and scn.get("night_gain_noir"):
                curve = scn["night_gain_noir"]
            elif m == "night":
                curve = scn["night_gain"]
            else:
                curve = scn["day_gain"]
            gb = interp_gain(curve, t, interp)       # without the noise draw
            r = ratio_at(m, t)
            if m == "night":
                last_night_g = (gb, r)
            elif day_lag and last_night_g is not None:
                sw = sim.switches()
                if sw and sw[-1][1] == "day" and t - sw[-1][0] < day_lag:
                    gb, r = last_night_g
            return m, ir, gb, r

    fed = []
    try:
        m0 = scn["initial_mode"]
        g0 = interp_gain(scn["night_gain" if m0 == "night" else "day_gain"],
                         0, interp)
        # draw 0 is served before the process exists, so the daemon's first
        # sample consumes it even if that sample beats the driver's first loop
        # iteration - otherwise the whole sequence is offset by however many
        # reads happened during the spawn.
        if sim.fifo:
            sim.fifo.provider = lambda: frame_state(sim.vnow() if sim.t0 else 0.0)
        sim.start(g0 if sim.fifo else g0 * noise_factor(0, noise, nseed), ratio_at(m0, 0))
        step = max(0.25 / scale, 0.002)      # 250 virtual ms per driver step
        prev_nidx, skipped = 0, 0
        while True:
            t = sim.vnow()
            if t >= dur:
                break
            if consumers is not None:
                sim.set_watch(watchers_at(t))
            while ext_led and t >= ext_led[0][0]:
                sim.set_led(ext_led.pop(0)[1])
            if restart and t >= restart[0]:
                sim.restart(restart[1] if len(restart) > 1 else "term")
                restart = None
            # The CURVE is a function of scenario time; the NOISE is a function
            # of how many samples the daemon has already taken. Both have to be
            # so, and for different reasons: a scenario writes its dawn against
            # the clock, while a draw keyed on the clock is re-rolled by every
            # scheduling wobble (noise_factor). With a FIFO the daemon's n-th read
            # gets draw n and the curve of that very moment (FifoServe).
            m, ir, gb, r = frame_state(t)
            nidx = sim.reads.poll() if sim.reads else 0
            if nidx > prev_nidx + 1 and not sim.fifo:
                skipped += nidx - prev_nidx - 1
            prev_nidx = nidx
            g = max(gb * noise_factor(nidx, noise, nseed), 256.0)    # sensor floor, see gain_to_units
            gbs = gb
            sim.serve(gbs if sim.fifo else g, m, r)
            if sim.awb:
                sim.serve_awb(*awb_at(t, m, ir))
            # what the machine will actually decide on: the exposure index
            served = (sim.t41_gain(g) if sim.t41_dump
                      else units_to_gain(sim.t20_units(g)) if sim.t20
                      else units_to_gain(gain_to_units(g)))
            fed.append((t, served * (r if r is not None else 1.0), m))
            if sim.reads:
                sim.reads.wait(step)
            else:
                time.sleep(step)
        sim.stop()

        switches = sim.switches()
        irdrives = [p for p in sim.ir_probes() if p[1] == "off"]
        if sticky or override or manual:
            # judge what the ISP RENDERED (the fed history), not what was
            # commanded - a stuck ISP is precisely where the two differ
            segs, start, curm = [], 0.0, scn["initial_mode"]
            for t, _, mm in fed:
                if mm != curm:
                    segs.append((start, t, curm))
                    start, curm = t, mm
            segs.append((start, dur, curm))
        else:
            segs = mode_timeline(scn["initial_mode"], switches, dur)
        rep.note("run", "%.0f virtual s at scale %d, %d board switches, "
                 "%d silent IR probes" % (dur, scale, len(switches), len(irdrives)))
        for st, sm in switches:
            rep.note("switch", "t=%.0fs -> %s" % (st, sm))
        if noise:
            # The reproducibility precondition, asserted rather than assumed.
            # One noise draw per daemon read only holds while the driver gets
            # to serve between two consecutive reads; if the host starved it
            # for a whole daemon tick the machine saw a DIFFERENT realisation
            # of the "seeded" trace, and every assertion below is then about a
            # run nobody can reproduce. Silent flakiness is the one failure
            # mode this corpus cannot afford, so say so out loud.
            rep.check(skipped == 0, "noise-sync",
                      "%d of %d daemon reads served the wrong draw "
                      "(driver starved)" % (skipped, prev_nidx))

        for t, want in exp.get("mode_at", []):
            got = mode_at(segs, t)
            rep.check(got == want, "mode@%ds" % t,
                      "want %s, got %s" % (want, got))
        if "max_ir_probes" in exp:
            # Separate budget from max_switches on purpose: a silent probe
            # costs a few seconds of dimmer image, an audible switch costs a
            # motor movement. Conflating them would hide the entire point of
            # the redesign, which is trading many of the latter for a few of
            # the former.
            rep.check(len(irdrives) <= exp["max_ir_probes"], "ir-probe-budget",
                      "%d silent probes (budget %d)"
                      % (len(irdrives), exp["max_ir_probes"]))
        if "max_switches" in exp:
            rep.check(len(switches) <= exp["max_switches"], "click-budget",
                      "%d switches (budget %d)"
                      % (len(switches), exp["max_switches"]))
        if "expected_mode" in exp and "max_wrong_mode_s" in exp:
            samples = [f[0] for f in fed]
            mx, tot = wrong_mode_runs(segs, exp["expected_mode"], samples)
            rep.check(mx <= exp["max_wrong_mode_s"], "wrong-mode",
                      "longest run %.0fs, total %.0fs (bound %.0fs)"
                      % (mx, tot, exp["max_wrong_mode_s"]))
        T = exp.get("restart_equivalence_s")
        if T:
            cfg = scn.get("config", {})
            day_thr = float(cfg.get("daynight.day_gain",
                            cfg.get("daynight.total_gain_day_threshold", 768)))
            night_thr = float(cfg.get("daynight.night_gain",
                              cfg.get("daynight.total_gain_night_threshold",
                                      4096)))

            def day_at(t):
                g = interp_gain(scn["day_gain"], t, interp)
                r = ratio_at("day", t)
                return g * (r if r is not None else 1.0)

            check_restart_equiv(rep, day_at, segs, [f[0] for f in fed],
                                day_thr, night_thr, T)
        check_monotonicity(rep, sim.trace,
                           exp.get("monotonicity", "warn"))
        logtext = ""
        try:
            with open(sim.log) as f:
                logtext = f.read()
        except OSError:
            pass
        check_led(rep, exp, sim.leds(), segs, dur, consumers or [],
                  watchers_at, [f[0] for f in fed])
        check_idle_gap(rep, exp, sim.ir_probes(), switches, dur)
        for rx in exp.get("expect_log", []):
            rep.check(re.search(rx, logtext) is not None, "expect-log",
                      repr(rx))
        for rx in exp.get("forbid_log", []):
            rep.check(re.search(rx, logtext) is None, "forbid-log",
                      repr(rx))
        for rx, n in exp.get("expect_log_count", {}).items():
            got = len(re.findall(rx, logtext))
            rep.check(got == n, "log-count", "%r: %d, want %d" % (rx, got, n))
        if exp.get("expect_config"):
            conf = {}
            try:
                with open(sim.conf) as f:
                    for line in f:
                        k, sep, v = line.partition("=")
                        if sep and not k.strip().startswith("#"):
                            conf[k.strip()] = v.strip()
            except OSError:
                pass
            for k, want in exp["expect_config"].items():
                got = conf.get(k)
                rep.check(got == str(want), "config",
                          "%s: want %s, got %s" % (k, want, got))
    except SystemExit:
        rep.aborted = True
        raise
    finally:
        sim.stop()
        ok = rep.emit()
        sim.cleanup()
    return ok

# ---------------------------------------------------------------- incident

def load_trace(path):
    """recorded daynight.trace_path CSV -> [(t_s from first row, cur, tg)]"""
    rows = []
    with open(path) as f:
        header = f.readline()
        if not header.startswith("t_mono_ms"):
            raise SystemExit("not a daynight trace: %s" % path)
        for line in f:
            p = line.strip().split(",")
            # ">=", not "==": the recorder APPENDS columns as the automaton
            # grows a diagnostic (trend_fast/trend_slow, 2026-08-18). An
            # exact-width test silently turns every newer trace into "empty
            # trace" - or, in check_monotonicity, into a vacuous pass.
            if len(p) >= 10:
                rows.append((int(p[0]), int(p[1]), float(p[2])))
    if not rows:
        raise SystemExit("empty trace: %s" % path)
    t0 = rows[0][0]
    return [((t - t0) / 1000.0, cur, tg) for t, cur, tg in rows]


def run_incident(path, binary, config, scale, grace, keep=False,
                 initial_mode=None):
    """Mode (b): feed the recorded single-pipeline gain and stop at the first
    sustained decision divergence. The recorded gain past that point belongs
    to a pipeline the machine under test may not be in - continuing would be
    replaying invented data, so we do not."""
    rep = Report("incident:%s" % os.path.basename(path))
    rows = load_trace(path)
    if initial_mode is None:
        first = next((c for _, c, _ in rows if c in (0, 1)), None)
        if first is None:
            raise SystemExit("trace has no decided mode; pass --initial-mode")
        initial_mode = "night" if first == 1 else "day"
    dur = rows[-1][0]
    sim = SimRun(binary, scale, initial_mode, config, keep=keep)
    diverged = None
    try:
        sim.start(rows[0][2])
        step = max(0.25 / scale, 0.002)
        i = 0
        mismatch_since = None
        while True:
            t = sim.vnow()
            if t >= dur:
                break
            while i + 1 < len(rows) and rows[i + 1][0] <= t:
                i += 1
            rec_t, rec_cur, rec_tg = rows[i]
            m = sim.cur_mode()
            sim.serve(max(rec_tg, 256.0) if rec_tg > 0 else 256.0, m)
            rec_mode = ("night" if rec_cur == 1 else
                        "day" if rec_cur == 0 else None)
            if rec_mode and m != rec_mode:
                if mismatch_since is None:
                    mismatch_since = t
                elif t - mismatch_since > grace:
                    diverged = (mismatch_since, rec_mode, m)
                    break
            else:
                mismatch_since = None
            time.sleep(step)
        sim.stop()
        if diverged:
            t, rec_m, got_m = diverged
            print("scenario %s" % rep.name)
            print("  DIVERGED at t=%.0fs (virtual): recorded=%s, "
                  "machine-under-test=%s" % (t, rec_m, got_m))
            print("  replay stopped there - the recorded gain past this "
                  "point belongs to the recorded machine's pipeline choice, "
                  "not this build's.")
            print("RESULT: DIVERGED %s" % rep.name)
        else:
            print("scenario %s" % rep.name)
            print("  replay complete: %d samples, %.0f virtual s, no "
                  "sustained divergence (grace %.0fs)"
                  % (len(rows), dur, grace))
            print("RESULT: PASS %s" % rep.name)
    finally:
        sim.stop()
        sim.cleanup()
    return diverged is None

# ---------------------------------------------------------------- main

def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("scenario", nargs="?", help="scenario JSON file")
    ap.add_argument("--all", metavar="DIR",
                    help="run every *.json scenario in DIR")
    ap.add_argument("--incident", metavar="TRACE",
                    help="incident replay of a recorded trace CSV")
    ap.add_argument("--bin", default=os.path.join(REPO, "timpsd-sim"),
                    help="sim binary (default: repo timpsd-sim)")
    ap.add_argument("--scale", type=int, default=None,
                    help="MS_CLOCK_SCALE the binary was built with "
                         "(overrides the scenario's value)")
    ap.add_argument("--config", action="append", default=[], metavar="K=V",
                    help="config override (incident mode: thresholds etc "
                         "must match the recording camera)")
    ap.add_argument("--grace", type=float, default=30.0,
                    help="incident mode: virtual seconds of mode mismatch "
                         "tolerated (hysteresis/dwell lag, probe-timing "
                         "wobble) before declaring divergence")
    ap.add_argument("--initial-mode", choices=["day", "night"], default=None)
    ap.add_argument("--keep", action="store_true", help="keep rundirs")
    args = ap.parse_args()

    if not os.path.isfile(args.bin) or not os.access(args.bin, os.X_OK):
        raise SystemExit("sim binary not found/executable: %s "
                         "(build: make sim SIM_CFLAGS=-DMS_CLOCK_SCALE=N)"
                         % args.bin)
    cfg = {}
    for kv in args.config:
        k, _, v = kv.partition("=")
        cfg[k] = v

    if args.incident:
        ok = run_incident(args.incident, args.bin, cfg, args.scale or 30,
                          args.grace, keep=args.keep,
                          initial_mode=args.initial_mode)
        sys.exit(0 if ok else 1)

    files = []
    if args.all:
        files = sorted(os.path.join(args.all, f)
                       for f in os.listdir(args.all) if f.endswith(".json"))
    elif args.scenario:
        files = [args.scenario]
    else:
        ap.error("give a scenario file, --all DIR or --incident TRACE")

    passed = failed = 0
    for path in files:
        with open(path) as f:
            scn = json.load(f)
        scn["config"] = {**scn.get("config", {}), **cfg}
        ok = False
        for attempt in (1, 2):
            try:
                ok = run_regression(scn, args.bin, keep=args.keep,
                                    scale_override=args.scale)
                break
            except ClockCheckFailed as e:
                print("  clock check: %s" % e)
                if attempt == 1:
                    print("  retrying %s once" % scn["name"])
            except SystemExit as e:
                print("  aborted: %s" % e)
                break
        passed += ok
        failed += not ok
        print()
    print("corpus: %d passed, %d failed" % (passed, failed))
    sys.exit(0 if failed == 0 else 1)


if __name__ == "__main__":
    main()
