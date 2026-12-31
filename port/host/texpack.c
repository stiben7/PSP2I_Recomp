/* PPSSPP-format HD texture packs: textures.ini ([options] hash = xxh64, ignoreAddress = true;
   [hashes] <8 hex address><8 hex palette/size><8 hex data hash> = file.png) and the PNG files.

   The key is built the way PPSSPP's texture replacer builds it:
   - data hash: XXH64 (seed 0xBACD7814) of the texture's bytes, low 32 bits; when the buffer width
     is larger than the texture, each row is hashed and folded as (h * 11) ^ row;
   - middle word: the size register (dim) XORed with the palette hash for paletted formats, where
     the palette hash is XXH32 (seed 0xC0108888) of min(loaded + start offset, largest load) bytes.
   Packs made with other PPSSPP versions differ slightly in the middle word, so a few variants are
   tried; the report says which ones matched. */
#include "texpack.h"
#include "buttons.h"

#define XXH_INLINE_ALL
#include "third_party/xxhash.h"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO_FAIL_MSG
#include "third_party/stb_image.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO_FAIL_MSG
#include "third_party/stb_image_write.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <pthread.h>
#include <unistd.h>
#include <sys/stat.h>

typedef struct {
    const uint8_t *data;  uint32_t w, h, bufw, bpp_bits, dim, psm;
    const uint8_t *clut;  uint32_t clut_load, clut_max, clut_base_bytes, cmode;
} psp_tex_raw;
extern int psp_gpu_tex_raw(psp_tex_raw *o);

#define TP_SLOTS 65536   /* power of two, well above the entry count */
static struct { uint64_t key; int path, layer; } g_slot[TP_SLOTS];   /* layer 0: the main (HD) pack; 1: the optional HD UI; 2: Textures High (ChatGPT); 3: SeedVR2; 4: PSU's own pictures; -1: a mod */
static volatile int g_hdui = 1;
/* Textures: 0 Very Low (the PSP's: no 3D image from any pack), 1 Low (SeedVR2 where there is one, the main pack for the rest),
   2 Medium (the main pack where it has the texture, SeedVR2 for the rest), 3 High (ChatGPT, hdui/enemies/high, over Medium).
   Where both have a texture the main pack's hand-made one is the better of the two, so it is the higher level (December 2026;
   before that Low was the main pack alone and Medium put SeedVR2 over it). The SeedVR2 folder is still named hdui/enemies/medium:
   installed packs keep working. The main pack's 2D folders stay at every level: they go with HD UI. */
static int g_texq = 1;
/* which entry wins when two layers list one key; lower wins: mods, High, PSU's own pictures (Medium and up), then the main pack
   and SeedVR2 in the level's order, HD UI */
static int layer_rank(int layer) {
    return layer == -1 ? -4 : layer == 2 ? -3 : layer == 4 ? -2 : layer == 3 ? (g_texq == 1 ? -1 : 1) : layer == 1 ? 2 : layer;
}
static int is_2d(const char *v) {
    static const char *const P[] = { "UI/", "ExtraPack/ui/", "ExtraPack/portraits/", "Images/" };
    if (!strchr(v, '/')) return 1;
    for (unsigned i = 0; i < sizeof P / sizeof *P; i++) if (!strncmp(v, P[i], strlen(P[i]))) return 1;
    return 0;
}
static int g_nkey_hdui;
static char **g_path;
static int g_npath, g_nkey, g_cap;
static char g_dir[1024];
static int g_xxh32_data;   /* hash = xxh32 packs */
enum { V_CLUT_DIM, V_CLUT, V_DIM, V_ZERO, V_CLUT3_DIM, V_CLUT_LOAD_DIM, V_ANYDATA, V_N };
static const char *const V_NAME[V_N] = { "palette^size", "palette", "size", "zero", "palette(xxh3)^size", "palette(last load)^size", "palette, any data" };
static uint64_t g_hits[V_N], g_lookups, g_misses;

/* texture dumping: textures the pack does not have are saved as <dump dir>/new/<key>.png */
static volatile int g_dump;
static char g_dump_dir[1024];
static uint64_t g_miss_key;      /* the key (middle word << 32 | data hash) of the last miss */
static int g_miss_valid;
#define DUMP_SET 65536
static uint64_t g_dumped[DUMP_SET];   /* keys already saved or queued; 0 = free */
static int g_ndumped;
#define DUMP_Q 64
static struct { uint64_t key; uint8_t *px; int w, h; } g_q[DUMP_Q];
static int g_qhead, g_qcount;
static pthread_mutex_t g_qmx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_qcv = PTHREAD_COND_INITIALIZER;
static int g_qthread;
static uint64_t g_nsaved, g_nskipped_dump;

