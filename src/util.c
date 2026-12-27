#include "util.h"
#include "fanqueue.h"
#include <stdlib.h>
#include <sys/socket.h>
#include <limits.h>
#include <errno.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/prctl.h>

/* sigaltstack() is per thread and a new thread starts without one, so
 * main.c's crash handler could not run on a worker thread's stack overflow -
 * the small worker stacks are where one is plausible. mmap'd, so pages the
 * handler never touches cost no RAM. */
#define MS_THREAD_ALTSTACK (16*1024)
typedef struct { void *(*fn)(void *); void *arg; const char *name; } ms_thr_start;

static void *thr_trampoline(void *v)
{
    ms_thr_start st = *(ms_thr_start *)v;
    free(v);
    if (st.name) {
        char n[16];
        size_t l = strcspn(st.name, "");
        if (l > 7 && !strcmp(st.name + l - 7, "_thread")) l -= 7;
        if (l > 15) l = 15;
        memcpy(n, st.name, l); n[l] = 0;
        prctl(PR_SET_NAME, n, 0, 0, 0);
    }
    void *ss_mem = mmap(NULL, MS_THREAD_ALTSTACK, PROT_READ|PROT_WRITE,
                        MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    if (ss_mem != MAP_FAILED){
        stack_t ss = { .ss_sp = ss_mem, .ss_size = MS_THREAD_ALTSTACK, .ss_flags = 0 };
        if (sigaltstack(&ss, NULL) != 0){ munmap(ss_mem, MS_THREAD_ALTSTACK); ss_mem = MAP_FAILED; }
    }
    void *r = st.fn(st.arg);
    if (ss_mem != MAP_FAILED){
        stack_t off = { .ss_sp = NULL, .ss_size = 0, .ss_flags = SS_DISABLE };
        sigaltstack(&off, NULL);
        munmap(ss_mem, MS_THREAD_ALTSTACK);
    }
    return r;
}

int ms_thread_create_n(pthread_t *t, size_t stack, void *(*fn)(void *), void *arg,
                       const char *name)
{
    ms_thr_start *st = malloc(sizeof *st);
    if (!st) return ENOMEM;
    st->fn = fn; st->arg = arg; st->name = name;
    pthread_attr_t a;
    int r;
    if (pthread_attr_init(&a) != 0) {
        r = pthread_create(t, NULL, thr_trampoline, st);
    } else {
#ifdef PTHREAD_STACK_MIN
        if (stack < (size_t)PTHREAD_STACK_MIN) stack = (size_t)PTHREAD_STACK_MIN;
#endif
        /* a rejected size (EINVAL) leaves the attr at its default - still valid */
        (void)pthread_attr_setstacksize(&a, stack);
        r = pthread_create(t, &a, thr_trampoline, st);
        pthread_attr_destroy(&a);
        if (r != 0)
            r = pthread_create(t, NULL, thr_trampoline, st);   /* belt and braces */
    }
    if (r != 0) free(st);
    return r;
}

int ms_buf_init(ms_buf *b, size_t cap)
{
    if (cap < 64) cap = 64;
    b->data = (uint8_t*)malloc(cap);
    b->len = 0;
    b->cap = b->data ? cap : 0;
    b->err = b->data ? 0 : 1;
    b->nsmall = 0;
    return b->data ? 0 : -1;
}

int ms_buf_reserve(ms_buf *b, size_t extra)
{
    if (b->len + extra <= b->cap) return 0;
    size_t nc = b->cap ? b->cap : 64;
    while (nc < b->len + extra) nc *= 2;
    uint8_t *nd = (uint8_t*)realloc(b->data, nc);
    if (!nd) { b->err = 1; return -1; }
    b->data = nd; b->cap = nc;
    return 0;
}

int ms_buf_put(ms_buf *b, const void *src, size_t n)
{
    if (ms_buf_reserve(b, n)) return -1;
    memcpy(b->data + b->len, src, n);
    b->len += n;
    return 0;
}

int ms_buf_u8(ms_buf *b, uint8_t v){ return ms_buf_put(b, &v, 1); }
int ms_buf_be16(ms_buf *b, uint16_t v){ uint8_t t[2]; wr_be16(t,v); return ms_buf_put(b,t,2); }
int ms_buf_be32(ms_buf *b, uint32_t v){ uint8_t t[4]; wr_be32(t,v); return ms_buf_put(b,t,4); }

void ms_buf_free(ms_buf *b){ free(b->data); b->data=NULL; b->len=b->cap=0; }

void ms_buf_reset(ms_buf *b, size_t soft)
{
    size_t used = b->len;
    b->len = 0; b->err = 0;
    if (!soft || b->cap <= soft) { b->nsmall = 0; return; }
    /* The shrink is for a ONE-OFF outlier. Giving the capacity back the
     * instant a single payload fits again turns a stream whose payloads
     * ROUTINELY exceed `soft` into a shrink-realloc plus a grow-realloc every
     * time one arrives - at 4-6 Mbit with a 2 s GOP every IDR fragment
     * overshoots the recorder's 256 KB cap, so that was a realloc pair per
     * GOP for the life of the process. Hand the memory back only once the
     * buffer has stayed under the cap for a run of resets, i.e. the big
     * payload really was the exception and not the shape of this stream. */
    if (used > soft) { b->nsmall = 0; return; }
    if (++b->nsmall < MS_BUF_SHRINK_RUN) return;
    b->nsmall = 0;
    uint8_t *nd = (uint8_t*)realloc(b->data, soft);
    if (nd) { b->data = nd; b->cap = soft; }   /* shrink failure is harmless */
}

int ms_base64(char *dst, const uint8_t *src, int n)
{
    static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int i=0, o=0;
    while (i+3 <= n){
        uint32_t v = (src[i]<<16)|(src[i+1]<<8)|src[i+2];
        dst[o++]=t[(v>>18)&63]; dst[o++]=t[(v>>12)&63];
        dst[o++]=t[(v>>6)&63];  dst[o++]=t[v&63];
        i+=3;
    }
    int rem = n-i;
    if (rem==1){
        uint32_t v=src[i]<<16;
        dst[o++]=t[(v>>18)&63]; dst[o++]=t[(v>>12)&63]; dst[o++]='='; dst[o++]='=';
    } else if (rem==2){
        uint32_t v=(src[i]<<16)|(src[i+1]<<8);
        dst[o++]=t[(v>>18)&63]; dst[o++]=t[(v>>12)&63]; dst[o++]=t[(v>>6)&63]; dst[o++]='=';
    }
    dst[o]=0;
    return o;
}


/* ---- stop gate (P-02): see util.h ---------------------------------------- */
void ms_stopgate_init(ms_stopgate *g)
{
    pthread_mutex_init(&g->lock, NULL);
    pthread_condattr_t a;
    pthread_condattr_init(&a);
    pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
    pthread_cond_init(&g->cond, &a);
    pthread_condattr_destroy(&a);
    g->stop = 0;
    g->kick = 0;
}

static int stopgate_wait(ms_stopgate *g, int ms, int kickable)
{
    /* MS_CLOCK_SCALE (sim builds only, see ms_now_us() in util.h): callers
     * pass VIRTUAL milliseconds; divide down to real ones so periodic
     * threads keep their configured virtual cadence under a compressed
     * clock. Floor at 1 real ms so an extreme scale degrades to a fast
     * tick, never a busy spin. */
#ifdef MS_CLOCK_SCALE
    ms /= (int)(MS_CLOCK_SCALE);
    if (ms < 1) ms = 1;
#endif
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    ts.tv_sec  += ms / 1000;
    ts.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L){ ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
    pthread_mutex_lock(&g->lock);
    /* Predicate-before-wait AND predicate-in-loop: a stop set before we blocked
     * is caught here (we never enter the wait); a stop set while blocked is
     * delivered by the broadcast in ms_stopgate_stop(). ETIMEDOUT (interval
     * elapsed) or a spurious wake just re-tests the predicate. */
    while (!g->stop && !(kickable && g->kick)) {
        int r = pthread_cond_timedwait(&g->cond, &g->lock, &ts);
        if (r == ETIMEDOUT) break;
    }
    int rc = g->stop ? 1 : (kickable && g->kick) ? 2 : 0;
    if (kickable) g->kick = 0;
    pthread_mutex_unlock(&g->lock);
    return rc;
}

int ms_stopgate_wait(ms_stopgate *g, int ms) { return stopgate_wait(g, ms, 0); }
int ms_stopgate_wait_kick(ms_stopgate *g, int ms) { return stopgate_wait(g, ms, 1); }

void ms_stopgate_kick(ms_stopgate *g)
{
    pthread_mutex_lock(&g->lock);
    g->kick = 1;
    pthread_cond_broadcast(&g->cond);
    pthread_mutex_unlock(&g->lock);
}

void ms_stopgate_stop(ms_stopgate *g)
{
    pthread_mutex_lock(&g->lock);
    g->stop = 1;
    pthread_cond_broadcast(&g->cond);
    pthread_mutex_unlock(&g->lock);
}

int ms_stopgate_stopped(ms_stopgate *g)
{
    pthread_mutex_lock(&g->lock);
    int stopped = g->stop;
    pthread_mutex_unlock(&g->lock);
    return stopped;
}

/* ---- live client registry (M-1/M-3): see util.h for the whole rationale --- */
int ms_creg_add(ms_client_reg *r, int fd)
{
    int slot = -1;
    pthread_mutex_lock(&r->lock);
    for (int i = 0; i < r->n; i++)
        if (!r->s[i].fd1) {
            r->s[i].fd1 = fd + 1;
            r->s[i].q   = NULL;   /* a recycled slot must not inherit a queue */
            slot = i;
            break;
        }
    pthread_mutex_unlock(&r->lock);
    return slot;
}

void ms_creg_set_queue(ms_client_reg *r, int slot, fanqueue *q)
{
    if (slot < 0 || slot >= r->n) return;
    pthread_mutex_lock(&r->lock);
    r->s[slot].q = q;
    pthread_mutex_unlock(&r->lock);
}

void ms_creg_del(ms_client_reg *r, int slot)
{
    if (slot < 0 || slot >= r->n) return;
    pthread_mutex_lock(&r->lock);
    r->s[slot].q   = NULL;
    r->s[slot].fd1 = 0;
    pthread_mutex_unlock(&r->lock);
}

void ms_creg_wake_all(ms_client_reg *r)
{
    pthread_mutex_lock(&r->lock);
    for (int i = 0; i < r->n; i++) {
        /* queue first: a thread that the shutdown() below wakes out of a
         * send()/recv() then finds the queue already closed and leaves on its
         * next loop test, instead of going back to sleep for one more pop
         * timeout. Closing costs nothing if it was already closed. */
        if (r->s[i].q)   fanqueue_close(r->s[i].q);
        /* shutdown(), never close(): the owning thread still owns this fd and
         * will close it itself. SHUT_RDWR so a blocked send() fails too, not
         * just a blocked recv(). */
        if (r->s[i].fd1) shutdown(r->s[i].fd1 - 1, SHUT_RDWR);
    }
    pthread_mutex_unlock(&r->lock);
}

int ms_peercap_take(ms_peercap *p, uint32_t ip, int fd, int cap)
{
    int64_t now = ms_now_us();
    if (!now) now = 1;
    int fr = -1, stale = 0, all = 0, rc;
    pthread_mutex_lock(&p->lock);
    for (int i = 0; i < p->n; i++) {
        if (!p->s[i].t0) { if (fr < 0) fr = i; continue; }
        if (p->s[i].ip != ip) continue;
        all++;
        if (now - p->s[i].t0 >= 1000000) stale++;
    }
    /* young connections count too, at twice the cap: a peer that closes each
     * connection before it is 1 s old would otherwise never be counted */
    if (cap > 0 && (stale >= cap || all >= 2 * cap)) rc = 0;
    else if (fr < 0) rc = p->n + 1;   /* full: cannot happen, fail open */
    else {
        p->s[fr].ip = ip; p->s[fr].fd = fd; p->s[fr].ev = 0; p->s[fr].t0 = now;
        rc = fr + 1;
    }
    pthread_mutex_unlock(&p->lock);
    return rc;
}

int ms_peercap_evict(ms_peercap *p)
{
    int64_t now = ms_now_us();
    int old = -1;
    pthread_mutex_lock(&p->lock);
    for (int i = 0; i < p->n; i++)
        if (p->s[i].t0 && !p->s[i].ev && now - p->s[i].t0 >= 1000000 &&
            (old < 0 || p->s[i].t0 < p->s[old].t0)) old = i;
    if (old >= 0) {
        p->s[old].ev = 1;
        shutdown(p->s[old].fd, SHUT_RDWR);   /* the owner still closes it */
    }
    pthread_mutex_unlock(&p->lock);
    return old >= 0;
}

void ms_peercap_put(ms_peercap *p, int handle)
{
    if (handle < 1 || handle > p->n) return;
    pthread_mutex_lock(&p->lock);
    p->s[handle-1].t0 = 0;
    pthread_mutex_unlock(&p->lock);
}

int ms_ratelog_due(ms_ratelog *r, unsigned *muted)
{
    int due = 0;
    pthread_mutex_lock(&r->lock);
    struct timespec mt;
    clock_gettime(CLOCK_MONOTONIC, &mt);
    time_t now = mt.tv_sec + 1;          /* never 0, t_last 0 = unused */
    if (!r->t_last || now - r->t_last >= 60) {
        *muted = r->muted;
        r->t_last = now; r->muted = 0; due = 1;
    } else r->muted++;
    pthread_mutex_unlock(&r->lock);
    return due;
}

void ms_json_esc(const char *s, char *out, size_t cap)
{
    const unsigned char *p = (const unsigned char *)s;
    size_t o=0;
    if (!cap) return;
    while (*p){
        unsigned char c = *p;
        if (c=='"' || c=='\\'){
            if (o+2 >= cap) break;
            out[o++]='\\'; out[o++]=(char)c; p++;
        } else if (c < 0x20){
            if (o+1 >= cap) break;
            out[o++]=' '; p++;
        } else if (c < 0x80){
            if (o+1 >= cap) break;
            out[o++]=(char)c; p++;
        } else {
            /* lead byte of a multi-byte sequence: decode + validate */
            int n; unsigned cp=0;
            if      ((c & 0xE0)==0xC0){ n=2; cp=c&0x1F; }
            else if ((c & 0xF0)==0xE0){ n=3; cp=c&0x0F; }
            else if ((c & 0xF8)==0xF0){ n=4; cp=c&0x07; }
            else n=0;                       /* stray continuation / 0xF8+ */
            int ok = n>0;
            for (int i=1; ok && i<n; i++){  /* p is NUL-terminated: a short
                                             * sequence hits \0 here and fails,
                                             * never reading past the string */
                if ((p[i] & 0xC0) != 0x80) ok=0;
                else cp = (cp<<6) | (p[i]&0x3F);
            }
            if (ok){
                if      (n==2 && cp<0x80)    ok=0;   /* overlong */
                else if (n==3 && cp<0x800)   ok=0;
                else if (n==4 && cp<0x10000) ok=0;
                if (cp>=0xD800 && cp<=0xDFFF) ok=0; /* surrogate */
                if (cp>0x10FFFF)              ok=0;
            }
            if (ok){
                if (o+(size_t)n >= cap) break;
                for (int i=0;i<n;i++) out[o++]=(char)p[i];
                p += n;
            } else {
                if (o+3 >= cap) break;              /* emit U+FFFD, skip 1 byte */
                out[o++]=(char)0xEF; out[o++]=(char)0xBF; out[o++]=(char)0xBD;
                p++;
            }
        }
    }
    out[o]=0;
}

/* ---- shared media-tree filesystem helpers --------------------------------
 * moved here from word-identical twins in record.c/timelapse.c; the WHY of
 * each check (L10, L-2, F4) is on the declarations in util.h. */

#include <stdio.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

int ms_has_dotdot(const char *s)
{
    if (!s) return 0;
    if (!strcmp(s, "..") || !strncmp(s, "../", 3) || strstr(s, "/../")) return 1;
    size_t n = strlen(s);
    return (n >= 3 && !strcmp(s + n - 3, "/.."));
}

int ms_path_unsafe(const char *dir, const char *name)
{
    if (ms_has_dotdot(dir)) return 1;
    if (name && (ms_has_dotdot(name) || name[0] == '/')) return 1;
    return 0;
}

int ms_dir_on_rootfs(const char *dir)
{
    if (!strncmp(dir, "/tmp", 4) && (dir[4] == 0 || dir[4] == '/')) return 0;
    if (dir[0] != '/') return 1;
    struct stat rs, ds;
    if (stat("/", &rs) != 0) return 0;
    char p[256]; snprintf(p, sizeof p, "%s", dir);
    for (;;){
        if (stat(p, &ds) == 0) return ds.st_dev == rs.st_dev;
        char *s = strrchr(p, '/');
        if (!s || s == p) return 1;
        *s = 0;
    }
}

long long ms_free_mb(const char *dir)
{
    struct statvfs vf;
    if (statvfs(dir, &vf) != 0) return -1;
    return (long long)((vf.f_bavail * (unsigned long long)vf.f_frsize) / (1024*1024));
}

void ms_meminfo_kb(long long *total, long long *avail)
{
    long long v, tot = -1, av = -1, fr = -1, buf = 0, cached = 0, shmem = 0, mapped = 0;
    FILE *f = fopen("/proc/meminfo", "r");
    if (f) {
        char line[96];
        while (fgets(line, sizeof line, f)) {
            if      (sscanf(line, "MemTotal: %lld", &v) == 1) tot = v;
            else if (sscanf(line, "MemAvailable: %lld", &v) == 1) av = v;
            else if (sscanf(line, "MemFree: %lld", &v) == 1) fr = v;
            else if (sscanf(line, "Buffers: %lld", &v) == 1) buf = v;
            else if (sscanf(line, "Cached: %lld", &v) == 1) cached = v;
            else if (sscanf(line, "Shmem: %lld", &v) == 1) shmem = v;
            else if (sscanf(line, "Mapped: %lld", &v) == 1) mapped = v;
        }
        fclose(f);
        /* pre-3.14: mapped pages (running code on squashfs) are not reclaimable
         * without a refault storm */
        if (av < 0 && fr >= 0) {
            av = fr + buf + cached - shmem - mapped;
            if (av < fr) av = fr;
        }
    }
    if (total) *total = tot;
    if (avail) *avail = av;
}

FILE *ms_fopen_regular(const char *path)
{
    struct stat st;
    /* stat first: merely opening some devices has side effects */
    if (!path || stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return NULL;
    int fd = open(path, O_RDONLY|O_NONBLOCK|O_CLOEXEC);
    if (fd < 0) return NULL;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)){ close(fd); return NULL; }
    FILE *f = fdopen(fd, "r");
    if (!f) close(fd);
    return f;
}

