/* util.h - common small helpers, byte writers, time */
#ifndef MS_UTIL_H
#define MS_UTIL_H

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

/* monotonic microseconds.
 *
 * MS_CLOCK_SCALE (sim builds ONLY - never define for a target build): an
 * opt-in whole-process virtual clock for the day/night replay harness
 * (scripts/dn-replay.py, design-notes section 6 step 2). A dawn incident
 * spans hours; -DMS_CLOCK_SCALE=30 makes virtual time run 30x real time so
 * a 4 h scenario replays in 8 min. This function is the single monotonic
 * chokepoint the whole daemon reads, so multiplying here scales EVERY
 * deadline, dwell, hysteresis window and EMA schedule coherently; the
 * matching division in ms_stopgate_wait() (util.c) keeps the periodic
 * threads ticking at their configured VIRTUAL cadence (500 virtual ms =
 * 500/SCALE real ms), so the NUMBER of samples per window - what the
 * smoothing/stability logic actually depends on - is exactly preserved.
 * That is why no DN_* compile-time constant and no config timing needs
 * compressing (the 2026-08-14 verification compressed config timings 15x by
 * hand instead, which distorts tick counts and was adequate only for a
 * targeted check). Pass via the sim target's SIM_CFLAGS hook:
 *   make sim SIM_CFLAGS="-DMS_CLOCK_SCALE=30" */
static inline int64_t ms_now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    int64_t us = (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
#ifdef MS_CLOCK_SCALE
    us *= (int64_t)(MS_CLOCK_SCALE);
#endif
    return us;
}

/* big-endian writers used by RTP and MP4 muxers */
static inline void wr_be16(uint8_t *p, uint16_t v){ p[0]=v>>8; p[1]=v; }
static inline void wr_be24(uint8_t *p, uint32_t v){ p[0]=v>>16; p[1]=v>>8; p[2]=v; }
static inline void wr_be32(uint8_t *p, uint32_t v){ p[0]=v>>24; p[1]=v>>16; p[2]=v>>8; p[3]=v; }
static inline void wr_be64(uint8_t *p, uint64_t v){ for(int i=0;i<8;i++) p[i]=(uint8_t)(v>>(56-8*i)); }


/* growable byte buffer (used to assemble MP4 boxes) */
typedef struct {
    uint8_t *data;
    size_t   len;
    size_t   cap;
    int      err;   /* sticky: set once any ms_buf_* call fails to grow the
                      * buffer (OOM). Once set, box_close()/fragment() must
                      * not patch size/offset fields into it - the buffer's
                      * content is short some bytes, so `pos` no longer
                      * points at what the caller thinks it does. */
    unsigned nsmall; /* consecutive ms_buf_reset()s whose payload fit under
                      * `soft` - the shrink hysteresis, see ms_buf_reset() */
} ms_buf;

int  ms_buf_init(ms_buf *b, size_t cap);
int  ms_buf_reserve(ms_buf *b, size_t extra);
int  ms_buf_put(ms_buf *b, const void *src, size_t n);
int  ms_buf_u8(ms_buf *b, uint8_t v);
int  ms_buf_be16(ms_buf *b, uint16_t v);
int  ms_buf_be32(ms_buf *b, uint32_t v);
void ms_buf_free(ms_buf *b);
/* reuse a persistent buffer: len=0, err=0, and shrink the backing store back to
 * `soft` if a rare huge frame grew it past that, so per-connection/-recorder
 * buffers don't stay ballooned. Normal frames fit under `soft` -> no realloc.
 * The shrink waits for MS_BUF_SHRINK_RUN consecutive resets that fit, so a
 * stream whose frames routinely exceed `soft` keeps its capacity instead of
 * realloc-ing it away and back every time (see ms_buf_reset). */
#define MS_BUF_SHRINK_RUN 64
void ms_buf_reset(ms_buf *b, size_t soft);

/* base64 encode; returns bytes written (excludes NUL). dst must hold
 * >= ((n+2)/3)*4 + 1 bytes. */
int ms_base64(char *dst, const uint8_t *src, int n);

