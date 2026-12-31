

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/hle.h>
#include <psprecomp/chnnlsv.h>
#include <psprecomp/mem.h>

#include "atrac_at3.h"
#include "psu_music.h"
#include "psu_song.h"
#include "psu_import.h"
#include "psu_sfx.h"
#include "enemy_pitch.h"
#ifdef SDL_PLATFORM_ANDROID
#include "h264_mediacodec.h"
#endif
#ifdef PSP2I_LIBAV
#include "h264_libav.h"
#endif
#include "camera.h"
#include "framerate.h"
#include "gl_ge.h"
#include "gl_load.h"
#include "menu.h"
#include "ui_android.h"
#include "savekeys.h"
#include "texpack.h"
#ifdef SDL_PLATFORM_ANDROID
#include "perf_android.h"
#include "movie_hd.h"
#include "font_hd.h"
#include "textlog.h"
#include "dlc_text.h"
#include "pa_colour.h"
#include "parec.h"
#include "extra_pa.h"
#include "eyepatch.h"
#include "tint_mod.h"
#endif

#include "multi.h"
#include "menu_sounds.h"
#include "game_kb.h"
#include "buttons.h"
void gl_ge_reload_pack(void);   /* gl_ge.c */
int target_lock_in_play(void);   /* target_lock.c */
int target_lock_playing(void);

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define SCREEN_W 480
#define SCREEN_H 272
#define USER_PARTITION_TOP 0x0A000000u

void psp_recomp_register(void);

static char g_base[1024];
const char *psp2i_base_dir(void) { return g_base; }
static SDL_Window *g_win;
static SDL_GLContext g_gl;

static void fail(const char *msg) {
    fprintf(stderr, "psp2i: %s\n", msg);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "PSP2i", msg, g_win);
}

#pragma pack(push, 1)
typedef struct {
    uint8_t  ident[16];
    uint16_t type, machine;
    uint32_t version, entry, phoff, shoff, flags;
    uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
} Elf32_Ehdr;
typedef struct { uint32_t type, offset, vaddr, paddr, filesz, memsz, flags, align; } Elf32_Phdr;
typedef struct { uint32_t name, type, flags, addr, offset, size, link, info, addralign, entsize; } Elf32_Shdr;
#pragma pack(pop)

typedef struct { uint32_t entry, gp, load_hi; char name[29]; } module_info;

static uint8_t *read_file(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = n > 0 ? (uint8_t *)malloc((size_t)n) : NULL;
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    if (b) *len = (size_t)n;
    return b;
}

static int load_elf_buf(uint8_t *b, size_t len, module_info *mi) {
    const Elf32_Ehdr *eh = (const Elf32_Ehdr *)b;
    if (len < sizeof *eh || memcmp(eh->ident, "\x7F" "ELF", 4) != 0 || eh->machine != 8) { free(b); return -2; }
    memset(mi, 0, sizeof *mi);
    mi->entry = eh->entry;
    for (unsigned i = 0; i < eh->phnum; i++) {
        const Elf32_Phdr *ph = (const Elf32_Phdr *)(b + eh->phoff + i * eh->phentsize);
        if (ph->type != 1) continue;
        if ((size_t)ph->offset + ph->filesz > len || psp_mem_write_block(ph->vaddr, b + ph->offset, ph->filesz) != 0) { free(b); return -2; }
        for (uint32_t a = ph->vaddr + ph->filesz; a < ph->vaddr + ph->memsz; a++) psp_write8(a, 0);
        if (ph->vaddr + ph->memsz > mi->load_hi) mi->load_hi = ph->vaddr + ph->memsz;
    }
    if (eh->shoff && eh->shstrndx < eh->shnum) {
        const Elf32_Shdr *sh = (const Elf32_Shdr *)(b + eh->shoff);
        const char *strtab = (const char *)(b + sh[eh->shstrndx].offset);
        for (unsigned i = 0; i < eh->shnum; i++) {
            if (strcmp(strtab + sh[i].name, ".rodata.sceModuleInfo") != 0) continue;
            memcpy(mi->name, b + sh[i].offset + 4, 28);
            memcpy(&mi->gp, b + sh[i].offset + 32, 4);
        }
    }
    free(b);
    return mi->gp ? 0 : -2;
}

void psp_syscall(uint32_t id) {
    fprintf(stderr, "psp2i: raw syscall 0x%05X reached\n", id);
    psp_ret(SCE_KERNEL_ERROR_NOTIMPLEMENTED);
}

void psp_unimplemented(uint32_t addr, const char *what) {
    static uint32_t seen[256];
    static int n;
    for (int i = 0; i < n; i++) if (seen[i] == addr) return;
    if (n < 256) seen[n++] = addr;
    fprintf(stderr, "psp2i: untranslated instruction at 0x%08X: %s\n", addr, what ? what : "?");
}

#ifdef SDL_PLATFORM_ANDROID
#include "cheats.h"
#include "mods.h"
#include "target_lock.h"
#endif
#include "audio_out.inc"
#include "hitch.h"
#include "bglog.h"
#include "texfetch.h"
uint64_t audio_dry_total(void) { return n_au_dry_total; }

#define P_SELECT   0x0001u
#define P_START    0x0008u
#define P_UP       0x0010u
#define P_RIGHT    0x0020u
#define P_DOWN     0x0040u
#define P_LEFT     0x0080u
#define P_L        0x0100u
#define P_R        0x0200u
#define P_TRIANGLE 0x1000u
#define P_CIRCLE   0x2000u
#define P_CROSS    0x4000u
#define P_SQUARE   0x8000u

enum { SH_DISC, SH_RING, SH_RECT };
typedef struct {
    int      shape;
    uint32_t bit;
    float    cx, cy, rx, ry;
    float    r, g, b;
    uint32_t xbit;   /* a button the PSP does not have (X_L2 ...): only in the full layout */
} control;
#define X_L2 1u
#define X_R2 2u
#define X_L3 4u
#define X_R3 8u

enum { C_STICK, C_UP, C_DOWN, C_LEFT, C_RIGHT, C_TRI, C_CIR, C_CRO, C_SQU, C_L, C_R, C_SELECT, C_START,
       C_L2, C_R2, C_L3, C_R3, C_RSTICK,   /* the full layout only */
       C_MENU, C_COUNT };
static int g_lay_full = -1;
/* the full on-screen pad is an Android setting */
static int full_pad(void) {
#ifdef SDL_PLATFORM_ANDROID
    return ui_touch_full();
#else
    return 0;
#endif
}
static control g_ctl[C_COUNT];
static int g_lay_w, g_lay_h;

static void layout(int w, int h) {
    const int full = full_pad();
    if (w == g_lay_w && h == g_lay_h && full == g_lay_full) return;
    g_lay_w = w; g_lay_h = h; g_lay_full = full;
    const float u = (float)(h < w ? h : w);
    /* the full layout mirrors left and right: same distance from the edge, same heights, same stick size */
    const float lx = 0.22f * u, fx = (float)w - (full ? 0.22f : 0.24f) * u;
    const float stk_y = (float)h - (full ? 0.23f : 0.25f) * u, stk_r = (full ? 0.13f : 0.15f) * u;
    #define SET(i, sh, bt, x, y, sx, sy, R, G, B) g_ctl[i] = (control){ sh, bt, x, y, sx, sy, R, G, B, 0 }
    SET(C_STICK, SH_RING, 0, lx, stk_y, stk_r, stk_r, 0.9f, 0.9f, 0.9f);
    const float dy = (float)h - (full ? 0.615f : 0.64f) * u, d = 0.085f * u, k = 0.045f * u;
    SET(C_UP,    SH_RECT, P_UP,    lx, dy - d, k, k, 0.9f, 0.9f, 0.9f);
    SET(C_DOWN,  SH_RECT, P_DOWN,  lx, dy + d, k, k, 0.9f, 0.9f, 0.9f);
    SET(C_LEFT,  SH_RECT, P_LEFT,  lx - d, dy, k, k, 0.9f, 0.9f, 0.9f);
    SET(C_RIGHT, SH_RECT, P_RIGHT, lx + d, dy, k, k, 0.9f, 0.9f, 0.9f);
    /* full layout: the action buttons move up to make room for the right stick under them */
    const float fy = (float)h - (full ? 0.615f : 0.32f) * u, o = 0.1f * u, br = 0.052f * u;
    SET(C_TRI, SH_DISC, P_TRIANGLE, fx, fy - o, br, br, 0.35f, 0.85f, 0.6f);
    SET(C_CIR, SH_DISC, P_CIRCLE,   fx + o, fy, br, br, 0.95f, 0.4f, 0.45f);
    SET(C_CRO, SH_DISC, P_CROSS,    fx, fy + o, br, br, 0.5f, 0.65f, 1.0f);
    SET(C_SQU, SH_DISC, P_SQUARE,   fx - o, fy, br, br, 0.95f, 0.55f, 0.85f);
    /* full layout: L1 and R1 are a little flatter so L2 and R2 fit under them clear of the keys below */
    const float sy = (full ? 0.065f : 0.08f) * u, sh = (full ? 0.04f : 0.05f) * u;
    SET(C_L, SH_RECT, P_L, 0.17f * u, sy, 0.13f * u, sh, 0.9f, 0.9f, 0.9f);
    SET(C_R, SH_RECT, P_R, (float)w - 0.17f * u, sy, 0.13f * u, sh, 0.9f, 0.9f, 0.9f);
    SET(C_SELECT, SH_RECT, P_SELECT, (float)w * 0.5f - 0.1f * u, (float)h - 0.06f * u, 0.065f * u, 0.028f * u, 0.9f, 0.9f, 0.9f);
    SET(C_START,  SH_RECT, P_START,  (float)w * 0.5f + 0.1f * u, (float)h - 0.06f * u, 0.065f * u, 0.028f * u, 0.9f, 0.9f, 0.9f);
    SET(C_MENU,   SH_RECT, 0,        (float)w * 0.5f, 0.05f * u, 0.07f * u, 0.03f * u, 0.9f, 0.9f, 0.9f);
    for (int i = C_L2; i <= C_RSTICK; i++) g_ctl[i] = (control){ SH_RECT, 0, -1e6f, -1e6f, 0, 0, 0.9f, 0.9f, 0.9f, 0 };
    if (full) {
        #define SETX(i, sh, xb, x, y, sx, sy) g_ctl[i] = (control){ sh, 0, x, y, sx, sy, 0.9f, 0.9f, 0.9f, xb }
        SETX(C_L2, SH_RECT, X_L2, 0.17f * u, 0.168f * u, 0.13f * u, 0.033f * u);
        SETX(C_R2, SH_RECT, X_R2, (float)w - 0.17f * u, 0.168f * u, 0.13f * u, 0.033f * u);
        SETX(C_L3, SH_DISC, X_L3, lx + 0.29f * u, (float)h - 0.17f * u, 0.04f * u, 0.04f * u);
        SETX(C_R3, SH_DISC, X_R3, fx - 0.29f * u, (float)h - 0.17f * u, 0.04f * u, 0.04f * u);
        SETX(C_RSTICK, SH_RING, 0, fx, stk_y, stk_r, stk_r);
        #undef SETX
    }
    #undef SET
}

#define MAX_FINGERS 10
static struct { SDL_FingerID id; float x, y; int used, stick, menu; } g_finger[MAX_FINGERS];
static int g_touch_on = 1;
static int g_fps_on = 1;
static int g_ge_thread_ini = 1;
static int g_swap_oc;
/* Circle and Cross change places: what is pressed (pad or screen) -> what the game gets, and back */
static uint32_t swap_bits(uint32_t b) {
    return g_swap_oc && ((b & P_CIRCLE) != 0) != ((b & P_CROSS) != 0) ? b ^ (P_CIRCLE | P_CROSS) : b;
}
static fps_meter g_fm;
static int g_touch_shown = 1;
static uint32_t g_touch_bits;
static uint32_t g_touch_x;            /* X_L2 ... held on the full layout */
static float g_knob_x, g_knob_y;
static float g_knob2_x, g_knob2_y;    /* the right touch stick, as drawn */
static float g_out2_x, g_out2_y;      /* ... and as sent */
static menu_state g_menu;
static uint32_t g_menu_latched;
static int g_menu_fx;
static int g_vx, g_vy, g_vw, g_vh;

static int hit(const control *c, float x, float y) {
    const float sx = c->rx * 1.35f, sy = c->ry * 1.35f;
    if (c->shape == SH_RECT) return fabsf(x - c->cx) <= sx && fabsf(y - c->cy) <= sy;
    const float dx = (x - c->cx) / sx, dy = (y - c->cy) / sy;
    return dx * dx + dy * dy <= 1.0f;
}

static void touch_event(const SDL_TouchFingerEvent *e, int down, int up) {
    const float x = e->x * (float)g_lay_w, y = e->y * (float)g_lay_h;
#ifdef SDL_PLATFORM_ANDROID
    {
        int j = 0;
        while (j < MAX_FINGERS && !(g_finger[j].used && g_finger[j].id == e->fingerID)) j++;
        if (j == MAX_FINGERS && ui_touch(down ? 0 : up ? 2 : 1, (int64_t)e->fingerID, x, y)) return;
    }
#endif
    int i = 0;
    while (i < MAX_FINGERS && !(g_finger[i].used && g_finger[i].id == e->fingerID)) i++;
    if (i == MAX_FINGERS) {
        if (!down) return;
        for (i = 0; i < MAX_FINGERS && g_finger[i].used; i++) {}
        if (i == MAX_FINGERS) return;
        g_finger[i].used = 1;
        g_finger[i].id = e->fingerID;
        const control *s = &g_ctl[C_STICK];
        const float dx = (x - s->cx) / (s->rx * 1.6f), dy = (y - s->cy) / (s->ry * 1.6f);
        g_finger[i].stick = dx * dx + dy * dy <= 1.0f;
        if (!g_finger[i].stick && g_lay_full > 0) {   /* the right stick */
            const control *q = &g_ctl[C_RSTICK];
            const float ex = (x - q->cx) / (q->rx * 1.6f), ey = (y - q->cy) / (q->ry * 1.6f);
            if (ex * ex + ey * ey <= 1.0f) g_finger[i].stick = 2;
        }
        g_finger[i].menu = 0;
        if (g_menu.open) {
            g_finger[i].stick = 0;
            g_finger[i].menu = 1;
            if (g_vw > 0 && g_vh > 0)
                g_menu_fx |= menu_touch(&g_menu, SCREEN_W, SCREEN_H, (int)((x - (float)g_vx) * SCREEN_W / (float)g_vw),
                                        (int)((y - (float)g_vy) * SCREEN_H / (float)g_vh));
        }
#ifndef SDL_PLATFORM_ANDROID
        else if (g_touch_on && g_touch_shown && hit(&g_ctl[C_MENU], x, y)) {
            g_finger[i].stick = 0;
            g_finger[i].menu = 1;
            g_menu_latched |= MI_TOGGLE;
        }
#endif
#ifndef SDL_PLATFORM_ANDROID
        g_touch_shown = g_touch_on;
#endif
    }
    g_finger[i].x = x;
    g_finger[i].y = y;
    if (up) g_finger[i].used = 0;
}