FILE *ms_fopen_wb(const char *path)
{
    int fd = open(path, O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC, 0644);
    if (fd < 0) return NULL;
    FILE *f = fdopen(fd, "wb");
    if (!f) close(fd);
    return f;
}

void ms_mkdirs(const char *path)
{
    char tmp[512]; snprintf(tmp, sizeof tmp, "%s", path);
    char *slash = strrchr(tmp, '/'); if (!slash) return; *slash = 0;
    for (char *p = tmp+1; *p; p++){
        if (*p == '/'){ *p = 0; mkdir(tmp, 0755); *p = '/'; }
    }
    mkdir(tmp, 0755);
}

void ms_hostname(char *out, size_t cap)
{
    if (!cap) return;
    if (gethostname(out, cap) != 0) snprintf(out, cap, "camera");
    out[cap-1] = 0;   /* F4: an overlong hostname may come back unterminated */
    /* it becomes a path component (record/timelapse write and prune) */
    if (!out[0] || strchr(out, '/') || !strcmp(out, ".") || ms_path_unsafe(NULL, out))
        snprintf(out, cap, "camera");
}

time_t ms_media_path(char *out, size_t cap, const char *dir, const char *sub,
                     const char *name, const char *ext)
{
    time_t t = time(NULL); struct tm tmv; localtime_r(&t, &tmv);
    char rel[160];
    /* the caller vetted the template; a conversion expanding to nothing can
     * still assemble a ".." component, so vet the result too */
    if (strftime(rel, sizeof rel, name, &tmv) == 0 || ms_path_unsafe(NULL, rel))
        snprintf(rel, sizeof rel, "%ld", (long)t);
    char host[64];
    ms_hostname(host, sizeof host);
    snprintf(out, cap, "%s/%s/%s/%s%s", dir, host, sub, rel, ext);
    return t;
}

