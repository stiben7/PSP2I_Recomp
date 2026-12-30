/* game_kb.h. How the game's text entry works was mapped by rolandhazoto for Plus1 (MIT):
   the per-frame input 0x089A48E8, typing 0x089A52DC, the cursor 0x089A51F8 / 0x089A5160, delete 0x089A5624 and
   OK / cancel 0x089A5E04. The two draw steps, 0x089A4158 and 0x089A4220, are the ones left out here. */
#include "game_kb.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "multi.h"
#include "psprecomp/cpu.h"
#include "psprecomp/dispatch.h"
#include "psprecomp/hle.h"
#include "psprecomp/mem.h"

#define FN_INPUT   0x089A48E8u
#define FN_DRAW1   0x089A4158u
#define FN_DRAW2   0x089A4220u
#define FN_TYPE    0x089A52DCu
#define FN_LEFT    0x089A51F8u
#define FN_RIGHT   0x089A5160u
#define FN_DELETE  0x089A5624u
#define FN_COMMIT  0x089A5D38u   /* ends a pending kana entry, as OK does then */
#define FN_FINISH  0x089A5E04u
#define FN_CHAT_READY 0x08B83E84u  /* the game sends at most one chat line a second */
#define CHAT_OBJ   0x08EDA684u

enum { P_START = 0x0008, P_UP = 0x0010, P_RIGHT = 0x0020, P_DOWN = 0x0040, P_LEFT = 0x0080, P_L = 0x0100, P_R = 0x0200,
       P_TRIANGLE = 0x1000, P_CIRCLE = 0x2000, P_CROSS = 0x4000, P_SQUARE = 0x8000, P_L2 = 0x10000, P_R2 = 0x20000 };

/* queued actions, above every character */
enum { Q_BACK = 0x10000, Q_LEFT, Q_RIGHT, Q_OK, Q_CANCEL, Q_BUBBLE };

static SDL_SpinLock g_lock;
static gkb_view g_v;             /* under the lock */
static int g_on, g_set = 1, g_ui;   /* g_on: the setting, where this build can draw it */
static volatile int g_sheet;     /* an emoji sheet is there to draw with */
static uint32_t g_q[64];
static int g_nq;
static uint32_t g_kb;            /* the game's keyboard object */
static int g_seen;               /* vblanks its input may still be missing before it counts as gone */
static int g_closed = 1;
static uint32_t g_prev = ~0u, g_wait, g_rep_bit;
static int g_rep_n, g_hold;
static volatile int g_touch_del, g_no_font;

/* ---- the characters: the ones of the game's own seven pages ---- */

static const uint16_t SYM[] = u"1234567890!?" u".,'\"`@#$%&^_" u"()[]{}<>|\\/~" u"+-*=:;";
static const uint16_t SYM2[] = u"！？＃＄％＆＠￥（）｛｝「」『』" u"＋－＊／＝×～＾＿｜＼＜＞：；※" u"．，’”‘“∞♪←→↑↓" u"○●◎△▲▽▼□■◇◆☆★";
/* rows of 17: read across, as the kana table is said aloud */
static const uint16_t KANA[] = u"あいうえおかきくけこさしすせそぁぃ" u"たちつてとなにぬねのはひふへほぅぇ" u"まみむめもやゆよらりるれろわをんぉ" u"っゃゅょゎ\u309B\u309Cー～…・、。！？♪☆";
/* the game's order (its emoji page): the codes, less 0xEF20 */
static const uint8_t EMOJI[70] = {
    0, 1, 2, 3, 4, 5, 6,  7, 8, 9, 10, 50, 11, 12, 13,  14, 15, 16, 17, 18, 19, 20, 21,  22, 23, 24, 62, 25, 26, 27, 40, 41,
    28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39,  42, 43, 44, 45, 46, 47, 48, 49,  56, 57, 58, 59, 51, 52, 53, 54, 55,
    61, 63, 64,  65, 60, 66, 67, 68, 69 };

/* as the game's text drawing reads them (0x08AD18F0) */
const gkb_ink GKB_INK[GKB_INKS] = {
    { 0xF801, 0xFD, 0x30, 0x30, "Red" },    { 0xF806, 0xD7, 0x64, 0x00, "Orange" }, { 0xF805, 0xFF, 0xFF, 0x00, "Yellow" },
    { 0xF802, 0x49, 0xFB, 0x31, "Green" },  { 0xF80E, 0x00, 0xFF, 0xFF, "Cyan" },   { 0xF803, 0x00, 0x80, 0xFF, "Blue" },
    { 0xF808, 0x80, 0x49, 0xEE, "Violet" }, { 0xF809, 0xBC, 0x49, 0xBC, "Purple" }, { 0xF807, 0xFF, 0xCD, 0xB4, "Peach" },
    { 0xF804, 0x8E, 0x8E, 0x8E, "Grey" },   { 0xF80F, 0x00, 0x00, 0x00, "Black" },  { GKB_INK_NORMAL, 0xFF, 0xFF, 0xFF, "Normal" } };
