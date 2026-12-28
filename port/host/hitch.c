/* Hitch log (see hitch.h).
 *
 * A "hitch" is a gap between two shown game frames that is at least 1.6 times the usual gap and at least
 * 8 ms longer. For each one, the totals of everything known to stall a frame are compared with the frame
 * before: HD images loaded on the spot, game texture decodes, new render targets, read-backs, waits for the
 * GPU, disc reads, the GE thread. The largest share is named as the likely cause; "game/CPU" means none of
 * the measured things explains it.
 */
#include "hitch.h"
#include "gl_ge.h"
#include "bglog.h"

#include <stdarg.h>
#include <string.h>
#include <time.h>
#include <psprecomp/hle.h>

static uint64_t (*g_aud)(void);
void hitch_set_audio_counter(uint64_t (*fn)(void)) { g_aud = fn; }
static uint64_t mono_ns(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec; }
static uint64_t g_m0;

static FILE *g_f;
static uint64_t g_last, g_t0;
static double g_typ;          /* usual frame gap, ms */
static int g_skip, g_lines;
static gl_hitch_counts g_pc;
static uint64_t g_pio[3], g_pge[3], g_paud;
#define CAUSES 8
static const char *const g_cause_name[CAUSES] = { "HD image load", "texture decode", "GPU wait", "disc read", "GE thread", "long draw", "prepared uploads", "game/CPU" };
static uint64_t g_cause_n[CAUSES];
static double g_cause_ms[CAUSES], g_worst;
static uint64_t n_hitch, n_frames;

void hitch_init(const char *base_dir) {
    char p[1200];
    snprintf(p, sizeof p, "%s/logs/hitches.txt", base_dir);
    g_m0 = mono_ns();
    g_f = fopen(p, "w");
    if (!g_f) return;
    setvbuf(g_f, NULL, _IOLBF, 0);
    bglog_attach(g_f);
    time_t t = time(NULL);
    char when[64] = "";
    strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", localtime(&t));
    fprintf(g_f, "# hitch log, run started %s\n# time = minutes:seconds since start; gap = ms between shown frames (usual = normal gap then)\n", when);
}

void hitch_skip(void) { g_skip = 3; }

void hitch_note(const char *fmt, ...) {
    if (!g_f || g_lines > 20000) return;
    const double s = (double)(mono_ns() - g_m0) / 1e9;
    fprintf(g_f, "%02d:%04.1f  note   ", (int)(s / 60), s - 60.0 * (int)(s / 60));
    va_list ap; va_start(ap, fmt); vfprintf(g_f, fmt, ap); va_end(ap);
    fputc('\n', g_f);
    g_lines++;
}

