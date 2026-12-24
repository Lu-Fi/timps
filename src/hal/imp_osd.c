/* imp_osd.c - on-screen display via IMP_OSD.
 * One OSD group per video stream, each with up to MS_MAX_OSD overlays (TEXT or
 * BGRA LOGO) from that stream's OWN item set (cfg->osd.items[stream][..]), so
 * main and sub stream carry independent overlays. Items are placed by x/y
 * (0=center, +from left/top, -from right/resolution) and re-rendered only when
 * their expanded value changes. Region handles never collide between streams:
 * every enabled item gets its own IMP_OSD_CreateRgn handle, registered only
 * into its stream's group. Compiled for target only (-DHAL_INGENIC). */
#include "imp_osd.h"
#include "osd_text.h"
#include "osd_vars.h"
#include "msttf.h"
#include "../util.h"
#ifdef HAL_INGENIC
#include "../hub.h"
#include "../log.h"
#include <imp/imp_osd.h>
#include <imp/imp_system.h>
#include <pthread.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>
#if defined(PLATFORM_T23) || defined(PLATFORM_T32) || defined(PLATFORM_T33)
#include <imp/imp_isp.h>
#include <imp/imp_framesource.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#define OSD_ISP 1
#endif

#define MOD "OSD"

/* vendor 2.x (T32/T33): gAlphaEn=1 means global alpha only, the pixel alpha
 * is ignored and text gets opaque boxes (openimp#1224); gAlphaEn=0 is pixel
 * alpha only (T32: odd fgAlhpa = x 1; T33 ignores it), so the transparency
 * goes into the pixels */
#if defined(PLATFORM_T32) || defined(PLATFORM_T33)
#define OSD_PIXEL_ALPHA 1
#endif

#if defined(OSD_ISP) || defined(OSD_PIXEL_ALPHA)
static void osd_fold_alpha(uint8_t *b, int w, int h, int alpha)
{
    if (alpha < 255)
        for (size_t i = 3; i < (size_t)w * h * 4; i += 4)
            b[i] = (uint8_t)(b[i] * alpha / 255);
}
#endif

static void osd_grp_alpha(IMPOSDGrpRgnAttr *g, int transparency)
{
#ifdef OSD_PIXEL_ALPHA
    (void)transparency;
    g->gAlphaEn = 0; g->fgAlhpa = 255;
#else
    g->gAlphaEn = 1; g->fgAlhpa = (uint8_t)transparency;
#endif
}

/* M9: depth of the retired-buffer ring. One retained buffer was not always
 * enough: under load SetRgnAttr can swap in a new picture while the hardware
 * is still compositing a frame that references the buffer retired TWO updates
 * ago - freeing that one on the very next update was a latent use-after-free.
 * Keep the last few instead (bounded; freed oldest-first). */
#define MS_OSD_RETIRE 3

typedef struct {
    int         rgn;         /* IMP region handle, -1 = unused */
    int         is_text;
    int         item;        /* index into cfg->osd.items[stream] */
    uint8_t    *buf;         /* current BGRA buffer */
    uint8_t    *retired[MS_OSD_RETIRE]; /* previously active buffers, newest
                              * first, freed oldest-first on later updates:
                              * OSD_REG_PIC keeps a pointer and the hardware
                              * may still read them for in-flight frames */
    msttf_font *font;        /* per-item font, or shared */
    char        last[256];   /* last rendered text (change detection) */
    char        failed[256]; /* text whose render was discarded ... */
    int64_t     fail_until;  /* ... and until when not to retry it */
    int64_t     warn_us;     /* last oversize WARN (rate limit) */
    int         ix, iy, iw, ih; /* ISP OSD: placement now shown, iw 0 = none */
} osd_region;

typedef struct {
    int         used;
    int         si;          /* video stream index (owns items[si][..]) */
    int         grp;         /* OSD group number */
    int         width, height;
    osd_region  r[MS_MAX_OSD];
    int         pr_rgn[MS_MAX_PRIVACY]; /* privacy cover region handles, -1 unused */
    int         isp;         /* drawn by the ISP OSD (direct mode), not IMP_OSD */
} osd_stream;

static osd_stream       g_os[MS_MAX_VSTREAM];
static const ms_config *g_hcfg;
static msttf_font       g_shared; static int g_shared_ok;
static ms_stopgate      g_gate;   static pthread_t g_thr;
#ifdef OSD_ISP
static int g_isp_armed, g_isp_due;   /* re-send after the first chn0 frame */
/* also 2 s after chn0 starts: with fs_keepalive chn0 runs from boot without
 * a consumer, so the first snapshot would otherwise be the trigger frame */
static int64_t g_isp_arm_us;
static void isp_redraw(int masks);
#endif
static int              g_started;   /* P-02: gate replaces the old volatile run flag */

/* Region access is serialized against the updater thread: live control
 * (imp_osd_apply, HTTP thread) and imp_osd_refresh_now() (HAL activation
 * path, also without USE_CONTROL) touch the regions too. */
static pthread_mutex_t  g_osd_lock = PTHREAD_MUTEX_INITIALIZER;
#define OSD_LOCK()   pthread_mutex_lock(&g_osd_lock)
#define OSD_UNLOCK() pthread_mutex_unlock(&g_osd_lock)

/* position a w x h region in a W x H frame using the old-streamer convention:
 * x/y > 0 : from the left/top edge
 * x/y < 0 : from the right/bottom edge
 * x/y == 0: centered on that axis */
static void resolve_pos(int W, int H, int w, int h, int x, int y, int *ox, int *oy)
{
    /* 64-bit: x/y come from /control, and an overflowing x+w>W check would
     * hand the SDK a rectangle past the frame buffer */
    long long px = (x>0) ? x : (x<0 ? (long long)W-w+x : ((long long)W-w)/2);
    long long py = (y>0) ? y : (y<0 ? (long long)H-h+y : ((long long)H-h)/2);
    if (px<0) px=0;
    if (py<0) py=0;
    if (px+w>W) px = (W-w>0) ? (W-w) : 0;
    if (py+h>H) py = (H-h>0) ? (H-h) : 0;
    *ox=(int)px; *oy=(int)py;
}

/* per-path font cache (L7): items configured with the same font_path (e.g.
 * every OSD item on a stream pointed at the operator's chosen TTF) used to
 * each malloc+parse+keep their own full in-RAM copy of the identical file.
 * Share one loaded msttf_font per distinct path instead, refcounted so it's
 * released once the last item referencing it is torn down (imp_osd_stop).
 * Sized to the theoretical worst case (every item on every stream using a
 * distinct path) so the cache can never be "full" in practice; a full cache
 * falls back to the pre-existing behaviour (use the shared default font),
 * same as any other font-load failure. */
#define MS_FONT_CACHE_MAX (MS_MAX_VSTREAM*MS_MAX_OSD)
typedef struct {
    char        path[128];
    msttf_font  font;
    int         refcount;   /* 0 = free slot */
} font_cache_entry;
static font_cache_entry g_font_cache[MS_FONT_CACHE_MAX];

