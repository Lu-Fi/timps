/* hal_sim.c - simulation backend for host (x86) testing.
 * Feeds Annex-B video, ADTS AAC and a JPEG file into the hub, paced in real
 * time, so the RTSP/HTTP/MJPEG paths can be validated without hardware.
 * Honors on-demand activation: a source only emits while it has consumers. */
#include "hal.h"
#include "../hub.h"
#include "../config.h"
#include "../log.h"
#include "../util.h"
#include "../codec/nal.h"
#include "../codec/aac.h"
#include "../rotate_caps.h"   /* ms_vstream_eff_dims (post-rotation dims) */
#include "fs_ref.h"          /* fs_keepalive_resolve */
#include "../daynight.h"     /* daynight_watch_kick (TIMPS_SIM_WATCH fixture) */
#include "roi_geom.h"
#include "../roi_caps.h"
#include "fs_rot_env.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>

#define MOD "HAL_SIM"

typedef struct {
    int          src, chn, fps, codec;
    char         path[256];
    pthread_t    thr;
    volatile int run, active;
} sim_vid;

typedef struct {
    int          samplerate;
    char         path[256];
    pthread_t    thr;
    volatile int run, active;
} sim_aud;

typedef struct {
    int          src, fps;   /* hub source: HUB_JPEG_SRC or HUB_JPEG_SRC_N(i) */
    char         path[256];
    pthread_t    thr;
    volatile int run, active;
} sim_jpeg;

static sim_vid  g_vid[MS_MAX_VSTREAM];
static sim_aud  g_aud;
/* [0] = dedicated jpeg.* channel, further slots = piggyback videoN.jpeg
 * sources - mirrors hal_ingenic's jchan layout so `make sim` exercises the
 * piggyback-JPEG hub paths too (all fed from the same sim.jpeg file) */
static sim_jpeg g_jpg[1+MS_MAX_VSTREAM];
static int      g_njpg;
static int      g_nvid;
static int64_t  g_epoch;

static uint8_t *read_file(const char *path, size_t *len)
{
    FILE *f=fopen(path,"rb"); if(!f) return NULL;
    fseek(f,0,SEEK_END); long n=ftell(f); fseek(f,0,SEEK_SET);
    uint8_t *b=malloc(n); if(!b){fclose(f);return NULL;}
    if (fread(b,1,n,f)!=(size_t)n){ free(b); fclose(f); return NULL; }
    fclose(f); *len=n; return b;
}

static int is_vcl(int codec, const uint8_t *nal)
{
    if (codec==MS_VC_H264){ int t=h264_nal_type(nal); return t>=1&&t<=5; }
    int t=h265_nal_type(nal); return t<=31;
}
static int is_key(int codec, const uint8_t *nal)
{
    if (codec==MS_VC_H264) return h264_nal_type(nal)==5;
    int t=h265_nal_type(nal); return t>=16&&t<=23;
}

static void wait_active(volatile int *active, volatile int *run)
{
    while (*run && !*active) usleep(50000);
}

#define SIM_AU_CAP (512*1024)

