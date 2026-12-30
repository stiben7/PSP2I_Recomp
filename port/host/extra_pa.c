#define _GNU_SOURCE   /* memmem */
/* Additional Photon Arts for melee and ranged weapons: melee weapons and guns get two more Photon Art
 * slots, R+Triangle and R+Square, chosen in the game's own Photon Art menu like a rod's techniques, with
 * the rod's R tab, R names and icons on the palette. R1 is their R; R2 is guard (technique weapons
 * included). A folder mod switches it on: extra_photon_arts=on in its mod.ini (port/host/mods.c); off,
 * nothing here changes. The hand edits it needs in the generated code are port/patches/extra_pa_gen.patch.
 *
 * What the game does (found by recording play and watching memory, December 2026):
 *  - The player character is pointed to from 0x08ED52F8. The weapon in its hands is the object pointed
 *    to from character +0x2B0, which holds a copy of the weapon's 36-byte inventory record at +40 and
 *    the item header at +44 (+45 = weapon type: 1-13 melee, 14-23 guns, 24 and up techniques).
 *  - A melee weapon or gun keeps its Photon Art at record +25 and its level at +26; bytes 27-33 are
 *    unused (zero) and are copied with the record everywhere, saves included. A technique weapon keeps
 *    four (technique, level) pairs from +24, slots 0-3 = Square, Triangle, R+Square, R+Triangle.
 *  - Using a Photon Art disk in the menu (0x089F2E00) opens the slot window only for rods (a hand edit
 *    at 089F2F0C opens it for melee/gun too); the cursor goes through 0x089F3000, which maps it to a slot
 *    (hand edit at 089F30F0 for melee/gun: extra_pa_window_slot) and sends it to the weapon's "put art in
 *    slot" method (table +248: melee 0x08AA55D4, gun 0x08AA286C; hand edits call extra_pa_set_hook, which
 *    keeps R+Triangle in bytes 27/28 and R+Square in 29/30). The "which slot holds this art" method
 *    (+136: 0x08AA639C, 0x08AA3A3C) also reports those (extra_pa_find_hook).
 *  - The player's action state is the byte at character +488: 1 standing, 8 moving, 2 attack (Square),
 *    3 Photon Art (Triangle), 30 guard. The Photon Art state reads record +25/+26 when it starts.
 *
 * In play: while R1 is held, Triangle swaps the R+Triangle art into +25/+26, and Square swaps the
 * R+Square art in and reaches the game as Triangle. Swaps are made or undone only while the player is not
 * attacking, and undone when R1 is let go, so the inventory keeps the normal art in +25/+26. */
#include "extra_pa.h"

/* read by a hand edit in gen/recomp_funcs.c (089F2F0C): melee/gun open the slot window */
int g_extra_pa_window;

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <psprecomp/mem.h>
#include <psprecomp/cpu.h>

#define PLAYER_PTR 0x08ED52F8u
#define CHR_WEAPON 0x2B0u   /* the held weapon object; its record copy is at +40 */
#define CHR_STATE 488u
#define P_R 0x0200u
#define P_TRI 0x1000u
#define P_SQU 0x8000u
#define REC_TYPE 5      /* record +5: weapon type */
#define HAS_ART 24  /* record +24: the weapon type again while it has an art, 0 when its art was removed */
#define ART 25          /* record +25/+26: the Photon Art the game uses, and its level */
#define R_TRI 27        /* +27/+28: the L+Triangle art and its level; +29/+30: L+Square. An art's first level is
                         * stored as 0, so a filled slot has the top bit of its art byte set (slots written before
                         * that, with a level above 0, count as filled too) */
#define R_SQU 29
#define REC_HAND 23     /* record +23: 0 both hands, 1 right hand, 2 left hand */
#define CHR_LEFT 0x2B4u /* the left-hand weapon object (0 when there is none) */

static int g_on, g_logs;
static struct { int on; uint32_t rec, id; uint8_t b24, pa, lv, slot; } g_swap;   /* what to put back */
/* A melee art's glow and particles come from a per-character effect record (list at *0x08ED8CC4, +12
 * weapon type, +13 art, +14 level) that the game builds only when an art is set on the weapon
 * (0x08AA560C calls 0x08AB4DC8(character slot, type, art, level)). So a swap queues that call, and the
 * game thread makes it (HUD hand edit at 0x089E6940) */
