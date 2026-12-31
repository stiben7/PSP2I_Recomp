/* Skin color, Hair color, Hair tips and Eye color (Mods tab).
 *
 * The game does not store a colour for skin or hair: it stores two sliders, and mixes each character's palettes from
 * a few base ones when it builds the character. Right after each mix this file moves that run of the palette to the
 * chosen colour: every shade keeps how light or dark it is next to the main tone, so shadows, highlights, lips and
 * strands stay. The HD pictures are painted with the same palette, so they follow.
 *
 * Where a colour lives in the character (its "look", 0x60 bytes at record + 8): the look ends in two entries the game
 * leaves empty (FFFF, 0). They are compared and range-checked, never drawn. An entry may be at most 0x1FFFF, or the
 * game puts both back to empty, so each holds two bytes of colour and its 0x10000 as "set"; the third byte goes into
 * the low byte of the character's own skin or hair slider, which the game's mixing drops (it uses the high byte).
 * The eyes have no entry left: their colour is in the low bytes of three more colour sliders, and three others hold a
 * sum over it, which says that a colour is there (one chance in 16 million for a slider position to look like it).
 * With hair tips those six and the last slider's low byte (0x48) are written another way: the eyes' colour, the tips'
 * in 15 bits, where the fade starts, and a sum of 13 bits. Characters without tips stay as they were. */
#include "tint_mod.h"
#include "name_mod.h"
#include <psprecomp/mem.h>
#include <psprecomp/cpu.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define RAM_LO 0x08800000u
#define RAM_N  0x01800000u
#define LOOK_N 0x60u
#define TAIL   0x58u
static const uint8_t AT_TAIL[2] = { 0x58, 0x5C }, AT_LOW[2] = { 0x38, 0x44 }, AT_EYE[7] = { 0x28, 0x2C, 0x30, 0x34, 0x3C, 0x40, 0x48 };   /* the last: with hair tips only */
static const char *const NAME[TINT_N] = { "skin", "hair", "eye", "hair tip" };

static uint8_t *ram(uint32_t a, uint32_t n) {
    return a >= RAM_LO && n <= RAM_N && a - RAM_LO <= RAM_N - n ? (uint8_t *)psp_mem_ptr(a, n) : NULL;
}

/* ---- the colours in a look ---- */

