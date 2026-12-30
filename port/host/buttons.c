#include "buttons.h"
#include <stdio.h>
#include <string.h>

typedef struct { const char *word, *cap; char letter; float rgb[3]; } look;
static const look LOOK[2][BTN_N] = {
    [BTYPE_PS] = {
        [BTN_CROSS] = { "Cross", "", 0, { 0.43f, 0.63f, 0.96f } }, [BTN_CIRCLE] = { "Circle", "", 0, { 0.93f, 0.31f, 0.31f } },
        [BTN_SQUARE] = { "Square", "", 0, { 0.90f, 0.51f, 0.75f } }, [BTN_TRIANGLE] = { "Triangle", "", 0, { 0.27f, 0.78f, 0.55f } },
        [BTN_L] = { "L", "L" }, [BTN_R] = { "R", "R" }, [BTN_L1] = { "L1", "L1" }, [BTN_R1] = { "R1", "R1" }, [BTN_L2] = { "L2", "L2" },
        [BTN_R2] = { "R2", "R2" }, [BTN_L3] = { "L3", "L3" }, [BTN_R3] = { "R3", "R3" }, [BTN_SELECT] = { "Select", "SELECT" }, [BTN_START] = { "Start", "START" } },
    [BTYPE_XBOX] = {
        [BTN_CROSS] = { "A", "", 'A', { 0.42f, 0.78f, 0.30f } }, [BTN_CIRCLE] = { "B", "", 'B', { 0.93f, 0.33f, 0.29f } },
        [BTN_SQUARE] = { "X", "", 'X', { 0.33f, 0.62f, 0.98f } }, [BTN_TRIANGLE] = { "Y", "", 'Y', { 0.97f, 0.78f, 0.22f } },
        [BTN_L] = { "LB", "LB" }, [BTN_R] = { "RB", "RB" }, [BTN_L1] = { "LB", "LB" }, [BTN_R1] = { "RB", "RB" }, [BTN_L2] = { "LT", "LT" },
        [BTN_R2] = { "RT", "RT" }, [BTN_L3] = { "LS", "LS" }, [BTN_R3] = { "RS", "RS" }, [BTN_SELECT] = { "View", "VIEW" }, [BTN_START] = { "Menu", "MENU" } },
};
static volatile int g_type, g_family, g_swap;   /* family: 0 PS, 1 Xbox, coloured or not */

void btn_set_type(int t) { g_type = t > 0 && t < BTYPE_N ? t : 0; g_family = g_type & 1; }
int btn_type(void) { return g_type; }
void btn_set_swap(int on) { g_swap = on != 0; }
int btn_active(void) { return g_type || g_swap; }
int btn_shown(int b) { return !g_swap ? b : b == BTN_CROSS ? BTN_CIRCLE : b == BTN_CIRCLE ? BTN_CROSS : b; }
const char *btn_type_name(int t) {
    static const char *const N[BTYPE_N] = { "PS", "Xbox", "PS colour", "Xbox colour" };
    return N[t > 0 && t < BTYPE_N ? t : 0];
}
const char *btn_cap(int b) { return LOOK[g_family][btn_shown(b)].cap; }
int btn_letter(int b) { return LOOK[g_family][btn_shown(b)].letter; }
void btn_colour(int b, float c[3]) { memcpy(c, LOOK[g_family][btn_shown(b)].rgb, sizeof(float) * 3); }

const char *btn_text(const char *s) {
    if (!s || !strchr(s, '{')) return s;
    static _Thread_local char ring[8][256];
    static _Thread_local int at;
    char *const out = ring[at++ & 7];
    size_t n = 0;
    while (*s && n < 255) {
        const char *put = NULL;
        const char *const e = *s == '{' ? strchr(s, '}') : NULL;
        for (int b = 0; e && b < BTN_N && !put; b++) {
            const look *p = &LOOK[BTYPE_PS][b];
            const size_t l = (size_t)(e - s) - 1;
            if (strlen(p->word) == l && !memcmp(s + 1, p->word, l)) put = LOOK[g_family][btn_shown(b)].word;
            else if (l && strlen(p->cap) == l && !memcmp(s + 1, p->cap, l)) put = LOOK[g_family][btn_shown(b)].cap;
        }
        if (!put) { out[n++] = *s++; continue; }
        while (*put && n < 255) out[n++] = *put++;
        s = e + 1;
    }
    out[n] = 0;
    return out;
}

/* ---- the game's own pictures ---- */
#include "buttons_art.h"
#include <stdlib.h>
extern unsigned char *stbi_load_from_memory(const unsigned char *buf, int len, int *w, int *h, int *n, int want);   /* texpack.c */

extern uint8_t *texpack_load_extra(const char *rel, int *w, int *h);   /* texpack.c: a file of the HD UI pack, NULL without one */

/* The signs: the texture folder's copy (hdui/UI/buttons) if it is there, else the one in the app. Each is decoded once, by
   whichever thread comes first; a picture replaced by a pack read again stays, another thread may still draw from it. */
