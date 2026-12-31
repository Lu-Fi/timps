/* daynight.c - native automatic day/night detection. The decision is
 * described in daynight.h and dev_notes/dn-redesign.md: the day pipeline
 * reports ambient light honestly and the night pipeline does not, so
 * day->night is a plain measurement and night->day is a look without the
 * illuminator (silent) confirmed by the day pipeline (one click).
 *
 * Compiled only with -DUSE_DAYNIGHT; uses nothing but libc + pthread. */
#include "daynight.h"
#include "config.h"
#include "hal/hal.h"   /* hal_isp_total_gain()/hal_isp_exposure(): ISP via IMP */
#include <stdio.h>     /* snprintf() - needed by the !USE_DAYNIGHT stub too */

#ifdef USE_DAYNIGHT
#include "hub.h"       /* consumers and the snapshot hold for Idle-Dark */
#include "events.h"    /* wake /events SSE subscribers on real changes */
#include "log.h"
#include "util.h"      /* ms_now_us(): monotonic clock for every deadline */
#include <string.h>
#include <strings.h>
#include <stdlib.h>    /* strtol(): the ISP /proc field parser */
#include <ctype.h>     /* isspace(): ditto */
#include <unistd.h>    /* F-01: vfork/execlp/dup2 instead of system() */
#include <sys/wait.h>
#include <signal.h>    /* SIGKILL: a board hook that wedges is not waited on forever */
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#include <pthread.h>
#include <stdint.h>
#include <time.h>
#include <math.h>

#define MOD "DAYNIGHT"

/* the vendor T21 blob corrupts the kernel heap on an isp-m0 read */
#if defined(PLATFORM_T21) && !defined(USE_OPENIMP)
#define DN_NO_SCRAPE 1
#endif

enum { DN_DAY = 0, DN_NIGHT = 1, DN_UNKNOWN = -1 };

/* Idle-Dark timing and what the illuminator hook answers to "idle" */
#define DN_IR_WAKE_SETTLE_MS   3500   /* AE after "IR on": the snapshot hold */
#define DN_IR_WAKE_HOOK_MS     1000   /* budget for the "on" hook before ready_at is known */
#define DN_IR_IDLE_REASSERT_S   600   /* inside the hook's own 15 min failsafe */
enum { DNI_HOOK_OK = 0, DNI_HOOK_NONE, DNI_HOOK_OLD, DNI_HOOK_WHITE };

/* the lower of two published analog gain caps is the one the AE stops at */
static int dn_mag_min(int mag, int other)
{
    return (mag > 0 && other > 0 && other < mag) ? other : mag;
}

/* ---- tuning that is deliberately NOT config ---------------------------- *
 * Everything a camera actually needs to differ on is a config key. What is
 * left here is the filter shape, which is a property of how ISP AE loops
 * behave rather than of any particular installation. */
#ifndef DN_ALPHA
#define DN_ALPHA 0.30f           /* per-tick EMA step of the exposure smoother */
#endif
#ifndef DN_STABLE_N
#define DN_STABLE_N 4            /* consecutive on-EMA samples = AE settled */
#define DN_IR_MAX_FAILS 2        /* failed illuminator calls before retiring it */
#endif
#ifndef DN_STABLE_PCT
#define DN_STABLE_PCT 0.10f      /* ... within this fraction of the EMA */
#endif
#ifndef DN_STABLE_MAX_MS
#define DN_STABLE_MAX_MS 120000  /* give up waiting for a sensor that never settles */
#endif
/* boot check: a noisy dark AE may never hold DN_STABLE_PCT, and the boot
 * guess (day) shows black meanwhile; far above day_gain it cannot be day */
#define DN_BOOT_WAIT_MS 30000
#define DN_BOOT_DARK    4.0f
/* believe a switch once the ISP shows it, after the board hook chain */
/* the board hook chain (switch_cmd -> color -> POST /control) is fire-and-
 * forget: check once that it set running_mode. Re-driving it fixed nothing
 * (cam-10, T23 2026-08); the ISP readback verify below does (2026-12-05) */
#define DN_REASSERT_MS    8000
#define DN_REASSERT_COUNT 1
#define DN_CYCLE_HOLD_MS  5000   /* the other mode of a readback cycle, held */
#define DN_DESYNC_MS      10000  /* a standing ISP desync this long is re-switched */
#define DN_DESYNC_OK_MS   60000  /* ... and the wait back to that once the ISP agreed this long */
#ifndef DN_VERIFY_MS
#define DN_VERIFY_MS 18000
#endif
/* lower clamp on the integration-time ratio, so a bogus 0 from the scrape
 * cannot collapse the metric to zero. */
#define DN_RATIO_MIN (1.0f / 4096.0f)
/* wall clock is only trusted from 2020 on - a camera without NTP boots into
 * 1970 and must not act on a "calendar" derived from it. */
#define DN_CLOCK_SANE 1577836800L


/* how often dn_read() re-probes the CONFIGURED isp_path while a fallback path
 * is the one actually working (~5 min at the 2 s default interval) */
#define DN_ISP_REPROBE_TICKS 150

/* ---- trace recorder ---------------------------------------------------- */
#ifndef DN_TRACE_EVERY
#define DN_TRACE_EVERY 5         /* one line per N samples (10 s at 2 s) */
#endif
#ifndef DN_TRACE_MAX_BYTES
#define DN_TRACE_MAX_BYTES (256<<10) /* rotate once past 256 KB - tmpfs RAM, see config.h */
#endif

static pthread_t   g_thr;
static ms_stopgate g_gate;
static int         g_started;
static int         g_tick_s;      /* monotonic s of the last tick */

/* latest measurement, shared with control.c via daynight_get_status() */
static pthread_mutex_t g_st_mu = PTHREAD_MUTEX_INITIALIZER;
static float g_st_brightness = -1.0f;
static float g_st_gain       = -1.0f;
static float g_st_exposure   = -1.0f;
static float g_st_luma       = -1.0f;
static int   g_st_mode       = DN_UNKNOWN;
static float g_st_ref        = -1.0f;
static float g_st_bar        = -1.0f;
static int   g_st_desync     = -1;   /* -1 unknown, 0 in sync, 1 standing */
enum { DNC_OFF = 0, DNC_ON, DNC_NA };
static int   g_st_color      = DNC_OFF;
static float g_st_color_dev  = -1.0f;

static void dn_status_update(float brightness, float gain, float exposure,
                             float luma, int mode, float ref, float bar,
                             int desync)
{
    /* last values that woke /events (only touched by the sampling thread) */
    static float nfy_b = -1000.0f, nfy_g = -1000.0f;
    static int   nfy_m = -1000, nfy_d = -1000;

    pthread_mutex_lock(&g_st_mu);
    g_st_brightness = brightness;
    g_st_gain       = gain;
    g_st_exposure   = exposure;
    g_st_luma       = luma;
    g_st_mode       = mode;
    g_st_ref        = ref;
    g_st_bar        = bar;
    g_st_desync     = desync;
    pthread_mutex_unlock(&g_st_mu);

    /* wake /events subscribers only on a REAL change - the readings jitter
     * every sample, so require a mode flip, a standing-desync edge, >= 1%
     * brightness or a >= 5% gain move (same thresholds as the /events
     * consumer dedup) */
    float db = brightness - nfy_b; if (db < 0) db = -db;
    float dg = gain - nfy_g;       if (dg < 0) dg = -dg;
    if (mode != nfy_m || desync != nfy_d || db >= 1.0f ||
        dg >= (nfy_g > 0.0f ? nfy_g * 0.05f : 8.0f)) {
        nfy_b = brightness; nfy_g = gain; nfy_m = mode; nfy_d = desync;
        events_notify();
    }
}

/* ------------------------------------------------------------------ *
 * Reading the ISP                                                     */

/* high-water mark of the observed integration time, for SDKs that do not
 * publish its maximum - see dn_read(). Touched only by the detection thread. */
static int g_int_hwm;
/* last integration-time ratio, held over a few unreadable ticks - see dn_read() */
#define DN_RATIO_HOLD_TICKS 5
static float g_ratio_last = -1.0f;
static int   g_ratio_miss;

typedef struct {
    float d;       /* THE exposure index (higher = darker); <0 = unknown */
    float gain;    /* total_gain, IMP [24.8] linear (256 = 1x); <0 = unknown */
    float ratio;   /* integration_time / max; <0 = the fields were unreadable */
    float bright;  /* 0..100 %, status readout only; <0 = unknown */
    /* How much room the AE still has, in log2 units (32 = one stop): the
     * unused gain below each ceiling, plus a stop's worth if the integration
     * time is not railed either - the latter only where the SDK publishes a
     * real maximum to be railed against (see dn_read). <0 = the maxima were
     * not readable.
     *
     * This is what makes a ratio reading trustworthy. An AE with nothing left
     * cannot respond to the illuminator going off, so it returns r ~= 1 -
     * indistinguishable from daylight. Measured on a pitch-dark outbuilding:
     * r = 1.14, below ir_ratio_day, and only the reserve (1 unit, i.e. none)
     * separates that from a genuinely lit room. */
    int   headroom;
    int   isp;     /* mode the ISP itself reports: DN_DAY/DN_NIGHT/DN_UNKNOWN */
    int   ag, mag, dg, idg;   /* the scrape's gain fields, log2 units; -1 = absent */

    /* ---- SHADOW READ, decides nothing (yet) ----------------------------
     * The same integration time and maximum the /proc scrape above supplies,
     * taken instead from IMP_ISP_Tuning_GetExpr via hal_isp_exposure(). This
     * exists to answer one question with real fleet data before anything is
     * switched over: does the SDK accessor agree with the scrape on the T31s,
     * and does it give the two T20 cellar cameras the REAL maximum that
     * g_int_hwm currently has to guess?
     *
     * Deliberately NOT fed into ->ratio or ->d. The scrape is what every
     * decision path, every tuned threshold and every recorded trace in the
     * fleet was calibrated against; swapping the measurement underneath them
     * on the strength of a header reading would invalidate all of it at once.
     * These ride along in the trace CSV (columns imp_*) so a real dusk and a
     * real dawn can be compared side by side first. <0 / 0 = unavailable
     * (T40/T41 have no GetExpr, sim, or the ISP is not up yet). */
    float ratio_imp;    /* it/it_max per the SDK, same scale as ->ratio */
    int   imp_it;       /* sensor lines */
    int   imp_it_max;   /* sensor lines - the number the T20 scrape lacks */
    int   imp_line_us;  /* microseconds per sensor line */
    int   imp_expr_us;  /* GetEVAttr's own exposure, for cross-checking */
} dn_sample;

/* One sample of the ISP exposure state.
 *
 * The gain half comes from IMP_ISP_Tuning_GetTotalGain where the platform has
 * it (robust, and the same number prudynt/raptor and the WebUI plot), falling
 * back to the /proc dump's own gain fields. The integration-time half comes
 * from the /proc scrape, which therefore runs on every decision tick rather
 * than only for the status readout - which is what the 2 s default interval_ms
 * pays for.
 *
 * That half DOES have an IMP accessor after all - IMP_ISP_Tuning_GetExpr, on
 * every classic-tuning SoC, maximum included (this comment used to say there
 * was none; corrected 2026-09-06 against the vendored headers). It is read
 * here as a shadow measurement and traced, but decides nothing yet: see the
 * imp_* members of dn_sample for why the cutover is a separate, evidenced
 * step rather than a drop-in.
 *
 * The isp-m0 gain fields are in the IMP log2 unit (0 = 1x, 32 = 2x, per the
 * SetMaxAgain/SetMaxDgain docs), so linear = 2^(units/32) and the analog,
 * sensor-digital and ISP-digital parts add in log space. */

/* Prefix-anchored field match: the value part past `pfx`, or NULL.
 *
 * Every value line in the dump starts at column 0, and the sscanf formats
 * this replaces were anchored there too (a scanf literal only ever matches at
 * the current position) - so an indented line already yielded nothing even
 * though strstr() matched it. This therefore accepts exactly the same lines
 * as the old strstr()-scan-the-whole-line + sscanf()-re-match-the-prefix
 * pair, for one comparison instead of two scans, ~43k times a day forever.
 * The "MAX ..." prefixes must stay AHEAD of the plain ones they contain, as
 * they did before. */
#define DN_FIELD(line, pfx) \
    (strncmp((line), (pfx), sizeof(pfx) - 1) ? NULL : (line) + sizeof(pfx) - 1)

/* strtol with sscanf's rule: no number there -> leave the target alone, so a
 * field the dump omits or mangles stays at its -1 "absent" marker. */
static void dn_field_int(const char *v, int *out)
{
    char *e; long x = strtol(v, &e, 10);
    if (e != v) *out = (int)x;
}

/* the "%31s" of "ISP Runing Mode : %31s": first whitespace-delimited token */
static void dn_field_tok(const char *v, char *out, size_t osz)
{
    while (isspace((unsigned char)*v)) v++;
    size_t i = 0;
    while (v[i] && !isspace((unsigned char)v[i]) && i + 1 < osz){ out[i] = v[i]; i++; }
    out[i] = 0;
}

/* MAX SENSOR analog gain from the isp_info next to a configured isp-m0, -1
 * if there is none. The cap is static, so it is re-read only every
 * DN_ISP_REPROBE_TICKS calls, not on every tick. */