const char *ms_qparam(const char *path, const char *name)
{
    size_t nlen = strlen(name);
    const char *q = strchr(path, '?');
    while (q) {
        q++;
        if (!strncmp(q, name, nlen) && q[nlen] == '=')
            return q + nlen + 1;
        q = strchr(q, '&');
    }
    return NULL;
}

/* ---- pre-sync media files (#5) ---- */
#include "log.h"
#include <pthread.h>
#include <string.h>
#include <time.h>

#define PRESYNC_MARKER "/run/sync_success"
#define PRESYNC_CAP    (128*1024)
#define PRESYNC_STEP_S 2

static pthread_mutex_t g_ps_lock = PTHREAD_MUTEX_INITIALIZER;
static int     g_ps_state;          /* 0 = not started, 1 = tracking, 2 = synced */
static int64_t g_ps_off;            /* realtime - monotonic at start, us */
static time_t  g_ps_start;          /* wall clock at start */
static char   *g_ps_buf;            /* NUL-separated paths */
static size_t  g_ps_len;
static int64_t g_ps_next_us;

static int64_t ps_off_now(void)
{
    struct timespec r, m;
    clock_gettime(CLOCK_REALTIME, &r);
    clock_gettime(CLOCK_MONOTONIC, &m);
    return ((int64_t)r.tv_sec - m.tv_sec) * 1000000 + (r.tv_nsec - m.tv_nsec) / 1000;
}