int look_tail_ok(const uint8_t *t) {
    return t[2] <= 1 && t[3] == 0 && t[6] <= 1 && t[7] <= 16 && (t[2] || (t[0] == 0xFF && t[1] == 0xFF)) && (t[6] || (t[4] == 0xFF && t[5] == 0xFF));
}
int look_tail_ok_at(uint32_t look) { const uint8_t *l = ram(look, LOOK_N); return l && look_tail_ok(l + TAIL); }
static int is_low(uint32_t i) { return i >= 0x28 && i <= 0x48 && !(i & 3); }     /* a byte that may hold a piece of ours */
int look_same(const uint8_t *a, const uint8_t *b) {
    for (uint32_t i = 0; i < TAIL; i++) if (a[i] != b[i] && !is_low(i)) return 0;
    return 1;
}
static uint32_t eye_sum(uint32_t rgb) { uint32_t h = (rgb ^ 0x45594Eu) * 2654435761u; h ^= h >> 15; h *= 2246822519u; return (h ^ h >> 13) & 0xFFFFFFu; }
/* tips: 8 bits a channel to 5 and back, so what is tried on is what is kept */
static int tip_round(int v) { int o = v & 0x7000000; for (int i = 0; i < 24; i += 8) { const int c = ((v >> i & 255) * 31 + 127) / 255; o |= (c << 3 | c >> 2) << i; } return o; }
/* the seven bytes with tips in them, from the top: eyes 24, tips 15, start 3, eyes there 1, sum 13 */
static uint32_t tip_sum(uint64_t v) { v = (v ^ 0x5449505346414445ull) * 0x9E3779B97F4A7C15ull; v ^= v >> 29; v *= 0xBF58476D1CE4E5B9ull; return (uint32_t)(v >> 51); }
static int look_tips(const uint8_t *l, int *eye) {
    uint64_t v = 0;
    for (int i = 0; i < 7; i++) v = v << 8 | l[AT_EYE[i]];
    if ((v & 0x1FFF) != tip_sum(v >> 13)) return TINT_NONE;
    const int t = (int)(v >> 17 & 0x7FFF), r = t >> 10, g = t >> 5 & 31, b = t & 31;
    *eye = v >> 13 & 1 ? (int)(v >> 32) : TINT_NONE;
    return (int)(v >> 14 & 7) << 24 | (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
}
static int look_rgb(const uint8_t *l, int k) {
    if (k == TINT_EYE || k == TINT_TIPS) {
        const uint32_t rgb = (uint32_t)l[AT_EYE[0]] << 16 | (uint32_t)l[AT_EYE[1]] << 8 | l[AT_EYE[2]], sum = (uint32_t)l[AT_EYE[3]] << 16 | (uint32_t)l[AT_EYE[4]] << 8 | l[AT_EYE[5]];
        if (sum == eye_sum(rgb)) return k == TINT_EYE ? (int)rgb : TINT_NONE;
        int eye = TINT_NONE;
        const int tips = look_tips(l, &eye);
        return k == TINT_EYE ? eye : tips;
    }
    const uint8_t *t = l + AT_TAIL[k];
    return look_tail_ok(l + TAIL) && t[2] ? t[0] << 16 | t[1] << 8 | l[AT_LOW[k]] : TINT_NONE;
}
static void look_put(uint8_t *l, int k, int rgb) {
    if (k == TINT_EYE || k == TINT_TIPS) {
        const int tips = k == TINT_TIPS ? rgb : look_rgb(l, TINT_TIPS);
        if (k == TINT_TIPS) rgb = look_rgb(l, TINT_EYE);
        if (tips >= 0) {
            uint64_t v = (uint64_t)(rgb < 0 ? 0 : rgb) << 19 | (uint64_t)(tips >> 19 & 31) << 14 | (uint64_t)(tips >> 11 & 31) << 9 | (uint64_t)(tips >> 3 & 31) << 4 | (uint64_t)TINT_START(tips) << 1 | (rgb >= 0);
            v = v << 13 | tip_sum(v);
            for (int i = 0; i < 7; i++) l[AT_EYE[i]] = (uint8_t)(v >> (48 - 8 * i));
            return;
        }
        const uint32_t c = rgb < 0 ? 0x808080u : (uint32_t)rgb, s = rgb < 0 ? 0x808080u : eye_sum(c);   /* 80: the middle, nothing of ours */
        for (int i = 0; i < 3; i++) { l[AT_EYE[i]] = (uint8_t)(c >> (16 - 8 * i)); l[AT_EYE[3 + i]] = (uint8_t)(s >> (16 - 8 * i)); }
        return;
    }
    uint8_t *t = l + AT_TAIL[k];
    if (rgb < 0) { t[0] = t[1] = 0xFF; t[2] = 0; return; }
    t[0] = (uint8_t)(rgb >> 16); t[1] = (uint8_t)(rgb >> 8); t[2] = 1; l[AT_LOW[k]] = (uint8_t)rgb;
}

/* ---- the character being played ---- */

static uint32_t rec_look(void) {      /* its look in the record: block pointer at 0x08ED5010, record at +0x4A0 */
    const uint32_t blk = psp_read32(0x08ED5010u);
    if (blk < RAM_LO || blk >= 0x09FF0000u) return 0;
    const uint32_t rec = blk + 0x4A0u;
    if (psp_read8(rec) > 4u || ((psp_read32(rec + 0x14u) >> 24) & 15u) != 3u || ((psp_read32(rec + 0x18u) >> 24) & 15u) != 4u || ((psp_read32(rec + 0x1Cu) >> 24) & 15u) != 5u) return 0;
    return rec + 8u;
}
static int in_salon(void) {           /* the game's own answer (function 08A0F914) */
    const uint32_t o = psp_read32(0x08ED5290u);
    return o >= RAM_LO && o < 0x09FF0000u && psp_read8(o + 68u) != 0;
}
static int g_pick[TINT_N] = { TINT_NONE, TINT_NONE, TINT_NONE, TINT_NONE };
static int g_want[TINT_N] = { TINT_NONE, TINT_NONE, TINT_NONE, TINT_NONE };   /* what this character should carry */
static struct { int ok; uint16_t name[NAME_MAX_LEN + 1]; uint8_t look[TAIL]; } g_live;   /* the look starts with the six parts */

int tint_can_pick(void) { const uint32_t l = rec_look(); return l && in_salon() && look_tail_ok_at(l); }
int tint_pick(int k) { return g_pick[k]; }
int tint_saved(int k) { const uint32_t a = rec_look(); const uint8_t *l = a ? ram(a, LOOK_N) : NULL; return l ? look_rgb(l, k) : TINT_NONE; }

/* Every copy of the look the game keeps (the one on screen, the ones it saves from) gets the same bytes, or an old
   copy written back later would lose them. */
static int copies_put(uint32_t look, int k, int rgb, const char *why) {
    uint8_t *m = ram(RAM_LO, RAM_N);
    if (!m) return 0;
    uint8_t key[TAIL];
    memcpy(key, m + (look - RAM_LO), sizeof key);
    int n = 0;
    for (uint32_t o = 0; o + LOOK_N <= RAM_N; o += 4) {
        if (memcmp(m + o, key, 8)) continue;
        if (!look_same(m + o, key) || !look_tail_ok(m + o + TAIL)) continue;
        look_put(m + o, k, rgb);
        n++;
    }
    fprintf(stderr, "tint: %s: %s color %06X in %d copies of this character's look\n", why, NAME[k], rgb < 0 ? 0xFFFFFFFFu : (unsigned)rgb, n);
    return n;
}

/* ---- the palettes ---- */

typedef struct {
    uint32_t obj;            /* the character being built; may be gone later, so what matters is kept here */
    uint32_t sheet, data;    /* its palette while it is built; 0 once that memory is somebody else's */
    uint32_t tex;            /* the palette inside the finished picture */
    uint8_t look[TAIL];
    int rgb[TINT_N];
    uint8_t kind[256];       /* 0 not ours, else 1 + TINT_, and MIXED where metal and the like may sit between the skin's shades */
    uint32_t orig[256], last[256];
    unsigned age;
    uint8_t salon;           /* built while the salon was open */
    uint8_t hair;            /* the long hair's, not only brows */
} pal;
#define MIXED 0x80
#define KIND(x) (((x) & 0x7F) - 1)
#define MAX_PAL 96
static pal g_pal[MAX_PAL];
static unsigned g_age;
/* each character's own main tones, from its body palette and its long hair ramp */
typedef struct { uint32_t obj; int have[TINT_N]; float ref[TINT_N][3], most[TINT_N]; unsigned age; uint8_t look[24]; } tones;
#define MAX_TONES 48
static tones g_tone[MAX_TONES];

static float lum(const float c[3]) { return 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2]; }
static void rgbf(uint32_t p, float c[3]) { c[0] = (float)(p & 255); c[1] = (float)(p >> 8 & 255); c[2] = (float)(p >> 16 & 255); }

