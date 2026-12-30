/* Photon Art input recorder: a diagnostic, only in builds made with PSP2I_TRACE_ENTER.
 *
 * Goal: find the game code that turns R+triangle / R+square into the 3rd and 4th technique on a rod,
 * so melee and ranged weapons can get the same extra Photon Art slots.
 *
 * While a file named rec_pa exists in the data folder, every game function entered is counted per
 * frame, and each frame is put in a bin by what was pressed in the last 20 frames:
 *   idle, tri, sq, R1+tri, R1+sq, R2+tri, R2+sq, R alone.
 * When rec_pa is removed, logs/pa_rec_<n>.txt gets, per function, how many frames of each bin ran it.
 * A function that runs for R+tri on a rod but never for tri alone is a candidate for the decision.
 * logs/pa_events_<n>.txt lists each press with the weapon record (character +0x2B0) of the last
 * character seen using a Photon Art. */
#include "parec.h"

#include <psprecomp/dispatch.h>
#include <psprecomp/mem.h>
#include <psprecomp/cpu.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define PR_SLOTS (1u << 17)
#define PR_WINDOW 20
enum { B_IDLE, B_T, B_S, B_R1T, B_R1S, B_R2T, B_R2S, B_R, NBINS };
static const char *BIN_NAME[NBINS] = { "idle", "tri", "sq", "R1+tri", "R1+sq", "R2+tri", "R2+sq", "R" };

typedef struct { uint32_t addr, last_frame; uint32_t n[NBINS]; } pr_slot;

static pr_slot *g_s;
static uint32_t g_used, g_frame, g_bin_frames[NBINS];
static int g_on, g_files, g_bin = B_IDLE, g_left;
static uint32_t g_prev;
static uint32_t g_chr;
static char g_base[1000];
static FILE *g_ev;

static FILE *g_st;
static uint32_t g_buttons_now;
static void note(uint32_t addr) {
    const uint32_t *r = psp_cpu.r;
    if (addr == 0x08A389FCu) {   /* player action state change: a0 character, a1 new state */
        if (g_st) fprintf(g_st, "%u state %d -> %d chr=%08X caller=%08X buttons=%04X a2=%d a3=%d\n", g_frame,
                          (int)(int8_t)psp_read8(r[PSP_REG_A0] + 488), (int)r[PSP_REG_A1], r[PSP_REG_A0], r[PSP_REG_RA] - 8,
                          g_buttons_now, (int)r[PSP_REG_A2], (int)r[PSP_REG_A3]);
    } else if (addr == 0x08AA2114u) {   /* technique slot from (button, R): log when the inputs change */
        static uint32_t la1 = 0xFFFFFFFFu, la2 = 0xFFFFFFFFu;
        if (g_st && (r[PSP_REG_A1] != la1 || r[PSP_REG_A2] != la2))
            fprintf(g_st, "%u techslot button=%d r=%d caller=%08X buttons=%04X\n", g_frame, (int)r[PSP_REG_A1],
                    (int)r[PSP_REG_A2], r[PSP_REG_RA] - 8, g_buttons_now);
        la1 = r[PSP_REG_A1]; la2 = r[PSP_REG_A2];
    }
}

static void count(uint32_t addr);
static void args_probe(uint32_t addr);
/* the weapons' Photon Art slot methods (set/clear/get/find, rod and melee) and the slot check: who calls
 * them and with what, once per caller, to logs/pa_slots.txt with the return addresses on the stack */
