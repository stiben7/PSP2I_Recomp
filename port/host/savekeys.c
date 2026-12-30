/* Checks a keys file before the game relies on it, so the player can be told what is wrong. */
#include "savekeys.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_FILE 65536

static const int KNOWN[] = { 3, 4, 5, 12, 13, 14, 16, 17, 18, 83, 87, 100 };   /* the kirk numbers the game reads; other lines are skipped */
static const int NEEDED[] = { 12, 14, 16, 18, 87, 100 };                        /* what this game's saves use, from a PSP and from PPSSPP */
#define COUNT(a) ((int)(sizeof(a) / sizeof(a)[0]))

static int known(int k) { for (int i = 0; i < COUNT(KNOWN); i++) if (KNOWN[i] == k) return i; return -1; }

static int is_key(const char *s) {
    int n = 0;
    for (; *s; s++) {
        if (strchr(" \t\r\n:,", *s)) continue;
        if (!isxdigit((unsigned char)*s)) return 0;
        n++;
    }
    return n == 32;
}

static int is_game_id(const char *s) {   /* NPJH50332 */
    for (int i = 0; i < 9; i++) if (i < 4 ? !isupper((unsigned char)s[i]) : !isdigit((unsigned char)s[i])) return 0;
    return 1;
}

int savekeys_problem(const uint8_t *file, size_t n, char *why, size_t cap) {
    snprintf(why, cap, "%s", "");
    if (!n) { snprintf(why, cap, "the file is empty"); return 1; }
    if (n > MAX_FILE) { snprintf(why, cap, "the file is too big to be a keys file"); return 1; }
    if (memchr(file, 0, n)) { snprintf(why, cap, "it is not a plain text file (save it as UTF-8)"); return 1; }
    if (n >= 3 && !memcmp(file, "\xEF\xBB\xBF", 3)) { snprintf(why, cap, "it is saved as UTF-8 with BOM (save it as plain UTF-8)"); return 1; }
    int sd = 0, kirk = 0;
    char game[10] = "", line[256];
    for (size_t at = 0; at < n;) {
        size_t len = 0;
        while (at + len < n && file[at + len] != '\n') len++;
        const size_t keep = len < sizeof line - 1 ? len : sizeof line - 1;
        memcpy(line, file + at, keep);
        line[keep] = 0;
        at += len + 1;
        char *c = strchr(line, '#'), name[32], tail;
        if (c) *c = 0;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        if (sscanf(line, "%31s", name) != 1) continue;
        if (is_game_id(name)) snprintf(game, sizeof game, "%.9s", name);
        unsigned v = 0;
        const int is_sd = sscanf(name, "sd%u%c", &v, &tail) == 1 && v >= 1 && v <= 6;
        const int slot = !is_sd && sscanf(name, "kirk%u%c", &v, &tail) == 1 ? known((int)v) : -1;
        if (!is_sd && slot < 0) continue;
        if (!is_key(eq + 1)) { snprintf(why, cap, "the key %s is not 32 hex digits", name); return 1; }
        if (is_sd) sd |= 1 << (v - 1); else kirk |= 1 << slot;
    }
    if (!sd && !kirk) {
        if (game[0]) snprintf(why, cap, "it only has a key for one game (%s), not the PSP's own keys", game);
        else snprintf(why, cap, "it has none of the PSP's own keys (sd1 to sd6, kirk)");
        return 1;
    }
    char list[96] = "";
    int missing = 0;
    for (int i = 0; i < 6 + COUNT(NEEDED); i++) {
        if (i < 6 ? sd >> i & 1 : kirk >> known(NEEDED[i - 6]) & 1) continue;
        const size_t l = strlen(list);
        if (missing < 4) snprintf(list + l, sizeof list - l, "%s%s%d", missing ? ", " : "", i < 6 ? "sd" : "kirk", i < 6 ? i + 1 : NEEDED[i - 6]);
        missing++;
    }
    if (!missing) return 0;
    if (missing > 4) snprintf(why, cap, "%s and %d more are missing", list, missing - 4);
    else snprintf(why, cap, "%s %s missing", list, missing == 1 ? "is" : "are");
    return 1;
}

int savekeys_problem_file(const char *path, char *why, size_t cap) {
    FILE *f = fopen(path, "rb");
    if (!f) { snprintf(why, cap, "it could not be read"); return 1; }
    uint8_t *b = malloc(MAX_FILE + 1);
    const size_t n = b ? fread(b, 1, MAX_FILE + 1, f) : 0;
    fclose(f);
    const int bad = savekeys_problem(b, n, why, cap);
    free(b);
    return bad;
}

static uint32_t le(const uint8_t *p, int n) { uint32_t v = 0; while (n--) v = v << 8 | p[n]; return v; }

int savekeys_sfo_encrypted(const uint8_t *s, size_t n) {
    if (n < 20 || memcmp(s, "\0PSF", 4)) return 0;
    const uint64_t names = le(s + 8, 4), values = le(s + 12, 4), count = le(s + 16, 4);
    for (uint64_t i = 0; i < count && 36 + 16 * i <= n; i++) {
        const uint8_t *e = s + 20 + 16 * i;
        const uint64_t k = names + le(e, 2), v = values + le(e + 12, 4);
        if (k + 16 <= n && !memcmp(s + k, "SAVEDATA_PARAMS", 16)) return le(e + 4, 4) && v < n && s[v] != 0;
    }
    return 0;
}
