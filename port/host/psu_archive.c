/* Reads PSU's effects file: see psu_archive.h. The archives are the kind the game's own disc has: a header whose
   file entries, like the data, went through Blowfish with the number in the header as key, and PRS packing on
   some. Every size comes from the file, so every one is checked. */
#include "psu_archive.h"

#include <stdlib.h>
#include <string.h>

struct psu_archive { FILE *f; int64_t size; uint32_t n; uint8_t *index, *names; };

typedef struct { uint32_t p[18], s[4][256]; } fish;

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

/* Blowfish starts from the binary digits of pi after the point, 1042 words of them: worked out here with Machin's
   formula, pi = 16 atan(1/5) - 4 atan(1/239), in fixed point (word 0 is the whole part) */
enum { PI_WORDS = 18 + 1024, W = PI_WORDS + 3 };

static int big_div(uint32_t *a, uint32_t d) {
    uint64_t r = 0;
    int any = 0;
    for (int i = 0; i < W; i++) { r = r << 32 | a[i]; a[i] = (uint32_t)(r / d); r %= d; any |= a[i] != 0; }
    return any;
}
static void big_add(uint32_t *a, const uint32_t *b, int minus) {
    uint64_t c = minus ? 1 : 0;
    for (int i = W - 1; i >= 0; i--) { c += (uint64_t)a[i] + (minus ? ~b[i] : b[i]); a[i] = (uint32_t)c; c >>= 32; }
}
static void add_atan(uint32_t *sum, uint32_t times, uint32_t x, int minus) {
    uint32_t t[W] = { times }, q[W];
    big_div(t, x);
    for (uint32_t k = 1;; k += 2) {
        memcpy(q, t, sizeof q);
        big_div(q, k);
        big_add(sum, q, minus);
        minus = !minus;
        if (!big_div(t, x * x)) break;
    }
}
static const uint32_t *pi_digits(void) {
    static uint32_t pi[W];
    static int ready;
    if (!ready) {
        add_atan(pi, 16, 5, 0);
        add_atan(pi, 4, 239, 1);
        ready = 1;
    }
    return pi + 1;
}

static uint32_t mix(const fish *b, uint32_t x) {   /* the byte order is the other way round than usual */
    return ((b->s[0][x & 255] + b->s[1][x >> 8 & 255]) ^ b->s[2][x >> 16 & 255]) + b->s[3][x >> 24];
}
static void lock(const fish *b, uint32_t *l, uint32_t *r) {
    uint32_t x = *l, y = *r;
    for (int i = 0; i < 16; i += 2) { x ^= b->p[i]; y ^= mix(b, x); y ^= b->p[i + 1]; x ^= mix(b, y); }
    *l = y ^ b->p[17]; *r = x ^ b->p[16];
}
static void set_key(fish *b, uint32_t key) {
    uint32_t l = 0, r = 0;
    memcpy(b, pi_digits(), sizeof *b);
    for (int i = 0; i < 18; i++) b->p[i] ^= key;
    for (int i = 0; i < 18; i += 2) { lock(b, &l, &r); b->p[i] = l; b->p[i + 1] = r; }
    for (int k = 0; k < 4; k++)
        for (int i = 0; i < 256; i += 2) { lock(b, &l, &r); b->s[k][i] = l; b->s[k][i + 1] = r; }
}
static void open_blocks(const fish *b, uint8_t *d, size_t n) {
    for (size_t at = 0; at + 8 <= n; at += 8) {
        uint32_t x = rd32(d + at), y = rd32(d + at + 4);
        for (int i = 17; i > 1; i -= 2) { x ^= b->p[i]; y ^= mix(b, x); y ^= b->p[i - 1]; x ^= mix(b, y); }
        wr32(d + at, y ^ b->p[0]);
        wr32(d + at + 4, x ^ b->p[1]);
    }
}

