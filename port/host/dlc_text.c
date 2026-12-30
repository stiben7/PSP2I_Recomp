/* English descriptions for DLC items.
 *
 * Each DLC item file (ms0:/PSP/GAME/NPJH50332/ITM*.EDAT) holds a small NMLL archive (version 2) with one
 * text entry, "ITMxxxxxxxx.bin": the item's description, UTF-16, the game's own line breaks. The archive is
 * read whole (0x800 header + 0x840 of room), so a longer English text fits in the same read.
 *
 * As the game reads such an archive, the text is decoded here in memory, looked up by a fingerprint of the
 * Japanese (FNV-1a 64 of its UTF-16 bytes), and if an English version is known it is put in its place and
 * encoded again with the same key, with the two sizes updated. Nothing is written anywhere. Anything that
 * does not look exactly as expected is left alone, so the Japanese shows as before.
 *
 * The cipher table is the game's own, read from its code in memory. */
#include "dlc_text.h"
#include "dlc_text_table.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <psprecomp/hle.h>
#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/mem.h>

#define BF_TABLE 0x08EBA5A4u   /* 18 + 4 x 256 words, in the game's code */

typedef struct { uint32_t p[18], s[4][256]; } bf;
static int g_on;
static unsigned long g_swapped, g_unknown, g_named, g_unnamed;

static uint32_t F(const bf *b, uint32_t x) { return ((b->s[0][x & 255] + b->s[1][x >> 8 & 255]) ^ b->s[2][x >> 16 & 255]) + b->s[3][x >> 24]; }
static void bf_e(const bf *b, uint32_t *l, uint32_t *r) {
    uint32_t L = *l, R = *r, t;
    for (int i = 0; i < 16; i++) { L ^= b->p[i]; R ^= F(b, L); t = L; L = R; R = t; }
    t = L; L = R; R = t; R ^= b->p[16]; L ^= b->p[17]; *l = L; *r = R;
}
static void bf_d(const bf *b, uint32_t *l, uint32_t *r) {
    uint32_t L = *l, R = *r, t;
    for (int i = 17; i > 1; i--) { L ^= b->p[i]; R ^= F(b, L); t = L; L = R; R = t; }
    t = L; L = R; R = t; R ^= b->p[1]; L ^= b->p[0]; *l = L; *r = R;
}
static int bf_make(bf *b, uint32_t key) {
    const uint8_t *ram = psp_mem.ram;
    if (!ram) return 0;
    memcpy(b, ram + (BF_TABLE - 0x08000000u), sizeof *b);
    for (int i = 0; i < 18; i++) b->p[i] ^= key;
    uint32_t l = 0, r = 0;
    for (int i = 0; i < 18; i += 2) { bf_e(b, &l, &r); b->p[i] = l; b->p[i + 1] = r; }
    for (int k = 0; k < 4; k++) for (int i = 0; i < 256; i += 2) { bf_e(b, &l, &r); b->s[k][i] = l; b->s[k][i + 1] = r; }
    return 1;
}
/* Setting a key up is 521 rounds of the cipher. The game does it again for every archive it opens, several times for
   each DLC file while the lobby loads, so finished tables are kept and shared with the game (dlc_key_setup). Only the
   game's thread comes here. The game's side is a line in port/patches/game_gen.patch. */
#define BF_KEPT 512
static struct { uint32_t key; int set; bf b; } g_bf[BF_KEPT];
static const bf *bf_kept(uint32_t key) {
    const uint32_t i = key * 2654435761u >> 23;   /* 9 bits */
    if (!g_bf[i].set || g_bf[i].key != key) {
        g_bf[i].set = 0;
        if (!bf_make(&g_bf[i].b, key)) return NULL;
        g_bf[i].key = key; g_bf[i].set = 1;
    }
    return &g_bf[i].b;
}
static int bf_key(bf *b, uint32_t key) {
    const bf *k = bf_kept(key);
    if (k) *b = *k;
    return k != NULL;
}
/* The game's own key setup, 08D657D8(object, key bytes, key length): the finished table goes to object + 4. Returns 0 for
   anything but the 4-byte keys the game uses, and the game's code then does it. */
int dlc_key_setup(uint32_t obj, uint32_t key, uint32_t len) {
    if (len != 4) return 0;
    const uint32_t k = (uint32_t)psp_read8(key) | (uint32_t)psp_read8(key + 1) << 8 | (uint32_t)psp_read8(key + 2) << 16 | (uint32_t)psp_read8(key + 3) << 24;
    const bf *b = bf_kept(k);
    return b && psp_mem_write_block(obj + 4, b, sizeof *b) == 0;
}
static void bf_run(const bf *b, uint8_t *d, size_t n, int enc) {
    for (size_t i = 0; i + 8 <= n; i += 8) {
        uint32_t w[2];
        memcpy(w, d + i, 8);
        if (enc) bf_e(b, w, w + 1); else bf_d(b, w, w + 1);
        memcpy(d + i, w, 8);
    }
}
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static uint64_t fnv(const uint8_t *p, size_t n) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}

