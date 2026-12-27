/* test_presync.c - host-only test for the pre-NTP file time fix (#5,
 * src/util.c): files noted while the clock is behind get their mtime moved by
 * the first clock step. The wall clock is faked by interposing clock_gettime()
 * and time(). Build/run: make test-presync */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include "util.h"

static int failures, checks;
static time_t g_shift = -30 * 86400;

#define CK(cond, ...) do { checks++; if (!(cond)) { failures++; \
    printf("  FAIL %s:%d: ", __func__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

int clock_gettime(clockid_t id, struct timespec *ts)
{
    int r = (int)syscall(SYS_clock_gettime, id, ts);
    if (r == 0 && id == CLOCK_REALTIME) ts->tv_sec += g_shift;
    return r;
}

time_t time(time_t *t)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    if (t) *t = ts.tv_sec;
    return ts.tv_sec;
}

static void mk(const char *p, time_t mt)
{
    close(open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644));
    struct timespec ts[2] = { { mt, 0 }, { mt, 0 } };
    utimensat(AT_FDCWD, p, ts, 0);
}

static time_t mtime_of(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 ? st.st_mtime : 0;
}

int main(void)
{
    if (access("/run/sync_success", F_OK) == 0) {
        printf("skip: /run/sync_success exists on this host\n");
        return 0;
    }
    char dir[] = "/tmp/presyncXXXXXX";
    if (!mkdtemp(dir)) return 1;
    char a[64], b[64], c[64];
    snprintf(a, sizeof a, "%s/a", dir);
    snprintf(b, sizeof b, "%s/b", dir);
    snprintf(c, sizeof c, "%s/c", dir);

    ms_presync_check();                       /* starts tracking */
    time_t fake = time(NULL);
    mk(a, fake - 60); ms_presync_note(a);
    mk(b, fake);      ms_presync_note(b);
    CK(ms_presync_recent(fake), "a file of this run counts as recent before sync");
    CK(!ms_presync_recent(fake - 3600), "an older file does not");

    CK(ms_presync_age_valid(), "before any step the age of this run's files is valid");
    g_shift = 0;                              /* NTP steps the clock +30 days */
    CK(!ms_presync_age_valid(), "a visible step ends it before the check ran");
    time_t real = time(NULL);
    mk(c, real); ms_presync_note(c);          /* written after the step */
    usleep(1100 * 1000);                      /* past the 1 s check throttle */
    ms_presync_check();

    CK(llabs((long long)(mtime_of(a) - (real - 60))) <= 3, "a moved by the step (%lld)",
       (long long)(mtime_of(a) - real));
    CK(llabs((long long)(mtime_of(b) - real)) <= 3, "b moved by the step");
    CK(mtime_of(c) == real, "c, written after the step, unchanged");
    CK(!ms_presync_recent(real), "nothing counts as pre-sync after the step");

    g_shift = 3600;                           /* a later step is ignored */
    usleep(1100 * 1000);
    ms_presync_check();
    CK(llabs((long long)(mtime_of(b) - real)) <= 3, "a second step moves nothing");

    unlink(a); unlink(b); unlink(c); rmdir(dir);
    printf("%s: %d/%d checks passed\n", failures ? "FAILED" : "all presync tests passed",
           checks - failures, checks);
    return failures != 0;
}
