/* Log files written by a thread of their own (see bglog.h).
 *
 * The log and the hitch log are on the SD card. Printing a line is usually instant, but now and then the card
 * keeps a write waiting for 50 ms and more, and the game's thread waited with it: a freeze at the ten-second
 * status report. A pipe takes the lines at memory speed; the thread here does the waiting.
 */
#include "bglog.h"

#ifdef _WIN32
void bglog_attach(FILE *f) { (void)f; }
void bglog_crash_flush(void) {}
#else
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define MAXLOG 4
static int g_rd[MAXLOG], g_n;            /* read ends, for the crash flush */
static volatile int g_writing[MAXLOG];   /* the thread holds lines that are not in the file yet */
typedef struct { int in, out, k; } job_t;
static job_t g_job[MAXLOG];

static void *writer(void *arg) {
    const job_t *j = (const job_t *)arg;
    static char bufs[MAXLOG][65536];
    char *buf = bufs[j->k];
    for (;;) {
        const ssize_t n = read(j->in, buf, sizeof bufs[0]);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        g_writing[j->k] = 1;
        for (ssize_t o = 0; o < n;) {
            const ssize_t w = write(j->out, buf + o, (size_t)(n - o));
            if (w < 0 && errno == EINTR) continue;
            if (w <= 0) break;           /* card full or gone: these lines are lost, the game goes on */
            o += w;
        }
        g_writing[j->k] = 0;
    }
    return NULL;
}

void bglog_attach(FILE *f) {
    if (!f || g_n >= MAXLOG) return;
    int p[2];
    fflush(f);
    const int fd = fileno(f), out = dup(fd);
    if (out < 0) return;
    if (pipe(p) != 0) { close(out); return; }
#ifdef F_SETPIPE_SZ
    (void)fcntl(p[1], F_SETPIPE_SZ, 1 << 20);
#endif
    const int k = g_n;
    g_job[k] = (job_t){ p[0], out, k };
    pthread_t t;
    if (pthread_create(&t, NULL, writer, &g_job[k]) != 0) { close(p[0]); close(p[1]); close(out); return; }
    pthread_detach(t);
    g_rd[k] = p[0];
    g_n++;
    dup2(p[1], fd);
    close(p[1]);
}

static struct sigaction g_old[NSIG];
static void on_crash(int sig, siginfo_t *si, void *ctx) {
    (void)si; (void)ctx;
    const int e = errno;
    for (int tries = 0; tries < 300; tries++) {   /* at most 0.3 s */
        int left = 0;
        for (int i = 0; i < g_n; i++) { int n = 0; if (ioctl(g_rd[i], FIONREAD, &n) == 0 && n > 0) left = 1; if (g_writing[i]) left = 1; }
        if (!left && tries) break;
        const struct timespec ms = { 0, 1000000 };
        nanosleep(&ms, NULL);
    }
    errno = e;
    sigaction(sig, &g_old[sig], NULL);            /* the system's own handler: it writes the crash report */
    if (!si || si->si_code <= 0) raise(sig);      /* sent (abort): send it again; a fault happens again by itself */
}
void bglog_crash_flush(void) {
    static const int sigs[] = { SIGABRT, SIGSEGV, SIGBUS, SIGILL, SIGFPE };
    struct sigaction a;
    memset(&a, 0, sizeof a);
    a.sa_sigaction = on_crash;
    a.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&a.sa_mask);
    for (size_t i = 0; i < sizeof sigs / sizeof sigs[0]; i++) sigaction(sigs[i], &a, &g_old[sigs[i]]);
}
#endif