static void *vid_thread(void *arg)
{
    sim_vid *v=(sim_vid*)arg;
    size_t flen; uint8_t *file=read_file(v->path,&flen);
    if (!file){ LOGE(MOD,"cannot open sim video %s",v->path); return NULL; }
    LOGI(MOD,"sim video chn%d %s (%zu bytes) %dfps (on-demand)",v->chn,v->path,flen,v->fps);
    int64_t step=1000000/(v->fps?v->fps:25);

    /* host-only test code, but a 512KB array on a pthread stack is still
     * needless risk (default pthread stacks can be smaller than the main
     * thread's, and this was re-"declared" - i.e. its space claimed - on
     * every outer while-iteration). Heap-allocate once instead, matching
     * the heap-buffer pattern already used for the real per-stream AU/JPEG
     * buffers in hal_ingenic.c. */
    uint8_t *au = (uint8_t*)malloc(SIM_AU_CAP);
    if (!au){ LOGE(MOD,"no memory for sim AU buffer"); free(file); return NULL; }

    while (v->run) {
        wait_active(&v->active,&v->run);
        if (!v->run) break;
        int64_t next=ms_now_us();
        nal_iter it; nal_unit u; nal_iter_init(&it,file,flen);
        size_t aulen=0; int have_vcl=0, key=0;
        while (v->run && v->active && nal_iter_next(&it,&u)) {
            int vcl = is_vcl(v->codec,u.data);
            if (vcl && have_vcl) {
                int64_t now=ms_now_us();
                if (next>now){ usleep(next-now); now=ms_now_us(); }
                /* P-01: exercise the zero-second-copy publish path (hub_pkt_get
                 * + hub_publish_take + pool recycle). On hardware the producer
                 * assembles straight into the pooled buffer; here we keep the
                 * NAL-accumulating scratch and copy once into the pooled packet
                 * (host test build - the copy is irrelevant, the point is to
                 * run the real hub/pool code under `make sim`). */
                ms_pkt *pk = hub_pkt_get(v->src, aulen);
                if (pk){
                    memcpy(pk->data, au, aulen); pk->len = aulen;
                    hub_publish_take(v->src, pk, now-g_epoch, key, MS_MEDIA_VIDEO, now);
                }
                next+=step; aulen=0; have_vcl=0; key=0;
            }
            if (aulen+4+u.len < SIM_AU_CAP){
                au[aulen++]=0;au[aulen++]=0;au[aulen++]=0;au[aulen++]=1;
                memcpy(au+aulen,u.data,u.len); aulen+=u.len;
            }
            if (vcl){ have_vcl=1; if(is_key(v->codec,u.data)) key=1; }
        }
    }
    free(au);
    free(file);
    return NULL;
}

static void *aud_thread(void *arg)
{
    sim_aud *a=(sim_aud*)arg;
    size_t flen; uint8_t *file=read_file(a->path,&flen);
    if (!file){ LOGE(MOD,"cannot open sim audio %s",a->path); return NULL; }
    LOGI(MOD,"sim audio %s (%zu bytes) %dHz (on-demand)",a->path,flen,a->samplerate);
    int64_t step=1000000*1024/(a->samplerate?a->samplerate:16000);
    while (a->run) {
        wait_active(&a->active,&a->run);
        if (!a->run) break;
        int64_t next=ms_now_us(); size_t off=0;
        while (a->run && a->active && off+7<=flen) {
            if (file[off]!=0xFF||(file[off+1]&0xF0)!=0xF0){ off++; continue; }
            int fl=((file[off+3]&3)<<11)|(file[off+4]<<3)|(file[off+5]>>5);
            if (fl<7||off+fl>flen) break;
            int64_t now=ms_now_us();
            if (next>now){ usleep(next-now); now=ms_now_us(); }
            /* live mic mute (audio.mute via /control): keep pacing but do
             * not publish - mirrors the gate in hal_ingenic's audio_thread */
            if (!g_cfg.audio.mute)
                hub_publish(HUB_AUDIO_SRC,file+off,fl,now-g_epoch,0,MS_MEDIA_AUDIO,now);
            off+=fl; next+=step;
        }
    }
    free(file);
    return NULL;
}

static void *jpg_thread(void *arg)
{
    sim_jpeg *j=(sim_jpeg*)arg;
    size_t flen; uint8_t *file=read_file(j->path,&flen);
    if (!file){ LOGE(MOD,"cannot open sim jpeg %s",j->path); return NULL; }
    LOGI(MOD,"sim jpeg src%d %s (%zu bytes) %dfps (on-demand)",j->src,j->path,flen,j->fps);
    int64_t step=1000000/(j->fps?j->fps:5);
    while (j->run) {
        wait_active(&j->active,&j->run);
        if (!j->run) break;
        /* P-01: exercise the take path for JPEG sources too (see vid_thread). */
        ms_pkt *pk = hub_pkt_get(j->src, flen);
        if (pk){
            int64_t now = ms_now_us();
            memcpy(pk->data, file, flen); pk->len = flen;
            hub_publish_take(j->src, pk, now-g_epoch, 1, MS_MEDIA_JPEG, now);
        }
        usleep(step);
    }
    free(file);
    return NULL;
}

static void jpg_start(const char *path, int src, int fps)
{
    sim_jpeg *j=&g_jpg[g_njpg];
    j->src=src; j->fps=fps;
    strncpy(j->path,path,sizeof j->path-1);
    j->run=1; j->active=0;
    if (ms_thread_create(&j->thr,MS_STACK_STREAM,jpg_thread,j)==0) g_njpg++;
    else j->run=0;
}

/* test hook (scripts/test_http_sim.sh): TIMPS_SIM_CONTROL_HANG=<key>:<s>
 * blocks the /control apply of that key like a wedged libimp call */
