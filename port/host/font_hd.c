/* HD text: the game draws its text one glyph at a time with sceFont (PSP2i: into a small scratch
   buffer, which it then copies into a text sheet texture). Every glyph drawn is remembered by its
   exact pixels, together with a copy drawn 4x larger from a real font, fitted to the original
   glyph's box so the layout stays the game's own. When a texture is uploaded, those exact pixel
   patterns are searched for in it (a rolling hash per glyph size), and each one found is replaced
   by its sharp copy in a 4x version of the texture. Where nothing matches, the texture is the
   original, scaled up. */
#include "font_hd.h"

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "third_party/stb_truetype.h"

#include <psprecomp/font.h>
#include <psprecomp/mem.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define S FONT_HD_SCALE
#define MAX_GLYPH 4096
#define TABLE 8192          /* power of two, twice MAX_GLYPH */
#define MAX_SIZES 256
#define B1 0x9E3779B97F4A7C15ull   /* row hash base */
#define B2 0xC2B2AE3D27D4EB4Full   /* column hash base */

typedef struct {
    uint64_t hash;
    int w, h;            /* the glyph's ink box, in PSP pixels */
    uint8_t *lv;         /* w x h coverage levels 0..15, as the game drew them */
    uint8_t *hi;         /* (w*S) x (h*S) sharp coverage 0..255 */
    float adv;           /* host font: the letter's own advance in PSP pixels (0: unknown) */
    float pen_dx;        /* host font: ink left minus pen position, PSP pixels */
} glyph;

static glyph g_gl[MAX_GLYPH];
static int g_ngl, g_slot[TABLE];          /* slot: glyph index + 1 */
static struct { int w, h; } g_size[MAX_SIZES];
static int g_nsize;
static pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER;
static volatile int g_on = 1;
static int g_ready;
static volatile uint32_t g_gen;   /* bumped whenever a glyph is learned */
static char g_user_font[512];   /* <base>/fonts/ui.ttf: a font of the player's choice */
static stbtt_fontinfo g_latin, g_cjk;
static int g_have_latin, g_have_cjk;
static uint64_t n_glyphs, n_missing, n_composed, n_found;

