/* L target lock as Hold or Toggle. Toggle makes a press of L count as holding it until the next press, so the
   game sees exactly what Hold gives it (lock-on, camera, everything that reads L). L is only held while the
   game's own lock-on check (08A32130, once per character per frame) says the player may lock on, or while the
   player is in an action that skips that check: guarding, dodging, being knocked down (table 0x08E33508). Menus,
   cutscenes and every other use of L get the real button, and the lock comes back after them: only another press
   of L in play, or a new area (new player character), ends it. */
#include <stdio.h>
#include "target_lock.h"
#include "psprecomp/mem.h"
uint32_t psp_trace_last(void);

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
/* "Strafe when locking". The player's move function (08A2FD4C) asks 08A30448 whether the strafe is on (a counter
   at character+2172 that L raises): yes -> keeps facing and side-steps (move kind 9), no -> turns to where the
   stick points and runs (kind 8). Off answers no for the player's own character; the lock itself (the target
   object's flag, set from L in 08A32130) is not touched, so the target and the camera stay locked. */
static int g_strafe = 1;
void target_lock_set_strafe(int on) {
    if (on != g_strafe) fprintf(stderr, "target lock: strafe while locked %s\n", on ? "on (the game's way)" : "off (free running)");
    g_strafe = on;
}
static int has_target(uint32_t chr);
/* Attacking while locked (strafe off): the game relied on the strafe to keep the character turned to the target,
   which guns need to hit anything. While an attack button is down, and for a moment after, the player strafes as
   the game does and the facing (character+320) is put on the target at once; the rest of the time it runs freely. */
static volatile int g_attack;   /* input frames left of "attacking" */
uint32_t target_lock_strafe(uint32_t strafe, uint32_t chr) {
    static int said;
    if (g_strafe || !strafe || chr != psp_read32(PLAYER_PTR)) return strafe;
    if (g_attack > 0 && has_target(chr)) return strafe;
    if (!said) { said = 1; fprintf(stderr, "target lock: a strafe step of the player turned into free running\n"); }
    return 0;
}

/* The camera asks 08A2DA38 whether L is held and then swings behind the character. With the strafe off that swing
   only happens while a target is locked (the target object's record at +916 is live): no enemy, no camera pull. */
static int has_target(uint32_t chr) {
    if (chr < 0x08800000u || chr >= 0x0A000000u - 2112u) return 0;
    const uint32_t obj = psp_read32(chr + 2108);
    return obj >= 0x08800000u && obj < 0x0A000000u - 920u && psp_read8(obj + 916) != 0;
}
/* The enemy the player locked (strafe off): the three ids of the game's record at +928. If the game drops the
   target while the lock is latched (a weapon change, say) the same enemy is offered again when it is in the
   game's list (08A17E04 answers with its slot), before the nearest one. */
#include "psprecomp/hle.h"
static struct { int on; uint32_t chr, id[3]; } g_keep;
static volatile int g_want;   /* the player holds the lock (toggle latched or L held), as of the last input frame */
static void keep_update(uint32_t chr) {   /* from the game thread, where the record is read */
    if (g_strafe || chr != psp_read32(PLAYER_PTR)) return;
    if (g_keep.on && ((g_toggle ? !g_latch : !g_want) || g_keep.chr != chr)) g_keep.on = 0;
    if (has_target(chr)) {
        const uint32_t obj = psp_read32(chr + 2108);
        const uint32_t a = psp_read32(obj + 928), b = psp_read32(obj + 932), c = psp_read32(obj + 936);
        if (!g_keep.on || g_keep.id[0] != a || g_keep.id[1] != b || g_keep.id[2] != c) {
            g_keep.on = 1; g_keep.chr = chr; g_keep.id[0] = a; g_keep.id[1] = b; g_keep.id[2] = c;
        }
    }
}
int target_lock_in_play(void);
/* The dodge (action 29, 08A4C6xx) asks for the locked target every frame and turns its direction (character+1796)
   towards it: with the strafe that made a dodge circle the target, without it the dodge is dragged into the enemy. */