/* A touch stick has no spring to feel, so the thumb's first small move must already count. The left stick's
   answer starts at TOUCH_START (past the game's own dead zone, which swallowed the first third of the travel)
   after a slop of a few pixels, and is full at TOUCH_REACH of the ring instead of at its rim. */
#define TOUCH_SLOP  0.05f
#define TOUCH_REACH 0.62f
#define TOUCH_START 0.30f
static void touch_curve(float *x, float *y, float start) {
    const float m = sqrtf(*x * *x + *y * *y);
    if (m <= TOUCH_SLOP) { *x = *y = 0.0f; return; }
    float t = (m - TOUCH_SLOP) / (TOUCH_REACH - TOUCH_SLOP);
    if (t > 1.0f) t = 1.0f;
    const float k = (start + (1.0f - start) * t) / m;
    *x *= k; *y *= k;
}

static void touch_state(uint8_t *ax, uint8_t *ay) {
    uint32_t bits = 0, xb = 0;
    float kx = 0.0f, ky = 0.0f, qx = 0.0f, qy = 0.0f;
    for (int i = 0; i < MAX_FINGERS; i++) {
        if (!g_finger[i].used || g_finger[i].menu) continue;
        if (g_finger[i].stick == 2) {
            const control *s = &g_ctl[C_RSTICK];
            if (s->rx <= 0) continue;
            qx = (g_finger[i].x - s->cx) / s->rx;
            qy = (g_finger[i].y - s->cy) / s->ry;
            const float m = sqrtf(qx * qx + qy * qy);
            if (m > 1.0f) { qx /= m; qy /= m; }
            continue;
        }
        if (g_finger[i].stick) {
            const control *s = &g_ctl[C_STICK];
            kx = (g_finger[i].x - s->cx) / s->rx;
            ky = (g_finger[i].y - s->cy) / s->ry;
            const float m = sqrtf(kx * kx + ky * ky);
            if (m > 1.0f) { kx /= m; ky /= m; }
            continue;
        }
        for (int c = C_UP; c < C_RSTICK; c++) if (g_ctl[c].rx > 0 && hit(&g_ctl[c], g_finger[i].x, g_finger[i].y)) { bits |= g_ctl[c].bit; xb |= g_ctl[c].xbit; }
    }
    g_touch_bits = g_touch_on ? swap_bits(bits) : 0;   /* the drawn buttons keep their places and signs */
    g_touch_x = g_touch_on ? xb : 0;
    g_knob_x = kx; g_knob_y = ky;       /* the cap is drawn where the thumb is */
    touch_curve(&kx, &ky, TOUCH_START);
    g_knob2_x = qx; g_knob2_y = qy;
    touch_curve(&qx, &qy, 0.0f);        /* the camera stick: same reach, no jump at the start */
    g_out2_x = qx; g_out2_y = qy;
    *ax = (uint8_t)(128 + (int)(kx * 127.0f));
    *ay = (uint8_t)(128 + (int)(ky * 127.0f));
}

#define MAX_PADS 4
static SDL_Gamepad *g_pad[MAX_PADS];

static uint8_t stick_byte(int16_t v) { return (uint8_t)((v + 32768) >> 8); }
static int g_pad_toggle;

static int g_r1, g_r2;   /* which physical R is held (both send the game R) */
static int g_l1;          /* L1 itself (L2 and R3 can send the game L too) */
static int g_l2, g_r3;    /* L2 and R3 themselves */
int g_l3;                 /* L3 itself: nothing in the game uses it yet; here for mods */
int g_r3_lock;           /* R3 button setting: 0 free, 1 works like L (lock-on) */
static uint32_t pad_state(uint8_t *ax, uint8_t *ay, uint8_t *rx, uint8_t *ry) {
    static const struct { SDL_GamepadButton b; uint32_t bit; } MAP[] = {
        { SDL_GAMEPAD_BUTTON_SOUTH, P_CROSS }, { SDL_GAMEPAD_BUTTON_EAST, P_CIRCLE },
        { SDL_GAMEPAD_BUTTON_WEST, P_SQUARE }, { SDL_GAMEPAD_BUTTON_NORTH, P_TRIANGLE },
        { SDL_GAMEPAD_BUTTON_BACK, P_SELECT }, { SDL_GAMEPAD_BUTTON_START, P_START },
        { SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, P_L }, { SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, P_R },
        { SDL_GAMEPAD_BUTTON_DPAD_UP, P_UP }, { SDL_GAMEPAD_BUTTON_DPAD_DOWN, P_DOWN },
        { SDL_GAMEPAD_BUTTON_DPAD_LEFT, P_LEFT }, { SDL_GAMEPAD_BUTTON_DPAD_RIGHT, P_RIGHT },
    };
    uint32_t bits = 0;
    g_pad_toggle = 0;
    g_r1 = g_r2 = g_l1 = g_l2 = g_r3 = g_l3 = 0;
#ifndef SDL_PLATFORM_ANDROID
    const bool *keys = SDL_GetKeyboardState(NULL);
    if (SDL_GetKeyboardFocus() == g_win && !multi_prompt_open()) {   /* the prompt gets typed keys as events */
        static const struct { SDL_Scancode key; uint32_t bit; } keyboard[] = {
            {SDL_SCANCODE_UP, P_UP}, {SDL_SCANCODE_DOWN, P_DOWN},
            {SDL_SCANCODE_LEFT, P_LEFT}, {SDL_SCANCODE_RIGHT, P_RIGHT},
            {SDL_SCANCODE_X, P_CIRCLE}, {SDL_SCANCODE_Z, P_CROSS},
            {SDL_SCANCODE_L, P_CIRCLE}, {SDL_SCANCODE_K, P_CROSS},     /* I J K L = the four buttons as they sit on the PSP */
            {SDL_SCANCODE_J, P_SQUARE}, {SDL_SCANCODE_I, P_TRIANGLE},
            {SDL_SCANCODE_Q, P_L}, {SDL_SCANCODE_E, P_R},
            {SDL_SCANCODE_RETURN, P_START}, {SDL_SCANCODE_RSHIFT, P_SELECT}
        };
        for (size_t k = 0; k < sizeof keyboard / sizeof keyboard[0]; ++k)
            if (keys[keyboard[k].key]) bits |= keyboard[k].bit;
        *ax = 128 + 127 * (keys[SDL_SCANCODE_D] - keys[SDL_SCANCODE_A]);
        *ay = 128 + 127 * (keys[SDL_SCANCODE_S] - keys[SDL_SCANCODE_W]);
    }
#endif
    if (bits & P_L) g_l1 = 1;   /* keyboard L / R count as the shoulder buttons */
    if (bits & P_R) g_r1 = 1;
    int best = 6000, rbest = 6000;
    for (int i = 0; i < MAX_PADS; i++) {
        SDL_Gamepad *p = g_pad[i];
        if (!p) continue;
        for (size_t k = 0; k < sizeof MAP / sizeof MAP[0]; k++) if (SDL_GetGamepadButton(p, MAP[k].b)) bits |= MAP[k].bit;
        if (SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 16384) { bits |= P_L; g_l2 = 1; }
        if (SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 16384) { bits |= P_R; g_r2 = 1; }
        if (SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)) g_r1 = 1;
        if (SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER)) g_l1 = 1;
        const int16_t x = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTX), y = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTY);
        if (abs(x) + abs(y) > best) { best = abs(x) + abs(y); *ax = stick_byte(x); *ay = stick_byte(y); }
        const int16_t u = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_RIGHTX), v = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_RIGHTY);
        if (abs(u) + abs(v) > rbest) { rbest = abs(u) + abs(v); *rx = stick_byte(u); *ry = stick_byte(v); }
        if (SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_GUIDE)) g_pad_toggle = 1;   /* R3 no longer opens the panel */
        if (SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_RIGHT_STICK)) { g_r3 = 1; if (g_r3_lock) bits |= P_L; }
        if (SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_LEFT_STICK)) g_l3 = 1;
    }
    if (bits || best > 6000 || rbest > 6000) g_touch_shown = 0;
    return swap_bits(bits);
}

static int g_pad_toggle_edge(void) {
    static int was;
    const int edge = g_pad_toggle && !was;
    was = g_pad_toggle;
    return edge;
}

/* A key pressed while Multi Mode's prompt is open: 1 = the prompt took it. */
static int prompt_key(const SDL_KeyboardEvent *k) {
    if (!multi_prompt_open()) return 0;
    switch (k->key) {
    case SDLK_RETURN: case SDLK_KP_ENTER: return k->repeat || multi_key('\r');
    case SDLK_ESCAPE: case SDLK_AC_BACK:  return k->repeat || multi_key(27);
    case SDLK_BACKSPACE: return multi_key('\b');
    case SDLK_TAB:   return multi_key('\t');
    case SDLK_UP:    return multi_key(3);
    case SDLK_DOWN:  return multi_key(4);
    case SDLK_LEFT:  return multi_key(5);
    case SDLK_RIGHT: return multi_key(6);
    default: break;
    }
    if (k->mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) {   /* Ctrl/Cmd+V: an address from a chat */
        if (k->key == SDLK_V && !k->repeat) {
            char *t = SDL_GetClipboardText();
            for (const char *c = t; c && *c; c++) if (*c > ' ' && *c < 127) multi_key(*c);
            SDL_free(t);
        }
        return 1;
    }
    const SDL_Keycode c = SDL_GetKeyFromScancode(k->scancode, k->mod, false);
    if (c > ' ' && c < 127) multi_key((int)c);
    return 1;
}

/* The same for the game's own text entry while our keyboard is over it. */
static int text_key(const SDL_KeyboardEvent *k) {
    if (gkb_open() != 1 && gkb_open() != 3 && gkb_open() != 4) return 0;
    switch (k->key) {
    case SDLK_RETURN: case SDLK_KP_ENTER: return k->repeat || gkb_type('\r');
    case SDLK_ESCAPE: case SDLK_AC_BACK:  return k->repeat || gkb_type(27);
    case SDLK_BACKSPACE: return gkb_type('\b');
    case SDLK_TAB:   return gkb_type('\t');
    case SDLK_LEFT:  return gkb_type(5);
    case SDLK_RIGHT: return gkb_type(6);
    default: break;
    }
    if (k->mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) return 0;
    const SDL_Keycode c = SDL_GetKeyFromScancode(k->scancode, k->mod, false);
    return c >= ' ' && c < 127 ? gkb_type((int)c) : 0;
}

#ifndef SDL_PLATFORM_ANDROID
/* the player drops their PSU folder on the window: its music and sounds are copied while the game goes on */
static SDL_AtomicInt g_psu_done;   /* PSU_ bits: what to switch on and save, on the game's thread */
static int psu_drop_thread(void *arg) {
    char msg[240] = "";
    SDL_SetAtomicInt(&g_psu_done, psu_import((const char *)arg, g_base, msg, sizeof msg));
    ui_toast(msg, 7000);
    SDL_free(arg);
    return 0;
}
static void psu_dropped(const char *path) {
    SDL_PathInfo pi;
    if (!path || !SDL_GetPathInfo(path, &pi) || pi.type != SDL_PATHTYPE_DIRECTORY || psu_import_progress() >= 0) return;
    char *p = SDL_strdup(path);
    SDL_Thread *t = p ? SDL_CreateThread(psu_drop_thread, "psu import", p) : NULL;
    if (t) { SDL_DetachThread(t); ui_toast("Copying PSU's music and sounds. Keep the game open.", 7000); }
    else SDL_free(p);
}
#endif

static void write_ini(void);
static void pump_events(void) {
    SDL_Event e;
    if (gkb_own_changed()) write_ini();   /* a text colour of the player's own */
#ifndef SDL_PLATFORM_ANDROID
    const int psu = SDL_SetAtomicInt(&g_psu_done, 0);
    if (psu & PSU_MUSIC) psu_music_enable(1);
    if (psu & PSU_EFFECTS) psu_sfx_enable(1);
    if (psu) write_ini();
#endif
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_EVENT_QUIT: psp_request_exit(); break;
        case SDL_EVENT_KEY_DOWN:
            if (text_key(&e.key) || prompt_key(&e.key)) break;
            if (!e.key.repeat && (e.key.key == SDLK_AC_BACK || e.key.key == SDLK_F1)) g_menu_latched |= MI_TOGGLE;
            break;
#ifndef SDL_PLATFORM_ANDROID
        case SDL_EVENT_DROP_FILE: psu_dropped(e.drop.data); break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            if (multi_prompt_open() && e.button.button == SDL_BUTTON_LEFT) {
                const float d = SDL_GetWindowPixelDensity(g_win);
                ui_touch(0, -1, e.button.x * d, e.button.y * d);
            }
            break;
#endif
        case SDL_EVENT_FINGER_DOWN:   touch_event(&e.tfinger, 1, 0); break;
        case SDL_EVENT_FINGER_MOTION: touch_event(&e.tfinger, 0, 0); break;
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED: touch_event(&e.tfinger, 0, 1); break;
        case SDL_EVENT_GAMEPAD_ADDED:
            for (int i = 0; i < MAX_PADS; i++) if (!g_pad[i]) { g_pad[i] = SDL_OpenGamepad(e.gdevice.which); break; }
            break;
        case SDL_EVENT_GAMEPAD_REMOVED:
            for (int i = 0; i < MAX_PADS; i++)
                if (g_pad[i] && SDL_GetGamepadID(g_pad[i]) == e.gdevice.which) { SDL_CloseGamepad(g_pad[i]); g_pad[i] = NULL; }
            break;
        default: break;
        }
    }
}

static GLuint g_oprog, g_ovao;
static GLint u_rect, u_col, u_shape;