static FILE *g_sf;
static void slot_probe(uint32_t addr) {
    const uint32_t *r = psp_cpu.r;
    static uint32_t seen[256][2]; static int n;
    for (int i = 0; i < n; i++) if (seen[i][0] == addr && seen[i][1] == r[PSP_REG_RA]) return;
    if (n < 256) { seen[n][0] = addr; seen[n][1] = r[PSP_REG_RA]; n++; }
    if (!g_sf) { char p[1100]; snprintf(p, sizeof p, "%s/logs/pa_slots.txt", g_base); g_sf = fopen(p, "a"); if (!g_sf) return; }
    fprintf(g_sf, "%u %08X a0=%08X a1=%08X a2=%08X a3=%08X ra=%08X buttons=%04X", g_frame, addr, r[PSP_REG_A0], r[PSP_REG_A1], r[PSP_REG_A2], r[PSP_REG_A3], r[PSP_REG_RA], g_buttons_now);
    if (r[PSP_REG_A1] >= 0x08800000u && r[PSP_REG_A1] < 0x0A000000u) fprintf(g_sf, " [a1]=%08X", psp_read32(r[PSP_REG_A1]));
    fprintf(g_sf, "\n  stack:");
    for (uint32_t i = 0; i < 512; i += 4) { const uint32_t v = psp_read32(r[PSP_REG_SP] + i); if (v >= 0x08804000u && v < 0x08E00000u) fprintf(g_sf, " +%u:%08X", i, v); }
    fprintf(g_sf, "\n");
    fflush(g_sf);
}
/* Photon Art effect spawn (0x08AB5480, a0 = the art's record: +12 art, +13, +14 level): which art it
 * is given, and where that record lives, logged to logs/pa_effect.txt (first 300 calls) */
static void effect_probe(void) {
    static FILE *f; static int n;
    const uint32_t *r = psp_cpu.r;
    if (n >= 300) return;
    if (!f) { char p[1100]; snprintf(p, sizeof p, "%s/logs/pa_effect.txt", g_base); f = fopen(p, "a"); if (!f) return; }
    n++;
    const uint32_t a = r[PSP_REG_A0];
    fprintf(f, "%u fx a0=%08X ra=%08X s2=%08X buttons=%04X rec:", g_frame, a, r[PSP_REG_RA], r[PSP_REG_S2], g_buttons_now);
    if (a >= 0x08800000u && a < 0x0A000000u) for (int k = 0; k < 24; k++) fprintf(f, " %02X", psp_read8(a + k));
    fprintf(f, "\n  stack:");
    for (uint32_t i = 0; i < 384; i += 4) { const uint32_t v = psp_read32(r[PSP_REG_SP] + i); if (v >= 0x08804000u && v < 0x0A000000u) fprintf(f, " +%u:%08X", i, v); }
    fprintf(f, "\n");
    fflush(f);
}
static void enter(uint32_t addr) {
    if (!g_on) return;
    if (addr == 0x08AB5480u) effect_probe();
    if (addr == 0x08A389FCu || addr == 0x08AA2114u) note(addr);
    if (addr == 0x089DAEB4u || addr == 0x089EF460u || addr == 0x089D2F68u || addr == 0x089F120Cu || addr == 0x08929C00u) args_probe(addr);
    if (addr == 0x08AA14F8u || addr == 0x08AA55D4u || addr == 0x08AA18D8u || addr == 0x08AA58D4u || addr == 0x08820634u ||
        addr == 0x08AA1F94u || addr == 0x08AA5F5Cu || addr == 0x08AA2154u || addr == 0x08AA639Cu) slot_probe(addr);
    if (addr == 0x08AA2568u || addr == 0x08AA2450u || addr == 0x08AA1CCCu || addr == 0x08AA1F0Cu || addr == 0x08AA2054u ||
        addr == 0x08AA66A8u || addr == 0x08AA6058u || addr == 0x08AA6074u || addr == 0x08AA6190u || addr == 0x08AA66A0u ||
        addr == 0x08AA61DCu || addr == 0x08A9F05Cu || addr == 0x08AA39A4u || addr == 0x08AA394Cu || addr == 0x08AA3598u) slot_probe(addr);   /* HUD: which weapon methods draw the buttons */
    if (addr == 0x088046E8u) { const uint32_t i = psp_cpu.r[PSP_REG_A2];   /* string getter: the slot window's labels */
        if (psp_cpu.r[PSP_REG_A1] <= 2 && (i == 101 || i == 102 || i == 224 || i == 225)) slot_probe(addr); }   /* group 1 (0-based) */
    count(addr);
}

