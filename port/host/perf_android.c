/* Android performance helpers: pin the game's busy threads to the fastest CPU cores, and read
   device stats (temperature, GPU load, battery, memory) for the performance overlay.

   Cores: a core whose top clock equals the highest top clock is "fast"; one at 75% or more of it
   is "mid" (on a phone with one prime core, the drawing thread, which has the most to do each
   frame, may use it and the big cores; the game thread keeps to the other big cores). Little cores are never used. Android resets a thread's affinity
   when the app goes to the background and back, so callers re-apply every few seconds. */
#define _GNU_SOURCE
#include "perf_android.h"

#include <dirent.h>
#include <dlfcn.h>
#include <stdint.h>
#include <time.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>

static int g_pin = 1;
static int g_cores_known;
static cpu_set_t g_fast, g_mid;
static int g_nfast, g_nmid;

static long read_long(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    long v = -1;
    if (fscanf(f, "%ld", &v) != 1) v = -1;
    fclose(f);
    return v;
}

static void find_cores(void) {
    if (g_cores_known) return;
    g_cores_known = 1;
    long top = 0, mx[64];
    const int n = (int)sysconf(_SC_NPROCESSORS_CONF) > 64 ? 64 : (int)sysconf(_SC_NPROCESSORS_CONF);
    for (int c = 0; c < n; c++) {
        char p[96];
        snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", c);
        mx[c] = read_long(p);
        if (mx[c] > top) top = mx[c];
    }
    CPU_ZERO(&g_fast);
    CPU_ZERO(&g_mid);
    for (int c = 0; c < n && top > 0; c++) {
        if (mx[c] == top) { CPU_SET(c, &g_fast); g_nfast++; }
        else if (mx[c] * 4 >= top * 3) { CPU_SET(c, &g_mid); g_nmid++; }
    }
    /* Both roles share the fast and mid cores when there are few of them. */
    for (int c = 0; c < n; c++) if (CPU_ISSET(c, &g_fast)) CPU_SET(c, &g_mid);
    if (g_nmid == 0 && g_nfast) g_nmid = g_nfast;
    fprintf(stderr, "perf: %d fastest core(s), %d more big core(s) at 75%%+ of top clock (%ld kHz)\n",
            g_nfast, g_nmid > g_nfast ? g_nmid - g_nfast : 0, top);
}

void perf_set_pinning(int on) { g_pin = on != 0; }
int  perf_pinning(void) { return g_pin; }

void perf_pin_self(int role) {
    find_cores();
    if (!g_nfast) return;
    cpu_set_t want;
    if (g_pin) {
        want = role == PERF_ROLE_GAME ? g_fast : g_mid;
        /* With a single prime core, leave it to the drawing thread: its frame is about twice the
           game's, and it is the one that runs late on a slower core. */
        if (role == PERF_ROLE_GAME && g_nfast == 1) {
            want = g_mid;
            if (g_nmid - g_nfast >= 2) for (int c = 0; c < 64; c++) if (CPU_ISSET(c, &g_fast)) CPU_CLR(c, &want);
        }
    } else {
        CPU_ZERO(&want);
        const int n = (int)sysconf(_SC_NPROCESSORS_CONF);
        for (int c = 0; c < n && c < 64; c++) CPU_SET(c, &want);
    }
    cpu_set_t now;
    if (sched_getaffinity(0, sizeof now, &now) == 0 && CPU_EQUAL(&now, &want)) return;
    sched_setaffinity(0, sizeof want, &want);
    /* -8 = Android's THREAD_PRIORITY_URGENT_DISPLAY: what the system gives its own render threads. */
    if (g_pin) setpriority(PRIO_PROCESS, 0, role == PERF_ROLE_GAME ? -8 : -6);
}

/* ---- performance hints (Android 13+) ----
   Tells Android how long each thread's work for a frame takes and how long it may take, so the
   cores' clocks follow the load at once instead of after a few late frames. */

#define HINT_TARGET_NS 11000000ll      /* of a 16.7 ms frame */

