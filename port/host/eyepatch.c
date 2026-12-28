/* Eyepatch over any race's ears (Interface setting "Eyepatch").
 *
 * In the game the Deuman eyepatch is a part in the "ear" slot, so wearing it means having no ears or ear accessory
 * of one's own. Here the game keeps loading and drawing the character's own ears, and right after that draw the
 * renderer draws the eyepatch too: the same matrices and lights (both models sit in the head's space), its own
 * picture. Nothing in the save changes; the style is a setting.
 *
 * <base>/eyepatch/eyepatch.bin (made from the disc by tools, not part of the build): the 16 styles for each sex
 * (vertices as floats: u, v, normal, position; triangles; a 32x16 picture), then two tables, part id -> the data
 * hash of that part's picture for faces, and part id -> the hash of the model's vertex bytes for ears. Ears drawn
 * with a head sheet that holds the picture of the player's face (compose.c knows what each sheet was built from:
 * needs HD UI), and whose model is the player's ear part, are the player's. */
#include "eyepatch.h"
#include <psprecomp/mem.h>
#include <psprecomp/cpu.h>
#include <math.h>
#include <stdio.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>

extern const char *psp2i_base_dir(void);
extern int compose_sheet_any(uint32_t addr, int (*is)(uint32_t));

typedef struct { uint32_t nv, ni; float *v; uint16_t *i; uint8_t art[32 * 16 * 4]; } style;
static style g_st[2][16];
#include "eyepatch_tables.h"
static const uint32_t (*g_face)[2], (*g_ear)[2];
static uint32_t g_nface, g_near;

/* The data files: next to the saves (<base>/eyepatch/), else in the HD pack (<pack>/hdui/eyepatch/), where they ship. */
extern const char *texpack_dir(void);
static FILE *open_data(const char *name, char *p, size_t n) {
    snprintf(p, n, "%s/eyepatch/%s", psp2i_base_dir(), name);
    FILE *f = fopen(p, "rb");
    if (!f && texpack_dir()[0]) { snprintf(p, n, "%s/hdui/eyepatch/%s", texpack_dir(), name); f = fopen(p, "rb"); }
    return f;
}
static int g_loaded, g_frame;

static void load(void) {
    g_loaded = -1;
    char p[2600];
    FILE *f = open_data("eyepatch.bin", p, sizeof p);
    if (!f) { fprintf(stderr, "eyepatch: no eyepatch.bin (it comes with the HD pack: %s)\n", p); return; }
    uint32_t h[5];
    if (fread(h, 4, 5, f) != 5 || memcmp(h, "P2EP", 4) || (h[1] != 2 && h[1] != 3) || h[2] > 32 || h[3] > 60000 || h[4] > 6000) { fclose(f); fprintf(stderr, "eyepatch: %s is not an eyepatch file\n", p); return; }
    int ok = 1, n = 0;
    for (uint32_t k = 0; k < h[2] && ok; k++) {
        uint32_t r[4];
        if (fread(r, 4, 4, f) != 4 || r[0] > 1 || r[1] > 15 || !r[2] || r[2] > 2000 || !r[3] || r[3] > 6000 || r[3] % 3) { ok = 0; break; }
        style *s = &g_st[r[0]][r[1]];
        s->v = (float *)malloc((size_t)r[2] * 32); s->i = (uint16_t *)malloc((size_t)r[3] * 2 + 2);
        if (!s->v || !s->i || fread(s->v, 32, r[2], f) != r[2] || fread(s->i, 2, r[3] + (r[3] & 1), f) != r[3] + (r[3] & 1) ||
            fread(s->art, 1, sizeof s->art, f) != sizeof s->art) { ok = 0; break; }
        for (uint32_t j = 0; j < r[3]; j++) if (s->i[j] >= r[2]) ok = 0;
        s->nv = r[2]; s->ni = r[3]; n++;
    }
    /* version 3 holds the shapes only: the tables are the app's own (eyepatch_tables.h) */
    g_face = EYEP_FACE; g_nface = sizeof EYEP_FACE / sizeof EYEP_FACE[0]; g_ear = EYEP_EAR; g_near = sizeof EYEP_EAR / sizeof EYEP_EAR[0];
    if (ok && n) g_loaded = 1;
    fclose(f);
    fprintf(stderr, "eyepatch: %s: %d styles, %u face and %u ear pictures known%s\n", p, n, g_nface, g_near, g_loaded == 1 ? "" : " (file cut short: not used)");
}
void eyepatch_part_load(uint32_t id, uint32_t obj) { (void)id; (void)obj; }