static msttf_font *font_cache_get(const char *path)
{
    int free_slot=-1;
    for (int i=0;i<MS_FONT_CACHE_MAX;i++){
        font_cache_entry *e=&g_font_cache[i];
        if (e->refcount>0 && !strcmp(e->path,path)){
            e->refcount++;
            return &e->font;
        }
        if (free_slot<0 && e->refcount==0) free_slot=i;
    }
    if (free_slot<0) return NULL;
    font_cache_entry *e=&g_font_cache[free_slot];
    if (msttf_load(&e->font, path)!=0) return NULL;
    snprintf(e->path, sizeof e->path, "%s", path);
    e->refcount=1;
    return &e->font;
}

static void font_cache_put(msttf_font *f)
{
    for (int i=0;i<MS_FONT_CACHE_MAX;i++){
        font_cache_entry *e=&g_font_cache[i];
        if (&e->font==f){
            if (--e->refcount<=0){
                msttf_free(&e->font);
                e->path[0]=0;
                e->refcount=0;
            }
            return;
        }
    }
}

static uint8_t *load_bgra(const char *path, int w, int h)
{
    if (w<=0||h<=0) return NULL;
    FILE *f=ms_fopen_regular(path); if(!f) return NULL;
    size_t need=(size_t)w*h*4;
    uint8_t *b=malloc(need);
    if (b && fread(b,1,need,f)!=need){ free(b); b=NULL; }
    fclose(f);
    return b;
}

/* MS_OSD_TEST_STATIC=1: freezes every text region after its very first
 * render (never re-rasterizes again, even if the expanded text keeps
 * changing) - used to isolate the software rasterizer's own CPU cost from
 * the driver/hardware-side per-frame OSD compositing cost. Compare CPU load
 * across three runs: OSD off entirely / OSD on normally / OSD on with this
 * set. If "static" tracks close to "off", the rasterizer (msttf_render /
 * osd_text_render, ~1x/s) is the cost; if it tracks close to "normal", the
 * per-frame compositing is the cost. TEST-ONLY KNOB - remove once done. */
static int osd_test_static_mode(void)
{
    static int v=-1;
    if (v<0){
        v = getenv("MS_OSD_TEST_STATIC") ? 1 : 0;
        if (v) LOGI(MOD,"MS_OSD_TEST_STATIC=1: OSD text frozen after first render (CPU test mode)");
    }
    return v;
}

/* Is stream s ACTUALLY running rotated right now (7th site of the
 * raw-config-vs-post-refusal-effective bug fixed at 6 other sites in
 * hub_get_video_params()'s callers - see hub.h). g_cfg_boot.video[s->si].rotation
 * is only the REQUESTED rotation (A2: restart-only, boot snapshot); a 90/270
 * request can be REFUSED at start (T23 SW-rotate / T31 FS-rotate safe-envelope
 * check, hal_ingenic.c ing_start()), in which case the stream comes up on the
 * normal bound path UNROTATED while g_cfg_boot still shows the original
 * 90/270. Ask the hub for the dims the HAL is ACTUALLY running (post-refusal)
 * and compare against the raw configured (unrotated) dims: swapped => rotation
 * genuinely applied, unswapped despite a 90/270 request => refused. Falls back
 * to the raw config-based (pre-refusal) computation only if the hub hasn't
 * been populated yet for this stream. Since ing_start() now calls
 * hub_set_video_params(i,...) for a stream BEFORE imp_osd_setup(i,...) - i.e.
 * before that stream's first OSD text/logo/cover render - this fallback
 * should never actually fire for the boot-time render either; it remains only
 * as the same defensive belt-and-braces as the other 6 sites (e.g. a future
 * caller of osd_rotated() reached from somewhere other than ing_start's normal
 * per-stream bring-up). */
static int osd_rotated(const osd_stream *s)
{
    const ms_vstream_cfg *v = &g_cfg_boot.video[s->si];
    if (v->rotation != 90 && v->rotation != 270) return 0;   /* never requested */
    int ew, eh;
    if (!hub_get_video_params(s->si, NULL, &ew, &eh, NULL))
        ms_vstream_eff_dims(v, &ew, &eh);   /* hub not up yet: pre-refusal fallback */
    return (ew == v->height && eh == v->width);   /* swapped vs raw = applied */
}

/* OpenIMP (the open libimp replacement) exports OpenIMP_P0_GetState on every
 * SoC it targets; the vendor libimp does not. Weak, so the vendor library
 * simply leaves it NULL and nothing needs libdl or a build flag. */
extern void OpenIMP_P0_GetState(void) __attribute__((weak));
static int libimp_is_openimp(void)
{
    return &OpenIMP_P0_GetState != NULL;
}

/* The top-band restriction on a rotated stream exists only because the VENDOR
 * libimp range-checks OSD/privacy rects against the pre-rotation picHeight
 * (see osd_rot_place). OpenIMP stores the region and draws after rotation,
 * clipping against the rotated frame, so there the whole frame is usable. */
static int osd_band_limited(const osd_stream *s)
{
    return osd_rotated(s) && !libimp_is_openimp();
}

/* The IPU OSD compositor on these SoCs wants EVEN region dimensions: an odd
 * width or height makes the per-frame OSD composite pass fail ("ipu: error ipu
 * start ret=-1") on a 90/270-rotated frame and poisons the WHOLE group pass
 * (one bad region blanks every overlay). prudynt guards this by rounding text
 * width up to even (OSD.cpp:259). Round BOTH w and h up to even by padding with
 * transparent pixels. Called on the rotated path only. */
static void osd_even_pad(uint8_t **bgra, int *w, int *h)
{
    if (!*bgra) return;
    int ow=*w, oh=*h;
    int nw=(ow+1)&~1, nh=(oh+1)&~1;
    if (nw==ow && nh==oh) return;
    uint8_t *nb = calloc((size_t)nw*nh, 4);
    if (!nb) return;                       /* keep the odd bitmap rather than lose it */
    for (int y=0; y<oh; y++)
        memcpy(nb + (size_t)y*nw*4, *bgra + (size_t)y*ow*4, (size_t)ow*4);
    free(*bgra); *bgra = nb; *w = nw; *h = nh;
}

/* Rotated-stream OSD placement (T31 OSD-on-rotation fix, see
 * docs/T31-OSD-rotation-handoff.md). KEY on-device finding: libimp composites
 * the OSD UPRIGHT in portrait space (the frame rotation does NOT rotate the
 * overlay), but range-checks the rect against the PRE-rotation LANDSCAPE dims
 * (w,h)=(picWidth,picHeight) (logcat: osd_draw_cover_pic rejects p0(594,1240)
 * against (1280,704) "keep within picture range"). So the usable OSD area on a
 * 704x1280 rotated portrait is the TOP band of height = picHeight = s->width
 * (=704); a region with y+h beyond that is rejected (invisible + a per-frame
 * IPU error). Raising picHeight to 1280 lifts the check but corrupts the video
 * buffer (proven). So keep the overlay upright and CLAMP it into the top band,
 * even-aligning the origin. Non-rotated = pure identity (unchanged). */