static volatile int g_art_lock, g_pack_seen;
void btn_pack_changed(void) { g_pack_seen = 0; }
static const uint8_t *atlas(void) {
    static uint8_t *own, *pack;
    int w, h, n;
    while (__atomic_exchange_n(&g_art_lock, 1, __ATOMIC_ACQUIRE)) { }
    if (!g_pack_seen) {
        g_pack_seen = 1;
        pack = texpack_load_extra("hdui/UI/buttons/" BTN_ART_FILE, &w, &h);
        if (pack && (w != BTN_ART_W || h != BTN_ART_H)) { fprintf(stderr, "buttons: the pack's " BTN_ART_FILE " is %dx%d, not %dx%d: not used\n", w, h, BTN_ART_W, BTN_ART_H); free(pack); pack = NULL; }
        if (pack) fprintf(stderr, "buttons: signs from the texture folder\n");
    }
    if (!pack && !own) own = stbi_load_from_memory(BTN_PNG, (int)sizeof BTN_PNG, &w, &h, &n, 4);
    const uint8_t *r = pack ? pack : own;
    __atomic_store_n(&g_art_lock, 0, __ATOMIC_RELEASE);
    return r;
}
/* one cell onto the sheet: each pixel is the average of what it covers in the x4 picture */
static void put_cell(const btn_cell *c, int ax, int ay, const uint8_t *art, int aw, uint8_t *px, int w, int h) {
    const int x0 = c->x * w / c->w, y0 = c->y * h / c->h, x1 = (c->x + c->cw) * w / c->w, y1 = (c->y + c->ch) * h / c->h;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            int u0 = x * c->w / w - c->x, u1 = (x + 1) * c->w / w - c->x, v0 = y * c->h / h - c->y, v1 = (y + 1) * c->h / h - c->y;
            if (u0 < 0) u0 = 0;
            if (v0 < 0) v0 = 0;
            if (u1 <= u0) u1 = u0 + 1;
            if (v1 <= v0) v1 = v0 + 1;
            if (u1 > c->cw) u1 = c->cw;
            if (v1 > c->ch) v1 = c->ch;
            uint32_t s[4] = { 0, 0, 0, 0 }, plain[3] = { 0, 0, 0 }, n = 0;
            for (int v = v0; v < v1; v++)
                for (int u = u0; u < u1; u++) {
                    const uint8_t *q = art + ((size_t)(ay + v) * (size_t)aw + (size_t)(ax + u)) * 4;
                    for (int k = 0; k < 3; k++) { s[k] += (uint32_t)q[k] * q[3]; plain[k] += q[k]; }
                    s[3] += q[3]; n++;
                }
            if (!n) continue;
            uint8_t *o = px + ((size_t)y * (size_t)w + (size_t)x) * 4;
            for (int k = 0; k < 3; k++) o[k] = (uint8_t)(s[3] ? s[k] / s[3] : plain[k] / n);
            o[3] = (uint8_t)(s[3] / n);
        }
}
static int sheet_known(uint32_t hash) {
    for (size_t i = 0; i < sizeof BTN_CELL / sizeof BTN_CELL[0]; i++) if (BTN_CELL[i].sheet == hash) return 1;
    return 0;
}
int btn_sheets(uint32_t *hash, int max) {
    int n = 0;
    for (size_t i = 0; i < sizeof BTN_CELL / sizeof BTN_CELL[0]; i++) if ((!i || BTN_CELL[i].sheet != BTN_CELL[i - 1].sheet) && n < max) hash[n++] = BTN_CELL[i].sheet;
    return n;
}
int btn_sheet_size(int w, int h) {
    for (size_t i = 0; i < sizeof BTN_CELL / sizeof BTN_CELL[0]; i++) if (BTN_CELL[i].w == w * 4 && BTN_CELL[i].h == h * 4) return 1;
    return 0;
}
int btn_patch_sheet(uint32_t hash, uint8_t *px, int w, int h, int r_is_l) {
    const int look = g_type + 4 * g_swap;
    if (!look || !sheet_known(hash)) return 0;
    int done = 0;
    const uint8_t *art = atlas();
    if (!art) return 0;
    const btn_cell *l = NULL;
    for (size_t i = 0; i < sizeof BTN_CELL / sizeof BTN_CELL[0]; i++) {
        const btn_cell *c = &BTN_CELL[i];
        if (c->sheet != hash) continue;
        const btn_cell *from = r_is_l && c->is_r && l ? l : c;   /* the extra Photon Arts' sheet has an L in the R's place */
        l = c;
        if (from->at[look][0] < 0) continue;
        put_cell(c, from->at[look][0], from->at[look][1], art, BTN_ART_W, px, w, h);
        done++;
    }
    fprintf(stderr, "buttons: %d %s%s signs put into sheet %08x (%dx%d)\n", done, btn_type_name(g_type), g_swap ? " swapped" : "", hash, w, h);
    return done;
}

/* ---- the game's sentences ----
 * The English texts sit in one block of the game's memory (UTF-16, each ended by a zero), about 28 of them name a
 * button. For other signs than the game's the names are replaced there, never by anything longer; the text after a
 * name moves up. What was there is kept, and put back when the signs change. */