/* the middle shade by lightness, transparent ends left out; an iris is known by its lighter part, not by the dark ring */
static void tone_of(const uint32_t *p, int n, int kind, float ref[3], float *most) {
    int id[256], m = 0;
    float l[256];
    for (int i = 0; i < n; i++) {
        float c[3]; rgbf(p[i], c);
        if ((p[i] >> 24) < 128) continue;
        int j = m++;
        const float v = lum(c);
        for (; j > 0 && l[j - 1] > v; j--) { l[j] = l[j - 1]; id[j] = id[j - 1]; }
        l[j] = v; id[j] = i;
    }
    if (!m) { id[0] = n / 2; float c[3]; rgbf(p[n / 2], c); l[0] = lum(c); m = 1; }
    const int up = kind == TINT_EYE ? 2 : 0, a = m * (3 + up) / 8, b = m * (5 + up) / 8 > a ? m * (5 + up) / 8 : a + 1;
    ref[0] = ref[1] = ref[2] = 0;
    for (int i = a; i < b; i++) { float c[3]; rgbf(p[id[i]], c); for (int j = 0; j < 3; j++) ref[j] += c[j] / (float)(b - a); }
    const float L = lum(ref) > 4 ? lum(ref) : 4;
    *most = l[m - 1] / L;
}