/* Who wears one: a character is known by its race and its face, hair and ear parts. */
/* style: what is saved in the character itself (everyone who draws that character can read it).
   now: what is drawn here; a pick that has not been saved yet is only this, and is gone when the game closes. */
typedef struct { uint32_t race, face, hair, ear, style, now; } who;
#define MAX_WHO 64
static who g_who[MAX_WHO];
static volatile int g_nwho, g_nworn;
static int g_who_loaded, g_bound = -1;
static uint32_t g_live[7];   /* the character being played: race, then upper, lower, shoes, ear, face, hair */
static int g_live_ok;

static void who_path(char *p, size_t n) { snprintf(p, n, "%s/eyepatch/characters.txt", psp2i_base_dir()); }
static void who_count(void) { int n = 0; for (int k = 0; k < g_nwho; k++) n += g_who[k].now != 0; g_nworn = n; }
static void who_load(void) {
    g_who_loaded = 1;
    char p[1200]; who_path(p, sizeof p);
    FILE *f = fopen(p, "r");
    if (!f) return;
    char l[200]; int n = 0;
    while (n < MAX_WHO && fgets(l, sizeof l, f)) {
        who w;
        if (l[0] != '#' && sscanf(l, "%x %x %x %x %u", &w.race, &w.face, &w.hair, &w.ear, &w.style) == 5 && w.style <= 16) { w.now = w.style; g_who[n++] = w; }
    }
    fclose(f);
    g_nwho = n; who_count();
    fprintf(stderr, "eyepatch: %d characters in %s, %d wear one\n", n, p, g_nworn);
}
static void who_save(void) {
    char p[1200];
    snprintf(p, sizeof p, "%s/eyepatch", psp2i_base_dir()); mkdir(p, 0775);   /* a fresh install has no such folder yet */
    who_path(p, sizeof p);
    FILE *f = fopen(p, "w");
    if (!f) { fprintf(stderr, "eyepatch: cannot write %s\n", p); return; }
    fprintf(f, "# eyepatch style of each character: race, face part, hair part, ear part (hex), style 0-16\n");
    for (int k = 0; k < g_nwho; k++) fprintf(f, "%X %08X %08X %08X %u\n", g_who[k].race, g_who[k].face, g_who[k].hair, g_who[k].ear, g_who[k].style);
    fclose(f);
    who_count();
}
static int who_find(const uint32_t *v) {
    for (int k = 0; k < g_nwho; k++) if (g_who[k].race == v[0] && g_who[k].ear == v[4] && g_who[k].face == v[5] && g_who[k].hair == v[6]) return k;
    return -1;
}
/* twice a second: who is being played. A change of face, hair or ears with the same clothes is the salon, and the
   style follows the character; anything else is another character. */
/* Where the style lives in the character: the last byte of the look block (the six parts and the colours that
   follow them, 0x60 bytes at record + 8). The block ends in two "none" entries, FF FF 00 00; the last byte of the
   second one is 0 in every character and default look seen. Only written when the entry looks exactly like that. */
