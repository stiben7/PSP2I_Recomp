/* compose.c: HD character textures.
 *
 * The game builds each character's textures (body, face, hair) at run time: function 08973450 copies
 * rectangles of small part pictures (a top, trousers, shoes, a face, an eye...) into a 128x128 or 64x64
 * CLUT8 sheet. Every outfit, face and colour combination is a sheet nobody has seen before, so a pack
 * keyed on finished sheets cannot cover them. Instead this file remembers which parts went where, and
 * when the sheet is drawn and the pack has no picture for it, builds a 4x index map from the parts' own
 * HD index maps (costumes/<hash>.idx.png, keyed on the part's swizzled data like any CLUT8 texture).
 * gl_ge.c paints it with the live palette, so the game's colour choices still apply.
 *
 * compose_blit runs on the game thread, compose_build on the GE thread: a mutex guards the records. */
#include "compose.h"
#include "texpack.h"
#include "extram.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <psprecomp/mem.h>
#include <psprecomp/cpu.h>
#include <psprecomp/hle.h>

#define MAX_SHEETS 512   /* every character nearby uses 4 sheets; a busy lobby has dozens */
#define MAX_RECS 24
#define SCALE 4

typedef struct {
    int16_t dx, dy, sx, sy, w, h;
    uint64_t key;            /* pack key of the part's HD index map, 0 none (entries renumber on a pack reload) */
    uint16_t pw, ph;         /* the part's size */
    uint32_t hash;           /* the part's data hash (the name its HD index map goes by) */
    uint8_t *orig;           /* the indexes copied (w*h), to check the sheet still holds them */
} rec;
typedef struct {
    uint32_t base;           /* the sheet's pixel data, as the GE reads it */
    int w, h;
    int n;
    rec r[MAX_RECS];
    uint64_t use;
} sheet;

static sheet g_sh[MAX_SHEETS];
static uint64_t g_clock;
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static volatile int g_on = 1;
static uint64_t n_blits, n_hd_parts, n_built;

void compose_set(int on) { g_on = on; }

static void rec_free(rec *r) { free(r->orig); r->orig = NULL; }

static int key_entry(uint64_t k) {
    if (!k) return -1;
    const int e = texpack_find_key(k & ~(1ull << 63));
    return e >= 0 && texpack_is_index(e) ? e : -1;
}

/* a copied part's entry now: at a lower Textures level its map may not have been listed yet when it was copied */
static int rec_entry(rec *r) {
    if (!r->key && r->hash) {
        const uint64_t k1 = (uint64_t)r->hash | 1ull << 63, k2 = ((uint64_t)(0x52000000u | (uint32_t)r->ph) << 32) | r->hash;
        r->key = key_entry(k1) >= 0 ? k1 : key_entry(k2) >= 0 ? k2 : 0;
    }
    return key_entry(r->key);
}

/* the part's key: its data, swizzled the way the GE would read it as a texture of its own */
static uint32_t g_part_hash;   /* set by part_key: the hash of the part it was last asked about */
static uint64_t part_key(uint32_t part, int pw, int ph, int bpp) {
    const int rowb = pw * bpp / 8, H8 = (ph + 7) & ~7;
    if (rowb < 16 || rowb % 16) return 0;
    const size_t n = (size_t)rowb * H8;
    uint8_t *lin = (uint8_t *)calloc(1, n), *sw = (uint8_t *)malloc(n);
    if (!lin || !sw) { free(lin); free(sw); return 0; }
    const uint8_t *src = (const uint8_t *)psp_mem_ptr(part + 16, (uint32_t)(rowb * ph));
    if (!src) { free(lin); free(sw); return 0; }
    memcpy(lin, src, (size_t)rowb * ph);
    size_t o = 0;
    for (int by = 0; by < H8 / 8; by++)
        for (int bx = 0; bx < rowb / 16; bx++)
            for (int y = 0; y < 8; y++, o += 16) memcpy(sw + o, lin + (size_t)(by * 8 + y) * rowb + bx * 16, 16);
    const uint32_t h = texpack_hash_data(sw, (size_t)rowb * ph);
    g_part_hash = h;
    free(lin); free(sw);
    const uint64_t k1 = (uint64_t)h | 1ull << 63;                                       /* power-of-two heights (bit 63: "set") */
    const uint64_t k2 = ((uint64_t)(0x52000000u | (uint32_t)ph) << 32) | h;          /* 64x96: first rows */
    if (key_entry(k1) >= 0) return k1;
    return key_entry(k2) >= 0 ? k2 : 0;
}