static void count(uint32_t addr) {
    if (!g_on) return;
    uint32_t i = (addr * 2654435761u) & (PR_SLOTS - 1);
    while (g_s[i].addr && g_s[i].addr != addr) i = (i + 1) & (PR_SLOTS - 1);
    if (!g_s[i].addr) {
        if (g_used >= PR_SLOTS - PR_SLOTS / 8) return;
        g_s[i].addr = addr;
        g_used++;
    }
    if (g_s[i].last_frame != g_frame) { g_s[i].last_frame = g_frame; g_s[i].n[g_bin]++; }
}


/* menu probe: 0x089EF008 is where the menu engine decides between a sub-window (the rod's technique
 * slots) and going straight to a list (melee). s0 = the menu element, s3 = its layout table (88-byte
 * entries), element +80 = the entry it opens, entry +84 = that entry's number of sub-entries. */
static void menu_probe(uint32_t addr) {
    const uint32_t *r = psp_cpu.r;
    if (!g_st) return;
    const uint32_t s0 = r[PSP_REG_S0], s1 = r[PSP_REG_S1], s3 = r[PSP_REG_S3];
    const int32_t v1 = (int32_t)psp_read32(s0 + 80);
    const uint32_t ent = s3 + (uint32_t)v1 * 88u;
    static uint32_t ls0, ls3; static int32_t lv1 = -99;
    if (s0 == ls0 && s3 == ls3 && v1 == lv1) return;
    ls0 = s0; ls3 = s3; lv1 = v1;
    fprintf(g_st, "%u menu at %08X s0=%08X s1=%08X s3=%08X s2=%08X s4=%08X s5=%08X entry=%d subcount=%d ra=%08X buttons=%04X\n  elem:",
            g_frame, addr, s0, s1, s3, r[PSP_REG_S2], r[PSP_REG_S4], r[PSP_REG_S5], v1,
            v1 > 0 ? (int)psp_read32(ent + 84) : -1, r[PSP_REG_RA], g_buttons_now);
    for (int i = 0; i < 96; i += 4) fprintf(g_st, " %08X", psp_read32(s0 + i));
    if (v1 > 0) { fprintf(g_st, "\n  entry:"); for (int i = 0; i < 88; i += 4) fprintf(g_st, " %08X", psp_read32(ent + i)); }
    fprintf(g_st, "\n");
}
/* arguments of the menu functions that open the rod's slot window or the list */
static void args_probe(uint32_t addr) {
    const uint32_t *r = psp_cpu.r;
    if (!g_st) return;
    static uint32_t last[8][5];
    const int k = addr == 0x089DAEB4u ? 0 : addr == 0x089EF460u ? 1 : addr == 0x089D2F68u ? 2 : addr == 0x089F120Cu ? 3 : 4;
    const uint32_t v[5] = { r[PSP_REG_A0], r[PSP_REG_A1], r[PSP_REG_A2], r[PSP_REG_A3], r[PSP_REG_RA] };
    if (!memcmp(last[k], v, sizeof v)) return;
    memcpy(last[k], v, sizeof v);
    fprintf(g_st, "%u call %08X a0=%08X a1=%08X a2=%08X a3=%08X ra=%08X buttons=%04X\n", g_frame, addr, v[0], v[1], v[2], v[3], v[4], g_buttons_now);
}
static void mark(uint32_t addr) {
    if (!g_on) return;
    if (addr == 0x089EF008u) menu_probe(addr);
    count(addr);
}

void parec_note_chr(uint32_t chr) { if (chr >= 0x08800000u && chr < 0x0A000000u) g_chr = chr; }