static void osd_rot_place(osd_stream *s, int Px, int Py,
                          uint8_t **bgra, int *w, int *h, int *ox, int *oy)
{
    (void)bgra;
    *ox = Px; *oy = Py;
    /* osd_rotated(): NOT just "was 90/270 requested" (g_cfg_boot, A2 restart-
     * only) - a request can be REFUSED at start (T23 SW-rotate / T31 FS-rotate
     * safe envelope), in which case the stream runs UNROTATED and this clamp
     * must be an identity, not a top-band clamp against the wrong axis. */
    if (!osd_rotated(s)) return;             /* non-rotated: identity (unchanged) */
    if (osd_band_limited(s)) {               /* vendor libimp only, see osd_band_limited */
        int cap = s->width;                  /* = picHeight = OSD y range limit */
        if (*oy + *h > cap) *oy = (cap - *h > 0) ? cap - *h : 0;
    }
    if (*ox < 0) *ox = 0;
    if (*oy < 0) *oy = 0;
    *ox &= ~1; *oy &= ~1;                     /* IPU wants even origin on rotated composite */
}

/* M9: rotate a freshly-applied buffer into the retired ring. The oldest
 * retained buffer (replaced MS_OSD_RETIRE updates ago) can no longer be
 * referenced by any in-flight frame -> free it; everything newer is kept. */
static void osd_retire(osd_region *rg, uint8_t *newbuf)
{
    free(rg->retired[MS_OSD_RETIRE-1]);
    for (int ri=MS_OSD_RETIRE-1; ri>0; ri--) rg->retired[ri]=rg->retired[ri-1];
    rg->retired[0] = rg->buf;
    rg->buf = newbuf;
}

static void osd_text_failed(osd_region *rg, const char *txt, int64_t until)
{
    snprintf(rg->failed, sizeof rg->failed, "%s", txt);
    rg->fail_until = until;
}

#ifdef OSD_ISP
/* Direct mode (T23/T32/T33): the main stream goes ISP -> IVDC -> encoder and
 * its frames never sit in memory, so the IPU/CPU OSD cannot draw on them. The
 * vendor draws there with the ISP OSD (SDK sample-OSD-Treble.c), and so
 * does timps (Lu-Fi/openimp#808, #1227). The T23 vendor ko has no sysfs
 * parameter; libimp asks the IVDC device. */
#if defined(PLATFORM_T32) || defined(PLATFORM_T33)
extern int IMP_FrameSource_GetDirectMode(int *direct_mode) __attribute__((weak));
static int isp_direct_mode(void)
{
    int v = 0;
    if (!IMP_FrameSource_GetDirectMode || IMP_FrameSource_GetDirectMode(&v) != 0) return 0;
    return v > 0;
}
#define isp_mask(m) IMP_ISP_Tuning_SetMaskBlock(IMPVI_MAIN, (m))
#else
#define isp_mask(m) IMP_ISP_Tuning_SetMaskBlock(m)
static int isp_direct_mode(void)
{
    int v = -1;
    FILE *f = fopen("/sys/module/tx_isp_t23/parameters/direct_mode", "r");
    if (f){ if (fscanf(f, "%d", &v) != 1) v = -1; fclose(f); }
    if (v < 0){
        int fd = open("/dev/misc-ivdc", O_RDWR);
        if (fd >= 0){
            int d = 0;
            if (ioctl(fd, 0xc004543f, &d) == 0) v = d;
            close(fd);
        }
    }
    return v > 0;
}
#endif

/* Measured on the QC3 (openimp#808): an ISP hflip mirrors the ISP OSD
 * picture and its position, vflip leaves it alone, masks keep their place.
 * T32/T33 do not mirror it (openimp#1227). */
static void isp_hflip(const osd_stream *s, uint8_t *b, int w, int h, int *x)
{
#if defined(PLATFORM_T32) || defined(PLATFORM_T33)
    (void)s; (void)b; (void)w; (void)h; (void)x;
    return;
#endif
    config_str_lock();
    int hf = g_hcfg->image.hflip;
    config_str_unlock();
    if (!hf) return;
    *x = s->width - *x - w;
    for (int r = 0; r < h; r++){
        uint32_t *row = (uint32_t *)(b + (size_t)r * w * 4);
        for (int i = 0, j = w - 1; i < j; i++, j--){ uint32_t t = row[i]; row[i] = row[j]; row[j] = t; }
    }
}

extern int IMP_OSD_UpdateRgnAttrData_ISP(int chn, int handle, IMPIspOsdAttrAsm *attr);
extern int IMP_OSD_Init_ISP(void) __attribute__((weak));

/* The vendor OSDInit always runs IMP_OSD_Init_ISP; OpenIMP on T23 does not
 * (openimp#808), so CreateOsdRgn fails there until it is called once. */
static int isp_create_rgn(void)
{
    int h = IMP_ISP_Tuning_CreateOsdRgn(0, NULL);
    if (h < 0 && IMP_OSD_Init_ISP && IMP_OSD_Init_ISP() == 0)
        h = IMP_ISP_Tuning_CreateOsdRgn(0, NULL);
    return h;
}

/* The ISP copies the picture into its own memory: b is freed here. */
static void isp_pic(osd_stream *s, osd_region *rg, uint8_t *b, int w, int h,
                    int x, int y, int alpha)
{
    osd_fold_alpha(b, w, h, alpha);
    isp_hflip(s, b, w, h, &x);
    IMPIspOsdAttrAsm a; memset(&a, 0, sizeof a);
    a.type = ISP_OSD_REG_PIC;
#if defined(PLATFORM_T32) || defined(PLATFORM_T33)
    a.stsinglepicAttr.chnOSDAttr.osd_group = rg->rgn >= 4;   /* pinum 0-3 / 4-7 */
#else
    a.stsinglepicAttr.chx = 0;
    a.stsinglepicAttr.sensornum = 0;
#endif
    a.stsinglepicAttr.chnOSDAttr.osd_type = IMP_ISP_PIC_ARGB_8888;
    a.stsinglepicAttr.chnOSDAttr.osd_argb_type = IMP_ISP_ARGB_TYPE_BGRA;
    a.stsinglepicAttr.chnOSDAttr.osd_pixel_alpha_disable = IMPISP_TUNING_OPS_MODE_DISABLE;
    a.stsinglepicAttr.pic.pinum = (uint8_t)rg->rgn;
    a.stsinglepicAttr.pic.osd_enable = 1;
    a.stsinglepicAttr.pic.osd_left = (uint16_t)x;
    a.stsinglepicAttr.pic.osd_top = (uint16_t)y;
    a.stsinglepicAttr.pic.osd_width = (uint16_t)w;
    a.stsinglepicAttr.pic.osd_height = (uint16_t)h;
    a.stsinglepicAttr.pic.osd_image = (char *)b;
    a.stsinglepicAttr.pic.osd_stride = (uint16_t)(w * 4);
    /* same place and size: only the bytes change and the region stays
     * visible; SetOsdRgnAttr hides it until the next Show */
    int r;
    if (rg->iw == w && rg->ih == h && rg->ix == x && rg->iy == y)
        r = IMP_OSD_UpdateRgnAttrData_ISP(0, rg->rgn, &a);
    else {
        r = IMP_ISP_Tuning_SetOsdRgnAttr(0, rg->rgn, &a);
        if (r == 0) r = IMP_ISP_Tuning_ShowOsdRgn(0, rg->rgn, 1);
    }
    if (r == 0){ rg->ix = x; rg->iy = y; rg->iw = w; rg->ih = h; }
    else {
        rg->iw = 0;
        LOGW(MOD, "ISP OSD item %d (%dx%d at %d,%d) not shown", rg->item, w, h, x, y);
    }
    free(b);
}
#endif