static const char *OVS =
GLSL_HEADER
"uniform vec4 R;\n"
"out vec2 v_l;\n"
"void main() {\n"
"  int i = gl_VertexID;\n"
"  vec2 c = vec2((i == 1 || i == 2 || i == 4) ? 1.0 : 0.0, (i == 2 || i == 4 || i == 5) ? 1.0 : 0.0);\n"
"  v_l = c * 2.0 - 1.0;\n"
"  gl_Position = vec4(mix(R.xy, R.zw, c), 0.0, 1.0);\n"
"}\n";
static const char *OFS =
GLSL_HEADER
"uniform vec4 C; uniform vec4 S;\n"
"in vec2 v_l; out vec4 o_c;\n"
"void main() {\n"
"  float a;\n"
"  if (S.x < 0.5) a = 1.0 - smoothstep(0.88, 1.0, length(v_l));\n"
"  else if (S.x < 1.5) { float d = length(v_l); a = (1.0 - smoothstep(0.9, 1.0, d)) * smoothstep(0.9 - S.z, 1.0 - S.z, d); }\n"
"  else { vec2 q = abs(v_l) * vec2(S.y, 1.0); vec2 b = vec2(S.y, 1.0) - 0.5;\n"
"         a = 1.0 - smoothstep(0.8, 1.0, length(max(q - b, 0.0)) / 0.5); }\n"
"  o_c = vec4(C.rgb, C.a * a);\n"
"}\n";

static void draw_shape(int cw, int ch, int shape, float cx, float cy, float rx, float ry,
                       float r, float g, float b, float a) {
    glUniform4f(u_rect, (cx - rx) / (float)cw * 2.0f - 1.0f, 1.0f - (cy + ry) / (float)ch * 2.0f,
                (cx + rx) / (float)cw * 2.0f - 1.0f, 1.0f - (cy - ry) / (float)ch * 2.0f);
    glUniform4f(u_col, r, g, b, a);
    glUniform4f(u_shape, (float)shape, rx / ry, 0.12f, 0.0f);
    glDrawArrays(GL_TRIANGLES, 0, 6);
}

enum { FPS_W = 64, FPS_H = 11 };
static uint32_t g_fps_px[FPS_W * FPS_H];
static int g_fps_made;
static void fps_overlay_make(void) {
    g_fps_made = g_fps_on;
    if (!g_fps_on) return;
    fps_meter_sample(&g_fm, SDL_GetTicksNS() / 1000u, psp_display_flips());
    char line[16];
    const double v = fps_meter_value(&g_fm);
    if (v < 0) snprintf(line, sizeof line, "FPS --.-");
    else       snprintf(line, sizeof line, "FPS %4.1f", v);
    for (int i = 0; i < FPS_W * FPS_H; i++) g_fps_px[i] = 0xFF000000u;
    menu_image img = { g_fps_px, FPS_W, FPS_H };
    menu_text(&img, 2, 2, line, 0xFFFFFF);
}
static void fps_overlay_draw(int x, int y, int vw, int cw, int ch) {
    if (!g_fps_made) return;
    const int s = vw / 480 > 1 ? vw / 480 : 1;
    gl_draw_overlay(g_fps_px, FPS_W, FPS_H, x + s * 2, y + s * 2, FPS_W * s, FPS_H * s, cw, ch);
}

static void draw_controls(int cw, int ch) {
    if (!g_touch_on || !g_touch_shown) return;
    if (!g_oprog) {
        g_oprog = gl_program("touch", OVS, OFS);
        if (!g_oprog) { g_touch_on = 0; return; }
        u_rect = glGetUniformLocation(g_oprog, "R");
        u_col = glGetUniformLocation(g_oprog, "C");
        u_shape = glGetUniformLocation(g_oprog, "S");
        glGenVertexArrays(1, &g_ovao);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, WIN_PX(cw), WIN_PX(ch));
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glColorMask(1, 1, 1, 1);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    glUseProgram(g_oprog);
    glBindVertexArray(g_ovao);
    static const float PRESET[TOUCH_COLORS][3] = {
        { 0, 0, 0 }, { 1.0f, 1.0f, 1.0f }, { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.85f, 0.1f }, { 0.2f, 0.9f, 1.0f }, { 1.0f, 0.4f, 0.75f } };
    const int pc = g_menu.touch_color > TOUCH_DEFAULT && g_menu.touch_color < TOUCH_COLORS ? g_menu.touch_color : TOUCH_DEFAULT;
    const float base = (float)g_menu.touch_alpha / 10.0f, pressed = base * 2.1f > 1.0f ? 1.0f : base * 2.1f;
    for (int i = 0; i < C_COUNT; i++) {
        const control *c = &g_ctl[i];
        if (i == C_MENU && g_menu.open) continue;
#ifdef SDL_PLATFORM_ANDROID
        if (i == C_MENU) continue;
#endif
        const float a = (c->bit && (swap_bits(g_touch_bits) & c->bit)) ? pressed : base;
        if (pc) draw_shape(cw, ch, c->shape, c->cx, c->cy, c->rx, c->ry, PRESET[pc][0], PRESET[pc][1], PRESET[pc][2], a);
        else    draw_shape(cw, ch, c->shape, c->cx, c->cy, c->rx, c->ry, c->r, c->g, c->b, a);
    }
    const control *s = &g_ctl[C_STICK];
    const float kr = pc ? PRESET[pc][0] : 0.9f, kg = pc ? PRESET[pc][1] : 0.9f, kb = pc ? PRESET[pc][2] : 0.9f;
    draw_shape(cw, ch, SH_DISC, s->cx + g_knob_x * s->rx * 0.6f, s->cy + g_knob_y * s->ry * 0.6f,
               s->rx * 0.45f, s->ry * 0.45f, kr, kg, kb, base * 1.4f > 1.0f ? 1.0f : base * 1.4f);
    glDisable(GL_BLEND);
    gl_ge_state_reset();
}

#ifdef SDL_PLATFORM_ANDROID
/* The on-screen pad as ui_android.c draws it (symbols and labels need its shapes and font): the controls in
   C_STICK..C_START order, in window pixels. Returns how many, 0 while the pad is hidden. */
typedef struct { float cx, cy, rx, ry, r, g, b; int pressed; } pad_view;
int sdl_pad_view(pad_view *v, int max, float knob[4], float *alpha, int *preset) {
    const int n = g_lay_full > 0 ? C_MENU : C_L2;
    if (!g_touch_on || !g_touch_shown || max < n) return 0;
    for (int i = 0; i < n; i++) {
        const control *c = &g_ctl[i];
        v[i] = (pad_view){ c->cx, c->cy, c->rx, c->ry, c->r, c->g, c->b, (c->bit && (swap_bits(g_touch_bits) & c->bit)) || (c->xbit && (g_touch_x & c->xbit)) };
    }
    knob[0] = g_knob_x; knob[1] = g_knob_y; knob[2] = g_knob2_x; knob[3] = g_knob2_y;
    *alpha = (float)g_menu.touch_alpha / 10.0f;
    *preset = g_menu.touch_color > TOUCH_DEFAULT && g_menu.touch_color < TOUCH_COLORS ? g_menu.touch_color : TOUCH_DEFAULT;
    return n;
}
#endif

static uint32_t g_menu_box[SCREEN_W * SCREEN_H];
static int g_menu_bx, g_menu_by, g_menu_bw, g_menu_bh;
static volatile int g_no_font;
static void menu_make(void) {
    g_menu_bw = 0;
    const int asking = multi_prompt_open() && g_no_font;   /* else drawn in the panel's style (ui_draw_prompt) */
    if ((!g_menu.open && !asking) || g_vw <= 0) return;
    static uint32_t px[SCREEN_W * SCREEN_H];
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) px[i] = 0xFF000000u;
    menu_image img = { px, SCREEN_W, SCREEN_H };
#ifdef SDL_PLATFORM_ANDROID
    menu_draw(&g_menu, &img, framerate_game_fps(), "BACK");
#else
    menu_draw(&g_menu, &img, framerate_game_fps(), "F1");
#endif
    int bx, by, bw, bh;
    if (asking) jp_box(multi_prompt(), SCREEN_W, SCREEN_H, &bx, &by, &bw, &bh);
    else menu_box(&g_menu, SCREEN_W, SCREEN_H, &bx, &by, &bw, &bh);
    if (asking) jp_draw(multi_prompt(), &img, multi_my_address());
    if (bx < 0) { bw += bx; bx = 0; }
    if (by < 0) { bh += by; by = 0; }
    if (bx + bw > SCREEN_W) bw = SCREEN_W - bx;
    if (by + bh > SCREEN_H) bh = SCREEN_H - by;
    if (bw <= 0 || bh <= 0) return;
    for (int y = 0; y < bh; y++) memcpy(g_menu_box + y * bw, px + (by + y) * SCREEN_W + bx, (size_t)bw * 4);
    g_menu_bx = bx; g_menu_by = by; g_menu_bw = bw; g_menu_bh = bh;
}
static void menu_show(int vx, int vy, int vw, int vh, int cw, int ch) {
    if (g_menu_bw <= 0) return;
    gl_draw_overlay(g_menu_box, g_menu_bw, g_menu_bh, vx + g_menu_bx * vw / SCREEN_W, vy + g_menu_by * vh / SCREEN_H,
                    g_menu_bw * vw / SCREEN_W, g_menu_bh * vh / SCREEN_H, cw, ch);
}

static uint32_t g_frame[SCREEN_W * SCREEN_H];
static int g_have_frame;
#ifndef SDL_PLATFORM_ANDROID
static void test_shot(int cw, int ch);
#endif

static int grab_frame(uint32_t addr, uint32_t stride, uint32_t fmt) {
    const int bpp = fmt == 3 ? 4 : 2;
    /* The whole picture through one pointer. Reading it pixel by pixel went through the checked memory path
       130,560 times a picture: 11 ms of a 16.7 ms frame during movies, which made them stutter on slower chips. */
    const uint8_t *all = stride >= SCREEN_W
        ? (const uint8_t *)psp_mem_ptr(addr, ((uint32_t)(SCREEN_H - 1) * stride + SCREEN_W) * (uint32_t)bpp) : NULL;
    if (all && bpp == 4) {
        for (int y = 0; y < SCREEN_H; y++) {
            const uint8_t *row = all + (size_t)y * stride * 4;
            uint32_t *o = g_frame + y * SCREEN_W;
            for (int x = 0; x < SCREEN_W; x++, row += 4) o[x] = 0xFF000000u | (uint32_t)row[0] << 16 | (uint32_t)row[1] << 8 | row[2];
        }
        return 1;
    }
    for (int y = 0; y < SCREEN_H; y++)
        for (int x = 0; x < SCREEN_W; x++) {
            const uint32_t at = addr + (uint32_t)(y * (int)stride + x) * (uint32_t)bpp;
            uint32_t p;
            if (all) { const uint8_t *q = all + ((size_t)y * stride + (size_t)x) * 2; p = (uint32_t)q[0] | (uint32_t)q[1] << 8; }
            else p = bpp == 4 ? psp_read32(at) : psp_read16(at);
            uint32_t r, g, b;
            switch (fmt) {
            case 0:  r = (p & 0x1F) * 255 / 31; g = ((p >> 5) & 0x3F) * 255 / 63; b = ((p >> 11) & 0x1F) * 255 / 31; break;
            case 1:  r = (p & 0x1F) * 255 / 31; g = ((p >> 5) & 0x1F) * 255 / 31; b = ((p >> 10) & 0x1F) * 255 / 31; break;
            case 2:  r = (p & 0xF) * 17; g = ((p >> 4) & 0xF) * 17; b = ((p >> 8) & 0xF) * 17; break;
            default: r = p & 0xFF; g = (p >> 8) & 0xFF; b = (p >> 16) & 0xFF; break;
            }
            g_frame[y * SCREEN_W + x] = 0xFF000000u | r << 16 | g << 8 | b;
        }
    return 1;
}

static int g_ge_mt;
static void ge_release_job(void *p) { (void)p; SDL_GL_MakeCurrent(g_win, NULL); }
#ifdef SDL_PLATFORM_ANDROID
static void ge_bind_job(void *p) {
    (void)p;
    if (!SDL_GL_MakeCurrent(g_win, g_gl)) fprintf(stderr, "gl: the GE thread could not take the context: %s\n", SDL_GetError());
}
static void ge_thread_init(void) { ge_bind_job(NULL); }

static bool SDLCALL lifecycle_watch(void *user, SDL_Event *e) {
    (void)user;
    if (!g_ge_mt) return true;
    if (e->type == SDL_EVENT_WILL_ENTER_BACKGROUND) {
        psp_ge_call(ge_release_job, NULL, 1);
        SDL_GL_MakeCurrent(g_win, g_gl);
    } else if (e->type == SDL_EVENT_DID_ENTER_FOREGROUND) {
        SDL_GLContext c = SDL_GL_GetCurrentContext();
        if (c) g_gl = c;
        SDL_GL_MakeCurrent(g_win, NULL);
        psp_ge_call(ge_bind_job, NULL, 1);
    }
    return true;
}
#endif

/* Pictures handed to the drawing thread, each with its own copy: a slow one does not make the next one be left out.
   (One place only made a scene that took more than a refresh show every second frame: 26 a second made, 13 seen.)
   Elsewhere the overlays are drawn into shared pictures first, so there one at a time stays. */
#ifdef SDL_PLATFORM_ANDROID
#define PQ_MAX 0   /* pq_limit decides */
#else
#define PQ_MAX 1
#endif
typedef struct { uint32_t addr, stride, fmt; int cw, ch, vw, vh; } pq_t;
static pq_t g_pqs[4], g_pq;   /* g_pq: the one being drawn */
static unsigned g_pq_n;
static uint64_t n_pq_full;
volatile int g_pq_max = PQ_MAX;
static uint64_t n_present_same;
static int g_pq_busy;   /* pictures waiting or being drawn; both threads, atomic */
/* How many may wait. Two only where one loses pictures all the time (a scene that takes longer than a refresh): on a
   faster device that once fell behind, the second one kept it behind, 48 frames a second where one held 60 (Odin 2,
   turning the camera in the lobby). So one, unless two seconds running lost 8 or more; then one is tried again after
   3 seconds, and after a failed try twice as long, up to 48. Called once a vblank with the pictures just lost. */
static uint64_t n_pq_two;
static int pq_limit(unsigned lost) {
    static int two, tick, bad, trial, wait = 180, left, good;
    static unsigned sum;
    sum += lost;
    if (two) {
        n_pq_two++;
        if (--left <= 0) { two = 0; trial = 1; tick = bad = good = 0; sum = 0; }
    } else if (++tick >= 60 || (trial && sum >= 8)) {
        bad = sum >= 8 ? bad + 1 : 0;
        if (!bad && ++good >= 10) wait = 180;
        if (bad >= 2 || (bad && trial)) {
            if (trial && wait < 2880) wait *= 2;
            two = 1; left = wait; good = 0;
        }
        trial = 0; tick = 0; sum = 0;
    }
    return two ? 2 : 1;
}