static void start(void) {
    if (!g_s) g_s = (pr_slot *)calloc(PR_SLOTS, sizeof *g_s);
    if (!g_s) return;
    memset(g_s, 0, PR_SLOTS * sizeof *g_s);
    memset(g_bin_frames, 0, sizeof g_bin_frames);
    g_used = 0; g_frame = 1; g_bin = B_IDLE; g_left = 0;
    char p[1100];
    for (;;) {
        snprintf(p, sizeof p, "%s/logs/pa_rec_%d.txt", g_base, ++g_files);
        struct stat st;
        if (stat(p, &st) != 0) break;
    }
    snprintf(p, sizeof p, "%s/logs/pa_events_%d.txt", g_base, g_files);
    g_ev = fopen(p, "w");
    snprintf(p, sizeof p, "%s/logs/pa_states_%d.txt", g_base, g_files);
    g_st = fopen(p, "w");
    g_on = 1;
    fprintf(stderr, "parec: recording %d started\n", g_files);
}

static void stop(void) {
    g_on = 0;
    if (g_ev) { fclose(g_ev); g_ev = NULL; }
    if (g_st) { fclose(g_st); g_st = NULL; }
    char p[1100];
    snprintf(p, sizeof p, "%s/logs/pa_rec_%d.txt", g_base, g_files);
    FILE *f = fopen(p, "w");
    if (f) {
        fprintf(f, "# frames per bin:");
        for (int b = 0; b < NBINS; b++) fprintf(f, " %s=%u", BIN_NAME[b], g_bin_frames[b]);
        fprintf(f, "\n# address");
        for (int b = 0; b < NBINS; b++) fprintf(f, " %s", BIN_NAME[b]);
        fprintf(f, "\n");
        for (uint32_t i = 0; i < PR_SLOTS; i++) {
            if (!g_s[i].addr) continue;
            fprintf(f, "%08X", g_s[i].addr);
            for (int b = 0; b < NBINS; b++) fprintf(f, " %u", g_s[i].n[b]);
            fprintf(f, "\n");
        }
        fclose(f);
    }
    fprintf(stderr, "parec: recording %d written (%u functions)\n", g_files, g_used);
}

/* once per game frame, with the buttons the game gets (PSP bits) and which physical R is held */

/* memory watches: a file named watch_pa in the data folder, lines "r ADDR" (up to 4 reads) or "w ADDR"
 * (one write), hex. Each piece of code that touches a watched word is logged once (by the function
 * last entered and the return address), to logs/pa_watch.txt. */
