/* PSU's music is CRI ADX: 4-bit ADPCM at 48 or 44.1 kHz, about 430 kbit/s against the 48 kbit/s of the
   ATRAC3plus here. Some of the files are scrambled (type 8, the block scales are XORed with a number
   sequence). The idea of recognising a track by its first frames, and the reading of these files, follow
   kirigaia's replacement-music patch for this port. */
#include "psu_music.h"
#include "psu_music_table.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TAPS 32
#define PHASES 256

struct psu_music {
    FILE *f;
    int ch, sr, scrambled, c1, c2, bad;
    uint32_t data_off, total, loop_s, loop_e, frame, pos;
    int loop_on, once, h1[2], h2[2], snap_ok, snap_h1[2], snap_h2[2];
    uint16_t x;
    float buf[32][2];
    int buf_pos, buf_n, skip;
    float hist[TAPS * 2][2];   /* the last TAPS source samples, kept twice so that a run of them is never split */
    int head;
    double frac, step;
    float gain;
    uint64_t hash;
    uint32_t start;
    float (*fir)[TAPS];        /* PHASES + 1 rows */
};

static char g_dir[900];
static volatile int g_on;
static int g_found;
int psu_music_count(void) { return g_found; }
static uint8_t g_have[sizeof FILES / sizeof FILES[0]];

void psu_music_enable(int on) { g_on = on != 0; }
int psu_music_enabled(void) { return g_on; }