static int dn_info_mag(const char *isp_path)
{
    static int mag = -1;
    static unsigned age;
    const char *b = strrchr(isp_path, '/');
    b = b ? b + 1 : isp_path;
    if (strcmp(b, "isp-m0")) return -1;
    if (age++ % DN_ISP_REPROBE_TICKS) return mag;
    mag = -1;
    char p[160];
    int n = snprintf(p, sizeof p, "%.*sisp_info", (int)(b - isp_path), isp_path);
    if (n < 0 || n >= (int)sizeof p) return mag;
    FILE *f = fopen(p, "r");
    if (!f) return mag;
    char line[256];
    const char *v;
    while (fgets(line, sizeof line, f))
        if ((v = DN_FIELD(line, "MAX SENSOR analog gain :"))) {
            dn_field_int(v, &mag);
            break;
        }
    fclose(f);
    return mag;
}

static void dn_read(const ms_daynight_cfg *dn, dn_sample *o)
{
    o->d = o->gain = o->ratio = o->bright = -1.0f;
    o->headroom = -1;
    o->isp = DN_UNKNOWN;
    o->ag = o->mag = o->dg = o->idg = -1;
    o->ratio_imp = -1.0f;
    o->imp_it = o->imp_it_max = o->imp_line_us = o->imp_expr_us = 0;

    { uint32_t hg; if (hal_isp_total_gain(&hg) == 0) o->gain = (float)hg; }

    /* the shadow read (see dn_sample) - taken BEFORE the scrape so both halves
     * describe as nearly the same instant as two separate reads can */
    {
        hal_isp_expo ex;
        if (hal_isp_exposure(&ex) == 0) {
            o->imp_it      = (int)ex.it_lines;
            o->imp_it_max  = (int)ex.it_max_lines;
            o->imp_line_us = (int)ex.line_us;
            o->imp_expr_us = (int)ex.expr_us;
            if (ex.it_max_lines > 0) {
                float r = (float)ex.it_lines / (float)ex.it_max_lines;
                if (r > 1.0f) r = 1.0f;
                if (r < DN_RATIO_MIN) r = DN_RATIO_MIN;
                o->ratio_imp = r;
            }
        }
    }

    /* T41 open stack: /proc prints only the sensor maximum, which overstates
     * the reserve once a gain cap is set - a railed meter would pass for a
     * lit room. So only the SDK's capped ceiling counts. */
    int ae_hr = -1;
    {
        hal_isp_ae ae;
        if (hal_isp_ae_info(&ae) == 0) {
            float ev = log2f((float)ae.again_max / 1024.0f)
                     - (float)ae.total_log2_q16 / 65536.0f;
            ae_hr = ev > 0.0f ? (int)(32.0f * ev + 0.5f) : 0;
            /* the stop from integration time only while gain is still 1x:
             * once gain rises the AE sits at its own limit, which can be
             * below it_max (T55A: 1750 of 2092 lines at 6.9x) */
            if (ae.total_log2_q16 < 65536 / 32 && ae.it > 0 &&
                ae.it < ae.it_max * 9 / 10)
                ae_hr += 32;
        }
    }

    /* The configured path first, then the known alternatives. Measured on the
     * live fleet 2026-08-17, and it splits cleanly by SoC generation: all ten
     * T31/T23 cameras have /proc/jz/isp/isp-m0 (the default), and both T20
     * ones publish the same fields as /proc/jz/isp/isp_info instead, with no
     * isp-m0 at all. That is the older SDK's naming, not a per-camera quirk,
     * so the fallback is worth having permanently. It matters more than the
     * two-of-twelve count suggests: those two T20s are cam-K and
     * cam-J, the deliberately dark cellar cameras whose light is
     * switched on by hand - i.e. precisely the scene the spontaneous
     * brightening path exists for, and cam-J is the a5dae07 camera
     * this whole exposure-index change was motivated by. With only the default configured, the scrape on those two has
     * been failing silently for as long as it has existed: the gain came from
     * the IMP API and every field only the scrape can provide (integration
     * time, and before the redesign the brightness fallback) was simply never
     * read. */
    FILE *fp = NULL;
    int from_cfg = 0;
#ifdef DN_NO_SCRAPE
    static int said_ns;
    if (!said_ns++)
        LOGI(MOD, "%s is not read on the vendor T21 driver (its proc read corrupts "
                  "the kernel heap): exposure from IMP only", dn->isp_path);
    if (o->ratio_imp > 0.0f) o->ratio = o->ratio_imp;
#else
    static const char *const ALT[] = { "/proc/jz/isp/isp_info", NULL };
    static const char *used;            /* single-caller: the detection thread */
    /* Once a fallback is known to work, open THAT first. Probing the
     * configured path every time cost a guaranteed ENOENT fopen on every tick
     * of every T20's life (isp-m0 does not exist in that SDK and never will) -
     * ~43k a day, forever. The configured path is still re-probed, both
     * whenever the cached one stops opening and once every
     * DN_ISP_REPROBE_TICKS regardless, so "the configured path came back" (or
     * was corrected via /control) is still picked up - just not 43k times a
     * day. Where the configured path is right this whole dance costs nothing,
     * exactly as before. */
    static unsigned since_reprobe;
    if (used && ++since_reprobe < DN_ISP_REPROBE_TICKS)
        fp = fopen(used, "r");
    if (!fp) {
        since_reprobe = 0;
        fp = fopen(dn->isp_path, "r");
        if (fp) {
            from_cfg = 1;
            used = NULL;                /* the configured path came back */
        } else {
            for (int i = 0; ALT[i] && !fp; i++) {
                if (!strcmp(ALT[i], dn->isp_path)) continue;
                fp = fopen(ALT[i], "r");
                if (fp && used != ALT[i]) {
                    used = ALT[i];
                    /* INFO, not WARN: on T20 this is the normal path, and a
                     * WARN lands in last_errors and turns the WebUI health tile */
                    LOGI(MOD, "%s is not readable, using %s instead",
                         dn->isp_path, ALT[i]);
                }
            }
        }
    }
#endif
    if (fp) {
        char line[256];
        int it = -1, mit = -1, ag = -1, dg = -1, idg = -1, cb = -1;
        int mag = -1, midg = -1;          /* the ceilings, for the reserve */
        int tgq = -1;                     /* open-tx-isp T41: total gain, log2 in Q16 */
        char m[32] = {0};

        /* one bit per field; stop reading once the dump has supplied all of
         * them rather than scanning the rest of a several-KB register dump */
        unsigned got = 0;
        const char *v;

        while (fgets(line, sizeof line, fp)) {
            if      ((v = DN_FIELD(line, "ISP Runing Mode :")))
                { dn_field_tok(v, m, sizeof m);  got |= 1u<<0; }
            else if ((v = DN_FIELD(line, "SENSOR Integration Time :")))
                { dn_field_int(v, &it);          got |= 1u<<1; }
            else if ((v = DN_FIELD(line, "SENSOR Max Integration Time :")))
                { dn_field_int(v, &mit);         got |= 1u<<2; }
            else if ((v = DN_FIELD(line, "MAX SENSOR analog gain :")))
                { dn_field_int(v, &mag);         got |= 1u<<3; }
            else if ((v = DN_FIELD(line, "MAX ISP digital gain :")))
                { dn_field_int(v, &midg);        got |= 1u<<4; }
            else if ((v = DN_FIELD(line, "SENSOR analog gain :")))
                { dn_field_int(v, &ag);          got |= 1u<<5; }
            else if ((v = DN_FIELD(line, "SENSOR digital gain :")))
                { dn_field_int(v, &dg);          got |= 1u<<6; }
            else if ((v = DN_FIELD(line, "ISP digital gain :")))
                { dn_field_int(v, &idg);         got |= 1u<<7; }
            else if ((v = DN_FIELD(line, "Brightness :")))
                { dn_field_int(v, &cb);          got |= 1u<<8; }
            /* open-tx-isp on T41 prints its own, differently spelled dump:
             * "AeIntegrationTime : 1750", "AeMaxIntegrationTime : 2092",
             * "TotalGainDb : 390142" (log2 of the total gain in Q16; the
             * ExposureValue line is integration time x that gain) and a
             * lower-case "ISP Runing Mode : day" */
            else if ((v = DN_FIELD(line, "AeIntegrationTime :")))
                { dn_field_int(v, &it);          got |= 1u<<9; }
            else if ((v = DN_FIELD(line, "AeMaxIntegrationTime :")))
                { dn_field_int(v, &mit);         got |= 1u<<10; }
            else if ((v = DN_FIELD(line, "TotalGainDb :")))
                { dn_field_int(v, &tgq);         got |= 1u<<11; }
            else continue;
            if (got == 0x1ffu) break;
        }
        fclose(fp);

        if (from_cfg) {
            int im = dn_info_mag(dn->isp_path), lo = dn_mag_min(mag, im);
            static int said_mag;
            if (lo != mag && !said_mag) {
                said_mag = 1;
                LOGI(MOD, "%s publishes MAX SENSOR analog gain %d, isp_info %d: "
                          "using %d, the cap the AE stops at",
                     dn->isp_path, mag, im, lo);
            }
            mag = lo;
        }

        if      (!strcasecmp(m, "Day"))   o->isp = DN_DAY;
        else if (!strcasecmp(m, "Night")) o->isp = DN_NIGHT;
        o->ag = ag; o->mag = mag; o->dg = dg; o->idg = idg;

        if (o->gain < 0.0f && tgq >= 0) {
            o->gain = 256.0f * exp2f((float)tgq / 65536.0f);   /* [24.8], 256 = 1x */
            if (!isfinite(o->gain)) o->gain = -1.0f;
        }
        if (o->gain < 0.0f && (ag >= 0 || dg >= 0 || idg >= 0)) {
            float units = 0.0f;                 /* log2 gain, 32 units per stop */
            if (ag  > 0) units += (float)ag;
            if (dg  > 0) units += (float)dg;
            if (idg > 0) units += (float)idg;
            o->gain = 256.0f * exp2f(units / 32.0f);
            /* garbage/out-of-range gain regs can push exp2f to +inf, which
             * would later print as the literal "inf" - invalid JSON. */
            if (!isfinite(o->gain)) o->gain = -1.0f;
        }

        /* Some SDKs publish the integration time but not its maximum -
         * cam-J (T20/jxf22) is exactly that case, and it is the camera
         * that needs the index most. The maximum is a constant of the sensor
         * mode and frame rate, so the longest exposure ever observed is a
         * sound stand-in for it: a high-water mark, which can only be an
         * UNDER-estimate early on, and an under-estimate makes the ratio rail
         * at 1.0 and the index degrade to plain gain - the safe direction. One
         * genuinely dark stretch pins it at the true value and it stays there.
         * Reset with the thread, not kept across a re-enable, because the
         * sensor mode may have changed underneath us. */
        int mit_real = mit > 0;             /* the SDK published it itself */
        if (mit <= 0 && it > 0) {
            if (it > g_int_hwm) g_int_hwm = it;
            mit = g_int_hwm;
        }
        if (mag >= 0 && ag >= 0) {
            o->headroom = (mag - ag) + (midg >= 0 && idg >= 0 ? midg - idg : 0);
            if (o->headroom < 0) o->headroom = 0;
            /* A stop's worth if the AE could still answer by lengthening the
             * exposure - but only a REAL maximum can establish that. Against
             * the high-water mark above the test fires forever once a
             * transient has pinned the mark over the value the AE settles at,
             * and it reported 32 units of reserve for a meter railed on both
             * gains. The safe-direction argument above is about o->ratio, not
             * about this. Both T20s, no maximum published; every T31/T23
             * publishes one and reaches it when dark, so this is inert there.
             * Measured 2026-08-28, see TODO.md and scenario 29. */
            if (mit_real && it > 0 && it < mit * 9 / 10) o->headroom += 32;
        }

        if (it >= 0 && mit > 0) {
            float r = (float)it / (float)mit;
            if (r > 1.0f) r = 1.0f;
            if (r < DN_RATIO_MIN) r = DN_RATIO_MIN;
            o->ratio = r;
        }

        /* Cutover 2026-09-06: where the SDK never publishes a real max (both
         * T20 cellar cameras - see mit_real above), the high-water-mark ratio
         * just computed is a boot-time-blind estimate (rails at 1.0 for
         * minutes after every restart, confirmed live on cam-07:
         * ratio_imp=0.8350 vs ratio=1.0000 at t=21s, converging to within
         * 0.1% of each other by ~2.5 min). IMP_ISP_Tuning_GetExpr's own
         * it_max_lines is authoritative from sample 1, so prefer it whenever
         * the scrape's max is the estimate, not the SDK's. T31/T23 (mit_real
         * true) are untouched - cross-checked to agree with IMP there
         * already, nothing to gain by switching. */
        if (!mit_real && o->ratio_imp > 0.0f)
            o->ratio = o->ratio_imp;

        /* brightness %, the thingino daynightd formula - STATUS ONLY. It
         * stopped being a decision path in the 2026-08-17 redesign: it is a
         * second, cruder view of the same two fields the exposure index uses
         * properly, and keeping it meant every decision rule existed twice. */
        if (it >= 0 && mit > 0) {
            float b = (1.0f - (float)it / (float)mit) * 100.0f;
            if (ag  >= 0) b /= 1.0f + ag  / 160.0f;
            if (idg >  0) b /= 1.0f + idg /  80.0f;
            if (b < 0.0f)   b = 0.0f;
            if (b > 100.0f) b = 100.0f;
            o->bright = b;
        } else if (cb >= 0) {
            o->bright = ((float)cb / 255.0f) * 100.0f;
        } else if (m[0]) {
            if      (!strcasecmp(m, "Day"))   o->bright = 75.0f;
            else if (!strcasecmp(m, "Night")) o->bright = 25.0f;
        }
    }
    if (o->headroom < 0) o->headroom = ae_hr;

    /* One-shot, at the first sample where the SDK answers: say what the two
     * measurements make of the same instant. This is the line that tells you,
     * on a camera you have just flashed and without arming a trace, whether
     * the scrape has a real maximum or an estimated one and whether the SDK
     * agrees with it. Once per process - the trace CSV carries the series. */
    {
        static int said;
        if (!said && o->imp_it_max > 0) {
            said = 1;
            LOGI(MOD, "exposure sources: scrape r=%.4f (%s max), GetExpr r=%.4f "
                      "it=%d/%d line=%dus (%d/%dus), GetEVAttr %dus: %s",
                 (double)o->ratio, g_int_hwm > 0 ? "estimated" : "published",
                 (double)o->ratio_imp, o->imp_it, o->imp_it_max, o->imp_line_us,
                 o->imp_it * o->imp_line_us, o->imp_it_max * o->imp_line_us,
                 o->imp_expr_us,
                 g_int_hwm > 0 ? "IMP decides" : "shadow read only");
        }
    }

    /* A tick without the integration time would switch d to bare gain, a
     * different metric: one such sample in a look's average falsifies it.
     * Hold the last ratio across a short gap. */
    if (o->ratio > 0.0f) {
        g_ratio_last = o->ratio; g_ratio_miss = 0;
    } else if (g_ratio_last > 0.0f && ++g_ratio_miss <= DN_RATIO_HOLD_TICKS) {
        o->ratio = g_ratio_last;
    }

    if (o->gain > 0.0f) {
        o->d = (o->ratio > 0.0f) ? o->gain * o->ratio : o->gain;
        if (!isfinite(o->d) || o->d <= 0.0f) o->d = -1.0f;
    }
}