void compose_blit(uint32_t entry, uint32_t base, uint32_t rectp, uint32_t part) {
    if (!g_on || !texpack_loaded()) return;
    const uint32_t e0 = psp_read32(entry), sw = psp_read32(entry + 4), shh = psp_read32(entry + 8);
    if ((e0 & 0xFFFF) != 2 || !sw || !shh || sw > 512 || shh > 512) return;   /* CLUT8 sheets only */
    int16_t r[7];
    for (int i = 0; i < 7; i++) r[i] = (int16_t)psp_read16(rectp + 2 * i);
    const int pw = psp_read16(part + 2), ph = psp_read16(part + 4), bpp = psp_read16(part + 6);
    if (bpp != 8 || r[5] <= 0 || r[6] <= 0 || r[1] < 0 || r[2] < 0 || r[1] + r[5] > (int)sw || r[2] + r[6] > (int)shh
        || r[3] < 0 || r[4] < 0 || r[3] + r[5] > pw || r[4] + r[6] > ph) return;
    g_part_hash = 0;
    rec nr = { r[1], r[2], r[3], r[4], r[5], r[6], part_key(part, pw, ph, bpp), (uint16_t)pw, (uint16_t)ph, 0, NULL };
    nr.hash = g_part_hash;
    nr.orig = (uint8_t *)malloc((size_t)r[5] * r[6]);
    if (!nr.orig) return;
    for (int y = 0; y < r[6]; y++) {
        const uint8_t *s = (const uint8_t *)psp_mem_ptr(part + 16 + (uint32_t)((r[4] + y) * pw + r[3]), (uint32_t)r[5]);
        if (!s) { free(nr.orig); return; }
        memcpy(nr.orig + (size_t)y * r[5], s, (size_t)r[5]);
    }
    pthread_mutex_lock(&g_mu);
    n_blits++;
    if (nr.key) n_hd_parts++;
    sheet *s = NULL;
    for (int i = 0; i < MAX_SHEETS && !s; i++) if (g_sh[i].base == base) s = &g_sh[i];
    if (!s) {
        s = &g_sh[0];
        for (int i = 1; i < MAX_SHEETS; i++) if (g_sh[i].use < s->use) s = &g_sh[i];
        for (int k = 0; k < s->n; k++) rec_free(&s->r[k]);
        memset(s, 0, sizeof *s);
        s->base = base;
    }
    s->w = (int)sw; s->h = (int)shh; s->use = ++g_clock;
    /* records the new rectangle covers completely are gone */
    int k = 0;
    for (int i = 0; i < s->n; i++) {
        rec *o = &s->r[i];
        if (o->dx >= nr.dx && o->dy >= nr.dy && o->dx + o->w <= nr.dx + nr.w && o->dy + o->h <= nr.dy + nr.h) rec_free(o);
        else s->r[k++] = *o;
    }
    s->n = k;
    if (s->n == MAX_RECS) { rec_free(&s->r[0]); memmove(s->r, s->r + 1, sizeof(rec) * (MAX_RECS - 1)); s->n--; }
    s->r[s->n++] = nr;
    pthread_mutex_unlock(&g_mu);
    static int logged;
    if (logged < 12) {
        logged++;
        fprintf(stderr, "compose: sheet 0x%08X %ux%u gets %dx%d at %d,%d from part %08X (%dx%d) %s\n", base, sw, shh,
                r[5], r[6], r[1], r[2], part, pw, ph, nr.key ? texpack_path(key_entry(nr.key)) : "no HD part");
    }
}

/* decoded HD index maps of parts, least recently used dropped */
#define FS_MISS 4096
static uint32_t g_fs_miss[FS_MISS];   /* part hashes known to have no face shading picture (compose_face_shade) */
#define PCACHE 64
static struct { int ent, w, h; uint8_t *px; uint64_t use; } g_pc[PCACHE];
static const uint8_t *part_px(int ent, int *w, int *h) {
    int slot = 0;
    for (int i = 0; i < PCACHE; i++) {
        if (g_pc[i].px && g_pc[i].ent == ent) { g_pc[i].use = ++g_clock; *w = g_pc[i].w; *h = g_pc[i].h; return g_pc[i].px; }
        if (g_pc[i].use < g_pc[slot].use) slot = i;
    }
    int pw = 0, ph = 0;
    uint8_t *px = texpack_load_index(ent, &pw, &ph);
    if (!px) return NULL;
    if (g_pc[slot].px) texpack_free(g_pc[slot].px);
    g_pc[slot].ent = ent; g_pc[slot].w = pw; g_pc[slot].h = ph; g_pc[slot].px = px; g_pc[slot].use = ++g_clock;
    *w = pw; *h = ph;
    return px;
}

/* the pack was reloaded: entry numbers changed, so decoded parts are dropped */
void compose_pack_reloaded(void) {
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < PCACHE; i++) if (g_pc[i].px) { texpack_free(g_pc[i].px); g_pc[i].px = NULL; }
    memset(g_fs_miss, 0, sizeof g_fs_miss);   /* shading pictures may have been added */
    pthread_mutex_unlock(&g_mu);
}

