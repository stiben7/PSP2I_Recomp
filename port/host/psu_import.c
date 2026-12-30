/* The player's own PSU music and sound effects: see psu_import.h. */
#include "psu_import.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#define mkdir(p, m) _mkdir(p)
#define SEP "\\"
#else
#include <dirent.h>
#include <sys/statvfs.h>
#include <unistd.h>
#define SEP "/"
#endif

#include "psu_archive.h"
#include "psu_music.h"
#include "psu_sfx.h"
#include "psu_sfx_table.h"

#define PATH 1200
#define EFFECTS "b787754faa6817fc3b980e751e0907f2"   /* PSU's name for its effects file */
enum { MAX_FILES = 128, MAX_DEPTH = 3, MAX_DIRS = 600 };

static volatile int g_at = -1, g_stop, g_busy, g_zip = -1;

int psu_import_progress(void) {
    const int at = g_at, zip = g_zip;
    return zip < 0 ? at : at < 0 ? zip * 70 / 100 : 70 + at * 30 / 100;
}
void psu_import_unpacking(int percent) { g_zip = percent > 100 ? 100 : percent; }
void psu_import_stop(void) { g_stop = 1; }

static int take(void) {
#ifdef _WIN32
    return InterlockedCompareExchange((volatile LONG *)&g_busy, 1, 0) == 0;
#else
    return __sync_bool_compare_and_swap(&g_busy, 0, 1);
#endif
}

static int64_t size_of(const char *path) {
    FILE *f = fopen(path, "rb");
    int64_t n = -1;
    if (f && !fseek(f, 0, SEEK_END)) n = ftell(f);
    if (f) fclose(f);
    return n;
}

static int is_dir(const char *path) {
#ifdef _WIN32
    const DWORD a = GetFileAttributesA(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
#else
    struct stat s;
    return !stat(path, &s) && S_ISDIR(s.st_mode);
#endif
}

/* where file i is in dir: under its own name, or with .adx after it */
static int64_t find_in(const char *dir, int i, char *path) {
    for (int k = 0; k < 2; k++) {
        if (snprintf(path, PATH, "%s" SEP "%s%s", dir, psu_music_file(i), k ? ".adx" : "") >= PATH) return -1;
        const int64_t n = size_of(path);
        if (n > 0) return n;
    }
    return -1;
}

typedef struct { char (*dir)[PATH]; uint8_t depth[MAX_DIRS]; int n; } queue;

static int is_ours(const char *name) {
    if (!strcmp(name, EFFECTS)) return 1;
    if (strlen(name) < 32 || (name[32] && strcmp(name + 32, ".adx"))) return 0;
    for (int i = 0; psu_music_file(i); i++) if (!strncmp(name, psu_music_file(i), 32)) return 1;
    return 0;
}

int psu_import_wants(const char *name) { return is_ours(name); }

static void add_dir(queue *q, const char *in, const char *name, int depth) {
    if (name[0] == '.' || depth > MAX_DEPTH || q->n >= MAX_DIRS) return;
    if (snprintf(q->dir[q->n], PATH, "%s" SEP "%s", in, name) < PATH && is_dir(q->dir[q->n])) q->depth[q->n++] = (uint8_t)depth;
}

/* reads a folder once: how many of the files are in it; the folders in it go to the end of the queue */
static int look(queue *q, int at) {
    const char *in = q->dir[at];
    const int depth = q->depth[at] + 1;
    int n = 0;
#ifdef _WIN32
    char pat[PATH + 4];
    WIN32_FIND_DATAA e;
    snprintf(pat, sizeof pat, "%s\\*", in);
    HANDLE h = FindFirstFileA(pat, &e);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (e.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) add_dir(q, in, e.cFileName, depth);
        else n += is_ours(e.cFileName);
    } while (FindNextFileA(h, &e));
    FindClose(h);
#else
    DIR *d = opendir(in);
    if (!d) return 0;
    for (struct dirent *e; (e = readdir(d)); ) {
        if (is_ours(e->d_name)) n++;
        else if (e->d_type == DT_DIR || e->d_type == DT_UNKNOWN || e->d_type == DT_LNK) add_dir(q, in, e->d_name, depth);
    }
    closedir(d);
#endif
    return n;
}