static void refresh_text(osd_stream *s, osd_region *rg)
{
    if (osd_test_static_mode() && rg->buf) return;  /* test mode: only the very first render counts */
    /* M10: EVERY field of the item is runtime-mutable via /control (which
     * applies changes under the config string lock) - snapshot the whole item
     * once, then work from the snapshot, so one render never mixes e.g. a new
     * font_size with an old x/y or outline (previously only ->text was
     * snapshotted and the numeric fields were read lock-free mid-update). */
    ms_osd_item it;
    config_str_lock();
    it = g_hcfg->osd.items[s->si][rg->item];
    config_str_unlock();
    /* runtime-disabled via /control: nothing to draw. Checked HERE, off the
     * under-lock snapshot, so the updater loop (osd_thread) never has to read
     * .enabled lock-free - that plain-int read raced the /control writer (C11
     * UB), same class as audio.mute. */
    if (!it.enabled) return;
    char txt[256];
    osd_expand(it.text, txt, sizeof txt);
    if (strcmp(txt, rg->last)==0) return;               /* unchanged: skip render */
    /* L-3: rg->last is latched only AFTER a successful apply (below). A
     * discarded one latches rg->failed instead, or the same failure re-ran
     * the full raster and its WARN every tick; imp_osd_apply() clears both,
     * so fixing font_size still re-renders on the next tick. */
    int64_t now = ms_now_us();
    if (strcmp(txt, rg->failed)==0 && now < rg->fail_until) return;

    /* font_size is an ABSOLUTE pixel height, per stream (osd0.* / osd1.* ...).
     * No auto-scaling: sub-stream OSD used to be shrunk by stream_height/1080,
     * which made it tiny/illegible; since OSD is configured per stream you set
     * the size you want directly. Just a small sanity floor. */
    int fs = it.font_size;
    if (fs < 8) fs = 8;

    int rotated = osd_rotated(s);   /* requested AND actually applied (not refused) */
    int banded = osd_band_limited(s);
    int hlim = banded ? s->width : s->height;
    uint8_t *bgra=NULL; int w,h;
    if (rg->font){
        /* measure first: an oversize text would rasterize (and dilate) a
         * canvas up to 4096 px wide only to be discarded below */
        msttf_measure(rg->font, txt, fs, it.outline, it.outline_color, &w, &h);
        if (rotated) h += h & 1;
        if (w <= s->width && h <= hlim &&
            msttf_render(rg->font, txt, fs, it.color, 0x00000000,
                         it.outline, it.outline_color, &bgra,&w,&h)!=0){
            osd_text_failed(rg, txt, now + 10*1000000LL);   /* OOM: retry later */
            return;
        }
    } else {
        int scale=fs/16; if(scale<1)scale=1;
        if (osd_text_render(txt, scale, it.color, 0x00000000,
                            it.outline, it.outline_color, &bgra,&w,&h)!=0){
            osd_text_failed(rg, txt, now + 10*1000000LL);
            return;
        }
    }
    if (bgra && (rotated || s->isp)) osd_even_pad(&bgra, &w, &h);   /* even dims: rotated IPU-OSD path, ISP OSD */
    /* H5: a bitmap larger than the frame cannot be composited safely -
     * resolve_pos() clamps the origin to 0 but the far edge (x+w-1) would
     * still land outside the frame, and on several T-SoCs IMP_OSD then
     * writes past the frame buffer. Mirror setup_cover(): discard. On a rotated
     * stream the usable OSD height is only the top picHeight band (= s->width);
     * a taller bitmap can't be clamped in and would re-trigger the libimp
     * range-check IPU error every frame, so discard it there too. */
    if (!bgra || w > s->width || h > hlim){
        if (now - rg->warn_us >= 60*1000000LL) {
            rg->warn_us = now;
            LOGW(MOD,"osd stream %d item %d: rendered %dx%d exceeds usable %dx%d%s - "
                     "skipped (reduce font_size/text length)",
                 s->si, rg->item, w, h, s->width, hlim,
                 banded?" (rotated: OSD limited to top band)":"");
        }
        free(bgra);
        osd_text_failed(rg, txt, INT64_MAX);   /* deterministic: until the text/config changes */
        return;
    }
    int Px,Py; resolve_pos(s->width, s->height, w, h, it.x, it.y, &Px,&Py);
    int x=Px, y=Py;
    osd_rot_place(s, Px, Py, &bgra, &w, &h, &x, &y);   /* rotated: clamp into top band + even origin */
    LOGD(MOD,"osd s%d i%d TEXT portrait(%d,%d) -> place(%d,%d)-(%d,%d) %dx%d",
         s->si, rg->item, Px, Py, x, y, x+w-1, y+h-1, w, h);
#ifdef OSD_ISP
    if (s->isp){
        isp_pic(s, rg, bgra, w, h, x, y, it.transparency);
        strncpy(rg->last, txt, sizeof rg->last - 1); rg->last[sizeof rg->last - 1]=0;
        return;
    }
#endif
    IMPOSDRgnAttr a; memset(&a,0,sizeof a);
    a.type=OSD_REG_PIC;
    a.rect.p0.x=x; a.rect.p0.y=y; a.rect.p1.x=x+w-1; a.rect.p1.y=y+h-1;
    a.fmt=PIX_FMT_BGRA;
#ifdef OSD_PIXEL_ALPHA
    osd_fold_alpha(bgra, w, h, it.transparency);
#endif
    a.data.picData.pData=bgra;
    if (IMP_OSD_SetRgnAttr(rg->rgn, &a) != 0){
        static ms_ratelog rl = MS_RATELOG_INIT;
        unsigned muted;
        if (ms_ratelog_due(&rl, &muted))
            LOGW(MOD,"osd s%d i%d: IMP_OSD_SetRgnAttr failed - keeping the previous picture (+%u)",
                 s->si, rg->item, muted);
        free(bgra);   /* libimp still shows rg->buf, which stays */
        osd_text_failed(rg, txt, now + 10*1000000LL);
        return;
    }
    strncpy(rg->last, txt, sizeof rg->last - 1); rg->last[sizeof rg->last - 1]=0;  /* L-3 */
    osd_retire(rg, bgra);   /* keep replaced buffers alive for in-flight frames */
}