uint32_t tint_color(uint32_t p, const float ref[3], float most, int rgb, int k) {
    float c[3], t[3] = { (float)(rgb >> 16 & 255), (float)(rgb >> 8 & 255), (float)(rgb & 255) }, o[3];
    rgbf(p, c);
    const float L0 = lum(ref) > 4 ? lum(ref) : 4, L = lum(c);
    float r = L / L0;
    /* a dark ramp runs up to several times its main tone (black hair's shine): on a light colour that would all be
       white, so the span is squeezed */
    const float cap = k == TINT_HAIR ? 1.6f : 1.35f;
    if (most > cap && r > 0) r = powf(r, logf(cap) / logf(most));
    /* a light colour has little room above it: its highlights are gentler instead of burning out */
    const float hiT = fmaxf(t[0], fmaxf(t[1], t[2])), room = 252.0f / (hiT > 1 ? hiT : 1) - 1, need = (most > cap ? cap : most) - 1;
    if (r > 1 && need > room) r = 1 + (r - 1) * fmaxf(room / need, k == TINT_HAIR ? 0.45f : 0.25f);
    for (int i = 0; i < 3; i++) o[i] = t[i] * r;
    /* where a shade leans to another hue than the main tone (redder shadows, lips) it still does, by as much as suits the new colour */
    const float Lt = lum(t), hi = hiT, lo = fminf(t[0], fminf(t[1], t[2]));
    float w = k == TINT_SKIN ? 1.0f : 0.0f;
    if (w > 0 && !(t[0] >= t[1] && t[1] >= t[2] * 0.85f && hi - lo < 0.75f * hi)) w = 0.35f;   /* not a natural skin tone */
    w *= Lt < L0 ? Lt / L0 : 1.0f;
    for (int i = 0; i < 3; i++) o[i] += w * (c[i] - ref[i] * L / L0);
    /* too bright for a channel: towards white by as much, instead of a change of hue */
    const float top = fmaxf(o[0], fmaxf(o[1], o[2]));
    if (top > 255) { const float over = top - 255; for (int i = 0; i < 3; i++) o[i] = fminf(255, o[i] + 0.6f * over * (o[i] < 255 ? 1 - o[i] / top : 0)); }
    uint32_t q = p & 0xFF000000u;
    for (int i = 0; i < 3; i++) q |= (uint32_t)(o[i] < 0 ? 0 : o[i] > 255 ? 255 : (int)(o[i] + 0.5f)) << (8 * i);
    return q;
}

/* 1 for a shade of skin, 0 for what is something else (an ear ornament's metal). Measured: skin strays up to 0.16 from
   the main tone at its own lightness, metal from 0.28. */
static float skin_like(uint32_t p, const float ref[3]) {
    float c[3], d = 0;
    rgbf(p, c);
    const float L0 = lum(ref) > 4 ? lum(ref) : 4, L = lum(c);
    for (int i = 0; i < 3; i++) d = fmaxf(d, fabsf(c[i] - ref[i] * L / L0));
    d /= L > 8 ? L : 8;
    return d < 0.17f ? 1 : d > 0.27f ? 0 : (0.27f - d) / 0.10f;
}
static uint32_t between(uint32_t a, uint32_t b, float w) {
    uint32_t q = a & 0xFF000000u;
    for (int i = 0; i < 24; i += 8) q |= (uint32_t)((float)(a >> i & 255) * (1 - w) + (float)(b >> i & 255) * w + 0.5f) << i;
    return q;
}

static tones *tone_at(uint32_t obj, int make) {
    tones *old = &g_tone[0];
    for (int i = 0; i < MAX_TONES; i++) {
        if (g_tone[i].obj == obj) { g_tone[i].age = ++g_age; return &g_tone[i]; }
        if (g_tone[i].age < old->age) old = &g_tone[i];
    }
    if (!make) return NULL;
    memset(old, 0, sizeof *old);
    old->obj = obj; old->age = ++g_age;
    return old;
}

static int parts_same(const uint8_t *a, const uint8_t *b) { int n = 0; for (int i = 0; i < 6; i++) n += !memcmp(a + 4 * i, b + 4 * i, 4); return n; }

/* Is this palette the player's? The same look or, while the salon tries things on, most of the same parts. */
static int is_player(const pal *e) {
    if (!g_live.ok) return 0;
    if (in_salon() && e->salon && parts_same(e->look, g_live.look) >= 3) return 1;   /* others in the same clothes were built before the salon opened */
    return look_same(e->look, g_live.look);
}
static int color_of(const pal *e, int k) {
    if (is_player(e)) {
        if (g_pick[k] == TINT_ORIGINAL) return TINT_NONE;
        if (g_pick[k] >= 0) return g_pick[k];
        return g_want[k];
    }
    return e->rgb[k];
}

