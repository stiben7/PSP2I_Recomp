/* textlog.c: while a file named log_jp_text exists in the data folder, a background thread
 * looks through the game's memory every two seconds and writes each Japanese text it has not
 * seen before to logs/jp_text.txt (address, then the text with line breaks written as \n).
 * It only reads memory. It is for collecting untranslated item text to translate. */
#include "textlog.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <psprecomp/mem.h>

#define RAM_BASE 0x08000000u
#define RAM_SIZE 0x02000000u
#define SEEN_BITS 17                     /* 131072 slots */

static char g_flag[1100], g_out[1100];
static uint64_t *g_seen;
static int g_nseen;

static int is_kana(unsigned c) { return (c >= 0x3041 && c <= 0x3093) || (c >= 0x30A1 && c <= 0x30F6) || c == 0x30FC; }
static int is_text(unsigned c) {
    return (c >= 0x20 && c < 0x7F) || c == 0x0A || (c >= 0x3000 && c <= 0x30FF) || (c >= 0x4E00 && c <= 0x9FFF) ||
           (c >= 0xFF01 && c <= 0xFF9F) || c == 0x2605 || c == 0x2606 || c == 0x2026 || c == 0x2015 || c == 0x203B;
}

static int seen(uint64_t h) {
    if (!h) h = 1;
    const uint64_t mask = (1u << SEEN_BITS) - 1;
    for (uint64_t i = h & mask;; i = (i + 1) & mask) {
        if (g_seen[i] == h) return 1;
        if (!g_seen[i]) {
            if (g_nseen > (int)(mask * 3 / 4)) return 1;   /* table full: stop logging new ones */
            g_seen[i] = h; g_nseen++; return 0;
        }
    }
}

static void put_utf8(FILE *f, unsigned c) {
    if (c == 0x0A) { fputs("\\n", f); return; }
    if (c < 0x80) fputc((int)c, f);
    else if (c < 0x800) { fputc(0xC0 | (c >> 6), f); fputc(0x80 | (c & 63), f); }
    else { fputc(0xE0 | (c >> 12), f); fputc(0x80 | ((c >> 6) & 63), f); fputc(0x80 | (c & 63), f); }
}

static void scan(FILE *f) {
    const uint8_t *ram = psp_mem.ram;
    if (!ram) return;
    int found = 0;
    for (uint32_t p = 0; p + 2 <= RAM_SIZE;) {
        unsigned c = ram[p] | ram[p + 1] << 8;
        if (!is_kana(c) && !(c >= 0x4E00 && c <= 0x9FFF)) { p += 2; continue; }
        /* walk back to the start of this run of text */
        uint32_t s = p;
        while (s >= 2 && is_text(ram[s - 2] | ram[s - 1] << 8)) s -= 2;
        uint32_t e = s; int n = 0, k = 0; uint64_t h = 1469598103934665603ull;
        for (; e + 2 <= RAM_SIZE; e += 2) {
            const unsigned d = ram[e] | ram[e + 1] << 8;
            if (!is_text(d)) break;
            n++; k += is_kana(d); h = (h ^ d) * 1099511628211ull;
        }
        const unsigned end = e + 2 <= RAM_SIZE ? (unsigned)(ram[e] | ram[e + 1] << 8) : 1;
        if (end == 0 && n >= 3 && k >= 3 && k * 100 >= n * 35 && n < 600 && !seen(h)) {
            fprintf(f, "%08x\t", RAM_BASE + s);
            for (uint32_t q = s; q < e; q += 2) put_utf8(f, ram[q] | ram[q + 1] << 8);
            fputc('\n', f); found++;
        }
        p = e + 2;
    }
    if (found) fflush(f);
}

static void *run(void *arg) {
    (void)arg;
    FILE *f = NULL;
    for (;;) {
        struct stat st;
        if (stat(g_flag, &st) == 0) {
            if (!f) {
                f = fopen(g_out, "a");
                if (f) fputs("# Japanese text found in memory (address, text)\n", f);
            }
            if (f) scan(f);
        } else if (f) { fclose(f); f = NULL; }
        sleep(2);
    }
    return NULL;
}

void textlog_init(const char *base) {
    snprintf(g_flag, sizeof g_flag, "%s/log_jp_text", base);
    snprintf(g_out, sizeof g_out, "%s/logs/jp_text.txt", base);
    g_seen = calloc((size_t)1 << SEEN_BITS, sizeof *g_seen);
    if (!g_seen) return;
    pthread_t t;
    if (pthread_create(&t, NULL, run, NULL) == 0) pthread_detach(t);
}