static struct { int on; uint32_t key, type, art, lv; } g_fx;
static void fx_queue(uint32_t rec, uint8_t art, uint8_t lv) {
    const uint8_t type = psp_read8(rec + REC_TYPE);
    if (type < 1 || type > 13) return;   /* melee only: guns never call the effect setter */
    g_fx.key = (uint32_t)(int32_t)(int8_t)psp_read8(rec - 40 + 32);
    g_fx.type = type; g_fx.art = art; g_fx.lv = lv; g_fx.on = 1;
}
int extra_pa_fx(uint32_t out[4]) {
    if (!g_fx.on) return 0;
    g_fx.on = 0; out[0] = g_fx.key; out[1] = g_fx.type; out[2] = g_fx.art; out[3] = g_fx.lv;
    return 1;
}

static int valid(uint32_t a) { return a >= 0x08800000u && a < 0x0A000000u; }
static int melee_or_gun(uint8_t t) { return t >= 1 && t <= 23; }
static int is_gun(uint8_t t) { return t >= 14 && t <= 23; }   /* a gun's own art (its bullet) is on Square, not Triangle */
static int is_tech(uint8_t t) { return t >= 24 && t <= 26; }  /* rod, wand, tech mag: one class, four (technique, level) pairs */
static int xhas(uint32_t at) { return (psp_read8(at) & 0x80) || psp_read8(at + 1); }   /* is this slot of ours filled */
static uint8_t xart(uint32_t at) { return psp_read8(at) & 0x7F; }
/* does this weapon take the extra arts: every melee weapon, and the guns held in both hands or the right. A
 * left-hand gun keeps the game's single art */
static int extras(uint32_t obj) {
    const uint8_t t = psp_read8(obj + 45);
    return melee_or_gun(t) && !(is_gun(t) && psp_read8(obj + 40 + REC_HAND) == 2);
}
/* where a weapon keeps the art of one of our slots (the game's slot numbers: 3 = arts button + Triangle,
 * 2 = arts button + Square): 0 = not ours */
static uint32_t xslot(uint32_t obj, uint32_t slot) {
    if (!extras(obj)) return 0;
    return slot == 3 ? R_TRI : slot == 2 ? R_SQU : 0;
}
static const char *xname(uint32_t slot) { return slot == 3 ? "L+Triangle" : "L+Square"; }
static int g_r1_now;   /* R1 held this frame with a melee weapon or gun in hand (for the HUD) */
static int g_tech_guard;   /* R2 alone held with a technique weapon: guard */
static int g_hud_two;      /* a melee weapon or gun is held, mod in play, not guarding: the palette takes the two looks below */
/* The HUD's four name boxes read four fixed buffers (0x08ED8E18 + 52 * slot: Square, Triangle, and the same
 * two with R). The game writes a technique's name there only when it is linked or the weapon is equipped
 * (0x08ACCFB0), so after a technique weapon's halves are swapped the names of the two slots it uses are
 * written again: queued here, built by the game's name builder on the game thread (hand edit at 089E6940) */
static struct { volatile int n; uint32_t buf[2], word[2]; } g_nj;
static void tech_names(uint32_t rec) {
    const int base = psp_read8(rec + REC_HAND) == 2 ? 2 : 0;   /* a left-hand weapon is used through slots 2-3 */
    for (int i = 0; i < 2; i++) {
        const uint8_t b = psp_read8(rec + 24 + 2 * (base + i));   /* 0 = empty, else group * 8 + number + 1 */
        g_nj.buf[i] = 0x08ED8E18u + 52u * (uint32_t)(base + i);
        g_nj.word[i] = b ? (6u | (uint32_t)(((b - 1) >> 3) + 1) << 8 | (uint32_t)((b - 1) & 7) << 16
                               | (uint32_t)psp_read8(rec + 25 + 2 * (base + i)) << 24) : 0;
    }
    g_nj.n = 2;
}
int extra_pa_name_jobs(uint32_t out[2][2]) {
    const int n = g_nj.n;
    if (!n) return 0;
    for (int i = 0; i < n; i++) { out[i][0] = g_nj.buf[i]; out[i][1] = g_nj.word[i]; }
    g_nj.n = 0;
    return n;
}
static int g_hud_names = -1;   /* for the HUD's name boxes: -1 the game's own R flag, else 0/1 = the plain / the R names */
static int g_hud_r = -1;   /* for the HUD's state machine: -1 game's own, else 0/1 = R1 up/down */
int extra_pa_slot_item(uint32_t obj, uint32_t slot, uint32_t *item_word);