uint32_t target_lock_dodge(uint32_t target, uint32_t chr) {
    static int said;
    if (g_strafe || !target || chr != psp_read32(PLAYER_PTR)) return target;
    if (!said) { said = 1; fprintf(stderr, "target lock: a dodge of the player keeps its own direction\n"); }
    return 0;
}
/* The game locks a target when L goes down, not while it stays down: once the locked target is gone (killed, out
   of reach) nothing new is locked. So when the target is lost while the lock is latched, L is let up for a few
   frames and pressed again by us: the nearest target in reach is locked, and with none the lock ends below. */
static volatile int g_pulse;
static unsigned g_pick_frame;   /* last frame the game searched targets for the player: it stops while a menu is open */
/* For the frame rate: is the player's character being played? Counted in game frames: in display ticks a game that
   fell behind for a moment looked like a menu. */
unsigned framerate_frames(void);
static volatile unsigned g_tick, g_pick_tick;
int target_lock_playing(void) {
    static int on; static unsigned since;
    const unsigned t = framerate_frames();
    if (t == g_tick) return on;
    g_tick = t;
    const uint32_t chr = psp_read32(PLAYER_PTR);
    const int driven = chr >= 0x08800000u && chr < 0x0A000000u - 2200u && pad_driven(psp_read32(chr + 2184));   /* the small menus over the field take the controller */
    static int off; off = driven ? 0 : off + 1;
    if (t <= 10 || t - g_pick_tick > 6 || !g_pick_tick || off > 3) { on = 0; since = t; }   /* a menu, a talk, a loading screen: at once */
    else if (!on && t - since >= 12) on = 1;
    return on;
}
uint32_t target_lock_pick(uint32_t slot, uint32_t obj) {
    if (obj < 0x08800000u || obj >= 0x0A000000u - 920u) return slot;
    const uint32_t chr = psp_read32(PLAYER_PTR);
    if (chr < 0x08800000u || chr >= 0x0A000000u - 2112u || psp_read32(chr + 2108) != obj) return slot;
    g_pick_frame = g_frame;
    g_pick_tick = g_tick;
    if (g_strafe) return slot;
    keep_update(chr);
    {   /* Toggle: the latch is the lock. It ends only by the lock button or when nothing can be locked while the
           game is really reading L (lock held byte, object+12, which the game sets each frame it reads L in play).
           In a menu or with the palette open the game does not read L: the record goes, the latch waits, and
           when L is read again it is pressed anew, so the nearest target is locked again. Only frames where the
           game reads L and still has no target count towards letting go (out of reach, nothing left). */
        static unsigned seen; static int miss;
        const int has = has_target(chr), reads = psp_read8(obj + 12) != 0;
        if (!g_latch || has) miss = 0;
        else if (reads && seen != g_frame) {
            miss++;
            if (miss == 2 || miss == 14) g_pulse = 4;
            if (miss > 30) {
                g_latch = 0; g_want = 0; g_keep.on = 0; miss = 0;
            }
        }
        seen = g_frame;
    }
    /* nothing locked but the latch is on (the game dropped the target, e.g. on a weapon change): the enemy that
       was locked is offered again if it is in the list, before the nearest one */
    if (g_toggle && g_latch && g_keep.on && g_keep.chr == chr && !has_target(chr))
        for (uint32_t s = obj + 20; s < obj + 916; s += 56)
            if (psp_read32(s + 12) == g_keep.id[0] && psp_read32(s + 16) == g_keep.id[1] && psp_read32(s + 20) == g_keep.id[2]) {
                return s;
            }
    return slot;
}
/* Coming back from a menu, or any time L goes down again while latched, the game sees a fresh press and a press
   picks a target anew: the lock jumped to another enemy. With a target locked and the latch on, presses are
   swallowed; the latch itself is switched by our own reading of the button. */
uint32_t target_lock_press(uint32_t pressed, uint32_t chr) {
    if (!pressed || g_strafe || !g_toggle || !g_latch || chr != psp_read32(PLAYER_PTR) || !has_target(chr)) return pressed;
    return 0;
}
uint32_t target_lock_camera(uint32_t held, uint32_t chr, uint32_t ra) {
    (void)ra;
    if (g_strafe || chr != psp_read32(PLAYER_PTR)) return held;
    keep_update(chr);
    return has_target(chr) && (held || (g_toggle && g_latch));   /* latched: the camera stays on the target in menus too */
}
/* The list of things that can be locked (08A237D8) is a search volume put in front of the character: the facing
   angle goes to helper+24 and the centre is the character plus a step along it. A locked target that leaves the
   volume is dropped (08A23F60 no longer finds it), which is why turning away lost the lock once the strafe no
   longer kept the character facing it. With the strafe off: while a target is locked the volume is aimed at the
   target (so the lock holds until L lets go, or the target is gone or out of reach); with nothing locked it sits
   on the character, so the nearest target is found in every direction. helper+4 = the character, +28 = its place. */