static int sim_control(const char *key, const char *val)
{
    (void)val;
    const char *p = getenv("TIMPS_SIM_CONTROL_HANG");
    const char *c = p ? strchr(p, ':') : NULL;
    if (c && (size_t)(c - p) == strlen(key) && !strncmp(p, key, (size_t)(c - p)))
        sleep((unsigned)atoi(c + 1));
    return 0;
}

static int sim_init(const ms_config *cfg)
{
    (void)cfg;
    if (getenv("TIMPS_SIM_CONTROL_HANG")) hub_set_control_cb(sim_control);
    return 0;
}

static int sim_watch_count(void)
{
    const char *p = getenv("TIMPS_SIM_WATCH");
    FILE *f = p ? fopen(p, "r") : NULL;
    if (!f) return 0;
    int n = 0;
    if (fscanf(f, "%d", &n) != 1 || n < 0) n = 0;
    fclose(f);
    return n;
}

/* the fixture's consumers arrive like hub subscribers: with a kick */
static pthread_t    g_watch_thr;
static volatile int g_watch_run;
static void *watch_thread(void *arg)
{
    (void)arg;
    int last = 0;
    while (g_watch_run) {
        int n = sim_watch_count();
        if (n > last) daynight_watch_kick();
        last = n;
        usleep(2000);
    }
    return NULL;
}

/* -DSIM_ROT_ENV=FS_ROT_ENV_T1X makes the sim refuse rotations like that SoC */
static short g_rot_st[MS_MAX_VSTREAM];
int hal_rot_check(int si, const ms_vstream_cfg *v)
{
    (void)si;
#ifdef SIM_ROT_ENV
    static const fs_rot_env e = SIM_ROT_ENV;
    if (v->rotation == 90 || v->rotation == 270)
        return fs_rot_check(&e, v->imp_chn, v->width, v->height, v->fps);
#else
    (void)v;
#endif
    return 0;
}
int hal_rot_hw_ok(void) { return 1; }
static int g_sim_tp_mode;
static int64_t g_sim_tp_at;
int hal_tp_available(void) { return 1; }
int hal_tp_set(int mode, const hal_tp_params *p)
{
    (void)p;
    if (mode < 0 || mode > 5) return -1;
    g_sim_tp_mode = mode; g_sim_tp_at = ms_now_us();
    return 0;
}
int hal_tp_get(hal_tp_state *o)
{
    int64_t ms = (ms_now_us() - g_sim_tp_at) / 1000;
    o->mode = g_sim_tp_mode;
    o->frames = g_sim_tp_mode ? (uint64_t)(ms / 40) : 0;
    o->objects_shown = g_sim_tp_mode == 3 ? (uint64_t)(ms / 6000 + 1) : 0;
    o->objects_active = g_sim_tp_mode == 3 && ms % 6000 < 3000;
    o->obj_cell_x = 1; o->obj_cell_y = 1; o->scripted = 0;
    o->ae_hold = 1; o->awb_hold = 0;
    return 0;
}
int hal_tp_supported(int mode) { return mode >= 0 && mode <= 5; }
int hal_tp_sensor(char *name, size_t cap, const char **desc)
{
    if (name && cap) snprintf(name, cap, "%s", "simsensor");
    if (desc) *desc = "colour bars";
    return 0;
}
int hal_rot_state(int si)
{
    return (si >= 0 && si < MS_MAX_VSTREAM) ? g_rot_st[si] : 0;
}
const char *hal_rot_path(int si)
{
    if (si < 0 || si >= MS_MAX_VSTREAM || g_rot_st[si] || !g_cfg_boot.video[si].enabled)
        return "off";
    return g_cfg_boot.video[si].rotation ? "hw" : "off";
}