static void undo(void);
void extra_pa_init(const char *base) { (void)base; }

void extra_pa_set_mod(int on) {
    on = on != 0;
    if (on == g_on) return;
    if (!on) undo();
    g_on = g_extra_pa_window = on;
    fprintf(stderr, "extra pa: %s\n", on ? "on (four art slots on every weapon; the arts button calls the extra two)" : "off");
}

/* the slot window's cursor for a melee weapon or gun: 0 Triangle, 1 Square, 2 R+Triangle, 3 R+Square.
 * Returns the slot to send (1, 3, 2), -2 to assign nothing (Square), -1 for anything else (game's code) */
int extra_pa_window_slot(uint32_t obj, uint32_t cursor) {
    if (!g_extra_pa_window || !valid(obj) || !extras(obj)) return -1;
    const uint8_t t = psp_read8(obj + 45);
    if (g_logs++ < 60) fprintf(stderr, "extra pa: window pick %u on type %u\n", cursor, t);
    if (cursor == 2) return 3;
    if (cursor == 3) return 2;
    if (is_gun(t)) return cursor == 1 ? 0 : -2;   /* gun: Square is its own art; plain Triangle assigns nothing */
    return cursor == 0 ? 1 : -2;                  /* melee: Triangle is its own art; plain Square (normal attack) nothing */
}

/* after the weapon's "which slot holds this art" (+136): if the game found nothing, look in the R slots */
void extra_pa_find_hook(uint32_t obj, uint32_t item) {
    if (!g_extra_pa_window || (int32_t)psp_cpu.r[PSP_REG_V0] >= 0 || !valid(obj) || !valid(item)) return;
    const uint8_t kind = psp_read8(item), type = psp_read8(obj + 45);
    if ((kind != 4 && kind != 5) || !extras(obj) || psp_read8(item + 1) != type) return;
    const uint32_t rec = obj + 40; const uint8_t pa = psp_read8(item + 2);
    for (uint32_t slot = 3; slot >= 2; slot--) {
        const uint32_t o = xslot(obj, slot);
        if (o && xhas(rec + o) && xart(rec + o) == pa) { psp_cpu.r[PSP_REG_V0] = slot; return; }
    }
}

/* before the weapon's "put art in slot" (+248): slots 3 (R+Triangle) and 2 (R+Square) are ours */
int extra_pa_set_hook(uint32_t obj, uint32_t item, uint32_t slot) {
    if (!g_extra_pa_window || !valid(obj) || !valid(item)) return 0;
    const uint32_t xo = xslot(obj, slot);
    if (!xo) return 0;
    /* from here the pick is ours: the game's own setter ignores the slot and would put the art in the
     * weapon's main slot, so a pick that cannot be stored is dropped, never handed on */
    const uint8_t kind = psp_read8(item), type = psp_read8(obj + 45);
    const uint8_t pa = psp_read8(item + 2), lv = psp_read8(item + 3);
    if ((kind != 4 && kind != 5) || psp_read8(item + 1) != type || pa >= (is_gun(type) ? 16 : 7)) {
        fprintf(stderr, "extra pa: %s not stored on weapon %x (type %u): item kind %u type %u art %u lv %u\n", xname(slot),
                psp_read32(obj + 40), type, kind, psp_read8(item + 1), pa, lv);
        return 1;
    }
    const uint32_t at = obj + 40 + xo;
    psp_write8(at, pa | 0x80); psp_write8(at + 1, lv);
    fprintf(stderr, "extra pa: %s = art %u lv %u on weapon %x (type %u)\n", xname(slot),
            pa, lv, psp_read32(obj + 40), type);
    return 1;
}

/* before the weapon's "clear slot" (+252: melee 0x08AA58D4, gun 0x08AA2C64). The game's own clear ignores
 * the slot and empties the weapon's art, so choosing an art that is already on R+Triangle (slot 3) or
 * R+Square (slot 2) took it from the wrong place. Here those slots empty their R bytes instead, like a
 * rod's R techs */