#define REC_STYLE 0x67u
static uint32_t rec_addr(void) {
    const uint32_t blk = psp_read32(0x08ED5010u);
    return blk >= 0x08800000u && blk < 0x09FF0000u ? blk + 0x4A0u : 0;
}
/* The character's own ear part is itself an eyepatch (a Deuman's usual choice): a second one over it makes no sense.
   A Deuman with ordinary ears (after a race change) is treated like everyone else. */
static int ear_is_patch(uint32_t ear) { const uint32_t n = (ear >> 8) & 0xFFFu; return n >= 0x15Eu && n <= 0x16Du; }
static int rec_style(void) {      /* -1: this record does not look as expected, leave it alone */
    const uint32_t rec = rec_addr();
    if (!rec || psp_read8(rec + 0x64u) != 0xFF || psp_read8(rec + 0x65u) != 0xFF || psp_read8(rec + 0x66u) != 0) return -1;
    const unsigned b = psp_read8(rec + REC_STYLE);
    return b <= 16 ? (int)b : -1;
}
/* The salon (and whatever else the game treats as it): the game's own answer, function 08A0F914. */
static int in_salon(void) {
    const uint32_t o = psp_read32(0x08ED5290u);
    return o >= 0x08800000u && o < 0x09FF0000u && psp_read8(o + 68u) != 0;
}
static int g_pick = -1;      /* tried on in the salon and not saved: -1 nothing, 0 take it off, 1-16 a style */
/* The game keeps more copies of a character's look than the record: the character on screen has one, and so do the
   blocks it saves from. It looks as if some of them are written back over the record later: the style was in the save
   file, and gone after the next save. So the style goes into every copy: each place in memory that holds this record's
   look, byte for byte up to the two "none" entries. Returns how many were found. */
static int look_copies(uint32_t rec, int style, const char *why) {
    const uint32_t LO = 0x08800000u, N = 0x01800000u;
    const uint8_t *ram = (const uint8_t *)psp_mem_ptr(LO, N);
    if (!ram || rec < LO + 8u || rec + 0x68u > LO + N) return 0;
    uint8_t key[0x5C];
    memcpy(key, ram + (rec + 8u - LO), sizeof key);
    int n = 0;
    char said[400]; size_t sl = 0; said[0] = 0;
    for (uint32_t o = 0; o + 0x60u <= N; o += 4) {
        if (memcmp(ram + o, key, 8) || memcmp(ram + o, key, sizeof key)) continue;
        const uint8_t *e = ram + o + 0x5Cu;
        if (e[0] != 0xFF || e[1] != 0xFF || e[2] != 0 || e[3] > 16) continue;
        if (sl + 24 < sizeof said) sl += (size_t)snprintf(said + sl, sizeof said - sl, " %08X had %u,", LO + o, e[3]);
        if (e[3] != (uint8_t)style) psp_write8(LO + o + 0x5Fu, (uint8_t)style);
        n++;
    }
    fprintf(stderr, "eyepatch: %s: style %d set in %d copies of this character's look:%s record at %08X\n", why, style, n, said, rec + 8u);
    return n;
}
static int g_want;           /* the style this character should carry (saved here, or read from its record): 0 none */
static void who_now(void) {
    for (int k = 0; k < g_nwho; k++) g_who[k].now = g_who[k].style;
    if (g_bound >= 0 && g_pick >= 0) g_who[g_bound].now = (uint32_t)g_pick;
    who_count();
}
/* twice a second: who is being played, and what its record says. The record is what counts; the list file only
   remembers it for the screens that draw a character without loading it. */