static unsigned char *read_all(const char *p) {
    FILE *f = fopen(p, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *b = n > 0 ? (unsigned char *)malloc((size_t)n) : NULL;
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    return b;
}

static int load_font(stbtt_fontinfo *fi, const char *const *paths) {
    for (int i = 0; paths[i]; i++) {
        unsigned char *b = read_all(paths[i]);
        if (!b) continue;
        const int off = stbtt_GetFontOffsetForIndex(b, 0);
        if (off >= 0 && stbtt_InitFont(fi, b, off)) { fprintf(stderr, "font: HD text uses %s\n", paths[i]); return 1; }
        free(b);
    }
    return 0;
}

/* the same window hash the texture search computes */
static uint64_t window_hash(const uint8_t *lv, int stride, int w, int h) {
    uint64_t c = 0;
    for (int y = 0; y < h; y++) {
        uint64_t r = 0;
        for (int x = 0; x < w; x++) r = r * B1 + lv[(size_t)y * stride + x];
        c = c * B2 + r;
    }
    return c;
}

static int find_glyph(uint64_t h, int w, int hh) {
    for (uint32_t s = (uint32_t)(h ^ (h >> 31)) & (TABLE - 1); g_slot[s]; s = (s + 1) & (TABLE - 1)) {
        const glyph *g = &g_gl[g_slot[s] - 1];
        if (g->hash == h && g->w == w && g->h == hh) return g_slot[s] - 1;
    }
    return -1;
}

/* coverage level 0..15 of pixel x in a buffer row, by sceFont pixel format */
static int font_level(const uint8_t *row, int fmt, int x) {
    switch (fmt) {
    case 0: case 1: { const int hi = ((x & 1) != 0) == (fmt == 0); return hi ? row[x / 2] >> 4 : row[x / 2] & 0xF; }
    case 2: return (row[x] + 8) / 17;
    case 3: return (row[x * 3] + 8) / 17;
    default: return (row[x * 4 + 3] + 8) / 17;
    }
}

/* ---- the player's font as the game's own font ----
   With <base>/fonts/ui.ttf present, the game's sceFont calls are answered from it (letter shapes
   and advances), so text is laid out with that font's own spacing instead of the PSP font's. Its
   size is set so a line of text is as wide as with the PSP font (so nothing overflows its box),
   capped at the PSP font's capital height. Letters the font lacks come from Roboto, then CJK. */
#define PSP_LINE_W   613.5f   /* the PSP font (jpn0.pgf) advance for SAMPLE, in pixels */
#define PSP_CAP      13.5f    /* its capital H ink height */
#define PSP_LINE_PX  18
static const char SAMPLE[] = "Continue your game from previously saved data. HxloSWORD";
static stbtt_fontinfo g_user;
static int g_have_user;
static float g_s_user, g_s_latin, g_s_cjk, g_space_user, g_track_user;
#define TRACK_CAPS 0.18f   /* extra space after every letter, in capital heights (readability) */
#define LINE_GROW  0.94f   /* the game (its English patch) spaces letters ~6% tighter than the PSP font: size to that */
#define SPACE_CAPS 0.55f   /* word space, in capital heights: wide fonts (Michroma) set spaces too tight for their letters */

static float cap_units(const stbtt_fontinfo *fi) {
    int x0, y0, x1, y1;
    return stbtt_GetCodepointBox(fi, 'H', &x0, &y0, &x1, &y1) && y1 > y0 ? (float)(y1 - y0) : 0;
}

static void load_fonts(void) {
    if (g_ready) return;
    static const char *const LATIN[] = { "/system/fonts/Roboto-Medium.ttf", "/system/fonts/RobotoStatic-Regular.ttf",
                                         "/system/fonts/Roboto-Regular.ttf", "/system/fonts/DroidSans.ttf", NULL };
    static const char *const CJK[] = { "/system/fonts/NotoSansCJK-Regular.ttc", "/system/fonts/NotoSansJP-Regular.otf",
                                       "/system/fonts/NotoSerifCJK-Regular.ttc", "/system/fonts/MiSansJapaneseVF.ttf",   /* Xiaomi has no Noto Sans CJK */
                                       "/system/fonts/MiSansTCVF.ttf", "/system/fonts/DroidSansFallback.ttf", NULL };
    g_have_user = g_user_font[0] && load_font(&g_user, (const char *const[]){ g_user_font, NULL });
    g_have_latin = load_font(&g_latin, LATIN);
    g_have_cjk = load_font(&g_cjk, CJK);
    if (g_have_user) {
        const float cu = cap_units(&g_user);
        float w = 0;
        for (const char *c = SAMPLE; *c; c++) {
            int a, l;
            stbtt_GetCodepointHMetrics(&g_user, *c, &a, &l);
            w += (*c == ' ' && cu > 0 ? cu * SPACE_CAPS : (float)a) + cu * TRACK_CAPS;
        }
        g_s_user = w > 0 ? PSP_LINE_W * LINE_GROW / w : stbtt_ScaleForPixelHeight(&g_user, 16);
        if (cu > 0 && g_s_user * cu > PSP_CAP) g_s_user = PSP_CAP / cu;
        g_space_user = cu * SPACE_CAPS * g_s_user;
        g_track_user = cu * TRACK_CAPS * g_s_user;
        fprintf(stderr, "font: game text set in %s, capitals %.1f px\n", g_user_font, cu * g_s_user);
        const float lc = g_have_latin ? cap_units(&g_latin) : 0;
        g_s_latin = lc > 0 ? g_s_user * cu / lc : 0;   /* fallback letters at the same capital height */
    }
    if (g_have_cjk) g_s_cjk = stbtt_ScaleForMappingEmToPixels(&g_cjk, 15);   /* full-width em 15 px, as jpn0.pgf */
    g_ready = 1;
}

/* the font, glyph and scale the game's character code is drawn with in host mode */
static const stbtt_fontinfo *host_pick(uint32_t code, int *gi, float *sc) {
    if ((*gi = stbtt_FindGlyphIndex(&g_user, (int)code))) { *sc = g_s_user; return &g_user; }
    if (g_have_latin && g_s_latin > 0 && (*gi = stbtt_FindGlyphIndex(&g_latin, (int)code))) { *sc = g_s_latin; return &g_latin; }
    if (g_have_cjk && (*gi = stbtt_FindGlyphIndex(&g_cjk, (int)code))) { *sc = g_s_cjk; return &g_cjk; }
    return NULL;
}

/* The game draws each letter into its own cell (20 px wide) and cuts off whatever does not fit. A few wide
   symbols of the player's font do not fit (Michroma's % is ~21 px): those are narrowed just enough, so the
   whole symbol shows and its sharp copy can be learned. Returns the horizontal factor (1 = as the font). */
/* The real cell width and where the pen sits in it are learned from the game's own draws (on_glyph): the
   20 px guess left the % of the weapon pages cut on its right ("90%c"). */
static volatile int g_cell_w = 20, g_pen_x = 0;
static float narrow_k(const stbtt_fontinfo *fi, int gi, float sc) {
    float k = 1.0f;
    for (int i = 0; i < 8; i++) {
        int x0, y0, x1, y1;
        stbtt_GetGlyphBitmapBox(fi, gi, sc * k, sc, &x0, &y0, &x1, &y1);
        const int cell = g_cell_w - g_pen_x - (x0 > 0 ? x0 : 0), w = x1 - x0;
        if (i == 0 && w <= cell) return k;   /* fits the cell (W is 20 of 20): as the font draws it */
        const int room = cell - 3;           /* wider than the cell (%): the game shows ~18 of the 20 */
        if (w <= room || w <= 0 || room <= 2) return k;
        k *= ((float)room - 0.6f) / (float)w;
    }
    return k;
}

/* A space none of the fonts has still has to be a space: sceFont draws its "missing letter" sign, an underscore,
   for any code it is refused, and the game's notices are laid out with full-width spaces (U+3000), which Latin
   fonts do not carry. Returns the advance in PSP pixels, 0 if the code is not a space. */
static float blank_advance(uint32_t code) {
    if (code == 0x3000) return 15.0f;   /* a full-width em, as jpn0.pgf */
    if (code == 0x00A0 || (code >= 0x2000 && code <= 0x200A) || code == 0x202F || code == 0x205F)
        return g_space_user > 0 ? g_space_user : 5.0f;
    return 0;
}

/* sceFont answered from the player's font: same conventions as the Windows host font */
static int host_glyph(uint32_t code, psp_pgf_glyph *g, uint8_t *px, size_t cap) {
    int gi;
    float sc;
    const stbtt_fontinfo *fi = host_pick(code, &gi, &sc);
    if (!fi) {
        const float a = blank_advance(code);
        if (a <= 0) return -1;
        if (px) return g->w == 0 && g->h == 0 ? 0 : -1;
        g->w = g->h = 0; g->left = g->top = 0;
        g->advance[0] = (int32_t)(a * 64.0f + 0.5f);
        g->advance[1] = PSP_LINE_PX * 64;
        return 0;
    }
    const float sx = sc * narrow_k(fi, gi, sc);
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0, adv, lsb;
    stbtt_GetGlyphBitmapBox(fi, gi, sx, sc, &x0, &y0, &x1, &y1);
    stbtt_GetGlyphHMetrics(fi, gi, &adv, &lsb);
    const int w = x1 > x0 ? x1 - x0 : 0, h = y1 > y0 ? y1 - y0 : 0;
    if (!px) {
        g->w = w; g->h = h;
        /* the game draws each letter into its own cell at pen + left: a letter hanging left of the pen
           (Michroma's j, accented i) lost its first column there and was never learned for the HD copy */
        g->left = w && x0 > 0 ? x0 : 0;
        g->top = h ? -y0 : 0;
        g->dimension[0] = w * 64;       g->dimension[1] = h * 64;
        g->x_adjust[0] = g->left * 64;  g->x_adjust[1] = -(w * 64) / 2;
        g->y_adjust[0] = g->top * 64;   g->y_adjust[1] = 0;
        float a = (code == ' ' && fi == &g_user && g_space_user > 0) ? g_space_user : (float)adv * sc;
        if (fi == &g_user) a += g_track_user;
        g->advance[0] = (int32_t)(a * 64.0f + 0.5f);
        g->advance[1] = PSP_LINE_PX * 64;
        return 0;
    }
    if (g->w != w || g->h != h || (size_t)w * (size_t)h > cap) return -1;
    if (w && h) {
        stbtt_MakeGlyphBitmap(fi, px, w, h, w, sx, sc, gi);
        for (size_t i = 0; i < (size_t)w * h; i++) px[i] = (uint8_t)((px[i] * 15 + 127) / 255);
    }
    return 0;
}

/* The game's own text keeps the user font whether or not the HD UI is on: the game caches every letter it
   draws, so switching fonts live left letters from the other font in its cache (an HD-off "i" stayed a
   blown-up low-res letter after HD was turned back on). The HD UI setting only switches the 4x copy. */
static void host_apply(void) { psp_font_set_host(g_have_user ? host_glyph : NULL); }

/* keep a glyph: its pixels as the game drew them and its sharp copy (box: BW wide, glyph-bitmap space) */
static void learn(uint64_t hash, int w, int h, const uint8_t *lv, int pw, int ix0, int iy0, uint8_t *box, int BW, float adv, float ink_c) {
    glyph g = { hash, w, h, (uint8_t *)malloc((size_t)w * h), (uint8_t *)malloc((size_t)w * S * h * S), adv, 0 };
    if (!g.lv || !g.hi) { free(g.lv); free(g.hi); free(box); return; }
    for (int y = 0; y < h; y++) memcpy(g.lv + (size_t)y * w, lv + (size_t)(iy0 + y) * pw + ix0, (size_t)w);
    /* the sharp copy is centred on the game's own letter before it is cut to that letter's box: drawn
       from the font's pen it could sit up to 3 px off the game's ink, and the cut then clipped one side */
    int dx = 0;
    if (adv > 0) {
        double gm = 0, gx = 0, hm = 0, hx = 0;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) { const int c = lv[(size_t)(iy0 + y) * pw + ix0 + x]; gm += c; gx += c * (x + 0.5); }
        for (int y = 0; y < h * S; y++)
            for (int x = 0; x < BW; x++) { const int c = box[(size_t)(iy0 * S + y) * BW + x]; hm += c; hx += c * (x + 0.5); }
        if (gm > 0 && hm > 0) dx = (int)lround(hx / hm - (ix0 + gx / gm) * S);   /* HD px the sharp ink sits right of the game's */
    }
    for (int y = 0; y < h * S; y++)
        for (int x = 0; x < w * S; x++) {
            const int sx = ix0 * S + x + dx;
            g.hi[(size_t)y * w * S + x] = sx >= 0 && sx < BW ? box[(size_t)(iy0 * S + y) * BW + sx] : 0;
        }
    free(box);
    /* the pen sits where the sharp copy's ink centre, as shown, is the font's own ink centre from the
       pen (ink_c): a whole-pixel offset from the game's blurred letter put 2-px letters (i, l, I) up to
       a pixel left of their place, a thin gap before them and a wide one after */
    if (adv > 0) {
        double m = 0, mx = 0;
        for (int y = 0; y < h * S; y++)
            for (int x = 0; x < w * S; x++) { const int c = g.hi[(size_t)y * w * S + x]; m += c; mx += c * (x + 0.5); }
        if (m > 0) g.pen_dx = ink_c - (float)(mx / m / S);
    }

    pthread_mutex_lock(&g_mx);
    if (find_glyph(hash, w, h) < 0 && g_ngl < MAX_GLYPH) {
        g_gl[g_ngl] = g;
        uint32_t s = (uint32_t)(hash ^ (hash >> 31)) & (TABLE - 1);
        while (g_slot[s]) s = (s + 1) & (TABLE - 1);
        g_slot[s] = ++g_ngl;
        int k = 0;
        while (k < g_nsize && (g_size[k].w != w || g_size[k].h != h)) k++;
        if (k == g_nsize && g_nsize < MAX_SIZES) { g_size[k].w = w; g_size[k].h = h; g_nsize++; }
        n_glyphs++;
        g_gen++;
        g.lv = g.hi = NULL;
    }
    pthread_mutex_unlock(&g_mx);
    free(g.lv); free(g.hi);
}