/* A reading from a railed AE is a clip, not a level. It may prove night -
 * a meter pegged at the DARK end cannot happen in daylight - but it must
 * never be remembered as the reference. r from two clipped readings is no
 * information either (measured: r=1.00 on a meter whose scene was worth 23x
 * less). Unknown headroom counts as usable, or platforms without ceiling
 * fields could never anchor at all. */
static int dn_clipped(int headroom)
{
    return headroom >= 0 && headroom < DN_IR_MIN_HEADROOM;
}

#ifdef DN_READ_TEST
/* test-only opening for dn_read() - see scripts/test_daynight_read.c */
int dn_read_test(const ms_daynight_cfg *dn, float *gain, float *ratio,
                 float *d, int *headroom, int *clipped)
{
    dn_sample o;
    dn_read(dn, &o);
    *gain = o.gain; *ratio = o.ratio; *d = o.d; *headroom = o.headroom;
    *clipped = dn_clipped(o.headroom);
    return o.isp;
}
#endif


/* ------------------------------------------------------------------ *
 * Driving the board                                                   */

/* How long a board hook may run before it is presumed wedged. switch_cmd
 * drives a motor through a script chain, irprobe_cmd writes a GPIO - both are
 * sub-second in practice, so these are generous ceilings for "it is never
 * coming back", not budgets anything normal spends. */
#ifndef DN_CMD_TIMEOUT_MS
#define DN_CMD_TIMEOUT_MS 10000      /* switch_cmd */
#endif
#ifndef DN_IRPROBE_TIMEOUT_MS
#define DN_IRPROBE_TIMEOUT_MS 5000   /* irprobe_cmd */
#endif
/* Grace given to a hook when shutdown is already requested: long enough for a
 * healthy script to finish the switch it started, short enough that a wedged
 * one cannot hold daynight_stop()'s pthread_join(). */
#ifndef DN_CMD_STOP_MS
#define DN_CMD_STOP_MS 1000
#endif
/* ... and to one started after the stop request (the illuminator hand-back).
 * Not shorter: the board hook spawns several processes and a killed "on" also
 * disarms its own watchdog. Worst chain after stop: one hook in flight
 * (STOP+KILL 1.5 s) + one hand-back (LATE+KILL 1.5 s) = 3 s < the 4 s alarm;
 * dn_switch() starts nothing once stopping. */
#ifndef DN_CMD_LATE_MS
#define DN_CMD_LATE_MS 1000
#endif
#define DN_CMD_POLL_MS 20            /* waitpid(WNOHANG) cadence */
#define DN_CMD_KILL_MS 500           /* reap window after SIGKILL */

/* Reap a board-hook child, bounded. A blocking waitpid() here is a hang the
 * whole feature rides on: the hook runs ON the detection thread, so a script
 * that never returns - stuck I2C, an NFS-mounted script, a shell waiting on a
 * pipe nobody writes - freezes day/night switching AND daemon shutdown, since
 * daynight_stop() joins this same thread. Poll instead; wait on the stop gate
 * so a shutdown is noticed within one slice rather than at the deadline, and
 * SIGKILL a child that outstays its welcome.
 *
 * Returns the child's exit status, or -1 if it died on a signal, had to be
 * killed, or could not be reaped. A child stuck in uninterruptible sleep
 * survives SIGKILL, so the reap after it is bounded too: we give up and leave
 * a zombie rather than trade this hang for a shorter one. */
static int dn_reap(pid_t pid, const char *cmd, const char *arg, int timeout_ms,
                   int group)
{
    int64_t deadline = ms_now_us() / 1000 + timeout_ms;
    int killed = 0, shortened = 0;
    int stop_ms = ms_stopgate_stopped(&g_gate) ? DN_CMD_LATE_MS : DN_CMD_STOP_MS;
    for (;;){
        int st = 0;
        pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid) return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
        if (r < 0 && errno != EINTR){
            LOGW(MOD, "waitpid('%s %s') failed: %s", cmd, arg, strerror(errno));
            return -1;
        }
        int64_t now = ms_now_us() / 1000;
        int stopping = ms_stopgate_stopped(&g_gate);
        if (stopping && !shortened && !killed){
            shortened = 1;
            if (deadline > now + stop_ms) deadline = now + stop_ms;
        }
        if (now >= deadline){
            if (killed){
                LOGE(MOD, "'%s %s' (pid %d) survived SIGKILL - abandoned, "
                          "hook stuck in the kernel",
                     cmd, arg, (int)pid);
                return -1;
            }
            LOGW(MOD, "'%s %s' (pid %d) did not finish in time - killing it. "
                      "A board hook must not block the detection thread",
                 cmd, arg, (int)pid);
            /* group: the script's helpers too. A left-over subshell keeps the
             * script's name and its "already running" check then refuses every
             * later switch until the next restart. */
            if (!group || kill(-pid, SIGKILL) != 0) kill(pid, SIGKILL);
            killed = 1;
            deadline = now + DN_CMD_KILL_MS;
        }
        /* the gate returns immediately once stop is requested, so poll on a
         * plain sleep from that point on rather than spinning */
        if (killed || stopping){
            struct timespec ts = { 0, DN_CMD_POLL_MS * 1000000L };
            nanosleep(&ts, NULL);
        } else {
            ms_stopgate_wait(&g_gate, DN_CMD_POLL_MS);
        }
    }
}

/* run "<switch_cmd> day|night" (the thingino board script: ircut/light/color).
 * The mode change is committed even if the command fails so a missing script
 * warns once per switch instead of retrying every sample. */
/* highest fd the child closes: every open one (RLIMIT_NOFILE may exceed
 * 1024) plus a margin for other threads opening more before the vfork. Read
 * in the parent, opendir() is no call for a vfork child. */
static int dn_fd_top(void)
{
    int top = 1024;
    DIR *d = opendir("/proc/self/fd");
    if (!d) return top;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        int fd = atoi(de->d_name);
        if (fd + 64 > top) top = fd + 64;
    }
    closedir(d);
    return top;
}

/* "<cmd> <arg>" with stdout/stderr on /dev/null. vfork, not fork: copying
 * the whole daemon can ENOMEM on a small board (NEU-01b in imp_motion.c).
 * Its own noinline frame, so the child cannot clobber the caller's locals. */
static pid_t __attribute__((noinline)) dn_vfork_exec(const char *cmd, const char *arg,
                                                      int outfd, int top)
{
    pid_t pid = vfork();
    if (pid == 0){
        setpgid(0, 0);           /* own group, so dn_reap() reaches the helpers */
        if (outfd >= 0) dup2(outfd, 1);
        int nul = open("/dev/null", O_WRONLY);
        if (nul >= 0){ if (outfd < 0) dup2(nul,1); dup2(nul,2); if (nul>2) close(nul); }
        /* The vendor/open libimp keeps its device nodes (/dev/isp-m0, the
         * frame channels) open without O_CLOEXEC, and a board hook may leave a
         * background child behind (timps-irprobe's 60 s watchdog sleeper). An
         * inherited fd keeps the kernel module "busy" after timps has stopped
         * (rmmod tx_isp_*: busy). This child has its own fd table, so closing
         * everything above stderr costs the daemon nothing. */
        for (int fd = 3; fd < top; fd++) close(fd);
        execlp(cmd, cmd, arg, (char*)NULL);
        _exit(127);              /* exec failed (script missing / not a program) */
    }
    return pid;
}

static pid_t dn_spawn(const char *cmd, const char *arg, int outfd)
{
    return dn_vfork_exec(cmd, arg, outfd, dn_fd_top());
}

/* The tail is machine-readable on purpose. Everything in it is already in
 * the surrounding prose, but the dashboards count these lines with a grep,
 * and a reworded sentence would empty them silently - the same failure the
 * exposure series had when it stopped without saying so. */
/* after an IR or IR-cut edge the AE ramps for ~1 s and starved P-frames
 * ghost the old picture until the next I-frame: key once the ramp is over */
static volatile int64_t g_idr_due;
static void dn_idr_soon(void)
{
    __atomic_store_n(&g_idr_due, ms_now_us() / 1000 + 800, __ATOMIC_RELAXED);
}

static int dn_switch(int mode, const char *why, const char *cmd,
                     float s, float ref, float bar)
{
    const char *arg = (mode == DN_NIGHT) ? "night" : "day";
    if (ms_stopgate_stopped(&g_gate)) {     /* shutdown budget: no new motor drive */
        LOGD(MOD, "stopping - not switching to %s (%s)", arg, why);
        return -1;
    }
    LOGI(MOD, "switching to %s (%s): %s %s [mode=%s exp=%.0f ref=%.0f bar=%.0f]",
         arg, why, cmd, arg, arg, (double)s, (double)ref, (double)bar);
    /* F-01: vfork()+execlp() instead of system(). switch_cmd comes from the
     * config file; system() would let a value like "reboot; nc ..." inject
     * shell commands (as root). exec'ing it as a single program with the fixed
     * arg "day"/"night" removes the shell entirely - a malicious value just
     * fails to exec, it cannot inject. */
    pid_t pid = dn_spawn(cmd, arg, -1);
    if (pid < 0){ LOGW(MOD,"daynight: vfork failed: %s", strerror(errno)); return -1; }
    int rc = dn_reap(pid, cmd, arg, DN_CMD_TIMEOUT_MS, 1);
    if (rc != 0)
        LOGW(MOD, "'%s %s' failed (rc=%d) - is the script installed?", cmd, arg, rc);
    else
        dn_idr_soon();
    return rc;
}


/* Drive the IR illuminator alone: "<irprobe_cmd> on|off".
 *
 * Deliberately a different command from switch_cmd, because on the hardware
 * these are different mechanisms with different costs. switch_cmd moves a
 * motor - audible, mechanical, once or twice a day. This writes a GPIO -
 * silent, unlimited, and the only thing it costs is a few seconds of dimmer
 * night image. Conflating them would make every look a click.
 *
 * Same vfork+execlp discipline as dn_switch: never a shell, so a hostile
 * config value fails to exec instead of injecting. Returns 0 when the command
 * ran and succeeded; anything else means the illuminator did not move. */
/* Set by /control, cleared when the night branch acts on it: one look. */
static volatile int g_probe_req = 0;
/* A board that cannot switch its illuminator separately fails every look;
 * DN_IR_MAX_FAILS in a row turn looks off for the session (a restart
 * re-tests) and the camera checks like one without a switchable LED. */
static volatile int g_ir_unusable = 0;

static volatile int g_dn_hold;
void daynight_hold(int on) { __atomic_store_n(&g_dn_hold, on != 0, __ATOMIC_RELAXED); }

int daynight_request_probe(void)
{
    if (!g_cfg.daynight.irprobe_cmd[0] || g_ir_unusable) return -1;
    g_probe_req = 1;
    return 0;
}

/* Idle-Dark consumer kick. Called from the hub's activity callback under its
 * lock, so it only sets a flag and signals; the gate is kicked only while the
 * thread has armed it (it waits kickable then), so a kick never shortens an
 * ordinary sampling tick. */
static int g_watch_kick;
static int g_dni_armed;
/* what the illuminator hook answered to "idle" (DNI_HOOK_*) */
static int g_dni_hook = DNI_HOOK_OK;

/* Idle-Dark status, under g_st_mu */
static dn_ir_idle_status g_st_idle = { 0, 0, 0, 0, 0, "disabled" };

void daynight_watch_kick(void)
{
    __atomic_store_n(&g_watch_kick, 1, __ATOMIC_RELAXED);
    if (__atomic_load_n(&g_dni_armed, __ATOMIC_ACQUIRE)) {
        /* provisional, before the subscriber's first pop; the thread sets
         * the real one once the hook has run */
        hub_set_image_ready_at(ms_now_us() +
            (int64_t)(DN_IR_WAKE_SETTLE_MS + DN_IR_WAKE_HOOK_MS) * 1000);
        ms_stopgate_kick(&g_gate);
    }
}

/* "<irprobe_cmd> <verb>": its exit status, -1 if it could not run or was
 * killed. `out` (optional) gets the start of its stdout. */