uint8_t *compose_build(uint32_t addr, int w, int h, uint8_t **mask_out, uint64_t *sig) {
    if (!g_on) return NULL;
    pthread_mutex_lock(&g_mu);
    sheet *s = NULL;
    for (int i = 0; i < MAX_SHEETS && !s; i++) if (g_sh[i].base == addr && g_sh[i].n) s = &g_sh[i];
    if (!s || s->w != w || s->h != h || w % 16 || h % 8) { pthread_mutex_unlock(&g_mu); return NULL; }
    s->use = ++g_clock;   /* drawn sheets stay: only ones no longer drawn or rebuilt make room */
    const uint8_t *ram = (const uint8_t *)psp_mem_ptr(addr, (uint32_t)(w * h));
    uint8_t *cur = ram ? (uint8_t *)malloc((size_t)w * h) : NULL;
    if (!cur) { pthread_mutex_unlock(&g_mu); return NULL; }
    for (int by = 0, o = 0; by < h / 8; by++)   /* unswizzle the sheet as it is now */
        for (int bx = 0; bx < w / 16; bx++)
            for (int y = 0; y < 8; y++, o += 16) memcpy(cur + (size_t)(by * 8 + y) * w + bx * 16, ram + o, 16);
    const int W = w * SCALE, H = h * SCALE;
    uint8_t *out = (uint8_t *)malloc((size_t)W * H);
    if (!out) { free(cur); pthread_mutex_unlock(&g_mu); return NULL; }
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) out[(size_t)y * W + x] = cur[(size_t)(y / SCALE) * w + x / SCALE];
    uint8_t *mask = mask_out ? (uint8_t *)calloc((size_t)W, (size_t)H) : NULL;   /* 1 where an HD part was pasted */
    uint64_t sg = 0xCBF29CE484222325ull;
    int used = 0, valid = 0;
    for (int i = 0; i < s->n; i++) {
        rec *r = &s->r[i];
        int same = 1;   /* the sheet must still hold what this part put there */
        for (int y = 0; y < r->h && same; y++) same = !memcmp(cur + (size_t)(r->dy + y) * w + r->dx, r->orig + (size_t)y * r->w, (size_t)r->w);
        if (!same) continue;
        valid++;
        const int ent = rec_entry(r);
        if (ent < 0) continue;
        int pw = 0, ph = 0;
        const uint8_t *p = part_px(ent, &pw, &ph);
        if (!p || pw < (r->sx + r->w) * SCALE || ph < (r->sy + r->h) * SCALE) continue;
        for (int y = 0; y < r->h * SCALE; y++) {
            memcpy(out + (size_t)(r->dy * SCALE + y) * W + r->dx * SCALE, p + (size_t)(r->sy * SCALE + y) * pw + r->sx * SCALE, (size_t)r->w * SCALE);
            if (mask) memset(mask + (size_t)(r->dy * SCALE + y) * W + r->dx * SCALE, 1, (size_t)r->w * SCALE);
        }
        sg = (sg ^ r->key) * 1099511628211ull;
        sg = (sg ^ ((uint64_t)r->dx << 48 | (uint64_t)r->dy << 32 | (uint64_t)r->sx << 16 | (uint64_t)r->sy)) * 1099511628211ull;
        used++;
    }
    free(cur);
    pthread_mutex_unlock(&g_mu);
    (void)valid;
    if (!used) { free(out); free(mask); return NULL; }
    if (mask_out) *mask_out = mask;
    n_built++;
    *sig = sg;
    return out;
}

/* Does the sheet at addr hold a part that is(part data hash) says yes to, covering at least half of it?
   (Hair is drawn from a sheet of its own that the game fills from the hair part.) */
int compose_sheet_has(uint32_t addr, int (*is)(uint32_t)) {
    int yes = 0;
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < MAX_SHEETS && !yes; i++) {
        const sheet *s = &g_sh[i];
        if (s->base != addr || !s->n) continue;
        for (int k = 0; k < s->n && !yes; k++) yes = s->r[k].hash && s->r[k].w * s->r[k].h * 2 >= s->w * s->h && is(s->r[k].hash);
        break;
    }
    pthread_mutex_unlock(&g_mu);
    return yes;
}

/* 1 when any part blitted into that sheet has a data hash is() accepts (the eyepatch asks whose head a sheet is) */
int compose_sheet_any(uint32_t addr, int (*is)(uint32_t)) {
    int yes = 0;
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < MAX_SHEETS && !yes; i++) {
        const sheet *s = &g_sh[i];
        if (s->base != addr || !s->n) continue;
        for (int k = 0; k < s->n && !yes; k++) yes = s->r[k].hash && is(s->r[k].hash);
        break;
    }
    pthread_mutex_unlock(&g_mu);
    return yes;
}

/* Face shading. <pack>/hdui/faceshade/<part hash>.png is a grey picture as large as the part's HD index map: how much
   light the face's own shape lets in at each point (255 open, darker in hollows), baked from the face model by tools.
   A part that has one is a face. Returns a map as large as the rebuilt sheet: 0 = not a face, else 1..255 = that
   value; NULL when the sheet holds no face part. Called only when a sheet is rebuilt. */