static void on_glyph(uint32_t buf, uint32_t bpl, int fmt, int bw, int bh, int x0, int y0, uint32_t code, const psp_pgf_glyph *pg) {
    if (pg->w <= 0 || pg->h <= 0 || pg->w > 128 || pg->h > 128) return;   /* learned while HD is off too */
    {   /* learn the cell: the smallest width seen and the pen's place in it (x0 = pen + left) */
        static int logged;
        const int pen = x0 - pg->left;
        if (bw >= 16 && bw < g_cell_w) g_cell_w = bw;   /* never squeeze ordinary letters */
        if (pen > g_pen_x && pen < 16) g_pen_x = pen;
        if (code == '%' && logged < 4) {
            logged++;
            fprintf(stderr, "font: %% drawn in a %dx%d cell at x %d (left %d, width %d): %s\n", bw, bh, x0, pg->left, pg->w,
                    x0 + pg->w > bw ? "CUT" : "whole");
        }
    }
    load_fonts();
    /* only the part inside the cell was drawn: read that part (a letter cut by the cell used to be skipped
       and stayed low-res) */
    const int cx0 = x0 < 0 ? -x0 : 0, cy0 = y0 < 0 ? -y0 : 0;
    const int cx1 = x0 + pg->w > bw ? bw - x0 : pg->w, cy1 = y0 + pg->h > bh ? bh - y0 : pg->h;
    if (cx1 - cx0 < 1 || cy1 - cy0 < 1) return;
    /* the glyph's pixels as the game drew them, trimmed to the ink */
    uint8_t lv[128 * 128];
    int ix0 = pg->w, iy0 = pg->h, ix1 = -1, iy1 = -1;
    const int xe = x0 + cx1;   /* last column read + 1, in the cell */
    const int bytes = fmt <= 1 ? (xe + 1) / 2 + 1 : fmt == 2 ? xe : fmt == 3 ? xe * 3 : xe * 4;
    memset(lv, 0, (size_t)pg->w * pg->h);
    for (int y = cy0; y < cy1; y++) {
        const uint8_t *row = (const uint8_t *)psp_mem_ptr(buf + (uint32_t)(y0 + y) * bpl, (uint32_t)bytes);
        if (!row) return;
        for (int x = cx0; x < cx1; x++) {
            const int v = font_level(row, fmt, x0 + x);
            lv[y * pg->w + x] = (uint8_t)v;
            if (v) { if (x < ix0) ix0 = x; if (x > ix1) ix1 = x; if (y < iy0) iy0 = y; if (y > iy1) iy1 = y; }
        }
    }
    if (ix1 < 0) return;
    const int w = ix1 - ix0 + 1, h = iy1 - iy0 + 1;
    if (w * h < 3) return;   /* too small to tell apart from pieces of other glyphs */
    const uint64_t hash = window_hash(lv + iy0 * pg->w + ix0, pg->w, w, h);

    pthread_mutex_lock(&g_mx);
    if (find_glyph(hash, w, h) >= 0 || g_ngl >= MAX_GLYPH) { pthread_mutex_unlock(&g_mx); return; }
    pthread_mutex_unlock(&g_mx);

    const stbtt_fontinfo *fi = NULL;
    int gi = 0;
    float hsc = 0;
    if (g_have_user && (fi = host_pick(code, &gi, &hsc))) {
        /* host mode: the game drew this very font, so draw it S times larger at the same place */
        const int BW = pg->w * S, BH = pg->h * S;
        uint8_t *box = (uint8_t *)calloc((size_t)BW * BH, 1);
        if (!box) return;
        /* drawn from the font's distance field, with the outline pushed out by BOLD_HD pixels: a
           light font (Michroma has one weight) then matches the medium weight of the game's own
           text, with clean anti-aliased edges (a max filter on the coverage leaves notched ones) */
        const float hk = narrow_k(fi, gi, hsc), hx = hsc * hk;   /* as host_glyph narrowed it */
        int lx0, ly0, lx1, ly1;
        stbtt_GetGlyphBitmapBox(fi, gi, hx, hsc, &lx0, &ly0, &lx1, &ly1);
        const int PAD = 4;
        const float ONEDGE = 128.0f, PDS = 32.0f, BOLD_HD = 0.9f;   /* PDS: field units per HD pixel */
        int fw = 0, fh = 0, fx0 = 0, fy0 = 0;
        /* stb's distance field skips cubic curves, so CFF fonts (Noto Sans CJK) would lose most of
           their strokes: those are drawn by the plain rasterizer at S times the size instead */
        unsigned char *sdf = fi->cff.size ? NULL
                           : stbtt_GetGlyphSDF(fi, hsc * S, gi, PAD, (unsigned char)ONEDGE, PDS, &fw, &fh, &fx0, &fy0);
        if (fi->cff.size) {
            int bx0, by0, bx1, by1;
            stbtt_GetGlyphBitmapBox(fi, gi, hx * S, hsc * S, &bx0, &by0, &bx1, &by1);
            const int bw = bx1 - bx0, bh = by1 - by0;
            unsigned char *bm = bw > 0 && bh > 0 ? (unsigned char *)malloc((size_t)bw * bh) : NULL;
            if (bm) {
                stbtt_MakeGlyphBitmap(fi, bm, bw, bh, bw, hx * S, hsc * S, gi);
                const int ox = bx0 - lx0 * S, oy = by0 - ly0 * S;
                for (int r = 0; r < bh; r++)
                    for (int c = 0; c < bw; c++) {
                        const int xx = ox + c, yy = oy + r;
                        if (xx >= 0 && yy >= 0 && xx < BW && yy < BH) box[(size_t)yy * BW + xx] = bm[(size_t)r * bw + c];
                    }
                free(bm);
            }
        }
        if (sdf) {
            /* the field is made at the font's own width; a narrowed symbol samples it hk times as wide */
            const int oy = fy0 - ly0 * S;
            for (int r = 0; r < fh; r++) {
                const int yy = oy + r;
                if (yy < 0 || yy >= BH) continue;
                for (int xx = 0; xx < BW; xx++) {
                    const float cf = (float)(xx + lx0 * S) / hk - (float)fx0;
                    if (cf < 0 || cf > (float)(fw - 1)) continue;
                    const int c = (int)cf, c2 = c + 1 < fw ? c + 1 : c;
                    const float u = cf - (float)c;
                    const float d = (float)sdf[(size_t)r * fw + c] * (1 - u) + (float)sdf[(size_t)r * fw + c2] * u;
                    float t = (d - ONEDGE) / PDS + BOLD_HD + 0.5f;   /* coverage, 1 px ramp */
                    if (t <= 0) continue;
                    if (t > 1) t = 1;
                    box[(size_t)yy * BW + xx] = (uint8_t)(t * 255.0f + 0.5f);
                }
            }
            stbtt_FreeSDF(sdf, NULL);
        }
        int hadv, hlsb;
        stbtt_GetGlyphHMetrics(fi, gi, &hadv, &hlsb);
        float a = (code == ' ' && fi == &g_user && g_space_user > 0) ? g_space_user : (float)hadv * hsc;
        if (fi == &g_user) a += g_track_user;
        int gx0, gy0, gx1, gy1;
        stbtt_GetGlyphBox(fi, gi, &gx0, &gy0, &gx1, &gy1);
        learn(hash, w, h, lv, pg->w, ix0, iy0, box, BW, a, (float)(gx0 + gx1) * 0.5f * hx);
        return;
    }
    fi = NULL;
    if (g_have_latin && (gi = stbtt_FindGlyphIndex(&g_latin, (int)code))) fi = &g_latin;
    else if (g_have_cjk && (gi = stbtt_FindGlyphIndex(&g_cjk, (int)code))) fi = &g_cjk;
    int gx0 = 0, gy0 = 0, gx1 = 0, gy1 = 0;
    if (!fi || !stbtt_GetGlyphBox(fi, gi, &gx0, &gy0, &gx1, &gy1) || gx1 <= gx0 || gy1 <= gy0) {
        static int nlog;   /* symbols no font has stay low-res: name them, so they can get a drawing of their own */
        if (nlog++ < 64) fprintf(stderr, "font: no HD glyph for U+%04X (%dx%d ink)\n", (unsigned)code, w, h);
        n_missing++; return;
    }

    /* draw it into the original bitmap's box, less half a pixel of anti-aliasing each side */
    const int BW = pg->w * S, BH = pg->h * S;
    uint8_t *box = (uint8_t *)calloc((size_t)BW * BH, 1);
    if (!box) return;
    /* one scale for both axes, so letters keep the font's own shape (a stretched l comes out fat),
       a little smaller than the original's ink so neighbours get some air, centred in its box */
    const float pad = S * 0.5f;
    const float tw = (float)(ix1 - ix0 + 1) * S - 2 * pad, th = (float)(iy1 - iy0 + 1) * S - 2 * pad;
    const float fx = (tw > 1 ? tw : 1) / (float)(gx1 - gx0), fy = (th > 1 ? th : 1) / (float)(gy1 - gy0);
    /* the height sets the size; the width is the same narrowing for every letter (the PSP font is
       narrower than Roboto), so all strokes come out equally thick: a thin l or i no longer gets
       the full width while an m is squeezed thin. Only a letter that still overflows is narrowed more. */
    const float sy = fy * 0.94f, cond = 0.84f;
    float sx = sy * cond;
    if (sx > fx) sx = fx;
    int bx0, by0, bx1, by1;
    stbtt_GetGlyphBitmapBoxSubpixel(fi, gi, sx, sy, 0, 0, &bx0, &by0, &bx1, &by1);
    const int gw = bx1 - bx0, gh = by1 - by0;
    if (gw > 0 && gh > 0 && gw <= BW + 8 && gh <= BH + 8) {
        uint8_t *tmp = (uint8_t *)malloc((size_t)gw * gh);
        if (tmp) {
            stbtt_MakeGlyphBitmapSubpixel(fi, tmp, gw, gh, gw, sx, sy, 0, 0, gi);
            const int ox = ix0 * S + (int)(((float)(ix1 - ix0 + 1) * S - gw) * 0.5f + 0.5f);
            const int oy = iy0 * S + (int)(((float)(iy1 - iy0 + 1) * S - gh) * 0.5f + 0.5f);
            for (int r = 0; r < gh; r++)
                for (int c = 0; c < gw; c++) {
                    const int xx = ox + c, yy = oy + r;
                    if (xx >= 0 && yy >= 0 && xx < BW && yy < BH) box[(size_t)yy * BW + xx] = tmp[(size_t)r * gw + c];
                }
            free(tmp);
        }
    }
    learn(hash, w, h, lv, pg->w, ix0, iy0, box, BW, 0, 0);
    (void)code;
}