static int dn_irhook(const char *cmd, const char *verb, char *out, size_t outsz)
{
    if (!cmd || !cmd[0]) return -1;
    int pfd[2] = { -1, -1 };
    if (out) {
        out[0] = 0;
        if (pipe(pfd) == 0) {
            fcntl(pfd[0], F_SETFD, FD_CLOEXEC);
            fcntl(pfd[1], F_SETFD, FD_CLOEXEC);
        } else pfd[0] = pfd[1] = -1;
    }
    pid_t pid = dn_spawn(cmd, verb, pfd[1]);
    if (pfd[1] >= 0) close(pfd[1]);
    int rc = -1;
    if (pid < 0) LOGW(MOD, "irprobe: vfork failed: %s", strerror(errno));
    else rc = dn_reap(pid, cmd, verb, DN_IRPROBE_TIMEOUT_MS, 0);
    if (out && outsz > 1 && pfd[0] >= 0) {
        /* non-blocking: a background child of the hook may hold the pipe */
        fcntl(pfd[0], F_SETFL, O_NONBLOCK);
        ssize_t n = read(pfd[0], out, outsz - 1);
        out[n > 0 ? n : 0] = 0;
        close(pfd[0]);
    }
    return rc;
}

static int dn_irprobe(const char *cmd, int on)
{
    if (!cmd || !cmd[0]) return -1;
    const char *arg = on ? "on" : "off";
    int rc = dn_irhook(cmd, arg, NULL, 0);
    if (rc != 0)
        LOGW(MOD, "'%s %s' failed (rc=%d)", cmd, arg, rc);
    else
        dn_idr_soon();
    return rc == 0 ? 0 : -1;
}

/* Switch the illuminator back on after a look. A failure here leaves
 * the LEDs off for the rest of the night with nothing else to retry it, so one
 * more try (not more: a hung hook costs DN_IRPROBE_TIMEOUT_MS each). */
static void dn_light_on(const char *cmd, int tries)
{
    if (ms_stopgate_stopped(&g_gate)) tries = 1;
    for (int i = 0; i < tries; i++)
        if (dn_irprobe(cmd, 1) == 0) return;
    LOGW(MOD, "illuminator could not be switched back on after a look "
              "(%d %s) - it may stay off until the next switch",
         tries, tries == 1 ? "try" : "tries");
}


/* "<irprobe_cmd> idle": 0 when the illuminator is off. An old hook answers
 * an unknown verb with 1 (exec'd `light` usage) or 2, a white light in the
 * set with 3; those end Idle-Dark until re-enabled. Anything else is a
 * failure, DN_IR_MAX_FAILS in a row end it too. */
static int dn_idle_hook(const char *cmd, int *fails)
{
    int rc = dn_irhook(cmd, "idle", NULL, 0);
    if (rc == 0) { *fails = 0; return 0; }
    int was = g_dni_hook;
    if (rc == 3)
        g_dni_hook = DNI_HOOK_WHITE;
    else if (rc == 1 || rc == 2 || ++*fails >= DN_IR_MAX_FAILS)
        g_dni_hook = DNI_HOOK_OLD;
    if (g_dni_hook == DNI_HOOK_WHITE && was != DNI_HOOK_WHITE)
        LOGW(MOD, "'%s idle' refused (white light is among the illuminators "
                  "daynight.controls switches) - Idle-Dark stays off", cmd);
    else if (g_dni_hook == DNI_HOOK_OLD && was != DNI_HOOK_OLD)
        LOGW(MOD, "'%s idle' failed (rc=%d) - the hook has no 'idle' verb "
                  "(update timps-irprobe) or nothing to switch; Idle-Dark "
                  "stays off", cmd, rc);
    else
        LOGW(MOD, "'%s idle' failed (rc=%d)", cmd, rc);
    return -1;
}


/* ------------------------------------------------------------------ *
 * The calendar: the whole decision in schedule mode, unused in auto. */

/* parse "HH:MM" -> minutes since local midnight [0..1439], or -1 if unset/bad */
static int dn_hhmm_min(const char *s)
{
    if (!s || !s[0]) return -1;
    int h = -1, m = -1;
    if (sscanf(s, "%d:%d", &h, &m) != 2) return -1;
    if (h < 0 || h > 23 || m < 0 || m > 59) return -1;
    return h * 60 + m;
}

/* fixed local-clock window: night from hhmm_night until hhmm_day; the window
 * may wrap past midnight (night 20:00, day 06:30 => night start > day start). */
static int dn_time_target(const char *hhmm_night, const char *hhmm_day,
                          const struct tm *now)
{
    int n = dn_hhmm_min(hhmm_night);
    int d = dn_hhmm_min(hhmm_day);
    if (n < 0 || d < 0 || n == d) return DN_UNKNOWN;
    int cur = now->tm_hour * 60 + now->tm_min;
    int is_night = (n > d) ? (cur >= n || cur < d)   /* wraps midnight */
                           : (cur >= n && cur < d);
    return is_night ? DN_NIGHT : DN_DAY;
}

/* Today's sunrise/sunset for lat/lon as epoch time_t (UTC), via the standard
 * low-precision "sunrise equation" (NOAA/Meeus). Everything stays in one time
 * base (epoch seconds). The calendar day is chosen by LOCAL SOLAR time, not
 * UTC: lon*240 s (= lon/15 h) shifts `now` into local solar time before
 * flooring to a day, because solar midnight is by definition the middle of
 * the night and can never land next to a sunrise/sunset. Keying on UTC
 * midnight instead (gmtime_r + floor, the previous approach) rolled the
 * calendar to TOMORROW at UTC midnight, which is 17:00 PDT / 16:00 PST in
 * Vancouver - so every evening the schedule calendar adopted tomorrow's
 * sunset (a near-identical time, off by the ~2 min/day drift) with tomorrow's
 * sunRISE still hours away, and dn_cal_target's "wall >= sr" failed
 * immediately: an instant, exact-to-the-second switch to night at UTC
 * midnight instead of at the real sunset (2026-09-26, reported for
 * Vancouver). Returns 0 with sr_out/ss_out set on a normal day, +1 for polar
 * day, -1 for polar night. */
static int dn_sun_times(float lat, float lon, time_t now,
                        time_t *sr_out, time_t *ss_out)
{
    time_t day = (now + (time_t)(lon * 240.0f)) / 86400;
    time_t midnight = day * 86400;

    /* Memoized per local-solar day: the answer is constant for the whole day
     * by construction (it is derived from `midnight`, nothing else
     * time-varying), yet mode=schedule asked for it on every 2 s tick - ~10
     * double-precision libm calls (sin/cos/asin/acos/fmod) on a soft-float
     * SoC, ~43k times a day, all returning the same two instants. Keyed on
     * lat/lon as well, so a coordinate change via /control takes effect on
     * the next tick; the sunrise/sunset OFFSETS are applied by the callers
     * AFTER this returns and so need no invalidation. Two slots because
     * dn_cal_target() looks at yesterday, today and tomorrow, which fewer
     * slots would thrash. Locked: daynight_sun_status() calls this from the
     * control thread too. */
    static struct { time_t day, sr, ss; float lat, lon; int r, valid; } memo[3];
    static pthread_mutex_t memo_mu = PTHREAD_MUTEX_INITIALIZER;
    int slot = (int)(((day % 3) + 3) % 3);
    pthread_mutex_lock(&memo_mu);
    if (memo[slot].valid && memo[slot].day == midnight &&
        memo[slot].lat == lat && memo[slot].lon == lon) {
        if (sr_out) *sr_out = memo[slot].sr;
        if (ss_out) *ss_out = memo[slot].ss;
        int mr = memo[slot].r;
        pthread_mutex_unlock(&memo_mu);
        return mr;
    }

    const double D2R = M_PI / 180.0, R2D = 180.0 / M_PI;
    double jd_mid = 2440587.5 + (double)midnight / 86400.0;
    double n = floor(jd_mid - 2451545.0 + 0.0008 + 0.5);
    double Jstar = n - lon / 360.0;                    /* lon east-positive */
    double M  = fmod(357.5291 + 0.98560028 * Jstar, 360.0); if (M < 0) M += 360;
    double Mr = M * D2R;
    double C  = 1.9148 * sin(Mr) + 0.0200 * sin(2 * Mr) + 0.0003 * sin(3 * Mr);
    double lambda = fmod(M + C + 180.0 + 102.9372, 360.0); if (lambda < 0) lambda += 360;
    double lr = lambda * D2R;
    double Jtransit = 2451545.0 + Jstar + 0.0053 * sin(Mr) - 0.0069 * sin(2 * lr);
    double decl = asin(sin(lr) * sin(23.44 * D2R));
    double latr = lat * D2R;
    double cosw = (sin(-0.833 * D2R) - sin(latr) * sin(decl)) /
                  (cos(latr) * cos(decl));
    int r = 0;
    time_t sr = 0, ss = 0;
    if      (cosw < -1.0) r = +1;      /* sun always up   -> permanent day   */
    else if (cosw >  1.0) r = -1;      /* sun always down -> permanent night */
    else {
        double w0 = acos(cosw) * R2D;
        double jrise = Jtransit - w0 / 360.0;
        double jset  = Jtransit + w0 / 360.0;
        sr = (time_t)((jrise - 2440587.5) * 86400.0 + 0.5);
        ss = (time_t)((jset  - 2440587.5) * 86400.0 + 0.5);
    }
    memo[slot].day = midnight; memo[slot].lat = lat; memo[slot].lon = lon;
    memo[slot].sr  = sr;       memo[slot].ss  = ss;  memo[slot].r   = r;
    memo[slot].valid = 1;
    pthread_mutex_unlock(&memo_mu);
    if (sr_out) *sr_out = sr;
    if (ss_out) *ss_out = ss;
    return r;
}

#ifdef DN_SUN_TEST
/* test-only opening for dn_sun_times() - see scripts/test_daynight_sun.c */
int dn_sun_times_test(float lat, float lon, time_t now, time_t *sr, time_t *ss)
{
    return dn_sun_times(lat, lon, now, sr, ss);
}
#endif

/* Is a calendar configured at all, and which one?
 *
 * An explicit time window wins over a location; a location counts as set when
 * either coordinate is non-zero (0,0 is the Atlantic and is what an
 * unconfigured camera reports). A clock that has not been set yet disqualifies
 * both - a camera without NTP boots into 1970 and must not act on a
 * "calendar" derived from that.
 *
 * The precedence matters most in the case this exists for: mode=schedule is
 * the LAST RESORT for a camera whose exposure reading is unusable (a broken
 * or absent ISP path, a sensor whose AE tells you nothing), and someone
 * reaching for a last resort should not have to guess which of two configured
 * schedules is running. So it is never silent - the startup banner names the
 * source, and configuring both earns a warning (see the caller). */
enum { DN_CAL_NONE = 0, DN_CAL_TIME = 1, DN_CAL_SUN = 2 };
static int dn_cal_kind(const ms_daynight_cfg *dn, time_t wall)
{
    if (wall < DN_CLOCK_SANE) return DN_CAL_NONE;
    /* exactly the condition dn_time_target() can answer: both valid, and
     * distinct (equal edges make it return DN_UNKNOWN) */
    int n = dn->time_night_start[0] ? dn_hhmm_min(dn->time_night_start) : -1;
    int d = dn->time_day_start[0]   ? dn_hhmm_min(dn->time_day_start)   : -1;
    if (n >= 0 && d >= 0 && n != d) return DN_CAL_TIME;
    if (dn->sun_latitude != 0.0f || dn->sun_longitude != 0.0f) return DN_CAL_SUN;
    return DN_CAL_NONE;
}

/* DN_DAY / DN_NIGHT per the configured calendar, or DN_UNKNOWN if there is none */
static int dn_cal_target(const ms_daynight_cfg *dn, time_t wall)
{
    switch (dn_cal_kind(dn, wall)) {
    case DN_CAL_TIME: {
        struct tm lt; localtime_r(&wall, &lt);
        return dn_time_target(dn->time_night_start, dn->time_day_start, &lt);
    }
    case DN_CAL_SUN: {
        time_t sr, ss;
        int r = dn_sun_times(dn->sun_latitude, dn->sun_longitude, wall, &sr, &ss);
        if (r > 0) return DN_DAY;      /* polar day   */
        if (r < 0) return DN_NIGHT;    /* polar night */
        /* an offset (up to +-1 day) can push an edge across solar midnight,
         * so the neighbouring days' shifted windows count too - otherwise the
         * decision clipped them while daynight_sun_status() showed them */
        for (int k = -1; k <= 1; k++) {
            if (dn_sun_times(dn->sun_latitude, dn->sun_longitude,
                             wall + (time_t)k * 86400, &sr, &ss) != 0) continue;
            sr += (time_t)dn->sun_sunrise_offset_min * 60;
            ss += (time_t)dn->sun_sunset_offset_min  * 60;
            if (wall >= sr && wall < ss) return DN_DAY;
        }
        return DN_NIGHT;
    }
    default: return DN_UNKNOWN;
    }
}


#ifdef DN_SUN_TEST
int dn_cal_target_test(const ms_daynight_cfg *dn, time_t wall)
{
    return dn_cal_target(dn, wall);
}

#endif


/* Decimated feed into the /events history ring (events.h), which is what the
 * WebUI tuning graph pages through. Deliberately NOT dn_trace: that one is a
 * write-only CSV on a rotating file with a different column set. */
static void dn_hist_tick(const dn_sample *sm, float luma, int mode, int retain_s)
{
    static int64_t next;
    int64_t now = ms_now_us() / 1000;
    if (now < next) return;
    next = now + (int64_t)DN_HIST_PERIOD_S * 1000;

    ms_dn_sample h;
    h.t        = 0;                       /* stamped by the push */
    h.gain     = isfinite(sm->gain) ? sm->gain : -1.0f;
    h.exposure = isfinite(sm->d)    ? sm->d    : -1.0f;
    h.luma     = (luma >= 0.0f)
               ? (int16_t)(luma > 32767.0f ? 32767.0f : luma + 0.5f) : -1;
    h.bright   = (sm->bright >= 0.0f)
               ? (int8_t)(sm->bright > 100.0f ? 100.0f : sm->bright + 0.5f) : -1;
    h.mode     = (int8_t)mode;
    events_dn_hist_push(&h, retain_s);
}