#include <math.h>
static int lock_place_at(uint32_t chr, float px, float pz, float *dx, float *dz) {
    if (g_strafe || chr != psp_read32(PLAYER_PTR)) return 0;
    keep_update(chr);
    if (!has_target(chr)) return 0;
    const uint32_t obj = psp_read32(chr + 2108);
    const float want = psp_read_f32(obj + 924);
    float best = 1e9f; int ok = 0;
    for (int k = 0; k < 2; k++) {   /* the record keeps two places (+948, +960): the one whose distance agrees with the record's own */
        const uint32_t v = obj + (k ? 960u : 948u);
        const float x = psp_read_f32(v) - px, z = psp_read_f32(v + 8) - pz, d = sqrtf(x * x + z * z);
        const float err = fabsf(d - want);
        if (d > 0.01f && err < best && err < 0.35f * want + 3.0f) { best = err; *dx = x; *dz = z; ok = 1; }
    }
    return ok;
}
static int lock_place(uint32_t helper, float *dx, float *dz) {
    return lock_place_at(psp_read32(helper + 4), psp_read_f32(helper + 28), psp_read_f32(helper + 36), dx, dz);
}
/* The camera's L mode (08AF8C8C) puts itself behind the angle 08A4C8FC gives (the facing, character+320). With the
   strafe the character always faces the target, so that was a lock-on camera; without it the camera needs the
   direction to the target itself. character+304 = its place. */
uint32_t target_lock_cam_angle(uint32_t angle, uint32_t chr) {
    float dx, dz; static int said;
    if (chr < 0x08800000u || chr >= 0x0A000000u - 2200u) return angle;
    if (!lock_place_at(chr, psp_read_f32(chr + 304), psp_read_f32(chr + 312), &dx, &dz)) return angle;
    const uint32_t a = (uint32_t)(int32_t)lrintf(atan2f(dx, dz) * (65536.0f / 6.2831853f)) & 0xFFFFu;
    if (!said) { said = 1; fprintf(stderr, "target lock: the camera looks at the locked target (angle %04X, facing %04X)\n", a, angle & 0xFFFFu); }
    return a;
}
uint32_t target_lock_aim(uint32_t angle, uint32_t helper) {
    float dx, dz; static int said, saidno;
    const uint32_t chr = psp_read32(helper + 4);
    if (!lock_place(helper, &dx, &dz)) {
        if (!g_strafe && chr == psp_read32(PLAYER_PTR) && has_target(chr) && !saidno) { saidno = 1; fprintf(stderr, "target lock: the locked target's place was not recognised, the search keeps the facing\n"); }
        return angle;
    }
    const uint32_t a = (uint32_t)(int32_t)lrintf(atan2f(dx, dz) * (65536.0f / 6.2831853f)) & 0xFFFFu;
    if (g_attack > 0 && has_target(chr)) {   /* attacking: face the target now */
        static int saidf; if (!saidf) { saidf = 1; fprintf(stderr, "target lock: attacking, the character is turned to the target (facing %04X -> %04X)\n", psp_read32(chr + 320) & 0xFFFFu, a); }
        psp_write32(chr + 320, a);
    }
    if (!said) { said = 1; fprintf(stderr, "target lock: the search is aimed at the locked target (angle %04X, facing %04X)\n", a, angle & 0xFFFFu); }
    return a;
}
float target_lock_reach(uint32_t helper) {
    const uint32_t chr = psp_read32(helper + 4);
    if (g_strafe || chr != psp_read32(PLAYER_PTR) || has_target(chr)) return 1.0f;
    return 0.0f;
}

/* "D-pad in play: Palette". In play the game uses the direction keys for the camera, which the right stick
   already does here. The palette is up while Cross is held and the direction keys move in it: Up and Down step
   the column, Left and Right change column (weapons, armor, items). With the option on, a direction key in play
   holds Cross for the player: once the palette is up the keys go to the game as they are held, so a held key
   repeats as it does in the game's own palette, and Cross is let go a moment after the last key. A tap that
   ended before the palette was up is played back. The other buttons pass through, so an item can be used
   while it is up. In menus, and with a palette the player opened themself, the keys are the game's own. */