volatile int g_screen_scale = 1;   /* set_now debug_screen=0: always the full size */
#ifdef SDL_PLATFORM_ANDROID
#include <android/native_window.h>
#include <android/choreographer.h>
#include <android/looper.h>
#include <dlfcn.h>
#include <pthread.h>
/* A low resolution on a large screen: the window gets a picture of about the size that is drawn, and the display
   hardware enlarges it. Otherwise the GPU fills every pixel of the screen once more, which on a small chip costs as
   much as a good part of the scene. The settings menu and the keyboards get the full size: they are fine text. */
static void screen_scale(int cw, int ch, int vh) {
    typedef void *(*fn_get)(void); typedef void *(*fn_srf)(int); typedef unsigned (*fn_q)(void *, void *, int, int *);
    static fn_get dpy; static fn_srf srf; static fn_q query;
    static int init, asked_w, asked_h, wait, said;
    if (!init) {
        init = 1;
        dpy = (fn_get)SDL_EGL_GetProcAddress("eglGetCurrentDisplay");
        srf = (fn_srf)SDL_EGL_GetProcAddress("eglGetCurrentSurface");
        query = (fn_q)SDL_EGL_GetProcAddress("eglQuerySurface");
    }
    if (!dpy || !srf || !query || cw <= 0 || ch <= 0 || vh <= 0) return;
    int w = 0, h = 0;
    void *d = dpy(), *s = srf(0x3059 /* EGL_DRAW */);
    if (!d || !s || !query(d, s, 0x3057, &w) || !query(d, s, 0x3056, &h) || w <= 0 || h <= 0) return;
    /* only a picture of the window's own shape counts: a turning screen passes through others */
    const float kx = (float)w / (float)cw, ky = (float)h / (float)ch;
    gl_win_k = kx - ky < 0.01f && ky - kx < 0.01f ? kx : 1.0f;
    int rows = gl_ge_render_rows();
    if (rows < 720) rows = 720;
    float k = (float)rows / (float)vh;
    if (k > 0.87f || !g_screen_scale || ui_is_open() || gkb_open()) k = 1.0f;
    const int ww = k == 1.0f ? cw : (int)((float)cw * k + 0.5f), wh = k == 1.0f ? ch : (int)((float)ch * k + 0.5f);
    if (w == ww && h == wh) { wait = 0; return; }
    if (wait > 0 && ww == asked_w && wh == asked_h) { wait--; return; }
    ANativeWindow *nw = (ANativeWindow *)SDL_GetPointerProperty(SDL_GetWindowProperties(g_win), SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, NULL);
    if (!nw) return;
    const int r = ANativeWindow_setBuffersGeometry(nw, k == 1.0f ? 0 : ww, k == 1.0f ? 0 : wh, 0);
    asked_w = ww; asked_h = wh; wait = 60;
    if (said++ < 12) fprintf(stderr, "screen: window %dx%d, its picture %dx%d -> %dx%d (%d)\n", cw, ch, w, h, ww, wh, r);
}
#endif

#ifdef SDL_PLATFORM_ANDROID
volatile int g_swap_want = 1;
/* The screen's refresh as it really is: the times of its refreshes, told to the game's clock (psp_sched_set_refresh).
   A screen's stated rate is not exact enough: one that says 58.00 was measured at 57.7. */
volatile int g_refresh_on = 1;
static volatile float g_screen_hz;   /* as measured; 0: not yet */
static int64_t g_rf[64];
static unsigned g_rf_n;
static void on_refresh(long at, void *d) {
    AChoreographer *c = d;
    AChoreographer_postFrameCallback(c, on_refresh, c);
    if (g_rf_n && (at <= g_rf[(g_rf_n - 1) % 64] || at - g_rf[(g_rf_n - 1) % 64] > 400000000)) g_rf_n = 0;
    g_rf[g_rf_n++ % 64] = at;
    if (!g_refresh_on) { psp_sched_set_refresh(0, 0); return; }
    if (g_rf_n < 64) return;
    /* the shortest step is one refresh; missed callbacks are whole numbers of it */
    int64_t lo = INT64_MAX, sum = 0, cnt = 0;
    for (unsigned i = g_rf_n - 63; i < g_rf_n; i++) { const int64_t s = g_rf[i % 64] - g_rf[(i - 1) % 64]; if (s < lo) lo = s; }
    if (lo < 3000000) return;
    for (unsigned i = g_rf_n - 63; i < g_rf_n; i++) { const int64_t s = g_rf[i % 64] - g_rf[(i - 1) % 64]; sum += s; cnt += (s + lo / 2) / lo; }
    const int64_t p = sum / cnt;
    g_screen_hz = (float)(1e9 / (double)p);
    static int64_t said;
    if (p > said + said / 50 || p < said - said / 50) { said = p; fprintf(stderr, "screen: refreshes %.2f times a second\n", 1e9 / (double)p); }
    psp_sched_set_refresh((uint64_t)p, (uint64_t)at);
}
static void *refresh_thread(void *d) {
    (void)d;
    ALooper *l = ALooper_prepare(0);
    AChoreographer *c = l ? AChoreographer_getInstance() : NULL;
    if (!c) return NULL;
    AChoreographer_postFrameCallback(c, on_refresh, c);
    for (;;) if (ALooper_pollOnce(-1, NULL, NULL, NULL) == ALOOPER_POLL_ERROR) return NULL;
}
#else
static volatile int g_swap_want;
#endif

static void present_gl(void) {
    const uint32_t addr = g_pq.addr, stride = g_pq.stride, fmt = g_pq.fmt;
    const int cw = g_pq.cw, ch = g_pq.ch, vw = g_pq.vw, vh = g_pq.vh, vx = (cw - vw) / 2, vy = (ch - vh) / 2;
#ifdef SDL_PLATFORM_ANDROID
    screen_scale(cw, ch, vh);
#endif

    int mw = cw, mh = cw * SCREEN_H / SCREEN_W;   /* movies keep their own shape */
    if (mh > ch) { mh = ch; mw = ch * SCREEN_W / SCREEN_H; }
    if (addr && gl_ge_present_movie(addr, (cw - mw) / 2, (ch - mh) / 2, mw, mh, cw, ch)) {
    } else if (!(addr && gl_ge_present_direct(addr, stride, (int)fmt, SCREEN_W, SCREEN_H, vx, vy, vw, vh, cw, ch))) {
        const int p = addr ? gl_ge_present(addr, stride, (int)fmt, g_frame, SCREEN_W, SCREEN_H) : 0;
        if (p == 1) g_have_frame = 1;
        else if (p == 0 && addr) g_have_frame = grab_frame(addr, stride, fmt);
        if (!g_have_frame) memset(g_frame, 0, sizeof g_frame);
        gl_blit_frame(g_frame, SCREEN_W, SCREEN_H, vx, vy, vw, vh, cw, ch);
    }
#ifdef SDL_PLATFORM_ANDROID
    ui_draw(cw, ch);   /* draws the on-screen pad too (sdl_pad_view) */
#else
    fps_overlay_draw(vx, vy, vw, cw, ch);
    draw_controls(cw, ch);
    menu_show(vx, vy, vw, vh, cw, ch);
    if (multi_prompt_open() || gkb_has_ui()) { if (ui_has_font()) ui_draw_prompt(cw, ch); else g_no_font = 1; }
    ui_draw_toast(cw, ch);
    test_shot(cw, ch);
#endif
    {   /* on the thread that owns the context: 1 shows every picture in turn, 0 lets a newer one replace it unseen */
        static int have;
        const int want = g_swap_want;
        if (want != have) { have = want; if (!SDL_GL_SetSwapInterval(want)) fprintf(stderr, "gl: swap interval %d: %s\n", want, SDL_GetError()); else fprintf(stderr, "gl: swap interval %d\n", want); }
    }
    SDL_GL_SwapWindow(g_win);
}

static void present_job(void *p) {
    g_pq = *(const pq_t *)p;
    present_gl();
#ifdef SDL_PLATFORM_ANDROID
    perf_hint_frame(PERF_ROLE_RENDER);
#endif
    __atomic_fetch_sub(&g_pq_busy, 1, __ATOMIC_RELEASE);
}

static void present(void) {
    int room = g_pq_max;
#ifdef SDL_PLATFORM_ANDROID
    static unsigned lost;
    if (!room) room = pq_limit(lost);
    lost = 0;
#endif
    if (__atomic_load_n(&g_pq_busy, __ATOMIC_ACQUIRE) >= room) { n_pq_full++; return; }
    uint32_t addr, stride, fmt;
    psp_display_get(&addr, &stride, &fmt);
#ifdef SDL_PLATFORM_ANDROID
    /* The game has shown nothing new since the last vblank: leave the picture up. Showing it again
       fills the window's buffer queue, the drawing thread then waits for the GPU before it can
       start the next frame, and one late frame becomes a second at half speed. Never two in a
       row, so the overlay and touch controls keep moving. */
    static uint64_t shown;
    static int left;
    const uint64_t flips = psp_display_flips();
    if (g_ge_mt && flips == shown && !left && !ui_is_open()) { left = 1; n_present_same++; return; }
    if (flips > shown + 1 && flips - shown < 60) lost = (unsigned)(flips - shown) - 1;   /* made, but never on the screen */
    shown = flips;
    left = 0;
#endif
    int cw = 0, ch = 0;
    SDL_GetWindowSizeInPixels(g_win, &cw, &ch);
    if (cw <= 0 || ch <= 0) return;
    layout(cw, ch);
    int vw = cw, vh = cw * SCREEN_H / SCREEN_W;
    if (vh > ch) { vh = ch; vw = ch * SCREEN_W / SCREEN_H; }
    {   /* Graphics > Aspect ratio */
        const float a = ui_aspect((float)cw / (float)ch);
        if (a > 0.0f) {
            vw = cw; vh = (int)((float)cw / a + 0.5f);
            if (vh > ch) { vh = ch; vw = (int)((float)ch * a + 0.5f); if (vw > cw) vw = cw; }
        }
    }
    g_vx = (cw - vw) / 2; g_vy = (ch - vh) / 2; g_vw = vw; g_vh = vh;
    fps_overlay_make();
    menu_make();
    const pq_t q = { addr, stride, fmt, cw, ch, vw, vh };
    if (!g_ge_mt) { g_pq = q; present_gl(); return; }
    pq_t *slot = &g_pqs[g_pq_n++ % 4];
    *slot = q;
    __atomic_fetch_add(&g_pq_busy, 1, __ATOMIC_ACQ_REL);
    psp_ge_call(present_job, slot, 0);
}

static void menu_apply(int fx);

static uint64_t g_diag_t0, g_diag_present_ns, g_diag_vb, g_diag_flips0;
static void diag_note(uint64_t present_ns) {
    const uint64_t now = SDL_GetTicksNS();
    if (!g_diag_t0) { g_diag_t0 = now; g_diag_flips0 = psp_display_flips(); return; }
    g_diag_present_ns += present_ns;
    if (++g_diag_vb % 600) return;
    const uint64_t rep0 = SDL_GetTicksNS();
    const double secs = (double)(now - g_diag_t0) / 1e9;
    const uint64_t flips = psp_display_flips();
    fprintf(stderr, "diag: %.1f s: %.1f game frames a second; presenting took %.1f%% of the time (%.2f ms a vblank)\n",
            secs, secs > 0 ? (double)(flips - g_diag_flips0) / secs : 0.0,
            secs > 0 ? 100.0 * (double)g_diag_present_ns / 1e9 / secs : 0.0,
            (double)g_diag_present_ns / 1e6 / 600.0);
    if (n_pq_full) fprintf(stderr, "  pictures left out   %llu, the ones before were not done\n", (unsigned long long)n_pq_full);
    if (n_pq_two) fprintf(stderr, "  two pictures wait   %llu vblanks\n", (unsigned long long)n_pq_two);
    if (n_present_same) fprintf(stderr, "  pictures left up    %llu vblanks with nothing new from the game\n", (unsigned long long)n_present_same);
    gl_ge_report(stderr);
    hitch_report(stderr);
    texfetch_save();
    psp_ge_thread_report(stderr);
    audio_report(stderr);
    fflush(stderr);
    {   /* the report itself must never cost a frame */
        const double ms = (double)(SDL_GetTicksNS() - rep0) / 1e6;
        if (ms > 3.0) hitch_note("the status report took %.1f ms", ms);
    }
    g_diag_t0 = now; g_diag_flips0 = flips; g_diag_present_ns = 0;
}

#ifndef SDL_PLATFORM_ANDROID
/* Testing with no window focus (PSP2I_TEST=1): <data>/test_pad holds "hex-buttons vblanks [stick-x stick-y]" lines, played one after
   another; test_keys is typed into Multi Mode's prompt; test_shot asks for a picture (test_shot.bmp). */
static int path_exists(const char *p);
static int g_test = -1;
static volatile int g_test_shot;
static uint32_t test_pad(uint8_t *ax, uint8_t *ay) {
    static struct { uint32_t bits; int n, x, y; } q[256];
    static int head, count;
    static unsigned tick;
    if (g_test < 0) { const char *e = getenv("PSP2I_TEST"); g_test = e && *e == '1'; }
    if (!g_test) return 0;
    char p[1100], line[256];
    if (tick++ % 10 == 0) {
        snprintf(p, sizeof p, "%s/test_pad", g_base);
        FILE *f = head == count ? fopen(p, "r") : NULL;
        if (f) {
            head = count = 0;
            while (count < 256 && fgets(line, sizeof line, f)) { q[count].x = q[count].y = 128; if (sscanf(line, "%x %d %d %d", &q[count].bits, &q[count].n, &q[count].x, &q[count].y) >= 2) count++; }
            fclose(f);
            remove(p);
        }
        snprintf(p, sizeof p, "%s/test_keys", g_base);
        if ((f = fopen(p, "r"))) {
            for (int c; (c = fgetc(f)) != EOF; ) multi_key(c == '\n' ? '\r' : c);
            fclose(f);
            remove(p);
        }
        snprintf(p, sizeof p, "%s/test_shot", g_base);
        if (path_exists(p)) { remove(p); g_test_shot = 1; }
    }
    if (head == count) return 0;
    const uint32_t b = q[head].bits;
    if (q[head].x != 128 || q[head].y != 128) { *ax = (uint8_t)q[head].x; *ay = (uint8_t)q[head].y; }
    if (--q[head].n <= 0) head++;
    return b;
}
static void test_shot(int cw, int ch) {
    if (!g_test_shot) return;
    g_test_shot = 0;
    char tp[1100];
    snprintf(tp, sizeof tp, "%s/test_panel", g_base);   /* holds a page number: that settings page is in the picture */
    FILE *tf = fopen(tp, "r");
    int tab = 0;
    if (tf) { if (fscanf(tf, "%d", &tab) == 1) ui_test_panel(&g_menu, cw, ch, tab); fclose(tf); }
    SDL_Surface *s = SDL_CreateSurface(cw, ch, SDL_PIXELFORMAT_RGBA32);
    if (!s) return;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glReadPixels(0, 0, cw, ch, GL_RGBA, GL_UNSIGNED_BYTE, s->pixels);
    SDL_FlipSurface(s, SDL_FLIP_VERTICAL);
    char p[1100], t[1110];
    snprintf(p, sizeof p, "%s/test_shot.bmp", g_base);
    snprintf(t, sizeof t, "%s.new", p);
    if (SDL_SaveBMP(s, t)) rename(t, p);
    SDL_DestroySurface(s);
}
#endif