static void who_tick(void) {
    if (!g_who_loaded) who_load();
    static int salon_was = -1;
    const int salon = in_salon();
    if (salon != salon_was) { fprintf(stderr, "eyepatch: %s the salon\n", salon ? "in" : "not in"); salon_was = salon; }
    uint32_t v[7]; int ok = 0;
    const uint32_t rec = rec_addr();
    if (rec) {
        v[0] = psp_read8(rec);
        for (int k = 0; k < 6; k++) v[1 + k] = psp_read32(rec + 8u + 4u * (uint32_t)k);
        ok = v[0] <= 4u && ((v[4] >> 24) & 15u) == 3u && ((v[5] >> 24) & 15u) == 4u && ((v[6] >> 24) & 15u) == 5u;
    }
    if (!ok) { g_live_ok = 0; g_bound = -1; g_pick = -1; who_now(); return; }
    const int same = g_live_ok && !memcmp(v, g_live, sizeof v);
    const int look = !same && g_live_ok && g_bound >= 0 && salon && !memcmp(v, g_live, 4 * sizeof v[0]);   /* new face, hair or ears in the salon */
    memcpy(g_live, v, sizeof v); g_live_ok = 1;
    if (look) { who *w = &g_who[g_bound]; w->ear = v[4]; w->face = v[5]; w->hair = v[6]; who_save(); }
    else if (!same) { g_bound = who_find(v); g_pick = -1; g_want = 0; }
    if (!salon && g_pick >= 0) { g_pick = -1; fprintf(stderr, "eyepatch: left the salon without saving: the style tried on is dropped\n"); }
    int in_rec = ear_is_patch(v[4]) ? -1 : rec_style();
    if (in_rec > 0) g_want = in_rec;
    else if (in_rec == 0 && g_want > 0) {      /* the game wrote this character's look again from a copy without it */
        fprintf(stderr, "eyepatch: this character's record lost style %d (%s the salon)\n", g_want, salon ? "in" : "not in");
        psp_write8(rec + REC_STYLE, (uint8_t)g_want);
        look_copies(rec, g_want, "put back");
        in_rec = rec_style();
    }
    static int told = -2;
    if (!same || in_rec != told) { fprintf(stderr, "eyepatch: this character's record carries style %d\n", in_rec); told = in_rec; }
    if (in_rec >= 0) {
        if (g_bound < 0 && (in_rec > 0 || g_pick >= 0) && g_nwho < MAX_WHO) { g_who[g_nwho] = (who){ v[0], v[5], v[6], v[4], 0, 0 }; g_bound = g_nwho; g_nwho = g_nwho + 1; }
        if (g_bound >= 0 && g_who[g_bound].style != (uint32_t)in_rec) { g_who[g_bound].style = (uint32_t)in_rec; who_save(); }
    }
    who_now();
}
void eyepatch_frame(void) {
    /* every frame: a style the record should carry and does not is put back at once, before a save can take it */
    const int lost = g_want > 0 && g_live_ok && rec_style() == 0;
    if (g_frame++ % 30 == 0 || lost) who_tick();
}
int eyepatch_own(void) { return g_live_ok && ear_is_patch(g_live[4]); }
int eyepatch_can_pick(void) { return g_live_ok && !ear_is_patch(g_live[4]) && in_salon() && rec_style() >= 0; }
int eyepatch_saved_style(void) { return g_live_ok && g_bound >= 0 ? (int)g_who[g_bound].style : 0; }
int eyepatch_pick(void) { return g_pick < 0 ? 0 : g_pick == 0 ? 17 : g_pick; }
void eyepatch_set_pick(int p) {       /* 0 nothing, 1-16 a style, 17 take the saved one off */
    if (!eyepatch_can_pick()) return;
    g_pick = p <= 0 || p > 17 ? -1 : p == 17 ? 0 : p;
    if (g_pick == 0 && !eyepatch_saved_style()) g_pick = -1;      /* nothing saved: nothing to take off */
    if (g_bound < 0 && g_pick > 0 && g_nwho < MAX_WHO) {
        g_who[g_nwho] = (who){ g_live[0], g_live[5], g_live[6], g_live[4], 0, 0 };
        g_bound = g_nwho; g_nwho = g_nwho + 1;
    }
    who_now();
}
/* Writes the style tried on into the character's own record; the picker then goes back to nothing, so what shows
   from here on is only what the record says. 1 = written. */
