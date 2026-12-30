/* What perf_android.c and movie_hd.c give the settings panel's code, for the desktop builds: nothing to do there. */
#include "movie_hd.h"
#include "perf_android.h"

static int g_pin;
void perf_set_pinning(int on) { g_pin = on; }
int  perf_pinning(void) { return g_pin; }
void perf_pin_self(int role) { (void)role; }
void perf_hint_frame(int role) { (void)role; }
void perf_stats(perf_stats_t *s) { s->temp_c = s->gpu_pct = s->battery = s->ram_mb = -1; }
void movie_hd_set(int on) { (void)on; }
void android_import(int what);
void android_import(int what) { (void)what; }

/* the on-screen pad is sdl_main.c's own on the desktop */
int sdl_pad_view(void *v, int max, float knob[4], float *alpha, int *preset);
int sdl_pad_view(void *v, int max, float knob[4], float *alpha, int *preset) {
    (void)v; (void)max; (void)knob; (void)alpha; (void)preset;
    return 0;
}