static void setup_logo(osd_stream *s, osd_region *rg)
{
    /* M10: same whole-item snapshot as refresh_text (logo_path/logo_w/logo_h/
     * x/y are runtime-mutable via /control) */
    ms_osd_item it;
    config_str_lock();
    it = g_hcfg->osd.items[s->si][rg->item];
    config_str_unlock();
    /* H5: a logo larger than the frame would place its far edge outside the
     * frame (SDK-dependent OOB in compositing) - discard, like setup_cover. On
     * a rotated stream the usable height is only the top picHeight band
     * (= s->width), else it re-triggers the per-frame range-check IPU error. */
    int lrot = osd_rotated(s);   /* requested AND actually applied (not refused) */
    int lband = osd_band_limited(s);
    int lhlim = lband ? s->width : s->height;
    if (it.logo_w > s->width || it.logo_h > lhlim){
        LOGW(MOD,"logo %s (%dx%d) exceeds usable %dx%d%s - skipped",
             it.logo_path, it.logo_w, it.logo_h, s->width, lhlim,
             lband?" (rotated: OSD limited to top band)":"");
        return;
    }
    uint8_t *b=load_bgra(it.logo_path, it.logo_w, it.logo_h);
    if (!b){ LOGW(MOD,"logo %s (%dx%d) not loaded", it.logo_path, it.logo_w, it.logo_h); return; }
    int lw=it.logo_w, lh=it.logo_h;
    if (lrot || s->isp) osd_even_pad(&b, &lw, &lh);   /* even dims: rotated IPU-OSD path, ISP OSD */
    int Px,Py; resolve_pos(s->width, s->height, lw, lh, it.x, it.y, &Px,&Py);
    int x=Px, y=Py;
    osd_rot_place(s, Px, Py, &b, &lw, &lh, &x, &y);   /* rotated: clamp into top band + even origin */
    LOGD(MOD,"osd s%d i%d LOGO portrait(%d,%d) -> place(%d,%d)-(%d,%d) %dx%d",
         s->si, rg->item, Px, Py, x, y, x+lw-1, y+lh-1, lw, lh);
#ifdef OSD_ISP
    if (s->isp){ isp_pic(s, rg, b, lw, lh, x, y, it.transparency); return; }
#endif
    IMPOSDRgnAttr a; memset(&a,0,sizeof a);
    a.type=OSD_REG_PIC;
    a.rect.p0.x=x; a.rect.p0.y=y; a.rect.p1.x=x+lw-1; a.rect.p1.y=y+lh-1;
    a.fmt=PIX_FMT_BGRA;
#ifdef OSD_PIXEL_ALPHA
    osd_fold_alpha(b, lw, lh, it.transparency);
#endif
    a.data.picData.pData=b;
    if (IMP_OSD_SetRgnAttr(rg->rgn, &a) != 0){
        LOGW(MOD,"osd s%d i%d: IMP_OSD_SetRgnAttr failed - keeping the previous picture", s->si, rg->item);
        free(b);
        return;
    }
    osd_retire(rg, b);   /* keep replaced buffers alive for in-flight frames */
}

/* (Re)apply one privacy cover region (a solid filled rectangle) on a stream.
 * The region handle must already be created+registered. x/y/w/h are clamped to
 * the frame; a zero/empty rect or a disabled region is simply hidden.
 * NOTE: the IMP cover API varies slightly between SDK versions - this uses the
 * common form (OSD_REG_COVER + IMPOSDRgnAttr.data.coverData.color, 0xAARRGGBB).
 * If a build fails here, check <imp/imp_osd.h> for the exact coverData layout. */
static void setup_cover(osd_stream *s, int n)
{
    int rgn = s->pr_rgn[n];
    if (rgn < 0) return;
    ms_privacy_region pr;
    config_str_lock();          /* POST-able: one consistent rectangle */
    pr = g_hcfg->privacy[s->si][n];
    config_str_unlock();
    const ms_privacy_region *p=&pr;
    int W=s->width, H=s->height;
    int x=p->x, y=p->y, w=p->w, h=p->h;
    if (x<0) x=0; if (y<0) y=0;
    if (x>W) x=W; if (y>H) y=H;
    if (w>0 && (long long)x+w>W) w=W-x;
    if (h>0 && (long long)y+h>H) h=H-y;
    /* even-align origin+size ONLY on the rotated IPU-OSD path (non-rotated
     * privacy behaves exactly as before); a solid cover taller than the top
     * picHeight band (= s->width) is shortened to fit rather than flooding the
     * range-check IPU error (osd_rot_place then clamps its y into the band). */
    if (osd_rotated(s)){   /* requested AND actually applied (not refused) */
        if (osd_band_limited(s) && h > s->width) h = s->width;
        x&=~1; y&=~1; w&=~1; h&=~1;
    }
#ifdef OSD_ISP
    if (s->isp){
        IMPISPMaskBlockAttr m; memset(&m, 0, sizeof m);
        m.chx = 0; m.pinum = (uint8_t)n;
        m.mask_en = p->enabled && w > 0 && h > 0;
        m.mask_pos_left = (uint16_t)x; m.mask_pos_top = (uint16_t)y;
        m.mask_width = (uint16_t)(w > 0 ? w : 0); m.mask_height = (uint16_t)(h > 0 ? h : 0);
        m.mask_type = IMPISP_MASK_TYPE_RGB;
        m.mask_value.argb.r_value = (uint8_t)(p->color >> 16);
        m.mask_value.argb.g_value = (uint8_t)(p->color >> 8);
        m.mask_value.argb.b_value = (uint8_t)p->color;
        if (isp_mask(&m) != 0)
            LOGW(MOD, "ISP mask %d on stream 0 not applied", n);
        return;
    }
#endif
    if (!p->enabled || w<=0 || h<=0){
        IMP_OSD_ShowRgn(rgn, s->grp, 0);
        return;
    }
    int ox=x, oy=y; uint8_t *nobmp=NULL;
    osd_rot_place(s, x, y, &nobmp, &w, &h, &ox, &oy);   /* rotated: clamp into top band */
    LOGD(MOD,"privacy s%d n%d COVER portrait(%d,%d) -> place(%d,%d)-(%d,%d) %dx%d",
         s->si, n, x, y, ox, oy, ox+w-1, oy+h-1, w, h);
    IMPOSDRgnAttr a; memset(&a,0,sizeof a);
    a.type=OSD_REG_COVER;
    a.rect.p0.x=ox; a.rect.p0.y=oy; a.rect.p1.x=ox+w-1; a.rect.p1.y=oy+h-1;
    a.fmt=PIX_FMT_BGRA;
    a.data.coverData.color = p->color;      /* 0xAARRGGBB fill */
    IMP_OSD_SetRgnAttr(rgn, &a);
    IMPOSDGrpRgnAttr g; memset(&g,0,sizeof g);
    g.show=1; g.gAlphaEn=1; g.fgAlhpa=(uint8_t)((p->color>>24)&0xFF);
    IMP_OSD_SetGrpRgnAttr(rgn, s->grp, &g);
    IMP_OSD_ShowRgn(rgn, s->grp, 1);
}