int eyepatch_save(void) {
    if (!eyepatch_can_pick() || g_bound < 0 || g_pick < 0) return 0;
    const uint32_t rec = rec_addr();
    const int was = rec_style();
    if (!rec || was < 0) { fprintf(stderr, "eyepatch: not saved: the end of this character's look is not the usual FF FF 00 xx\n"); return 0; }
    psp_write8(rec + REC_STYLE, (uint8_t)g_pick);
    fprintf(stderr, "eyepatch: style %d written into the character's record at %08X (was %d); the game's next save keeps it\n", g_pick, rec + REC_STYLE, was);
    g_want = g_pick;
    look_copies(rec, g_pick, "saved");
    g_who[g_bound].style = (uint32_t)g_pick;
    g_pick = -1;
    who_save();
    who_now();
    return 1;
}

static uint32_t g_pface;
static int in_table(const uint32_t (*t)[2], uint32_t n, uint32_t id, uint32_t hash) {
    for (uint32_t k = 0; k < n; k++) if (t[k][0] == id && t[k][1] == hash) return 1;
    return 0;
}
static int is_pface(uint32_t h) { return in_table(g_face, g_nface, g_pface & 0x0FFFFFFFu, h); }

/* The vertex list a draw comes from: its header points at the vertices. From it, the size the game gives the model
   (a float in the header) and a hash of the list's vertex bytes, which says which ear model this is. */
typedef struct { uint32_t a; float s; uint32_t h; int f; } vlist;
static const vlist *list_of(uint32_t a0, uint32_t stride) {
    static vlist c[8];
    static int nc;
    vlist *o = NULL;
    for (int k = 0; k < 8; k++) if (c[k].a == a0) o = &c[k];
    if (o && g_frame - o->f < 60) return o;   /* read again now and then: another model can load at the same place */
    if (!o) { o = &c[nc]; nc = (nc + 1) & 7; }
    o->a = a0; o->s = 0.0f; o->h = 0; o->f = g_frame;
    const uint32_t lo = (a0 > 0x08810000u ? a0 - 0x10000u : 0x08800000u) & ~3u, hi = a0 + 0x10000u < 0x09FFFF00u ? a0 + 0x10000u : 0x09FFFF00u;
    const uint32_t *w = (const uint32_t *)psp_mem_ptr(lo, hi - lo);
    if (w) for (uint32_t k = 5; k + 7 < (hi - lo) / 4; k++) {
        const uint32_t pdat = w[k];
        if (pdat > a0 || pdat + 0x8000u <= a0 || pdat < 0x08800000u) continue;
        const uint32_t sz = (w[k - 2] >> 8) & 0xFFu, cnt = w[k + 3];
        float sc; memcpy(&sc, &w[k + 6], 4);
        if (sz != stride || !cnt || cnt > 4096u || a0 >= pdat + cnt * stride || !(sc > 0.01f && sc < 100.0f)) continue;
        const uint8_t *v = (const uint8_t *)psp_mem_ptr(pdat, cnt * stride);
        if (!v) continue;
        uint32_t h = 2166136261u;
        for (uint32_t j = 0; j < cnt * stride; j++) h = (h ^ v[j]) * 16777619u;
        o->s = sc; o->h = h; break;
    }
    return o;
}

/* HD art, optional: <base>/eyepatch/eyepatch_hd.bin = 'P2EH', u32 1, u32 n, u32 w, u32 h, then n * (u32 sex, u32 style,
   w*h RGBA): the same pictures redrawn larger (w = 32k, h = 16k). */