static int fs_missing(uint32_t h, int add) {
    const uint32_t i = (h * 2654435761u) >> 20;
    for (int k = 0; k < 16; k++) {
        uint32_t *v = &g_fs_miss[(i + (uint32_t)k) & (FS_MISS - 1)];
        if (*v == h) return 1;
        if (!*v) { if (add) *v = h; return 0; }
    }
    return 0;
}
uint8_t *compose_face_shade(uint32_t addr, int w, int h) {
    uint8_t *out = NULL;
    pthread_mutex_lock(&g_mu);
    const sheet *s = NULL;
    for (int i = 0; i < MAX_SHEETS && !s; i++) if (g_sh[i].base == addr && g_sh[i].n) s = &g_sh[i];
    if (s && s->w == w && s->h == h) {
        const int W = w * SCALE, H = h * SCALE;
        for (int k = 0; k < s->n; k++) {
            const rec *r = &s->r[k];
            if (r->dx + r->w > w || r->dy + r->h > h) continue;
            if (!r->hash || fs_missing(r->hash, 0)) {   /* another part pasted later (the eyes) covers the face there */
                if (out) for (int y = 0; y < r->h * SCALE; y++) memset(out + (size_t)(r->dy * SCALE + y) * W + r->dx * SCALE, 0, (size_t)r->w * SCALE);
                continue;
            }
            char rel[64];
            snprintf(rel, sizeof rel, "hdui/faceshade/%08x.png", r->hash);
            int pw = 0, ph = 0;
            uint8_t *p = texpack_load_grey(rel, &pw, &ph);
            if (!p || pw < (r->sx + r->w) * SCALE || ph < (r->sy + r->h) * SCALE) {
                if (p) texpack_free(p);
                fs_missing(r->hash, 1);
                if (out) for (int y = 0; y < r->h * SCALE; y++) memset(out + (size_t)(r->dy * SCALE + y) * W + r->dx * SCALE, 0, (size_t)r->w * SCALE);
                continue;
            }
            if (!out) out = (uint8_t *)calloc((size_t)W, (size_t)H);
            if (out)
                for (int y = 0; y < r->h * SCALE; y++) {
                    const uint8_t *src = p + (size_t)(r->sy * SCALE + y) * pw + r->sx * SCALE;
                    uint8_t *dst = out + (size_t)(r->dy * SCALE + y) * W + r->dx * SCALE;
                    for (int x = 0; x < r->w * SCALE; x++) dst[x] = src[x] ? src[x] : 1;
                }
            texpack_free(p);
        }
    }
    pthread_mutex_unlock(&g_mu);
    return out;
}

/* Texture dump: the parts of this sheet that have no HD index map, saved once each to <dump>/new/parts as
   <hash>_<w>x<h>.png (in the sheet's colours, to look at) and <hash>.idx.png (the indexes, 1x: what an HD
   index map for costumes/ is drawn from). Called on the GE thread where the sheet is drawn. */
void compose_dump_parts(uint32_t addr, const uint32_t *pal) {
    extern int stbi_write_png(const char *, int, int, int, const void *, int);
    const char *dir = texpack_dump_dir();
    if (!dir || !*dir) return;
    pthread_mutex_lock(&g_mu);
    sheet *s = NULL;
    for (int i = 0; i < MAX_SHEETS && !s; i++) if (g_sh[i].base == addr && g_sh[i].n) s = &g_sh[i];
    for (int i = 0; s && i < s->n; i++) {
        const rec *r = &s->r[i];
        if (r->key || !r->hash || !r->orig || r->w != r->pw || r->h != r->ph) continue;
        char p[1400];
        snprintf(p, sizeof p, "%s/new/parts", dir);
        mkdir(p, 0777);
        snprintf(p, sizeof p, "%s/new/parts/%08x.idx.png", dir, r->hash);
        if (access(p, F_OK) == 0) continue;
        const int n = r->w * r->h;
        uint32_t *px = (uint32_t *)malloc((size_t)n * 4);
        if (!px) break;
        for (int k = 0; k < n; k++) px[k] = pal[r->orig[k]];
        stbi_write_png(p, r->w, r->h, 1, r->orig, r->w);
        snprintf(p, sizeof p, "%s/new/parts/%08x_%dx%d.png", dir, r->hash, r->w, r->h);
        stbi_write_png(p, r->w, r->h, 4, px, r->w * 4);
        free(px);
        fprintf(stderr, "texdump: costume part %08x (%dx%d) saved to new/parts\n", r->hash, r->w, r->h);
    }
    pthread_mutex_unlock(&g_mu);
}

void compose_report(FILE *f) {
    fprintf(f, "  HD characters       %llu part copies seen, %llu with an HD part; %llu sheets built\n",
            (unsigned long long)n_blits, (unsigned long long)n_hd_parts, (unsigned long long)n_built);
}