void perf_hint_frame(int role) {
    typedef struct APerformanceHintManager mgr;
    typedef struct APerformanceHintSession ses;
    static struct {
        int ready;
        mgr *(*manager)(void);
        ses *(*create)(mgr *, const int32_t *, size_t, int64_t);
        int (*report)(ses *, int64_t);
    } F;
    static __thread ses *s;
    static __thread int tried;
    static __thread int64_t last;
    if (role != PERF_ROLE_GAME && role != PERF_ROLE_RENDER) return;
    struct timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    const int64_t cpu = (int64_t)t.tv_sec * 1000000000ll + t.tv_nsec, work = cpu - last;
    last = cpu;
    if (!tried) {
        tried = 1;
        void *lib = dlopen("libandroid.so", RTLD_NOW);
        if (lib) {
            F.manager = (mgr *(*)(void))dlsym(lib, "APerformanceHint_getManager");
            F.create = (ses *(*)(mgr *, const int32_t *, size_t, int64_t))dlsym(lib, "APerformanceHint_createSession");
            F.report = (int (*)(ses *, int64_t))dlsym(lib, "APerformanceHint_reportActualWorkDuration");
        }
        mgr *m = F.manager && F.create && F.report ? F.manager() : NULL;
        const int32_t tid = (int32_t)gettid();
        if (m) s = F.create(m, &tid, 1, HINT_TARGET_NS);
        fprintf(stderr, "perf: performance hints for the %s thread: %s\n", role == PERF_ROLE_GAME ? "game" : "drawing", s ? "on" : "not available");
        return;
    }
    if (s && g_pin && work > 0) F.report(s, work);
}

/* ---- stats ---- */

static int g_temp_zone = -2;   /* -2 = not searched, -1 = none readable */
static int hottest_zone(void) {
    if (g_temp_zone != -2) return g_temp_zone;
    g_temp_zone = -1;
    long best = 0;
    for (int z = 0; z < 128; z++) {
        char p[96], type[64] = "";
        snprintf(p, sizeof p, "/sys/class/thermal/thermal_zone%d/type", z);
        FILE *f = fopen(p, "r");
        if (!f) continue;
        if (!fgets(type, sizeof type, f)) type[0] = 0;
        fclose(f);
        if (!(strstr(type, "cpu") || strstr(type, "gpu") || strstr(type, "soc") || strstr(type, "tsens"))) continue;
        snprintf(p, sizeof p, "/sys/class/thermal/thermal_zone%d/temp", z);
        const long t = read_long(p);
        if (t > best && t < 150000) { best = t; g_temp_zone = z; }
    }
    return g_temp_zone;
}

void perf_stats(perf_stats_t *s) {
    memset(s, 0, sizeof *s);
    s->temp_c = -1;
    s->gpu_pct = -1;
    s->battery = -1;
    const int z = hottest_zone();
    if (z >= 0) {
        char p[96];
        snprintf(p, sizeof p, "/sys/class/thermal/thermal_zone%d/temp", z);
        const long t = read_long(p);
        if (t > 0) s->temp_c = t > 1000 ? (int)(t / 1000) : (int)t;
    }
    long g = -1;
    {
        /* gpubusy: busy and total time of the driver's last sampling window */
        FILE *f = fopen("/sys/class/kgsl/kgsl-3d0/gpubusy", "r");
        long b = 0, t = 0;
        if (f) { if (fscanf(f, "%ld %ld", &b, &t) == 2 && t > 0) g = b * 100 / t; fclose(f); }
    }
    if (g < 0) g = read_long("/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage");
    if (g < 0) g = read_long("/sys/kernel/gpu/gpu_busy");
    s->gpu_pct = g >= 0 && g <= 100 ? (int)g : -1;
    const long b = read_long("/sys/class/power_supply/battery/capacity");
    s->battery = b >= 0 && b <= 100 ? (int)b : -1;
    FILE *f = fopen("/proc/self/status", "r");
    if (f) {
        char line[128];
        while (fgets(line, sizeof line, f))
            if (!strncmp(line, "VmRSS:", 6)) { s->ram_mb = atoi(line + 6) / 1024; break; }
        fclose(f);
    }
}