/* ---- thread creation with an explicit stack size (S3) --------------------
 * Without an attribute, uClibc-ng NPTL sizes every thread stack from
 * RLIMIT_STACK (typically 8 MB of VA each). Measured stack peaks across the
 * daemon's threads are ~16 KB, so give each thread type an explicit, still
 * generous budget instead. Note the stack also hosts the static TLS block
 * (__thread data, ~8 KB worst case here) and a guard page.
 *
 *   MS_STACK_UTIL   accept loops and light periodic workers (timelapse,
 *                   daynight): small locals, no codecs, no vendor libs.
 *   MS_STACK_STREAM encoder/mux/vendor-lib threads (video/JPEG/audio/OSD/
 *                   motion/rotate/record/SRT): IMP SDK + faac calls; raptor
 *                   runs the same vendor SDK on 128 KB stacks in production.
 *   MS_STACK_CONN   per-connection and codec-heavy threads (RTSP/HTTP
 *                   clients with an in-thread mbedTLS handshake, speaker
 *                   playback with libopus decode, whose VAR_ARRAYS build
 *                   can use tens of KB of stack).
 */
#define MS_STACK_UTIL   (64 * 1024)
#define MS_STACK_STREAM (128 * 1024)
#define MS_STACK_CONN   (256 * 1024)

#include <pthread.h>
/* pthread_create with an explicit stack size; falls back to default
 * attributes if the sized create fails. Returns 0 on success (like
 * pthread_create). Detach handling stays with the caller. */
int ms_thread_create_n(pthread_t *t, size_t stack, void *(*fn)(void *), void *arg,
                       const char *name);
/* names the thread after its start function so top -H / ps -T can tell them apart */
#define ms_thread_create(t, stack, fn, arg) ms_thread_create_n(t, stack, fn, arg, #fn)

/* ---- stop gate (P-02) -----------------------------------------------------
 * A one-shot "sleep until the next interval OR until stop is requested"
 * primitive for the daemon's periodic worker threads. It replaces the old
 * slice-sleeps (usleep in 100-300 ms chunks, re-checking a stop flag each
 * chunk) that woke ~25x/s in aggregate purely to stay responsive to shutdown.
 * A worker now blocks on a CLOCK_MONOTONIC pthread_cond_timedwait and wakes at
 * most ONCE per real interval, or immediately when ms_stopgate_stop() is
 * called - same stop latency, far fewer idle wakeups.
 *
 * Shutdown safety: stop() takes the SAME mutex the waiter evaluates its
 * predicate under, sets stop=1, then broadcasts - so a stop requested BEFORE
 * the waiter blocks is seen by the pre-wait predicate check (no wait entered),
 * and a stop requested WHILE blocked is delivered by the broadcast. There is
 * no window in which a stop can be missed, so a worker can never sleep past a
 * shutdown request. Same clock as fanqueue/events so an NTP wall-clock step
 * cannot stretch the wait. */
typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t  cond;
    int             stop;
    int             kick;
} ms_stopgate;

/* Initialise (stop cleared). Safe to call again on restart to re-arm. */
void ms_stopgate_init(ms_stopgate *g);
/* Block up to ms milliseconds, returning early the moment stop is requested.
 * Returns 1 if stop has been requested (caller should exit its loop), else 0
 * (the interval elapsed). A already-stopped gate returns 1 without waiting. */
int  ms_stopgate_wait(ms_stopgate *g, int ms);
/* Like ms_stopgate_wait(), but a pending ms_stopgate_kick() also ends the
 * wait early (and is consumed). Returns 1 stop, 2 kicked, 0 elapsed. A plain
 * ms_stopgate_wait() ignores kicks, so they never shorten a periodic tick. */
int  ms_stopgate_wait_kick(ms_stopgate *g, int ms);
/* Wake an ms_stopgate_wait_kick() waiter (or the next one). Non-blocking
 * apart from the gate mutex, which no waiter holds across a sleep. */
void ms_stopgate_kick(ms_stopgate *g);
/* Request stop and wake the waiter immediately. Idempotent. */
void ms_stopgate_stop(ms_stopgate *g);
/* Non-blocking predicate read (1 if stop requested). */
int  ms_stopgate_stopped(ms_stopgate *g);