static int g_dpad_pal;
/* A game menu is open (the START menu's first row included): the game stops searching targets for the player
   (08A17E04, already wrapped by target_lock_pick). Recordings of 29 December 2026 in a field: every frame in seven
   pieces of play, one with the palette up; no frame in three pieces with the menu's first row open. Everything
   else that was tried stays as in play there: the lock check, the character's action, its controller. */
static int menu_open_now(void) { return g_frame - g_pick_frame > 6; }
void target_lock_set_dpad(int on) { g_dpad_pal = on; }
uint32_t target_lock_dpad(uint32_t buttons, int in_play) {
    enum { CROSS = 0x4000u, DIRS = 0x00F0u };
    enum { OPEN_FR = 12, TAP_FR = 3, GAP_FR = 4, LINGER_FR = 30 };
    /* state: 0 idle, 1 Cross held, waiting for the palette, 2 palette up */
    static uint32_t prev, cur, q[4]; static int state, t, qn, tap, lines;
    const uint32_t dirs = buttons & DIRS, fresh = dirs & ~prev;
    prev = dirs;
    const int menu = menu_open_now();
    { static int was = -1, n; if (menu != was && n < 40) { n++; was = menu; fprintf(stderr, "d-pad: a game menu is %s\n", menu ? "open, the direction keys are its own" : "closed"); } }
    if (!g_dpad_pal) { state = 0; qn = 0; return buttons; }
    if (menu) { state = 0; qn = 0; tap = 0; return buttons; }   /* also lets go of Cross if a menu opens while the palette is held */
    if (!state && in_play) {   /* a menu over the field can still count as "in play" (the player's action skips the
                                  lock check): there the controller is not with the character, and the keys are the menu's */
        const uint32_t chr = psp_read32(PLAYER_PTR);
        in_play = chr >= 0x08800000u && chr < 0x0A000000u - 2200u && pad_driven(psp_read32(chr + 2184));
    }
    if (!state) {
        if (!in_play || (buttons & (CROSS | PSP_L))) return buttons;   /* L + a direction is the game's own (first person) */
        if (!fresh) return buttons & ~DIRS;
        if (lines < 6) { lines++; fprintf(stderr, "d-pad: a direction key in play, Cross is held to bring the palette up\n"); }
        state = 1; t = 0; qn = 0; tap = 0;
    }
    uint32_t out = (buttons & ~DIRS) | CROSS;
    if (state == 1) {
        for (uint32_t b = 0x10u; b <= 0x80u; b <<= 1) if ((fresh & b) && qn < 4) q[qn++] = b;
        if (++t >= OPEN_FR) { state = 2; t = 0; if (dirs) qn = 0; }   /* still held: it goes through as it is */
        return out;
    }
    if (tap > 0) { tap--; if (tap > GAP_FR) out |= cur; t = 0; return out; }   /* a played-back tap, then its gap */
    if (qn) { cur = q[0]; q[0] = q[1]; q[1] = q[2]; q[2] = q[3]; qn--; tap = TAP_FR + GAP_FR; out |= cur; t = 0; return out; }
    if (dirs) { t = 0; return out | dirs; }
    if (++t >= LINGER_FR) { state = 0; out &= ~CROSS; }
    return out;
}

/* The palette (Cross held) changes page on L and R. A shoulder button that was already down when Cross went down
   counted as such a press: with the lock latched (we hold L for the player), or R held for a guard or the R arts,
   the palette opened on the item page. The last step before the pad goes to the game: L and R that were down
   before Cross are kept from the game until they are let go, so only a press made with the palette up turns
   the page. The lock does not need the L bit meanwhile (the lock check is answered by target_lock_held). */
uint32_t target_lock_palette_filter(uint32_t buttons) {
    enum { CROSS = 0x4000u, LR = 0x0300u };
    static uint32_t stale; static int was, lines;
    const int cross = (buttons & CROSS) != 0;
    if (!cross) stale = 0;
    else if (!was) {
        stale = buttons & LR;
        if (stale && lines < 6) { lines++; fprintf(stderr, "palette: %s%s held before Cross, kept from the palette\n", (stale & 0x100u) ? "L " : "", (stale & 0x200u) ? "R" : ""); }
    }
    else stale &= buttons;
    was = cross;
    return buttons & ~stale;
}