int extra_pa_clear_hook(uint32_t obj, uint32_t slot) {
    if (!g_extra_pa_window || !valid(obj)) return 0;
    const uint32_t xo = xslot(obj, slot);
    if (!xo) return 0;
    const uint32_t at = obj + 40 + xo;
    if (!xhas(at)) return 1;   /* ours and already empty: the game's clear would empty the main art */
    fprintf(stderr, "extra pa: %s cleared (was art %u lv %u) on weapon %x\n", xname(slot),
            xart(at), psp_read8(at + 1), psp_read32(obj + 40));
    psp_write8(at, 0); psp_write8(at + 1, 0);
    return 1;
}

/* the game's "may this weapon use slot N" (0x08820634): a wand (right hand) may use slots 0-1 and a tech mag
 * (left hand) slots 2-3 only, though both are the rod's class with room for four techniques. With the mod
 * every technique weapon may fill all four: the other two are its arts-button techniques */
int extra_pa_all_slots(uint32_t slot) { return g_extra_pa_window && (slot & 0xFF) < 4; }

/* the menu's "remove art from slot" (0x08A295F0, called from 0x089F3000 with the weapon object in s0):
 * for a melee weapon or gun it gives up when record +24 says the weapon has no art of its own, so an R art
 * could not be removed from a weapon whose main art was removed. For slots 2/3 holding an R art the hand
 * edit sends the remove request (0x08A27074, what 0x08A295F0 does once its checks pass) itself. (Setting
 * +24 for the call instead was wrong: the request keeps a copy of the record and writes it back later, so
 * the removed main art came back in the menu.) */
int extra_pa_remove_direct(uint32_t obj, uint32_t slot) {
    if (!g_extra_pa_window || !valid(obj)) return 0;
    const uint32_t xo = xslot(obj, slot);
    if (!xo || !xhas(obj + 40 + xo)) return 0;
    return psp_read8(obj + 40 + HAS_ART) == 0;
}

static void undo(void) {
    if (!g_swap.on) return;
    const uint32_t rec = g_swap.rec;
    if (psp_read32(rec) == g_swap.id && g_swap.slot == 0xFF) {   /* a technique weapon: its two halves back */
        const uint32_t a = psp_read32(rec + 24), b = psp_read32(rec + 28);
        psp_write32(rec + 24, b); psp_write32(rec + 28, a);
        tech_names(rec);
    } else if (psp_read32(rec) == g_swap.id) {
        psp_write8(rec + HAS_ART, g_swap.b24); psp_write8(rec + ART, g_swap.pa); psp_write8(rec + ART + 1, g_swap.lv);
        if (g_swap.b24) fx_queue(rec, g_swap.pa, g_swap.lv);
    }
    g_swap.on = 0;
}

int extra_pa_on(void) { return g_on; }
static int g_play;   /* in play (L1 calls the arts); else a menu or cutscene, where R is only the game's R */
void extra_pa_play(int on) { g_play = on; }

/* The game's slot window ("Which button will you assign to this Photon Art?") names the two extra rows
   "R button + (triangle) button" and "R button + (square) button" (UTF-16, in the menu text the game keeps in its
   heap). With the mod on the extra arts are on L1, so the R of those two lines becomes L, and R again with the mod
   off. The text can move, so the two places are found by their whole wording and checked every frame; a new search
   at most every three seconds, and none at all while the mod is off and nothing was changed. */