static uint64_t hash_of(const uint8_t *p, int n) {
    uint64_t h = 0xCBF29CE484222325ull;
    for (int i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

static FILE *open_named(int file) {
    char path[1000];
    for (int k = 0; k < 2; k++) {
        snprintf(path, sizeof path, "%s/%s%s", g_dir, FILES[file], k ? ".adx" : "");
        FILE *f = fopen(path, "rb");
        if (f) return f;
    }
    return NULL;
}

const char *psu_music_file(int i) { return i >= 0 && i < (int)(sizeof FILES / sizeof FILES[0]) ? FILES[i] : NULL; }

int psu_music_set_dir(const char *dir) {
    int n = 0;
    snprintf(g_dir, sizeof g_dir, "%s", dir ? dir : "");
    for (size_t i = 0; i < sizeof FILES / sizeof FILES[0]; i++) {
        FILE *f = g_dir[0] ? open_named((int)i) : NULL;
        g_have[i] = f != NULL;
        if (f) { n++; fclose(f); }
    }
    if (n) fprintf(stderr, "audio: %d of %d PSU music files found in %s\n", n, (int)(sizeof FILES / sizeof FILES[0]), g_dir);
    g_found = n;
    return n;
}

static uint32_t be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static uint16_t next_x(uint16_t x) { return (uint16_t)((x * 0x5F27u + 0x673Fu) & 0x7FFF); }

static void seek_to(psu_music *m, uint32_t sample) {
    if (sample >= m->total) sample = 0;
    m->frame = sample / 32;
    uint16_t x = 0x5DEB;
    if (m->scrambled) for (uint32_t i = 0, n = m->frame * (uint32_t)m->ch; i < n; i++) x = next_x(x);
    m->x = x;
    const int snap = m->snap_ok && m->loop_on && sample == m->loop_s;
    for (int c = 0; c < 2; c++) { m->h1[c] = snap ? m->snap_h1[c] : 0; m->h2[c] = snap ? m->snap_h2[c] : 0; }
    m->pos = sample;
    m->skip = (int)(sample % 32);
    m->buf_pos = m->buf_n = 0;
    fseek(m->f, (long)(m->data_off + m->frame * 18u * (uint32_t)m->ch), SEEK_SET);
}

static int fill(psu_music *m) {
    uint8_t b[2][18];
    if (m->loop_on && !m->snap_ok && m->frame == m->loop_s / 32) {
        memcpy(m->snap_h1, m->h1, sizeof m->h1); memcpy(m->snap_h2, m->h2, sizeof m->h2); m->snap_ok = 1;
    }
    if (m->frame >= (m->total + 31) / 32 || fread(b, 18, (size_t)m->ch, m->f) != (size_t)m->ch) return 0;
    for (int c = 0; c < m->ch; c++) {
        int scale = (b[c][0] << 8) | b[c][1];
        if (m->scrambled) { if (scale) scale ^= m->x; m->x = next_x(m->x); }   /* empty blocks are left as they are */
        if (scale & 0xE000) m->bad++;
        scale = (scale & 0x1FFF) + 1;
        int h1 = m->h1[c], h2 = m->h2[c];
        for (int i = 0; i < 32; i++) {
            int d = (i & 1) ? (b[c][2 + i / 2] & 0xF) : (b[c][2 + i / 2] >> 4);
            if (d & 8) d -= 16;
            int v = d * scale + ((m->c1 * h1 + m->c2 * h2) >> 12);
            v = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
            m->buf[i][c] = (float)v;
            h2 = h1; h1 = v;
        }
        m->h1[c] = h1; m->h2[c] = h2;
    }
    if (m->ch == 1) for (int i = 0; i < 32; i++) m->buf[i][1] = m->buf[i][0];
    m->frame++;
    m->buf_n = 32; m->buf_pos = m->skip; m->skip = 0;
    return 1;
}

/* one more source sample into the history, looping as the file says or from the top at its end */
static void step_in(psu_music *m) {
    float v[2] = { 0.0f, 0.0f };
    if (m->once && m->pos >= m->total) goto put;   /* silence after its end */
    if (m->loop_on ? m->pos >= m->loop_e : m->pos >= m->total) seek_to(m, m->loop_on ? m->loop_s : 0);
    int ok = m->buf_pos < m->buf_n || fill(m);
    if (!ok) { seek_to(m, m->loop_on ? m->loop_s : 0); ok = fill(m); }
    if (ok) { v[0] = m->buf[m->buf_pos][0]; v[1] = m->buf[m->buf_pos][1]; m->buf_pos++; m->pos++; }
put:
    for (int c = 0; c < 2; c++) m->hist[m->head][c] = m->hist[m->head + TAPS][c] = v[c];
    m->head = (m->head + 1) % TAPS;
}

static void prime(psu_music *m, uint32_t sample) {
    seek_to(m, sample);
    memset(m->hist, 0, sizeof m->hist);
    m->head = 0; m->frac = 0.0;
    for (int i = 0; i < TAPS / 2 + 1; i++) step_in(m);
}

static double bessel0(double x) {
    double s = 1.0, t = 1.0;
    for (int k = 1; k < 30; k++) { t *= (x / 2.0 / k) * (x / 2.0 / k); s += t; }
    return s;
}

/* windowed sinc, cut a little under the lower of the two rates */
static int make_fir(psu_music *m) {
    const double pi = 3.14159265358979323846, cut = m->sr > 44100 ? 0.95 * 44100.0 / m->sr : 1.0;
    m->fir = malloc(sizeof(float[TAPS]) * (PHASES + 1));
    if (!m->fir) return 0;
    for (int p = 0; p <= PHASES; p++) {
        double w[TAPS], sum = 0.0;
        for (int i = 0; i < TAPS; i++) {
            const double t = i - (TAPS / 2 - 1) - (double)p / PHASES, u = t / (TAPS / 2);
            w[i] = (fabs(t) < 1e-9 ? cut : sin(pi * cut * t) / (pi * t)) * (fabs(u) < 1.0 ? bessel0(8.0 * sqrt(1.0 - u * u)) : 0.0);
            sum += w[i];
        }
        for (int i = 0; i < TAPS; i++) m->fir[p][i] = (float)(w[i] / sum);
    }
    return 1;
}

static psu_music *open_stream(FILE *f, const char *name) {
    uint8_t h[0x40];
    psu_music *m = NULL;
    if (!f) return NULL;
    if (fread(h, 1, sizeof h, f) != sizeof h || h[0] != 0x80 || h[1] != 0 || h[4] != 3 || h[5] != 18 || h[6] != 4 || (h[7] != 1 && h[7] != 2)) goto no;
    m = (psu_music *)calloc(1, sizeof *m);
    if (!m) goto no;
    m->f = f;
    m->data_off = (uint32_t)((h[2] << 8) | h[3]) + 4;
    m->ch = h[7]; m->sr = (int)be32(h + 8); m->total = be32(h + 12);
    m->scrambled = (h[19] & 8) != 0;
    if (m->sr < 8000 || m->sr > 96000 || m->total < 32 || m->total > 200000000u || (h[19] & ~8)) goto no;
    const uint32_t base = h[18] == 3 ? 0x18 : 0x24;
    if (m->data_off >= base + 20 && be32(h + base) != 0) {
        m->loop_s = be32(h + base + 4); m->loop_e = be32(h + base + 12);
        m->loop_on = m->loop_s < m->loop_e && m->loop_e - m->loop_s > 4410 && m->loop_e <= m->total;
    }
    const double a = sqrt(2.0) - cos(2.0 * 3.14159265358979323846 * ((h[16] << 8) | h[17]) / m->sr), b = sqrt(2.0) - 1.0;
    if (a < b) goto no;
    const double c = (a - sqrt((a + b) * (a - b))) / b;
    m->c1 = (int)floor(c * 8192.0); m->c2 = (int)floor(c * c * -4096.0);
    m->step = m->sr / 44100.0; m->gain = 1.0f;
    if (!make_fir(m)) goto no;
    prime(m, 0);
    return m;
no:
    fprintf(stderr, "audio: %s is not PSU music\n", name);
    fclose(f); free(m);
    return NULL;
}

psu_music *psu_music_open_file(const char *path) { return open_stream(fopen(path, "rb"), path); }
double psu_music_seconds(const psu_music *m) { return (double)m->total / m->sr; }
int psu_music_bad_blocks(const psu_music *m) { return m->bad; }

psu_music *psu_music_match(const uint8_t *frame, int size, int index) {
    if (!g_dir[0] || size <= 0 || index < 0 || index > 7) return NULL;
    const uint64_t h = hash_of(frame, size);
    for (size_t i = 0; i < sizeof TRACKS / sizeof TRACKS[0]; i++) {
        if (!TRACKS[i].hash[index] || TRACKS[i].hash[index] != h || !g_have[TRACKS[i].file]) continue;
        psu_music *m = open_stream(open_named(TRACKS[i].file), FILES[TRACKS[i].file]);
        if (!m) return NULL;
        m->gain = TRACKS[i].gain; m->hash = h;
        if (TRACKS[i].loop_e && TRACKS[i].loop_e <= m->total) { m->loop_s = TRACKS[i].loop_s; m->loop_e = TRACKS[i].loop_e; m->loop_on = 1; m->snap_ok = 0; }
        if (TRACKS[i].once) { m->once = 1; m->loop_on = 0; }
        m->start = (uint32_t)((index * 2048.0 / 44100.0 + TRACKS[i].from) * m->sr);
        prime(m, m->start);
        fprintf(stderr, "audio: track at 0x%08X plays from PSU's %s\n", TRACKS[i].disc, FILES[TRACKS[i].file]);
        return m;
    }
    return NULL;
}

psu_music *psu_music_match_song(const uint8_t *midi, int size) {
    if (!g_dir[0] || size <= 0) return NULL;
    const uint64_t h = hash_of(midi, size);
    for (size_t i = 0; i < sizeof SONGS / sizeof SONGS[0]; i++) {
        if (SONGS[i].hash != h) continue;
        psu_music *m = g_have[SONGS[i].file] ? open_stream(open_named(SONGS[i].file), FILES[SONGS[i].file]) : NULL;
        if (!m) return NULL;
        m->gain = SONGS[i].gain;
        fprintf(stderr, "audio: song at 0x%08X plays from PSU's %s\n", SONGS[i].disc, FILES[SONGS[i].file]);
        return m;
    }
    return NULL;
}

int psu_music_is_start(const psu_music *m, const uint8_t *frame, int size) { return hash_of(frame, size) == m->hash; }
void psu_music_restart(psu_music *m) { prime(m, m->start); }

void psu_music_render(psu_music *m, float *l, float *r, int n) {
    const float g = m->gain / 32768.0f;
    for (int i = 0; i < n; i++) {
        while (m->frac >= 1.0) { step_in(m); m->frac -= 1.0; }
        const double at = m->frac * PHASES;
        const int p = (int)at;
        const float t = (float)(at - p), *a = m->fir[p], *b = m->fir[p + 1];
        const float (*h)[2] = (const float (*)[2])(m->hist + m->head);
        float x = 0.0f, y = 0.0f;
        for (int k = 0; k < TAPS; k++) { const float w = a[k] + (b[k] - a[k]) * t; x += h[k][0] * w; y += h[k][1] * w; }
        l[i] = x * g; r[i] = y * g;
        m->frac += m->step;
    }
}

void psu_music_close(psu_music *m) { if (m) { fclose(m->f); free(m->fir); free(m); } }