/* Every palette is written only while it still holds what was put there last; else that memory has a new owner. */
static int still(uint32_t a, const pal *e) {
    const uint32_t *p = (const uint32_t *)ram(a, 1024);
    if (!p) return 0;
    for (int i = 0; i < 256; i++) if (e->kind[i] && p[i] != e->last[i]) return 0;
    return 1;
}
static void apply(pal *e) {
    uint32_t now[256];
    int diff = 0;
    const tones *t = tone_at(e->obj, 0);
    for (int k = 0; k < TINT_N; k++) {
        const int rgb = color_of(e, k);
        float ref[3] = { 0, 0, 0 }, most = 1;
        int n = 0;
        uint32_t own[256];
        for (int i = 0; i < 256; i++) if (e->kind[i] && KIND(e->kind[i]) == k) own[n++] = e->orig[i];
        if (!n) continue;
        if (t && t->have[k]) { memcpy(ref, t->ref[k], sizeof ref); most = t->most[k]; } else tone_of(own, n, k, ref, &most);
        for (int i = 0; i < 256; i++) if (e->kind[i] && KIND(e->kind[i]) == k) {
            now[i] = rgb < 0 ? e->orig[i] : tint_color(e->orig[i], ref, most, rgb, k);
            if (e->kind[i] & MIXED) now[i] = between(e->orig[i], now[i], skin_like(e->orig[i], ref));
            diff |= now[i] != e->last[i];
        }
    }
    if (!diff) return;
    uint32_t *d = e->data && still(e->data, e) ? (uint32_t *)ram(e->data, 1024) : NULL, *x = e->tex && still(e->tex, e) ? (uint32_t *)ram(e->tex, 1024) : NULL;
    if (!d) e->sheet = e->data = 0;
    if (!x) e->tex = 0;
    for (int i = 0; i < 256; i++) if (e->kind[i]) { e->last[i] = now[i]; if (d) d[i] = now[i]; if (x) x[i] = now[i]; }
}
static pal *pal_new(void) {
    pal *old = &g_pal[0];
    for (int i = 0; i < MAX_PAL; i++) if (g_pal[i].age < old->age) old = &g_pal[i];
    memset(old, 0, sizeof *old);
    old->age = ++g_age;
    return old;
}

