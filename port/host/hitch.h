/* Hitch log: every frame that took clearly longer than the ones around it, with what happened inside it
   (logs/hitches.txt). Also one-off glitch notes (hitch_note). */
#ifndef PSP2I_HITCH_H
#define PSP2I_HITCH_H
#include <stdint.h>
#include <stdio.h>
void hitch_init(const char *base_dir);
/* A new game frame was shown, now_ns on a monotonic clock. Call for every frame. */
void hitch_flip(uint64_t now_ns);
/* The app was paused or the screen was off: the next frame gap is not a hitch. */
void hitch_skip(void);
void hitch_note(const char *fmt, ...);
void hitch_set_audio_counter(uint64_t (*fn)(void));
void hitch_report(FILE *out);
#endif