/* the folder with the most of the files, looking from the nearest to the deepest; how many it has */
static int find_folder(const char *src, char *best) {
    queue q = { (char (*)[PATH])malloc((size_t)MAX_DIRS * PATH), { 0 }, 0 };
    int most = 0, all = 0;
    if (!q.dir) return 0;
    while (psu_music_file(all)) all++;
    all++;   /* and the effects */
    snprintf(q.dir[q.n++], PATH, "%s", src);
    for (int i = 0; i < q.n && most < all && !g_stop; i++) {
        const int n = look(&q, i);
        if (n > most) { most = n; snprintf(best, PATH, "%s", q.dir[i]); }
    }
    free(q.dir);
    return most;
}

static int64_t room(const char *dir) {
#ifdef _WIN32
    ULARGE_INTEGER a;
    return GetDiskFreeSpaceExA(dir, &a, NULL, NULL) ? (int64_t)a.QuadPart : -1;
#else
    struct statvfs s;
    return statvfs(dir, &s) ? -1 : (int64_t)s.f_bavail * (int64_t)s.f_frsize;
#endif
}

static int good(const char *path) {
    psu_music *m = psu_music_open_file(path);
    if (!m) return 0;
    psu_music_close(m);
    return 1;
}

/* 1 copied, 0 this file is no good, -1 it cannot be written */
static int copy(const char *from, const char *to, int64_t size, int64_t *done, int64_t all, int upto, uint8_t *buf, size_t bufn) {
    char part[PATH + 8];
    if (g_zip >= 0) {   /* from our own unpacked copy */
        if (!good(from)) return 0;
        remove(to);
        if (!rename(from, to)) { *done += size; g_at = all > 0 ? (int)(*done * upto / all) : 0; return 1; }
    }
    snprintf(part, sizeof part, "%s.part", to);
    FILE *in = fopen(from, "rb");
    if (!in) return 0;
    FILE *out = fopen(part, "wb");
    if (!out) { fclose(in); return -1; }
    int64_t n = 0;
    int r = 1;
    for (size_t k; r == 1 && (k = fread(buf, 1, bufn, in)) > 0; ) {
        if (g_stop || fwrite(buf, 1, k, out) != k) r = -1;
        n += (int64_t)k; *done += (int64_t)k;
        g_at = all > 0 ? (int)(*done * upto / all) : 0;
    }
    if (r == 1 && (ferror(in) || n != size)) r = 0;
    if (r == 1 && fflush(out)) r = -1;
#ifndef _WIN32
    if (r == 1 && fsync(fileno(out)) && errno != EINVAL) r = -1;
#endif
    fclose(in);
    if (fclose(out) && r == 1) r = -1;
    if (r == 1 && !good(part)) r = 0;
    if (r == 1) { remove(to); if (rename(part, to)) r = -1; }
    if (r != 1) remove(part);
    return r;
}

/* ---- the effects: psu_sounds.bin, as psu_sfx.c reads it ---- */
#define COUNT(a) ((int)(sizeof(a) / sizeof *(a)))
enum { ROW = 32, HEAD = 16 };
typedef struct { uint64_t hash; uint32_t at, samples; float lag, ratio, gain; uint32_t guest; } row;

static uint64_t sum_of(const uint8_t *p, uint32_t n) {
    uint64_t h = 0xCBF29CE484222325ull;
    for (uint32_t i = 0; i < n; i += 8) {
        uint64_t w = 0;
        memcpy(&w, p + i, n - i < 8 ? n - i : 8);
        h = (h ^ w) * 0x100000001B3ull;
    }
    return h;
}

/* where each piece goes; returns the size of the whole file */
static uint32_t lay_out(uint32_t *at) {
    uint32_t to = HEAD + (uint32_t)COUNT(SOUNDS) * ROW;
    for (int i = 0; i < COUNT(PIECES); i++) { at[i] = to; to += (PIECES[i].bytes + 15) & ~15u; }
    return to;
}

/* made before and whole? Every sound of the table must be in it; sounds that were added to it since are fine, and
   stay, because the file is then left alone */