static void slot_text(void) {
    static const uint8_t mid[] = { ' ',0, 'b',0,'u',0,'t',0,'t',0,'o',0,'n',0, ' ',0, '+',0, ' ',0 };            /* after the letter */
    static const uint8_t end[] = { ' ',0, 'b',0,'u',0,'t',0,'t',0,'o',0,'n',0, 0,0 };                            /* after the shape */
    static uint32_t at[4]; static int n, touched; static unsigned tick, next;
    const uint8_t want = g_on ? 'L' : 'R';
    uint8_t *ram = psp_mem.ram;
    if (!ram || (!g_on && !touched)) return;
    const uint32_t lo = 0x00800000u, hi = 0x02000000u - 64u;
    tick++;
    int ok = n > 0;
    for (int i = 0; i < n && ok; i++) {
        const uint8_t *q = ram + at[i];
        ok = (q[0] == 'R' || q[0] == 'L') && q[1] == 0 && !memcmp(q + 2, mid, sizeof mid) && !memcmp(q + 2 + sizeof mid + 2, end, sizeof end);
    }
    if (!ok) {
        if (tick < next) return;
        next = tick + 180; n = 0;
        const uint8_t *p = ram + lo, *stop = ram + hi;
        while (n < 4 && (p = memmem(p, (size_t)(stop - p), mid, sizeof mid)) != NULL) {
            const uint8_t *q = p - 2;   /* the letter */
            const uint8_t *sh = p + sizeof mid;
            if ((q[0] == 'R' || q[0] == 'L') && q[1] == 0 && q[-1] == 0 && q[-2] == 0 && sh[1] == 0x25 && (sh[0] == 0xB3 || sh[0] == 0xA1) && !memcmp(sh + 2, end, sizeof end))
                at[n++] = (uint32_t)(q - ram);
            p += 2;
        }
        if (!n) return;
        fprintf(stderr, "extra pa: the slot window's two extra rows found (%d), they read \"%c button + ...\"\n", n, want);
    }
    for (int i = 0; i < n; i++) if (ram[at[i]] != want) { ram[at[i]] = want; touched = 1; }
}

