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
        const rec *r = &s->r[i];
        int same = 1;   /* the sheet must still hold what this part put there */
        for (int y = 0; y < r->h && same; y++) same = !memcmp(cur + (size_t)(r->dy + y) * w + r->dx, r->orig + (size_t)y * r->w, (size_t)r->w);
        if (!same) continue;
        valid++;
        const int ent = key_entry(r->key);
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

/* NPC models: the NPC pack (pack 0x30) holds 18 story NPCs twice, entries 44-61 and 62-79; 14 of the second set
   are the larger "_0" models (np_xxx_900_mh_0 ...). Detailed opens those in place of the normal ones.
   Entries 49 and 58 are left alone: their twins are not _0 models of the same NPC. Entry 17 is 603's other copy. */
int g_npc_models_detailed;
static uint32_t g_npc_pack, g_npc_entry, g_npc_ra;
void npc_models_remap(uint32_t *pack, uint32_t *entry) {
    g_npc_pack = *pack; g_npc_entry = *entry; g_npc_ra = psp_cpu.r[31];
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
#define NPC_EV_MAX 48
static struct { uint32_t pack, entry, len; uint64_t at; uint8_t *data; int installed; } g_ev[NPC_EV_MAX];
static int g_nev;
static void ev_load(void) {
    extern const char *psp2i_base_dir(void);
    char p[1200]; snprintf(p, sizeof p, "%s/npc_models/events.p2ov", psp2i_base_dir());
    FILE *f = fopen(p, "rb");
    if (!f) { snprintf(p, sizeof p, "%s/npc_models/ev934.p2ov", psp2i_base_dir()); f = fopen(p, "rb"); }
    if (!f) { fprintf(stderr, "npc-models: no %s\n", p); return; }
    uint8_t h[12];
    uint32_t n = 0;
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
            fprintf(stderr, "npc-models: event model for entry %u: the disc differs, not used\n", entry); free(d); continue;
        }
        g_ev[g_nev].pack = pack; g_ev[g_nev].entry = entry; g_ev[g_nev].at = at; g_ev[g_nev].len = len; g_ev[g_nev].data = d; g_nev++;
        fprintf(stderr, "npc-models: event model for pack 0x%X entry %u loaded, %u bytes\n", pack, entry, len);
    }
    fclose(f);
}
void npc_models_after_lookup(uint32_t out, int ok) {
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