static int effects_ready(const char *path) {
    const int64_t size = size_of(path);
    uint32_t h[4] = { 0 };
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    int found = 0;
    if (fread(h, 1, sizeof h, f) == sizeof h && !memcmp(h, "PSFX", 4) && h[1] == 1 && h[2] <= 100000) {
        row w;
        for (uint32_t i = 0; i < h[2] && fread(&w, sizeof w, 1, f) == 1; i++) {   /* both are in the order of the hashes */
            if ((int64_t)w.at + (int64_t)w.samples * 2 > size) { found = 0; break; }
            if (found < COUNT(SOUNDS) && w.hash == SOUNDS[found].hash) found++;
        }
    }
    fclose(f);
    return found == COUNT(SOUNDS);
}

/* how many effects were made; 0: that file is no good, -1: it cannot be written (or stopped) */
static int make_effects(const char *from, const char *to, int p0, int p1) {
    static uint32_t at[COUNT(PIECES)];
    static uint8_t have[COUNT(PIECES)];
    static const uint8_t zero[16];
    char part[PATH + 8], name[48];
    psu_archive *a = psu_archive_open(from);
    if (!a) return 0;
    snprintf(part, sizeof part, "%s.part", to);
    FILE *out = fopen(part, "wb");
    if (!out) { psu_archive_close(a); return -1; }
    const uint32_t size = lay_out(at);
    int n = 0, r = 1;
    memset(have, 0, sizeof have);
    for (int b = 0; b < COUNT(BANKS) && r > 0; b++) {
        uint32_t len = 0;
        if (g_stop) { r = -1; break; }
        g_at = p0 + (p1 - p0) * b / COUNT(BANKS);
        snprintf(name, sizeof name, "SND_%s.nbl", BANKS[b]);
        uint8_t *d = psu_archive_read(a, name, &len);
        for (int i = 0; d && i < COUNT(PIECES) && r > 0; i++) {
            const uint32_t q = PIECES[i].at, k = PIECES[i].bytes;
            if (PIECES[i].bank != b || k > len || q > len - k || sum_of(d + q, k) != PIECES[i].sum) continue;
            have[i] = 1;
            if (fseek(out, (long)at[i], SEEK_SET) || fwrite(d + q, 1, k, out) != k || fwrite(zero, 1, -k & 15, out) != (-k & 15)) r = -1;
        }
        free(d);
    }
    psu_archive_close(a);
    if (r > 0 && !have[COUNT(PIECES) - 1] && (fseek(out, (long)size - 1, SEEK_SET) || fputc(0, out) == EOF)) r = -1;   /* always the full size */
    if (r > 0 && fseek(out, HEAD, SEEK_SET)) r = -1;
    for (int i = 0; i < COUNT(SOUNDS) && r > 0; i++) {   /* the table is in the order of the hashes */
        const int p = SOUNDS[i].piece;
        if (!have[p]) continue;
        const row w = { SOUNDS[i].hash, at[p], PIECES[p].bytes / 2, SOUNDS[i].lag, SOUNDS[i].ratio, SOUNDS[i].gain, SOUNDS[i].guest };
        if (fwrite(&w, sizeof w, 1, out) != 1) r = -1;
        n++;
    }
    const uint32_t h[3] = { 1, (uint32_t)n, 0 };
    if (r > 0 && (fseek(out, 0, SEEK_SET) || fwrite("PSFX", 1, 4, out) != 4 || fwrite(h, sizeof h, 1, out) != 1 || fflush(out))) r = -1;
#ifndef _WIN32
    if (r > 0 && fsync(fileno(out)) && errno != EINVAL) r = -1;
#endif
    if (fclose(out) && r > 0) r = -1;
    if (r > 0 && n) { remove(to); if (rename(part, to)) r = -1; }
    if (r < 0 || !n) remove(part);
    return r < 0 ? -1 : n;
}

