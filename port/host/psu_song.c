/* Two kinds of music come off the disc: recordings (ATRAC3plus, see atrac_at3.c) and songs kept as notes, which
   Sony's player library plays live with a small set of instruments through sceSas. The game keeps the state of
   both in one place; it is read here before every block of sound, so that PSU's recording starts, pauses, fades
   and stops with the notes. The notes go on playing underneath, unheard: the game's own code sees no difference. */
#include "psu_song.h"
#include "psu_music.h"
#include "atrac_at3.h"

#include <psprecomp/hle.h>
#include <psprecomp/mem.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PLAYER   0x08EF0210u   /* +24 the file, +32 playing, +36 paused, +40 volume with the fades in it, 0..4096 */
#define BIND     0x444E4942u   /* a song from notes: instruments, their samples and a MIDI file in one */
#define RAM_LO   0x08800000u
#define RAM_HI   0x0C000000u
#define MOST     2048

static psu_music *g_psu;
static uint32_t g_file, g_mark, g_len;     /* which song g_psu was looked for */
static int g_was_playing, g_paused;
static float g_vol, g_vol_now, g_mix;      /* g_mix: 0 the notes .. 1 PSU */
static double g_e_notes, g_e_psu;          /* loudness of both, for the log */
static uint64_t g_n;

static void report(void) {
    if (g_psu && g_n > 44100 * 5)
        fprintf(stderr, "audio: that song: notes %.0f, PSU %.0f (loudness over %.0f s)\n", sqrt(g_e_notes / (double)g_n), sqrt(g_e_psu / (double)g_n), (double)g_n / 44100.0);
    g_e_notes = g_e_psu = 0.0; g_n = 0;
}

static void look(uint32_t file, uint32_t midi, uint32_t len) {
    report();
    psu_music_close(g_psu);
    g_psu = NULL;
    uint8_t *b = (uint8_t *)malloc(len);
    if (!b) return;
    for (uint32_t i = 0; i < len; i++) b[i] = psp_read8(midi + i);
    g_psu = psu_music_match_song(b, (int)len);
    free(b);
    g_file = file;
}

static int begin(uint32_t *addr, uint32_t *size) {
    const uint32_t file = psp_read32(PLAYER + 24);
    const int playing = psp_read32(PLAYER + 32) == 1;
    if (!playing || file < RAM_LO || file > RAM_HI - 64 || (file & 3) || psp_read32(file) != BIND) { g_was_playing = 0; return 0; }
    const uint32_t midi_at = psp_read32(file + 24), len = psp_read32(file + 28), all = midi_at + len;
    if (midi_at < 32 || midi_at > 0x400000 || len < 22 || len > 0x100000 || file + all > RAM_HI) { g_was_playing = 0; return 0; }
    const uint32_t mark = psp_read32((file + midi_at + 64) & ~3u) ^ psp_read32((file + midi_at + len / 2) & ~3u);
    if (!g_was_playing || file != g_file || len != g_len || mark != g_mark) {   /* it starts, or another one is there */
        g_len = len; g_mark = mark;
        look(file, file + midi_at, len);
        g_vol_now = -1.0f;
        g_mix = psu_music_enabled() ? 1.0f : 0.0f;
    }
    g_was_playing = 1;
    g_paused = psp_read32(PLAYER + 36) != 0;
    const int v = (int)psp_read32(PLAYER + 40);
    g_vol = v <= 0 ? 0.0f : v >= 4096 ? 1.0f : (float)v / 4096.0f;
    *addr = file; *size = all;
    return 1;
}

static void mix(int32_t *l, int32_t *r, const int32_t *nl, const int32_t *nr, uint32_t n) {
    static float pl[MOST], pr[MOST];
    if (n > MOST) n = MOST;
    const int psu = g_psu && !g_paused;
    if (psu) psu_music_render(g_psu, pl, pr, (int)n);   /* also while it is switched off, to be in step when it is switched on */
    const float level = atrac_at3_level(), want = g_psu && psu_music_enabled() ? 1.0f : 0.0f, step = 1.0f / 4410.0f;
    static FILE *dump;                      /* PSP2I_SONG_DUMP=file: both versions side by side (notes, PSU; mono), for tests */
    static int asked;
    if (!asked) { const char *e = getenv("PSP2I_SONG_DUMP"); asked = 1; if (e && *e) dump = fopen(e, "wb"); }
    if (dump && psu) for (uint32_t i = 0; i < n; i++) {
        const float two[2] = { (float)(nl[i] + nr[i]) / 65536.0f, (pl[i] + pr[i]) * 0.5f * g_vol };
        fwrite(two, 4, 2, dump);
    }
    float vol = g_vol_now < 0.0f ? g_vol : g_vol_now;
    const float dv = (g_vol - vol) / (float)n;
    for (uint32_t i = 0; i < n; i++) {
        g_mix = g_mix < want ? fminf(want, g_mix + step) : fmaxf(want, g_mix - step);
        vol += dv;
        const float a = (1.0f - g_mix) * level, b = psu ? g_mix * level * vol * 32767.0f : 0.0f;
        l[i] += (int32_t)((float)nl[i] * a + (psu ? pl[i] * b : 0.0f));
        r[i] += (int32_t)((float)nr[i] * a + (psu ? pr[i] * b : 0.0f));
        if (psu) {
            const double x = 32767.0 * vol;
            g_e_notes += ((double)nl[i] * nl[i] + (double)nr[i] * nr[i]) / 2.0;
            g_e_psu += ((double)pl[i] * pl[i] + (double)pr[i] * pr[i]) / 2.0 * x * x;
        }
    }
    if (psu) g_n += n;
    g_vol_now = g_vol;
}

void psu_song_init(void) { psp_sas_set_song(begin, mix); }