int imp_osd_setup(const ms_config *cfg, int stream_idx, int width, int height)
{
    g_hcfg = cfg;
    msttf_set_ss(cfg->osd.supersample);        /* global TTF rasterizer AA quality */
    msttf_set_hinting(cfg->osd.hinting);       /* opt-in geometric autohint, default off */
    if (stream_idx<0 || stream_idx>=MS_MAX_VSTREAM) return -1;

    /* the OSD group is also the carrier for privacy cover masks, so build it
     * when EITHER OSD text/logo overlays OR any privacy region is wanted */
    int want_priv=0;
    for (int i=0;i<MS_MAX_PRIVACY;i++)
        if (cfg->privacy[stream_idx][i].enabled) want_priv=1;
    if (!cfg->osd.enabled && !want_priv) return -1;

    if (cfg->osd.enabled && !g_shared_ok){
        if (cfg->osd.font_path[0] && msttf_load(&g_shared,cfg->osd.font_path)==0){
            g_shared_ok=1; LOGI(MOD,"OSD TrueType font %s",cfg->osd.font_path);
        } else LOGI(MOD,"OSD embedded bitmap font");
    }

    osd_stream *s=&g_os[stream_idx];
    s->used=1; s->si=stream_idx; s->grp=stream_idx; s->width=width; s->height=height;
    for (int i=0;i<MS_MAX_OSD;i++) s->r[i].rgn=-1;
    for (int i=0;i<MS_MAX_PRIVACY;i++) s->pr_rgn[i]=-1;
    /* libimp range-checks OSD coords against the PRE-rotation (landscape) dims,
     * so on a NON-square 90/270-rotated stream overlays only fit the top
     * `width` (=picHeight) px of the taller portrait frame; lower ones are
     * clamped up (osd_rot_place). Warn once so the operator isn't surprised. */
    {
        int rot = g_cfg_boot.video[stream_idx].rotation;   /* A2: restart-only, use boot snapshot */
        if ((rot==90 || rot==270) && height > width && !libimp_is_openimp())
            LOGW(MOD,"stream %d rotated %d: OSD/privacy limited to the top "
                     "%d px of %dx%d", stream_idx, rot, width, width, height);
    }

    s->isp = 0;
#ifdef OSD_ISP
    if (stream_idx == 0 && !osd_rotated(s) && isp_direct_mode()){
        s->isp = 1;
        LOGI(MOD,"stream 0: direct mode, overlays and privacy masks drawn by the ISP OSD");
        __atomic_store_n(&g_isp_armed, 1, __ATOMIC_RELAXED);
        __atomic_store_n(&g_isp_arm_us, ms_now_us(), __ATOMIC_RELAXED);
    }
#endif

    if (IMP_OSD_CreateGroup(s->grp)<0){ LOGE(MOD,"CreateGroup %d failed",s->grp); s->used=0; return -1; }

    int active=0;
    if (cfg->osd.enabled)
    for (int i=0;i<MS_MAX_OSD;i++){
        const ms_osd_item *it=&cfg->osd.items[stream_idx][i];
        if (!it->enabled) continue;
        osd_region *rg=&s->r[i];
        rg->item=i; rg->last[0]=0; rg->failed[0]=0; rg->warn_us=0; rg->iw=0;
#ifdef OSD_ISP
        rg->rgn = s->isp ? isp_create_rgn() : IMP_OSD_CreateRgn(NULL);
#else
        rg->rgn=IMP_OSD_CreateRgn(NULL);
#endif
        /* Finding 5: CreateRgn returns <0 on failure (reachable via OSD region-
         * pool exhaustion, osd_pool_size). Skip the rest of this region's setup
         * rather than issuing Register/SetGrpRgnAttr/SetRgnAttr/ShowRgn against a
         * -1 handle; rg->rgn stays negative and the later apply/teardown loops
         * already guard on rgn<0. */
        if (rg->rgn<0){
            LOGE(MOD,"osd stream %d item %d: CreateRgn failed (region pool exhausted?)",
                 stream_idx, i);
            continue;
        }
        /* A failed register/attr leaves an invisible region that every later
         * refresh keeps drawing into for nothing - silent missing OSD with no
         * hint where it went. Cheap to say out loud, once per region. */
        if (!s->isp){
        if (IMP_OSD_RegisterRgn(rg->rgn, s->grp, NULL) != 0)
            LOGW(MOD,"IMP_OSD_RegisterRgn(rgn%d,grp%d) failed - this overlay "
                     "will stay invisible", rg->rgn, s->grp);
        IMPOSDGrpRgnAttr g; memset(&g,0,sizeof g);
        g.show=1; osd_grp_alpha(&g, it->transparency);
        if (IMP_OSD_SetGrpRgnAttr(rg->rgn, s->grp, &g) != 0)
            LOGW(MOD,"IMP_OSD_SetGrpRgnAttr(rgn%d,grp%d) failed - overlay may "
                     "render with wrong alpha or not at all", rg->rgn, s->grp);
        }
        rg->is_text=(it->type==MS_OSD_TEXT);
        if (rg->is_text){
            if (it->font_path[0]){
                msttf_font *pf=font_cache_get(it->font_path);
                rg->font = pf ? pf : (g_shared_ok?&g_shared:NULL);
            } else rg->font=g_shared_ok?&g_shared:NULL;
            refresh_text(s,rg);
        } else {
            setup_logo(s,rg);
        }
        active++;
    }

    /* privacy cover masks: pre-create ALL region handles (hidden if disabled)
     * so masks can be toggled/moved LIVE without a restart, as long as the
     * group exists (OSD or privacy was on at startup) */
    int priv=0;
    for (int n=0;n<MS_MAX_PRIVACY;n++){
        if (s->isp){            /* ISP mask block n, no IMP region */
            s->pr_rgn[n]=n;
            setup_cover(s, n);
            if (cfg->privacy[stream_idx][n].enabled) priv++;
            continue;
        }
        s->pr_rgn[n]=IMP_OSD_CreateRgn(NULL);
        /* Finding 5: same as the overlay regions above - a failed CreateRgn
         * (<0, region-pool exhaustion) must not be Register/SetRgnAttr/Shown as a
         * -1 handle. Leave pr_rgn[n] negative (apply/teardown guard on it). */
        if (s->pr_rgn[n]<0){
            LOGE(MOD,"osd stream %d privacy %d: CreateRgn failed (region pool exhausted?)",
                 stream_idx, n);
            continue;
        }
        IMP_OSD_RegisterRgn(s->pr_rgn[n], s->grp, NULL);
        setup_cover(s, n);
        if (cfg->privacy[stream_idx][n].enabled) priv++;
    }

    IMP_OSD_Start(s->grp);
    LOGI(MOD,"OSD stream %d: %d overlay(s), %d privacy mask(s), group %d (%dx%d)",
         stream_idx, active, priv, s->grp, width, height);
    return s->grp;
}