/* Character models: Detailed points the game's simple character pack (pack 0x2A, xf_PlyDrawResParts.pac,
   in MEDIA.FPB) at the detailed one the salon uses (xf_PlyDrawResParts2.pac, file.fpb). Both have the same
   4576 entries in the same order. Called where the game registers its packs (08A751A4), so it applies
   the next time the game starts. */
int g_char_models_detailed;
static int g_char_models_active;   /* the setting as it was when the game registered its packs */
void char_models_patch(void) {
    g_char_models_active = g_char_models_detailed;
    psp_write32(0x08E9768Cu, g_char_models_detailed ? 0x08E394CCu : 0x08E394B4u);
}
int char_models_detailed_active(void) { return g_char_models_active; }
/* Model memory per character (08A1394C): 87,872 bytes in the field, 133,120 where the game itself uses the detailed
   parts (the salon; byte +404 of the character). The same answer sizes the pool, each character's slice and the
   check when a part is added (08A109E8). With Detailed on, big outfits went over the field figure: the face was
   refused at stage 12 and the game restarted the load forever (the blue silhouette). Called from the generated
   code right after 08A1394C. */
void char_model_budget(void) {
    static int logged;
    if (!g_char_models_active || psp_cpu.r[2] >= 0x20800u) return;
    if (!logged) { logged = 1; fprintf(stderr, "models: detailed characters get the salon's model memory (133120 bytes each, was %u)\n", psp_cpu.r[2]); }
    psp_cpu.r[2] = 0x20800u;
}

/* Room for the game's drawing lists. It has three buffers: two of 472 KB in main memory, and one of 208 KB in video
   memory for the time around a loading screen. Straight behind them lies the pool with the menu pictures (0x04100000,
   copied to 0x08724000). It looks at the size only between layers, and with Detailed models one layer of a full lobby
   is so long that it ran on into the pool: 257 KB, the main menu's icons turned into noise until the next start.
   Each buffer now gets 1 MB of our own memory instead. Called from the generated code before 08DABF4C (start a list:
   type, address, size). */
#define LIST_ROOM 0x100000u
void list_room(void) {
    static struct { uint32_t from, to, room; } b[3];
    static uint32_t longest;
    static int n, said;
    for (uint32_t t = 0; t <= 4; t += 4) {   /* how long the last one of each type became: start and end in the library's own notes */
        const uint32_t c = 0x08FA2A70u + 76u + t * 252u, at = psp_read32(c + 4) & 0x1FFFFFFFu, used = (psp_read32(c + 8) & 0x1FFFFFFFu) - at;
        for (int i = 0; i < n; i++) {
            if (b[i].to != at || used <= b[i].room || used <= longest + 0x8000u || used > 0x04000000u) continue;
            longest = used;
            fprintf(stderr, "lists: %u KB in one drawing list, the game's own buffer has %u KB\n", used / 1024u, b[i].room / 1024u);
        }
    }
    const uint32_t from = psp_cpu.r[5] & 0x1FFFFFFFu, room = psp_cpu.r[6];
    if (room != 0x76000u && room != 0x34000u) return;   /* the others are a few commands long */
    int i = 0;
    while (i < n && b[i].from != from && b[i].to != from) i++;
    if (i == n) {
        const uint32_t to = n < 3 ? extram_alloc(LIST_ROOM) : 0;
        if (!to) {
            if (!said) { said = 1; fprintf(stderr, "lists: no room for a larger buffer, 0x%08X stays\n", from); }
            return;
        }
        b[i].from = from; b[i].to = to; b[i].room = room;
        n++;
        fprintf(stderr, "lists: the buffer at 0x%08X (%u KB) is now at 0x%08X (%u KB)\n", from, room / 1024u, to, LIST_ROOM / 1024u);
    }
    /* The two in main memory are drawn a frame later, and the game takes the address from this table again then
       (08B861F8). It holds 0 while loading, and the game writes its own addresses back afterwards. */
    for (uint32_t t = 0x08EDA748u; t <= 0x08EDA74Cu; t += 4)
        if (from && psp_read32(t) == from) psp_write32(t, b[i].to);
    psp_cpu.r[5] = b[i].to;
    psp_cpu.r[6] = LIST_ROOM;
}

/* NPC models: the NPC pack (pack 0x30) holds 18 story NPCs twice, entries 44-61 and 62-79; 14 of the second set
   are the larger "_0" models (np_xxx_900_mh_0 ...). Detailed opens those in place of the normal ones.
   Entries 49 and 58 are left alone: their twins are not _0 models of the same NPC. Entry 17 is 603's other copy. */
int g_npc_models_detailed;
/* Diagnostic (set_now debug_boss=on): logs every pack lookup, every MEDIA.FPB file lookup and every disc read that lands
   on a boss archive that holds a PSU model (the ten that sit inside bigger files). */