/* ------------------------------------------------------------------ *
 * Trace recorder (daynight.trace_path, opt-in). The replay harness's
 * input; see docs/wiki/Day-Night-Design-Notes.md section 6.            */
static void dn_trace(const ms_daynight_cfg *dn, int64_t now_ms, int cur,
                     const dn_sample *sm, float s, float ref, float bar,
                     int64_t verdict_at, int64_t hb_at,
                     float ema_fast, float ema_slow)
{
    static FILE *f = NULL;
    static char  path[sizeof dn->trace_path];
    /* the fail-closed latch. It has to be its own flag rather than "f is NULL
     * while path is set", because ROTATION also leaves f NULL with path set
     * and must reopen on the next sample. */
    static int   open_failed = 0;
    static unsigned every = 0;

    if (!dn->trace_path[0]) {                       /* off (the default) */
        if (f) { fclose(f); f = NULL; }
        path[0] = 0; open_failed = 0;
        return;
    }
    if (strcmp(path, dn->trace_path) != 0) {        /* live path change */
        if (f) { fclose(f); f = NULL; }
        snprintf(path, sizeof path, "%s", dn->trace_path);
        open_failed = 0;
    }
    if (every++ % DN_TRACE_EVERY) return;
    if (open_failed) return;
    if (!f) {
        /* a trace is a diagnostic for tmpfs, never flash (camera eMMC/NAND
         * wear): warn once per (re)open when the path does not look like a
         * RAM filesystem, but still honour it. */
        if (strncmp(dn->trace_path, "/tmp/", 5) &&
            strncmp(dn->trace_path, "/run/", 5) &&
            strncmp(dn->trace_path, "/dev/shm/", 9))
            LOGW(MOD, "trace_path %s is not under /tmp, /run or /dev/shm - "
                      "tracing to flash wears it out", dn->trace_path);
        f = fopen(dn->trace_path, "a");
        if (!f) {
            LOGW(MOD, "cannot open trace_path %s: %s - tracing disabled until "
                      "the path changes", dn->trace_path, strerror(errno));
            open_failed = 1;
            return;
        }
        /* readers index by column position: the layout of the earlier
         * engine stays, ref/bar are the night level and the look bar,
         * verdict/heartbeat the next verdict and look, trend_* are -1 */
        if (ftello(f) == 0)
            fputs("t_mono_ms,cur,d,gain,ratio,smooth,ref,bar,"
                  "verdict_in_s,heartbeat_in_s,trend_fast,trend_slow,"
                  /* the IMP_ISP_Tuning_GetExpr shadow read - APPENDED, for the
                   * same reason trend_fast/trend_slow were: every existing
                   * reader indexes by column position. ratio_imp is directly
                   * comparable with the `ratio` column above; they are the same
                   * quantity from two different sources. */
                  "ratio_imp,imp_it,imp_it_max,imp_line_us,imp_expr_us\n", f);
    }
    int64_t v_in = verdict_at > 0 ? (verdict_at - now_ms) / 1000 : -1;
    int64_t h_in = hb_at      > 0 ? (hb_at      - now_ms) / 1000 : -1;
    fprintf(f, "%lld,%d,%.0f,%.0f,%.4f,%.0f,%.0f,%.0f,%lld,%lld,%.0f,%.0f,"
               "%.4f,%d,%d,%d,%d\n",
            (long long)now_ms, cur, (double)sm->d, (double)sm->gain,
            (double)sm->ratio, (double)s, (double)ref, (double)bar,
            (long long)v_in, (long long)h_in,
            (double)ema_fast, (double)ema_slow,
            (double)sm->ratio_imp, sm->imp_it, sm->imp_it_max,
            sm->imp_line_us, sm->imp_expr_us);
    fflush(f);   /* tmpfs, a fraction of a line per second - a crash must not
                  * eat the tail */
    if (ftello(f) > (off_t)DN_TRACE_MAX_BYTES) {
        fclose(f); f = NULL;
        char old[sizeof path + 2];
        snprintf(old, sizeof old, "%s.1", path);
        if (rename(path, old) != 0)
            LOGW(MOD, "trace rotate %s -> %s failed: %s", path, old,
                 strerror(errno));
        /* next decimated sample reopens fresh (and rewrites the header) */
    }
}


static char g_why[80];

/* ------------------------------------------------------------------ *
 * The decision (dev_notes/dn-redesign.md). Day: the day pipeline decides.
 * Night: look without the illuminator now and then; when that looks like
 * day, ask the day pipeline once (a check). */

enum { S_BOOT = -1, S_DAY = 0, S_NIGHT = 1, S_LOOK = 2, S_CHECK = 3 };

#define SD_HOLD_MS    30000     /* an idle day reading must hold this long */
#define SD_DEEP_MS    6000      /* a deep dark day reading switches after this */
#define SD_JUMP_CHECK 0.50f     /* jump bar where the answer costs a click (no LED) */
#define SD_B_REL      0.85f     /* after a railed check: look again below this share */
#define SD_FAR        4.0f      /* a check this many times night_gain counts as railed */
#define SD_LOCK_MS    60000     /* lockout after the first failed check, doubling */
#define SD_LOCK_MAX_MS 960000   /* ... up to 16 min: a fooled look clicks 4x/h at most */
#define SD_PAIR_MS    60000     /* a look and the check it asked for */
#define SD_REF_MAX_MS 60000     /* an unsettled scene after a look: A by then */
#define SD_RISE_MS    60000     /* a darker scene held this long is the new reference */
#define SD_RISE_LOW_N 3         /* ... and this many readings in a row under the line end it */
#define SD_RISE       1.10f     /* ... starting this far above it (noise stays below) */
#define SD_B_MIN      0.50f     /* a light that halves the dark reading may ask again */
#define SD_NEAR       4.0f      /* a look asks only where k puts the check this near day_gain */
#define SD_ASK_MAX    1.30f     /* ... and never at a dark reading this far over it (k 0.8) */
#define SD_LOOK_S     2700      /* 8 s every 45 min = 0.30 % of the night */
#define SD_LOOK_COLOR_S 21600   /* jump + colour watch the night: the timer is a backstop */
#define SD_COLOR_GAP_MS 300000  /* colour looks: 5 min apart, doubling while nothing else looks */
#define SD_COLOR_FAILS  3       /* failed reads in a row = no colour statistics */
#define SD_COLOR_PROBES 30      /* reads outside the night until the first success */
#define SD_COLOR_READ_MS 5000   /* the first read took 1.4-1.7 ms (Eufy, Pan) */
#define SD_K_N        5         /* check/look pairs kept for k */
#define SD_K_MIN      0.70f
#define SD_K_MAX      2.00f     /* foreign IR reads 4-20: a lamp after it must still ask */
#define SD_F_N        4         /* failed checks kept for the jump bar */
#define SD_F_REL      0.90f
#define SD_KF_MS      3600000   /* a failed check's k judges the looks after it this long */
#define SD_SKIP       0.90f     /* the dark reading is at least this share of the lit one */
#define SD_NEAR_REL   0.95f     /* a creep looks once the predicted dark reading is this far under the bar */
#define SD_KF_MIN     0.70f     /* ... unless a light brings the dark reading below this share */
#define SD_DAY_HOLD_MS 10000   /* a check's day reading must hold this long */
#define SD_EARLY_MS   90000     /* bright this long after the switch to night: ask */
#define SD_EARLY_AGAIN_MS 300000 /* ... after a check that found night, no illuminator */
#define SD_NEAR_MISS  1.50f     /* ... and a night reading this close to day_gain waits as long (AE still settling) */
#define SD_KF_GONE    2.0f      /* the lit level this far above the failed look: that light left */
#define SD_SAME       0.15f     /* a dark reading this close to one that gave day is that light */
#define SD_STEP       0.85f     /* a 10 s drop below this share is a lamp, not a creep */
#define SD_RAMP_N     7         /* lit levels kept, 10 s apart */
#define SD_FALL       0.50f     /* a reading this far under its smoothing: a light is coming on */

/* the AE cannot brighten the image any further */
static int sd_exhausted(const dn_sample *m)
{
    if (dn_clipped(m->headroom)) return 1;
    return m->mag > 0 && m->ag * 100 >= m->mag * 98 && m->dg <= 0 &&
           m->idg <= 0 && m->ratio >= 0.8f;
}

/* k = check / look dark: the IR-cut filter and the light source, 1.0-2.0
 * on the fleet. Median of the last pairs (the lower middle), so one
 * outlier does not move it. */
static float sd_k_add(float *h, int *n, float r)
{
    float t[SD_K_N];
    r = r < SD_K_MIN ? SD_K_MIN : r > SD_K_MAX ? SD_K_MAX : r;
    memmove(h + 1, h, (SD_K_N - 1) * sizeof *h);
    h[0] = r;
    if (*n < SD_K_N) (*n)++;
    for (int i = 0; i < *n; i++) {
        int j = i;
        for (; j > 0 && t[j - 1] > h[i]; j--) t[j] = t[j - 1];
        t[j] = h[i];
    }
    return t[(*n - 1) / 2];
}

/* A jump forgets B but not what failed: a look as dark as a failed one (the
 * same lamp, the neighbours' IR again) does not ask again; day_gain / k is
 * the floor. Nothing failed yet: 2 x day_gain, the shed reads k 0.7-0.8. */
static float sd_jump_bar(float dg, float k, const float *f, int fn)
{
    float b = 2.0f * dg;
    for (int i = 0; i < fn; i++)
        if (SD_F_REL * f[i] < b) b = SD_F_REL * f[i];
    return b > dg / k ? b : dg / k;
}

/* a lamp steps the lit level within one 10 s sample; dawn, even through a
 * conservatory, moves it a few percent */
static int sd_stepped(const float *R)
{
    for (int i = 0; i + 1 < SD_RAMP_N; i++)
        if (R[i] > 0.0f && R[i + 1] > 0.0f && R[i] < R[i + 1] * SD_STEP) return 1;
    return 0;
}

/* the bar a look's dark reading must beat to ask for a check; a creeping
 * light (dawn, fire) is judged like a jump whatever woke the look */
static float sd_look_bar(const ms_daynight_cfg *dn, const char *why, float B,
                         float K, const float *F, int Fn, float Kf, int64_t Kf_age,
                         float Nf, int creep)
{
    float bar = B > 0.0f ? B : why[0] != 'j' && !creep ? dn->day_gain :
                sd_jump_bar(dn->day_gain, K, F, Fn);
    /* not again for a scene that failed after an earlier night switch */
    if (why[0] == 'e') bar = fminf(bar, sd_jump_bar(dn->day_gain, K, F, Fn));
    /* dawn and fire creep in, a jump at a time: ask once the failed
     * light's k predicts day; a sudden light also when it pulls the
     * dark reading well below the failed one */
    if (Kf > 0.0f && Kf_age < SD_KF_MS) {
        float kb = creep ? dn->day_gain / Kf :
                   fmaxf(dn->day_gain / Kf, Nf * SD_KF_MIN);
        if (kb < bar) bar = kb;
    }
    /* a bar relative to a railed check knows nothing of the distance
     * to day: dawn moved the colour at 19x day_gain (cam-vorne) */
    if (bar > SD_NEAR * dn->day_gain / K) bar = SD_NEAR * dn->day_gain / K;
    /* the check reads k x the dark reading: over day_gain it found day
     * 0 of 107 times (fleet 2026-11-10/14), the margin is for k 0.8 */
    float cap = SD_ASK_MAX * dn->day_gain / fminf(K, 1.0f);
    if (bar > cap) bar = cap;
    return bar;
}

static int sd_watched(void)
{
    return hub_image_subs() + hal_image_pinned() > 0;
}

static void sd_arm(int on)
{
    __atomic_store_n(&g_dni_armed, on, __ATOMIC_RELEASE);
}

static void sd_idle_status(const ms_daynight_cfg *dn, int irp, int idle,
                           int64_t quiet, int64_t now)
{
    static int warned;
    int ka = hal_fs_keepalive();
    const char *why = (!dn->ir_idle_off || !dn->enabled) ? "disabled"
                    : dn->mode == DN_MODE_SCHEDULE ? "schedule"
                    : !ka ? "keepalive"
                    : !irp ? "no_illuminator"
                    : g_dni_hook == DNI_HOOK_WHITE ? "white_light"
                    : g_dni_hook == DNI_HOOK_OLD ? "hook" : "";
    if (dn->ir_idle_off && !ka && !warned++)
        LOGW(MOD, "daynight.ir_idle_off=1 needs the framesource keepalive "
                  "(general.fs_keepalive)");
    int64_t left = (quiet && !idle) ? dn->ir_idle_linger_s * 1000LL - (now - quiet) : 0;
    dn_ir_idle_status st = { dn->ir_idle_off ? 1 : 0, !why[0], idle, sd_watched(),
                             left > 0 ? (int)((left + 999) / 1000) : 0, why };
    pthread_mutex_lock(&g_st_mu);
    int changed = st.available != g_st_idle.available || st.dark != g_st_idle.dark ||
                  st.reason != g_st_idle.reason;
    g_st_idle = st;
    pthread_mutex_unlock(&g_st_mu);
    if (changed) events_notify();
}