void hitch_flip(uint64_t now) {
    gl_hitch_counts c;
    uint64_t io[3], ge[3];
    gl_ge_hitch_counts(&c);
    psp_io_read_totals(&io[0], &io[1], &io[2]);
    psp_ge_thread_stats(&ge[0], &ge[1], &ge[2]);
    const uint64_t aud = g_aud ? g_aud() : 0;
    if (!g_t0) g_t0 = now;
    n_frames++;
    if (g_last && !g_skip) {
        const double d = (double)(now - g_last) / 1e6;
        if (g_typ <= 0) g_typ = d;
        int hitch = d > g_typ * 1.6 && d > g_typ + 8.0 && d < 5000.0;
        /* a loading screen draws nothing: its pace is not a hitch. A scene that runs at half the rate (menus,
           some story scenes) gives the same long gap again and again: after three in a row that is the usual gap. */
        static int run;
        static double run_d;
        if (hitch && c.draws == g_pc.draws) hitch = 0;
        else if (hitch) {
            if (run && d > run_d * 0.85 && d < run_d * 1.15) run++; else run = 1;
            run_d = d;
            if (run >= 3) { g_typ = d; hitch = 0; }
        } else run = 0;
        if (!hitch) { if (d < 100.0 && c.draws != g_pc.draws) g_typ += (d - g_typ) * 0.05; }   /* follows 60 <-> 30 fps scenes */
        else {
            const double over = d - g_typ;
            double part[CAUSES] = { 0 };
            part[0] = (double)(c.hd_ns - g_pc.hd_ns) / 1e6;
            part[2] = (double)(c.gpu_wait_ns - g_pc.gpu_wait_ns) / 1e6;
            part[3] = (double)(io[2] - g_pio[2]) / 1e3;
            part[4] = (double)(ge[1] - g_pge[1]) / 1e3;
            part[5] = (double)c.draw_max_ns / 1e6;
            part[6] = (double)(c.hd_pre_ns - g_pc.hd_pre_ns) / 1e6;
            const uint64_t dec = c.decodes - g_pc.decodes;
            /* texture decodes are not timed one by one: they count as the cause only when a long draw had nothing else in it */
            int top = 7;
            double best = over * 0.35;
            for (int k = 0; k < 7; k++) { if (k == 1 || k == 5) continue; if (part[k] > best) { best = part[k]; top = k; } }
            if (top == 7 && part[5] > over * 0.35) top = dec ? 1 : 5;
            g_cause_n[top]++; g_cause_ms[top] += over;
            n_hitch++;
            if (d > g_worst) g_worst = d;
            if (g_f && g_lines < 20000) {
                const double s = (double)(mono_ns() - g_m0) / 1e9;
                char names[400] = "";
                if (c.hl_seq != g_pc.hl_seq) gl_ge_hitch_names(g_pc.hl_seq, names, sizeof names);
                fprintf(g_f, "%02d:%04.1f  hitch  gap %.1f ms (usual %.1f)  cause: %s | HD loads %llu (%.1f ms)%s%s%s, prepared uploads %llu (%.1f ms), "
                             "decodes %llu, new textures %llu, new targets %llu, read-backs %llu, GPU waits %llu (%.1f ms), copies %llu, "
                             "longest draw %.1f ms (tex 0x%08X), disc %llu reads %llu KB (%.1f ms), GE waits %llu (%.1f ms), draws %llu%s\n",
                        (int)(s / 60), s - 60.0 * (int)(s / 60), d, g_typ, g_cause_name[top],
                        (unsigned long long)(c.hd_loads - g_pc.hd_loads), part[0], names[0] ? " [" : "", names, names[0] ? "]" : "",
                        (unsigned long long)(c.hd_pre - g_pc.hd_pre), part[6],
                        (unsigned long long)dec, (unsigned long long)(c.new_tex - g_pc.new_tex), (unsigned long long)(c.new_fbo - g_pc.new_fbo),
                        (unsigned long long)(c.readbacks - g_pc.readbacks), (unsigned long long)(c.gpu_waits - g_pc.gpu_waits), part[2],
                        (unsigned long long)(c.copies - g_pc.copies), part[5], c.draw_max_tex,
                        (unsigned long long)(io[0] - g_pio[0]), (unsigned long long)((io[1] - g_pio[1]) >> 10), part[3],
                        (unsigned long long)(ge[0] - g_pge[0]), part[4], (unsigned long long)(c.draws - g_pc.draws),
                        aud != g_paud ? ", AUDIO RAN DRY" : "");
                g_lines++;
            }
        }
    } else if (g_skip) g_skip--;
    if (aud != g_paud && g_last) { static int said; if (said++ < 200) hitch_note("audio ran dry (%llu so far)", (unsigned long long)aud); }
    g_last = now; g_pc = c; g_paud = aud;
    memcpy(g_pio, io, sizeof io); memcpy(g_pge, ge, sizeof ge);
}

void hitch_report(FILE *out) {
    fprintf(out, "  hitches             %llu in %llu frames, worst gap %.1f ms (details in logs/hitches.txt)\n",
            (unsigned long long)n_hitch, (unsigned long long)n_frames, g_worst);
    for (int k = 0; k < CAUSES; k++)
        if (g_cause_n[k]) fprintf(out, "    %-18s %llu hitches, %.0f ms lost\n", g_cause_name[k], (unsigned long long)g_cause_n[k], g_cause_ms[k]);
    if (g_f) {
        fprintf(g_f, "# summary so far: %llu hitches in %llu frames, worst gap %.1f ms\n", (unsigned long long)n_hitch, (unsigned long long)n_frames, g_worst);
        for (int k = 0; k < CAUSES; k++)
            if (g_cause_n[k]) fprintf(g_f, "#   %-18s %llu hitches, %.0f ms lost\n", g_cause_name[k], (unsigned long long)g_cause_n[k], g_cause_ms[k]);
    }
}
