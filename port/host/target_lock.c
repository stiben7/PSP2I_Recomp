/* L target lock as Hold or Toggle. Toggle makes a press of L count as holding it until the next press, so the
   game sees exactly what Hold gives it (lock-on, camera, everything that reads L). L is only held while the
   game's own lock-on check (08A32130, once per character per frame) says the player may lock on, or while the
   player is in an action that skips that check: guarding, dodging, being knocked down (table 0x08E33508). Menus,
   cutscenes and every other use of L get the real button, and the lock comes back after them: only another press
   of L in play, or a new area (new player character), ends it. */
#include <stdio.h>
#include "target_lock.h"
#include "psprecomp/mem.h"

#define PSP_L 0x0100u
static int g_toggle, g_latch, g_prev;
static unsigned g_frame, g_can_frame;   /* frame number; last frame the player could lock on */
static uint32_t g_player;               /* the player's character the lock was made with */

#define PLAYER_PTR 0x08ED52F8u
/* the player's action (byte +488) is one whose handler (08A2D66C) never reaches the lock-on check */
static int skips_check(uint32_t chr) {
    if (chr < 0x08800000u || chr >= 0x0A000000u - 492u) return 0;
    const unsigned st = psp_read8(chr + 488);
    return (st >= 12 && st <= 15) || st == 21 || st == 23 || st == 24 || st == 30;   /* 30: guard */
}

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
/* back from a menu, the game reads L before the first frame that holds it again: do not let it unlock there */
uint32_t target_lock_held(uint32_t held, uint32_t in) { return held || (g_toggle && g_latch && pad_driven(in)); }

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
/* the player is in play (may lock on, or is in an action that skips that check), not in a menu or cutscene: as of the last input frame */
int target_lock_in_play(void) { return g_frame - g_can_frame <= 3 || skips_check(psp_read32(PLAYER_PTR)); }
void target_lock_reset(void) { g_prev = 1; }   /* the chat: the lock stays, and a held L does not count as a new press afterwards */

uint32_t target_lock_buttons(uint32_t buttons) {
    g_frame++;
    const int raw = (buttons & PSP_L) != 0;
    const uint32_t chr = psp_read32(PLAYER_PTR);
    if (g_latch && chr != g_player) g_latch = 0;             /* a new area */
    const int field = g_frame - g_can_frame <= 3 || skips_check(chr);
    if (!g_toggle) { g_latch = 0; g_prev = raw; return buttons; }
    if (!field) { g_prev = raw; return buttons; }            /* a menu or cutscene: L is its own, the lock waits */
    if (raw && !g_prev) { g_latch = !g_latch; g_player = chr; }
    g_prev = raw;
    return g_latch ? buttons | PSP_L : buttons & ~PSP_L;
}
