/* Photon Art colour by weapon element: an optional modification, on with a mod whose mod.ini has
 * photon_arts=element (the Boost Photon Colors mod), or pa_element_colours=on in psp2i.ini.
 *
 * The game colours a Photon Art by its level: the art's effect data names a colour per tier of 10 levels,
 * looked up in a 16-entry RGB table at 0x08E988A4 by 0x08AB4F98 (tiers are entries 5-7: blue, red, yellow).
 * Its only caller is at 0x08AB5610, inside 0x08AB5480, where $s5 is the character using the art. That call
 * goes through pa_colour() below (a hand edit in port/gen/recomp_funcs.c).
 *
 * The character's equipped weapon is at character +0x2B0, and the weapon's element is the byte at +0x3C,
 * numbered as the game's own element colour table at 0x08E3D4F0: 0 none, 1 fire, 2 ice, 3 lightning,
 * 4 ground, 5 light, 6 dark (found by comparing light and lightning daggers in memory; the swing trail
 * colours use the same numbers). A weapon with no element gets the green of its swing trail.
 *
 * The colours handed back live in kernel memory the game never uses (as the DLC names do, port/host/dlc_text.c). */
#include "pa_colour.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <psprecomp/mem.h>
#ifdef PSP2I_PAREC
#include "parec.h"
#endif

#define PA_COLOURS 0x08180000u   /* unused kernel memory, zero on every run checked */
#define CHR_WEAPON 0x2B0u
#define WEP_ELEMENT 0x3Cu

static int g_ini, g_mod, g_on, g_logged;
/* bright enough for a Photon Art, the hue of each element as the game draws its swings */
static const uint8_t ELEMENT_RGB[7][3] = {
    { 67, 255, 156 },      /* none: the green of its swing trail (table entry 0: 45,170,104), brightened */
    { 255, 72, 40 },       /* fire */
    { 90, 168, 255 },      /* ice (the lighter blue chosen for the ice trail) */
    { 242, 242, 90 },      /* lightning */
    { 255, 150, 50 },      /* ground */
    { 245, 230, 204 },     /* light: beige white, as for the light slash */
    { 178, 90, 255 },      /* dark */
};

void pa_colour_init(const char *base) {
    char p[1100], line[300];
    snprintf(p, sizeof p, "%s/psp2i.ini", base);
    FILE *f = fopen(p, "r");
    if (f) {
        while (fgets(line, sizeof line, f)) if (!strncmp(line, "pa_element_colours=", 19)) g_ini = !strncmp(line + 19, "on", 2);
        fclose(f);
    }
    g_on = g_ini || g_mod;
    fprintf(stderr, "photon arts: colour by %s\n", g_on ? "weapon element (modification)" : "level (as the game)");
}
void pa_colour_set_mod(int on) { g_mod = on != 0; g_on = g_ini || g_mod; }

uint32_t pa_colour(uint32_t col, uint32_t chr) {
#ifdef PSP2I_PAREC
    parec_note_chr(chr);
#endif
    if (!g_on || !col || chr < 0x08800000u || chr >= 0x0A000000u) return col;
    const uint32_t wep = psp_read32(chr + CHR_WEAPON);
    if (wep < 0x08800000u || wep >= 0x0A000000u) return col;
    const unsigned e = psp_read8(wep + WEP_ELEMENT);
    if (e > 6) return col;
    const uint32_t at = PA_COLOURS + 4 * e;
    for (int k = 0; k < 3; k++) psp_write8(at + k, ELEMENT_RGB[e][k]);
    if (g_logged < 6) { g_logged++; fprintf(stderr, "photon arts: element %u colour used\n", e); }
    return at;
}
