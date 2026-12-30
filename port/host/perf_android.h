#ifndef PERF_ANDROID_H
#define PERF_ANDROID_H

enum { PERF_ROLE_GAME, PERF_ROLE_RENDER };

void perf_set_pinning(int on);
int  perf_pinning(void);
/* Pins the calling thread to the cores for its role (or frees it when pinning is off). Cheap when
   nothing changed; call every few seconds. */
void perf_pin_self(int role);
/* Once a frame, on the thread itself: reports its work to Android's performance hints. */
void perf_hint_frame(int role);

typedef struct { int temp_c, gpu_pct, battery, ram_mb; } perf_stats_t;   /* -1 = unknown */
void perf_stats(perf_stats_t *s);

#endif