static uint32_t slot_of(uint64_t k) { k ^= k >> 29; k *= 0xBF58476D1CE4E5B9ull; k ^= k >> 32; return (uint32_t)k & (TP_SLOTS - 1); }

static uint32_t *g_phash;   /* open hash of path indices + 1: tens of thousands of images are listed */
static uint32_t g_phash_n;
static uint32_t path_hash(const char *p) {
    uint32_t h = 2166136261u;
    while (*p) h = (h ^ (unsigned char)*p++) * 16777619u;
    return h ^ h >> 15;
}
static int path_index(const char *p) {
    if ((uint32_t)g_npath * 2 >= g_phash_n) {
        const uint32_t n = g_phash_n ? g_phash_n * 2 : 4096;
        uint32_t *t = (uint32_t *)calloc(n, sizeof *t);
        if (!t) return -1;
        for (int i = 0; i < g_npath; i++) {
            uint32_t s = path_hash(g_path[i]) & (n - 1);
            while (t[s]) s = (s + 1) & (n - 1);
            t[s] = (uint32_t)i + 1;
        }
        free(g_phash); g_phash = t; g_phash_n = n;
    }
    uint32_t s = path_hash(p) & (g_phash_n - 1);
    for (; g_phash[s]; s = (s + 1) & (g_phash_n - 1)) if (!strcmp(g_path[g_phash[s] - 1], p)) return (int)g_phash[s] - 1;
    if (g_npath == g_cap) {
        const int cap = g_cap ? g_cap * 2 : 1024;
        char **n = (char **)realloc(g_path, (size_t)cap * sizeof *n);
        if (!n) return -1;
        g_path = n; g_cap = cap;
    }
    g_path[g_npath] = strdup(p);
    if (!g_path[g_npath]) return -1;
    g_phash[s] = (uint32_t)g_npath + 1;
    return g_npath++;
}

/* Keys whose middle word is 0x52000RRR ("R", rows) match a paletted texture by the hash of its first RRR
   rows only, any palette: for textures shorter than the power-of-two size the GE is given, whose last
   rows hold whatever follows them in memory (the 64x96 costume textures). */
static int is_rows_key(uint64_t k) { return (k >> 44) == 0x52000; }   /* all five digits: a palette's own hash can start with 52, and those used up g_rows */
static uint16_t g_rows[8];
static int g_nrows;
static unsigned g_keygen;   /* bumped when keys change: the any-palette table is rebuilt */
static void key_add(uint64_t k, int path, int layer) {
    g_keygen++;
    if (is_rows_key(k)) {
        const uint16_t r = (uint16_t)((k >> 32) & 0xFFF);
        int have = 0;
        for (int i = 0; i < g_nrows; i++) have |= g_rows[i] == r;
        if (!have && g_nrows < 8) g_rows[g_nrows++] = r;
    }
    if (g_nkey >= TP_SLOTS / 2) return;
    uint32_t s = slot_of(k);
    while (g_slot[s].path && g_slot[s].key != k) s = (s + 1) & (TP_SLOTS - 1);
    if (g_slot[s].path && layer_rank(layer) > layer_rank(g_slot[s].layer)) return;   /* the main pack wins */
    if (!g_slot[s].path) { g_nkey++; if (layer == 1) g_nkey_hdui++; }
    g_slot[s].key = k; g_slot[s].path = path + 1; g_slot[s].layer = layer;
}

static int key_find(uint64_t k) {
    for (uint32_t s = slot_of(k); g_slot[s].path; s = (s + 1) & (TP_SLOTS - 1))
        if (g_slot[s].key == k) return g_slot[s].layer == 1 && !g_hdui ? -1 : g_slot[s].path - 1;
    return -1;
}

/* one of the entry's keys is for a texture with this data hash */
static int entry_has_data(int entry, uint32_t hash) {
    for (uint32_t i = 0; i < TP_SLOTS; i++) if (g_slot[i].path == entry + 1 && (uint32_t)g_slot[i].key == hash) return 1;
    return 0;
}