/* under g_ps_lock */
static void ps_start(void)
{
    if (g_ps_state) return;
    if (access(PRESYNC_MARKER, F_OK) == 0) { g_ps_state = 2; return; }
    g_ps_state = 1;
    g_ps_off = ps_off_now();
    g_ps_start = time(NULL);
}

/* under g_ps_lock */
static void ps_finish(int64_t step_us)
{
    long n = 0;
    time_t step = (time_t)((step_us + (step_us < 0 ? -500000 : 500000)) / 1000000);
    time_t old_now = time(NULL) - step;
    for (size_t i = 0; step_us && i < g_ps_len; i += strlen(g_ps_buf + i) + 1) {
        struct stat st;
        const char *p = g_ps_buf + i;
        /* a file written after the step already carries the right time */
        if (stat(p, &st) != 0 || st.st_mtime > old_now + 1) continue;
        struct timespec ts[2];
        ts[0].tv_sec = st.st_atime + step; ts[0].tv_nsec = 0;
        ts[1].tv_sec = st.st_mtime + step; ts[1].tv_nsec = 0;
        if (utimensat(AT_FDCWD, p, ts, 0) == 0) n++;
    }
    if (step_us)
        LOGI("UTIL", "clock set (step %+llds): moved the time of %ld file(s) written before",
             (long long)step, n);
    free(g_ps_buf); g_ps_buf = NULL; g_ps_len = 0;
    g_ps_state = 2;
}