/* The card counter's crosshair (four triangles pointing in, a dot in the middle) is not drawn with sceFont:
   the game copies a ready 16x16 image into its text sheet, so it was never learned and stayed low-res. Its exact
   levels (read from the text sheet, December 2026) are learned here with a drawing of their own, 80% of the
   original's size so it keeps clear of the cell's edges and the number beside it. */
static void learn_crosshair(void) {
    static const char *const ROWS[16] = {
        ".....ffffff.....", ".....ffffff.....", ".....6ffff6.....", "......6ff6......",
        ".......66.......", "ff6..........6ff", "fff6...66...6fff", "ffff6.6ff6.6ffff",
        "ffff6.6ff6.6ffff", "fff6...66...6fff", "ff6..........6ff", ".......66.......",
        "......6ff6......", ".....6ffff6.....", ".....ffffff.....", ".....ffffff....." };
    uint8_t lv[256];
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) { const char c = ROWS[y][x]; lv[y * 16 + x] = c == 'f' ? 15 : c == '6' ? 6 : 0; }
    const int BW = 16 * S, SS = 8;
    uint8_t *box = (uint8_t *)calloc((size_t)BW * BW, 1);
    if (!box) return;
    /* in the original's 16 px box: each triangle is a 6 px wide base 2 px deep that narrows to a point 5 px in */
    static const float TRI[5][2] = { { 5, 0 }, { 11, 0 }, { 11, 2 }, { 8, 5.2f }, { 5, 2 } };
    const float k = 0.8f;
    for (int y = 0; y < BW; y++)
        for (int x = 0; x < BW; x++) {
            int hit = 0;
            for (int sy = 0; sy < SS; sy++)
                for (int sx = 0; sx < SS; sx++) {
                    const float px = ((float)x + (sx + 0.5f) / SS) / S, py = ((float)y + (sy + 0.5f) / SS) / S;
                    const float ux = (px - 8) / k, uy = (py - 8) / k;   /* shrunk about the centre */
                    int in = ux * ux + uy * uy <= 1.55f * 1.55f;       /* the dot */
                    for (int r = 0; r < 4 && !in; r++) {               /* the four triangles, turned about the centre */
                        float qx = ux, qy = uy;
                        if (r == 1) { qx = -uy; qy = ux; } else if (r == 2) { qx = -ux; qy = -uy; } else if (r == 3) { qx = uy; qy = -ux; }
                        qx += 8; qy += 8;
                        int c = 0;
                        for (int i = 0, j = 4; i < 5; j = i++)
                            if (((TRI[i][1] > qy) != (TRI[j][1] > qy)) &&
                                qx < (TRI[j][0] - TRI[i][0]) * (qy - TRI[i][1]) / (TRI[j][1] - TRI[i][1]) + TRI[i][0]) c ^= 1;
                        in = c;
                    }
                    hit += in;
                }
            box[(size_t)y * BW + x] = (uint8_t)(hit * 255 / (SS * SS));
        }
    learn(window_hash(lv, 16, 16, 16), 16, 16, lv, 16, 0, 0, box, BW, 0, 0);
}