/* Everywhere the same two buttons: the game's Circle chooses, its Cross goes back (the swap changes both places). */
static int text_frame(uint32_t b, int l2, int r2, int covered) {
    return gkb_frame(b, l2, r2, covered);
}

static int ask_frame(uint32_t b, uint8_t ax, uint8_t ay) {
    return multi_frame(b, menu_inputs_from_psp(b, ax, ay));
}

#ifdef SDL_PLATFORM_ANDROID
/* 120 fps needs a 120 Hz screen: Android is asked for one (Android 11 on), and until the screen really is that fast
   the game stays at 60. Once a vblank. */
static void fps_follow(void) {
    typedef int32_t (*fn_rate)(ANativeWindow *, float, int8_t);
    typedef int32_t (*fn_rate2)(ANativeWindow *, float, int8_t, int8_t);
    static fn_rate rate; static fn_rate2 rate2;
    static void *asked_win; static int init, asked, now, steady, slow, told;
    const int want = g_menu.fps;
    if (!init) {
        init = 1; now = framerate_target();
        void *lib = dlopen("libandroid.so", RTLD_NOW);
        if (lib) {
            rate = (fn_rate)dlsym(lib, "ANativeWindow_setFrameRate");
            rate2 = (fn_rate2)dlsym(lib, "ANativeWindow_setFrameRateWithChangeStrategy");
        }
    }
    ANativeWindow *nw = want == 120 || asked ? (ANativeWindow *)SDL_GetPointerProperty(SDL_GetWindowProperties(g_win), SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, NULL) : NULL;
    if (nw && ((want == 120) != asked || (asked && nw != asked_win))) {   /* a new window after a pause: again */
        asked = want == 120; asked_win = nw;
        const float hz = asked ? 120.0f : 0.0f;
        const int r = rate2 ? rate2(nw, hz, 0, 1) : rate ? rate(nw, hz, 0) : -1;   /* 1: even if the screen blinks once */
        fprintf(stderr, "screen: asked for %s (%d)\n", asked ? "120 Hz" : "its own rate", r);
    }
    const int fast = g_screen_hz > 100.0f, use = want == 120 && !fast ? 60 : want;
    if (want != 120) slow = told = 0;
    else if (fast) slow = 0;
    else if (++slow == 300 && !told) {   /* it had time to change */
        told = 1;
        ui_toast("The screen is not at 120 Hz, so the game stays at 60 fps.\nIf your device can do 120 Hz, turn it on in its display settings.", 8000);
    }
    if (use == now) { steady = 0; return; }
    if ((want == 120 || now == 120) && ++steady < 30) return;   /* not back and forth while the screen changes */
    steady = 0; now = use;
    framerate_set(use);
}
#endif

static void on_vblank(void) {
    pump_events();
    framerate_set_menu(!target_lock_playing());
#ifdef SDL_PLATFORM_ANDROID
    fps_follow();
#endif
    uint8_t ax = 128, ay = 128, rx = 128, ry = 128, tx, ty;
    uint32_t pad = pad_state(&ax, &ay, &rx, &ry);
#ifndef SDL_PLATFORM_ANDROID
    pad |= test_pad(&ax, &ay);
#endif
    const uint8_t pax = ax, pay = ay;
#ifdef SDL_PLATFORM_ANDROID
    {
        static int sounds_saved, sounds_wait;
        if (!sounds_saved && ++sounds_wait % 300 == 0) {   /* the launcher's menu sounds, from this copy of the game */
            char sd[1000];
            const char *own = SDL_GetAndroidInternalStoragePath();
            snprintf(sd, sizeof sd, "%s/menu_sounds", own ? own : "");
            sounds_saved = !own || menu_sounds_save(sd);
        }
        int npads = 0;
        for (int i = 0; i < MAX_PADS; i++) if (g_pad[i]) npads++;
        g_touch_shown = g_touch_on && ui_touch_controls_visible(npads);
        touch_state(&tx, &ty);
        if (!g_touch_shown) { tx = ty = 128; g_touch_bits = 0; g_touch_x = 0; g_knob2_x = g_knob2_y = 0; g_out2_x = g_out2_y = 0; }
        if (tx != 128 || ty != 128) { ax = tx; ay = ty; }
        /* the full layout's extra buttons act exactly like a gamepad's */
        if (g_touch_x & X_L2) { pad |= P_L; g_l2 = 1; }
        if (g_touch_x & X_R2) { pad |= P_R; g_r2 = 1; }
        if (g_touch_x & X_R3) { g_r3 = 1; if (g_r3_lock) pad |= P_L; }
        if (g_touch_x & X_L3) g_l3 = 1;
        if (g_out2_x != 0.0f || g_out2_y != 0.0f) { rx = (uint8_t)(128 + (int)(g_out2_x * 127.0f)); ry = (uint8_t)(128 + (int)(g_out2_y * 127.0f)); }
        (void)pax; (void)pay;
        const int toggle = (g_menu_latched & MI_TOGGLE) || g_pad_toggle_edge();
        g_menu_latched = 0;
        int fx = g_menu_fx;
        g_menu_fx = 0;
        {   /* debug: a file named dump_now in the data folder dumps the next frame's draws */
            static unsigned dn;
            { extern volatile int texpack_watch; if (texpack_watch > 0 && --texpack_watch == 0) fprintf(stderr, "texwatch: end\n"); }
            if (++dn % 30 == 0) {
                char dp[1100];
                snprintf(dp, sizeof dp, "%s/dump_now", g_base);
                struct stat dst;
                if (stat(dp, &dst) == 0) {
                    remove(dp);
                    snprintf(dp, sizeof dp, "%s/logs/draws.txt", g_base);
                    extern void psp_gpu_dump_next_frame(const char *path);
                    psp_gpu_dump_next_frame(dp);
                }
                snprintf(dp, sizeof dp, "%s/dump_scene", g_base);
                if (stat(dp, &dst) == 0) {   /* debug: the geometry of one frame */
                    remove(dp);
                    snprintf(dp, sizeof dp, "%s/logs/scene.bin", g_base);
                    extern void gl_ge_capture_scene(const char *path);
                    gl_ge_capture_scene(dp);
                }
                snprintf(dp, sizeof dp, "%s/dump_ram", g_base);
                if (stat(dp, &dst) == 0) {   /* debug: the game's memory, to check where cheats write */
                    remove(dp);
                    snprintf(dp, sizeof dp, "%s/logs/ram.bin", g_base);
                    FILE *rf = fopen(dp, "wb");
                    if (rf) { fwrite(psp_mem.ram, 1, 0x02000000, rf); fclose(rf); }
                    snprintf(dp, sizeof dp, "%s/logs/vram.bin", g_base);   /* and video memory: textures the game keeps there */
                    rf = fopen(dp, "wb");
                    if (rf) { fwrite(psp_mem.vram, 1, 0x00200000, rf); fclose(rf); }
                }
                snprintf(dp, sizeof dp, "%s/set_now", g_base);
                if (stat(dp, &dst) == 0) {   /* debug: apply settings lines from a file, no input needed */
                    extern void ui_set_now(const char *path);
                    ui_set_now(dp); remove(dp);
                }
                snprintf(dp, sizeof dp, "%s/watch_tex", g_base);
                if (stat(dp, &dst) == 0) {   /* debug: log every texture drawn for 15 s */
                    remove(dp);
                    extern volatile int texpack_watch; extern int texpack_watch_gen;
                    texpack_watch_gen++; texpack_watch = 900;
                    fprintf(stderr, "texwatch: start\n");
                }
                /* debug: a file named reload_tex reloads the HD texture pack (edited/new PNGs, textures.ini) */
                snprintf(dp, sizeof dp, "%s/reload_tex", g_base);
                if (stat(dp, &dst) == 0) { remove(dp); extern void gl_ge_reload_pack(void); gl_ge_reload_pack(); }
            }
        }
        uint32_t to_ui = pad | g_touch_bits;
        uint32_t kb = to_ui & ~(uint32_t)(P_L | P_R);   /* L1/R1 alone: L2, R2 and R3 press L and R as well */
        if (g_l1 || (g_touch_bits & P_L)) kb |= P_L;
        if (g_r1 || (g_touch_bits & P_R)) kb |= P_R;
        if (text_frame(kb, g_l2, g_r2, ui_is_open())) { to_ui = 0; g_touch_bits = 0; g_r1 = g_r2 = g_l1 = g_l2 = g_r3 = g_l3 = 0; }
        const int asking = ask_frame(to_ui, multi_prompt_open() ? 128 : ax, multi_prompt_open() ? 128 : ay);
        if (asking) { to_ui = 0; g_r1 = g_r2 = g_l1 = g_l2 = g_r3 = g_l3 = 0; ax = ay = rx = ry = 128; }
        ui_set_in_play(target_lock_in_play());
        const uint32_t game = ui_frame(to_ui, npads, toggle && !asking, &fx);
#ifdef PSP2I_PAREC
        parec_frame(game, g_r1, g_r2);
#endif
        menu_apply(fx);
        if (ui_is_open()) { ax = ay = 128; if (!ui_small()) rx = ry = 128; }
        if (!g_menu.rs_on) rx = ry = 128;
        cheats_tick(game);
        eyepatch_frame();
        tint_frame();
        mods_frame();
        if (chat_open_now()) {   /* the chat: L1 and R1 are its L and R (language pages); L2, R2 and R3 do nothing, no lock or R arts */
            extra_pa_frame(game, 0, 0, 0, 1);
            target_lock_reset();
            const int l = g_l1 || (g_touch_bits & P_L), r = g_r1 || (g_touch_bits & P_R);
            psp_ctrl_set((game & ~(P_L | P_R)) | (l ? P_L : 0) | (r ? P_R : 0), ax, ay);
        } else {
            /* Additional PA mod, in play (not in a menu, cutscene or our panel): L1 calls the extra arts (L+Triangle,
               L+Square), so R1 and R2 are both the game's own R again (left-hand weapon, guard), and the lock-on that
               L1 had is on L2 and R3 only. Everywhere else the buttons are the game's own. */
            uint32_t g2 = game; int arts = 0, game_r = g_r1 || g_r2;
            static int lmode_was = -1;
            const int lmode = extra_pa_on() && !ui_is_open() && target_lock_in_play();
            if (lmode) { arts = g_l1; g2 = (g2 & ~P_L) | ((g_l2 || g_r3 || (g_touch_bits & P_L)) ? P_L : 0); }
            if (lmode != lmode_was) { lmode_was = lmode; fprintf(stderr, "extra pa: %s\n", lmode ? "in play: L1 = extra arts, R1/R2 = R, lock-on on L2 and R3" : "not in play: the buttons are the game's own"); }
            extra_pa_play(lmode);
            const uint32_t to_game = extra_pa_frame(g2, arts, game_r, (g_touch_bits & P_R) != 0, ui_is_open());
            {   /* L3: first person (the game's L + Right), on a new press, in play */
                static int l3_was;
                if (g_l3 && !l3_was && !ui_is_open() && (target_lock_in_play() || target_lock_fp_on())) target_lock_first_person();
                l3_was = g_l3;
            }
            psp_ctrl_set(ui_is_open() ? to_game : target_lock_palette_filter(target_lock_fp_buttons(target_lock_buttons(target_lock_dpad(to_game, target_lock_in_play())))), ax, ay);   /* L target lock: Hold or Toggle */
        }
        camera_set_stick(rx, ry);
        {   /* the right stick turns the character only where the field camera is not running */
            static uint64_t last_calls; static int quiet;
            const uint64_t calls = camera_input_calls();
            quiet = calls != last_calls ? 0 : quiet < 1000 ? quiet + 1 : quiet;
            last_calls = calls;
            gl_ge_set_turn(quiet >= 20 ? camera_x() : 0.0f, quiet >= 20);
            static int was = -1;
            if ((quiet >= 20) != was) { was = quiet >= 20; fprintf(stderr, "turn: the right stick %s\n", was ? "turns the character (no field camera)" : "moves the camera"); }
        }
        const uint64_t p0 = SDL_GetTicksNS();
        present();
        diag_note(SDL_GetTicksNS() - p0);
        perf_hint_frame(PERF_ROLE_GAME);
        return;
    }
#endif
    touch_state(&tx, &ty);
    if (tx != 128 || ty != 128) { ax = tx; ay = ty; }
    const int typing = text_frame(pad | g_touch_bits, g_l2, g_r2, g_menu.open);
    if (typing) { pad = 0; g_touch_bits = 0; }
    if (gkb_has_ui()) {   /* a test of the Android keyboard: a file named test_call stands for a tap on its button */
        ui_set_in_play(target_lock_in_play());
        static unsigned n;
        char cp[1100];
        struct stat cst;
        snprintf(cp, sizeof cp, "%s/test_call", g_base);
        if (++n % 15 == 0 && stat(cp, &cst) == 0) { remove(cp); gkb_call(); }
        snprintf(cp, sizeof cp, "%s/test_name", g_base);
        if (n % 15 == 0 && stat(cp, &cst) == 0) { remove(cp); fprintf(stderr, "name: keyboard %s\n", gkb_name_open() ? "opened" : "not opened"); }
        const int said = gkb_name_said();
        if (said) fprintf(stderr, "name: said %d\n", said);
        snprintf(cp, sizeof cp, "%s/test_type", g_base);   /* a text for the open keyboard, or #F801 for a colour */
        FILE *yf = n % 15 == 0 ? fopen(cp, "r") : NULL;
        if (yf) {
            char yt[61] = "";
            const size_t yn = fread(yt, 1, 60, yf);
            fclose(yf); remove(cp);
            if (yt[0] == '#') gkb_fn(GKF_INK, (int)strtol(yt + 1, NULL, 16));
            else for (size_t i = 0; i < yn; i++) gkb_type(yt[i] == '\n' ? '\r' : yt[i]);
        }
        snprintf(cp, sizeof cp, "%s/test_tap", g_base);    /* x y in thousandths of the window */
        FILE *tf = n % 15 == 0 ? fopen(cp, "r") : NULL;
        if (tf) {
            int tx = 0, ty = 0, tw = 0, th = 0;
            if (fscanf(tf, "%d %d", &tx, &ty) == 2) { SDL_GetWindowSizeInPixels(g_win, &tw, &th); ui_touch(0, 77, (float)(tx * tw) / 1000, (float)(ty * th) / 1000); ui_touch(2, 77, (float)(tx * tw) / 1000, (float)(ty * th) / 1000); }
            fclose(tf); remove(cp);
        }
        snprintf(cp, sizeof cp, "%s/test_buttons", g_base);   /* holds the button type, + 4: Circle and Cross swapped */
        FILE *bf = n % 15 == 0 ? fopen(cp, "r") : NULL;
        if (bf) { int t = 0; if (fscanf(bf, "%d", &t) != 1) t = 0; fclose(bf); remove(cp); btn_set_type(t & 3); g_swap_oc = g_menu.swap_oc = t >> 2 & 1; btn_set_swap(g_swap_oc); gl_ge_reload_pack(); }
        snprintf(cp, sizeof cp, "%s/set_now", g_base);        /* settings lines, applied at once */
        if (n % 15 == 0 && stat(cp, &cst) == 0) { extern void ui_set_now(const char *path); ui_set_now(cp); remove(cp); }
        snprintf(cp, sizeof cp, "%s/test_watch", g_base);     /* logs every texture drawn from now on */
        if (n % 15 == 0 && remove(cp) == 0) { extern volatile int texpack_watch; extern int texpack_watch_gen; texpack_watch_gen++; texpack_watch = 1 << 20; fprintf(stderr, "texwatch: start\n"); }
        snprintf(cp, sizeof cp, "%s/test_join", g_base);   /* holds 0 join, 1 host or 2 password: that window opens */
        FILE *jf = n % 15 == 0 ? fopen(cp, "r") : NULL;
        if (jf) { int kind = 0; if (fscanf(jf, "%d", &kind) != 1) kind = 0; fclose(jf); remove(cp); multi_test_prompt(kind); }
    }
    const int asking = ask_frame(pad | g_touch_bits, typing ? 128 : pax, typing ? 128 : pay);
    if (asking) { pad = 0; g_touch_bits = 0; g_menu_latched = 0; ax = ay = rx = ry = 128; }
    const uint32_t held = asking ? 0 : menu_inputs_from_psp(pad, pax, pay) | (g_pad_toggle ? MI_TOGGLE : 0);
    const int fx = menu_update(&g_menu, held, g_menu_latched) | g_menu_fx;
    g_menu_latched = 0;
    g_menu_fx = 0;
    menu_apply(fx);
    const uint32_t game = menu_filter_game(&g_menu, pad | g_touch_bits);
    if (g_menu.open) { ax = ay = rx = ry = 128; }
    if (!g_menu.rs_on) rx = ry = 128;
    psp_ctrl_set(game, ax, ay);
    camera_set_stick(rx, ry);
    const uint64_t p0 = SDL_GetTicksNS();
    present();
    diag_note(SDL_GetTicksNS() - p0);
}