void ms_presync_check(void)
{
    int64_t now = ms_now_us();
    pthread_mutex_lock(&g_ps_lock);
    ps_start();
    if (g_ps_state == 1 && now >= g_ps_next_us) {
        g_ps_next_us = now + 1000000;
        int64_t step = ps_off_now() - g_ps_off;
        int big = step > PRESYNC_STEP_S * 1000000LL || step < -PRESYNC_STEP_S * 1000000LL;
        if (big || access(PRESYNC_MARKER, F_OK) == 0) ps_finish(big ? step : 0);
    }
    pthread_mutex_unlock(&g_ps_lock);
}

void ms_presync_note(const char *path)
{
    pthread_mutex_lock(&g_ps_lock);
    ps_start();
    size_t l = strlen(path) + 1;
    if (g_ps_state == 1 && g_ps_len + l <= PRESYNC_CAP) {
        if (!g_ps_buf) g_ps_buf = malloc(PRESYNC_CAP);
        if (g_ps_buf) { memcpy(g_ps_buf + g_ps_len, path, l); g_ps_len += l; }
    }
    pthread_mutex_unlock(&g_ps_lock);
}

int ms_clock_synced(void)
{
    ms_presync_check();
    pthread_mutex_lock(&g_ps_lock);
    int r = g_ps_state == 2;
    pthread_mutex_unlock(&g_ps_lock);
    return r;
}

int ms_presync_age_valid(void)
{
    pthread_mutex_lock(&g_ps_lock);
    int64_t step = ps_off_now() - g_ps_off;
    int r = g_ps_state == 1 && step <= PRESYNC_STEP_S * 1000000LL &&
            step >= -PRESYNC_STEP_S * 1000000LL;
    pthread_mutex_unlock(&g_ps_lock);
    return r;
}

int ms_presync_recent(time_t mtime)
{
    pthread_mutex_lock(&g_ps_lock);
    ps_start();
    int r = g_ps_state == 1 && mtime >= g_ps_start - 1;
    pthread_mutex_unlock(&g_ps_lock);
    return r;
}