static uint8_t *g_hd[2][16];
static int g_hdw, g_hdh, g_hd_loaded;
static void load_hd(void) {
    g_hd_loaded = 1;
    char p[2600];
    FILE *f = open_data("eyepatch_hd.bin", p, sizeof p);
    if (!f) return;
    uint32_t h[5]; int n = 0;
    if (fread(h, 4, 5, f) == 5 && !memcmp(h, "P2EH", 4) && h[1] == 1 && h[2] <= 32 && h[3] >= 32 && h[3] <= 512 && h[3] == 2 * h[4]) {
        g_hdw = (int)h[3]; g_hdh = (int)h[4];
        for (uint32_t k = 0; k < h[2]; k++) {
            uint32_t r[2];
            if (fread(r, 4, 2, f) != 2 || r[0] > 1 || r[1] > 15) break;
            uint8_t *px = (uint8_t *)malloc((size_t)g_hdw * g_hdh * 4);
            if (!px || fread(px, 4, (size_t)g_hdw * g_hdh, f) != (size_t)g_hdw * g_hdh) { free(px); break; }
            free(g_hd[r[0]][r[1]]); g_hd[r[0]][r[1]] = px; n++;
        }
    }
    fclose(f);
    fprintf(stderr, "eyepatch: %s: %d HD pictures, %dx%d\n", p, n, g_hdw, g_hdh);
}

static uint8_t *g_art;
static uint64_t g_art_key;
static int g_art_w, g_art_h;
const uint8_t *eyepatch_art(uint64_t key, int *w, int *h) {
    if ((key & ~0xFFull) != EYEPATCH_TEX_KEY) return NULL;
    const unsigned sex = (unsigned)(key >> 4) & 1u, st = (unsigned)key & 15u;
    if (g_art_key != key || !g_art) {
        if (!g_hd_loaded) load_hd();
        const uint8_t *src = g_hd[sex][st] ? g_hd[sex][st] : g_st[sex][st].art;
        const int aw = g_hd[sex][st] ? g_hdw : 32, ah = aw / 2, W = aw * 2, H = ah * 4;
        uint8_t *px = (uint8_t *)realloc(g_art, (size_t)W * H * 4);
        if (!px) return NULL;
        g_art = px; g_art_key = key; g_art_w = W; g_art_h = H;
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {   /* the art's own edge colours around it, so soft filtering does not pull in black */
            const int ax = x < aw ? 0 : x - aw, ay = y < ah ? 0 : y >= 2 * ah ? ah - 1 : y - ah;
            memcpy(g_art + 4 * ((size_t)y * W + x), src + 4 * ((size_t)ay * aw + ax), 4);
        }
    }
    *w = g_art_w; *h = g_art_h;
    return g_art;
}