/* The other archive in the item file: "ITMi....unr" (alone for clothes and room items, first for weapons), whose record "NUR" holds at +0x20 an icon
   code and then the name, room for 23 characters with the terminator. Same size afterwards. */
static int name_swap(uint8_t *d, size_t got, uint32_t un, uint32_t key) {   /* 1: it was the name archive */
    const uint32_t hs = rd32(d + 0x08), dl = (hs + 0x7FF) & ~0x7FFu;
    if (dl + (size_t)un > got || un < 0x50 || un > 0x800) return 0;
    bf b;
    if (!bf_key(&b, key)) return 0;
    uint8_t ent[0x30];
    memcpy(ent, d + 0x40, sizeof ent);
    bf_run(&b, ent, sizeof ent, 0);
    const size_t nl = strnlen((const char *)ent, 0x20);
    if (nl < 9 || memcmp(ent, "ITMi", 4) || memcmp(ent + nl - 4, ".unr", 4) || rd32(ent + 0x20) != 0) return 0;
    uint8_t body[0x800];
    memcpy(body, d + dl, un);
    bf_run(&b, body, un - un % 8, 0);
    if (memcmp(body, "NUR", 4)) return 1;
    size_t tl = 0;
    while (0x22 + tl + 1 < 0x50 && (body[0x22 + tl] | body[0x23 + tl])) tl += 2;
    const uint64_t h = fnv(body + 0x22, tl);
    const char *en = NULL;
    for (size_t i = 0; i < sizeof DLC_NAME / sizeof DLC_NAME[0]; i++) if (DLC_NAME[i].jp == h) { en = DLC_NAME[i].en; break; }
    if (!en) { g_unnamed++; return 1; }
    const size_t el = strlen(en);
    if (el > 22) return 1;
    memset(body + 0x22, 0, 0x50 - 0x22);
    for (size_t i = 0; i < el; i++) body[0x22 + 2 * i] = (uint8_t)en[i];
    bf_run(&b, body, un - un % 8, 1);
    memcpy(d + dl, body, un - un % 8);
    if (++g_named <= 3 || g_named % 50 == 0) fprintf(stderr, "dlc text: %lu names in English (%lu not known)\n", g_named, g_unnamed);
    return 1;
}

static void on_read(const char *name, uint8_t *d, size_t got) {
    if (!g_on || !strstr(name, "/ITM") || !strstr(name, ".EDAT")) return;
    if (got < 0x900 || memcmp(d, "NMLL", 4) || d[4] != 2 || d[5] != 0) return;
    const uint32_t n = rd32(d + 0x0C), un = rd32(d + 0x10), cs = rd32(d + 0x14), pl = rd32(d + 0x18), key = rd32(d + 0x1C);
    if ((n == 1 || n == 2) && !cs && !pl && name_swap(d, got, un, key)) return;
    if (n != 1 || cs || pl || !un || un > 0x840 || 0x800 + (size_t)un > got) return;
    bf b;
    if (!bf_key(&b, key)) return;
    uint8_t ent[0x30];
    memcpy(ent, d + 0x40, sizeof ent);
    bf_run(&b, ent, sizeof ent, 0);
    const size_t nl = strnlen((const char *)ent, 0x20);
    if (nl < 8 || memcmp(ent, "ITM", 3) || memcmp(ent + nl - 4, ".bin", 4)) return;   /* not a description, or wrong table */
    const uint32_t sz = rd32(ent + 0x24);
    if (sz < 4 || sz > un) return;
    uint8_t body[0x840];
    const size_t room = got - 0x800 < sizeof body ? got - 0x800 : sizeof body;
    memcpy(body, d + 0x800, un);
    bf_run(&b, body, un - un % 8, 0);
    size_t tl = sz;
    while (tl >= 2 && !body[tl - 1] && !body[tl - 2]) tl -= 2;
    const uint64_t h = fnv(body, tl);
    const char *en = NULL;
    for (size_t i = 0; i < sizeof DLC_TEXT / sizeof DLC_TEXT[0]; i++) if (DLC_TEXT[i].jp == h) { en = DLC_TEXT[i].en; break; }
    if (!en) { g_unknown++; return; }
    const size_t el = strlen(en), nsz = 2 * el + 2, nun = (nsz + 0x1F) & ~(size_t)0x1F;
    if (nun > room) return;
    memset(body, 0, nun > un ? nun : un);
    for (size_t i = 0; i < el; i++) body[2 * i] = (uint8_t)en[i];   /* ASCII; \n stays a line break */
    bf_run(&b, body, nun - nun % 8, 1);
    memcpy(d + 0x800, body, nun > un ? nun : un);
    wr32(d + 0x10, (uint32_t)nun);
    wr32(ent + 0x24, (uint32_t)nsz);
    bf_run(&b, ent, sizeof ent, 1);
    memcpy(d + 0x40, ent, sizeof ent);
    if (++g_swapped <= 3 || g_swapped % 50 == 0) fprintf(stderr, "dlc text: %lu descriptions in English (%lu not known), last %s\n", g_swapped, g_unknown, name);
}