/* r1 = the button that calls the extra arts (L1 in play, see sdl_main.c), r2 = the game's own R (R1 or R2) */
uint32_t extra_pa_frame(uint32_t game, int r1, int r2, int touch_r, int menu_open) {
    slot_text();
    if (!g_on) return game;
    const uint32_t chr = psp_read32(PLAYER_PTR);
    /* g_r1_now / g_hud_r / g_tech_guard are read by the game thread: each is written once per frame with
     * its final value (never cleared first), so the game never sees a passing value */
#define EPA_IDLE() do { g_r1_now = 0; g_hud_r = -1; g_hud_names = -1; g_hud_two = 0; g_tech_guard = 0; } while (0)
    if (menu_open || !valid(chr)) { EPA_IDLE(); undo(); return game; }
    const uint32_t rwep = psp_read32(chr + CHR_WEAPON), lwep = psp_read32(chr + CHR_LEFT);
    const uint8_t state = psp_read8(chr + CHR_STATE);
    const uint8_t rtype = valid(rwep) ? psp_read8(rwep + 40 + REC_TYPE) : 0;
    uint8_t ltype = valid(lwep) && psp_read8(lwep + 40 + 4) == 1 ? psp_read8(lwep + 40 + REC_TYPE) : 0;
    if (!melee_or_gun(ltype) && !is_tech(ltype)) ltype = 0;   /* a shield, or nothing */
    const int lgun = is_gun(ltype);   /* a left-hand gun has no extra arts: while it is in use the arts button does nothing */
    if (!rtype && !ltype) { EPA_IDLE(); undo(); return game; }
    /* a rod (a technique weapon for both hands): the arts button is its R (R techs); the game's R alone
     * guards. The game lets a rod guard on R only while both its R slots are empty (0x08A4CAB8), so that
     * R passes the check (hand edit) */
    const int rod = rtype >= 24 && psp_read8(rwep + 40 + REC_HAND) == 0;
    /* the game's R stays "the reason R is held" until the arts button is pressed: the game's R flag can
     * outlast the button by a few game frames, and the game and this input loop do not run in step */
    static int r2_src;
    if (!rod || r1 || !g_play) r2_src = 0; else if (r2) r2_src = 1;
    if (rod) {
        game = (game & ~P_R) | ((r1 || r2 || touch_r) ? P_R : 0);
        g_r1_now = 0; g_hud_two = 0; g_tech_guard = r2_src; g_hud_r = g_hud_names = r2_src ? 0 : -1; undo(); return game;
    }
    /* every other setup: the game's R is R1/R2 and picks the left-hand weapon while held, as in the game;
     * the arts button calls the extra arts of the weapon in use, the left one while R is held */
    const int game_r = r2 || touch_r;
    game = (game & ~P_R) | (game_r ? P_R : 0);
    g_tech_guard = 0;
    const uint32_t wep = (game_r && ltype) || !rtype ? lwep : rwep;
    const uint8_t type = wep == lwep ? ltype : rtype;
    const uint32_t rec = wep + 40;
    const uint32_t id = psp_read32(rec);
    if (g_swap.on && (g_swap.rec != rec || g_swap.id != id)) undo();   /* weapon changed: put the old one back if its copy is still there */
    g_r1_now = r1;
    /* the HUD shows the arts tab and names, and not while guarding (the game's guard display keeps its
     * own branch) */
    g_hud_two = state != 30;
    g_hud_r = state != 30 ? (r1 ? 1 : 0) : -1;
    /* the name boxes hold a technique weapon's four names, two for R up and two for R down: without the
     * arts button they follow the game's R, with it they show the weapon's other pair */
    /* a technique weapon's names are written again at each swap (tech_names), so its name boxes
     * follow the game's own R; a melee weapon's or gun's follow the arts button */
    g_hud_names = is_tech(type) ? -1 : g_hud_r;
    if ((!melee_or_gun(type) && !is_tech(type)) || (wep == lwep && lgun)) {
        g_r1_now = 0; if (wep == lwep) g_hud_r = g_hud_names = 0;
        if (state != 2 && state != 3) undo();
        return game;
    }
    if (is_tech(type)) {
        /* a wand or tech mag: its own two techniques are one half of the record's four pairs (wand the
         * first, mag the second) and the arts-button two the other half, so the arts button swaps the
         * halves and Triangle/Square go to the game as they are. Swapped and put back only while the
         * player stands or moves */
        const int idle = state == 1 || state == 8;
        if (r1 && !g_swap.on && idle) {
            const uint32_t a = psp_read32(rec + 24), b = psp_read32(rec + 28);
            psp_write32(rec + 24, b); psp_write32(rec + 28, a);
            g_swap.on = 1; g_swap.rec = rec; g_swap.id = id; g_swap.slot = 0xFF; tech_names(rec);
            if (g_logs++ < 60) fprintf(stderr, "extra pa: arts button on technique weapon %x (type %u, %s hand): its other two techniques are in\n",
                                       id, type, wep == lwep ? "left" : "right");
        } else if (!r1 && g_swap.on && idle) undo();
        return game;
    }
    const int busy = state == 2 || state == 3;
    /* which of our slots does this press want? The art fires on the weapon's own art button (melee
     * Triangle, gun Square), so the other button is handed to the game as that one */
    const uint32_t art_btn = is_gun(type) ? P_SQU : P_TRI;
    int want = 0;
    if (r1) {
        if ((game & P_SQU) && xhas(rec + R_SQU)) { want = R_SQU; game = (game & ~(P_SQU | P_TRI)) | art_btn; }
        else if ((game & P_TRI) && xhas(rec + R_TRI)) { want = R_TRI; game = (game & ~(P_SQU | P_TRI)) | art_btn; }
    }
    if (!r1 && !want) { if (!busy) undo(); return game; }
    static uint32_t prev_game;   /* each new press of an R art (not one that continues a PA) rebuilds its effect, which a use spends */
    const int pressed = (game & ~prev_game & (P_SQU | P_TRI)) != 0;
    prev_game = game;
    if (!want || busy) return game;
    if (g_swap.on && g_swap.slot == want) { if (pressed) fx_queue(rec, psp_read8(rec + ART), psp_read8(rec + ART + 1)); return game; }
    undo();
    g_swap.on = 1; g_swap.rec = rec; g_swap.id = id; g_swap.slot = (uint8_t)want;
    g_swap.b24 = psp_read8(rec + HAS_ART); g_swap.pa = psp_read8(rec + ART); g_swap.lv = psp_read8(rec + ART + 1);
    psp_write8(rec + HAS_ART, type);   /* a weapon with no art of its own has 0 here, and its art button then does nothing */
    psp_write8(rec + ART, xart(rec + want)); psp_write8(rec + ART + 1, psp_read8(rec + want + 1));
    fx_queue(rec, xart(rec + want), psp_read8(rec + want + 1));
    if (g_logs++ < 60) fprintf(stderr, "extra pa: %s on weapon %x type %u: art %u lv %u (normal %u lv %u)\n",
                               want == R_TRI ? "L+Triangle" : "L+Square", id, type,
                               psp_read8(rec + ART), psp_read8(rec + ART + 1), g_swap.pa, g_swap.lv);
    return game;
}