static int g_dbg_boss;
void compose_debug_boss(int on) {
    extern void psp_io_watch(int64_t at);
    static const int64_t at[10] = { 1642174656, 1642340608, 1642543424, 1646557440, 1646807424, 1646844352, 1727037824, 1727257152, 1727720384, 1729794752 };
    g_dbg_boss = on; psp_io_watch(-1);
    if (on) for (int i = 0; i < 10; i++) psp_io_watch(at[i]);
    fprintf(stderr, "boss-watch: %s\n", on ? "on (10 archives watched)" : "off");
}
static uint32_t g_npc_pack, g_npc_entry, g_npc_ra;
void npc_models_remap(uint32_t *pack, uint32_t *entry) {
    g_npc_pack = *pack; g_npc_entry = *entry; g_npc_ra = psp_cpu.r[31];
    if (g_dbg_boss) {   /* diagnostic: every pack lookup while the boss watch is on */
        static int said; if (said++ < 600) fprintf(stderr, "boss-watch: pack %X entry %u (from %08X)\n", *pack, *entry, g_npc_ra);
    }
    if (*pack == 0x30u) {   /* TEST: every NPC pack lookup, once each */
        static uint8_t seen[128];
        if (*entry < 128u && !seen[*entry]) { seen[*entry] = 1; fprintf(stderr, "npc-models: pack 0x30 entry %u (from %08X)\n", *entry, g_npc_ra); }
    }
    if (!g_npc_models_detailed || *pack != 0x30u) return;
    uint32_t to;
    if (*entry == 17u) to = 77u;   /* 603's other copy */
    else if (*entry >= 44u && *entry <= 59u && *entry != 49u && *entry != 58u) to = *entry + 18u;
    else return;
    static int logged;
    if (logged < 40) { logged++; fprintf(stderr, "npc-models: entry %u -> %u (_0 model)\n", *entry, to); }
    *entry = to;
}

/* NPC models, Detailed: the five story NPCs that have event models (929, 930, 933, 934, 935) get archives built
   from them, one for each copy of them in the NPC pack. <base>/npc_models/events.p2ov: 'P2OV', u32 2, u32 count, then per archive u32 pack,
   u32 entry, u64 disc offset of the original, u32 length, the 64 bytes the disc holds there, the archive. They are
   bigger than their slots: the read of each archive gets them, and the reads of its neighbours get the disc. */
#define NPC_EV_MAX 320   /* event models for NPCs + one archive per enemy family */
static struct { uint32_t pack, entry, len; uint64_t at; uint8_t *data; int installed; } g_ev[NPC_EV_MAX];
static int g_nev;
static void p2ov_load(const char *rel, const char *tag) {
    extern const char *psp2i_base_dir(void);
    char p[1200]; snprintf(p, sizeof p, "%s/%s", psp2i_base_dir(), rel);
    FILE *f = fopen(p, "rb");
    if (!f) { fprintf(stderr, "%s: no %s\n", tag, p); return; }
    uint8_t h[12];
    uint32_t n = 0, got = 0, bytes = 0;
    if (fread(h, 1, 12, f) == 12 && !memcmp(h, "P2OV", 4) && h[4] == 2) memcpy(&n, h + 8, 4);
    for (uint32_t i = 0; i < n && g_nev < NPC_EV_MAX; i++) {
        uint8_t r[20 + 64], disc[64];
        if (fread(r, 1, sizeof r, f) != sizeof r) break;
        uint32_t pack, entry, len; uint64_t at;
        memcpy(&pack, r, 4); memcpy(&entry, r + 4, 4); memcpy(&at, r + 8, 8); memcpy(&len, r + 16, 4);
        if (!len || len > (8u << 20)) break;
        uint8_t *d = malloc(len);
        if (!d || fread(d, 1, len, f) != len) { free(d); break; }
        if (psp_io_iso_peek((int64_t)at, disc, 64) != 64 || memcmp(disc, r + 20, 64)) {
            fprintf(stderr, "%s: archive %X/%X: the disc differs, not used\n", tag, pack, entry); free(d); continue;
        }
        g_ev[g_nev].pack = pack; g_ev[g_nev].entry = entry; g_ev[g_nev].at = at; g_ev[g_nev].len = len; g_ev[g_nev].data = d; g_nev++;
        got++; bytes += len;
        if (got <= 4) fprintf(stderr, "%s: archive %X/%X loaded, %u bytes\n", tag, pack, entry, len);
    }
    fprintf(stderr, "%s: %u of %u archives loaded, %u bytes in all\n", tag, got, n, bytes);
    fclose(f);
}
static void ev_load(void) { p2ov_load("npc_models/events.p2ov", "npc-models"); }
/* Bosses: their archives are entries inside bigger MEDIA.FPB files, found through the same lookup as the NPC pack.
   An enemies.p2ov record with pack 0xFFFFFFFE names one by its place on the disc ('at') and its length there (in
   'entry'). The lookup's answer holds that length and the entry's place inside its file: when both match, the read
   that follows gets the new archive and the answer gets its length. */
