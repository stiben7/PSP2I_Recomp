/* The game keeps its effects as 4-bit VAG at 6 to 32 kHz; PSU has most of the same recordings as 16-bit PCM at
   44.1 kHz. When a voice starts, its VAG data is recognised by a hash of all of it, and the voice then reads PSU's
   samples at the same place in the sound (sascore.c). Pitch, volume, envelope, loops and the end stay the game's. */
#include "psu_sfx.h"

#include <psprecomp/hle.h>
#include <psprecomp/mem.h>

#ifndef _WIN32
#  include <pthread.h>
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint64_t hash; uint32_t at, samples; float lag, ratio, gain; uint32_t guest; } row;

static uint8_t *g_file;
static size_t g_size;
static psp_sas_alt *g_alt;
static uint64_t *g_hash;
static int g_n;
static volatile int g_taken;   /* loaded or loading: the sounds in use are never swapped */
static volatile int g_on, g_ready;
static uint32_t g_from_psu, g_own;

int psu_sfx_count(void) { return g_ready ? g_n : 0; }
void psu_sfx_enable(int on) { g_on = on != 0; }
int psu_sfx_enabled(void) { return g_on; }

/* To learn which sound is which: with a file called log_sounds next to psu_sounds.bin, each different sound is
   written to the log the first time it plays, by its hash (nothing of the sound itself). */
static int g_log;
static void log_new(uint64_t h, int hit, uint32_t bytes) {
    static uint64_t seen[4096];
    static int n;
    uint32_t i = (uint32_t)(h ^ h >> 32) & 4095;
    if (n >= 3000) return;
    for (; seen[i]; i = (i + 1) & 4095) if (seen[i] == h) return;
    seen[i] = h; n++;
    fprintf(stderr, "sound: %016llx %s %u\n", (unsigned long long)h, hit ? "PSU" : "own", bytes);
}

uint64_t psu_sfx_hash(uint32_t addr, uint32_t size, uint32_t *bytes) {
    uint64_t h = 0xCBF29CE484222325ull;
    uint32_t p = 0;
    for (; p + 16 <= size; p += 16) {     /* to the end mark: the size the game gives can be larger */
        const uint8_t flag = psp_read8(addr + p + 1);
        if (flag == 7) break;
        for (uint32_t i = 0; i < 16; i++) h = (h ^ psp_read8(addr + p + i)) * 0x100000001B3ull;
        if (flag == 1) break;
    }
    if (bytes) *bytes = p;
    return h;
}

static const psp_sas_alt *find(uint32_t addr, uint32_t size) {
    if (!g_on || !g_ready || !addr || size < 16 || size > 0x200000u) return NULL;
    uint32_t p;
    const uint64_t h = psu_sfx_hash(addr, size, &p);
    int lo = 0, hi = g_n;
    while (lo < hi) { const int m = (lo + hi) / 2; if (g_hash[m] < h) lo = m + 1; else hi = m; }
    const int hit = lo < g_n && g_hash[lo] == h;
    if (hit) g_from_psu++; else g_own++;
    if (g_log) log_new(h, hit, p);
    if ((g_from_psu + g_own) % 500 == 20) fprintf(stderr, "audio: effects so far: %u from PSU, %u the game's own\n", g_from_psu, g_own);
    return hit ? &g_alt[lo] : NULL;
}

/* reading it takes a second or more from an SD card: not on the game's time */
static void *load(void *arg) {
    char *path = (char *)arg;
    FILE *f = fopen(path, "rb");
    uint8_t head[16];
    long end = 0;
    if (f && !fseek(f, 0, SEEK_END)) { end = ftell(f); fseek(f, 0, SEEK_SET); }
    if (!f || end < 16 || !(g_file = (uint8_t *)malloc((size_t)end)) || fread(g_file, 1, (size_t)end, f) != (size_t)end) goto bad;
    g_size = (size_t)end;
    memcpy(head, g_file, 16);
    uint32_t ver, n;
    memcpy(&ver, head + 4, 4); memcpy(&n, head + 8, 4);
    if (memcmp(head, "PSFX", 4) || ver != 1 || !n || n > 100000 || 16 + (size_t)n * sizeof(row) > g_size) goto bad;
    g_alt = (psp_sas_alt *)calloc(n, sizeof *g_alt);
    g_hash = (uint64_t *)calloc(n, sizeof *g_hash);
    if (!g_alt || !g_hash) goto bad;
    for (uint32_t i = 0; i < n; i++) {
        row r;
        memcpy(&r, g_file + 16 + i * sizeof r, sizeof r);
        if ((r.at & 1) || r.at > g_size || (uint64_t)r.samples * 2 > g_size - r.at || !(r.ratio > 0.1f && r.ratio < 64.0f)
            || !(r.gain > -8.0f && r.gain < 8.0f) || !(r.lag > -1e7f && r.lag < 1e7f) || (i && r.hash <= g_hash[i - 1])) goto bad;
        g_hash[i] = r.hash;
        g_alt[i] = (psp_sas_alt){ (const int16_t *)(const void *)(g_file + r.at), r.samples, r.guest, r.lag, r.ratio, r.gain };
    }
    g_n = (int)n;
#ifdef _WIN32
    g_ready = 1;
#else
    __atomic_store_n(&g_ready, 1, __ATOMIC_RELEASE);
#endif
    fprintf(stderr, "audio: %d of the game's effects have a PSU recording (%s, %u MB)\n", g_n, path, (unsigned)(g_size >> 20));
    fclose(f); free(path);
    return NULL;
bad:
    if (f) { fprintf(stderr, "audio: %s cannot be used\n", path); fclose(f); }
    free(g_file); free(g_alt); free(g_hash); free(path);
    g_file = NULL; g_alt = NULL; g_hash = NULL;
    g_taken = 0;
    return NULL;
}

int psu_sfx_open(const char *path) {
    FILE *f = g_taken ? NULL : fopen(path, "rb");
    if (!f) return 0;
    fclose(f);
    char *p = strdup(path);
    if (!p) return 0;
    g_taken = 1;
    char *cut = strrchr(p, '/');
#ifdef _WIN32
    if (!cut || strrchr(p, '\\') > cut) cut = strrchr(p, '\\');
#endif
    char lp[1200];
    snprintf(lp, sizeof lp, "%.*slog_sounds", cut ? (int)(cut + 1 - p) : 0, p);
    if ((f = fopen(lp, "rb"))) { fclose(f); g_log = 1; }
    psp_sas_set_alt(find);
#ifdef _WIN32
    load(p);
#else
    pthread_t t;
    if (pthread_create(&t, NULL, load, p)) { free(p); g_taken = 0; return 0; }
    pthread_detach(t);
#endif
    return 1;
}
