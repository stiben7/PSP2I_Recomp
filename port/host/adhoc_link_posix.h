/* adhoc_link_posix.h: the few Windows calls adhoc_link.c makes, on POSIX sockets and threads, so
 * Multi Mode direct play (docs/multimode-direct.md) runs the same code and protocol on Linux.
 * Included only when not on Windows; adhoc_link.c's Windows build does not see it.
 *
 * MIT License. From InfinityPlus1 (https://gitlab.com/rolandhazoto/Plus1), Copyright (c) 2026 rolandhazoto and
 * zmbkilla; Android and macOS support added here (no pthread_timedjoin_np or MSG_NOSIGNAL needed). */
#ifndef PSP2I_ADHOC_LINK_POSIX_H
#define PSP2I_ADHOC_LINK_POSIX_H

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

typedef int       SOCKET;
typedef int32_t   LONG;
typedef uint32_t  DWORD;
typedef int       BOOL;
typedef uint64_t  ULONGLONG;
typedef void     *LPVOID;
typedef intptr_t  INT_PTR;
typedef void     *HANDLE;
typedef pthread_mutex_t CRITICAL_SECTION;
#define u_long  unsigned long
#define u_short unsigned short
#define TRUE 1
#define WINAPI
#define INVALID_SOCKET (-1)
#define closesocket close
#define WSAEWOULDBLOCK EINPROGRESS
static int WSAGetLastError(void) { return errno; }

/* a broken connection is an error from send(), never SIGPIPE (which would end the game); only in
 * adhoc_link.c itself (the link's own ->send member keeps its name elsewhere) */
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0   /* macOS: SO_NOSIGPIPE on the socket instead (posix_nosigpipe) */
#endif
#ifdef PSP2I_ADHOC_LINK_IMPL
#define send(s, b, n, f) send((s), (b), (size_t)(n), (f) | MSG_NOSIGNAL)
#endif
#define getsockopt(s, l, o, v, n) getsockopt((s), (l), (o), (v), (socklen_t *)(n))

static void posix_nosigpipe(SOCKET s) {
#ifdef SO_NOSIGPIPE
    const int one = 1;
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#else
    (void)s;
#endif
}

static void posix_nonblock(SOCKET s, unsigned long on) {
    const int f = fcntl(s, F_GETFL, 0);
    if (f >= 0) fcntl(s, F_SETFL, on ? (f | O_NONBLOCK) : (f & ~O_NONBLOCK));
}
#define ioctlsocket(s, cmd, p) posix_nonblock((s), *(p))

/* Windows' select() ignores its first argument; POSIX needs the highest descriptor + 1 */
static int posix_nfds(const fd_set *a, const fd_set *b, const fd_set *c) {
    for (int fd = FD_SETSIZE - 1; fd >= 0; fd--)
        if ((a && FD_ISSET(fd, a)) || (b && FD_ISSET(fd, b)) || (c && FD_ISSET(fd, c))) return fd + 1;
    return 0;
}
static int posix_select(fd_set *r, fd_set *w, fd_set *e, struct timeval *tv) { return select(posix_nfds(r, w, e), r, w, e, tv); }
#define select(n, r, w, e, tv) posix_select((r), (w), (e), (tv))
static int fdset_empty(const fd_set *s) { return posix_nfds(s, NULL, NULL) == 0; }

static void InitializeCriticalSection(CRITICAL_SECTION *m) {   /* Windows' critical sections are recursive */
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(m, &a);
    pthread_mutexattr_destroy(&a);
}
#define EnterCriticalSection(m) pthread_mutex_lock(m)
#define LeaveCriticalSection(m) pthread_mutex_unlock(m)
#define InterlockedExchange(p, v) __atomic_exchange_n((p), (LONG)(v), __ATOMIC_SEQ_CST)
#define InterlockedIncrement(p) __atomic_add_fetch((p), 1, __ATOMIC_SEQ_CST)

static ULONGLONG GetTickCount64(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (ULONGLONG)t.tv_sec * 1000u + (ULONGLONG)t.tv_nsec / 1000000u;
}
static void Sleep(DWORD ms) {
    struct timespec t = { (time_t)(ms / 1000), (long)(ms % 1000) * 1000000L };
    while (nanosleep(&t, &t) != 0 && errno == EINTR) {}
}

/* Threads: a HANDLE is shared by the thread and its creator; whoever lets go last frees it, so
 * CloseHandle right after CreateThread is safe, and a wait can time out on every system. */
typedef struct {
    pthread_mutex_t m;
    pthread_cond_t  cv;
    int done, refs;
    DWORD (*fn)(LPVOID);
    LPVOID arg;
} posix_thread;
static void posix_release(posix_thread *h) {
    pthread_mutex_lock(&h->m);
    const int left = --h->refs;
    pthread_mutex_unlock(&h->m);
    if (left) return;
    pthread_cond_destroy(&h->cv);
    pthread_mutex_destroy(&h->m);
    free(h);
}
static void *posix_tramp(void *p) {
    posix_thread *h = (posix_thread *)p;
    h->fn(h->arg);
    pthread_mutex_lock(&h->m);
    h->done = 1;
    pthread_cond_broadcast(&h->cv);
    pthread_mutex_unlock(&h->m);
    posix_release(h);
    return NULL;
}
static HANDLE CreateThread(void *sa, size_t stack, DWORD (*fn)(LPVOID), LPVOID arg, DWORD flags, DWORD *id) {
    (void)sa; (void)stack; (void)flags; (void)id;
    posix_thread *h = (posix_thread *)calloc(1, sizeof *h);
    if (!h) return NULL;
    pthread_mutex_init(&h->m, NULL);
    pthread_cond_init(&h->cv, NULL);
    h->refs = 2;
    h->fn = fn;
    h->arg = arg;
    pthread_t t;
    if (pthread_create(&t, NULL, posix_tramp, h) != 0) {
        pthread_cond_destroy(&h->cv);
        pthread_mutex_destroy(&h->m);
        free(h);
        return NULL;
    }
    pthread_detach(t);
    return h;
}
static DWORD WaitForSingleObject(HANDLE hd, DWORD ms) {
    posix_thread *h = (posix_thread *)hd;
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += (time_t)(ms / 1000);
    until.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (until.tv_nsec >= 1000000000L) { until.tv_sec++; until.tv_nsec -= 1000000000L; }
    int rc = 0;
    pthread_mutex_lock(&h->m);
    while (!h->done && rc == 0) rc = pthread_cond_timedwait(&h->cv, &h->m, &until);
    const int done = h->done;
    pthread_mutex_unlock(&h->m);
    return done ? 0 : 0x102;   /* WAIT_TIMEOUT */
}
static void CloseHandle(HANDLE hd) { posix_release((posix_thread *)hd); }

static void posix_random(void *out, size_t n) {   /* the kernel's random bytes */
    FILE *f = fopen("/dev/urandom", "rb");
    size_t got = f ? fread(out, 1, n, f) : 0;
    if (f) fclose(f);
    for (size_t i = got; i < n; i++) ((uint8_t *)out)[i] = (uint8_t)(rand() ^ (int)GetTickCount64());
}

#endif