static void *gl_get(const char *name) { return (void *)SDL_GL_GetProcAddress(name); }

#ifdef SDL_PLATFORM_ANDROID
static int android_data_folder(char *out, size_t cap);
#endif

/* the last runs' logs stay: logs/old/<name>_1.txt is the run before this one, up to _8 */
static void logs_keep(const char *name) {
    char a[1200], b[1200];
    snprintf(a, sizeof a, "%s/logs/old", g_base);
    mkdir(a, 0777);
    for (int i = 8; i > 1; i--) {
        snprintf(a, sizeof a, "%s/logs/old/%s_%d.txt", g_base, name, i - 1);
        snprintf(b, sizeof b, "%s/logs/old/%s_%d.txt", g_base, name, i);
        rename(a, b);
    }
    snprintf(a, sizeof a, "%s/logs/%s.txt", g_base, name);
    snprintf(b, sizeof b, "%s/logs/old/%s_1.txt", g_base, name);
    rename(a, b);
}
static void find_base(void) {
    const char *env = getenv("PSP2I_DATA");
#ifdef SDL_PLATFORM_ANDROID
    char folder[1024];
    const char *p = env && *env ? env : android_data_folder(folder, sizeof folder) ? folder : NULL;
    if (!p) { SDL_Quit(); exit(0); }
#else
    const char *p = env && *env ? env : SDL_GetBasePath();
#endif
    snprintf(g_base, sizeof g_base, "%s", p ? p : ".");
    const size_t n = strlen(g_base);
    if (n > 1 && (g_base[n - 1] == '/' || g_base[n - 1] == '\\')) g_base[n - 1] = '\0';
}

static char g_iso_path[1024];
static float g_rs_speed = 1.0f;
static int  g_rs_on = 1;
static int  g_vol[VOL_N] = { VOL_STEPS, VOL_STEPS, VOL_STEPS };
static int  g_touch_color = TOUCH_DEFAULT, g_touch_alpha = TOUCH_ALPHA_DEFAULT;

static int pct_step(const char *s) {
    const int v = (atoi(s) + 5) / 10;
    return v < 0 ? 0 : v > VOL_STEPS ? VOL_STEPS : v;
}

static int g_rscale = RS_NATIVE;   /* render scale: RS_NATIVE, RS_720P or RS_1080P; applied at start */

static int read_ini(int *fps) {
    char path[1100], line[1100];
    snprintf(path, sizeof path, "%s/psp2i.ini", g_base);
    FILE *f = fopen(path, "r");
    enemy_pitch_enable(1);   /* on unless the settings say off */
#ifdef SDL_PLATFORM_ANDROID
    /* a new player starts with the sub palette on the direction keys; settings from before that choice existed keep the camera */
    ui_ini_line(f ? "dpad_in_play=camera" : "dpad_in_play=palette");
#endif
    if (!f) return 0;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = '\0';
#ifdef SDL_PLATFORM_ANDROID
        if (ui_ini_line(line)) continue;
#else
        if (!strncmp(line, "psu_music=", 10)) { psu_music_enable(!strncmp(line + 10, "on", 2)); continue; }
        if (!strncmp(line, "aspect_ratio=", 13)) { ui_ini_line(line); continue; }
        if (!strncmp(line, "enemy_pitch=", 12)) { enemy_pitch_enable(!strncmp(line + 12, "on", 2)); continue; }
        if (!strncmp(line, "psu_effects=", 12)) { psu_sfx_enable(!strncmp(line + 12, "on", 2)); continue; }
#endif
        if (multi_ini_line(line)) continue;
        if (!strncmp(line, "fps=", 4)) *fps = framerate_normalize(atoi(line + 4));
        else if (!strncmp(line, "render_scale=", 13))
            g_rscale = menu_render_scale_parse(line + 13);
        else if (!strncmp(line, "touch=", 6)) g_touch_on = strncmp(line + 6, "off", 3) != 0;
        else if (!strncmp(line, "fps_counter=", 12)) g_fps_on = strncmp(line + 12, "off", 3) != 0;
        else if (!strncmp(line, "ge_thread=", 10)) g_ge_thread_ini = strncmp(line + 10, "off", 3) != 0;
        else if (!strncmp(line, "swap_circle_cross=", 18)) g_swap_oc = !strncmp(line + 18, "on", 2);
        else if (!strncmp(line, "iso=", 4)) snprintf(g_iso_path, sizeof g_iso_path, "%s", line + 4);
        else if (!strncmp(line, "rs_speed=", 9)) g_rs_speed = (float)atof(line + 9);
        else if (!strncmp(line, "right_stick=", 12)) g_rs_on = strncmp(line + 12, "off", 3) != 0;
        else if (!strncmp(line, "volume_master=", 14)) g_vol[VOL_MASTER] = pct_step(line + 14);
        else if (!strncmp(line, "volume_music=", 13)) g_vol[VOL_MUSIC] = pct_step(line + 13);
        else if (!strncmp(line, "volume_sfx=", 11)) g_vol[VOL_SFX] = pct_step(line + 11);
        else if (!strncmp(line, "touch_color=", 12)) { const int c = menu_touch_color_parse(line + 12); if (c >= 0) g_touch_color = c; }
        else if (!strncmp(line, "touch_opacity=", 14)) {
            const int a = pct_step(line + 14);
            g_touch_alpha = a < TOUCH_ALPHA_MIN ? TOUCH_ALPHA_MIN : a;
        }
    }
    fclose(f);
    return 1;
}

static int path_exists(const char *p) { return SDL_GetPathInfo(p, NULL); }

/* The game's system message box (sceUtilityMsgDialog), e.g. "no save data": shown natively.
   Runs on the game's thread, which waits for the answer as the PSP's dialog would. */
static int g_save_keys;        /* the keys file was read */
static char g_save_keys_bad[160];   /* why the game cannot use the one there is ("" if it can) */

static void ms_log_line(const char *line) { fprintf(stderr, "ms: %s\n", line); }

static int msgdialog_show(const char *text_in, int yes_no, int default_no) {
    if (!yes_no && strstr(text_in, "no saved data")) {   /* a toast: nothing to answer, the game goes back to its menu */
        char t[300];
        if (!psp_savedata_unreadable()) snprintf(t, sizeof t, "There is no saved data");
#ifdef PSP2I_BUILTIN_KEYS
        else snprintf(t, sizeof t, "This save could not be opened\nWhy: %s. The save is not changed", g_save_keys ? "your keys file does not fit it" : "it is damaged");
#else
        else if (g_save_keys_bad[0]) snprintf(t, sizeof t, "This save is locked: your keys file was rejected\nWhy: %s", g_save_keys_bad);
        else if (g_save_keys) snprintf(t, sizeof t, "This save is locked: your keys file does not fit it\nWhy: its keys are not the PSP's real ones. The save is not changed");
        else snprintf(t, sizeof t, "This save is locked: there is no keys file\n"
#ifdef SDL_PLATFORM_ANDROID
                      "What to do: Settings > Saves > No keys file?"
#else
                      "Turn EncryptSave off in PPSSPP and save again, or add a psp_keys.txt to the keys folder"
#endif
                      );
#endif
        ui_toast(t, 7000);
        return PSP_MSGDIALOG_YES;
    }
    const char *text = text_in;
    const SDL_MessageBoxButtonData yn[] = {
        { default_no ? 0 : SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, PSP_MSGDIALOG_YES, "Yes" },
        { (default_no ? SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT : 0) | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, PSP_MSGDIALOG_NO, "No" },
    };
    const SDL_MessageBoxButtonData ok[] = {
        { SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, PSP_MSGDIALOG_YES, "OK" },
    };
    const SDL_MessageBoxData box = {
        SDL_MESSAGEBOX_INFORMATION, NULL, "Phantasy Star Portable 2 Infinity", text,
        yes_no ? 2 : 1, yes_no ? yn : ok, NULL
    };
    int pressed = 0;
    if (!SDL_ShowMessageBox(&box, &pressed) || pressed <= 0) {
        fprintf(stderr, "psp2i: message box failed (%s): \"%s\"\n", SDL_GetError(), text);
        return default_no ? PSP_MSGDIALOG_NO : PSP_MSGDIALOG_YES;
    }
    return pressed;
}

#ifdef SDL_PLATFORM_ANDROID
#include <jni.h>

static jclass activity_class(JNIEnv **env) {
    *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jobject act = (jobject)SDL_GetAndroidActivity();
    if (!*env || !act) return NULL;
    jclass c = (**env)->GetObjectClass(*env, act);
    (**env)->DeleteLocalRef(*env, act);
    return c;
}

/* why: 0 = open the saved ISO; otherwise ask again and say why the last one was refused (ISO_* below) */
static int android_open_iso(int why) {
    JNIEnv *env;
    jclass c = activity_class(&env);
    if (!c) return -1;
    jmethodID m = (*env)->GetStaticMethodID(env, c, "openGameImage", "(I)I");
    const int fd = m ? (*env)->CallStaticIntMethod(env, c, m, (jint)why) : -1;
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, c);
    return fd;
}

static int android_copy_fonts(void) {
    JNIEnv *env;
    jclass c = activity_class(&env);
    if (!c) return 0;
    jmethodID m = (*env)->GetStaticMethodID(env, c, "copyFonts", "()Z");
    const int ok = m ? (*env)->CallStaticBooleanMethod(env, c, m) : 0;
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, c);
    return ok;
}

/* Settings > Saves: PSP2iActivity.importSaves / importKeys open the system picker and copy; on a thread of
   its own so the game keeps running while the picker is up */