const gkb_ink *gkb_ink_of(int code) {
    for (int i = 0; i < GKB_INKS; i++) if (GKB_INK[i].code == code) return &GKB_INK[i];
    return NULL;
}
/* The character record keeps 31 characters of a name. The game stops a name by its width on the screen, which the
   codes have none of, so a text with colours is stopped here: 30, and the code that ends the last colour. */
#define INK_MAX 30

static uint16_t wide_of(uint16_t c) {
    if (c == ' ') return 0x3000;
    if (c == '\'') return 0x2019;
    return c > 0x20 && c < 0x7F ? (uint16_t)(c + 0xFEE0) : c;
}

static gkb_key *add(gkb_view *v, int row, int *x, int w, int fn, uint16_t cp) {
    gkb_key *k = &v->key[v->nkeys++];
    *k = (gkb_key){ cp, (uint8_t)fn, (uint8_t)row, (uint16_t)*x, (uint16_t)w };
    *x += w;
    return k;
}
static void letters(gkb_view *v, int row, int *x, const char *s) {
    for (; *s; s++) {
        uint16_t c = (uint16_t)*s;
        if (v->shift && c >= 'a' && c <= 'z') c = (uint16_t)(c - 32);
        add(v, row, x, 1000, GKF_CHAR, v->page == GKB_WIDE ? wide_of(c) : c);
    }
}

static void build(gkb_view *v) {
    int x = 0;
    v->nkeys = 0;
    const int two = v->open == 2;
    if (v->page <= GKB_WIDE) {
        letters(v, 0, &x, "1234567890"); x = 0;
        letters(v, 1, &x, "qwertyuiop"); x = 0;
        letters(v, 2, &x, two ? "asdfghjkl:" : "asdfghjkl'"); x = 0;
        add(v, 3, &x, 1500, GKF_SHIFT, 0);
        letters(v, 3, &x, "zxcvbnm");
        add(v, 3, &x, 1500, GKF_DEL, 0); x = 0;
        if (two) {
            letters(v, 4, &x, "-_.");
            if (!v->last_field) add(v, 4, &x, 3500, GKF_NEXT, 0);
            add(v, 4, &x, 10000 - x, GKF_SEND, 0);
        } else {
            if (v->chat) add(v, 4, &x, 1500, GKF_BUBBLE, 0); else { add(v, 4, &x, 1500, GKF_COLOR, 0); letters(v, 4, &x, "-"); }
            letters(v, 4, &x, ",.");
            add(v, 4, &x, 7000 - x, GKF_SPACE, 0);
            add(v, 4, &x, 1000, GKF_LEFT, 0);
            add(v, 4, &x, 1000, GKF_RIGHT, 0);
            add(v, 4, &x, 1000, GKF_SEND, 0);
        }
        return;
    }
    if (v->page == GKB_COLOR) {
        for (int i = 0; i < GKB_INKS; i++) {
            x = 10000 * (i % 3) / 3;
            add(v, i / 3, &x, 10000 * (i % 3 + 1) / 3 - x, GKF_INK, GKB_INK[i].code);
        }
    }
    const int cols = v->page == GKB_SYM ? 12 : v->page == GKB_SYM2 ? 16 : v->page == GKB_EMOJI ? 18 : 17;
    const uint16_t *s = v->page == GKB_SYM ? SYM : v->page == GKB_SYM2 ? SYM2 : KANA;
    for (int i = 0; v->page == GKB_COLOR ? 0 : v->page == GKB_EMOJI ? i < 70 : s[i] != 0; i++) {
        uint16_t c = v->page == GKB_EMOJI ? (uint16_t)(0xEF20 + EMOJI[i]) : (uint16_t)s[i];
        if (v->page == GKB_KATA && c >= 0x3041 && c <= 0x3093) c = (uint16_t)(c + 0x60);
        const int a = 10000 * (i % cols) / cols, b = 10000 * (i % cols + 1) / cols;
        x = a;
        add(v, i / cols, &x, b - a, GKF_CHAR, c);
    }
    x = 0;
    if (two) {
        add(v, 4, &x, 3000, GKF_DEL, 0);
        if (!v->last_field) add(v, 4, &x, 3500, GKF_NEXT, 0);
        add(v, 4, &x, 10000 - x, GKF_SEND, 0);
        return;
    }
    add(v, 4, &x, 1500, v->chat ? GKF_BUBBLE : GKF_COLOR, 0);
    add(v, 4, &x, 1500, GKF_DEL, 0);
    add(v, 4, &x, 7000 - x, GKF_SPACE, 0);
    add(v, 4, &x, 1000, GKF_LEFT, 0);
    add(v, 4, &x, 1000, GKF_RIGHT, 0);
    add(v, 4, &x, 1000, GKF_SEND, 0);
}