static int g_sim_keepalive;
static int sim_start(const ms_config *cfg)
{
    g_sim_keepalive = fs_keepalive_resolve(cfg->fs_keepalive, FS_KEEPALIVE_AUTO);
    if (getenv("TIMPS_SIM_WATCH")) {
        g_watch_run = 1;
        if (ms_thread_create(&g_watch_thr, MS_STACK_UTIL, watch_thread, NULL) != 0)
            g_watch_run = 0;
    }
    g_nvid=0; g_njpg=0; g_epoch=ms_now_us();
    memset(g_rot_st, 0, sizeof g_rot_st);
    for (int i=0;i<MS_MAX_VSTREAM;i++){
        if (!cfg->video[i].enabled) continue;
        ms_vstream_cfg lv = cfg->video[i];
        g_rot_st[i] = (short)hal_rot_check(i, &lv);
        if (g_rot_st[i]) lv.rotation = 0;
        const char *path = (i==0)?cfg->sim_video0:cfg->sim_video1;
        if (!path[0]) { LOGW(MOD,"sim.video%d not set, skipping",i); continue; }
        sim_vid *v=&g_vid[g_nvid];
        v->src=i; v->chn=i; v->fps=cfg->video[i].fps; v->codec=cfg->video[i].codec;
        strncpy(v->path,path,sizeof v->path-1);
        int ew, eh; ms_vstream_eff_dims(&lv, &ew, &eh);
        hub_set_video_params(i,cfg->video[i].codec,ew,eh,cfg->video[i].fps);
        v->run=1; v->active=0;
        /* Found by review: g_nvid used to be incremented unconditionally
         * (via &g_vid[g_nvid++] above) with the create's return value
         * ignored, unlike jpg_start()'s identical-shape loop just below -
         * sim_stop()'s join loop runs to g_nvid regardless of ->run, so a
         * failed create left a garbage pthread_t that pthread_join() would
         * later be called on. Mirror jpg_start(): only count this slot once
         * the thread actually exists. Host-only (make sim), never runs on
         * camera hardware. */
        if (ms_thread_create(&v->thr,MS_STACK_STREAM,vid_thread,v)==0) g_nvid++;
        else v->run=0;
    }
    if (cfg->audio.enabled && cfg->sim_audio[0]) {
        /* G.711 (PCMA/PCMU) is always 8 kHz - mirror hal_ingenic's pinning so
         * a sim config of pcmu+16000 cannot advertise 16 kHz while RTSP tags
         * the stream as PCMU/8000 */
        int asr = cfg->audio.samplerate;
        if (cfg->audio.codec==MS_AC_PCMA || cfg->audio.codec==MS_AC_PCMU) asr = 8000;
        /* mirror hal_ingenic's channel rule: 2 = simulated stereo (dual-mono),
         * AAC only - G.711 has no standard stereo payload and stays mono */
        int ach = (cfg->audio.channels==2 || cfg->audio.force_stereo) ? 2 : 1;
        if (cfg->audio.codec!=MS_AC_AAC) ach = 1;
        hub_set_audio_params(cfg->audio.codec,asr,ach);
        strncpy(g_aud.path,cfg->sim_audio,sizeof g_aud.path-1);
        g_aud.samplerate=asr; g_aud.run=1; g_aud.active=0;
        /* Found by review: same unchecked create as g_vid above; sim_stop()
         * already guards this one on ->run (`if (g_aud.run)`), so clearing
         * it on failure is the whole fix here. */
        if (ms_thread_create(&g_aud.thr,MS_STACK_STREAM,aud_thread,&g_aud)!=0)
            g_aud.run=0;
        /* audio.codec2 = pcmu: advertise the second G.711 source like
         * hal_ingenic, so WebRTC answer negotiation runs on the host too (no
         * packets are published on it) */
        if (g_aud.run && cfg->audio.codec2==MS_AC_PCMU &&
            cfg->audio.codec!=MS_AC_PCMU && cfg->audio.codec!=MS_AC_PCMA)
            hub_set_audio2_params(MS_AC_PCMU,8000,1);
    }
    if (cfg->jpeg.enabled && cfg->sim_jpeg[0])
        jpg_start(cfg->sim_jpeg, HUB_JPEG_SRC, cfg->jpeg.fps);
    /* piggyback JPEG (videoN.jpeg = true): feature-parity with hal_ingenic's
     * per-stream JPEG encoders so the HUB_JPEG_SRC_N paths (MJPEG/snapshot
     * per stream) are exercised in `make sim` too */
    for (int i=0;i<MS_MAX_VSTREAM;i++){
        if (!cfg->video[i].enabled || !cfg->video[i].jpeg_enabled) continue;
        if (!cfg->sim_jpeg[0]){ LOGW(MOD,"video%d.jpeg set but sim.jpeg missing",i); continue; }
        jpg_start(cfg->sim_jpeg, HUB_JPEG_SRC_N(i),
                  cfg->video[i].jpeg_fps>0?cfg->video[i].jpeg_fps:5);
    }
    return 0;
}