/* ---- concurrent-client ceilings -------------------------------------------
 * Each server used to carry its own private #ifndef/#define of its limit
 * (rtsp.c, mp4/httpd.c) - fine while nothing but the enforcing file needed the
 * number, but GET /control now advertises them as caps.rtsp_max_clients /
 * caps.http_max_clients / caps.events_max_clients, and a second copy of "8" in
 * control.c would be a value that silently disagrees with the code that
 * actually refuses the connection. One definition, included by the enforcer and
 * the advertiser alike, cannot drift.
 *
 * Still -D overridable exactly as before (see the Makefile's
 * -DRTSP_MAX_CLIENTS=4 -DHTTP_MAX_CLIENTS=4 example for low-RAM boards): the
 * whole build shares one command line, so a -D reaches this header in every
 * translation unit and the advertised number stays the enforced one.
 *
 * Each client costs a thread plus a bounded fanqueue, so these caps are what
 * stops many/slow clients from exhausting memory (DoS). EVENTS_MAX_CLIENTS_DEF
 * is only the FALLBACK for events.max_clients <= 0 - that one is a config key
 * (ms_config.events_max_clients), not a compile-time bound. */
#ifndef RTSP_MAX_CLIENTS
#define RTSP_MAX_CLIENTS 8
#endif
#ifndef HTTP_MAX_CLIENTS
/* preview.html alone holds 3+ slots per open tab (the mp4/rt stream plus
 * two SSE subscriptions - motion events, heartbeat) - 8 left room for
 * barely two simultaneous viewers before the connection-cap 503 (see
 * httpd.c's accept_thread) started rejecting legitimate new tabs, not
 * just runaway/DoS load. 16 doubles the thread+fanqueue cost this cap
 * exists to bound, still far below what would actually strain RAM on
 * these boards - still -D overridable per the comment above for
 * low-RAM boards that want the old ceiling back. */
#define HTTP_MAX_CLIENTS 16
#endif
#ifndef EVENTS_MAX_CLIENTS_DEF
#define EVENTS_MAX_CLIENTS_DEF 8
#endif

/* ---- live client registry (M-1 / M-3) -------------------------------------
 * A network server's stop path used to only WAIT for its detached per-client
 * threads (httpd_stop's 500 ms drain, rtsp_stop's 1 s) and then tear down the
 * state they share - the TLS context above all - whether or not they had
 * actually returned. For a MEDIA stream that wait could never succeed: such a
 * loop learns "this client is finished" only from data - a failed send, or a
 * recv() that returns 0, which over TLS can never even be observed (see
 * crecv()/r_recv()) - and a shutdown produces neither. It sat in
 * fanqueue_pop() waiting for the next frame, and kept sitting there while
 * ms_tls_ctx_free() ran underneath it. Measured before this existed: three
 * HTTP stream threads still live 20 s into teardown.
 *
 * This is the address book that lets stop END them instead of outwaiting them.
 * Every accepted connection registers its control fd; a connection that goes
 * on to stream additionally publishes the fanqueue its loop blocks on.
 * ms_creg_wake_all() then does the two things waiting cannot:
 *   - fanqueue_close(q) - the ONLY wake-up that reaches a thread parked on
 *     packets rather than on a socket, and the only one that works over TLS;
 *   - shutdown(fd)      - reaches a thread parked in send()/recv() instead,
 *     e.g. one blocked writing to a client that stopped reading (up to
 *     SO_SNDTIMEO, 15 s - far past any drain window).
 * Both are needed: neither alone covers both parking spots.
 *
 * Ownership: the registry NEVER closes an fd and never frees a queue, it only
 * pokes them - the owning thread still does its own close()/fanqueue_free().
 * The mutex is what makes that safe. A slot can only be dropped under the same
 * lock ms_creg_wake_all() holds, so nothing is ever poked after its owner let
 * go of it: no shutdown() on an fd number the kernel has already handed to
 * another accept(), no fanqueue_close() on a freed queue. Lock order is
 * registry -> queue and never the reverse (no fanqueue caller takes this
 * lock), so wake_all cannot deadlock against a producer or consumer.
 *
 * Storage is caller-supplied so a server can size it by its own client cap and
 * initialise the whole thing statically:
 *     static ms_client_slot g_slots[HTTP_MAX_CLIENTS];
 *     static ms_client_reg  g_reg = MS_CREG_INIT(g_slots);          */