/* the first read pays for cold caches: the third one is logged */
static int sd_color(float *rg, float *bg)
{
    static int n;
    uint32_t r = 0, b = 0;
    int64_t t0 = ms_now_us();
    if (hal_isp_awb_ratio(&r, &b) != 0 || !r || !b) return -1;
    if (++n == 3)
        LOGI(MOD, "colour statistics: %lld us per read", (long long)(ms_now_us() - t0));
    *rg = (float)r; *bg = (float)b;
    return 0;
}

static void sd_color_status(const ms_daynight_cfg *dn, int irp, int fails, float dev)
{
    int c = !dn->enabled || dn->mode == DN_MODE_SCHEDULE || dn->color_pct <= 0 || !irp
          ? DNC_OFF : fails >= SD_COLOR_FAILS ? DNC_NA : DNC_ON;
    pthread_mutex_lock(&g_st_mu);
    g_st_color = c;
    g_st_color_dev = c == DNC_ON ? dev : -1.0f;
    pthread_mutex_unlock(&g_st_mu);
}

static void *dn_thread(void *arg)
{
    (void)arg;
    int     st = S_BOOT, cur = DN_UNKNOWN, enabled_was = 0, ir_fails = 0;
    int     stable = 0, dark_n = 0, cycled = 0, idle = 0, idle_fails = 0, desync = 0;
    float   s = -1.0f, A = -1.0f, L = -1.0f, N = -1.0f;
    float   B = -1.0f;              /* <0 unset, 0 learn at the next look, >0 bar */
    float   ubar = -1.0f;           /* the bar last used, published as day_trigger */
    float   K = 1.0f, Kh[SD_K_N], Nk = -1.0f;  /* survives a jump, unlike B */
    float   F[SD_F_N];              /* dark readings of failed checks */
    int     Kn = 0, Fn = 0;
    float   Kf = -1.0f, Nf = -1.0f, Lf = -1.0f; /* k, dark and lit of the last failed check */
    int64_t Kf_at = 0, r_at = 0;
    float   R[SD_RAMP_N] = { 0 }, Lq = -1.0f;   /* Lq: the lit level before the last check, until a look judges the scene */
    float   Nq = -1.0f;             /* the last look's dark reading: with A, what the lit level predicts */
    float   Nd = -1.0f;             /* dark reading of the last look whose check gave day */
    float   Bn = -1.0f, Bv = -1.0f; /* dark reading that learned B, and that B */
    int64_t Nd_at = 0;
    float   Le = -1.0f;             /* lit level of the last early check that found night */
    int64_t early_at = 0;
    int     creep = 0, fell = 0;
    int64_t boot_at = ms_now_us() / 1000, due = 0, hold = 0, look_at = 0;
    int64_t day_at = 0, mode_at = 0, N_at = 0, verify_at = 0, quiet = 0, idle_at = 0;
    int64_t reassert_at = 0, cycle_at = 0, rise = 0, a_by = 0, ds_at = 0;
    int     ds_done = 0, rlow = 0;
    int64_t ds_ok = 0, ds_wait = DN_DESYNC_MS;
    int     reassert_left = 0;
    int64_t lock_until = 0, lock_ms = SD_LOCK_MS;  /* failed checks: 1, 2, 4 ... 16 min */
    const char *why = "boot";
    /* colour of the lit picture, taken after each look like A */
    float   Crg = -1.0f, Cbg = -1.0f, cdev = -1.0f;
    float   Prg = -1.0f, Pbg = -1.0f;   /* C before a colour look that found night */
    float   rg = -1.0f, bg = -1.0f;
    int64_t c_from = 0, chold = 0, c_next = 0, c_gap = SD_COLOR_GAP_MS, c_rd = 0, c_at = 0;
    int     c_fails = 0, c_seen = 0;

    while (!ms_stopgate_stopped(&g_gate)) {
        ms_daynight_cfg c;
        int rm;
        config_str_lock();
        c = g_cfg.daynight; rm = g_cfg.image.running_mode;
        config_str_unlock();
        if (c.day_gain > c.night_gain) {
            static int said;
            if (!said++)
                LOGW(MOD, "daynight.day_gain %.0f is above night_gain %.0f - swapped",
                     (double)c.day_gain, (double)c.night_gain);
            float t = c.day_gain; c.day_gain = c.night_gain; c.night_gain = t;
        }
        const ms_daynight_cfg *dn = &c;
        int64_t now = ms_now_us() / 1000;
        __atomic_store_n(&g_tick_s, (int)(now / 1000), __ATOMIC_RELAXED);
        int64_t idr = __atomic_load_n(&g_idr_due, __ATOMIC_RELAXED);
        if (idr && now >= idr) {
            __atomic_store_n(&g_idr_due, 0, __ATOMIC_RELAXED);
            for (int v = 0; v < MS_MAX_VSTREAM; v++) hub_request_idr(v);
        }
        int64_t look_ms = (int64_t)(dn->heartbeat_s < SD_LOOK_S ? dn->heartbeat_s : SD_LOOK_S) * 1000;
        int irp = dn->irprobe_cmd[0] && !g_ir_unusable;
        if (dn->color_pct > 0 && irp && c_seen && c_fails < SD_COLOR_PROBES)
            look_ms = SD_LOOK_COLOR_S * 1000LL;
        int locked = now < lock_until;
        dn_sample sm;
        dn_read(dn, &sm);
        float luma = -1.0f;
        { uint32_t al; if (hal_isp_ae_luma(&al) == 0) luma = (float)al; }

        if (__atomic_load_n(&g_dn_hold, __ATOMIC_RELAXED)) {
            if (st == S_LOOK) dn_light_on(dn->irprobe_cmd, 2);
            enabled_was = 0; st = S_BOOT; idle = 0; g_probe_req = 0; sd_arm(0);
            if (cur != DN_DAY) {
                dn_switch(DN_DAY, "test pattern", dn->switch_cmd, -1, -1, -1);
                cur = DN_DAY;
            }
            dn_status_update(sm.bright, sm.gain, sm.d, luma, cur, -1, -1, -1);
            goto wait;
        }
        if (!dn->enabled || dn->mode == DN_MODE_SCHEDULE) {
            if (st == S_LOOK) dn_light_on(dn->irprobe_cmd, 2);
            enabled_was = 0; st = S_BOOT; idle = 0; g_probe_req = 0; sd_arm(0);
            if (dn->enabled) {
                /* thingino boots on the firmware build time, which passes
                 * DN_CLOCK_SANE: hold the calendar until the first sync */
                int synced = ms_clock_synced();
                int t = synced ? dn_cal_target(dn, time(NULL)) : DN_UNKNOWN;
                static int said, said_sync;
                if (!synced && !said_sync++)
                    LOGI(MOD, "mode=schedule: waiting for the first clock sync");
                if (synced && t == DN_UNKNOWN && !said++)
                    LOGW(MOD, "mode=schedule needs time_night_start/time_day_start "
                              "or sun_latitude/sun_longitude, and a set clock");
                if (t != DN_UNKNOWN && t != cur)
                    dn_switch(t, "calendar", dn->switch_cmd, -1, -1, -1);
                if (t != DN_UNKNOWN) cur = t;
            } else cur = DN_UNKNOWN;
            dn_status_update(sm.bright, sm.gain, sm.d, luma, cur, -1, -1, -1);
            goto wait;
        }
        if (!enabled_was) {
            enabled_was = 1; st = S_BOOT; cur = DN_UNKNOWN; s = A = B = N = Nq = Nd = Le = -1.0f;
            early_at = 0;
            boot_at = now; hold = verify_at = lock_until = 0; lock_ms = SD_LOCK_MS;
            reassert_at = cycle_at = a_by = 0; reassert_left = 0;
            desync = cycled = ir_fails = dark_n = stable = 0; g_ir_unusable = 0;
            g_dni_hook = DNI_HOOK_OK; idle_fails = 0;
            LOGI(MOD, "auto day/night enabled (simple engine)");
            /* the ISP starts in day, the filter may still be out from the
             * last run: IR in colour until the boot check (#1354) */
            static int started;
            if (!started++ && !rm &&
                dn_switch(DN_DAY, "start", dn->switch_cmd, -1, -1, -1) == 0)
                cur = DN_DAY;
        }
        if (dn->color_pct > 0 && irp && now >= c_rd &&
            (st == S_NIGHT || (!c_seen && c_fails < SD_COLOR_PROBES))) {
            c_rd = now + SD_COLOR_READ_MS;
            if (sd_color(&rg, &bg) == 0) { c_seen = 1; c_fails = 0; c_at = now; }
            else {
                rg = cdev = -1.0f;
                if (c_fails < SD_COLOR_PROBES) c_fails++;
            }
        }
        if (sm.d > 0.0f) {
            s = (s > 0.0f) ? s + (sm.d - s) * DN_ALPHA : sm.d;
            stable = (fabsf(sm.d - s) < s * DN_STABLE_PCT) ? stable + 1 : 0;
            dark_n = sm.d > DN_BOOT_DARK * dn->day_gain ? dark_n + 1 : 0;
        }
        if (cur == DN_DAY) day_at = now;

        if (reassert_at && now >= reassert_at) {
            /* a stale running_mode would only drive the ISP against the switch */
            if ((cur == DN_NIGHT) != (rm != 0))
                LOGW(MOD, "running_mode=%d never followed the switch to %s",
                     rm ? 1 : 0, cur == DN_NIGHT ? "night" : "day");
            reassert_at = --reassert_left > 0 ? now + DN_REASSERT_MS : 0;
        }

        /* believe a switch once the ISP shows it, else one real edge through
         * the other mode, held 5 s; readings meanwhile are of the wrong optics */
        if (cycle_at) {
            if (now < cycle_at) goto out;
            dn_switch(cur, "isp readback", dn->switch_cmd, s, A, B);
            cycle_at = 0; s = -1.0f; stable = 0;
            if (st == S_CHECK) due = now + DN_PROBE_SETTLE_S * 1000;
            verify_at = now + DN_VERIFY_MS;
            reassert_left = DN_REASSERT_COUNT; reassert_at = now + DN_REASSERT_MS;
        }
        if (verify_at && now >= verify_at && st != S_LOOK) {
            verify_at = 0;
            if (sm.isp >= 0 && sm.isp != cur && !cycled) {
                cycled = 1;
                LOGW(MOD, "ISP did not follow the switch to %s - one cycle",
                     cur == DN_NIGHT ? "night" : "day");
                dn_switch(!cur, "isp readback", dn->switch_cmd, s, A, B);
                cycle_at = now + DN_CYCLE_HOLD_MS;
                goto out;
            }
        }
        int off = sm.isp >= 0 && cur >= 0 && sm.isp != cur;
        desync = off && !verify_at;
        if (cycled && sm.isp == cur) cycled = 0;
        /* a hand-run board script while auto runs: the next look would light
         * the IR into the day pipeline (cam .21 2026-11-10) */
        /* an ISP that falls back again: each re-switch waits twice as long,
         * until it has agreed for a minute (cam-secuplug 2026-11-12) */
        if (sm.isp != cur) ds_ok = 0;
        else if (!ds_ok) ds_ok = now;
        else if (now - ds_ok >= DN_DESYNC_OK_MS) ds_wait = DN_DESYNC_MS;
        if (sm.isp == cur) ds_at = ds_done = 0;
        else if (!desync || ds_done || cycled || (st == S_LOOK && !idle)) ds_at = 0;
        else {
            if (!ds_at) ds_at = now;
            else if (now - ds_at >= ds_wait) {
                ds_done = 1;
                ds_wait = ds_wait * 2 < SD_LOCK_MAX_MS ? ds_wait * 2 : SD_LOCK_MAX_MS;
                LOGW(MOD, "ISP is in %s while auto day/night stands on %s - switching "
                     "back (daynight.enabled = 0 to switch by hand)",
                     sm.isp == DN_NIGHT ? "night" : "day", cur == DN_NIGHT ? "night" : "day");
                dn_switch(cur, "isp desync", dn->switch_cmd, s, A, B);
                if (idle) {                 /* the board script lit the IR */
                    idle = 0; quiet = 0; sd_arm(0);
                    st = S_NIGHT; A = L; look_at = now + look_ms;
                }
                s = -1.0f; stable = 0;
                hold = rise = rlow = 0; chold = 0; Crg = Prg = -1.0f; cdev = -1.0f; c_from = now;
                verify_at = now + DN_VERIFY_MS;
                reassert_left = DN_REASSERT_COUNT; reassert_at = now + DN_REASSERT_MS;
                goto out;
            }
        }

        if (sm.d <= 0.0f) {
            static int said;
            if (!said++)
                LOGW(MOD, "no exposure reading from %s - detection idle", dn->isp_path);
            if (st == S_BOOT && now - boot_at >= DN_STABLE_MAX_MS) {
                int t = rm ? DN_NIGHT : DN_DAY;
                /* in auto the file holds the last mode set outside auto (#249) */
                LOGW(MOD, "boot: no exposure reading - asserting %s (image.running_mode "
                     "in the file)", t == DN_NIGHT ? "night" : "day");
                if (t != cur)
                    dn_switch(t, "boot fallback", dn->switch_cmd, -1, -1, -1);
                cur = st = t;
                mode_at = now;
            }
            goto out;
        }

        switch (st) {
        case S_BOOT:
            if (now - boot_at < DN_BOOT_SETTLE_S * 1000 ||
                (stable < DN_STABLE_N && dark_n < DN_STABLE_N &&
                 now - boot_at < DN_BOOT_WAIT_MS))
                break;
            why = "boot"; L = -1.0f;
            goto check;
        case S_DAY:
            Lq = -1.0f;
            /* the raw reading starts the hold, so the smoother's lag does not add to it */
            if (sm.d > dn->night_gain || s > dn->night_gain ||
                sd_exhausted(&sm)) {
                if (!hold) hold = now;
                int deep = SD_DEEP_MS && now - mode_at >= DN_PROBE_SETTLE_S * 1000 &&
                           (s >= 2.0f * dn->night_gain || sd_exhausted(&sm));
                if (now - hold >= (deep ? SD_DEEP_MS : (int64_t)dn->day_confirm_s * 1000)) {
                    snprintf(g_why, sizeof g_why, "exposure %.0f%s", (double)s,
                             s > dn->night_gain ? "" : ", AE exhausted");
                    L = -1.0f;
                    goto night;
                }
            } else hold = 0;
            break;
        case S_NIGHT: {
            if (cycled || (ds_at && !ds_done)) break;
            int jump = 0, cdk = 0;
            float jb = irp ? 1.0f - (float)dn->jump_pct / 100.0f : SD_JUMP_CHECK;
            /* 20 s default: 12 s headlights do not hold */
            int64_t jhold = (int64_t)dn->jump_hold_s * 1000;
            /* a lamp lit within the settle after a look or a check is no
             * reference: the level before them is, so the lamp jumps. A
             * railed dark reading is a reference too: without one a room
             * with no illuminator never jumps (ABUS T30, 2026-11-20), and a
             * fall to jb of the rail is real light. */
            if (A < 0.0f && s > 0.0f &&
                ((now - mode_at >= DN_REF_DELAY_S * 1000 && stable >= DN_STABLE_N) ||
                 (a_by && now >= a_by))) {
                A = Lq > 0.0f && s < Lq * jb ? Lq : s; a_by = 0;
            }
            if (now - r_at >= 10000) {
                memmove(R + 1, R, (SD_RAMP_N - 1) * sizeof *R);
                R[0] = s > 0.0f ? s : 0.0f; r_at = now;
            }
            /* near the bar a creep moves less than jump_pct before the dark
             * reading would beat it (cam-wohn 2026-11-07: 60 min lost) */
            float nb = Nq > 0.0f && A > 0.0f && B != 0.0f ? SD_NEAR_REL *
                       sd_look_bar(dn, "near", B, K, F, Fn, Kf, now - Kf_at, Nf, 1) : 0.0f;
            /* a stale dark reading (under the lit one, or already under the
             * bar when that look judged) predicts nothing */
            int near = nb > 0.0f && s > 0.0f && Nq >= nb && Nq >= A * SD_NEAR_REL &&
                       s * Nq / A < nb;
            int step = A > 0.0f && s > 0.0f && s < A * jb;
            if (step || near) {
                if (!hold) hold = now;
                /* the smoother trails a light that went off by seconds:
                 * the raw reading must still be under the line, else the
                 * look finds the scene dark again (garage T31: 4 of 11) */
                jump = now - hold >= jhold &&
                       (!step || sm.d <= 0.0f || sm.d < A * jb);
            } else hold = 0;
            if (jump && step) B = -1.0f;    /* new light: the bar was for the old one */
            if (Kf > 0.0f && Lf > 0.0f && s > Lf * SD_KF_GONE) Kf = -1.0f;
            /* the light A (and B) were taken under is gone: else a lamp
             * would have to beat that light, and B would still judge for it */
            /* under the line it ends: 1.07 x A kept it running and cost B
             * (Lu-Fi/openimp#358); a lone noisy reading does not */
            if (A > 0.0f && s > A * SD_RISE) {
                if (!rise) rise = now;
                rlow = 0;
            } else if (!rise || s < A || ++rlow >= SD_RISE_LOW_N) rise = rlow = 0;
            if (rise && now - rise >= SD_RISE_MS) {
                LOGD(MOD, "reference follows the darker scene: %.0f -> %.0f",
                     (double)A, (double)s);
                A = s; rise = 0; Nq = -1.0f;
                if (B > 0.0f) B = 0.0f;
                /* darker but differently coloured: a lamp while other
                 * cameras' infrared went off. Look, do not adopt it. */
                if (irp && Crg > 0.0f && cdev > (float)dn->color_pct && chold &&
                    now - chold >= jhold && !locked && now >= c_next) {
                    LOGD(MOD, "colour moved %.1f %% while the scene got darker", (double)cdev);
                    B = -1.0f;              /* new light: judge it by day_gain */
                    cdk = 1;
                }
                Crg = Prg = -1.0f; chold = 0; c_from = now;
            }
            /* sign and size differ per sensor: any channel, either way */
            int cj = 0;
            if (rg > 0.0f && Crg < 0.0f && c_at >= c_from && stable >= DN_STABLE_N) {
                Crg = rg; Cbg = bg;
            } else if (rg > 0.0f && Crg > 0.0f) {
                cdev = 100.0f * fmaxf(fabsf(rg / Crg - 1.0f), fabsf(bg / Cbg - 1.0f));
                if (cdev > (float)dn->color_pct) {
                    if (!chold) chold = now;
                    /* back to the colour a look has just judged night: no look */
                    if (Prg > 0.0f && now - chold >= jhold &&
                        200.0f * fmaxf(fabsf(rg / Prg - 1.0f), fabsf(bg / Pbg - 1.0f)) <
                        (float)dn->color_pct) {
                        LOGD(MOD, "colour back to the scene before the look");
                        Crg = rg; Cbg = bg; Prg = -1.0f; chold = 0; cdev = 0.0f;
                    }
                    /* a jump in the making decides (it forgets the bar); a
                     * darker scene is no new light */
                    cj = chold && now - chold >= jhold && now >= c_next &&
                         !locked && !hold && !rise;
                } else chold = 0;
            }
            if (sd_watched()) quiet = 0;
            else if (!quiet) quiet = now;
            if (irp && dn->ir_idle_off && hal_fs_keepalive() && quiet &&
                now - quiet >= (int64_t)dn->ir_idle_linger_s * 1000 &&
                g_dni_hook == DNI_HOOK_OK && !g_probe_req && !cdk &&
                dn_idle_hook(dn->irprobe_cmd, &idle_fails) == 0) {
                __atomic_store_n(&g_watch_kick, 0, __ATOMIC_RELAXED);
                sd_arm(1);
                idle = 1; why = "idle"; L = s; idle_at = now; hold = rise = 0; Prg = -1.0f; fell = 0;
                st = S_LOOK; due = now + DN_PROBE_SETTLE_S * 1000; s = -1.0f; stable = 0;
                break;
            }
            /* a light back before A was learned is A: no jump follows. A lit
             * level under day_gain may be that light, or the own or a
             * neighbour's infrared: ask once per night, without an
             * illuminator (a click) once per level (Lu-Fi/openimp#2646) */
            if (Le > 0.0f && s > Le * SD_KF_GONE) Le = -1.0f;
            int early = early_at && now >= early_at && !locked && !hold && !rise &&
                        stable >= DN_STABLE_N && s < dn->day_gain &&
                        (irp || Le < 0.0f || s < Le * SD_JUMP_CHECK);
            /* a jump waits out a lockout with its old level kept, so it
             * looks the moment the lockout ends */
            cj |= cdk;
            if (irp && ((jump && !locked) || cj || early || now >= look_at ||
                        g_probe_req)) {
                why = jump ? (step ? "jump" : "near") : cj ? "color" :
                      g_probe_req ? "requested" : early ? "early" : "timer";
                creep = (jump || (cj && s < A)) && !sd_stepped(R);
                if (why[0] == 'c') {
                    if (!cdk) LOGD(MOD, "colour moved %.1f %%", (double)cdev);
                    c_next = now + c_gap;
                    c_gap = c_gap * 2 < SD_LOOK_S * 1000LL ? c_gap * 2 : SD_LOOK_S * 1000LL;
                } else if (why[0] == 't') c_gap = SD_COLOR_GAP_MS;
                early_at = 0;               /* any look judges it */
                int req = g_probe_req;
                g_probe_req = 0;
                /* without the illuminator the scene reads no brighter: a
                 * look that cannot get below the bar would only blink; a
                 * requested one still runs */
                if (why[0] != 't' && !req && s * SD_SKIP >=
                    (ubar = sd_look_bar(dn, why, B == 0.0f ? -1.0f : B, K, F, Fn, Kf,
                                        now - Kf_at, Nf, creep))) {
                    LOGD(MOD, "look (%s) skipped: lit %.0f, bar %.0f", why, (double)s, (double)ubar);
                    A = s; a_by = 0; hold = rise = 0; look_at = now + look_ms;
                    Crg = Prg = -1.0f; chold = 0; cdev = -1.0f; c_from = now;
                    break;
                }
                goto look;
            }
            if (!irp && !locked && (jump || early)) {
                why = jump ? "jump" : "early"; L = s;
                goto check;
            }
            if (now - (day_at ? day_at : boot_at) >=
                    (int64_t)(irp ? dn->heartbeat_max_s : dn->heartbeat_s) * 1000) {
                why = irp ? "guarantee" : "timer"; L = s;
                goto check;
            }
            break;
        }
        case S_LOOK: {
            if (idle) {
                if (sd_watched() || __atomic_exchange_n(&g_watch_kick, 0, __ATOMIC_RELAXED)) {
                    dn_light_on(dn->irprobe_cmd, 2);
                    hub_set_image_ready_at(ms_now_us() + (int64_t)DN_IR_WAKE_SETTLE_MS * 1000);
                    idle = 0; quiet = 0; sd_arm(0);
                    st = S_NIGHT; A = L; s = -1.0f; stable = 0; look_at = now + look_ms;
                    break;
                }
                if (now - idle_at >= DN_IR_IDLE_REASSERT_S * 1000LL) {
                    dn_idle_hook(dn->irprobe_cmd, &idle_fails);
                    idle_at = now;
                }
            }
            if (now < due || s <= 0.0f) break;
            /* a light coming on while this reads: read it again, once */
            if (!idle && !fell && sm.d < s * SD_FALL) {
                fell = 1; s = sm.d; stable = 0; due = now + DN_PROBE_SETTLE_S * 1000;
                break;
            }
            N = s; N_at = now;
            int ok = !dn_clipped(sm.headroom);
            if (ok) Nq = N;
            Nk = ok ? N : -1.0f;
            /* this look only learns the bar: it judges nothing. A railed
             * dark reading learns too, or the next look (the lamp) would
             * only learn (Lu-Fi/openimp#609) */
            int learn = N > 0.0f && B == 0.0f;
            /* it saw the light arrive: that is no night scene to learn */
            if (learn && fell) { learn = 0; B = -1.0f; }
            /* far darker than the look that learned the bar: that look saw
             * a lamp lit after the check, or one that went off during a
             * railed check (Eufy box 2026-12-30), learn again */
            if (!learn && B > 0.0f && B == Bv && N > Bn * SD_FAR) {
                LOGD(MOD, "look (%s): dark %.0f, the bar came from %.0f - learnt again",
                     why, (double)N, (double)Bn);
                learn = 1; Prg = -1.0f;     /* the colour before was that lamp */
            }
            if (learn) { B = Bv = N * SD_B_REL; Bn = N; }
            float bar = sd_look_bar(dn, why, B, K, F, Fn, Kf, now - Kf_at, Nf, creep);
            ubar = bar;
            int ask = ok && N < bar;
            if (idle) {
                if (!ask) { hold = 0; break; }
                if (!hold) hold = now;
                if (now - hold < SD_HOLD_MS || locked) break;
                idle = 0; sd_arm(0);
                goto check;
            }
            dn_light_on(dn->irprobe_cmd, 2);
            s = -1.0f; stable = 0;
            if (ask && locked)
                LOGD(MOD, "look (%s): lit %.0f dark %.0f bar %.0f k %.2f -> locked (%lld s)",
                     why, (double)L, (double)N, (double)bar, (double)K,
                     (long long)((lock_until - now + 999) / 1000));
            else
                LOGD(MOD, "look (%s): lit %.0f dark %.0f bar %.0f k %.2f -> %s", why,
                     (double)L, (double)N, (double)bar, (double)K, ask ? "check" : "night");
            if (ask && !locked)
                goto check;
            st = S_NIGHT; hold = 0;
            if (!learn) Lq = -1.0f;
            if (!(ask && why[0] == 'j')) A = L;
            a_by = A < 0.0f ? now + SD_REF_MAX_MS : 0;
            look_at = ask ? lock_until : now + look_ms;
            break;
        }
        case S_CHECK:
            if (now < due || s <= 0.0f) break;
            if (sm.isp >= 0 && sm.isp != DN_DAY && now < due + DN_VERIFY_MS) break;
            /* a light coming on during the check (Eufy box 2026-12-30: 2108
             * smoothed, 5 s into the lamp): read it again, once */
            if (!fell && s >= dn->day_gain && sm.d < s * SD_FALL) {
                fell = 1; s = sm.d; stable = 0; due = now + DN_PROBE_SETTLE_S * 1000;
                break;
            }
            /* the AE can still report the night side after the switch (T40:
             * 554 at 8 s, 22117 at 22 s): night is final at once, day only
             * once it held */
            if (s < SD_NEAR_MISS * dn->day_gain && now < due + SD_DAY_HOLD_MS) break;
            /* night at the dark reading that gave day: the light went off
             * during the check, it fooled nothing. Once per day check. */
            int gone = s >= dn->day_gain && Nd > 0.0f && N > 0.0f &&
                       now - N_at < SD_PAIR_MS && now - Nd_at < SD_KF_MS &&
                       fabsf(N / Nd - 1.0f) < SD_SAME;
            /* an exhausted check only understates k: kept */
            if (!gone && Nk > 0.0f && now - N_at < SD_PAIR_MS && !dn_clipped(sm.headroom) &&
                s <= SD_FAR * dn->night_gain) {
                K = sd_k_add(Kh, &Kn, s / Nk);
                int j = 0;
                if (s < dn->day_gain) {
                    /* a darker look gave day: those failures were other light */
                    for (int i = 0; i < Fn; i++) if (F[i] > Nk) F[j++] = F[i];
                    Fn = j;
                } else {
                    if (Fn == SD_F_N) memmove(F, F + 1, --Fn * sizeof *F);
                    F[Fn++] = Nk;
                }
                LOGD(MOD, "k %.2f (pair %.0f -> %.0f), jump bar %.0f", (double)K,
                     (double)Nk, (double)s, (double)sd_jump_bar(dn->day_gain, K, F, Fn));
            }
            Nk = -1.0f;
            if (s < dn->day_gain) {
                if (N > 0.0f && now - N_at < SD_PAIR_MS) { Nd = N; Nd_at = now; }
                if (L >= Le * SD_JUMP_CHECK) Le = -1.0f;
                st = S_DAY; B = -1.0f; Kf = Nq = -1.0f; hold = 0; mode_at = now;
                lock_until = 0; lock_ms = SD_LOCK_MS;
                LOGI(MOD, "check (%s): day, exposure %.0f < %.0f", why,
                     (double)s, (double)dn->day_gain);
                break;
            }
            /* where the look predicts day for this scene; a check at or far
             * past the AE limit says nothing about that (Eufy: 40960 without
             * sd_exhausted), then just ask for a darker look */
            if (gone) {
                B = -1.0f; Nd = -1.0f;
                LOGD(MOD, "check (%s): dark %.0f gave day before - the light changed, no bar learnt",
                     why, (double)N);
            } else if (N > 0.0f && now - N_at < SD_PAIR_MS) {
                B = N * dn->day_gain / s;
                if (B < N * SD_B_REL &&
                    (sd_exhausted(&sm) || s > SD_FAR * dn->night_gain)) {
                    B = Bv = N * SD_B_REL; Bn = N;
                }
                if (B < N * SD_B_MIN) B = N * SD_B_MIN;
                /* a railed check says nothing about k */
                if (s <= SD_FAR * dn->night_gain && !sd_exhausted(&sm)) {
                    Kf = s / N; Nf = N; Lf = L; Kf_at = now;
                }
            } else {
                B = 0.0f;
                if (why[0] == 'e') Le = L;
            }
            if (why[0] != 'b' && why[0] != 'e') {   /* limited on its own */
                lock_until = now + lock_ms;
                if (lock_ms < SD_LOCK_MAX_MS) lock_ms *= 2;
            }
            LOGI(MOD, "check (%s): night, exposure %.0f", why, (double)s);
            snprintf(g_why, sizeof g_why, "check found night, exposure %.0f", (double)s);
            goto night;
        }
        goto out;

    look:
        /* an unsettled level (a lamp coming on, another camera's look) is
         * no reference: the look judges the change, the next settled level
         * after it becomes A. A jump has held 20 s. */
        L = stable >= DN_STABLE_N || why[0] == 'j' ? s : -1.0f; rise = 0; fell = 0;
        Prg = why[0] == 'c' ? Crg : -1.0f; Pbg = Cbg;
        if (dn_irprobe(dn->irprobe_cmd, 0) == 0) {
            ir_fails = 0;
            st = S_LOOK; due = now + DN_PROBE_SETTLE_S * 1000; s = -1.0f; stable = 0;
            goto out;
        }
        dn_light_on(dn->irprobe_cmd, 1);
        if (++ir_fails >= DN_IR_MAX_FAILS) g_ir_unusable = 1;
        /* no look possible: ask the day pipeline like a camera without an
         * illuminator, not 45 min later */
        if (!locked){ L = s; goto check; }
        st = S_NIGHT; look_at = now + look_ms;
        goto out;
    check:
        Prg = -1.0f; Lq = why[0] == 'b' ? (rm ? s : -1.0f) : L;
        if (why[0] != 'b' || cur != DN_DAY)
            dn_switch(DN_DAY, why, dn->switch_cmd, s, A, B);
        cur = DN_DAY; st = S_CHECK; mode_at = now; cycled = 0; fell = 0;
        due = now + DN_PROBE_SETTLE_S * 1000; s = -1.0f; stable = 0;
        verify_at = now + DN_VERIFY_MS;
        /* not at boot: running_mode is still the persisted guess */
        reassert_left = why[0] == 'b' ? 0 : DN_REASSERT_COUNT;
        reassert_at = why[0] == 'b' ? 0 : now + DN_REASSERT_MS;
        goto out;
    night:
        early_at = st == S_DAY ? now + SD_EARLY_MS : irp ? 0 : now + SD_EARLY_AGAIN_MS;
        dn_switch(DN_NIGHT, g_why, dn->switch_cmd, s, A, B);
        cur = st = DN_NIGHT; mode_at = now; hold = rise = 0; s = -1.0f; stable = 0; cycled = 0;
        quiet = 0;   /* the idle linger counts from this night entry, not the last one */
        c_gap = SD_COLOR_GAP_MS;
        /* a check without a fresh look learns B from the same scene, soon */
        A = L; a_by = 0; look_at = now + (B == 0.0f ? DN_REF_DELAY_S * 1000LL : look_ms);
        verify_at = now + DN_VERIFY_MS;
        reassert_left = DN_REASSERT_COUNT; reassert_at = now + DN_REASSERT_MS;

    out:
        if (st != S_NIGHT && st != S_LOOK) g_probe_req = 0;
        if (st != S_NIGHT || cycled) {
            rg = Crg = -1.0f; chold = 0; cdev = -1.0f;
            c_from = now + DN_PROBE_SETTLE_S * 1000;
            ubar = -1.0f;
        }
        dn_trace(dn, now, cur, &sm, s, A, B > 0.0f ? B : dn->day_gain, due, look_at, -1.0f, -1.0f);
        dn_status_update(sm.bright, sm.gain, sm.d, luma, cur, A,
                         ubar > 0.0f ? ubar : B > 0.0f ? B : dn->day_gain, desync);
    wait:
        sd_idle_status(dn, irp, idle, quiet, now);
        sd_color_status(dn, irp, c_fails, cdev);
        dn_hist_tick(&sm, luma, cur, dn->history_s);
        if (idle) ms_stopgate_wait_kick(&g_gate, dn->interval_ms > 0 ? dn->interval_ms : 2000);
        else ms_stopgate_wait(&g_gate, dn->interval_ms > 0 ? dn->interval_ms : 2000);
    }
    if (st == S_LOOK) {
        char cmd[sizeof g_cfg.daynight.irprobe_cmd];
        config_str_lock();
        memcpy(cmd, g_cfg.daynight.irprobe_cmd, sizeof cmd);
        config_str_unlock();
        dn_light_on(cmd, 1);
    }
    LOGI(MOD, "detection thread stopped");
    return NULL;
}