static int import_thread(void *arg) {
    JNIEnv *env;
    jclass c = activity_class(&env);
    if (!c) return 0;
    const intptr_t what = (intptr_t)arg;   /* 0 saves, 1 keys file, 2 HD texture pack, 3 the guide for saves without keys, 4 PSU's music and sounds, 5 mods */
    jmethodID m = (*env)->GetStaticMethodID(env, c, what == 5 ? "importMods" : what == 4 ? "importPsu" : what == 3 ? "saveGuide" : what == 2 ? "importTextures" : what == 1 ? "importKeys" : "importSaves", "()V");
    if (m) (*env)->CallStaticVoidMethod(env, c, m);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, c);
    return 0;
}
/* PSP2iActivity's checks and messages for imports */
JNIEXPORT jstring JNICALL Java_com_psp2i_recomp_PSP2iActivity_keysProblem(JNIEnv *env, jclass c, jbyteArray file) {
    char why[160];
    (void)c;
    const jsize n = (*env)->GetArrayLength(env, file);
    jbyte *b = (*env)->GetByteArrayElements(env, file, NULL);
    if (!b) return NULL;
    const int bad = savekeys_problem((const uint8_t *)b, (size_t)n, why, sizeof why);
    (*env)->ReleaseByteArrayElements(env, file, b, JNI_ABORT);
    return bad ? (*env)->NewStringUTF(env, why) : NULL;
}
JNIEXPORT jboolean JNICALL Java_com_psp2i_recomp_PSP2iActivity_sfoEncrypted(JNIEnv *env, jclass c, jbyteArray file) {
    (void)c;
    const jsize n = (*env)->GetArrayLength(env, file);
    jbyte *b = (*env)->GetByteArrayElements(env, file, NULL);
    if (!b) return JNI_FALSE;
#ifdef PSP2I_BUILTIN_KEYS
    const int e = 0;   /* the game opens these itself */
#else
    const int e = savekeys_sfo_encrypted((const uint8_t *)b, (size_t)n);
#endif
    (*env)->ReleaseByteArrayElements(env, file, b, JNI_ABORT);
    return e ? JNI_TRUE : JNI_FALSE;
}
JNIEXPORT void JNICALL Java_com_psp2i_recomp_PSP2iActivity_gameToast(JNIEnv *env, jclass c, jstring text) {
    (void)c;
    const char *t = (*env)->GetStringUTFChars(env, text, NULL);
    if (t) { ui_toast(t, 7000); (*env)->ReleaseStringUTFChars(env, text, t); }
}
JNIEXPORT jboolean JNICALL Java_com_psp2i_recomp_PSP2iActivity_psuWants(JNIEnv *env, jclass c, jstring name) {
    (void)c;
    const char *n = (*env)->GetStringUTFChars(env, name, NULL);
    const int yes = n && psu_import_wants(n);
    if (n) (*env)->ReleaseStringUTFChars(env, name, n);
    return yes ? JNI_TRUE : JNI_FALSE;
}
JNIEXPORT void JNICALL Java_com_psp2i_recomp_PSP2iActivity_psuUnpacking(JNIEnv *env, jclass c, jint percent) {
    (void)env; (void)c;
    psu_import_unpacking(percent);
}
JNIEXPORT jstring JNICALL Java_com_psp2i_recomp_PSP2iActivity_psuImport(JNIEnv *env, jclass c, jstring folder, jstring data) {
    char msg[240] = "";
    (void)c;
    const char *from = (*env)->GetStringUTFChars(env, folder, NULL), *to = (*env)->GetStringUTFChars(env, data, NULL);
    if (from && to) {
        ui_psu_on(psu_import(from, to, msg, sizeof msg));
    }
    if (from) (*env)->ReleaseStringUTFChars(env, folder, from);
    if (to) (*env)->ReleaseStringUTFChars(env, data, to);
    return (*env)->NewStringUTF(env, msg);
}
JNIEXPORT void JNICALL Java_com_psp2i_recomp_PSP2iActivity_modsChanged(JNIEnv *env, jclass c) { (void)env; (void)c; mods_changed(); }
void android_import(int what) {   /* the Java side ignores a second press while its picker is up */
    SDL_Thread *t = SDL_CreateThread(import_thread, "import", (void *)(intptr_t)what);
    if (t) SDL_DetachThread(t);
}

static void android_setup_textures(void) {   /* first run: offers to unpack the HD texture pack zip (PSP2iActivity.setupTextures) */
    JNIEnv *env;
    jclass c = activity_class(&env);
    if (!c) return;
    jmethodID m = (*env)->GetStaticMethodID(env, c, "setupTextures", "()Z");
    if (m) (*env)->CallStaticBooleanMethod(env, c, m);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, c);
}

static void android_setup_done(void) {   /* closes the first-run screen (PSP2iActivity.setupDone) */
    JNIEnv *env;
    jclass c = activity_class(&env);
    if (!c) return;
    jmethodID m = (*env)->GetStaticMethodID(env, c, "setupDone", "()V");
    if (m) (*env)->CallStaticVoidMethod(env, c, m);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, c);
}

static int android_data_folder(char *out, size_t cap) {
    JNIEnv *env;
    jclass c = activity_class(&env);
    if (!c) return 0;
    jmethodID m = (*env)->GetStaticMethodID(env, c, "dataFolder", "()Ljava/lang/String;");
    jstring s = m ? (jstring)(*env)->CallStaticObjectMethod(env, c, m) : NULL;
    if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionClear(env); s = NULL; }
    int ok = 0;
    if (s) {
        const char *u = (*env)->GetStringUTFChars(env, s, NULL);
        if (u) {
            snprintf(out, cap, "%s", u);
            ok = out[0] != '\0';
            (*env)->ReleaseStringUTFChars(env, s, u);
        }
        (*env)->DeleteLocalRef(env, s);
    }
    (*env)->DeleteLocalRef(env, c);
    return ok;
}
#endif

static void audio_apply(void) {
    g_master = (float)g_menu.vol[VOL_MASTER] / VOL_STEPS;
    for (int i = 0; i < AUDIO_CHANNELS; i++) if (g_stream[i]) SDL_SetAudioStreamGain(g_stream[i], g_master);
    atrac_at3_set_gain((float)g_menu.vol[VOL_MUSIC] / VOL_STEPS);
    psp_sas_set_gain((float)g_menu.vol[VOL_SFX] / VOL_STEPS);
}

static void write_ini(void) {
    static const char *const OURS[] = { "fps=", "fps_counter=", "right_stick=", "rs_speed=", "volume_master=", "volume_music=", "volume_sfx=",
                                        "swap_circle_cross=", "touch_color=", "touch_opacity=", "adhoc_mode=",
                                        "adhoc_server=", "modern_server=", "nickname=", "render_scale=" };
    char path[1100], tmp[1110], line[1100];
    snprintf(path, sizeof path, "%s/psp2i.ini", g_base);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    FILE *out = fopen(tmp, "w");
    if (!out) { fprintf(stderr, "menu: cannot write %s\n", tmp); return; }
    FILE *in = fopen(path, "r");
    if (in) {
        while (fgets(line, sizeof line, in)) {
            int ours = 0;
            for (size_t k = 0; k < sizeof OURS / sizeof OURS[0] && !ours; k++) ours = !strncmp(line, OURS[k], strlen(OURS[k]));
            if (multi_ini_owns(line)) ours = 1;
#ifdef SDL_PLATFORM_ANDROID
            if (ui_ini_owns(line)) ours = 1;
#else
            if (!strncmp(line, "psu_music=", 10) || !strncmp(line, "psu_effects=", 12) || !strncmp(line, "enemy_pitch=", 12)) ours = 1;
#endif
            if (ours || !line[0]) continue;
            fputs(line, out);
            if (line[strlen(line) - 1] != '\n') fputc('\n', out);
        }
        fclose(in);
    }
    fprintf(out, "fps=%d\nfps_counter=%s\nright_stick=%s\nrs_speed=%.2f\n", g_menu.fps, g_menu.show_fps ? "on" : "off",
            g_menu.rs_on ? "on" : "off", (double)menu_rs_speed(&g_menu));
    fprintf(out, "volume_master=%d\nvolume_music=%d\nvolume_sfx=%d\n", g_menu.vol[VOL_MASTER] * 10, g_menu.vol[VOL_MUSIC] * 10,
            g_menu.vol[VOL_SFX] * 10);
    fprintf(out, "swap_circle_cross=%s\ntouch_color=%s\ntouch_opacity=%d\n", g_menu.swap_oc ? "on" : "off",
            menu_touch_color_name(g_menu.touch_color), g_menu.touch_alpha * 10);
#ifdef SDL_PLATFORM_ANDROID
    ui_ini_write(out);
#else
    fprintf(out, "psu_music=%s\npsu_effects=%s\nenemy_pitch=%s\n", psu_music_enabled() ? "on" : "off", psu_sfx_enabled() ? "on" : "off",
            enemy_pitch_enabled() ? "on" : "off");
#endif
    multi_ini_write(out);
    if (g_menu.render_scale == RS_NATIVE) fprintf(out, "render_scale=native\n");
    else fprintf(out, "render_scale=%dp\n", menu_render_scale_rows(g_menu.render_scale));
    fclose(out);
    remove(path);
    if (rename(tmp, path) != 0) fprintf(stderr, "menu: cannot replace %s\n", path);
}

static void menu_apply(int fx) {
    if (!fx) return;
    int save = 0;
    if (fx & MFX_FPS_CHANGED) {
#ifndef SDL_PLATFORM_ANDROID   /* there fps_follow does it */
        framerate_set(g_menu.fps);
#endif
        save = 1;
    }
    if (fx & MFX_SHOW_FPS) { g_fps_on = g_menu.show_fps; save = 1; }
    if (fx & MFX_RS_SPEED) { camera_set_speed(menu_rs_speed(&g_menu)); camera_set_speed_y(menu_rs_speed_y(&g_menu)); save = 1; }
    if (fx & MFX_RS_ON) save = 1;
    if (fx & MFX_AUDIO) { audio_apply(); save = 1; }
    if (fx & MFX_SWAP_OC) { g_swap_oc = g_menu.swap_oc; btn_set_swap(g_swap_oc); gl_ge_reload_pack(); save = 1; }
    if (fx & MFX_TOUCH) save = 1;
    if (fx & MFX_RENDER_SCALE) {
        fprintf(stderr, "menu: render scale %s (saved; used from the next start)\n", menu_render_scale_name(g_menu.render_scale));
        save = 1;
    }
    if (save) write_ini();
}

/* The game's code is compiled into this program, so only the EBOOT it was made from fits.
   The hash is over the code, the same one the setup script checks. */
enum { ISO_OK = 0, ISO_NOT_DISC = 1, ISO_OTHER_GAME = 2, ISO_ENCRYPTED = 3, ISO_OTHER_VERSION = 4 };
#define EBOOT_CODE_LO   0x08804040u
#define EBOOT_CODE_HI   0x08DFC170u
#define EBOOT_CODE_HASH 0xE94D5451B49E4AB4ull

static int eboot_problem(const uint8_t *b, size_t n) {
    if (n >= 4 && !memcmp(b, "~PSP", 4)) return ISO_ENCRYPTED;
    if (n < sizeof(Elf32_Ehdr) || memcmp(b, "\x7F" "ELF", 4) != 0) return ISO_OTHER_GAME;
    const Elf32_Ehdr *eh = (const Elf32_Ehdr *)b;
    for (unsigned i = 0; i < eh->phnum && (size_t)eh->phoff + (i + 1u) * eh->phentsize <= n; i++) {
        Elf32_Phdr ph;
        memcpy(&ph, b + eh->phoff + i * eh->phentsize, sizeof ph);
        if (ph.type != 1 || ph.vaddr > EBOOT_CODE_LO || EBOOT_CODE_HI > ph.vaddr + ph.filesz) continue;
        const size_t lo = ph.offset + (EBOOT_CODE_LO - ph.vaddr), hi = ph.offset + (EBOOT_CODE_HI - ph.vaddr);
        if (hi > n) break;
        uint64_t h = 0xCBF29CE484222325ull;
        for (size_t k = lo; k < hi; k++) h = (h ^ b[k]) * 0x100000001B3ull;
        return h == EBOOT_CODE_HASH ? ISO_OK : ISO_OTHER_VERSION;
    }
    return ISO_OTHER_VERSION;
}

static const char *eboot_problem_text(int why) {
    switch (why) {
    case ISO_ENCRYPTED: return "The game program (EBOOT.BIN) is encrypted. PSP2i needs a dump with a decrypted EBOOT.";
    case ISO_OTHER_GAME: return "That is not Phantasy Star Portable 2 Infinity (NPJH50332).";
    default: return "The game program (EBOOT.BIN) is not the version PSP2i was built from, so it cannot run it.";
    }
}