/* Called with the sheet's number in the character's list (0 body, 2 face, 3 hair), where the run starts and its length. */
void tint_blend(uint32_t obj, uint32_t num, uint32_t off, uint32_t n, int k) {
    const uint8_t *o = ram(obj, 280 + LOOK_N);
    if (!o || k < 0 || k >= TINT_N || !n || off + n > 256) return;
    const uint32_t list = psp_read32(obj);
    if (!ram(list, 8) || num >= psp_read32(list + 4)) return;
    const uint32_t rows = psp_read32(list), sheet = ram(rows + 24 * num, 24) ? psp_read32(rows + 24 * num + 16) : 0;
    if (!ram(sheet, 16) || psp_read32(sheet + 4) != 4 || psp_read32(sheet + 8) < off + n) return;
    const uint32_t data = psp_read32(sheet + 12);
    const uint32_t *p = (const uint32_t *)ram(data, 1024);
    if (!p || psp_read32(sheet + 8) != 256) return;

    if (k == TINT_EYE && off == 192 && n == 16) {   /* the first shades are the white of the eye, from dark to light: 7 of them in one half of the game's palettes, 8 in the other */
        float a[3], b[3];
        rgbf(p[198], a); rgbf(p[199], b);
        off = lum(b) < lum(a) ? 199 : 200; n = 208 - off;
    }
    pal *e = NULL;
    for (int i = 0; i < MAX_PAL; i++) {
        if (g_pal[i].sheet != sheet || !sheet) continue;
        if (g_pal[i].obj == obj && g_pal[i].data == data) e = &g_pal[i]; else g_pal[i].sheet = g_pal[i].data = 0;   /* freed and taken again */
    }
    if (!e) { e = pal_new(); e->obj = obj; e->sheet = sheet; e->data = data; }
    e->age = ++g_age;
    const uint8_t *look = o + 280;
    memcpy(e->look, look, TAIL);
    for (int j = 0; j < TINT_N; j++) e->rgb[j] = look_rgb(look, j);
    e->salon = (uint8_t)in_salon();
    /* what is not as we left it was loaded anew: not ours until its own mix comes through here */
    for (uint32_t i = 0; i < 256; i++) if (e->kind[i] && (i < off || i >= off + n) && p[i] != e->last[i]) e->kind[i] = 0;
    {   /* another character at the same address: its own main tones */
        tones *t = tone_at(obj, 1);
        if (parts_same(t->look, look) < 3) memset(t->have, 0, sizeof t->have);
        memcpy(t->look, look, sizeof t->look);
    }
    for (uint32_t i = off; i < off + n; i++) { e->kind[i] = (uint8_t)((k + 1) | (k == TINT_SKIN && num && off ? MIXED : 0)); e->orig[i] = e->last[i] = p[i]; }

    const int main_run = k == TINT_SKIN ? num == 0 : k == TINT_EYE || n >= 100;
    if (main_run && k == TINT_HAIR) e->hair = 1;
    if (main_run) {
        tones *t = tone_at(obj, 1);
        tone_of(e->orig + off, (int)n, k, t->ref[k], &t->most[k]);
        t->have[k] = 1;
        for (int i = 0; i < MAX_PAL; i++) if (g_pal[i].obj == obj && &g_pal[i] != e) apply(&g_pal[i]);   /* the face or brows came first */
    }
    apply(e);
}
/* just before the game copies the sheet's palette there */
void tint_copy(uint32_t sheet, uint32_t tex) {
    if (!sheet || !tex) return;
    for (int i = 0; i < MAX_PAL; i++) if (g_pal[i].tex == tex && g_pal[i].sheet != sheet) g_pal[i].tex = 0;
    for (int i = 0; i < MAX_PAL; i++) if (g_pal[i].sheet == sheet) {
        pal *e = &g_pal[i];
        e->age = ++g_age;
        if (e->tex && e->tex != tex) {      /* the same sheet into a second picture: both follow */
            pal *b = pal_new();
            const unsigned a = b->age;
            *b = *e; b->age = a; b->sheet = b->data = 0;
        }
        e->tex = tex;
        return;
    }
}
static void apply_all(void) { for (int i = 0; i < MAX_PAL; i++) if (g_pal[i].age) apply(&g_pal[i]); }
static void apply_player(void) { for (int i = 0; i < MAX_PAL; i++) if (g_pal[i].age && is_player(&g_pal[i])) apply(&g_pal[i]); }

/* ---- pick, save, keep ---- */

int tint_shown(int k) {
    if (g_pick[k] >= 0) return g_pick[k];
    if (g_pick[k] == TINT_NONE && g_want[k] >= 0) return g_want[k];
    const pal *b = NULL;
    for (int i = 0; i < MAX_PAL; i++) if (g_pal[i].age && is_player(&g_pal[i]) && (!b || g_pal[i].age > b->age)) { const tones *t = tone_at(g_pal[i].obj, 0); if (t && t->have[k]) b = &g_pal[i]; }
    if (k == TINT_TIPS) return 3 << 24 | 0x9C29E6;   /* none yet: something to start from */
    if (!b) return k == TINT_SKIN ? 0xDEAC96 : k == TINT_HAIR ? 0x604030 : 0x3A7AC0;
    const tones *t = tone_at(b->obj, 0);
    return (int)(t->ref[k][0] + 0.5f) << 16 | (int)(t->ref[k][1] + 0.5f) << 8 | (int)(t->ref[k][2] + 0.5f);
}
void tint_set_pick(int k, int rgb) {
    if (!tint_can_pick()) return;
    if (k == TINT_TIPS && rgb >= 0) rgb = tip_round(rgb);
    const int sv = tint_saved(k);
    if (rgb == sv || (rgb == TINT_ORIGINAL && sv < 0)) rgb = TINT_NONE;    /* that is how it already is */
    if (g_pick[k] == rgb) return;
    g_pick[k] = rgb;
    apply_player();
}
static int g_took_off[TINT_N];     /* Original was saved here: a copy that still has a colour does not bring it back */
int tint_save(int k) {
    const uint32_t a = rec_look();
    if (!a || g_pick[k] == TINT_NONE || !tint_can_pick()) return 0;
    const int rgb = g_pick[k] == TINT_ORIGINAL ? TINT_NONE : g_pick[k];
    if (!copies_put(a, k, rgb, "saved")) return 0;
    for (int i = 0; i < MAX_PAL; i++) if (g_pal[i].age && is_player(&g_pal[i])) g_pal[i].rgb[k] = rgb;
    g_want[k] = rgb; g_pick[k] = TINT_NONE; g_took_off[k] = rgb < 0;
    apply_player();
    return 1;
}
/* ---- hair tips: what the renderer needs, once a frame ---- */