void font_hd_init(void) { psp_font_set_glyph_hook(on_glyph); load_fonts(); host_apply(); learn_crosshair(); }
void font_hd_set(int on) { g_on = on; if (g_ready) host_apply(); }
void font_hd_set_font(const char *path) { snprintf(g_user_font, sizeof g_user_font, "%s", path ? path : ""); }
int font_hd_on(void) { return g_on; }

uint32_t font_hd_gen(void) { return g_gen; }

/* where each letter was found in a text sheet, for re-spacing the game's text sprites */
#define MAX_SHEETS 8
#define MAX_PLACED 2048
typedef struct { int16_t x, y, w, h; int16_t gi; } placed;
static struct { uint32_t addr; int n; uint32_t age; placed p[MAX_PLACED]; } g_sheet[MAX_SHEETS];
static uint32_t g_sheet_age;

static int sheet_slot(uint32_t addr) {
    int best = 0;
    for (int i = 0; i < MAX_SHEETS; i++) {
        if (g_sheet[i].addr == addr && g_sheet[i].n >= 0) return i;
        if (g_sheet[i].age < g_sheet[best].age) best = i;
    }
    g_sheet[best].addr = addr; g_sheet[best].n = 0;
    return best;
}

int font_hd_sprite_letter(uint32_t addr, float u0, float v0, float u1, float v1, float *pen_u, float *adv) {
    if (u1 < u0) { const float t = u0; u0 = u1; u1 = t; }
    if (v1 < v0) { const float t = v0; v0 = v1; v1 = t; }
    int found = 0;
    pthread_mutex_lock(&g_mx);
    for (int i = 0; i < MAX_SHEETS && !found; i++) {
        if (g_sheet[i].addr != addr || g_sheet[i].n <= 0) continue;
        for (int k = 0; k < g_sheet[i].n; k++) {
            const placed *q = &g_sheet[i].p[k];
            const float cx = q->x + q->w * 0.5f, cy = q->y + q->h * 0.5f;
            if (cx < u0 || cx >= u1 || cy < v0 || cy >= v1) continue;
            const glyph *g = &g_gl[q->gi];
            if (g->adv <= 0) break;
            *pen_u = (float)q->x - g->pen_dx;
            *adv = g->adv;
            found = 1;
            break;
        }
    }
    pthread_mutex_unlock(&g_mx);
    return found;
}

float font_hd_cap_px(void) { return g_have_user ? cap_units(&g_user) * g_s_user : 0; }

/* ---- the HD copy of a text sheet, kept between decodes ----
   The game rewrites a few 20x20 cells of its letter sheet whenever new text appears (scrolling a
   list does it every few frames). Searching and redrawing the whole sheet each time took 30-65 ms,
   a visible hitch; only tiles whose pixels changed are searched and redrawn now, and only they are
   uploaded. */
#define CT 16
#define MAX_CACHE 4
typedef struct {
    uint32_t addr; int tw, th, psm, ngl; uint32_t lut[16], ser, age;
    uint8_t *L, *cov;       /* levels last seen; pixels inside a placed letter */
    uint32_t *out;          /* the HD sheet */
} sheet_cache;
static sheet_cache g_cc[MAX_CACHE];
static uint32_t g_cc_ser, g_cc_age;

/* Windows with their top-left in [x0, x1-w] x [y0, y1-h]; with dirty, only those touching a dirty tile.
   The hash of any window comes from running hashes, rows first and then columns, with no loop over the window: the
   row part is shared by every size of one width. A glyph's box is tight, so its first and last rows hold ink: windows
   with an empty one are passed over. What is found is placed in the order of size, column, row. */
typedef struct { int k; int16_t x, y; int gi; } sheet_hit;
static int hit_order(const void *a, const void *b) {
    const sheet_hit *p = (const sheet_hit *)a, *q = (const sheet_hit *)b;
    return p->k != q->k ? (p->k < q->k ? -1 : 1) : p->x != q->x ? (p->x < q->x ? -1 : 1) : p->y < q->y ? -1 : p->y > q->y;
}
static uint64_t *g_sw;
static size_t g_sw_cap;
static sheet_hit *g_sh;
static int g_sh_n, g_sh_cap;