/* The key a direction leads to: the one in the next row most nearly above or below, or the neighbour in the row. */
static int step(const gkb_view *v, int dx, int dy) {
    const gkb_key *k = &v->key[v->sel];
    int best = v->sel, bd = 1 << 30;
    if (dx) {
        for (int i = 0; i < v->nkeys; i++) {
            if (v->key[i].row != k->row || i == v->sel) continue;
            int d = ((int)v->key[i].x - (int)k->x) * dx;
            if (d < 0) d += 20000;   /* round the end of the row */
            if (d < bd) { bd = d; best = i; }
        }
        return best;
    }
    const int row = (k->row + dy + 5) % 5, mid = k->x + k->w / 2;
    for (int i = 0; i < v->nkeys; i++) {
        const gkb_key *o = &v->key[i];
        if (o->row != row) continue;
        const int d = mid < o->x ? o->x - mid : mid >= o->x + o->w ? mid - o->x - o->w + 1 : 0;
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

static void set_page(gkb_view *v, int page) {   /* the chosen place stays */
    const gkb_key was = v->key[v->sel];
    v->page = (page + v->npages) % v->npages;
    if (v->open == 2 && v->page == 1) v->page = GKB_SYM;
    if (v->open == 2 && v->page > GKB_SYM) v->page = GKB_ABC;
    build(v);
    int best = 0, bd = 1 << 30;
    for (int i = 0; i < v->nkeys; i++) {
        const int a = v->key[i].x + v->key[i].w / 2, b = was.x + was.w / 2, d = (a > b ? a - b : b - a) + (v->key[i].row != was.row ? 100000 : 0);
        if (d < bd) { bd = d; best = i; }
    }
    v->sel = best;
}

static int g_ink_back;   /* the page the colours were opened from */
static void start(int open) {
    memset(&g_v, 0, sizeof g_v);
    g_v.open = open;
    g_v.npages = open == 2 ? 3 : GKB_COLOR;   /* one more for names: hook_input */
    g_ink_back = GKB_ABC;
    g_v.chat = open == 1;
    build(&g_v);
    g_v.sel = 14;   /* t: the middle */
    g_prev = ~0u;
    g_rep_bit = 0;
    g_nq = 0;
}

/* ---- doing what a key says (under the lock; what Multi Mode's window needs is handed back) ---- */

static void push(uint32_t a) { if (g_nq < (int)(sizeof g_q / sizeof g_q[0])) g_q[g_nq++] = a; }

enum { M_NONE, M_KEY, M_CLOSE };
typedef struct { int what, ch; } multi_act;

static multi_act act(int fn, int cp) {
    multi_act m = { M_NONE, 0 };
    const int two = g_v.open == 2;
    switch (fn) {
    case GKF_CHAR:
        if (two) { m.what = M_KEY; m.ch = cp; } else push((uint32_t)cp);
        if (g_v.shift == 1) { g_v.shift = 0; build(&g_v); }
        break;
    case GKF_SHIFT:
        if (g_v.page <= GKB_WIDE) { g_v.shift = (g_v.shift + 1) % 3; build(&g_v); }
        break;
    case GKF_DEL:    if (two) { m.what = M_KEY; m.ch = '\b'; } else push(Q_BACK); break;
    case GKF_BUBBLE: if (g_v.chat) push(Q_BUBBLE); break;
    case GKF_COLOR:
        if (two || g_v.chat) break;
        if (g_v.page == GKB_COLOR) set_page(&g_v, g_ink_back);
        else { g_ink_back = g_v.page; set_page(&g_v, GKB_COLOR); }
        break;
    case GKF_INK:    if (!two && !g_v.chat) { push((uint32_t)cp); set_page(&g_v, g_ink_back); } break;
    case GKF_SPACE:  if (!two) push(g_v.page == GKB_WIDE || g_v.page == GKB_SYM2 || g_v.page == GKB_KANA || g_v.page == GKB_KATA ? 0x3000 : ' '); break;
    case GKF_LEFT:   if (!two) push(Q_LEFT); break;
    case GKF_RIGHT:  if (!two) push(Q_RIGHT); break;
    case GKF_SEND:   if (two) { m.what = M_KEY; m.ch = '\r'; } else push(Q_OK); break;
    case GKF_NEXT:   if (two && !g_v.last_field) { m.what = M_KEY; m.ch = '\t'; } break;
    case GKF_PAGE:   if (cp == GKB_COLOR && g_v.page != GKB_COLOR) g_ink_back = g_v.page; set_page(&g_v, cp); break;
    case GKF_CLOSE:  if (two) m.what = M_CLOSE; else push(Q_CANCEL); break;
    default: break;
    }
    return m;
}
static void done(multi_act m) {   /* outside the lock */
    if (m.what == M_CLOSE) { multi_tap_key(MULTI_TAP_DONE); return; }
    if (m.what != M_KEY) return;
    multi_key(m.ch);
    if (m.ch == '\t' && multi_prompt_open() && multi_prompt()->sel >= JP_OK) multi_key('\t');   /* past the last field: the first */
}

/* ---- the game's side ---- */

static int voiced(uint16_t c, int mark) {   /* mark 0: dakuten, 1: handakuten; the character with it, or 0 */
    const int k = c >= 0x30A1 && c <= 0x30F6 ? 0x60 : 0;
    const uint16_t h = (uint16_t)(c - k);
    if (mark == 0) {
        if (k && h == 0x3046) return 0x30F4;   /* u -> vu, katakana only */
        if (h >= 0x304B && h <= 0x3062 && (h & 1)) return h + 1 + k;     /* ka .. chi */
        if (h == 0x3064 || h == 0x3066 || h == 0x3068) return h + 1 + k; /* tsu te to */
    }
    if (h >= 0x306F && h <= 0x307B && (h - 0x306F) % 3 == 0) return h + 1 + mark + k;   /* ha .. ho */
    return 0;
}

/* The game's typing function takes plain letters below 0x80, its own emoticon codes and Shift-JIS codes for
   everything else; the text it keeps is UTF-16. */
static const uint16_t SJ[][2] = {
    { 0x00D7, 0x817E }, { 0x2018, 0x8165 }, { 0x2019, 0x8166 }, { 0x201C, 0x8167 }, { 0x201D, 0x8168 }, { 0x2026, 0x8163 }, { 0x203B, 0x81A6 }, { 0x2190, 0x81A9 }, 
    { 0x2191, 0x81AA }, { 0x2192, 0x81A8 }, { 0x2193, 0x81AB }, { 0x221E, 0x8187 }, { 0x25A0, 0x81A1 }, { 0x25A1, 0x81A0 }, { 0x25B2, 0x81A3 }, { 0x25B3, 0x81A2 }, 
    { 0x25BC, 0x81A5 }, { 0x25BD, 0x81A4 }, { 0x25C6, 0x819F }, { 0x25C7, 0x819E }, { 0x25CB, 0x819B }, { 0x25CE, 0x819D }, { 0x25CF, 0x819C }, { 0x2605, 0x819A }, 
    { 0x2606, 0x8199 }, { 0x266A, 0x81F4 }, { 0x3000, 0x8140 }, { 0x3001, 0x8141 }, { 0x3002, 0x8142 }, { 0x300C, 0x8175 }, { 0x300D, 0x8176 }, { 0x300E, 0x8177 }, 
    { 0x300F, 0x8178 }, { 0x309B, 0x814A }, { 0x309C, 0x814B }, { 0x30FB, 0x8145 }, { 0x30FC, 0x815B }, { 0xFF01, 0x8149 }, { 0xFF02, 0xEEFC }, { 0xFF03, 0x8194 }, 
    { 0xFF04, 0x8190 }, { 0xFF05, 0x8193 }, { 0xFF06, 0x8195 }, { 0xFF07, 0xEEFB }, { 0xFF08, 0x8169 }, { 0xFF09, 0x816A }, { 0xFF0A, 0x8196 }, { 0xFF0B, 0x817B }, 
    { 0xFF0C, 0x8143 }, { 0xFF0D, 0x817C }, { 0xFF0E, 0x8144 }, { 0xFF0F, 0x815E }, { 0xFF1A, 0x8146 }, { 0xFF1B, 0x8147 }, { 0xFF1C, 0x8183 }, { 0xFF1D, 0x8181 }, 
    { 0xFF1E, 0x8184 }, { 0xFF1F, 0x8148 }, { 0xFF20, 0x8197 }, { 0xFF3B, 0x816D }, { 0xFF3C, 0x815F }, { 0xFF3D, 0x816E }, { 0xFF3E, 0x814F }, { 0xFF3F, 0x8151 }, 
    { 0xFF40, 0x814D }, { 0xFF5B, 0x816F }, { 0xFF5C, 0x8162 }, { 0xFF5D, 0x8170 }, { 0xFF5E, 0x8160 }, { 0xFFE5, 0x818F } };
static uint16_t to_game(uint16_t c) {
    if (c < 0x80 || (c >= 0xEF20 && c < 0xEF20 + 70)) return c;
    if (c >= 0x3041 && c <= 0x3093) return (uint16_t)(0x829F + c - 0x3041);
    if (c >= 0x30A1 && c <= 0x30F6) return (uint16_t)(0x8340 + c - 0x30A1 + (c >= 0x30E0));   /* 0x837F is not used */
    if (c >= 0xFF10 && c <= 0xFF19) return (uint16_t)(0x824F + c - 0xFF10);
    if (c >= 0xFF21 && c <= 0xFF3A) return (uint16_t)(0x8260 + c - 0xFF21);
    if (c >= 0xFF41 && c <= 0xFF5A) return (uint16_t)(0x8281 + c - 0xFF41);
    for (size_t i = 0; i < sizeof SJ / sizeof SJ[0]; i++) if (SJ[i][0] == c) return SJ[i][1];
    return 0;
}
static void commit(uint32_t kb) {   /* anything still waiting for the kanji step stays as it is */
    if (psp_read8(kb + 324) || psp_read32(kb + 336)) psp_call_guest(FN_COMMIT, kb, 0, 0);
}
static int text_len(uint32_t t, int *inks) {
    int n = 0;
    *inks = 0;
    for (uint16_t c; n < 250 && (c = psp_read16(t + 2u * (uint32_t)n)) != 0; n++) if (gkb_ink_of(c)) ++*inks;
    return n;
}
/* A colour goes in at the cursor, straight into the text: the typing function would take the code for Shift-JIS. */
static void type_ink(uint32_t kb, uint16_t c) {
    commit(kb);
    const uint32_t t = psp_read32(kb + 300), at = psp_read32(kb + 328);
    int inks;
    const uint32_t n = t ? (uint32_t)text_len(t, &inks) : 0;
    if (!t || at > n) return;
    if (at && gkb_ink_of(psp_read16(t + 2 * (at - 1)))) { psp_write16(t + 2 * (at - 1), c); return; }   /* another choice */
    if (n >= INK_MAX) return;
    for (uint32_t i = n + 1; i > at; i--) psp_write16(t + 2 * i, psp_read16(t + 2 * (i - 1)));
    psp_write16(t + 2 * at, c);
    psp_write32(kb + 328, at + 1);
}
/* Before OK: colours that colour nothing go, and the last one ends with the name, not in the text the game puts after it. */
static void end_ink(uint32_t kb) {
    const uint32_t t = psp_read32(kb + 300);
    int inks, on = 0;
    if (!t) return;
    int n = text_len(t, &inks);
    if (!inks) return;
    while (n && gkb_ink_of(psp_read16(t + 2u * (uint32_t)(n - 1)))) psp_write16(t + 2u * (uint32_t)--n, 0);
    for (int i = 0; i < n; i++) { const uint16_t c = psp_read16(t + 2u * (uint32_t)i); if (gkb_ink_of(c)) on = c != GKB_INK_NORMAL; }
    if (on) { psp_write16(t + 2u * (uint32_t)n, GKB_INK_NORMAL); psp_write16(t + 2u * (uint32_t)(n + 1), 0); n++; }
    if (psp_read32(kb + 328) > (uint32_t)n) psp_write32(kb + 328, (uint32_t)n);
}
static void type_char(uint32_t kb, uint16_t c) {
    const uint16_t g = to_game(c);
    if (!g) return;
    if (psp_read32(kb + 256) != 1 && psp_read32(kb + 300)) {
        int inks;
        if (text_len(psp_read32(kb + 300), &inks) >= INK_MAX && inks) return;
    }
    const uint8_t convert = psp_read8(kb + 325);   /* 1: kana wait for the kanji step, which ours has not */
    psp_write8(kb + 325, 0);
    psp_call_guest(FN_TYPE, kb, g, 0);
    psp_write8(kb + 325, convert);
    commit(kb);
}
static int back(uint32_t kb) {
    if (psp_call_guest(FN_LEFT, kb, 0, 0) != 1) return 0;
    psp_call_guest(FN_DELETE, kb, 0, 0);
    return 1;
}

static void hook_finish(void (*original)(void)) {
    const uint32_t kb = psp_cpu.r[4];
    /* an OK with kana pending only commits them, and the chat keyboard stays for the next line */
    const int closes = kb && ((psp_cpu.r[5] & 0xFF) != 1 || (!psp_read32(kb + 336) && psp_read32(kb + 256) != 1));
    original();
    if (closes && kb == g_kb) g_closed = 1;
}

static void hook_input(void (*original)(void)) {
    const uint32_t kb = psp_cpu.r[4];
    if (!g_on) { original(); return; }
    static int color_test = -1;   /* a test: colours in the chat line too, where the game shows the text at once */
    if (color_test < 0) color_test = getenv("PSP2I_KBD_COLOR") != NULL;
    const int chat = psp_read32(kb + 256) == 1 && !color_test;
    uint32_t q[64];
    int n;
    SDL_LockSpinlock(&g_lock);
    const int fresh = kb != g_kb || g_closed || g_v.open != 1;
    if (fresh && g_v.open != 2) {
        if (kb == g_kb && !g_closed && g_v.nkeys && g_v.npages > 3) { g_v.open = 1; g_prev = ~0u; }   /* only a hitch of the game: the page stays */
        else start(1);
    }
    if (g_v.open == 1) {
        const int pages = chat ? GKB_COLOR : GKB_PAGES;
        if (g_v.chat != chat || g_v.npages != pages) {
            g_v.chat = chat; g_v.npages = pages;
            if (g_v.page >= pages) g_v.page = GKB_ABC;
            build(&g_v);
            if (g_v.sel >= g_v.nkeys) g_v.sel = 0;
        }
    }
    n = g_nq; memcpy(q, g_q, sizeof q[0] * (size_t)n); g_nq = 0;
    g_kb = kb; g_closed = 0; g_seen = 14;
    SDL_UnlockSpinlock(&g_lock);
    if (fresh) fprintf(stderr, "keyboard: ours is open over the game's (mode %u, %u characters)\n", psp_read32(kb + 256), psp_read32(kb + 276));
    int finished = 0;
    for (int i = 0; i < n; i++) {
        const uint32_t a = q[i];
        if (a == Q_OK) {
            commit(kb);
            if (chat) {
                if (!psp_read16(psp_read32(kb + 300))) continue;   /* nothing to say */
                const uint32_t obj = psp_read32(CHAT_OBJ);
                if (obj && !psp_call_guest(FN_CHAT_READY, obj, 0, 0) && g_hold++ < 90) {   /* wait, or the game drops the line */
                    SDL_LockSpinlock(&g_lock);
                    int k = n - i;
                    if (k + g_nq > 64) k = 64 - g_nq;
                    memmove(g_q + k, g_q, sizeof g_q[0] * (size_t)g_nq);
                    memcpy(g_q, q + i, sizeof q[0] * (size_t)k);
                    g_nq += k;
                    SDL_UnlockSpinlock(&g_lock);
                    break;
                }
            }
            g_hold = 0;
            if (!chat) end_ink(kb);
            psp_call_guest(FN_FINISH, kb, 1, 0);
            if (!chat) { finished = 1; break; }
        } else if (a == Q_CANCEL) {
            psp_call_guest(FN_FINISH, kb, 0, 0);
            finished = 1;
            break;
        } else if (a == Q_BACK) back(kb);
        else if (a == Q_LEFT) psp_call_guest(FN_LEFT, kb, 0, 0);
        else if (a == Q_RIGHT) psp_call_guest(FN_RIGHT, kb, 0, 0);
        else if (a == Q_BUBBLE) { if (chat) psp_write32(kb + 344, (psp_read32(kb + 344) + 1) % 3); }   /* 0x089A4F2C */
        else if (a == 0x309B || a == 0x309C) {
            const uint32_t t = psp_read32(kb + 300), at = psp_read32(kb + 328);
            const int c = at > 0 && at < 128 ? voiced(psp_read16(t + 2 * (at - 1)), a == 0x309C) : 0;
            if (c && back(kb)) type_char(kb, (uint16_t)c);
            /* alone it is nothing: the game's typing function would bring back an older text */
        } else if (gkb_ink_of((int)a)) { if (!chat) type_ink(kb, (uint16_t)a); }
        else type_char(kb, (uint16_t)a);
    }
    if (finished) {
        g_closed = 1;
        psp_cpu.r[2] = 1;   /* what the handler returns after its own OK */
        return;
    }
    uint16_t text[128];
    int len = 0;
    const uint32_t t = psp_read32(kb + 300);
    if (t >= 0x08800000u && t < 0x0A000000u - 256u) while (len < 127 && (text[len] = psp_read16(t + 2u * (uint32_t)len)) != 0) len++;
    SDL_LockSpinlock(&g_lock);
    if (g_v.open == 1) {
        memcpy(g_v.text, text, sizeof text[0] * (size_t)len);
        g_v.len = len;
        g_v.cursor = (int)psp_read32(kb + 328);
        if (g_v.cursor < 0 || g_v.cursor > len) g_v.cursor = len;
        g_v.limit = (int)psp_read32(kb + 276);
        if (!chat) for (int i = 0; i < len; i++) if (gkb_ink_of(text[i])) { if (g_v.limit > INK_MAX) g_v.limit = INK_MAX; break; }
        g_v.bubble = (int)psp_read32(kb + 344) % 3;
        g_v.done = chat ? "Send" : "OK";
    }
    SDL_UnlockSpinlock(&g_lock);
    psp_cpu.r[4] = kb;
    original();   /* no buttons reach it (gkb_frame), so it only keeps its own time */
}
/* The chat button. 0x089A2A1C is the game's chat step, once a frame: +32 is 0 nothing, 1 Quick Messages (window +40),
   2 the keyboard (window +36), and Select moves it on by one. This does what its step from 1 to 2 does, at once. */
static volatile int g_call;   /* frames the wish is still good for */
void gkb_call(void) { if (!g_v.open) g_call = 20; }
static void hook_chat(void (*original)(void)) {
    const uint32_t o = psp_cpu.r[4];
    if (!g_call) { original(); return; }
    g_call--;
    if (psp_read32(o + 32) > 1 || !psp_call_guest(0x089EBA78u, 0, 0, 0) || psp_call_guest(0x089F00B8u, 0, 0, 0) != 1) { original(); return; }
    g_call = 0;
    const uint32_t quick = psp_call_guest(0x089F0460u, o + 40, 0, 0);
    if (quick) psp_call_guest(psp_read32(psp_read32(quick) + 48), quick, 0, 0);
    psp_write32(o + 40, ~0u);
    psp_write32(o + 32, 0);
    psp_cpu.r[7] = 0x089A2D38u;   /* the fourth argument: called on cancel; the third on OK */
    const uint32_t w = psp_call_guest(0x089A2E40u, o, 1, 0x089A2CBCu);
    if (!w) return;
    const uint32_t id = psp_call_guest(psp_read32(psp_read32(w + 12) + 36), w + 12, 0, 0);
    psp_write32(o + 32, 2);
    psp_write32(o + 36, id);
    psp_cpu.r[7] = 0;
    psp_call_guest(0x08D5EE58u, 0x100262u, 127, 1);   /* its sound */
    fprintf(stderr, "keyboard: opened by the chat button\n");
}
/* Ours is drawn instead. Without any emoji sheet the game draws its keyboard until gl_ge.c has seen the sheet. */
static void hook_draw(void (*original)(void)) { if (!g_on || !g_sheet) original(); }

void gkb_sheet_ready(int yes) { g_sheet = yes; }
void gkb_hold(int on) { g_touch_del = on ? 24 : 0; }
void gkb_no_font(void) { g_no_font = 1; g_on = 0; }

void gkb_init(void) {
    psp_hook_set(FN_INPUT, hook_input);
    psp_hook_set(FN_FINISH, hook_finish);
    psp_hook_set(0x089A2A1Cu, hook_chat);
    psp_hook_set(FN_DRAW1, hook_draw);
    psp_hook_set(FN_DRAW2, hook_draw);
}
void gkb_set_on(int on) { g_set = on; g_on = g_ui && g_set && !g_no_font; }
void gkb_set_ui(int yes) { g_ui = yes; g_on = g_ui && g_set; }
int gkb_has_ui(void) { return g_ui && !g_no_font; }

/* ---- the buttons ---- */

int gkb_open(void) { return g_v.open; }
void gkb_get(gkb_view *v) {
    SDL_LockSpinlock(&g_lock);
    *v = g_v;
    SDL_UnlockSpinlock(&g_lock);
}

int gkb_frame(uint32_t pad, int l2, int r2, int covered) {
    pad = (pad & 0xFFFF) | (l2 ? P_L2 : 0) | (r2 ? P_R2 : 0);
    if (l2) pad &= ~(uint32_t)P_L;   /* the triggers also press L and R */
    if (r2) pad &= ~(uint32_t)P_R;
    multi_act m = { M_NONE, 0 };
    const join_prompt *p = multi_prompt();
    const int two = p->open && p->osk && gkb_has_ui();
    SDL_LockSpinlock(&g_lock);
    if (g_seen > 0) g_seen--;
    const int want = two ? 2 : g_on && !g_closed && g_seen > 0 ? 1 : 0;
    if (want == 2) {
        const int last = p->mode == JP_PASSWORD;
        if (g_v.open != 2) { start(2); g_v.last_field = last; g_v.done = p->mode == JP_HOST ? "Host" : last ? "OK" : "Join"; build(&g_v); }
    } else if (!want && g_v.open) {
        g_v.open = 0;
        g_nq = 0;
        g_wait = ~0u;
        g_prev = ~0u;
    }
    if (!g_v.open || covered) {
        g_wait &= pad;   /* what closed it is not the game's press */
        const int w = g_wait != 0;
        if (covered) g_prev = ~0u;
        SDL_UnlockSpinlock(&g_lock);
        return w;
    }
    if (g_prev == ~0u) g_prev = pad;
    uint32_t press = pad & ~g_prev;
    g_prev = pad;
    const uint32_t REP = P_UP | P_DOWN | P_LEFT | P_RIGHT | P_SQUARE;
    if (press & REP) { g_rep_bit = press & REP; g_rep_n = 24; }
    else if (g_rep_bit & ~pad) g_rep_bit = 0;
    else if (g_rep_bit && --g_rep_n <= 0) { press |= g_rep_bit; g_rep_n = 5; }
    if (g_touch_del && --g_touch_del == 0) { press |= P_SQUARE; g_touch_del = 5; }   /* a finger stays on Delete */
    if (press & P_UP) g_v.sel = step(&g_v, 0, -1);
    if (press & P_DOWN) g_v.sel = step(&g_v, 0, 1);
    if (press & P_LEFT) g_v.sel = step(&g_v, -1, 0);
    if (press & P_RIGHT) g_v.sel = step(&g_v, 1, 0);
    if (press & P_L) set_page(&g_v, g_v.open == 2 && g_v.page == GKB_SYM ? GKB_ABC : g_v.page - 1);
    if (press & P_R) set_page(&g_v, g_v.page + 1);
    if (press & P_L2) act(GKF_SHIFT, 0);
    if (press & P_CIRCLE) m = act(g_v.key[g_v.sel].fn, g_v.key[g_v.sel].cp);
    else if (press & P_CROSS) m = act(GKF_CLOSE, 0);
    else if (press & P_SQUARE) m = act(GKF_DEL, 0);
    else if (press & P_TRIANGLE) m = act(g_v.chat ? GKF_BUBBLE : GKF_COLOR, 0);
    else if (press & P_R2) m = act(two ? GKF_NEXT : GKF_SPACE, 0);
    else if (press & P_START) m = act(GKF_SEND, 0);
    SDL_UnlockSpinlock(&g_lock);
    done(m);
    return 1;
}

void gkb_tap(int key) {
    multi_act m = { M_NONE, 0 };
    SDL_LockSpinlock(&g_lock);
    if (g_v.open && key >= 0 && key < g_v.nkeys) { g_v.sel = key; m = act(g_v.key[key].fn, g_v.key[key].cp); }
    SDL_UnlockSpinlock(&g_lock);
    done(m);
}
void gkb_fn(int fn, int value) {
    multi_act m = { M_NONE, 0 };
    SDL_LockSpinlock(&g_lock);
    if (g_v.open) m = act(fn, value);
    SDL_UnlockSpinlock(&g_lock);
    done(m);
}

int gkb_type(int ch) {
    if (g_v.open != 1) return 0;
    SDL_LockSpinlock(&g_lock);
    if (ch == '\r') act(GKF_SEND, 0);
    else if (ch == 27) act(GKF_CLOSE, 0);
    else if (ch == '\b') act(GKF_DEL, 0);
    else if (ch == '\t' || ch == 4) set_page(&g_v, g_v.page + 1);
    else if (ch == 3) set_page(&g_v, g_v.page - 1);
    else if (ch == 5) act(GKF_LEFT, 0);
    else if (ch == 6) act(GKF_RIGHT, 0);
    else if (ch >= ' ' && ch < 127) push((uint32_t)ch);
    SDL_UnlockSpinlock(&g_lock);
    return 1;
}