#define PSP2I_MEDIA_AT 0x56F8D000ll   /* MEDIA.FPB in the disc image; a record is only loaded when the disc holds its 64 check bytes there */
static uint32_t g_fpb_last_place;
extern int g_enemy_models_detailed;
static void enemy_p2ov_once(void) { static int tried; if (!tried) { tried = 1; p2ov_load("enemy_models/enemies.p2ov", "enemy-models"); } }
static void boss_after_lookup(uint32_t out) {
    uint32_t w[8];
    for (int j = 0; j < 8; j++) w[j] = psp_read32(out + 4u * (uint32_t)j);
    if (g_dbg_boss) { static int said; if (said++ < 600) fprintf(stderr, "boss-watch: answer at %08X: %X %X %X %X %X %X %X %X (file place %X)\n", out, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7], g_fpb_last_place); }
    if (!g_enemy_models_detailed) return;
    enemy_p2ov_once();
    for (int i = 0; i < g_nev; i++) {
        if (g_ev[i].pack != 0xFFFFFFFEu) continue;
        const int64_t media = (int64_t)g_ev[i].at - PSP2I_MEDIA_AT, rel = media - (int64_t)g_fpb_last_place;
        int js = -1, jp = -1;
        for (int j = 0; j < 8; j++) {
            if (w[j] == g_ev[i].entry && js < 0) js = j;
            else if (jp < 0 && ((int64_t)w[j] == rel || (int64_t)w[j] == media || (int64_t)w[j] * 0x40 == rel || (int64_t)w[j] * 0x800 == media || (int64_t)w[j] == (int64_t)g_ev[i].at)) jp = j;
        }
        if (js < 0 || jp < 0) continue;
        if (!g_ev[i].installed) { psp_io_set_read_overlay((int64_t)g_ev[i].at, g_ev[i].data, g_ev[i].len); g_ev[i].installed = 1; }
        psp_io_arm_read_overlay((int64_t)g_ev[i].at);
        psp_write32(out + 4u * (uint32_t)js, g_ev[i].len);
        static int logged; if (logged++ < 32) fprintf(stderr, "enemy-models: boss archive at %llX -> the detailed one (%u bytes, was %u; answer words %d and %d)\n", (long long)g_ev[i].at, g_ev[i].len, g_ev[i].entry, js, jp);
        return;
    }
}
/* Weapon detail, Detailed: PSU's weapon models in Infinity's archives. All weapons are entries of one 'Pack' file inside
   MEDIA.FPB, found by the same lookup as the NPC pack; its answer holds the entry's place in that file (word 1) and its
   length (word 2). <base>/weapon_models/weapons.p2ov holds records with pack 0xFFFFFFFD, entry = the length on the disc.
   Left and right weapons are neighbours there, so each overlay is only for a read that starts at its own entry. */
