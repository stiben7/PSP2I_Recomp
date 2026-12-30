/* The launcher's menu sounds come from the player's own running game: the SYSTEM sound bank stays loaded at a fixed place
   (PPHD header and VAG data). Notes 14, 12 and 13 are the cursor, confirm and back. Nothing is shipped with the app. */
#include "menu_sounds.h"
#include <psprecomp/mem.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define BANK_HEAD 0x08EF0480u
#define BANK_DATA 0x08EF1B00u
#define RATE_OUT  44100

static const struct { const char *name; uint32_t vag, rate, at, size; } SOUND[3] = {
    { "move.wav", 2, 11025, 8336, 1584 }, { "confirm.wav", 0, 16000, 0, 7200 }, { "back.wav", 1, 6000, 7200, 1136 } };

/* PSP ADPCM: 16-byte blocks of 28 samples */
static int decode(const uint8_t *b, uint32_t size, int16_t *out) {
    static const int C[5][2] = { { 0, 0 }, { 60, 0 }, { 115, -52 }, { 98, -55 }, { 122, -60 } };
    int n = 0, h1 = 0, h2 = 0;
    for (uint32_t p = 0; p + 16 <= size && b[p + 1] != 7; p += 16) {
        const int shift = b[p] & 15, f = (b[p] >> 4) > 4 ? 4 : b[p] >> 4;
        for (int i = 0; i < 28; i++) {
            const int q = b[p + 2 + i / 2] >> (i & 1 ? 4 : 0) & 15;
            int v = ((q > 7 ? q - 16 : q) * 4096 >> shift) + ((h1 * C[f][0] + h2 * C[f][1] + 32) >> 6);
            v = v < -32768 ? -32768 : v > 32767 ? 32767 : v;
            h2 = h1; h1 = v; out[n++] = (int16_t)v;
        }
        if (b[p + 1] == 1) break;
    }
    return n;
}

static void le(uint8_t *p, uint32_t v, int n) { while (n--) { *p++ = (uint8_t)v; v >>= 8; } }

static int write_wav(const char *path, const int16_t *s, int n, uint32_t rate) {
    const int total = (int)((int64_t)n * RATE_OUT / rate);
    uint8_t head[44] = "RIFF....WAVEfmt ", *d = malloc((size_t)total * 2);
    if (!d) return 0;
    for (int i = 0; i < total; i++) {
        const int64_t at = (int64_t)i * rate;
        const int k = (int)(at / RATE_OUT), r = (int)(at % RATE_OUT), a = s[k], b = k + 1 < n ? s[k + 1] : 0;
        le(d + i * 2, (uint32_t)(a + (int64_t)(b - a) * r / RATE_OUT), 2);
    }
    le(head + 4, 36 + (uint32_t)total * 2, 4); le(head + 16, 16, 4); le(head + 20, 1, 2); le(head + 22, 1, 2);
    le(head + 24, RATE_OUT, 4); le(head + 28, RATE_OUT * 2, 4); le(head + 32, 2, 2); le(head + 34, 16, 2);
    memcpy(head + 36, "data", 4); le(head + 40, (uint32_t)total * 2, 4);
    char part[1200];
    snprintf(part, sizeof part, "%s.part", path);
    FILE *f = fopen(part, "wb");
    int ok = f && fwrite(head, 1, 44, f) == 44 && fwrite(d, 2, (size_t)total, f) == (size_t)total;
    if (f && fclose(f)) ok = 0;
    free(d);
    if (ok) ok = rename(part, path) == 0;
    if (!ok) remove(part);
    return ok;
}

int menu_sounds_save(const char *dir) {
    char path[1100];
    int have = 0;
    for (int i = 0; i < 3; i++) {
        struct stat st;
        snprintf(path, sizeof path, "%s/%s", dir, SOUND[i].name);
        have += stat(path, &st) == 0 && st.st_size > 44;
    }
    if (have == 3) return 1;
    const uint8_t *h = psp_mem.ram + (BANK_HEAD - 0x08000000u), *d = psp_mem.ram + (BANK_DATA - 0x08000000u);
    if (memcmp(h, "PPHD", 4)) return 0;              /* not loaded yet */
    uint32_t vags;
    memcpy(&vags, h + 24, 4);
    if (vags > 0x2000 || memcmp(h + vags, "PPVA", 4)) return 0;
    for (int i = 0; i < 3; i++) {                    /* the bank has to list exactly these three */
        uint32_t e[4];
        memcpy(e, h + vags + 32 + 16 * SOUND[i].vag, 16);
        if (e[0] != SOUND[i].at || e[1] != SOUND[i].rate || e[2] != SOUND[i].size) return 0;
    }
    mkdir(dir, 0700);
    static int16_t pcm[7200 / 16 * 28];
    for (int i = 0; i < 3; i++) {
        const int n = decode(d + SOUND[i].at, SOUND[i].size, pcm);
        int peak = 0;
        for (int k = 0; k < n; k++) if (abs(pcm[k]) > peak) peak = abs(pcm[k]);
        if (peak < 4000) return 0;                   /* the data is not there yet */
        snprintf(path, sizeof path, "%s/%s", dir, SOUND[i].name);
        if (!write_wav(path, pcm, n, SOUND[i].rate)) { fprintf(stderr, "launcher: could not save %s\n", path); return 1; }
    }
    fprintf(stderr, "launcher: menu sounds saved from the game\n");
    return 1;
}