/* the HUD (0x089E6940, after it picked the Triangle and Square icons for the held weapon): while R1 is
 * held, show the R arts instead (melee icons are the art number + 1; a gun's bullet icon is 21) and
 * tell the name boxes R is held (s3). The game fills the HUD's name buffers only for the slots a
 * weapon has, so for a melee weapon or gun with R arts it gets them here, built by the game's own
 * name builder (0x08ACD5F8) from the slot items. Returns bits: 1/2 = build the R+Square/R+Triangle
 * name from item_word[0]/[1]; 4/8 = clear it. */
int extra_pa_hud(uint32_t obj, uint32_t *tri, uint32_t *squ, uint32_t *r, uint32_t item_word[2]) {
    static uint32_t last_key[2], last_obj;
    if (!g_on || !valid(obj)) return 0;
    const uint8_t type = psp_read8(obj + 45);
    if (!extras(obj)) { last_obj = 0; return 0; }
    const uint32_t rec = obj + 40;
    int bits = 0;
    for (int k = 0; k < 2; k++) {   /* k 0 = slot 2 (R+Square), 1 = slot 3 (R+Triangle) */
        const uint32_t at = rec + (k ? R_TRI : R_SQU);
        const uint32_t key = xhas(at) ? (psp_read32(rec) << 16 | (0x80u | xart(at)) << 8 | psp_read8(at + 1)) : 0;
        const uint32_t buf = k ? 0x08ED8EB4u : 0x08ED8E80u;   /* rebuilt too if the game emptied it */
        if (obj == last_obj && key == last_key[k] && (!key || psp_read16(buf) != 0)) continue;
        last_key[k] = key;
        if (!key) { bits |= 4 << k; continue; }
        uint32_t w;
        if (extra_pa_slot_item(obj, k ? 3 : 2, &w)) { item_word[k] = w; bits |= 1 << k; }
    }
    last_obj = obj;
    if (!g_r1_now) return bits;
    const int t = xhas(rec + R_TRI), q = xhas(rec + R_SQU);
    *r = 1;
    /* an empty R slot shows the technique weapons' empty icon (58) */
    if (is_gun(type)) { *tri = t ? 21 : 58; *squ = q ? 21 : 58; return bits; }
    *tri = t ? xart(rec + R_TRI) + 1u : 58;
    *squ = q ? xart(rec + R_SQU) + 1u : 58;
    return bits;
}

/* the weapon's "slot as an item" (+44: melee 0x08AA5F5C, gun 0x08AA383C), asked for slots 1, 0, 3, 2 by
 * the palette: give slots 3 and 2 the R arts, in the form the game uses for slot 1 (melee: 4, type, art)
 * or slot 0 (gun: 5, type - 13, art - 1). Returns 0 to let the game answer. */
int extra_pa_slot_item(uint32_t obj, uint32_t slot, uint32_t *item_word) {
    if (!g_extra_pa_window || !valid(obj)) return 0;
    const uint8_t type = psp_read8(obj + 45);
    const uint32_t xo = xslot(obj, slot);
    if (!xo) return 0;
    const uint32_t at = obj + 40 + xo;
    const uint8_t art = xart(at);
    if (!xhas(at)) return 0;
    *item_word = is_gun(type) ? (5u | (uint32_t)(type - 13) << 8 | (uint32_t)(uint8_t)(art - 1) << 16)
                              : (4u | (uint32_t)type << 8 | (uint32_t)art << 16);
    return 1;
}

/* the HUD state machine (0x089E5870, hand edits at 089E5BB8 / 089E5C20): -1 = leave it to the game */
int extra_pa_hud_r(void) { return g_hud_r; }
int extra_pa_hud_names(void) { return g_hud_names; }
/* does this weapon open the four-row slot window (hand edit at 089F2F0C; the game opens it for rods only) */
int extra_pa_window_for(uint32_t obj) {
    if (!g_extra_pa_window || !valid(obj)) return 0;
    return extras(obj) || is_tech(psp_read8(obj + 45));
}

/* the palette's look for a melee weapon or gun (hand edit at 089E5C20; game_r = the game's own R flag).
   The game has one look for "R held": tab lit, left-hand cell lit, main cell dimmed. With the extra arts on
   their own button that is two things, so it is split: 1 = the arts button is held: only the tab lights (the
   left-hand weapon is not what the button uses); 2 = the game's R is held: the left-hand cell lights and the
   main one dims, the tab stays as it is (its letter is the arts button's). 0 = neither, -1 = the game's own. */