/* PRS: 1 when exactly outn bytes came out */
typedef struct { const uint8_t *p, *end; int left; uint32_t bits; int bad; } bitsrc;
static uint32_t byte(bitsrc *s) { if (s->p >= s->end) { s->bad = 1; return 0; } return *s->p++; }
static uint32_t bit(bitsrc *s) {
    if (!s->left) { s->bits = byte(s); s->left = 8; }
    const uint32_t b = s->bits & 1;
    s->bits >>= 1; s->left--;
    return b;
}
static int unpack(const uint8_t *in, size_t n, uint8_t *out, size_t outn) {
    bitsrc s = { in, in + n, 0, 0, 0 };
    size_t o = 0;
    while (o < outn && !s.bad) {
        if (bit(&s)) { out[o++] = (uint8_t)byte(&s); continue; }
        size_t back, len;
        if (bit(&s)) {
            uint32_t a = byte(&s);
            a |= byte(&s) << 8;
            if (!a) break;
            back = 8192 - (a >> 3);
            len = a & 7 ? (a & 7) + 2 : byte(&s) + 1;
        } else {
            len = bit(&s) << 1;
            len |= bit(&s);
            len += 2;
            back = 256 - byte(&s);
        }
        if (s.bad || back > o) return 0;
        for (; len && o < outn; len--, o++) out[o] = out[o - back];
    }
    return !s.bad && o == outn;
}

static int64_t file_size(FILE *f) {
#ifdef _WIN32
    if (_fseeki64(f, 0, SEEK_END)) return -1;
    return _ftelli64(f);
#else
    if (fseeko(f, 0, SEEK_END)) return -1;
    return (int64_t)ftello(f);
#endif
}
static int get(psu_archive *a, int64_t at, void *to, size_t n) {
    if (at < 0 || (int64_t)n > a->size || at > a->size - (int64_t)n) return 0;
#ifdef _WIN32
    if (_fseeki64(a->f, at, SEEK_SET)) return 0;
#else
    if (fseeko(a->f, (off_t)at, SEEK_SET)) return 0;
#endif
    return fread(to, 1, n, a->f) == n;
}

psu_archive *psu_archive_open(const char *path) {
    uint8_t h[8];
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    psu_archive *a = (psu_archive *)calloc(1, sizeof *a);
    if (!a) { fclose(f); return NULL; }
    a->f = f;
    a->size = file_size(f);
    if (!get(a, 0, h, 8) || memcmp(h, "AFS", 4)) goto no;
    a->n = rd32(h + 4);
    if (!a->n || a->n > 65536) goto no;
    a->index = (uint8_t *)malloc((size_t)(a->n + 1) * 8);
    a->names = (uint8_t *)malloc((size_t)a->n * 48);
    if (!a->index || !a->names || !get(a, 8, a->index, (size_t)(a->n + 1) * 8)
        || !get(a, rd32(a->index + a->n * 8), a->names, (size_t)a->n * 48)) goto no;
    return a;
no:
    psu_archive_close(a);
    return NULL;
}

void psu_archive_close(psu_archive *a) {
    if (!a) return;
    fclose(a->f);
    free(a->index); free(a->names); free(a);
}

uint8_t *psu_archive_read(psu_archive *a, const char *name, uint32_t *size) {
    const size_t nl = strlen(name);
    uint32_t i = 0;
    if (nl > 31) return NULL;
    while (i < a->n && memcmp(a->names + i * 48, name, nl + 1)) i++;
    if (i == a->n) return NULL;
    const int64_t at = rd32(a->index + i * 8);
    const uint32_t all = rd32(a->index + i * 8 + 4);
    uint8_t h[0x70], *d = NULL, *out = NULL;
    if (all < 0x90 || !get(a, at, h, sizeof h) || memcmp(h, "NMLL", 4) || h[4] != 2 || h[5]) return NULL;
    const uint32_t head = rd32(h + 8), real = rd32(h + 16), packed = rd32(h + 20), key = rd32(h + 28);
    const uint32_t n = packed ? packed : real;
    if (head > all || !real || real > 64u << 20 || n > all) return NULL;
    const uint32_t body = (head + 0x7FF) & ~0x7FFu;
    if (body > all - n) return NULL;
    fish *b = (fish *)malloc(sizeof *b);
    d = (uint8_t *)malloc(n);
    if (!b || !d || !get(a, at + body, d, n)) goto no;
    if (key) { set_key(b, key); open_blocks(b, h + 0x40, 48); open_blocks(b, d, n); }
    if (packed) {
        if (!(out = (uint8_t *)malloc(real)) || !unpack(d, n, out, real)) goto no;
        free(d); d = out; out = NULL;
    }
    const uint32_t from = rd32(h + 0x60), len = rd32(h + 0x64);
    if (from > real || len > real - from) goto no;
    if (from) memmove(d, d + from, len);
    free(b);
    *size = len;
    return d;
no:
    free(b); free(d); free(out);
    return NULL;
}