void daynight_start(void)
{
    if (g_started) return;
    ms_stopgate_init(&g_gate);
    if (ms_thread_create(&g_thr, MS_STACK_UTIL, dn_thread, NULL) != 0) {
        LOGW(MOD, "cannot start detection thread");
        return;
    }
    g_started = 1;
}

/* a hook is bounded (10 s), a kernel oops in a proc read is not */
void daynight_check_alive(void)
{
    static int said;
    int t = __atomic_load_n(&g_tick_s, __ATOMIC_RELAXED);
    if (!g_started || !t || said) return;
    config_str_lock();
    int lim = g_cfg.daynight.interval_ms / 100;
    config_str_unlock();
    if (lim < 60) lim = 60;
    int idle = (int)(ms_now_us() / 1000000) - t;
    if (idle > lim) {
        said = 1;
        LOGE(MOD, "detection thread silent for %d s - day/night does not switch", idle);
    }
}

void daynight_stop(void)
{
    if (!g_started) return;
    __atomic_store_n(&g_dni_armed, 0, __ATOMIC_RELEASE);
    ms_stopgate_stop(&g_gate);
    pthread_join(g_thr, NULL);
    g_started = 0;
}

/* see daynight.h: latest measurement for GET /control */
void daynight_get_status(int *enabled, int *mode,
                         float *brightness, float *total_gain, float *exposure,
                         float *ae_luma, float *night_ref, float *probe_bar,
                         int *isp_desync)
{
    pthread_mutex_lock(&g_st_mu);
    float b  = g_st_brightness;
    float tg = g_st_gain;
    float ex = g_st_exposure;
    float lu = g_st_luma;
    int   m  = g_st_mode;
    float rf = g_st_ref;
    float pb = g_st_bar;
    int   ds = g_st_desync;
    pthread_mutex_unlock(&g_st_mu);
    /* F-03: running_mode/daynight.enabled are live-mutable via /control -
     * snapshot under the config string lock instead of reading lock-free. */
    int running_mode, dn_enabled;
    config_str_lock();
    running_mode = g_cfg.image.running_mode;
    dn_enabled   = g_cfg.daynight.enabled;
    config_str_unlock();
    if (m == DN_UNKNOWN)   /* manual mode / before the first auto switch */
        m = running_mode ? DN_NIGHT : DN_DAY;
    if (enabled)    *enabled    = dn_enabled ? 1 : 0;
    if (mode)       *mode       = m;
    if (brightness) *brightness = b;
    if (total_gain) *total_gain = tg;
    if (exposure)   *exposure   = ex;
    if (ae_luma)    *ae_luma    = lu;
    if (night_ref)  *night_ref  = rf;
    if (probe_bar)  *probe_bar  = pb;
    if (isp_desync) *isp_desync = ds;
}