static int run(const char *src, const char *data, char *msg, int size) {
    static uint32_t at[COUNT(PIECES)];
    char from[PATH] = "", dst[PATH], fx[PATH], a[PATH], b[PATH];
    int64_t all = 0, done = 0, len[MAX_FILES] = { 0 };
    int known = 0, copied = 0, bad = 0, there = 0, sounds = 0, r = 1;
    const char *why = "";
    while (known < MAX_FILES && psu_music_file(known)) known++;
    if (snprintf(dst, sizeof dst, "%s" SEP "psu_music", data) >= PATH || snprintf(fx, sizeof fx, "%s" SEP "psu_sounds.bin", data) >= PATH) return 0;
    if (!find_folder(src, from)) {
        snprintf(msg, (size_t)size, "No PSU music or sounds found there.\nChoose the folder Phantasy Star Universe (PC) is in.");
        return 0;
    }
    int music = 0;
    for (int i = 0; i < known; i++) {
        const int64_t n = find_in(from, i, a);
        if (n <= 0) continue;
        music = 1;
        if (find_in(dst, i, b) == n && good(b)) continue;   /* from an earlier import */
        len[i] = n; all += n;
    }
    snprintf(a, sizeof a, "%s" SEP "%s", from, EFFECTS);
    const int had = effects_ready(fx), make = !had && size_of(a) > 0;
    const int64_t need = (g_zip >= 0 ? 0 : all) + (make ? (int64_t)lay_out(at) : 0) + (int64_t)16 * 1024 * 1024, free_ = room(data);
    if ((all || make) && free_ >= 0 && free_ < need) {
        snprintf(msg, (size_t)size, "Not enough free space for PSU's music and sounds.\nIt needs %d MB more.", (int)((need - free_ + 1048575) >> 20));
        return 0;
    }
    if (music && mkdir(dst, 0777) && !is_dir(dst)) {
        snprintf(msg, (size_t)size, "PSU's music could not be saved.\nThe folder psu_music could not be made.");
        return 0;
    }
    /* the effects take about as long as half the music */
    const int split = make ? all ? 65 : 0 : 99;
    const size_t bufn = 1 << 20;
    uint8_t *buf = (uint8_t *)malloc(bufn);
    if (!buf) { snprintf(msg, (size_t)size, "Not enough memory for the import."); return 0; }
    for (int i = 0; i < known && r >= 0 && !g_stop; i++) {
        if (!len[i] || find_in(from, i, a) != len[i]) continue;
        snprintf(b, sizeof b, "%s" SEP "%s", dst, psu_music_file(i));
        r = copy(a, b, len[i], &done, all, split, buf, bufn);
        if (r == 1) copied++;
        else if (!r) { bad++; fprintf(stderr, "psu import: %s is damaged or no music\n", a); }
    }
    free(buf);
    there = psu_music_set_dir(dst);
    if (make && r >= 0 && !g_stop) {
        snprintf(a, sizeof a, "%s" SEP "%s", from, EFFECTS);
        sounds = make_effects(a, fx, split, 99);
        if (sounds < 0) { r = -1; sounds = 0; }
        else if (!sounds) fprintf(stderr, "psu import: %s is damaged or another version\n", a);
        else if (!psu_sfx_open(fx)) why = " Restart the game for the sound effects.";
    } else if (had) sounds = COUNT(SOUNDS);
    fprintf(stderr, "psu import: from %s: music %d copied, %d bad, %d of %d there now; effects %d of %d%s%s\n", from, copied, bad, there, known,
            sounds, COUNT(SOUNDS), had ? " (from before)" : "", g_stop ? "; stopped" : r < 0 ? "; could not write" : "");
    if (g_stop) snprintf(msg, (size_t)size, "The PSU import was stopped.\n%d of %d music files are ready.", there, known);
    else if (r < 0) snprintf(msg, (size_t)size, "Not all of PSU's music and sounds could be saved.\nCheck the free space and try again.");
    else if (!there && !sounds) snprintf(msg, (size_t)size, "Those PSU files cannot be used.\nChoose the folder of a complete copy.");
    else if (there == known && sounds == COUNT(SOUNDS)) snprintf(msg, (size_t)size, "PSU music and sound effects are on.\nEverything was found.%s", why);
    else snprintf(msg, (size_t)size, "%s\n%d of %d music files, %d of %d sound effects. The rest stay the game's own.%s",
                  there && sounds ? "PSU music and sound effects are on." : there ? "PSU music is on." : "PSU sound effects are on.",
                  there, known, sounds, COUNT(SOUNDS), why);
    return (there ? PSU_MUSIC : 0) | (sounds ? PSU_EFFECTS : 0);
}

int psu_import(const char *src, const char *data, char *msg, int size) {
    if (!take()) { snprintf(msg, (size_t)size, "A PSU import is already running."); return 0; }
    g_stop = 0; g_at = 0;
    const int n = run(src, data, msg, size);
    g_at = -1;
#ifndef _WIN32
    __sync_lock_release(&g_busy);
#else
    InterlockedExchange((volatile LONG *)&g_busy, 0);
#endif
    return n;
}