int eyepatch_overlay(const psp_gpu_state *st, const psp_gpu_tl *tl, psp_gpu_state *st2, psp_gpu_tl *tl2) {
    if (!g_nworn) return 0;
    if (!g_loaded) load();
    if (g_loaded != 1 || !st->tex || st->through || st->tex_psm != 5 || tl->nverts > 600u) return 0;
    const int32_t *i0 = tl->i + 4 * PSP_TL_I_LAYOUT0, *i1 = tl->i + 4 * PSP_TL_I_LAYOUT1, *i2 = tl->i + 4 * PSP_TL_I_LAYOUT2;
    const uint32_t stride = (uint32_t)i0[0], mis = (uint32_t)i0[1], vt = (uint32_t)i0[2];
    if (i1[0] >= 0 || i1[1] < 0 || !stride || ((vt >> 7) & 3u) != 2u) return 0;   /* a rigid model with 16-bit positions and a picture */
    if (st->tex_w != 64u || st->tex_h != 64u) return 0;                            /* head sheets are 64x64 */
    const uint8_t *ram = (const uint8_t *)psp_mem_ptr(0x08800000u, 0x01800000u);
    if (!ram || tl->vdata < ram || tl->vdata >= ram + 0x01800000u) return 0;
    const uint32_t a0 = 0x08800000u + (uint32_t)(tl->vdata - ram) + mis;
    const float *uvs = tl->u + 4 * PSP_TL_U_UV;
    if (uvs[0] == 0.0f || uvs[1] == 0.0f) return 0;

    /* is this draw the player's ears? Asked again twice a second for each (sheet, model) pair */
    static struct { uint32_t addr, a0; int frame, yes, checked, n, style, sex; uint32_t view[4]; float sc; } seen[32];
    static int ns;
    int k = -1;
    for (int j = 0; j < 32; j++) if (seen[j].addr == st->tex_addr && seen[j].a0 == a0) k = j;
    if (k < 0) { k = ns; ns = (ns + 1) & 31; seen[k].addr = st->tex_addr; seen[k].a0 = a0; seen[k].frame = -1; seen[k].checked = -1000; seen[k].n = 0; seen[k].yes = 0; }
    if (g_frame - seen[k].checked > 30) {
        seen[k].checked = g_frame;
        seen[k].yes = 0;
        const vlist *l = NULL;
        for (int j = 0; j < g_nwho && !seen[k].yes; j++) {
            const who w = g_who[j];
            const uint32_t num = (w.ear >> 8) & 0xFFFu;
            if (!w.now || ear_is_patch(w.ear)) continue;
            if ((w.ear & 0x0F000000u) == 0x03000000u && num >= 0x15Eu && num <= 0x16Du) continue;   /* the eyepatch as the ear part itself */
            g_pface = w.face;
            if (!compose_sheet_any(st->tex_addr, is_pface)) continue;
            if (!l) l = list_of(a0, stride);
            if (!(l->s > 0.0f) || !in_table(g_ear, g_near, w.ear & 0x0FFFFFFFu, l->h)) continue;
            seen[k].yes = 1; seen[k].sc = l->s; seen[k].style = (int)w.now; seen[k].sex = (int)(w.ear >> 20) & 1;
            static int told;
            if (told < 8) { told++; fprintf(stderr, "eyepatch: ears of a character that wears style %u on sheet %08X (model %08X, size %.2f)\n", w.now, st->tex_addr, l->h, l->s); }
        }
    }
    if (!seen[k].yes) return 0;
    /* once for each head in each view of a frame: ears drawn in two pieces get one eyepatch, a second view its own */
    uint32_t vh = 2166136261u;
    { const uint8_t *m = (const uint8_t *)tl->u; for (int j = 0; j < 40 * 4; j++) vh = (vh ^ m[j]) * 16777619u; }
    if (seen[k].frame != g_frame) seen[k].n = 0;
    for (int j = 0; j < seen[k].n; j++) if (seen[k].view[j] == vh) return 0;
    if (seen[k].n >= 4) return 0;
    const float sc = seen[k].sc;
    static int said;
    const int sty = seen[k].style, sex = seen[k].sex;
    const style *s = &g_st[sex][sty - 1];
    if (!s->nv) return 0;
    seen[k].frame = g_frame; seen[k].view[seen[k].n++] = vh;

    static float vb[2000 * 8];
    static uint32_t ib[6000];
    static int32_t I[PSP_TL_NI * 4];
    /* The eyepatch was shaped on a Deuman's face: on other faces the forehead stands a little proud of the strap
       and cuts it into pieces (measured: up to 0.02 of the model's units on a human face). Each point is drawn a
       touch nearer the camera, so skin that close loses to it; what sinks deeper, the strap's ends, stays hidden. */
    float cam[3]; int have_cam = 0;
    {
        const float *W = tl->u + 4 * PSP_TL_U_WORLD, *V = tl->u + 4 * PSP_TL_U_VIEW;
        float A[3][3], T[3];
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) A[r][c] = V[4 * r] * W[c] + V[4 * r + 1] * W[4 + c] + V[4 * r + 2] * W[8 + c];
            T[r] = V[4 * r] * W[3] + V[4 * r + 1] * W[7] + V[4 * r + 2] * W[11] + V[4 * r + 3];
        }
        const float det = A[0][0] * (A[1][1] * A[2][2] - A[1][2] * A[2][1]) - A[0][1] * (A[1][0] * A[2][2] - A[1][2] * A[2][0]) + A[0][2] * (A[1][0] * A[2][1] - A[1][1] * A[2][0]);
        if (fabsf(det) > 1e-12f) {
            float inv[3][3];
            inv[0][0] = (A[1][1] * A[2][2] - A[1][2] * A[2][1]) / det; inv[0][1] = (A[0][2] * A[2][1] - A[0][1] * A[2][2]) / det; inv[0][2] = (A[0][1] * A[1][2] - A[0][2] * A[1][1]) / det;
            inv[1][0] = (A[1][2] * A[2][0] - A[1][0] * A[2][2]) / det; inv[1][1] = (A[0][0] * A[2][2] - A[0][2] * A[2][0]) / det; inv[1][2] = (A[0][2] * A[1][0] - A[0][0] * A[1][2]) / det;
            inv[2][0] = (A[1][0] * A[2][1] - A[1][1] * A[2][0]) / det; inv[2][1] = (A[0][1] * A[2][0] - A[0][0] * A[2][1]) / det; inv[2][2] = (A[0][0] * A[1][1] - A[0][1] * A[1][0]) / det;
            for (int r = 0; r < 3; r++) cam[r] = -(inv[r][0] * T[0] + inv[r][1] * T[1] + inv[r][2] * T[2]);
            have_cam = 1;
        }
    }
    const float pull = 0.07f / sc;
    for (uint32_t j = 0; j < s->nv; j++) {
        const float *a = s->v + 8 * j; float *o = vb + 8 * j;
        o[0] = (a[0] - uvs[2]) / uvs[0]; o[1] = (a[1] - uvs[3]) / uvs[1];
        o[2] = a[2]; o[3] = a[3]; o[4] = a[4];
        o[5] = a[5] / sc; o[6] = a[6] / sc; o[7] = a[7] / sc;
        if (have_cam) {
            const float d[3] = { cam[0] - o[5], cam[1] - o[6], cam[2] - o[7] };
            const float len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            if (len > pull * 4.0f) { o[5] += d[0] / len * pull; o[6] += d[1] / len * pull; o[7] += d[2] / len * pull; }
        }
    }
    for (uint32_t j = 0; j < s->ni; j++) ib[j] = s->i[j];
    memcpy(I, tl->i, sizeof I);
    int32_t *j0 = I + 4 * PSP_TL_I_LAYOUT0, *j1 = I + 4 * PSP_TL_I_LAYOUT1, *j2 = I + 4 * PSP_TL_I_LAYOUT2;
    j0[0] = 32; j0[1] = 0; j0[2] = (int32_t)((vt & ~0xFFFu) | 3u | (3u << 5) | (3u << 7)); j0[3] = 0;
    j1[0] = -1; j1[1] = 0; j1[2] = -1; j1[3] = 8;
    j2[0] = 20; j2[1] = i2[1] & ~PSP_TL_F_SKIN;
    *tl2 = *tl;
    tl2->vdata = (const uint8_t *)vb; tl2->vbytes = s->nv * 32u; tl2->idx = ib; tl2->nidx = (int)s->ni; tl2->nverts = s->nv;
    tl2->i = I; tl2->cull = 0;
    *st2 = *st;
    /* still the head's sheet to everything that asks whose draw this is; only the picture is the eyepatch's own */
    st2->tex_key = EYEPATCH_TEX_KEY | (uint64_t)((unsigned)sex << 4) | (uint64_t)(sty - 1);
    st2->tex_linear = 1;
    st2->blend = 0; st2->atest = 0;
    if (said < 2) { said = 2; fprintf(stderr, "eyepatch: drawn over a character's ears (style %d, %u triangles, ear model size %.2f)\n", sty, s->ni / 3, sc); }
    return 1;
}