static FILE *g_wf;
static uint32_t g_wseen[512][3]; static int g_wseen_n;
static int wseen(uint32_t a, uint32_t b, uint32_t c) {
    for (int i = 0; i < g_wseen_n; i++) if (g_wseen[i][0] == a && g_wseen[i][1] == b && g_wseen[i][2] == c) return 1;
    if (g_wseen_n < 512) { g_wseen[g_wseen_n][0] = a; g_wseen[g_wseen_n][1] = b; g_wseen[g_wseen_n][2] = c; g_wseen_n++; }
    return 0;
}
static void wread(uint32_t watched, uint32_t addr) {
    const uint32_t fn = psp_trace_last(), ra = psp_cpu.r[PSP_REG_RA];
    if (!g_wf || wseen(watched, fn, ra)) return;
    fprintf(g_wf, "%u read %08X (watch %08X) in fn %08X ra=%08X a0=%08X a1=%08X a2=%08X s0=%08X buttons=%04X\n", g_frame, addr, watched, fn, ra,
            psp_cpu.r[PSP_REG_A0], psp_cpu.r[PSP_REG_A1], psp_cpu.r[PSP_REG_A2], psp_cpu.r[PSP_REG_S0], g_buttons_now);
    fflush(g_wf);
}
static void wwrite(uint32_t addr, uint32_t value) {
    const uint32_t fn = psp_trace_last(), ra = psp_cpu.r[PSP_REG_RA];
    if (!g_wf) return;
    fprintf(g_wf, "%u WRITE %08X = %08X in fn %08X ra=%08X a0=%08X a1=%08X a2=%08X a3=%08X s0=%08X s1=%08X s2=%08X buttons=%04X\n", g_frame, addr, value, fn, ra,
            psp_cpu.r[PSP_REG_A0], psp_cpu.r[PSP_REG_A1], psp_cpu.r[PSP_REG_A2], psp_cpu.r[PSP_REG_A3],
            psp_cpu.r[PSP_REG_S0], psp_cpu.r[PSP_REG_S1], psp_cpu.r[PSP_REG_S2], g_buttons_now);
    {   /* who led here: the functions entered just before, and the return addresses saved on the stack */
        extern void psp_trace_dump(void);
        fflush(stderr); psp_trace_dump(); fflush(stderr);
        const uint32_t sp = psp_cpu.r[PSP_REG_SP];
        fprintf(g_wf, "  stack code addresses:");
        for (uint32_t i = 0; i < 1024; i += 4) { const uint32_t v = psp_read32(sp + i); if (v >= 0x08804000u && v < 0x08E00000u) fprintf(g_wf, " +%u:%08X", i, v); }
        fprintf(g_wf, "\n");
    }
    fflush(g_wf);
}
static void watch_poll(void) {
    char p[1100], line[100];
    snprintf(p, sizeof p, "%s/watch_pa", g_base);
    FILE *f = fopen(p, "r");
    if (!f) {
        if (g_wf) { fclose(g_wf); g_wf = NULL; psp_mem_watch_read(0); psp_mem_watch_write(0); fprintf(stderr, "parec: watches off\n"); }
        return;
    }
    if (g_wf) { fclose(f); return; }
    snprintf(p, sizeof p, "%s/logs/pa_watch.txt", g_base);
    g_wf = fopen(p, "a");
    g_wseen_n = 0;
    psp_mem_set_read_watch_hook(wread);
    psp_mem_set_watch_hook(wwrite);
    while (fgets(line, sizeof line, f)) {
        unsigned a; char k;
        if (sscanf(line, " %c %x", &k, &a) != 2) continue;
        if (k == 'r') psp_mem_watch_read(a);
        else if (k == 'w') psp_mem_watch_write(a);
        if (g_wf) fprintf(g_wf, "watch %c %08X\n", k, a);
    }
    fclose(f);
    fprintf(stderr, "parec: watches on\n");
}

void parec_frame(uint32_t buttons, int r1, int r2) {
    static unsigned poll;
    if (++poll % 30 == 0) {
        char p[1100];
        snprintf(p, sizeof p, "%s/rec_pa", g_base);
        struct stat st;
        const int want = stat(p, &st) == 0;
        if (want && !g_on) start();
        else if (!want && g_on) stop();
        watch_poll();
    }
    g_buttons_now = buttons;
    if (!g_on) { g_prev = buttons; return; }
    const uint32_t press = buttons & ~g_prev;
    g_prev = buttons;
    int nb = -1;
    if (press & 0x1000u) nb = r1 ? B_R1T : r2 ? B_R2T : B_T;
    else if (press & 0x8000u) nb = r1 ? B_R1S : r2 ? B_R2S : B_S;
    else if (press & 0x0200u) nb = B_R;
    if (nb >= 0) {
        g_bin = nb; g_left = PR_WINDOW;
        if (g_ev) {
            fprintf(g_ev, "%u %s buttons=%04X chr=%08X", g_frame, BIN_NAME[nb], buttons, g_chr);
            const uint32_t w = g_chr ? psp_read32(g_chr + 0x2B0) : 0;
            fprintf(g_ev, " weapon=%08X", w);
            if (w >= 0x08800000u && w < 0x0A000000u)
                for (int k = 0; k < 0x80; k += 4) fprintf(g_ev, "%s%08X", k % 32 ? " " : "\n  ", psp_read32(w + k));
            fprintf(g_ev, "\n");
        }
    } else if (g_left > 0 && --g_left == 0) g_bin = B_IDLE;
    g_bin_frames[g_bin]++;
    g_frame++;
}

void parec_init(const char *base) {
    snprintf(g_base, sizeof g_base, "%s", base);
    psp_trace_set_enter_hook(enter);
    psp_trace_set_mark_hook(mark);   /* branch targets too, so a branch taken only for R+button shows */
    fprintf(stderr, "parec: Photon Art input recorder ready (touch rec_pa to record)\n");
}