static uint8_t *find_game(const char *root, size_t *len) {
    char p[1300], msg[1600];
    snprintf(p, sizeof p, "%s/disc/PSP_GAME", root);
    const int extracted = path_exists(p);
    if (!extracted) {
#ifdef SDL_PLATFORM_ANDROID
        /* a decrypted EBOOT.BIN in the data folder stands in for the disc's own */
        snprintf(p, sizeof p, "%s/EBOOT.BIN", g_base);
        const int own_eboot = path_exists(p);
        for (int attempt = 0, why = 0; ; attempt++) {
            const int fd = android_open_iso(why);
            if (fd < 0) { fail("No game ISO was chosen."); return NULL; }
            FILE *f = fdopen(fd, "rb");
            if (f && psp_io_set_disc_image(f) == 0) {
                uint32_t l = 0;
                uint8_t *e = psp_io_disc_file("PSP_GAME/SYSDIR/EBOOT.BIN", &l);
                why = !e ? ISO_OTHER_GAME : eboot_problem(e, l);
                free(e);
                if (why == ISO_ENCRYPTED && own_eboot) why = ISO_OK;
                if (why == ISO_OK) break;
                psp_io_set_disc_image(NULL);
            } else {
                if (f) fclose(f);
                why = ISO_NOT_DISC;
            }
            fprintf(stderr, "psp2i: the chosen ISO was refused (reason %d)\n", why);
            if (attempt >= 5) { fail(why == ISO_NOT_DISC ? "That file is not a PSP disc image (.iso)." : eboot_problem_text(why)); return NULL; }
        }
#else
        if (!g_iso_path[0] || psp_io_open_disc_image(g_iso_path) != 0) {
            snprintf(msg, sizeof msg, "No game found.\n\nPut iso=<path to the game's .iso> in %s/psp2i.ini, "
                                      "or the extracted files in %s/disc/.", g_base, root);
            fail(msg);
            return NULL;
        }
#endif
    }
    snprintf(p, sizeof p, "%s/EBOOT.BIN", g_base);
    size_t n = 0;
    uint8_t *b = read_file(p, &n);
    if (b) fprintf(stderr, "eboot: %s\n", p);
    if (!b && extracted) {
        snprintf(p, sizeof p, "%s/disc/PSP_GAME/SYSDIR/EBOOT.BIN", root);
        b = read_file(p, &n);
    }
    if (!b && !extracted) {
        uint32_t l = 0;
        b = psp_io_disc_file("PSP_GAME/SYSDIR/EBOOT.BIN", &l);
        n = l;
    }
    if (!b) { fail("The disc has no PSP_GAME/SYSDIR/EBOOT.BIN."); return NULL; }
    {
        const int why = eboot_problem(b, n);
        if (why != ISO_OK) {
            if (why == ISO_ENCRYPTED) snprintf(msg, sizeof msg, "%s\n\nOr put a decrypted EBOOT.BIN in:\n%s", eboot_problem_text(why), g_base);
            else snprintf(msg, sizeof msg, "%s\n\nEBOOT.BIN was read from:\n%s", eboot_problem_text(why), path_exists(p) ? p : "the disc image");
            fail(msg);
            free(b);
            return NULL;
        }
    }

    snprintf(p, sizeof p, "%s/flash/font", root);
#ifdef SDL_PLATFORM_ANDROID
    {
        char skip[1100], dir[1100];
        snprintf(skip, sizeof skip, "%s/flash/.no_fonts", root);
        if (!path_exists(p) && !path_exists(skip) && !android_copy_fonts()) {
            snprintf(dir, sizeof dir, "%s/flash", root);
            SDL_CreateDirectory(dir);
            FILE *f = fopen(skip, "w");
            if (f) { fputs("PSP fonts skipped; delete this file to be asked for them again.\n", f); fclose(f); }
            fprintf(stderr, "psp2i: no PSP fonts (skipped; not asked again: %s)\n", skip);
        }
        android_setup_textures();
        android_setup_done();
    }
#else
    if (!path_exists(p)) fprintf(stderr, "psp2i: no fonts in %s; the game's text may not show\n", p);
#endif
    *len = n;
    return b;
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        fprintf(stderr, "psp2i: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    find_base();
    {
        char log[1100];
        snprintf(log, sizeof log, "%s/logs", g_base);
        mkdir(log, 0777);
        logs_keep("psp2i_log"); logs_keep("hitches");
        snprintf(log, sizeof log, "%s/logs/psp2i_log.txt", g_base);
        if (freopen(log, "w", stderr)) setvbuf(stderr, NULL, _IOLBF, 0);
        hitch_init(g_base);
        { char sp[1100]; snprintf(sp, sizeof sp, "%s/sun_areas.txt", g_base); gl_ge_sun_load(sp); }
        hitch_set_audio_counter(audio_dry_total);
        {   /* HD texture prefetch: learned lists live in <base>/cache */
            char cd[1100];
            snprintf(cd, sizeof cd, "%s/cache", g_base);
            mkdir(cd, 0777);
            texfetch_init(cd);
            gl_program_cache(cd);
            psp_io_set_disc_observer(texfetch_disc_read);
        }
        if (freopen(log, "a", stdout)) setvbuf(stdout, NULL, _IOLBF, 0);
        bglog_attach(stderr);   /* the SD card is written by threads of their own from here on */
        bglog_attach(stdout);
        bglog_crash_flush();
    }
    fprintf(stderr, "psp2i: build \"2026-12-13a android\"\n");
    fprintf(stderr, "psp2i: files in %s\n", g_base);
    int fps = 30;
    read_ini(&fps);

#ifdef PSP2I_GLES
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#else
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#ifdef __APPLE__
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
#else
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
#endif
#endif
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
#ifdef SDL_PLATFORM_ANDROID
    const SDL_WindowFlags wflags = SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#else
    const SDL_WindowFlags wflags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#endif
    g_win = SDL_CreateWindow("Phantasy Star Portable 2 Infinity Recompiled", SCREEN_W * 2, SCREEN_H * 2, wflags);
    g_gl = g_win ? SDL_GL_CreateContext(g_win) : NULL;
    if (!g_gl) { fprintf(stderr, "psp2i: no OpenGL context: %s\n", SDL_GetError()); fail("This device has no OpenGL ES 3.0."); return 1; }
    SDL_GL_MakeCurrent(g_win, g_gl);
    SDL_GL_SetSwapInterval(0);
    gl_ge_set_render_rows(menu_render_scale_rows(g_rscale));
    fprintf(stderr, "gl: render scale %s (%d rows)\n", menu_render_scale_name(g_rscale), menu_render_scale_rows(g_rscale));
#ifdef SDL_PLATFORM_ANDROID
    mods_init(g_base);
    textlog_init(g_base);
    dlc_text_init(g_base);
    pa_colour_init(g_base);
    extra_pa_init(g_base);
#ifdef PSP2I_PAREC
    parec_init(g_base);
#endif
    gl_ge_set_gpu_vertex(ui_gpu_vertex());
    {   /* HD texture pack (PPSSPP format): the game folder first, then PPSSPP's own folders */
        char d[1200];
        const char *const tries[] = { "%s/TEXTURES/NPJH50332", "%s/textures", NULL };
        int ok = 0;
        for (int i = 0; tries[i] && !ok; i++) { snprintf(d, sizeof d, tries[i], g_base); ok = texpack_open(d) > 0; }
        const char *const abs[] = { "/storage/emulated/0/Emu/PSP/PSP/TEXTURES/NPJH50332", "/storage/emulated/0/PSP/TEXTURES/NPJH50332",
                                    "/storage/emulated/0/PSP/TEXTURES/ULJM05732", NULL };
        for (int i = 0; abs[i] && !ok; i++) if ((ok = texpack_open(abs[i]) > 0)) snprintf(d, sizeof d, "%s", abs[i]);
        if (!ok) { texpack_reload(); fprintf(stderr, "texpack: no HD texture pack found\n"); snprintf(d, sizeof d, "%s/TEXTURES/NPJH50332", g_base); }
        texpack_set_dump(ui_texture_dump(), d);
        texpack_set_hdui(ui_hd_ui());
        font_hd_set(ui_hd_ui());
        { char fp[1100]; snprintf(fp, sizeof fp, "%s/fonts/ui.ttf", g_base); font_hd_set_font(fp); } font_hd_init();   /* dumps go next to the pack, in new/ */
        snprintf(d, sizeof d, "%s/movies", g_base);
        movie_hd_init(d);
        movie_hd_set(ui_hd_movies());
        gl_ge_set_movie_source(movie_hd_frame, movie_hd_release);
        psp_mpeg_set_csc_hook(movie_hd_csc);
    }
#else
    {   /* computers: the HD texture pack from the game folder, with its UI layer on */
        char d[1200];
        snprintf(d, sizeof d, "%s/TEXTURES/NPJH50332", g_base);
        if (texpack_open(d) <= 0) { snprintf(d, sizeof d, "%s/textures", g_base); if (texpack_open(d) <= 0) fprintf(stderr, "texpack: no HD texture pack found\n"); }
        texpack_set_hdui(1);
    }
#endif
    if (gl_load(gl_get) != 0 || gl_ge_init() != 0) { fail("OpenGL ES 3.0 setup failed; see logs/psp2i_log.txt."); return 1; }

    char root[1100];
    snprintf(root, sizeof root, "%s/GameData", g_base);
    if (psp_mem_init() != 0) { fail("Out of memory."); return 1; }
    psp_cpu_reset();
    size_t elf_len = 0;
    uint8_t *elf = find_game(root, &elf_len);
    if (!elf) return 1;
#ifdef SDL_PLATFORM_ANDROID
    /* Start the GE thread only after the setup pickers: while a picker is open the main
       thread is blocked in Java and cannot hand the context to the new window surface. */
    SDL_PumpEvents();
    SDL_GL_MakeCurrent(g_win, g_gl);
    if (g_ge_thread_ini) {
        SDL_GL_MakeCurrent(g_win, NULL);
        if (psp_ge_thread_start(ge_thread_init) == 0) {
            g_ge_mt = 1;
            SDL_AddEventWatch(lifecycle_watch, NULL);
            fprintf(stderr, "gl: GE thread on (display lists and drawing beside the game's code)\n");
        } else {
            SDL_GL_MakeCurrent(g_win, g_gl);
            fprintf(stderr, "gl: no GE thread; all on the game's thread\n");
        }
    } else fprintf(stderr, "gl: GE thread off (psp2i.ini ge_thread=off)\n");
#endif
#ifdef PSP2I_NO_GAME_CODE
    fail("The game files are set up and usable.\n\nThis build has no game code, though: generate port/gen "
         "from your own EBOOT.BIN and build the app yourself (see port/android/README.md).");
    return 1;
#endif
    module_info mi;
    if (load_elf_buf(elf, elf_len, &mi) != 0) { fail("The EBOOT could not be loaded (see logs/psp2i_log.txt)."); return 1; }
    fprintf(stderr, "module '%s': entry 0x%08X, gp 0x%08X\n", mi.name, mi.entry, mi.gp);

#ifdef SDL_PLATFORM_ANDROID
    cheats_init(g_base);
    mods_load_codes();
#endif
    psp_hle_init();
    psp_io_set_root(root);
    psp_sysmem_set_heap(mi.load_hi, USER_PARTITION_TOP);
    psp_recomp_register();
    multi_init(write_ini);
    gkb_init();
#ifdef SDL_PLATFORM_ANDROID
    gkb_set_ui(1);   /* the computers get a keyboard of their own later; until then the game's stays there */
    gl_ge_on_sheet = ui_sheet_seen;
#else
    if (getenv("PSP2I_KBD_TEST")) { gkb_set_ui(1); gl_ge_on_sheet = ui_sheet_seen; }
#endif
    psp_msgdialog_set_handler(msgdialog_show);
    psp_io_set_ms_log(ms_log_line);
    psp_io_preload_dir("ms0:/PSP/GAME/NPJH50332");   /* the game opens every DLC file twice while the lobby loads */
    psp_audio_set_sink(audio_sink);
    atrac_at3_init(SDL_GetBasePath());
    psu_song_init();
    {
        char mp[1100];
        snprintf(mp, sizeof mp, "%s/psu_music", g_base);
        psu_music_set_dir(mp);
        snprintf(mp, sizeof mp, "%s/psu_sounds.bin", g_base);
        psu_sfx_open(mp);
    }
    {
        /* Same as the Windows build: the user's own keys/psp_keys.txt (sd1..sd6, kirk keys)
           lets saves be read and written encrypted, e.g. saves copied from PPSSPP or a PSP. */
        char kpath[1200], err[256];
        snprintf(kpath, sizeof kpath, "%s/keys/psp_keys.txt", g_base);
        const int have = path_exists(kpath);
        if (have && psp_chnnlsv_load_key_file(kpath, err, sizeof err) == 0) {
            psp_savedata_set_crypto(psp_savedata_chnnlsv());
            g_save_keys = 1;
            fprintf(stderr, "savedata: keys loaded; saves are read and written encrypted\n");
        } else {
            if (have) fprintf(stderr, "savedata: %s\n", err);
#ifdef PSP2I_BUILTIN_KEYS
            savekeys_use_builtin();
            psp_savedata_set_crypto(psp_savedata_chnnlsv());
            psp_savedata_set_write_plain(1);
            fprintf(stderr, "savedata: encrypted saves (PPSSPP, PSP) are read; saves are written unencrypted\n");
#else
            fprintf(stderr, "savedata: %s -- encrypted saves (PPSSPP, PSP) cannot be read; saves are written unencrypted\n",
                    have ? "keys/psp_keys.txt cannot be used" : "no keys/psp_keys.txt");
            if (have) {
                if (!savekeys_problem_file(kpath, g_save_keys_bad, sizeof g_save_keys_bad))
                    snprintf(g_save_keys_bad, sizeof g_save_keys_bad, "it could not be read");
                char t[300];
                snprintf(t, sizeof t, "Keys file rejected\nWhy: %s", g_save_keys_bad);
                ui_toast(t, 7000);
            }
#endif
        }
    }
#ifdef PSP2I_LIBAV
    if (h264_libav_init() != 0) fprintf(stderr, "video: FFmpeg H.264 unavailable; movies will be black\n");
#endif
#ifdef SDL_PLATFORM_ANDROID
    h264_mediacodec_init();
#endif
#ifdef SDL_PLATFORM_ANDROID
    framerate_init(fps > 60 ? 60 : fps);   /* 120 once the screen is that fast: fps_follow */
#else
    framerate_init(fps);
#endif
    framerate_set_fps_fixes(1);
    fps_meter_init(&g_fm);
    menu_init(&g_menu, fps, g_fps_on);
    {
        static const int HIDE[] = { MENU_RESOLUTION, MENU_RENDERER, MENU_ATTENUATION, MENU_FONT, MENU_TESTS, MENU_QUIT, MENU_RESTART, MENU_UI_SCALE,
                                    MENU_EXTRACT_MODELS, MENU_LOAD_MODELS, MENU_DEADZONE, MENU_MOUSE_CAM, MENU_KEYS,
                                    MENU_DRAW_DIST, MENU_VERTEX_WORK };
        menu_hide_none(&g_menu);
        for (size_t i = 0; i < sizeof HIDE / sizeof HIDE[0]; i++) menu_hide(&g_menu, HIDE[i]);
    }
#ifndef SDL_PLATFORM_ANDROID
    menu_hide(&g_menu, MENU_TOUCH_COLOR);
    menu_hide(&g_menu, MENU_TOUCH_ALPHA);
#endif
    g_menu.render_scale = g_menu.render_scale_now = g_rscale;
#ifdef SDL_PLATFORM_ANDROID
    ui_init(&g_menu);
#endif
    menu_set_rs_speed(&g_menu, g_rs_speed);
    g_menu.rs_on = g_rs_on;
    for (int k = 0; k < VOL_N; k++) g_menu.vol[k] = g_vol[k];
    g_menu.swap_oc = g_swap_oc;
    btn_set_swap(g_swap_oc);
    g_menu.touch_color = g_touch_color;
    g_menu.touch_alpha = g_touch_alpha;
    audio_apply();
    camera_init(menu_rs_speed(&g_menu));
    { extern void pool_init(void); pool_init(); }
    psp_sched_set_vblank_hook(on_vblank);
#ifdef SDL_PLATFORM_ANDROID
    { pthread_t t; if (!pthread_create(&t, NULL, refresh_thread, NULL)) pthread_detach(t); }
#endif

    static const char boot_path[] = "disc0:/PSP_GAME/SYSDIR/EBOOT.BIN";
    const uint32_t argp = psp_sysmem_alloc(0x100, 1);
    psp_mem_write_block(argp, boot_path, (uint32_t)sizeof boot_path);
    fprintf(stderr, "starting module_start at 0x%08X (%d fps)\n", mi.entry, fps);
    const int rc = psp_sched_run(mi.entry, (uint32_t)sizeof boot_path, argp, 0x20, 0x40000, mi.gp);
    fprintf(stderr, "psp2i: the game ended (%d)\n", rc);

    for (int i = 0; i < AUDIO_CHANNELS; i++) if (g_stream[i]) SDL_DestroyAudioStream(g_stream[i]);
    for (int i = 0; i < MAX_PADS; i++) if (g_pad[i]) SDL_CloseGamepad(g_pad[i]);
    if (g_ge_mt) { psp_ge_call(ge_release_job, NULL, 1); SDL_GL_MakeCurrent(g_win, g_gl); }
    SDL_GL_DestroyContext(g_gl);
    SDL_DestroyWindow(g_win);
    SDL_Quit();
    psp_mem_free();
    return rc;
}
