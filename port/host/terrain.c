/* Terrain detail (Settings, Graphics; ini terrain_detail=detailed): a map's strips drawn from fuller meshes.
   Infinity's maps are Phantasy Star Universe's, cut down for the PSP. <base>/terrain/terrain.p2tr holds the fuller mesh for
   each strip it knows, told by the strip's own bytes. The game keeps, moves and hides its map as before: only the corners
   handed to the graphics chip change, so no game memory is used and the setting works at once. Walls and floors the
   characters stand on stay Infinity's.
   File: 'P2TR', u32 1, u32 count, u32 0, then per strip u32 corners, u32 vertex type, u64 key, u32 vertex place, u32 vertices,
   u32 index place, u32 indices, u32 0, u32 0 (sorted by corners); vertices: float u, v, RGBA8, float x, y, z; indices u16. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "psprecomp/render.h"
#include "terrain.h"

typedef struct { uint32_t cnt, vt; uint64_t key; uint32_t v, nv, ix, ni, r0, r1; } entry;
extern const char *psp2i_base_dir(void);
static volatile int g_on;
static uint8_t *g_file;
static const entry *g_e;
static uint32_t g_n;
static uint32_t g_first[65537];   /* first entry with at least this many corners */

static void load(void) {
    char p[1200];
    snprintf(p, sizeof p, "%s/terrain/terrain.p2tr", psp2i_base_dir());
    FILE *f = fopen(p, "rb");
    if (!f) { fprintf(stderr, "terrain: no %s\n", p); return; }
    fseek(f, 0, SEEK_END);
    const long len = ftell(f);
    rewind(f);
    uint32_t h[4] = { 0 };
    uint8_t *d = len >= 16 && len < (512l << 20) ? (uint8_t *)malloc((size_t)len) : NULL;
    int ok = d && fread(d, 1, (size_t)len, f) == (size_t)len;
    fclose(f);
    if (ok) memcpy(h, d, 16);
    ok = ok && !memcmp(d, "P2TR", 4) && h[1] == 1 && h[2] <= ((uint64_t)len - 16) / sizeof(entry);
    const entry *e = ok ? (const entry *)(d + 16) : NULL;
    for (uint32_t i = 0; ok && i < h[2]; i++) {
        const uint64_t v = (uint64_t)e[i].v + (uint64_t)e[i].nv * 24, x = (uint64_t)e[i].ix + (uint64_t)e[i].ni * 2;
        ok = v <= (uint64_t)len && x <= (uint64_t)len && !(e[i].v & 3) && !(e[i].ix & 1) && e[i].nv && e[i].nv <= 65535 &&
             e[i].ni && e[i].ni <= 3 * 65535 && e[i].cnt < 65536 && (!i || e[i].cnt >= e[i - 1].cnt);
        const uint16_t *k = (const uint16_t *)(d + e[i].ix);
        for (uint32_t j = 0; ok && j < e[i].ni; j++) ok = k[j] < e[i].nv;
    }
    if (!ok) { fprintf(stderr, "terrain: %s cannot be read\n", p); free(d); return; }
    for (uint32_t c = 0, i = 0; c <= 65536; c++) { while (i < h[2] && e[i].cnt < c) i++; g_first[c] = i; }
    g_file = d; g_e = e; g_n = h[2];
    fprintf(stderr, "terrain: %u strips have a fuller mesh, %ld KB\n", g_n, len >> 10);
}

static uint64_t fnv(uint64_t h, const uint8_t *p) {
    for (int i = 0; i < 32; i++) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

/* on the GE thread */
static int swap(uint32_t cnt, uint32_t vt, const uint8_t *data, uint32_t bytes, psp_gpu_mesh *o) {
    if (!g_on) return 0;
    static int tried;
    if (!tried) { tried = 1; load(); }
    if (!g_n || cnt > 65535 || bytes < 32 || g_first[cnt] == g_first[cnt + 1]) return 0;
    const uint64_t k = fnv(fnv(fnv(0xCBF29CE484222325ull, data), data + ((bytes / 2) & ~3u)), data + bytes - 32);
    for (uint32_t i = g_first[cnt]; i < g_first[cnt + 1]; i++) {
        if (g_e[i].key != k || g_e[i].vt != vt) continue;
        o->v = g_file + g_e[i].v; o->nv = g_e[i].nv; o->idx = (const uint16_t *)(g_file + g_e[i].ix); o->nidx = g_e[i].ni;
        static uint32_t said;
        if (!said++) fprintf(stderr, "terrain: the first fuller strip is drawn, %u triangles for %u corners\n", o->nidx / 3, cnt);
        return 1;
    }
    return 0;
}

void terrain_set(int on) {
    g_on = on;
    psp_gpu_set_mesh_hook(swap);
}
