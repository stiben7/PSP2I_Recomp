#include "race_mod.h"
#include <psprecomp/mem.h>
#include <psprecomp/cpu.h>
#include <stdio.h>

static int g_pick;

static uint32_t rec_addr(void) {      /* the character being played: block pointer at 0x08ED5010, record at +0x4A0 */
    const uint32_t blk = psp_read32(0x08ED5010u);
    if (blk < 0x08800000u || blk >= 0x09FF0000u) return 0;
    const uint32_t rec = blk + 0x4A0u;
    /* a real record: a race 0-4, and ear, face and hair parts where they belong */
    if (psp_read8(rec) > 4u || ((psp_read32(rec + 0x14u) >> 24) & 15u) != 3u || ((psp_read32(rec + 0x18u) >> 24) & 15u) != 4u || ((psp_read32(rec + 0x1Cu) >> 24) & 15u) != 5u) return 0;
    return rec;
}
static int in_salon(void) {           /* the game's own answer (function 08A0F914) */
    const uint32_t o = psp_read32(0x08ED5290u);
    return o >= 0x08800000u && o < 0x09FF0000u && psp_read8(o + 68u) != 0;
}
const char *race_name(int r) {
    static const char *const N[5] = { "Human", "Newman", "Cast", "Beast", "Deuman" };
    return r >= 0 && r < 5 ? N[r] : "-";
}
int race_can_pick(void) { return in_salon() && rec_addr() != 0; }
int race_current(void) { const uint32_t rec = rec_addr(); return rec ? (int)psp_read8(rec) : -1; }
int race_pick(void) {
    if (g_pick && !race_can_pick()) { g_pick = 0; fprintf(stderr, "race: left the salon without saving: the pick is dropped\n"); }
    return g_pick;
}
void race_set_pick(int p) {
    if (!race_can_pick()) return;
    g_pick = p < 1 || p > 5 || p - 1 == race_current() ? 0 : p;     /* the race it already is: nothing to save */
}
int race_save(void) {
    const uint32_t rec = rec_addr();
    if (!g_pick || !rec || !in_salon()) return 0;
    const int was = (int)psp_read8(rec);
    psp_write8(rec, (uint8_t)(g_pick - 1));
    fprintf(stderr, "race: %s written into the character's record at %08X (was %s); the game's next save keeps it\n", race_name(g_pick - 1), rec, race_name(was));
    g_pick = 0;
    return 1;
}