struct fanqueue;
typedef struct {
    int              fd1;  /* fd + 1, so 0 = free slot (fd 0 is a valid fd) */
    struct fanqueue *q;    /* stream queue; NULL while this client isn't streaming */
} ms_client_slot;
typedef struct {
    pthread_mutex_t lock;
    ms_client_slot *s;
    int             n;
} ms_client_reg;
#define MS_CREG_INIT(slots) \
    { PTHREAD_MUTEX_INITIALIZER, (slots), (int)(sizeof(slots)/sizeof((slots)[0])) }

/* Register fd. Returns a slot index, or -1 when the registry is full - which
 * is not an error: that client simply gets no shutdown-side wake-up (exactly
 * the old behaviour), and every call below is a no-op on -1. */
int  ms_creg_add(ms_client_reg *r, int fd);
/* Publish (or withdraw, q=NULL) the queue this client's loop blocks on. MUST
 * be withdrawn before the queue is fanqueue_free()d or leaves scope. */
void ms_creg_set_queue(ms_client_reg *r, int slot, struct fanqueue *q);
/* Release the slot. MUST happen BEFORE the owner close()s the fd, or a
 * concurrent wake_all could shutdown() a number already reused elsewhere. */
void ms_creg_del(ms_client_reg *r, int slot);
/* Wake every registered client so its thread runs to completion on its own:
 * closes queues, then shuts fds down. Safe to call more than once. */
void ms_creg_wake_all(ms_client_reg *r);

/* Connections that have not authenticated yet, per peer, so one host cannot
 * hold every slot with silent or trickling connections. One slot per possible
 * client, same static init shape as ms_client_reg. */
typedef struct { uint32_t ip; int fd, ev; int64_t t0; } ms_peer_slot;   /* t0 0 = free */
typedef struct {
    pthread_mutex_t lock;
    ms_peer_slot   *s;
    int             n;
} ms_peercap;
#define MS_PEERCAP_INIT(slots) \
    { PTHREAD_MUTEX_INITIALIZER, (slots), (int)(sizeof(slots)/sizeof((slots)[0])) }
/* Record fd for ip and return its handle (> 0). With cap > 0 returns 0
 * (refused) when ip already holds cap such connections older than 1 s - a
 * client's parallel burst authenticates long before that - or 2*cap
 * connections of any age. put() MUST come
 * before the owner close()s fd. */
int  ms_peercap_take(ms_peercap *p, uint32_t ip, int fd, int cap);
void ms_peercap_put(ms_peercap *p, int handle);
/* All slots taken: shut down the oldest recorded connection older than 1 s
 * (its thread then frees the slot). Returns 1 if one was evicted. */
int  ms_peercap_evict(ms_peercap *p);

/* At most one log line a minute: returns 1 when the caller should log now,
 * with *muted = calls swallowed since the last one. */
typedef struct { pthread_mutex_t lock; time_t t_last; unsigned muted; } ms_ratelog;
#define MS_RATELOG_INIT { PTHREAD_MUTEX_INITIALIZER, 0, 0 }
int  ms_ratelog_due(ms_ratelog *r, unsigned *muted);

/* Escape a string for embedding between JSON double quotes: escapes " and \\,
 * folds control characters to spaces, and replaces invalid UTF-8 so strict
 * parsers do not reject the document. THE one escaper - GET /control, the POST
 * reply's "applied" echo and the SSE config stream all go through it, because a
 * second copy is a second thing to get wrong. Bounds-checked; truncates rather
 * than overflowing out[cap]. */
void ms_json_esc(const char *s, char *out, size_t cap);

/* ---- shared media-tree filesystem helpers (record.c + timelapse.c) --------
 * One copy on purpose: the '..' check below is a SECURITY check and used to
 * exist as word-identical twins in record.c and timelapse.c - a hardening had
 * to land twice, and whoever found only one copy thought the job done. */