#include <psprecomp/mem.h>
typedef __CHAR16_TYPE__ chr16;   /* u"..." letters */
#define TEXT_FROM 0x09180000u
#define TEXT_TO   0x09280000u
#define TAIL_MAX  260
static const struct { const chr16 *from, *to[3]; } SAY[] = {   /* to: PS swapped, Xbox, Xbox swapped */
    { u"L/R Button Settings", { NULL, u"LB/RB Settings", u"LB/RB Settings" } },
    { u"L and R buttons", { NULL, u"LB/RB buttons", u"LB/RB buttons" } },
    { u"L button + ", { NULL, u"LB + ", u"LB + " } },
    { u"\u00D7 button", { u"\u25CB button", u"A button", u"B button" } },
    { u"\u00D7 Button", { u"\u25CB Button", u"A Button", u"B Button" } },
    { u"\u25CB button", { u"\u00D7 button", u"B button", u"A button" } },
    { u"\u25CB Button", { u"\u00D7 Button", u"B Button", u"A Button" } },
    { u"\u25A1 button", { NULL, u"X button", u"X button" } },
    { u"\u25B3 button", { NULL, u"Y button", u"Y button" } },
    { u"press \u25CB to", { u"press \u00D7 to", u"press B to", u"press A to" } },
    { u"START button", { NULL, u"MENU button", u"MENU button" } },
    { u"pressing START", { NULL, u"pressing MENU", u"pressing MENU" } },
    { u"SELECT: ", { NULL, u"VIEW: ", u"VIEW: " } },
    { u"SELECT button", { NULL, u"VIEW button", u"VIEW button" } },
    { u"pressing SELECT", { NULL, u"pressing VIEW", u"pressing VIEW" } },
};
typedef struct { uint32_t at; int n; uint16_t was[TAIL_MAX], now[TAIL_MAX]; } said;
static said *g_said;
static int g_nsaid, g_csaid;

static uint16_t *text_at(uint32_t a) { return (uint16_t *)(void *)(psp_mem.ram + (a - 0x08000000u)); }
static void text_swap(uint32_t at, const chr16 *from, const chr16 *to) {
    uint16_t *t = text_at(at);
    int n = 0, f = 0, k = 0;
    while (n < TAIL_MAX && t[n]) n++;
    if (n == TAIL_MAX) return;
    while (from[f]) f++;
    while (to[k]) k++;
    if (k > f) return;
    if (g_nsaid == g_csaid) {
        if (g_csaid >= 512) return;
        said *q = realloc(g_said, sizeof *q * (size_t)(g_csaid + 64));
        if (!q) return;
        g_said = q; g_csaid += 64;
    }
    said *s = &g_said[g_nsaid++];
    s->at = at; s->n = n;
    memcpy(s->was, t, (size_t)n * 2);
    memset(s->now, 0, sizeof s->now);
    for (int i = 0; i < k; i++) s->now[i] = to[i];
    memcpy(s->now + k, t + f, (size_t)(n - f) * 2);
    memcpy(t, s->now, (size_t)n * 2);
}
static int text_done(uint32_t at) {   /* swapped names look like names still to be swapped */
    for (int i = g_nsaid; i-- > 0; ) if (g_said[i].at == at) return !memcmp(text_at(at), g_said[i].now, 4) && g_said[i].now[0] != g_said[i].was[0];
    return 0;
}
void btn_text_tick(void) {   /* once a frame, on the game's thread */
    static uint32_t at = TEXT_FROM;
    static int told, have;
    if (!psp_mem.ram) return;
    const int want = g_family * 2 + g_swap;   /* 0: the game's own */
    if (want != have) {
        int back = 0;
        for (int i = g_nsaid; i-- > 0; ) {   /* the last change first: a sentence can have had two */
            const said *s = &g_said[i];
            if (!memcmp(text_at(s->at), s->now, (size_t)s->n * 2)) { memcpy(text_at(s->at), s->was, (size_t)s->n * 2); back++; }
        }
        if (g_nsaid) fprintf(stderr, "buttons: %d of %d button names in the game's texts put back\n", back, g_nsaid);
        g_nsaid = 0; told = 0; at = TEXT_FROM; have = want;
    }
    if (!want) return;
    const uint32_t end = at + 0x10000u;   /* a sixteenth each frame */
    for (; at < end; at += 2) {
        const uint16_t *t = text_at(at);
        const uint16_t c = *t;
        if (c != 0xD7 && c != 0x25CB && c != 0x25A1 && c != 0x25B3 && c != 'S' && c != 'L' && c != 'p') continue;
        for (size_t i = 0; i < sizeof SAY / sizeof SAY[0]; i++) {
            const chr16 *f = SAY[i].from, *to = SAY[i].to[want - 1];
            int n = 0;
            if (!to) continue;
            while (f[n] && t[n] == f[n]) n++;
            if (!f[n]) { if (!text_done(at)) text_swap(at, f, to); break; }
        }
    }
    if (at >= TEXT_TO) {
        at = TEXT_FROM;
        if (g_nsaid != told) fprintf(stderr, "buttons: %d button names replaced in the game's texts\n", told = g_nsaid);
    }
}