static char *trim(char *s) {
    while (isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}

/* reads one textures.ini; image paths get prefix (a sub folder of the pack) */
static int parse_ini(const char *p, const char *prefix, int layer) {
    FILE *f = fopen(p, "r");
    if (!f) return -1;
    char line[1024], sect[32] = "";
    int bad = 0;
    while (fgets(line, sizeof line, f)) {
        char *l = trim(line);
        if (!*l || *l == '#' || *l == ';') continue;
        if (*l == '[') { snprintf(sect, sizeof sect, "%s", l); continue; }
        char *eq = strchr(l, '=');
        if (!eq) continue;
        *eq = 0;
        char *k = trim(l), *v = trim(eq + 1);
        if (!strcmp(sect, "[options]")) {
            if (!strcmp(k, "hash")) g_xxh32_data = !strcmp(v, "xxh32");
            continue;
        }
        if (strcmp(sect, "[hashes]")) continue;
        /* 24 hex digits (address, middle, hash); a key without an address has 16 */
        const size_t n = strlen(k);
        int hex = n == 24 || n == 16;
        for (size_t i = 0; hex && i < n; i++) hex = isxdigit((unsigned char)k[i]) != 0;
        if (!hex || !*v) { bad++; continue; }
        char mid[9], hs[9];
        memcpy(mid, k + n - 16, 8); mid[8] = 0;
        memcpy(hs, k + n - 8, 8); hs[8] = 0;
        if (layer == 0 && g_texq == 0 && !is_2d(v)) continue;   /* Very Low: the PSP's own 3D textures */
        char full[2300];
        snprintf(full, sizeof full, "%s%s", prefix, v);
        const int pi = path_index(full);
        if (pi < 0) continue;
        key_add(((uint64_t)strtoul(mid, NULL, 16) << 32) | strtoul(hs, NULL, 16), pi, layer);
    }
    fclose(f);
    return bad;
}

#define MAX_MOD_PACKS 64
static char *g_mods[MAX_MOD_PACKS];
static int g_nmods;
static pthread_mutex_t g_modmx = PTHREAD_MUTEX_INITIALIZER;

void texpack_set_mods(const char *const *dirs, int n) {
    pthread_mutex_lock(&g_modmx);
    for (int i = 0; i < g_nmods; i++) free(g_mods[i]);
    g_nmods = 0;
    for (int i = 0; i < n && i < MAX_MOD_PACKS; i++) if ((g_mods[g_nmods] = strdup(dirs[i]))) g_nmods++;
    pthread_mutex_unlock(&g_modmx);
}

static void open_mods(void) {
    const int xxh32 = g_xxh32_data;    /* one hash for all: the main pack's, if there is one */
    pthread_mutex_lock(&g_modmx);
    for (int i = 0; i < g_nmods; i++) {
        char p[1300], prefix[1300];
        snprintf(p, sizeof p, "%s/textures.ini", g_mods[i]);
        snprintf(prefix, sizeof prefix, "%s/", g_mods[i]);
        const int before = g_nkey;
        if (parse_ini(p, prefix, -1) < 0) continue;
        if (g_dir[0] && g_xxh32_data != xxh32) fprintf(stderr, "texpack: mod %s uses another hash than the main pack; its images will not be found\n", g_mods[i]);
        if (g_dir[0]) g_xxh32_data = xxh32;
        fprintf(stderr, "texpack: mod %s: %d new keys\n", g_mods[i], g_nkey - before);
    }
    pthread_mutex_unlock(&g_modmx);
}

/* Effect colour boost: <pack>/hdui/boost.txt, lines "<data hash, 8 hex> <gain> [RRGGBB]". Draws using one of these
   textures have their tint raised by up to <gain>, keeping its hue and never past full strength (the game's
   element colours for weapon slashes are dim: fire is 148,0,35). With RRGGBB the texture is drawn as added
   light in that colour, at the strength of the game's own tint, even where the game subtracts it (the light
   element's sparkle takes blue away from the scene, which looks black). A line "<hash> tint RRGGBB RRGGBB"
   swaps one game tint for another on that texture only (the swing trail is shared by every element; ice's
   deep blue becomes a lighter blue), at the game's own strength; two per texture. '#' starts a comment. */
#define MAX_BOOST 64
static uint32_t g_boost_hash[MAX_BOOST], g_boost_col[MAX_BOOST]; static float g_boost_gain[MAX_BOOST]; static int g_nboost;
#define MAX_MAP 32
static uint32_t g_map_hash[MAX_MAP], g_map_from[MAX_MAP], g_map_to[MAX_MAP]; static int g_nmap;
static const char *g_boost_files[64]; static int g_nboost_files;
void texpack_set_boost_files(const char *const *files, int n) {
    g_nboost_files = n < 64 ? n : 64;
    for (int i = 0; i < g_nboost_files; i++) g_boost_files[i] = files[i];
}
static void boost_file(const char *p);
static void boost_load(const char *dir) {
    g_nboost = 0; g_nmap = 0;
    char p[1200];
    snprintf(p, sizeof p, "%s/hdui/boost.txt", dir);
    boost_file(p);
    for (int i = 0; i < g_nboost_files; i++) boost_file(g_boost_files[i]);
    if (g_nboost || g_nmap) fprintf(stderr, "texpack: %d effect textures get a colour boost, %d tint swaps\n", g_nboost, g_nmap);
}
static void boost_file(const char *p) {
    char line[256];
    FILE *f = fopen(p, "r");
    if (!f) return;
    while (fgets(line, sizeof line, f) && g_nboost < MAX_BOOST) {
        unsigned h, col = 0; float g;
        if (line[0] == '#') continue;
        unsigned from, to;
        if (sscanf(line, "%8x tint %6x %6x", &h, &from, &to) == 3) {
            if (g_nmap < MAX_MAP) { g_map_hash[g_nmap] = h; g_map_from[g_nmap] = from | 0x1000000u; g_map_to[g_nmap] = to; g_nmap++; }
            continue;
        }
        const int n = sscanf(line, "%8x %f %6x", &h, &g, &col);
        if (n < 2 || (g <= 1.0f && n < 3)) continue;
        g_boost_hash[g_nboost] = h; g_boost_gain[g_nboost] = g; g_boost_col[g_nboost] = n == 3 ? (col | 0x1000000u) : 0; g_nboost++;
    }
    fclose(f);
}
int texpack_tintmap(uint32_t data_hash, uint32_t m[4]) {
    int k = 0;
    m[0] = m[1] = m[2] = m[3] = 0;
    for (int i = 0; i < g_nmap && k < 2; i++) if (g_map_hash[i] == data_hash) { m[2 * k] = g_map_from[i]; m[2 * k + 1] = g_map_to[i]; k++; }
    return k;
}
uint32_t texpack_recolour(uint32_t data_hash) {
    for (int i = 0; i < g_nboost; i++) if (g_boost_hash[i] == data_hash) return g_boost_col[i];
    return 0;
}
float texpack_boost(uint32_t data_hash) {
    for (int i = 0; i < g_nboost; i++) if (g_boost_hash[i] == data_hash) return g_boost_gain[i];
    return 0.0f;
}

/* SeedVR2 (folder "medium") from Low up, PSU's pictures (folder "psu") from Medium up, ChatGPT (folder "high") at High; layer_rank places each against the main pack */
static void open_enemies(const char *dir) {
    static const char *const Q[3] = { "medium", "psu", "high" };
    static const char *const WHAT[3] = { "SeedVR2", "PSU", "ChatGPT" };
    static const int LAYER[3] = { 3, 4, 2 }, FROM[3] = { 1, 2, 3 };
    for (int i = 0; i < 3; i++) {
        if (g_texq < FROM[i]) continue;
        char p[1300], prefix[64];
        snprintf(p, sizeof p, "%s/hdui/enemies/%s/textures.ini", dir, Q[i]);
        snprintf(prefix, sizeof prefix, "hdui/enemies/%s/", Q[i]);
        const int before = g_nkey;
        if (parse_ini(p, prefix, LAYER[i]) >= 0)
            fprintf(stderr, "texpack: %s textures (folder %s): %d new keys%s\n", WHAT[i], Q[i], g_nkey - before,
                    i == 2 ? "" : i == 1 ? ", over the main pack" : g_texq == 1 ? ", over the main pack (Textures Low)" : ", under the main pack");
    }
}

void texpack_set_textures(int q) { g_texq = q < 0 ? 0 : q > 3 ? 3 : q; }
int texpack_textures(void) { return g_texq; }

int texpack_open(const char *dir) {
    char p[1200];
    boost_load(dir);
    snprintf(p, sizeof p, "%s/textures.ini", dir);
    const int bad = parse_ini(p, "", 0);
    if (bad < 0) {   /* no main pack: the HD layer (hdui/) can be installed on its own */
        snprintf(p, sizeof p, "%s/hdui/textures.ini", dir);
        if (parse_ini(p, "hdui/", 1) < 0) return 0;
        snprintf(g_dir, sizeof g_dir, "%s", dir);
        fprintf(stderr, "texpack: %s: no main pack, HD layer only: %d keys\n", dir, g_nkey_hdui);
        open_enemies(dir);
        open_mods();
        return g_nkey;
    }
    snprintf(g_dir, sizeof g_dir, "%s", dir);
    fprintf(stderr, "texpack: %s: %d keys for %d images (%d lines skipped)\n", dir, g_nkey, g_npath, bad);
    /* the optional HD UI layer: <pack>/hdui/textures.ini, switched by the HD UI setting */
    snprintf(p, sizeof p, "%s/hdui/textures.ini", dir);
    if (parse_ini(p, "hdui/", 1) >= 0) fprintf(stderr, "texpack: HD UI layer: %d keys\n", g_nkey_hdui);
    open_enemies(dir);
    open_mods();
    return g_nkey;
}

/* Reads textures.ini (and hdui/textures.ini) again, for testing new images without restarting.
   Path indices stay the same; newly listed images are appended. Call on the thread that looks textures up. */
uint8_t *texpack_load_extra(const char *rel, int *w, int *h) {   /* a file of the HD UI pack that no texture key names */
    if (!g_dir[0] || !g_hdui) return NULL;
    char p[2400];
    int n = 0;
    snprintf(p, sizeof p, "%s/%s", g_dir, rel);
    return stbi_load(p, w, h, &n, 4);
}

int texpack_reload(void) {
    btn_pack_changed();
    memset(g_slot, 0, sizeof g_slot);
    g_keygen++;
    g_nrows = 0;
    g_nkey = g_nkey_hdui = 0;
    if (!g_dir[0]) { open_mods(); return g_nkey; }
    char d[1024];
    snprintf(d, sizeof d, "%s", g_dir);
    return texpack_open(d);
}

void texpack_set_hdui(int on) { g_hdui = on; btn_pack_changed(); }
int texpack_hdui(void) { return g_hdui; }

int texpack_loaded(void) { return g_nkey > 0; }
int texpack_count(void) { return g_npath; }

static uint32_t data_hash(const psp_tex_raw *t) {
    if (t->bufw <= t->w) {
        const uint32_t total = t->bufw * t->h + (t->w - t->bufw);
        const size_t n = (size_t)t->bpp_bits * total / 8;
        return g_xxh32_data ? XXH32(t->data, n, 0xBACD7814u) : (uint32_t)XXH64(t->data, n, 0xBACD7814u);
    }
    const size_t line = (size_t)t->bpp_bits * t->w / 8, stride = (size_t)t->bpp_bits * t->bufw / 8;
    uint32_t r = 0;
    const uint8_t *p = t->data;
    for (uint32_t y = 0; y < t->h; y++, p += stride)
        r = (r * 11) ^ (g_xxh32_data ? XXH32(p, line, 0xBACD7814u) : (uint32_t)XXH64(p, line, 0xBACD7814u));
    return r;
}

/* for compose.c: a key straight from the table, and the pack's data hash */
int texpack_find_key(uint64_t k) { return g_nkey ? key_find(k) : -1; }
uint32_t texpack_hash_data(const void *p, size_t n) { return g_xxh32_data ? XXH32(p, n, 0xBACD7814u) : (uint32_t)XXH64(p, n, 0xBACD7814u); }

/* the data hash of the texture the game has set, with or without a pack (the button signs) */
uint32_t texpack_hash_current(void) {
    psp_tex_raw t;
    return psp_gpu_tex_raw(&t) && t.w && t.h && t.psm < 8 ? data_hash(&t) : 0;
}
uint32_t texpack_last_data = 0;   /* data hash of the last texture looked up (screens are told apart by it) */
/* Any-palette fallback: CLUT8 pictures in the pack are keyed to the palette they were dumped with. The game
   recolours character sheets (skin tone, dyes), so the same data comes back with another palette and the
   picture is missed. This table finds a picture by its data hash alone; gl_ge.c then turns it into an
   index map of the live texture and paints it with the live palette. */
#define AP_SLOTS 32768
static struct { uint32_t h; int path; } g_ap[AP_SLOTS];
static unsigned g_ap_gen = ~0u;
int texpack_last_repal;
static int anypal_find(uint32_t h) {
    if (g_ap_gen != g_keygen) {
        memset(g_ap, 0, sizeof g_ap);
        for (uint32_t i = 0; i < TP_SLOTS; i++) {
            if (!g_slot[i].path || !(g_slot[i].key >> 32) || is_rows_key(g_slot[i].key)) continue;
            if (g_slot[i].layer == 1 && !g_hdui) continue;
            const char *pp = g_path[g_slot[i].path - 1];
            const size_t n = strlen(pp);
            if ((n > 8 && !strcmp(pp + n - 8, ".idx.png")) || (n > 9 && !strcmp(pp + n - 9, ".ramp.png"))) continue;
            const uint32_t dh = (uint32_t)g_slot[i].key;
            uint32_t s = (dh * 2654435761u) & (AP_SLOTS - 1);
            int dup = 0;
            while (g_ap[s].path) { if (g_ap[s].h == dh) { dup = 1; break; } s = (s + 1) & (AP_SLOTS - 1); }
            if (!dup) { g_ap[s].h = dh; g_ap[s].path = g_slot[i].path; }
        }
        g_ap_gen = g_keygen;
    }
    for (uint32_t s = (h * 2654435761u) & (AP_SLOTS - 1); g_ap[s].path; s = (s + 1) & (AP_SLOTS - 1))
        if (g_ap[s].h == h) return g_ap[s].path - 1;
    return -1;
}

/* debug: a file named watch_tex logs every texture drawn for the next 15 seconds, once each (pack image or miss) */
extern int texpack_watch_gen;
volatile int texpack_watch;   /* frames left; set by the trigger, counted down per vblank */
static int watch_seen(uint64_t k) {
    static uint64_t seen[4096]; static int gen = -1;
    if (gen != texpack_watch_gen) { memset(seen, 0, sizeof seen); gen = texpack_watch_gen; }
    k |= 1;
    for (uint32_t s = slot_of(k) & 4095, n = 0; n < 4096; s = (s + 1) & 4095, n++) {
        if (seen[s] == k) return 1;
        if (!seen[s]) { seen[s] = k; return 0; }
    }
    return 1;
}
int texpack_watch_gen;
static void watch_log(uint64_t key, int r, const psp_tex_raw *t) {
    if (texpack_watch <= 0 || watch_seen(key)) return;
    if (r >= 0) fprintf(stderr, "texwatch: %016llx %ux%u -> %s\n", (unsigned long long)key, t->w, t->h, g_path[r]);
    else fprintf(stderr, "texwatch: %016llx %ux%u psm %u miss\n", (unsigned long long)key, t->w, t->h, t->psm);
}

int texpack_find_current(void) {
    g_miss_valid = 0;
    texpack_last_repal = 0;
    if (!g_nkey && !g_dump) return -1;
    psp_tex_raw t;
    if (!psp_gpu_tex_raw(&t) || !t.w || !t.h) return -1;
    if (t.psm >= 8) return -1;   /* DXT: not handled yet */
    g_lookups++;
    const uint64_t h = data_hash(&t);
    texpack_last_data = (uint32_t)h;
    uint32_t mid[V_N];
    const int pal = t.psm >= 4 && t.psm <= 7;
    if (pal) {
        uint32_t ext = t.clut_load + t.clut_base_bytes;
        if (ext > t.clut_max) ext = t.clut_max;
        if (ext > 1024) ext = 1024;
        const uint32_t c = XXH32(t.clut, ext, 0xC0108888u);
        const uint32_t c3 = (uint32_t)XXH3_64bits(t.clut, ext);
        const uint32_t cl = XXH32(t.clut, t.clut_load > 1024 ? 1024 : t.clut_load, 0xC0108888u);
        /* PPSSPP keeps whole command words, so the palette format register carries its 0xC5 */
        const uint32_t cfmt = 0xC5000000u | (t.cmode & 0xFFFFFFu);
        mid[V_CLUT_DIM] = c ^ cfmt ^ t.dim; mid[V_CLUT] = c; mid[V_DIM] = t.dim; mid[V_ZERO] = 0;
        mid[V_CLUT3_DIM] = c3 ^ cfmt ^ t.dim; mid[V_CLUT_LOAD_DIM] = cl ^ cfmt ^ t.dim;
    } else {
        for (int v = 0; v < V_N; v++) mid[v] = 0xFFFFFFFFu;
        mid[V_DIM] = t.dim; mid[V_ZERO] = 0;
    }
    /* PPSSPP's own key: palette ^ palette format ^ size for paletted textures, size otherwise */
    g_miss_key = ((uint64_t)(pal ? mid[V_CLUT_DIM] : mid[V_DIM]) << 32) | h;
    if (!g_nkey) { g_miss_valid = 1; return -1; }
    /* last resort, paletted textures only: an entry whose data hash is written as 00000000 matches any
       data with that palette. The game reuses these buffers without clearing them, so rows below a
       portrait hold leftovers and its data hash keeps changing; the palette is the portrait's own. */
    mid[V_ANYDATA] = pal ? mid[V_CLUT_DIM] : 0xFFFFFFFFu;
    for (int v = 0; v < V_N; v++) {
        if (mid[v] == 0xFFFFFFFFu) continue;
        const int r = key_find(((uint64_t)mid[v] << 32) | (v == V_ANYDATA ? 0 : h));
        if (r >= 0) {
            g_hits[v]++;
            static uint8_t shown[16384];   /* each image logged once, the first time it is used */
            if (r < 16384 && !shown[r]) { shown[r] = 1; fprintf(stderr, "texpack: %08x%08x -> %s (%s)\n", mid[v], (uint32_t)h, g_path[r], V_NAME[v]); }
            watch_log(((uint64_t)mid[v] << 32) | (uint32_t)h, r, &t);
            return r;
        }
    }
    if (pal && t.bufw <= t.w)
        for (int i = 0; i < g_nrows; i++) {
            const uint32_t rows = g_rows[i];
            if (rows >= t.h) continue;
            const size_t n = (size_t)t.bpp_bits * t.bufw * rows / 8;
            const uint32_t h2 = g_xxh32_data ? XXH32(t.data, n, 0xBACD7814u) : (uint32_t)XXH64(t.data, n, 0xBACD7814u);
            const int r = key_find(((uint64_t)(0x52000000u | rows) << 32) | h2);
            if (r >= 0) {
                static int nlog;
                if (nlog++ < 8) fprintf(stderr, "texpack: first %u rows %08x -> %s\n", rows, h2, g_path[r]);
                return r;
            }
        }
    if (t.psm == 5 && t.bufw <= t.w) {
        const int r = anypal_find((uint32_t)h);
        if (r >= 0) {
            texpack_last_repal = 1;
            static int nlog;
            if (nlog++ < 16) fprintf(stderr, "texpack: %08x in another palette -> %s (repainted)\n", (uint32_t)h, g_path[r]);
            return r;
        }
    }
    g_misses++;
    g_miss_valid = 1;
    watch_log(g_miss_key, -1, &t);
    if (!g_dump) {   /* debug: what was hashed, to compare against the pack offline */
        static int n;
        if (n < 60) {
            n++;
            fprintf(stderr, "texpack-miss: data %08x psm %u %ux%u bufw %u dim %03x clut load %u max %u base %u mids %08x %08x %08x\n",
                    (uint32_t)h, t.psm, t.w, t.h, t.bufw, t.dim, t.clut_load, t.clut_max, t.clut_base_bytes,
                    mid[V_CLUT_DIM], mid[V_CLUT], mid[V_CLUT3_DIM]);
        }
    }
    return -1;
}

const char *texpack_path(int entry) { return entry >= 0 && entry < g_npath ? g_path[entry] : "?"; }

uint8_t *texpack_load(int entry, int *w, int *h) {
    if (entry < 0 || entry >= g_npath) return NULL;
    char p[2400];
    if (g_path[entry][0] == '/') snprintf(p, sizeof p, "%s", g_path[entry]);   /* a mod's */
    else snprintf(p, sizeof p, "%s/%s", g_dir, g_path[entry]);
    int n = 0;
    uint8_t *px = stbi_load(p, w, h, &n, 4);
    if (!px) fprintf(stderr, "texpack: cannot load %s (%s)\n", p, stbi_failure_reason());
    if (px && btn_active()) {   /* the chosen button signs */
        uint32_t sh[16];
        const int ns = btn_sheets(sh, 16);
        const size_t l = strlen(g_path[entry]);
        for (int i = 0; i < ns; i++) if (entry_has_data(entry, sh[i])) btn_patch_sheet(sh[i], px, *w, *h, l >= 15 && !strcmp(g_path[entry] + l - 15, "hud_sheet_L.png"));
    }
    return px;
}

void texpack_free(uint8_t *px) { stbi_image_free(px); }

/* Index maps: an entry whose file ends in ".idx.png" is a greyscale image of palette indexes, painted
   with the palette the game uses at that moment, so recoloured textures keep their colours. */
int texpack_is_index(int entry) {
    if (entry < 0 || entry >= g_npath) return 0;
    const size_t n = strlen(g_path[entry]);
    return (n > 8 && !strcmp(g_path[entry] + n - 8, ".idx.png")) || (n > 9 && !strcmp(g_path[entry] + n - 9, ".ramp.png"));
}
/* Ramp maps: an index map for 16-colour textures whose palette is a fade (armor lines, soft effects). The grey
   value is index * 16 plus the part of the way to the next index, so the picture is painted with every
   in-between shade and not just the palette's 16 steps. */
int texpack_is_ramp(int entry) {
    if (entry < 0 || entry >= g_npath) return 0;
    const size_t n = strlen(g_path[entry]);
    return n > 9 && !strcmp(g_path[entry] + n - 9, ".ramp.png");
}
uint8_t *texpack_load_index(int entry, int *w, int *h) {
    if (entry < 0 || entry >= g_npath) return NULL;
    char p[2400];
    if (g_path[entry][0] == '/') snprintf(p, sizeof p, "%s", g_path[entry]);
    else snprintf(p, sizeof p, "%s/%s", g_dir, g_path[entry]);
    int n = 0;
    uint8_t *px = stbi_load(p, w, h, &n, 1);
    if (!px) fprintf(stderr, "texpack: cannot load %s (%s)\n", p, stbi_failure_reason());
    return px;
}

/* A one-channel picture of the pack by its name (hdui/psu/clouds.png); NULL without a word if it is not there. */
const char *texpack_dir(void) { return g_dir; }
uint8_t *texpack_load_grey(const char *rel, int *w, int *h) {
    if (!g_dir[0]) return NULL;
    char p[2400];
    int n = 0;
    snprintf(p, sizeof p, "%s/%s", g_dir, rel);
    return stbi_load(p, w, h, &n, 1);
}

static void *dump_main(void *arg) {
    (void)arg;
    char dir[1200], p[1300], ini[1300];
    snprintf(dir, sizeof dir, "%s/new", g_dump_dir);
    mkdir(g_dump_dir, 0777);
    mkdir(dir, 0777);
    snprintf(ini, sizeof ini, "%s/textures_new.ini", dir);
    for (;;) {
        pthread_mutex_lock(&g_qmx);
        while (!g_qcount) pthread_cond_wait(&g_qcv, &g_qmx);
        const uint64_t key = g_q[g_qhead].key;
        uint8_t *px = g_q[g_qhead].px;
        const int w = g_q[g_qhead].w, h = g_q[g_qhead].h;
        g_qhead = (g_qhead + 1) % DUMP_Q;
        g_qcount--;
        pthread_mutex_unlock(&g_qmx);
        snprintf(p, sizeof p, "%s/00000000%016llx.png", dir, (unsigned long long)key);
        if (access(p, F_OK) != 0) {   /* saved by an earlier run: keep it */
            if (stbi_write_png(p, w, h, 4, px, w * 4)) {
                FILE *f = fopen(ini, "a");
                if (f) { fprintf(f, "00000000%016llx = new/00000000%016llx.png\n", (unsigned long long)key, (unsigned long long)key); fclose(f); }
                g_nsaved++;
                if (g_nsaved <= 20 || g_nsaved % 100 == 0) fprintf(stderr, "texdump: saved %s (%dx%d), %llu so far\n", p, w, h, (unsigned long long)g_nsaved);
            } else fprintf(stderr, "texdump: cannot write %s\n", p);
        }
        free(px);
    }
    return NULL;
}

void texpack_set_dump(int on, const char *dir) {
    if (dir && *dir && !g_dump_dir[0]) snprintf(g_dump_dir, sizeof g_dump_dir, "%s", dir);
    if (on && !g_dump_dir[0]) return;
    if (on && !g_qthread) {
        pthread_t th;
        if (pthread_create(&th, NULL, dump_main, NULL) != 0) return;
        pthread_detach(th);
        g_qthread = 1;
        fprintf(stderr, "texdump: saving textures the pack does not have to %s/new\n", g_dump_dir);
    }
    g_dump = on;
}
int texpack_dumping(void) { return g_dump; }
const char *texpack_dump_dir(void) { return g_dump ? g_dump_dir : NULL; }

void texpack_dump_current(const uint32_t *rgba, int w, int h) {
    if (!g_dump || !g_miss_valid || !rgba || w <= 0 || h <= 0) return;
    const uint64_t key = g_miss_key ? g_miss_key : 1;
    uint32_t s = slot_of(key) & (DUMP_SET - 1);
    while (g_dumped[s] && g_dumped[s] != key) s = (s + 1) & (DUMP_SET - 1);
    if (g_dumped[s]) return;                       /* already saved this run */
    if (g_ndumped >= DUMP_SET * 3 / 4) return;
    uint8_t *copy = (uint8_t *)malloc((size_t)w * h * 4);
    if (!copy) return;
    memcpy(copy, rgba, (size_t)w * h * 4);
    pthread_mutex_lock(&g_qmx);
    if (g_qcount == DUMP_Q) {                      /* the writer is behind: try again next time */
        pthread_mutex_unlock(&g_qmx);
        free(copy);
        g_nskipped_dump++;
        return;
    }
    const int i = (g_qhead + g_qcount) % DUMP_Q;
    g_q[i].key = g_miss_key; g_q[i].px = copy; g_q[i].w = w; g_q[i].h = h;
    g_qcount++;
    pthread_cond_signal(&g_qcv);
    pthread_mutex_unlock(&g_qmx);
    g_dumped[s] = key;
    g_ndumped++;
}

void texpack_report(void *file) {
    FILE *out = (FILE *)file;
    if (g_dump || g_nsaved) fprintf(out, "  texture dump       %llu saved, %llu queued, %llu put off\n", (unsigned long long)g_nsaved, (unsigned long long)g_ndumped, (unsigned long long)g_nskipped_dump);
    if (!g_nkey) return;
    fprintf(out, "  texpack            %llu lookups: %llu replaced, %llu not in the pack;",
            (unsigned long long)g_lookups, (unsigned long long)(g_lookups - g_misses), (unsigned long long)g_misses);
    for (int v = 0; v < V_N; v++) if (g_hits[v]) fprintf(out, " %s %llu", V_NAME[v], (unsigned long long)g_hits[v]);
    fprintf(out, "\n");
}