static void sim_request_idr(int src){ (void)src; }

static void sim_set_active(int src, int on)
{
    LOGI(MOD,"source %d -> %s", src, on?"ACTIVE":"idle");
    if (src==HUB_AUDIO_SRC){ g_aud.active=on; return; }
    if (src>=HUB_JPEG_SRC && src<HUB_JPEG_SRC+HUB_NJPEG){
        for (int i=0;i<g_njpg;i++) if (g_jpg[i].src==src){ g_jpg[i].active=on; break; }
        return;
    }
    for (int i=0;i<g_nvid;i++) if (g_vid[i].src==src){ g_vid[i].active=on; return; }
}

static void sim_stop(void)
{
    for (int i=0;i<g_nvid;i++){ g_vid[i].run=0; pthread_join(g_vid[i].thr,NULL); }
    if (g_aud.run){ g_aud.run=0; pthread_join(g_aud.thr,NULL); }
    for (int i=0;i<g_njpg;i++){ g_jpg[i].run=0; pthread_join(g_jpg[i].thr,NULL); }
    g_njpg=0;
    if (g_watch_run){ g_watch_run=0; pthread_join(g_watch_thr,NULL); }
}

static const hal_backend g_sim = {
    .name="sim", .init=sim_init, .start=sim_start,
    .request_idr=sim_request_idr, .set_active=sim_set_active, .stop=sim_stop
};

const hal_backend *hal_get(void){ return &g_sim; }
int hal_fs_keepalive(void){ return g_sim_keepalive; }
int hal_image_pinned(void) { return sim_watch_count(); }

/* no ISP on the host: daynight uses its proc-scrape / brightness fallback */
int hal_isp_total_gain(uint32_t *gain){ (void)gain; return -1; }
int hal_isp_wb_gains(int *rgain, int *bgain){ (void)rgain; (void)bgain; return -1; }
int hal_isp_ae_luma(uint32_t *luma){ (void)luma; return -1; }
/* dn-replay fixture (t20_dump): "it it_max line_us", GetExpr's three fields */
int hal_isp_exposure(hal_isp_expo *out)
{
    const char *p = getenv("TIMPS_SIM_EXPR");
    FILE *f = (p && out) ? fopen(p, "r") : NULL;
    if (!f) return -1;
    unsigned v[3];
    int n = fscanf(f, "%u %u %u", &v[0], &v[1], &v[2]);
    fclose(f);
    if (n != 3) return -1;
    memset(out, 0, sizeof *out);
    out->it_lines = v[0]; out->it_max_lines = v[1]; out->line_us = v[2];
    return 0;
}
/* dn-replay fixture: "rg bg" of the picture the harness serves */
int hal_isp_awb_ratio(uint32_t *rg, uint32_t *bg)
{
    const char *p = getenv("TIMPS_SIM_AWB");
    FILE *f = p ? fopen(p, "r") : NULL;
    if (!f) return -1;
    int n = fscanf(f, "%u %u", rg, bg);
    fclose(f);
    return n == 2 ? 0 : -1;
}
/* dn-replay fixture: "it it_min it_max again again_max total_log2_q16" */
int hal_isp_ae_info(hal_isp_ae *out)
{
    const char *p = getenv("TIMPS_SIM_AE_INFO");
    FILE *f = (p && out) ? fopen(p, "r") : NULL;
    if (!f) return -1;
    unsigned v[6];
    int n = fscanf(f, "%u %u %u %u %u %u", &v[0],&v[1],&v[2],&v[3],&v[4],&v[5]);
    fclose(f);
    if (n != 6 || v[4] < 1024) return -1;
    out->it = v[0]; out->it_min = v[1]; out->it_max = v[2];
    out->again = v[3]; out->again_max = v[4]; out->total_log2_q16 = v[5];
    return 0;
}
/* ROI/FrontCrop: nothing is applied on the host; the states run the same
 * validation the target does so a QA run can see a refusal */