static void dlc_hooks(void);
void dlc_text_init(const char *base) {
    char p[1100], line[300];
    snprintf(p, sizeof p, "%s/psp2i.ini", base);
    FILE *f = fopen(p, "r");
    if (f) {
        while (fgets(line, sizeof line, f)) if (!strncmp(line, "dlc_english=", 12)) g_on = !strncmp(line + 12, "on", 2);
        fclose(f);
    }
    psp_io_set_read_hook(on_read);
    fprintf(stderr, "dlc text: English DLC descriptions %s (%zu known)\n", g_on ? "on" : "off", sizeof DLC_TEXT / sizeof DLC_TEXT[0]);
    if (g_on) dlc_hooks();
}


/* Full-length DLC item names in lists and detail boxes.
 *
 * The game keeps each DLC item's details in a table whose name field has room for 12 letters (08CBD76C copies
 * 26 bytes there from the item file, whose own field holds 23). Everything that shows the name asks 08CBEC60
 * for a pointer to it, and the copy the game makes for its lists (08CBEC90) already allows 23 letters.
 * So: when 08CBD76C fills a table entry with a name longer than 12 letters, the whole name from the item
 * file is kept here, in memory the game never uses (the PSP's kernel area), and 08CBEC60 is pointed at it.
 * Names of 12 letters or fewer are left as they are. Only with dlc_english=on. */
#define NAME_BUF   0x08100000u   /* unused kernel memory, zero on every run checked */
#define NAME_SLOTS 512
#define NAME_SIZE  48            /* 23 characters and a null, rounded up */
/* An entry is known by its first 6 bytes (kind, number and icon, the same in the item file), since the
   game fills it in one place and then copies it into its table. */
static uint8_t g_slot_id[NAME_SLOTS][6];
static int g_nslots;
static unsigned long g_long_names, g_long_shown;

void dlc_name_store(uint32_t dst, uint32_t src) {
    (void)dst;
    if (!g_on || !src) return;
    uint8_t id[6]; for (int k = 0; k < 6; k++) id[k] = psp_read8(src + k);
    uint16_t nm[24]; int n = 0;
    while (n < 23) { uint16_t c = psp_read16(src + 6 + 2 * n); if (!c) break; nm[n++] = c; }
    if (n <= 12) return;   /* fits the game's own field */
    int i;
    for (i = 0; i < g_nslots; i++) if (!memcmp(g_slot_id[i], id, 6)) break;
    if (i == g_nslots) { if (g_nslots == NAME_SLOTS) return; g_nslots++; }
    const uint32_t at = NAME_BUF + (uint32_t)i * NAME_SIZE;
    for (int k = 0; k < 24; k++) psp_write16(at + 2 * k, k < n ? nm[k] : 0);
    memcpy(g_slot_id[i], id, 6);
    if (++g_long_names <= 3 || g_long_names % 50 == 0) fprintf(stderr, "dlc text: %lu long names kept\n", g_long_names);
}

uint32_t dlc_name_ptr(uint32_t p) {
    if (!g_nslots || p < 0x08800006u) return p;
    uint8_t id[6]; for (int k = 0; k < 6; k++) id[k] = psp_read8(p - 6 + k);
    for (int i = 0; i < g_nslots; i++) {
        if (memcmp(g_slot_id[i], id, 6)) continue;
        const uint32_t at = NAME_BUF + (uint32_t)i * NAME_SIZE;
        int same = 1;   /* the game's 12 letters must be the start of the kept name */
        for (int k = 0; k < 12 && same; k++) { uint16_t c = psp_read16(p + 2 * k); if (c != psp_read16(at + 2 * k)) same = 0; if (!c) break; }
        if (!same) return p;
        if (++g_long_shown == 1) fprintf(stderr, "dlc text: first long name shown\n");
        return at;
    }
    return p;
}

/* The two game functions are listed in port/hooks.txt, so code generated from it reaches them through
   hooks. Code generated before that calls dlc_name_store / dlc_name_ptr from the two functions' wrappers. */
#define FN_DLC_FILL 0x08CBD76Cu   /* copies an item file's details into the DLC table */
#define FN_DLC_NAME 0x08CBEC60u   /* where an item's name is */
static void hook_fill(void (*original)(void)) {
    const uint32_t d = psp_cpu.r[4], s = psp_cpu.r[5];
    original();
    dlc_name_store(d, s);
}
static void hook_name(void (*original)(void)) {
    original();
    psp_cpu.r[2] = dlc_name_ptr(psp_cpu.r[2]);
}
static void dlc_hooks(void) {
    if (psp_hook_hookable(FN_DLC_FILL) && psp_hook_hookable(FN_DLC_NAME)) {
        psp_hook_set(FN_DLC_FILL, hook_fill);
        psp_hook_set(FN_DLC_NAME, hook_name);
        fprintf(stderr, "dlc text: long names through hooks\n");
    }
}