/* L3 = first person. The game enters its first-person view on L + Right; a press of L3 sends that pair for a few
   frames. Sent after the lock handling, so a Toggle lock does not take it for a press of L. */
static int g_fp_left;
/* first person is on: bit 4 of the player's mode flags (character+532), seen switching with L + Right */
int target_lock_fp_on(void) {
    const uint32_t chr = psp_read32(PLAYER_PTR);
    return chr >= 0x08800000u && chr < 0x0A000000u - 536u && (psp_read32(chr + 532) & 0x10u) != 0;
}
void target_lock_first_person(void) { if (!g_fp_left) g_fp_left = 9; }
uint32_t target_lock_fp_buttons(uint32_t buttons) {   /* L first, then L + Right, then L alone: the game wants L down before Right */
    if (g_fp_left <= 0) return buttons;
    const int k = g_fp_left--;
    buttons |= PSP_L;
    return k <= 6 && k >= 3 ? buttons | 0x0020u : buttons & ~0x0020u;
}
/* The game's "may lock" test (08A2C5D8) looks at the right-hand weapon's kind (character+668): with only a
   left-hand gun it says no and L just swings the camera. With the strafe off the player may lock whatever is
   held, as long as the game's other reasons hold (a target object, not first person / 08A3E520). */
/* A menu or the palette takes the controller away from the character (pad_driven is false), the game then reads
   "L not held" and throws the locked target away. With the strafe off and the lock latched, a target that is
   already locked is kept through that: the lock check answers "held" for the player. Nothing new is locked
   while the controller is away. */
static int menu_keep(uint32_t in) {
    if (g_strafe || !g_toggle || !g_latch || !in || pad_driven(in)) return 0;
    const uint32_t chr = psp_read32(PLAYER_PTR);
    if (chr < 0x08800000u || chr >= 0x0A000000u - 2200u || psp_read32(chr + 2184) != in || !has_target(chr)) return 0;
    static int said; if (!said) { said = 1; fprintf(stderr, "target lock: the controller is with a menu, the locked target is kept\n"); }
    return 1;
}
uint32_t target_lock_can(uint32_t can, uint32_t in) {
    if (!can && menu_keep(in)) return 1;
    if (!can && !g_strafe && pad_driven(in)) {
        const uint32_t chr = psp_read32(PLAYER_PTR);
        if (chr >= 0x08800000u && chr < 0x0A000000u - 2200u && psp_read32(chr + 2184) == in && psp_read32(chr + 2108)
            && !psp_call_guest(0x08A3E520u, chr, 0, 0)) {
            static int said; if (!said) { said = 1; fprintf(stderr, "target lock: locking allowed with this weapon set (the game's own test said no)\n"); }
            can = 1;
        }
    }
    if (can && pad_driven(in)) g_can_frame = g_frame;
    return can;
}
/* back from a menu, the game reads L before the first frame that holds it again: do not let it unlock there */
uint32_t target_lock_held(uint32_t held, uint32_t in) { return held || (g_toggle && g_latch && g_pulse <= 1 && pad_driven(in)) || menu_keep(in); }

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
    if (buttons & (0x8000u | 0x1000u)) g_attack = 24 * psp_sched_vblank_rate(); else if (g_attack > 0) g_attack--;
    const int raw = (buttons & PSP_L) != 0;
    const uint32_t chr = psp_read32(PLAYER_PTR);
    if (g_latch && chr != g_player) g_latch = 0;             /* a new area */
    const int field = g_frame - g_can_frame <= 3 || skips_check(chr);
    if (!g_toggle) { g_latch = 0; g_prev = raw; if (field) g_want = raw; return buttons; }
    if (!field) { g_prev = raw; return buttons; }            /* a menu or cutscene: L is its own, the lock waits */
    if (raw && !g_prev) { g_latch = !g_latch; g_player = chr; }
    g_prev = raw;
    g_want = g_latch;
    if (g_pulse > 0 && g_pulse-- > 1) return buttons & ~PSP_L;   /* L up for three frames, then down again */
    return g_latch ? buttons | PSP_L : buttons & ~PSP_L;
}