int hal_roi_tier(void){ return ROI_TIER; }
int hal_fcrop_tier(void){ return FCROP_TIER; }
int hal_fcrop_live(void){ return FCROP_LIVE; }
const char *hal_roi_state(int si)
{
    if (si < 0 || si >= MS_MAX_VSTREAM) return roi_state_name(ROI_ST_OFF);
    const ms_vstream_cfg *v = &g_cfg_boot.video[si];
    return roi_state_name(roi_stream_state(v->enabled, v->codec == MS_VC_H265,
                                           v->rotation));
}
void hal_sensor_size(int *w, int *h)
{
    *w = g_cfg_boot.sensor.width  > 0 ? g_cfg_boot.sensor.width  : g_cfg_boot.video[0].width;
    *h = g_cfg_boot.sensor.height > 0 ? g_cfg_boot.sensor.height : g_cfg_boot.video[0].height;
}
const char *hal_fcrop_state(void)
{
    int sw, sh, en, x, y, w, h;
    hal_sensor_size(&sw, &sh);
    config_str_lock();
    en = g_cfg.image.fcrop_enable; x = g_cfg.image.fcrop_x; y = g_cfg.image.fcrop_y;
    w = g_cfg.image.fcrop_w; h = g_cfg.image.fcrop_h;
    config_str_unlock();
    ms_fcrop_api a;
    if (!en) return "off";
    return fcrop_fit(x, y, w, h, sw, sh, &a) == GEOM_REJECT ? "rejected" : "on";
}

unsigned hal_roi_rejected(int si)
{
    if (si < 0 || si >= MS_MAX_VSTREAM) return 0;
    const ms_vstream_cfg *v = &g_cfg_boot.video[si];
    unsigned m = 0;
    for (int n = 0; n < MS_MAX_ROI; n++) {
        const ms_roi_region *r = &g_cfg.roi[si][n];
        ms_roi_api a;
        if (r->enabled && roi_geom(r->x, r->y, r->w, r->h, v->width, v->height, &a) == GEOM_REJECT)
            m |= 1u << n;
    }
    return m;
}
void hal_fcrop_limits(hal_fcrop_lim *o)
{
    int sw, sh;
    hal_sensor_size(&sw, &sh);
    memset(o, 0, sizeof *o);
    o->upscale_pct = o->upscale_max = -1;
    o->min_w = o->min_h = FCROP_MIN;
    for (int i = 0; i < MS_MAX_VSTREAM; i++)
        if (g_cfg_boot.video[i].enabled) o->zoomable |= 1u << i;
    if (!strcmp(hal_fcrop_state(), "on")) o->zoomed = o->zoomable;
    o->zoom_max_x100 = fcrop_zoom_x100(sw, sh, o->min_w, o->min_h);
}

/* no encoder telemetry on the host sim: caller omits the stats object */
int hal_enc_stats(int enc_chn, hal_enc_stat *out){ (void)enc_chn; (void)out; return -1; }
int hal_enc_rc_read(int enc_chn, hal_enc_rc *out){ (void)enc_chn; (void)out; return -1; }
int hal_enc_capped_rc(void) { return 1; }
int hal_jpeg_reuse(unsigned *reused, unsigned *skipped)
{
    if (reused) *reused = 0;
    if (skipped) *skipped = 0;
    return 0;
}

#if defined(USE_BACKCHANNEL) || defined(USE_PLAY)
/* speaker: appends the samples to $TIMPS_SIM_AO (raw s16 mono) for host tests.
 * $TIMPS_SIM_AO_DELAY names a file holding a delay in ms for open and close,
 * read on each call (the vendor AO open/close takes ~200 ms). */
static FILE *g_sim_ao;
static void sim_ao_delay(void)
{
    const char *p = getenv("TIMPS_SIM_AO_DELAY");
    FILE *f = p && *p ? fopen(p, "r") : NULL;
    int ms = 0;
    if (f) { if (fscanf(f, "%d", &ms) != 1) ms = 0; fclose(f); }
    if (ms > 0 && ms < 5000) usleep((useconds_t)ms * 1000);
}
int hal_ao_open(int want_rate)
{
    const char *p = getenv("TIMPS_SIM_AO");
    sim_ao_delay();
    if (!g_sim_ao && p && *p) g_sim_ao = fopen(p, "ab");
    return want_rate;
}
int hal_ao_write(const int16_t *pcm, int nsamp)
{
    if (g_sim_ao && nsamp > 0) { fwrite(pcm, sizeof *pcm, (size_t)nsamp, g_sim_ao); fflush(g_sim_ao); }
    return 0;
}
void hal_ao_close(int drain) { (void)drain; sim_ao_delay(); if (g_sim_ao) { fclose(g_sim_ao); g_sim_ao = NULL; } }
void hal_ao_set_vol(int vol) { (void)vol; }
void hal_ao_set_gain(int gain) { (void)gain; }
#endif