#define PSP2I_WEAPONS_AT (PSP2I_MEDIA_AT + 0x5784800ll)
int g_weapon_detail;
static struct { uint32_t place, was, len; uint8_t *data; } *g_wp;
static int g_nwp;
static int wp_cmp(const void *a, const void *b) { const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return x < y ? -1 : x > y; }
static void weapons_load(void) {
    extern const char *psp2i_base_dir(void);
    char p[1200]; snprintf(p, sizeof p, "%s/weapon_models/weapons.p2ov", psp2i_base_dir());
    FILE *f = fopen(p, "rb");
    if (!f) { fprintf(stderr, "weapon-detail: no %s\n", p); return; }
    uint8_t h[12]; uint32_t n = 0, bytes = 0;
    if (fread(h, 1, 12, f) == 12 && !memcmp(h, "P2OV", 4) && h[4] == 2) memcpy(&n, h + 8, 4);
    if (n > 1200) n = 0;   /* more than the engine's overlay list holds beside the others */
    g_wp = n ? calloc(n, sizeof *g_wp) : NULL;
    for (uint32_t i = 0; g_wp && i < n; i++) {
        uint8_t r[20 + 64], disc[64]; uint32_t pack, was, len; uint64_t at;
        if (fread(r, 1, sizeof r, f) != sizeof r) break;
        memcpy(&pack, r, 4); memcpy(&was, r + 4, 4); memcpy(&at, r + 8, 8); memcpy(&len, r + 16, 4);
        if (pack != 0xFFFFFFFDu || len < 64 || len > (1u << 20) || (int64_t)at < PSP2I_WEAPONS_AT) break;
        uint8_t *d = malloc(len);
        if (!d || fread(d, 1, len, f) != len) { free(d); break; }
        if (psp_io_iso_peek((int64_t)at, disc, 64) != 64 || memcmp(disc, r + 20, 64)) { free(d); continue; }   /* another disc */
        g_wp[g_nwp].place = (uint32_t)((int64_t)at - PSP2I_WEAPONS_AT); g_wp[g_nwp].was = was; g_wp[g_nwp].len = len; g_wp[g_nwp].data = d; g_nwp++;
        bytes += len;
    }
    fclose(f);
    if (g_nwp) qsort(g_wp, (size_t)g_nwp, sizeof *g_wp, wp_cmp);
    fprintf(stderr, "weapon-detail: %d of %u archives loaded, %u bytes in all\n", g_nwp, n, bytes);
}
static void weapon_after_lookup(uint32_t out) {
    static int tried;
    if (!tried) { tried = 1; weapons_load(); }
    if (!g_nwp) return;
    const uint32_t place = psp_read32(out + 4), was = psp_read32(out + 8);
    int lo = 0, hi = g_nwp - 1;
    while (lo < hi) { const int mid = (lo + hi) / 2; if (g_wp[mid].place < place) lo = mid + 1; else hi = mid; }
    if (g_wp[lo].place != place || g_wp[lo].was != was) return;
    const int64_t at = PSP2I_WEAPONS_AT + place;
    psp_io_set_read_overlay(at, g_wp[lo].data, g_wp[lo].len);
    psp_io_arm_read_overlay_near(at);
    psp_write32(out + 8, g_wp[lo].len);
    static int logged; if (logged++ < 40) fprintf(stderr, "weapon-detail: entry at %X -> PSU's model (%u bytes, was %u)\n", place, g_wp[lo].len, was);
}
void npc_models_after_lookup(uint32_t out, int ok) {
    if (ok && g_weapon_detail) weapon_after_lookup(out);
    if (ok && (g_enemy_models_detailed || g_dbg_boss)) boss_after_lookup(out);
    if (!g_npc_models_detailed || !ok || g_npc_pack != 0x30u) return;
    static int tried;
    if (!tried) { tried = 1; ev_load(); }
    for (int i = 0; i < g_nev; i++) {
        if (g_ev[i].pack != g_npc_pack || g_ev[i].entry != g_npc_entry) continue;
        if (g_npc_ra != 0x08DA49ECu) { fprintf(stderr, "npc-models: entry %u read the other way (from %08X): left as it is\n", g_npc_entry, g_npc_ra); return; }
        /* her archive stays where it is; the read of it (only that one) gets the new bytes, and the longer size */
        if (!g_ev[i].installed) { psp_io_set_read_overlay((int64_t)g_ev[i].at, g_ev[i].data, g_ev[i].len); g_ev[i].installed = 1; }
        psp_io_arm_read_overlay((int64_t)g_ev[i].at);
        psp_write32(out + 8, g_ev[i].len);
        static int logged; if (logged++ < 32) fprintf(stderr, "npc-models: entry %u -> its event model (%u bytes)\n", g_npc_entry, g_ev[i].len);
        return;
    }
}

/* Enemy models, Detailed: PSU's meshes, converted to this game's format, in place of the cut-down ones.
   An enemy's archive is one file in MEDIA.FPB, found by name hash in the table at the head of file.fpb (in memory at
   0x08EA1710: 8192 buckets, then 8-byte rows of hash and offset). The game's 08B8B0A4 turns a row number into the
   file's place and takes its size from the next row, so a bigger archive needs the size given here.
   <base>/enemy_models/enemies.p2ov holds the archives (pack 0xFFFFFFFF, entry = the name's hash). */
int g_enemy_models_detailed;
static uint32_t g_fpb_idx, g_fpb_out;
void fpb_lookup_begin(uint32_t idx, uint32_t out) { g_fpb_idx = idx & 0x1FFFu; g_fpb_out = out; }
void fpb_lookup_end(uint32_t place) {
    if (place) g_fpb_last_place = place;
    if (g_dbg_boss) { static int said; if (said++ < 600) fprintf(stderr, "boss-watch: file row %u hash %08X place %X size-out %08X (from %08X)\n", g_fpb_idx, psp_read32(0x08EA5710u + 8u * g_fpb_idx), place, g_fpb_out, psp_cpu.r[31]); }
    if (!g_enemy_models_detailed || !place) return;   /* out is 0 when the game only wants the place, as it does to open the file */
    static int tried, first;
    if (!tried) { tried = 1; enemy_p2ov_once(); }
    (void)first;
    const uint32_t hash = psp_read32(0x08EA5710u + 8u * g_fpb_idx), row = psp_read32(0x08EA5714u + 8u * g_fpb_idx);
    if (!(row & 0x80000000u)) return;   /* not a MEDIA.FPB file */
    for (int i = 0; i < g_nev; i++) {
        if (g_ev[i].pack != 0xFFFFFFFFu || g_ev[i].entry != hash) continue;
        if (!g_ev[i].installed) { psp_io_set_read_overlay((int64_t)g_ev[i].at, g_ev[i].data, g_ev[i].len); g_ev[i].installed = 1; }
        psp_io_arm_read_overlay((int64_t)g_ev[i].at);
        if (g_fpb_out) psp_write32(g_fpb_out, g_ev[i].len);
        static int logged; if (logged++ < 32) fprintf(stderr, "enemy-models: file %08X at %X -> the detailed archive (%u bytes)%s\n", hash, place, g_ev[i].len, g_fpb_out ? ", size given" : "");
        return;
    }
}