const char *daynight_color_state(float *dev)
{
    static const char *const n[] = { "off", "on", "unavailable" };
    pthread_mutex_lock(&g_st_mu);
    int c = g_st_color;
    if (dev) *dev = g_st_color_dev;
    pthread_mutex_unlock(&g_st_mu);
    return n[c];
}

void daynight_ir_idle_status(dn_ir_idle_status *o)
{
    pthread_mutex_lock(&g_st_mu);
    *o = g_st_idle;
    pthread_mutex_unlock(&g_st_mu);
    config_str_lock();
    o->cfg = g_cfg.daynight.ir_idle_off ? 1 : 0;
    config_str_unlock();
}

/* see daynight.h: today's computed sunrise/sunset for the configured
 * lat/long+offsets, as local "HH:MM" strings (for the WebUI readout). */
int daynight_sun_status(char *sr_hhmm, char *ss_hhmm, size_t cap)
{
    /* F-03: sun_latitude/longitude are floats (can tear on MIPS if the compiler
     * splits the load) and the offsets are live-mutable via /control - snapshot
     * all four under the config string lock instead of reading lock-free. */
    float lat, lon; int sr_off, ss_off;
    config_str_lock();
    lat    = g_cfg.daynight.sun_latitude;
    lon    = g_cfg.daynight.sun_longitude;
    sr_off = g_cfg.daynight.sun_sunrise_offset_min;
    ss_off = g_cfg.daynight.sun_sunset_offset_min;
    config_str_unlock();
    time_t now = time(NULL), sr, ss;
    int r = dn_sun_times(lat, lon, now, &sr, &ss);
    if (r != 0) {                       /* polar day/night: no rise/set today */
        if (sr_hhmm && cap) snprintf(sr_hhmm, cap, "%s", "--:--");
        if (ss_hhmm && cap) snprintf(ss_hhmm, cap, "%s", "--:--");
        return 0;
    }
    sr += (time_t)sr_off * 60;
    ss += (time_t)ss_off * 60;
    struct tm lt;
    if (sr_hhmm && cap) { localtime_r(&sr, &lt); snprintf(sr_hhmm, cap, "%02d:%02d", lt.tm_hour, lt.tm_min); }
    if (ss_hhmm && cap) { localtime_r(&ss, &lt); snprintf(ss_hhmm, cap, "%02d:%02d", lt.tm_hour, lt.tm_min); }
    return 1;
}

#else /* !USE_DAYNIGHT */

/* stub so control.c always links: no detection thread -> auto is off, no
 * measurement -> everything unknown, mode from the persisted/live ISP mode */
void daynight_get_status(int *enabled, int *mode,
                         float *brightness, float *total_gain, float *exposure,
                         float *ae_luma, float *night_ref, float *probe_bar,
                         int *isp_desync)
{
    if (enabled) *enabled = 0;
    if (mode){          /* F-03: live-mutable, read under the config string lock */
        config_str_lock();
        int rm = g_cfg.image.running_mode;
        config_str_unlock();
        *mode = rm ? 1 : 0;
    }
    if (brightness) *brightness = -1.0f;
    if (total_gain) *total_gain = -1.0f;
    if (exposure)   *exposure   = -1.0f;
    if (ae_luma)    *ae_luma    = -1.0f;
    if (night_ref)  *night_ref  = -1.0f;
    if (probe_bar)  *probe_bar  = -1.0f;
    if (isp_desync) *isp_desync = -1;
}

int daynight_sun_status(char *sr_hhmm, char *ss_hhmm, size_t cap)
{
    if (sr_hhmm && cap) snprintf(sr_hhmm, cap, "%s", "--:--");
    if (ss_hhmm && cap) snprintf(ss_hhmm, cap, "%s", "--:--");
    return 0;
}

/* no detection thread to arm a probe on */
int daynight_request_probe(void) { return -1; }
void daynight_hold(int on) { (void)on; }

const char *daynight_color_state(float *dev)
{
    if (dev) *dev = -1.0f;
    return "unavailable";
}

void daynight_watch_kick(void) {}

void daynight_ir_idle_status(dn_ir_idle_status *o)
{
    config_str_lock();
    int cfg = g_cfg.daynight.ir_idle_off ? 1 : 0;
    config_str_unlock();
    *o = (dn_ir_idle_status){ cfg, 0, 0, 0, 0, "disabled" };
}

#endif /* USE_DAYNIGHT */