volatile int tint_fades;
static tint_fade g_fade[2][TINT_FADES];   /* one is read while the other is written */
static volatile int g_fade_at;
int tint_fade_of(uint32_t tex, tint_fade *o) {
    const tint_fade *f = g_fade[g_fade_at];
    for (int i = 0, n = tint_fades; i < n; i++) if (f[i].tex == tex) { *o = f[i]; return 1; }
    return 0;
}
static void fades(void) {
    tint_fade *f = g_fade[!g_fade_at];
    int n = 0;
    for (int i = 0; i < MAX_PAL && n < TINT_FADES; i++) {
        const pal *e = &g_pal[i];
        if (!e->hair || !e->tex) continue;
        const int v = color_of(e, TINT_TIPS), hair = color_of(e, TINT_HAIR);
        if (v < 0 || !still(e->tex, e)) continue;
        const tones *t = tone_at(e->obj, 0);
        f[n].tex = e->tex + 1024;           /* the picture follows its palette */
        f[n].start = 0.05f + 0.1f * (float)TINT_START(v);
        for (int j = 0; j < 3; j++) {
            f[n].tip[j] = (float)(v >> (16 - 8 * j) & 255) / 255;
            f[n].root[j] = hair >= 0 ? (float)(hair >> (16 - 8 * j) & 255) / 255 : t && t->have[TINT_HAIR] ? t->ref[TINT_HAIR][j] / 255 : 0.4f;
        }
        n++;
    }
    if (!n && !tint_fades) return;
    g_fade_at = !g_fade_at;
    tint_fades = n;
}

static void frame(void) {
    const uint32_t a = rec_look();
    uint8_t *l = a ? ram(a, LOOK_N) : NULL;
    if (!l) { g_live.ok = 0; for (int k = 0; k < TINT_N; k++) g_pick[k] = TINT_NONE; return; }
    const int salon = in_salon();
    uint16_t name[NAME_MAX_LEN + 1] = { 0 };
    name_get(name);
    const int parts = !memcmp(l, g_live.look, 24);
    if (g_live.ok && !memcmp(l, g_live.look, TAIL) && look_rgb(l, 0) == g_want[0] && look_rgb(l, 1) == g_want[1] && look_rgb(l, 2) == g_want[2] && look_rgb(l, 3) == g_want[3]) memcpy(g_live.name, name, sizeof name);   /* only renamed */
    if (!g_live.ok || memcmp(name, g_live.name, sizeof name) || (!parts && !salon)) {   /* another character (or this one, loaded again) */
        g_live.ok = 1;
        memcpy(g_live.name, name, sizeof name);
        memcpy(g_live.look, l, TAIL);
        for (int k = 0; k < TINT_N; k++) { g_want[k] = look_rgb(l, k); g_pick[k] = TINT_NONE; g_took_off[k] = 0; }
        fprintf(stderr, "tint: this character carries skin %06X, hair %06X, eyes %06X, hair tips %06X (FFFFFFFF: the salon's own)%s\n", (unsigned)g_want[0], (unsigned)g_want[1], (unsigned)g_want[2], (unsigned)g_want[3], look_tail_ok(l + TAIL) ? "" : "; the end of its look is not as expected, left alone");
        apply_player();
        return;
    }
    memcpy(g_live.look, l, TAIL);
    int left = 0;
    for (int k = 0; k < TINT_N; k++) {
        if (!salon && g_pick[k] != TINT_NONE) { g_pick[k] = TINT_NONE; left = 1; }
        const int has = look_rgb(l, k);
        if (has == g_want[k] || !look_tail_ok(l + TAIL)) continue;
        if (g_want[k] >= 0 || g_took_off[k]) copies_put(a, k, g_want[k], "put back");   /* the game wrote this look again from a copy without it, or the salon's slider was moved */
        else if (k != TINT_TIPS || !salon) g_want[k] = has;   /* a slider being moved can pass for tips by chance */
    }
    if (left) { fprintf(stderr, "tint: left the salon without saving: the color tried on is dropped\n"); apply_all(); }
}
void tint_frame(void) { frame(); fades(); }