/* OSD text only needs re-rendering while frames are actually encoded: any
 * video stream (or a JPEG encoder piggybacked on one) with subscribers. The
 * dedicated jpeg.* channel is not bound through OSD. With zero clients the
 * updater keeps sleeping - re-rasterizing the TTF timestamp every second on
 * every stream was pure idle CPU on the SoC. */
static int osd_needed(void)
{
    if (hub_video_subs() > 0) return 1;
    for (int i=0; i<MS_MAX_VSTREAM; i++)
        if (hub_active(HUB_JPEG_SRC_N(i))) return 1;
    return 0;
}

/* Re-render every text region. refresh_text() snapshots the item under
 * config_str_lock and skips disabled ones (was gated on a lock-free .enabled). */
static void osd_refresh_all(void)
{
    config_str_lock();
    int mon = g_hcfg->osd.monitor_stream;
    config_str_unlock();
    osd_vars_set_fps(hub_get_fps(mon));
    osd_vars_set_bitrate(hub_get_bitrate(mon));
    OSD_LOCK();
    for (int si=0; si<MS_MAX_VSTREAM; si++){
        if (!g_os[si].used) continue;
        for (int i=0;i<MS_MAX_OSD;i++)
            if (g_os[si].r[i].rgn>=0 && g_os[si].r[i].is_text)
                refresh_text(&g_os[si], &g_os[si].r[i]);
    }
    OSD_UNLOCK();
}

/* A source going idle -> active: the updater has been asleep since the last
 * consumer left, so the regions still show that moment (measured 3 h stale on
 * an idle camera, and the first /snapshot.jpg is taken before the updater's
 * next tick). Redraw once now, before the pipeline delivers its first frame.
 * Cheap and rare: only on the activation edge, never while streaming. */
void imp_osd_refresh_now(void)
{
    if (!g_started || !g_hcfg) return;
    osd_refresh_all();
}

static void *osd_thread(void *arg)
{
    (void)arg;
    int idle_cycles = 0;
    while (!ms_stopgate_stopped(&g_gate)){
#ifdef OSD_ISP
        if (__atomic_exchange_n(&g_isp_due, 0, __ATOMIC_RELAXED)){
            isp_redraw(1);
            LOGI(MOD, "stream 0: ISP OSD regions re-sent after the first frame");
        }
        int64_t at = __atomic_load_n(&g_isp_arm_us, __ATOMIC_RELAXED);
        if (at && ms_now_us() - at >= 2000000 &&
            __atomic_exchange_n(&g_isp_arm_us, 0, __ATOMIC_RELAXED)){
            isp_redraw(1);
            LOGI(MOD, "stream 0: ISP OSD regions re-sent 2 s after channel 0 start");
        }
#endif
        int need = osd_needed();
        if (need){
            idle_cycles = 0;
            osd_refresh_all();
        } else if (++idle_cycles == 2){
            /* L16: 'retired' (the BGRA buffer replaced by the last update) is
             * normally only freed on the NEXT refresh_text()/setup_logo(),
             * so it sits there holding RAM for as long as a stream stays
             * idle (no more updates = never freed). After ~2s idle (well
             * past any frame that could still be in flight referencing it,
             * same reasoning as the double-buffering itself) it's safe to
             * release it outright; it gets naturally replaced again the next
             * time this item re-renders. */
            OSD_LOCK();
            for (int si=0; si<MS_MAX_VSTREAM; si++){
                if (!g_os[si].used) continue;
                for (int i=0;i<MS_MAX_OSD;i++){
                    osd_region *rg=&g_os[si].r[i];
                    if (rg->rgn<0) continue;
                    for (int ri=0;ri<MS_OSD_RETIRE;ri++){
                        free(rg->retired[ri]); rg->retired[ri]=NULL;
                    }
                }
            }
            OSD_UNLOCK();
        }
        /* P-02: one stop-aware wait per ~1 s refresh interval instead of ten
         * 100 ms slices (10 wakeups/s -> 1/s, whether idle or active); stop
         * wakes it immediately for a prompt join. Trade-off vs the old slice
         * loop: a client connecting to a previously-idle stream now sees the
         * timestamp refreshed within ~1 s instead of ~100 ms (cosmetic; the
         * first frame's overlay may lag real time by up to a second). Kept a
         * plain stop-gate rather than wiring hub_set_activity_cb to wake on
         * connect: that couples the OSD updater into the HAL on-demand path
         * (both untestable in `make sim`) for only that sub-second nicety. */
        (void)need;
        if (ms_stopgate_wait(&g_gate, 1000)) break;
    }
    return NULL;
}

void imp_osd_start_updater(void)
{
    if (!g_hcfg || !g_hcfg->osd.enabled || g_started) return;
    ms_stopgate_init(&g_gate); g_started=1;
    if (ms_thread_create(&g_thr,MS_STACK_STREAM,osd_thread,NULL)!=0){
        g_started=0;                 /* imp_osd_stop must not join a non-thread */
        /* Finding 5: every sibling (record.c/timelapse.c/imp_motion.c) LOGEs
         * this failure; this one didn't - overlays rendered once at setup and
         * then froze (timestamps never updated) with zero log output and no
         * status field exposing updater liveness. */
        LOGE(MOD,"osd updater thread create failed - overlays will not update");
    }
}

#ifdef USE_CONTROL
/* Live re-apply of one osd item (g_cfg->osd.items[stream][item] was already
 * updated by /control) on ONE stream (or all streams for stream<0, the legacy
 * shared osdN.* keys): visibility via ShowRgn/group attr, position/text/color/
 * size/outline by invalidating the render cache and re-rendering, logos by
 * reloading. Limitation: an item that was disabled at startup has no region
 * (regions are only created in imp_osd_setup) - enabling it live is refused
 * and takes effect after a restart. */
void imp_osd_apply(int stream, int item)
{
    if (!g_hcfg || item<0 || item>=MS_MAX_OSD) return;
    if (stream>=MS_MAX_VSTREAM) return;
    OSD_LOCK();
    for (int si=0; si<MS_MAX_VSTREAM; si++){
        if (stream>=0 && si!=stream) continue;
        osd_stream *s=&g_os[si];
        if (!s->used) continue;
        ms_osd_item itc;
        config_str_lock();      /* every item field is POST-able */
        itc = g_hcfg->osd.items[si][item];
        config_str_unlock();
        const ms_osd_item *it=&itc;
        osd_region *rg=&s->r[item];
        if (rg->rgn<0){
            if (it->enabled)
                LOGW(MOD,"osd item %d: no region on stream %d (disabled at "
                         "startup) - enable persisted, applies on restart",
                     item, si);
            continue;
        }
#ifdef OSD_ISP
        if (s->isp){
            IMP_ISP_Tuning_ShowOsdRgn(0, rg->rgn, 0);   /* a re-render shows it again */
            rg->iw = 0;
        } else
#endif
        {
        IMPOSDGrpRgnAttr g; memset(&g,0,sizeof g);
        g.show=it->enabled?1:0; osd_grp_alpha(&g, it->transparency);
        IMP_OSD_SetGrpRgnAttr(rg->rgn, s->grp, &g);
        IMP_OSD_ShowRgn(rg->rgn, s->grp, it->enabled?1:0);
        }
        LOGI(MOD,"osd stream %d item %d re-applied (enabled=%d x=%d y=%d "
                 "outline=%d)", si, item, it->enabled, it->x, it->y,
             it->outline);
        if (!it->enabled) continue;
        if (rg->is_text){
            rg->last[0]=0;              /* invalidate -> full re-render */
            rg->failed[0]=0;
            refresh_text(s, rg);
        } else {
            setup_logo(s, rg);          /* reload + reposition (retires old buf) */
        }
    }
    OSD_UNLOCK();
}