static int search_rect(const uint8_t *L, int tw, int th, uint64_t *R, uint8_t *done, sheet_cache *c, const uint32_t *lut,
                       int x0, int y0, int x1, int y1, const uint8_t *dirty, int ntx, int sl) {
    const int HW = tw * S, W = x1 - x0, H = y1 - y0;
    int hits = 0;
    if (W <= 0 || H <= 0) return 0;
    const size_t need = (size_t)(W + 1) * H + (size_t)W * (H + 1);
    if (need > g_sw_cap) {
        uint64_t *n = (uint64_t *)realloc(g_sw, need * sizeof *n);
        if (!n) return 0;
        g_sw = n; g_sw_cap = need;
    }
    uint64_t *P = g_sw, *V = g_sw + (size_t)(W + 1) * H;   /* running hashes: along each row, then down each column */
    for (int y = 0; y < H; y++) {
        const uint8_t *l = L + (size_t)(y0 + y) * tw + x0;
        uint64_t *p = P + (size_t)y * (W + 1), r = 0;
        p[0] = 0;
        for (int x = 0; x < W; x++) p[x + 1] = r = r * B1 + l[x];
    }
    g_sh_n = 0;
    uint8_t wdone[256] = { 0 };
    for (int k0 = 0; k0 < g_nsize; k0++) {
        const int w = g_size[k0].w;
        if (w > W || w <= 0 || w > 255 || wdone[w]) continue;
        wdone[w] = 1;
        const int nx = W - w + 1;
        uint64_t pw = 1;
        for (int i = 0; i < w; i++) pw *= B1;
        memset(V, 0, (size_t)nx * sizeof *V);
        for (int y = 0; y < H; y++) {
            const uint64_t *p = P + (size_t)y * (W + 1), *v = V + (size_t)y * nx;
            uint64_t *rr = R + (size_t)y * nx, *v1 = V + (size_t)(y + 1) * nx;
            for (int x = 0; x < nx; x++) { rr[x] = p[x + w] - p[x] * pw; v1[x] = v[x] * B2 + rr[x]; }
        }
        for (int k = k0; k < g_nsize; k++) {
            const int h = g_size[k].h;
            if (g_size[k].w != w || h > H || h <= 0) continue;
            uint64_t ph = 1;
            for (int i = 0; i < h; i++) ph *= B2;
            for (int y = 0; y + h <= H; y++) {
                const uint64_t *r0 = R + (size_t)y * nx, *r1 = R + (size_t)(y + h - 1) * nx;
                const uint64_t *v = V + (size_t)y * nx, *v1 = V + (size_t)(y + h) * nx;
                for (int x = 0; x < nx; x++) {
                    if (!r0[x] || !r1[x]) continue;
                    const uint64_t cc = v1[x] - v[x] * ph;
                    const int gi = cc ? find_glyph(cc, w, h) : -1;
                    if (gi < 0) continue;
                    const int gx = x0 + x, gy = y0 + y;
                    int touch = !dirty;
                    for (int ty = gy / CT; !touch && ty <= (gy + h - 1) / CT; ty++)
                        for (int tx = gx / CT; !touch && tx <= (gx + w - 1) / CT; tx++) touch = dirty[ty * ntx + tx];
                    if (!touch) continue;
                    if (g_sh_n == g_sh_cap) {
                        const int cap = g_sh_cap ? g_sh_cap * 2 : 1024;
                        sheet_hit *n = (sheet_hit *)realloc(g_sh, (size_t)cap * sizeof *n);
                        if (!n) continue;
                        g_sh = n; g_sh_cap = cap;
                    }
                    g_sh[g_sh_n++] = (sheet_hit){ k, (int16_t)gx, (int16_t)gy, gi };
                }
            }
        }
    }
    qsort(g_sh, (size_t)g_sh_n, sizeof *g_sh, hit_order);
    for (int i = 0; i < g_sh_n; i++) {
        const int x = g_sh[i].x, y = g_sh[i].y, gi = g_sh[i].gi, w = g_gl[gi].w, h = g_gl[gi].h;
        if (done[(size_t)y * tw + x]) continue;
        const glyph *g = &g_gl[gi];
        int ok = 1;   /* exact pixels, and nothing touching the box */
        for (int r = 0; r < h && ok; r++) ok = !memcmp(L + (size_t)(y + r) * tw + x, g->lv + (size_t)r * w, (size_t)w);
        /* nothing may touch a small glyph (a dot or a stroke is found inside other letters); a big
           one matched pixel for pixel is that letter even when its neighbour in the sheet touches
           it (the salon's "&" sits against a "c/o" sign and stayed low-res) */
        const int lone = w * h < 64;
        /* a one-stroke letter (I, i, l) is so thin that the faint edge of its neighbour touches it:
           there only a strong touch rules it out (the arch of an h beside its stem), or those letters
           stayed blown-up low-res, thick with a soft right edge */
        const int side = w <= 3 ? 6 : 1;
        for (int r = y - 1; r <= y + h && ok && lone; r++) {
            if (r < 0 || r >= th) continue;
            if (x > 0 && L[(size_t)r * tw + x - 1] >= side) ok = 0;
            if (x + w < tw && L[(size_t)r * tw + x + w] >= side) ok = 0;
        }
        for (int q = x; q < x + w && ok && lone; q++) {
            if (y > 0 && L[(size_t)(y - 1) * tw + q]) ok = 0;
            if (y + h < th && L[(size_t)(y + h) * tw + q]) ok = 0;
        }
        if (ok) {
            done[(size_t)y * tw + x] = 1;
            hits++;
            if (sl >= 0 && g_sheet[sl].n < MAX_PLACED)
                g_sheet[sl].p[g_sheet[sl].n++] = (placed){ (int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h, (int16_t)gi };
            for (int r = 0; r < h; r++) memset(c->cov + (size_t)(y + r) * tw + x, 1, (size_t)w);
            for (int r = 0; r < h * S; r++) {
                const uint8_t *cov = g->hi + (size_t)r * w * S;
                uint32_t *d = c->out + (size_t)(y * S + r) * HW + (size_t)x * S;
                for (int q = 0; q < w * S; q++) {
                    const int v = cov[q] * 15, lv = v / 255, f = v % 255;
                    const uint32_t A = lut[lv], Bc = lut[lv < 15 ? lv + 1 : 15];
                    if (!f) { d[q] = A; continue; }
                    uint32_t o = 0;
                    for (int sh = 0; sh < 32; sh += 8) {
                        const int ca = (int)((A >> sh) & 0xFF), cb = (int)((Bc >> sh) & 0xFF);
                        o |= (uint32_t)((ca * (255 - f) + cb * f + 127) / 255) << sh;
                    }
                    d[q] = o;
                }
            }
        }
    }
    return hits;
}

static void upscale_rect(uint32_t *out, int tw, const uint32_t *px, int x0, int y0, int x1, int y1) {
    const int HW = tw * S;
    for (int y = y0 * S; y < y1 * S; y++) {
        const uint32_t *src = px + (size_t)(y / S) * tw;
        uint32_t *d = out + (size_t)y * HW;
        for (int x = x0 * S; x < x1 * S; x++) d[x] = src[x / S];
    }
}

static uint32_t *sheet_update(uint32_t addr, int tw, int th, int psm, const uint32_t *px, const uint8_t *L, uint64_t *R,
                              uint8_t *done, const uint32_t *lut, int rect[4], uint32_t *base_ser, uint32_t *ser) {
    sheet_cache *c = NULL;
    for (int i = 0; i < MAX_CACHE && !c; i++) if (g_cc[i].addr == addr && g_cc[i].L) c = &g_cc[i];
    int full = !c || c->tw != tw || c->th != th || c->psm != psm || c->ngl > g_ngl || memcmp(c->lut, lut, sizeof c->lut);
    if (!c) {
        c = &g_cc[0];
        for (int i = 1; i < MAX_CACHE; i++) if (g_cc[i].age < c->age) c = &g_cc[i];
    }
    if (full && (c->tw != tw || c->th != th || !c->L)) {
        free(c->L); free(c->cov); free(c->out);
        c->L = (uint8_t *)malloc((size_t)tw * th);
        c->cov = (uint8_t *)malloc((size_t)tw * th);
        c->out = (uint32_t *)malloc((size_t)tw * th * S * S * 4);
        if (!c->L || !c->cov || !c->out) { free(c->L); free(c->cov); free(c->out); memset(c, 0, sizeof *c); return NULL; }
    }
    c->addr = addr; c->tw = tw; c->th = th; c->psm = psm; c->age = ++g_cc_age;
    memcpy(c->lut, lut, sizeof c->lut);
    *base_ser = full ? 0 : c->ser;
    const int sl = sheet_slot(addr);
    g_sheet[sl].age = ++g_sheet_age;
    const int ntx = (tw + CT - 1) / CT, nty = (th + CT - 1) / CT;
    int hits = 0;
    if (full) {
        g_sheet[sl].n = 0;
        memset(c->cov, 0, (size_t)tw * th);
        upscale_rect(c->out, tw, px, 0, 0, tw, th);
        hits = search_rect(L, tw, th, R, done, c, lut, 0, 0, tw, th, NULL, ntx, sl);
        rect[0] = 0; rect[1] = 0; rect[2] = tw * S; rect[3] = th * S;
    } else {
        uint8_t *dirty = (uint8_t *)calloc((size_t)ntx * nty, 1);
        if (!dirty) return NULL;
        const int more = c->ngl != g_ngl;   /* letters learned since: ink nobody claimed may match now */
        int nd = 0;
        for (int ty = 0; ty < nty; ty++)
            for (int tx = 0; tx < ntx; tx++) {
                const int ax = tx * CT, ay = ty * CT, bx = ax + CT < tw ? ax + CT : tw, by = ay + CT < th ? ay + CT : th;
                int d = 0;
                for (int y = ay; y < by && !d; y++) {
                    const size_t o = (size_t)y * tw + ax;
                    d = memcmp(L + o, c->L + o, (size_t)(bx - ax)) != 0;
                    for (int x = 0; more && !d && x < bx - ax; x++) d = L[o + x] && !c->cov[o + x];
                }
                dirty[ty * ntx + tx] = (uint8_t)d; nd += d;
            }
        if (nd) {
            /* a letter that overlaps a dirty tile is drawn again from scratch: its tiles are dirty too */
            for (int k = 0; k < g_sheet[sl].n; k++) {
                const placed *q = &g_sheet[sl].p[k];
                int hit = 0;
                for (int ty = q->y / CT; ty <= (q->y + q->h - 1) / CT && !hit; ty++)
                    for (int tx = q->x / CT; tx <= (q->x + q->w - 1) / CT && !hit; tx++) hit = dirty[ty * ntx + tx] == 1;
                if (!hit) continue;
                for (int ty = q->y / CT; ty <= (q->y + q->h - 1) / CT; ty++)
                    for (int tx = q->x / CT; tx <= (q->x + q->w - 1) / CT; tx++) if (!dirty[ty * ntx + tx]) dirty[ty * ntx + tx] = 2;
            }
            int n = 0;
            for (int k = 0; k < g_sheet[sl].n; k++) {
                const placed *q = &g_sheet[sl].p[k];
                int hit = 0;
                for (int ty = q->y / CT; ty <= (q->y + q->h - 1) / CT && !hit; ty++)
                    for (int tx = q->x / CT; tx <= (q->x + q->w - 1) / CT && !hit; tx++) hit = dirty[ty * ntx + tx] != 0;
                if (!hit) g_sheet[sl].p[n++] = *q;
            }
            g_sheet[sl].n = n;
            int mw = 1, mh = 1;
            for (int k = 0; k < g_nsize; k++) { if (g_size[k].w > mw) mw = g_size[k].w; if (g_size[k].h > mh) mh = g_size[k].h; }
            int rx0 = tw, ry0 = th, rx1 = 0, ry1 = 0;
            for (int ty = 0; ty < nty; ty++)
                for (int tx = 0; tx < ntx; tx++) {
                    if (!dirty[ty * ntx + tx]) continue;
                    const int ax = tx * CT, ay = ty * CT, bx = ax + CT < tw ? ax + CT : tw, by = ay + CT < th ? ay + CT : th;
                    for (int y = ay; y < by; y++) memset(c->cov + (size_t)y * tw + ax, 0, (size_t)(bx - ax));
                    upscale_rect(c->out, tw, px, ax, ay, bx, by);
                    if (ax < rx0) rx0 = ax;
                    if (ay < ry0) ry0 = ay;
                    if (bx > rx1) rx1 = bx;
                    if (by > ry1) ry1 = by;
                }
            int nt = 0;
            for (int i = 0; i < ntx * nty; i++) nt += dirty[i] != 0;
            const int ux0 = rx0 - mw + 1 > 0 ? rx0 - mw + 1 : 0, uy0 = ry0 - mh + 1 > 0 ? ry0 - mh + 1 : 0;
            const int ux1 = rx1 + mw - 1 < tw ? rx1 + mw - 1 : tw, uy1 = ry1 + mh - 1 < th ? ry1 + mh - 1 : th;
            const int whole = (long)(ux1 - ux0) * (uy1 - uy0) <= (long)nt * (CT + 2 * mw) * (CT + 2 * mh);
            if (whole) hits += search_rect(L, tw, th, R, done, c, lut, ux0, uy0, ux1, uy1, dirty, ntx, sl);
            for (int ty = 0; ty < nty && !whole; ty++)
                for (int tx = 0; tx < ntx; tx++) {
                    if (!dirty[ty * ntx + tx]) continue;
                    const int ax = tx * CT, ay = ty * CT;
                    const int sx0 = ax - mw + 1 > 0 ? ax - mw + 1 : 0, sy0 = ay - mh + 1 > 0 ? ay - mh + 1 : 0;
                    const int sx1 = ax + CT + mw - 1 < tw ? ax + CT + mw - 1 : tw, sy1 = ay + CT + mh - 1 < th ? ay + CT + mh - 1 : th;
                    hits += search_rect(L, tw, th, R, done, c, lut, sx0, sy0, sx1, sy1, dirty, ntx, sl);
                }
            /* a letter found in an expanded search may reach outside the dirty tiles */
            for (int k = 0; k < g_sheet[sl].n; k++) {
                const placed *q = &g_sheet[sl].p[k];
                if (q->x < rx0 && q->x + q->w > rx0) rx0 = q->x;
                if (q->y < ry0 && q->y + q->h > ry0) ry0 = q->y;
            }
            rx0 = rx0 > 0 ? rx0 : 0; ry0 = ry0 > 0 ? ry0 : 0;
            int ex1 = rx1, ey1 = ry1;
            for (int k = 0; k < g_sheet[sl].n; k++) {
                const placed *q = &g_sheet[sl].p[k];
                if (q->x < rx1 && q->x + q->w > ex1) ex1 = q->x + q->w;
                if (q->y < ry1 && q->y + q->h > ey1) ey1 = q->y + q->h;
            }
            rect[0] = rx0 * S; rect[1] = ry0 * S; rect[2] = (ex1 - rx0) * S; rect[3] = (ey1 - ry0) * S;
        }
        free(dirty);
    }
    memcpy(c->L, L, (size_t)tw * th);
    c->ngl = g_ngl;
    c->ser = ++g_cc_ser;
    *ser = c->ser;
    n_composed++; n_found += (uint64_t)hits;
    return g_sheet[sl].n ? c->out : NULL;
}

uint32_t *font_hd_compose(uint32_t addr, int tw, int th, int bufw, int psm, int swz, const uint32_t *px, int *texty_out,
                          int rect[4], uint32_t *base_ser, uint32_t *ser) {
    *texty_out = 0;
    if (!g_on || !px || tw < 16 || th < 16 || (psm != 4 && psm != 5) || bufw < tw) return NULL;
    pthread_mutex_lock(&g_mx);
    if (!g_ngl) { pthread_mutex_unlock(&g_mx); *texty_out = 1; return NULL; }   /* look again once glyphs are known */
    const uint32_t stride = psm == 4 ? (uint32_t)bufw / 2 : (uint32_t)bufw;
    const uint8_t *mem = (const uint8_t *)psp_mem_ptr(addr, stride * (uint32_t)th);
    if (!mem) { pthread_mutex_unlock(&g_mx); return NULL; }
    /* the texture as coverage levels */
    uint8_t *L = (uint8_t *)malloc((size_t)tw * th);
    uint64_t *R = (uint64_t *)malloc(sizeof(uint64_t) * (size_t)tw * th);
    uint8_t *done = (uint8_t *)calloc((size_t)tw * th, 1);
    if (!L || !R || !done) { free(L); free(R); free(done); pthread_mutex_unlock(&g_mx); return NULL; }
    if (swz && (stride % 16 || th % 8)) { free(L); free(R); free(done); pthread_mutex_unlock(&g_mx); return NULL; }
    for (int y = 0; y < th; y++) {
        for (int x = 0; x < tw; x++) {
            const size_t bx = psm == 4 ? (size_t)x >> 1 : (size_t)x;
            /* swizzled: 16-byte x 8-row blocks, row by row */
            const size_t off = swz ? (((size_t)y / 8) * (stride / 16) + bx / 16) * 128 + ((size_t)y % 8) * 16 + bx % 16
                                   : (size_t)y * stride + bx;
            const uint8_t b = mem[off];
            L[(size_t)y * tw + x] = psm == 4 ? (uint8_t)((b >> ((x & 1) * 4)) & 0xF) : (uint8_t)((b + 8) / 17);
        }
    }
    /* each level's colour in this texture, from its palette as decoded */
    uint32_t lut[16];
    int known[16] = { 0 }, top = 0;
    for (size_t i = 0; i < (size_t)tw * th; i++) if (!known[L[i]]) { known[L[i]] = 1; lut[L[i]] = px[i]; if (L[i] > top) top = L[i]; }
    /* only text: every level the same colour, more opaque as the level rises */
    int texty = top >= 3 && known[0], nk = 0;
    uint32_t prev_a = 0;
    for (int l = 1; l < 16 && texty; l++) {
        if (!known[l]) continue;
        nk++;
        const uint32_t a = lut[l] >> 24;
        if (a < prev_a) texty = 0;
        prev_a = a;
        for (int sh = 0; sh < 24 && texty; sh += 8) {
            const int d = (int)((lut[l] >> sh) & 0xFF) - (int)((lut[top] >> sh) & 0xFF);
            if (d > 24 || d < -24) texty = 0;
        }
    }
    if (nk < 3) texty = 0;
    *texty_out = texty;
    {
        static int logged;
        if (logged < 40) {
            logged++;
            fprintf(stderr, "font: candidate 0x%08X %dx%d psm %d bufw %d top %d levels %d text %d; lut1 %08x lut%d %08x\n",
                    addr, tw, th, psm, bufw, top, nk, texty, known[1] ? lut[1] : 0, top, lut[top]);
        }
    }
    uint32_t *out = NULL;
    rect[0] = rect[1] = rect[2] = rect[3] = 0;
    *base_ser = *ser = 0;
    if (texty && g_have_user) {
        for (int l = 1; l < 16; l++) {
            if (known[l]) continue;
            const uint32_t t = lut[top], a = (uint32_t)((((t >> 24) & 0xFF) * (uint32_t)l + (uint32_t)top / 2) / (uint32_t)top);
            lut[l] = (t & 0x00FFFFFFu) | ((a > 255 ? 255 : a) << 24);
        }
        out = sheet_update(addr, tw, th, psm, px, L, R, done, lut, rect, base_ser, ser);
    }
    free(L); free(R); free(done);
    pthread_mutex_unlock(&g_mx);
    return out;
}

void font_hd_report(void *file) {
    FILE *out = (FILE *)file;
    if (!n_glyphs && !n_missing) return;
    fprintf(out, "  HD text            %llu glyphs learned, %llu without a font glyph, %llu textures composed, %llu glyphs placed\n",
            (unsigned long long)n_glyphs, (unsigned long long)n_missing, (unsigned long long)n_composed, (unsigned long long)n_found);
}