/* Path-traversal check, COMPONENT semantics: flags ".." only as a whole path
 * component ("..", "../x", "x/../y", "x/.."), never as a substring of a longer
 * name. This meaning won over the older strstr(s,"..") substring test (which
 * record_clip() and control.c's sound_path() used) for two reasons:
 *   - L-2: legitimate strftime name patterns may contain ".." inside a
 *     component (e.g. "cam..front-%Y") and must not be rejected;
 *   - it is NOT weaker: pathname resolution only ever walks upward on an
 *     exact ".." component - ".." inside a longer component names a literal
 *     file. Symlink escapes are a separate concern, handled at the call sites
 *     that need it (lstat in the pruners, O_NOFOLLOW in record_clip()).
 * Every '..' check in the daemon goes through this one function, so all paths
 * provably share one meaning. */
/* value of query parameter `name` in a request target, anchored on '?'/'&'
 * (so "xtoken=" never matches "token="); points into path, ends at '&' or
 * NUL. NULL when absent. */
const char *ms_qparam(const char *path, const char *name);
int ms_has_dotdot(const char *s);

/* dir/name here are runtime-mutable via /control by an authenticated caller;
 * a ".." component (or an absolute name spliced into the path) would let a
 * writer/pruner escape its media tree (L10). name==NULL checks dir only. */
int ms_path_unsafe(const char *dir, const char *name);

/* 2025-01-01 UTC. These cameras have no RTC, so anything written before NTP
 * sync carries a ~1970 mtime; the pruners must not read that as "oldest". */
#define MS_SANE_EPOCH 1735689600L

/* Files written before the first NTP sync (#5). thingino boots on the build
 * time, which passes MS_SANE_EPOCH. Until /run/sync_success exists (or the
 * clock steps), new media files are noted; on the first step their mtimes are
 * moved by the step. ms_presync_recent(): 1 while unsynced for a file written
 * by this run, which pruning must not read as old. */
void ms_presync_note(const char *path);
void ms_presync_check(void);
int  ms_presync_recent(time_t mtime);
/* 1 while unsynced and the clock has not stepped yet: the age of a file of this
 * run (now - mtime) is then real uptime, so a retention prune may use it */
int  ms_presync_age_valid(void);
/* 1 once /run/sync_success exists or a clock step was seen */
int  ms_clock_synced(void);

/* 1 if dir (or, while it does not exist yet, its nearest existing ancestor)
 * is on the root filesystem - e.g. an SD mount point with no card in it.
 * record.dir/timelapse.dir are POSTable; recording there wears out the flash.
 * /tmp is exempt (tmpfs on the camera; the host sim records there). */
int ms_dir_on_rootfs(const char *dir);

/* free space on the filesystem holding dir, in MB; -1 on error */
long long ms_free_mb(const char *dir);

/* /proc/meminfo MemTotal and MemAvailable in kB (either pointer may be NULL);
 * pre-3.14 kernels lack MemAvailable: MemFree + Buffers + Cached - Shmem
 * (tmpfs pages are Cached but cannot be dropped). -1 where unreadable. */
void ms_meminfo_kb(long long *total, long long *avail);

/* fopen(path,"r") for a regular file only: a FIFO or device path (these are
 * config-settable) would otherwise block the reader forever. */
FILE *ms_fopen_regular(const char *path);

/* fopen(path,"wb") with O_CLOEXEC: hook scripts the daemon spawns must not
 * inherit a write fd to a file on the SD card (the unmount then fails EBUSY) */
FILE *ms_fopen_wb(const char *path);

/* create every parent directory of a file path (mkdir -p on dirname) */
void ms_mkdirs(const char *path);

/* F4: gethostname() may fail (fall back to a safe default) and on an overlong
 * hostname is not guaranteed to NUL-terminate - force both. */
void ms_hostname(char *out, size_t cap);

/* Build <dir>/<hostname>/<sub>/<strftime(name)><ext> into out - the shared
 * "where does this segment/shot go" builder for record.c and timelapse.c.
 * Caller must have vetted dir/name with ms_path_unsafe() first; this only
 * builds. strftime() returning 0 (overflow OR a legitimately empty expansion)
 * falls back to the epoch seconds so the file still gets a usable name.
 * Returns the wall time the name was built from (timelapse keeps it as the
 * last-shot timestamp). */
time_t ms_media_path(char *out, size_t cap, const char *dir, const char *sub,
                     const char *name, const char *ext);

#endif
