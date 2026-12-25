/* L target lock as Hold or Toggle. Toggle makes a press of L count as holding it until the next press, so the
   game sees exactly what Hold gives it (lock-on, camera, everything that reads L). It only does that while the
   game's own lock-on check (08A32130, once per character per frame) says the player may lock on: menus, cutscenes
   and every other use of L get the real button. */
#include <stdio.h>
#include "target_lock.h"
#include "psprecomp/mem.h"

#define PSP_L 0x0100u
static int g_toggle, g_latch, g_prev;
static unsigned g_frame, g_can_frame;   /* frame number; last frame the player could lock on */

/* The game's own test (08A160A4) reads the controller only when in+84 is set, in+85 is clear and in+80 is 0. */
static int pad_driven(uint32_t in) { return in && psp_read8(in + 84) && !psp_read8(in + 85) && !psp_read8(in + 80); }

void target_lock_set_toggle(int on) {
    if (on != g_toggle) fprintf(stderr, "target lock: %s\n", on ? "toggle (press L to lock, again to unlock)" : "hold");
    g_toggle = on; g_latch = 0;
}
uint32_t target_lock_can(uint32_t can, uint32_t in) {
    if (can && pad_driven(in)) g_can_frame = g_frame;
    return can;
}
uint32_t target_lock_held(uint32_t held, uint32_t in) { (void)in; return held; }

/* The chat window: 0x089F42A4 runs every frame it is open, in the lobby and in missions (found by recording
   the game with the chat open and closed, December 2026); a hand edit calls chat_seen() from it. */
static volatile unsigned g_chat_ticks;
void chat_seen(void) { g_chat_ticks++; }
int chat_open_now(void) {   /* once per input frame */
    static unsigned last; static int left;
    const unsigned t = g_chat_ticks;
    if (t != last) { last = t; left = 6; } else if (left > 0) left--;
    return left > 0;
}
void target_lock_reset(void) { g_latch = 0; g_prev = 1; }   /* a held L does not count as a new press afterwards */

uint32_t target_lock_buttons(uint32_t buttons) {
    g_frame++;
    const int raw = (buttons & PSP_L) != 0;
    const int field = g_frame - g_can_frame <= 3;          /* the lock-on check said yes within the last frames */
    if (!g_toggle || !field) { g_latch = 0; g_prev = raw; return buttons; }
    if (raw && !g_prev) g_latch = !g_latch;
    g_prev = raw;
    return g_latch ? buttons | PSP_L : buttons & ~PSP_L;
}