/* Live re-apply of one privacy cover region (g_cfg->privacy[stream][item] was
 * already updated by /control): enable/disable, move, resize, recolor. Regions
 * are pre-created in imp_osd_setup, so this works without a restart AS LONG AS
 * the group exists (OSD or at least one privacy region was on at startup). If
 * OSD and all privacy were off at startup there is no group/region - the change
 * persists and applies on the next restart. */
void imp_osd_privacy_apply(int stream, int item)
{
    if (!g_hcfg || item<0 || item>=MS_MAX_PRIVACY) return;
    if (stream<0 || stream>=MS_MAX_VSTREAM) return;
    OSD_LOCK();
    osd_stream *s=&g_os[stream];
    if (s->used){
        if (s->pr_rgn[item] < 0){
            config_str_lock();
            int pen = g_hcfg->privacy[stream][item].enabled;
            config_str_unlock();
            if (pen)
                LOGW(MOD,"privacy %d: no region on stream %d (OSD+privacy off at "
                         "startup) - persisted, applies on restart", item, stream);
        } else {
            setup_cover(s, item);
            LOGI(MOD,"privacy stream %d region %d re-applied", stream, item);
        }
    }
    OSD_UNLOCK();
}

/* B3: /control caps honesty - lets control.c report privacy.available=1 only
 * when a group actually exists to apply masks onto (see imp_osd.h). Locked:
 * a live streamer restart tears groups down while /control keeps serving. */
int imp_osd_group_active(int stream)
{
    int on;
    if (stream<0 || stream>=MS_MAX_VSTREAM) return 0;
    OSD_LOCK();
    on = g_os[stream].used ? 1 : 0;
    OSD_UNLOCK();
    return on;
}
#endif /* USE_CONTROL */

#ifdef OSD_ISP
static void isp_redraw(int masks)
{
    if (!g_hcfg) return;
    OSD_LOCK();
    osd_stream *s = &g_os[0];
    if (s->used && s->isp){
        for (int i = 0; i < MS_MAX_OSD; i++){
            osd_region *rg = &s->r[i];
            if (rg->rgn < 0) continue;
            rg->iw = 0; rg->last[0] = 0; rg->failed[0] = 0;
            if (rg->is_text) refresh_text(s, rg); else setup_logo(s, rg);
        }
        if (masks)
            for (int n = 0; n < MS_MAX_PRIVACY; n++)
                if (s->pr_rgn[n] >= 0) setup_cover(s, n);
    }
    OSD_UNLOCK();
}
#endif

void imp_osd_flip_changed(void)
{
#ifdef OSD_ISP
    isp_redraw(0);
#endif
}

void imp_osd_isp_rearm(void)
{
#ifdef OSD_ISP
    if (g_os[0].isp){
        __atomic_store_n(&g_isp_armed, 1, __ATOMIC_RELAXED);
        __atomic_store_n(&g_isp_arm_us, ms_now_us(), __ATOMIC_RELAXED);
    }
#endif
}

void imp_osd_isp_frame(void)
{
#ifdef OSD_ISP
    if (__atomic_load_n(&g_isp_armed, __ATOMIC_RELAXED) &&
        __atomic_exchange_n(&g_isp_armed, 0, __ATOMIC_RELAXED))
        __atomic_store_n(&g_isp_due, 1, __ATOMIC_RELAXED);
#endif
}

void imp_osd_stop(void)
{
    if (g_started){ ms_stopgate_stop(&g_gate); pthread_join(g_thr,NULL); g_started=0; }
    OSD_LOCK();                     /* schliesst /control-Leser (imp_osd_group_active) aus */
    for (int si=0; si<MS_MAX_VSTREAM; si++){
        osd_stream *s=&g_os[si];
        if (!s->used) continue;
        for (int i=0;i<MS_MAX_OSD;i++){
            osd_region *rg=&s->r[i];
            if (rg->rgn<0) continue;
#ifdef OSD_ISP
            if (s->isp){
                IMP_ISP_Tuning_ShowOsdRgn(0, rg->rgn, 0);
                IMP_ISP_Tuning_DestroyOsdRgn(0, rg->rgn);
            } else
#endif
            {
            IMP_OSD_ShowRgn(rg->rgn, s->grp, 0);
            IMP_OSD_UnRegisterRgn(rg->rgn, s->grp);
            IMP_OSD_DestroyRgn(rg->rgn);
            }
            free(rg->buf); rg->buf=NULL;
            for (int ri=0;ri<MS_OSD_RETIRE;ri++){
                free(rg->retired[ri]); rg->retired[ri]=NULL;
            }
            if (rg->font && rg->font!=&g_shared) font_cache_put(rg->font);
            rg->font=NULL;
            rg->rgn=-1;
        }
        for (int n=0;n<MS_MAX_PRIVACY;n++){
            if (s->pr_rgn[n]<0) continue;
#ifdef OSD_ISP
            if (s->isp){
                IMPISPMaskBlockAttr m; memset(&m, 0, sizeof m);
                m.chx = 0; m.pinum = (uint8_t)n;
                isp_mask(&m);
                s->pr_rgn[n]=-1;
                continue;
            }
#endif
            IMP_OSD_ShowRgn(s->pr_rgn[n], s->grp, 0);
            IMP_OSD_UnRegisterRgn(s->pr_rgn[n], s->grp);
            IMP_OSD_DestroyRgn(s->pr_rgn[n]);
            s->pr_rgn[n]=-1;
        }
        IMP_OSD_DestroyGroup(s->grp);
        s->used=0;
    }
    OSD_UNLOCK();
    if (g_shared_ok){ msttf_free(&g_shared); g_shared_ok=0; }
}
#else
int  imp_osd_setup(const ms_config *cfg, int s, int w, int h){ (void)cfg;(void)s;(void)w;(void)h; return -1; }
void imp_osd_start_updater(void){}
void imp_osd_stop(void){}
void imp_osd_refresh_now(void){}
void imp_osd_flip_changed(void){}
void imp_osd_isp_rearm(void){}
void imp_osd_isp_frame(void){}
#ifdef USE_CONTROL
void imp_osd_apply(int stream, int item){ (void)stream; (void)item; }
void imp_osd_privacy_apply(int stream, int item){ (void)stream; (void)item; }
int  imp_osd_group_active(int stream){ (void)stream; return 0; }
#endif
#endif