int extra_pa_hud_look(int game_r) {
    if (!g_on || !g_hud_two || g_hud_r < 0) return -1;
    /* 3 = both: the left-hand weapon's extra arts are up, so the tab lights and the left-hand cell stays lit */
    return g_hud_r == 1 ? (game_r ? 3 : 1) : game_r ? 2 : 0;
}

/* the weapon box's "is a technique weapon" test (0x089E55F8): every melee weapon and gun gets the R tab */
int extra_pa_obj_has_r(uint32_t obj) {
    return g_on && valid(obj) && extras(obj);   /* every melee weapon and gun, like a rod */
}

/* the rod's "may guard" check (0x08A4CAB8): passes while R2 alone is held */
int extra_pa_tech_guard(void) { return g_tech_guard; }

/* Keeping the R arts' effects loaded. The game loads an art's effect files (glow, particles) only when
 * the art is set on the weapon: 0x08AAD47C(type + 3, art, 0, 1) takes a use of them (loading them, which
 * takes a while, if nobody has them), and 0x08AAE1EC(type + 3, art) gives the use back. Built only when
 * pressed, an R art's effect was not loaded in time for its first phase. So while a melee weapon with R
 * arts is held, this keeps a use of each R art's effect; the HUD hand edit makes the calls the returned
 * ops ask for: op[0] 1 = take a use, 0 = give it back; op[1] type, op[2] art. A new character object (a
 * new area, where the game drops its effects) forgets the old uses instead of giving them back. */
static struct { int on; uint32_t type, art; } g_pin[2];
static uint32_t g_pin_chr;
int extra_pa_pin_ops(uint32_t ops[4][3]) {
    int n = 0;
    uint32_t want_type = 0, want_art[2] = { 0, 0 }; int want_on[2] = { 0, 0 };
    const uint32_t chr = psp_read32(PLAYER_PTR);
    if (chr != g_pin_chr) { g_pin_chr = chr; g_pin[0].on = g_pin[1].on = 0; }
    if (g_on && valid(chr)) {
        const uint32_t wep = psp_read32(chr + CHR_WEAPON);
        if (valid(wep)) {
            const uint32_t rec = wep + 40;
            const uint8_t type = psp_read8(rec + REC_TYPE);
            if (type >= 1 && type <= 13) {
                want_type = type;
                for (int k = 0; k < 2; k++) {
                    const uint32_t at = rec + (k ? R_TRI : R_SQU);
                    if (xhas(at) && xart(at) < 7) { want_on[k] = 1; want_art[k] = xart(at); }
                }
            }
        }
    }
    for (int k = 0; k < 2; k++) {
        const int same = g_pin[k].on && want_on[k] && g_pin[k].type == want_type && g_pin[k].art == want_art[k];
        if (same) continue;
        if (g_pin[k].on) { ops[n][0] = 0; ops[n][1] = g_pin[k].type; ops[n][2] = g_pin[k].art; n++; g_pin[k].on = 0; }
        if (want_on[k]) {
            ops[n][0] = 1; ops[n][1] = want_type; ops[n][2] = want_art[k]; n++;
            g_pin[k].on = 1; g_pin[k].type = want_type; g_pin[k].art = want_art[k];
            if (g_logs++ < 60) fprintf(stderr, "extra pa: keeping the effect of art %u (weapon type %u) loaded\n", want_art[k], want_type);
        }
    }
    return n;
}

/* The HUD flashes the Triangle box (0x089E7604, or 0x089E76F0 for guns) or the Square box (0x089E7588, or
 * 0x089E7680 for guns) for the button the game
 * was given. An R art goes to the game on the weapon's art button, so while one is in use the flash is
 * sent to the button pressed: 1 = Triangle's flash to Square (a melee weapon's R+Square), 2 = Square's
 * flash to Triangle (a gun's R+Triangle) */
int extra_pa_glow_redirect(void) {
    if (!g_on || !g_swap.on) return 0;
    const uint8_t type = psp_read8(g_swap.rec + REC_TYPE);
    if (type >= 1 && type <= 13 && g_swap.slot == R_SQU) return 1;
    if (is_gun(type) && g_swap.slot == R_TRI) return 2;
    return 0;
}
