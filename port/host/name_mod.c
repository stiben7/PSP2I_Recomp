#include "name_mod.h"
#include "race_mod.h"
#include <psprecomp/mem.h>
#include <stdio.h>

/* The character's record: block pointer at 0x08ED5010, the name at +0x420, the title at +0x460, the race at +0x4A0.
   The one in the room: object pointer at 0x08ED52F8, its own copy of the same record at +0x4C0. */
static uint32_t block(void) { return race_current() >= 0 ? psp_read32(0x08ED5010u) : 0; }
#define NAME_AT  0x420u
/* The character's own card and room entry in the same save: the game never renames these itself. */
static const uint32_t ALSO[] = { NAME_AT + 0x371Cu, NAME_AT + 0x393Cu, 0x15388u };

static int same(uint32_t at, const uint16_t old[NAME_MAX_LEN + 1]) {
    for (uint32_t i = 0; i <= NAME_MAX_LEN; i++) {
        if (psp_read16(at + 2 * i) != old[i]) return 0;
        if (!old[i]) return 1;
    }
    return 1;
}
static void put(uint32_t at, const uint16_t *s, int n) {
    for (int i = 0; i <= NAME_MAX_LEN; i++) psp_write16(at + 2u * (uint32_t)i, i < n ? s[i] : 0);
}

int name_get(uint16_t out[NAME_MAX_LEN + 1]) {
    const uint32_t b = block();
    int n = 0;
    if (b) while (n < NAME_MAX_LEN && (out[n] = psp_read16(b + NAME_AT + 2u * (uint32_t)n)) != 0) n++;
    out[n] = 0;
    return n;
}
int name_can(void) { uint16_t s[NAME_MAX_LEN + 1]; return name_get(s) > 0; }

/* as the game measures a line (0x08B838B8) with the letter widths of its font (0x08B871E8) */
int name_width(uint16_t c) {
    if (c >= 0xF600 && c < 0xF900) return 0;   /* its codes */
    int w = 16;
    if (c >= 0xFF61 && c < 0xFFA0) w = 8;
    else if (c >= 32 && c < 512) { const uint8_t p = psp_read8(0x08E9DBA0u + ((c - 32u) >> 1)); w = (c & 1 ? p >> 4 : p & 15) + 3; }
    return w * 10 / 16 + 2;
}

int name_set(const uint16_t *s, int n) {
    uint16_t old[NAME_MAX_LEN + 1];
    const uint32_t b = block();
    int seen = 0;
    for (int i = 0; i < n; i++) if (name_width(s[i]) && s[i] != ' ' && s[i] != 0x3000) seen = 1;
    if (!b || !seen || n > NAME_MAX_LEN || !name_get(old)) return 0;
    int also = 0;
    for (unsigned i = 0; i < sizeof ALSO / sizeof ALSO[0]; i++) if (same(b + ALSO[i], old)) { put(b + ALSO[i], s, n); also++; }
    const uint32_t me = psp_read32(0x08ED52F8u);
    const int here = me >= 0x08800000u && me < 0x09FF0000u && same(me + 0x4C0u, old);
    if (here) put(me + 0x4C0u, s, n);
    put(b + NAME_AT, s, n);
    fprintf(stderr, "name: written into the character's record at %08X (%d characters), %s, %d more in the save; the game's next save keeps it\n",
            b + NAME_AT, n, here ? "and the character in the room" : "the character in the room follows at the next room", also);
    return 1;
}
