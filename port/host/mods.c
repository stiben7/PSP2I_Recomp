#include "mods.h"
#include "mods_builtin.h"

#include <ctype.h>
#include <dirent.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "cheats.h"
#include "extra_pa.h"
#include "pa_colour.h"
#include "texpack.h"

int psp_io_has_disc_image(void);
void psp_io_set_redirect(int (*fn)(const char *guest, char *host, size_t cap));
void gl_ge_reload_pack(void);

#define MAX_MODS 64
typedef struct {
    char dir[128], name[96], hint[200];
    char tex[1200], codes[1200], files[1200], boost[1200];   /* "" if it has none */
    int on, at_start, pack, pa_element;   /* pa_element: photon_arts=element in mod.ini */
    int extra_pa;                         /* extra_photon_arts=on in mod.ini (port/host/extra_pa.c) */
    int replaced;                         /* a newer version came in while its disc files were in use */
    int64_t id;                           /* the date of its folder: another one means it was replaced */
} mod;
static mod g_mod[MAX_MODS];
static int g_n;
static char g_root[1024];
static char *g_want[MAX_MODS]; static int g_nwant;

static struct { char *guest, *host; } *g_file;
static int g_nfile, g_cfile;

static int exists(const char *p) { struct stat st; return stat(p, &st) == 0; }

static int by_name(const void *a, const void *b) { return strcasecmp(((const mod *)a)->dir, ((const mod *)b)->dir); }

static void read_about(mod *m) {
    char p[1300], line[600], author[64] = "", ver[32] = "", desc[120] = "";
    snprintf(p, sizeof p, "%s/%s/mod.ini", g_root, m->dir);
    FILE *f = fopen(p, "r");
    if (f) {
        while (fgets(line, sizeof line, f)) {
            char *v = strchr(line, '=');
            if (!v) continue;
            *v++ = 0;
            while (isspace((unsigned char)*v)) v++;
            v[strcspn(v, "\r\n")] = 0;
            char *k = line, *e = line + strlen(line);
            if (!strncmp(k, "\xEF\xBB\xBF", 3)) k += 3;
            while (isspace((unsigned char)*k)) k++;
            while (e > k && isspace((unsigned char)e[-1])) *--e = 0;
            if (!strcasecmp(k, "name") && *v) snprintf(m->name, sizeof m->name, "%s", v);
            else if (!strcasecmp(k, "author")) snprintf(author, sizeof author, "%s", v);
            else if (!strcasecmp(k, "version")) snprintf(ver, sizeof ver, "%s", v);
            else if (!strcasecmp(k, "description")) snprintf(desc, sizeof desc, "%s", v);
            else if (!strcasecmp(k, "photon_arts")) m->pa_element = !strcasecmp(v, "element");
            else if (!strcasecmp(k, "extra_photon_arts")) m->extra_pa = !strcasecmp(v, "on");
        }
        fclose(f);
    }
    char what[80] = "";
    snprintf(what, sizeof what, "%s%s%s%s%s", m->tex[0] ? "textures, " : "", m->files[0] ? "game files, " : "", m->codes[0] ? "codes, " : "",
             m->boost[0] || m->pa_element ? "effect colours, " : "", m->extra_pa ? "combat, " : "");
    const size_t n = strlen(what);
    if (n) { what[n - 2] = 0; what[0] = (char)toupper((unsigned char)what[0]); }
    else snprintf(what, sizeof what, "Nothing usable in this folder");
    snprintf(m->hint, sizeof m->hint, "%s%s%s%s%s%s%s", desc[0] ? desc : what, author[0] ? "  by " : "", author, ver[0] ? "  v" : "", ver, "", "");
}

static void add_files(const char *host, const char *guest, int depth) {
    DIR *d = opendir(host);
    if (!d) return;
    for (struct dirent *e; (e = readdir(d));) {
        if (e->d_name[0] == '.') continue;
        char h[1500], g[600];
        snprintf(h, sizeof h, "%s/%s", host, e->d_name);
        snprintf(g, sizeof g, "%s%s%s", guest, *guest ? "/" : "", e->d_name);
        struct stat st;
        if (stat(h, &st)) continue;
        if (S_ISDIR(st.st_mode)) { if (depth < 8) add_files(h, g, depth + 1); continue; }
        int k = 0;
        while (k < g_nfile && strcasecmp(g_file[k].guest, g)) k++;
        if (k == g_nfile) {
            if (g_nfile == g_cfile) {
                void *q = realloc(g_file, (size_t)(g_cfile + 256) * sizeof *g_file);
                if (!q) break;
                g_file = q; g_cfile += 256;
            }
            g_file[g_nfile++].guest = strdup(g);
        } else free(g_file[k].host);
        g_file[k].host = strdup(h);
    }
    closedir(d);
}

static int redirect(const char *guest, char *host, size_t cap) {
    const char *p = guest;
    if (!strncasecmp(p, "disc0:", 6)) p += 6;
    else if (!strncasecmp(p, "umd0:", 5)) p += 5;
    else return 0;
    while (*p == '/') p++;
    for (int i = 0; i < g_nfile; i++) if (!strcasecmp(g_file[i].guest, p) && exists(g_file[i].host)) {   /* gone when the mod was just replaced: the disc's own */
         snprintf(host, cap, "%s", g_file[i].host); return 1; }
    return 0;
}

static void textures(void) {
    const char *dirs[MAX_MODS];
    int n = 0;
    for (int i = 0; i < g_n; i++) if (g_mod[i].on && g_mod[i].tex[0]) dirs[n++] = g_mod[i].tex;
    texpack_set_mods(dirs, n);
}

/* effect colours: boost.txt lists (port/host/texpack.c) and Photon Arts by weapon element (port/host/pa_colour.c) */
static void colours(void) {
    const char *files[MAX_MODS];
    int n = 0, pa = 0;
    for (int i = 0; i < g_n; i++) if (g_mod[i].on) {
        if (g_mod[i].boost[0]) files[n++] = g_mod[i].boost;
        pa |= g_mod[i].pa_element;
    }
    texpack_set_boost_files(files, n);
    pa_colour_set_mod(pa);
}

/* combat: R+Triangle / R+Square Photon Arts for melee weapons and guns (port/host/extra_pa.c) */
static void combat(void) {
    int on = 0;
    for (int i = 0; i < g_n; i++) if (g_mod[i].on) on |= g_mod[i].extra_pa;
    extra_pa_set_mod(on);
}

static void readme(void) {
    char p[1200];
    snprintf(p, sizeof p, "%s/README.txt", g_root);
    if (exists(p)) return;
    FILE *f = fopen(p, "w");
    if (!f) return;
    fputs("Mods for Phantasy Star Portable 2 Infinity\n\n"
          "Give each mod its own folder in here, then start the game and switch it on in Settings, Mods.\n"
          "A mod folder can hold any of these:\n\n"
          "  mod.ini              name=, author=, version=, description= (all optional)\n"
          "  textures.ini + PNGs  a texture pack in the PPSSPP format; it goes on top of the main HD pack\n"
          "                       (a folder named textures works too)\n"
          "  files/PSP_GAME/...   files that replace the ones on the disc, in the same folders\n"
          "  cheats.ini           codes in the CWCheat format; all of them are on while the mod is on\n"
          "  boost.txt            effect colours: \"<texture hash> <gain> [RRGGBB]\" or \"<hash> tint RRGGBB RRGGBB\"\n"
          "  photon_arts=element  (in mod.ini) Photon Arts take the colour of the weapon's element\n"
          "  extra_photon_arts=on (in mod.ini) melee weapons and guns get L+Triangle and L+Square Photon Arts\n\n"

          "When two mods change the same thing, the one later in the alphabet wins.\n", f);
    fclose(f);
}

/* The mods every build carries (mods_builtin.c): their files are written when missing, and the first time this
   build's set is installed they are switched on. After that the Mods tab's choice (psp2i.ini) stands. */
static void builtin_mods(void) {
    char p[1300], mark[1300];
    snprintf(mark, sizeof mark, "%s/.builtin_v1", g_root);
    const int first = !exists(mark);
    for (const builtin_file *b = BUILTIN_MODS; b->dir; b++) {
        snprintf(p, sizeof p, "%s/%s", g_root, b->dir);
        mkdir(p, 0777);
        snprintf(p, sizeof p, "%s/%s/%s", g_root, b->dir, b->file);
        if (!exists(p)) {
            FILE *f = fopen(p, "wb");
            if (f) { fwrite(b->data, 1, (size_t)b->len, f); fclose(f); fprintf(stderr, "mods: installed %s/%s\n", b->dir, b->file); }
        }
        /* cheat-like mods are carried but never switched on for the player */
        static const char *const OFF_BY_DEFAULT[] = { "Developer-Test-Missions", "Unlock-Costumes", "Unlock-Open-Missions", "Unlock-Room-Items", "Unlock-Story-Missions", NULL };
        int opt_in = 0;
        for (int k = 0; OFF_BY_DEFAULT[k]; k++) if (!strcmp(OFF_BY_DEFAULT[k], b->dir)) opt_in = 1;
        if (first && !opt_in) {
            int have = 0;
            for (int k = 0; k < g_nwant; k++) if (!strcmp(g_want[k], b->dir)) have = 1;
            if (!have && g_nwant < MAX_MODS) g_want[g_nwant++] = strdup(b->dir);
        }
    }
    if (first) { FILE *f = fopen(mark, "w"); if (f) { fputs("The built-in mods were switched on once; the Mods tab decides from now on.\n", f); fclose(f); } }
}

static void read_mod(mod *m, const char *dir) {   /* what its folder holds; the caller sets what is on */
    char p[1300], q[1400];
    snprintf(p, sizeof p, "%s/%s", g_root, dir);
    memset(m, 0, sizeof *m);
    m->pack = -1;
    struct stat st;
    if (!stat(p, &st)) m->id = (int64_t)st.st_mtime;
    snprintf(m->dir, sizeof m->dir, "%s", dir);
    snprintf(m->name, sizeof m->name, "%.95s", dir);
    snprintf(q, sizeof q, "%s/textures.ini", p);
    if (exists(q)) snprintf(m->tex, sizeof m->tex, "%.1199s", p);
    else { snprintf(q, sizeof q, "%s/textures/textures.ini", p); if (exists(q)) snprintf(m->tex, sizeof m->tex, "%.1100s/textures", p); }
    snprintf(q, sizeof q, "%s/files", p);
    if (exists(q)) snprintf(m->files, sizeof m->files, "%.1199s", q);
    else { snprintf(q, sizeof q, "%s/PSP_GAME", p); if (exists(q)) snprintf(m->files, sizeof m->files, "%.1199s", p); }
    snprintf(q, sizeof q, "%s/boost.txt", p);
    if (exists(q)) snprintf(m->boost, sizeof m->boost, "%.1199s", q);
    static const char *const CODES[] = { "cheats.ini", "NPJH50332.ini" };
    for (int k = 0; k < 2 && !m->codes[0]; k++) { snprintf(q, sizeof q, "%s/%s", p, CODES[k]); if (exists(q)) snprintf(m->codes, sizeof m->codes, "%.1199s", q); }
    read_about(m);
}

void mods_init(const char *base) {
    snprintf(g_root, sizeof g_root, "%s/mods", base);
    mkdir(g_root, 0777);
    readme();
    builtin_mods();
    DIR *d = opendir(g_root);
    if (!d) return;
    for (struct dirent *e; (e = readdir(d)) && g_n < MAX_MODS;) {
        if (e->d_name[0] == '.' || strlen(e->d_name) >= sizeof g_mod[0].dir) continue;
        char p[1300];
        snprintf(p, sizeof p, "%s/%s", g_root, e->d_name);
        struct stat st;
        if (stat(p, &st) || !S_ISDIR(st.st_mode)) continue;
        read_mod(&g_mod[g_n++], e->d_name);
    }
    closedir(d);
    qsort(g_mod, (size_t)g_n, sizeof *g_mod, by_name);
    for (int i = 0; i < g_n; i++) {
        mod *m = &g_mod[i];
        for (int k = 0; k < g_nwant; k++) if (!strcmp(g_want[k], m->dir)) m->on = 1;
        m->at_start = m->on;
        if (m->on && m->files[0]) {
            char h[1300];
            if (!strcmp(m->files + strlen(m->files) - 6, "/files")) add_files(m->files, "", 0);
            else { snprintf(h, sizeof h, "%s/PSP_GAME", m->files); add_files(h, "PSP_GAME", 0); }
        }
        fprintf(stderr, "mods: %s (%s)%s\n", m->dir, m->hint, m->on ? " on" : "");
    }
    if (g_nfile) { psp_io_set_redirect(redirect); fprintf(stderr, "mods: %d disc files replaced\n", g_nfile); }
    textures();
    colours();
    combat();
}

void mods_load_codes(void) {
    for (int i = 0; i < g_n; i++) if (g_mod[i].codes[0]) {
        g_mod[i].pack = cheats_pack_load(g_mod[i].codes);
        cheats_pack_enable(g_mod[i].pack, g_mod[i].on);
    }
}

/* The folder changed while the game runs (Import mods). New mods go to the end of the list, switched off, so that
   nothing in use moves; the next start sorts them in. A replaced one stays as it was, on or off. */
static atomic_int g_changed;
void mods_changed(void) { atomic_store(&g_changed, 1); }   /* any thread */
void mods_frame(void) {
    if (!atomic_exchange(&g_changed, 0)) return;
    DIR *d = opendir(g_root);
    if (!d) return;
    int n = 0, redo = 0;
    for (struct dirent *e; (e = readdir(d));) {
        if (e->d_name[0] == '.' || strlen(e->d_name) >= sizeof g_mod[0].dir) continue;
        char p[1300];
        snprintf(p, sizeof p, "%s/%s", g_root, e->d_name);
        struct stat st;
        if (stat(p, &st) || !S_ISDIR(st.st_mode)) continue;
        int i = 0;
        while (i < g_n && strcmp(g_mod[i].dir, e->d_name)) i++;
        if (i < g_n && g_mod[i].id == (int64_t)st.st_mtime) continue;
        if (i == g_n && g_n >= MAX_MODS) continue;
        static mod m;
        read_mod(&m, e->d_name);
        if (i < g_n) {
            const mod *o = &g_mod[i];
            m.on = o->on; m.at_start = o->at_start;
            m.replaced = o->replaced || (o->on && (o->files[0] || m.files[0]));
            cheats_pack_enable(o->pack, 0);
            redo |= o->on;
        }
        if (m.codes[0]) { m.pack = cheats_pack_load(m.codes); cheats_pack_enable(m.pack, m.on); }
        g_mod[i] = m;
        if (i == g_n) g_n++;
        n++;
        fprintf(stderr, "mods: %s (%s) came in while playing%s\n", m.dir, m.hint, m.on ? ", on" : "");
    }
    closedir(d);
    if (n && redo) { textures(); colours(); combat(); gl_ge_reload_pack(); }
}

int mods_count(void) { return g_n; }
const char *mods_label(int i) { return g_mod[i].name; }
const char *mods_hint(int i) { return g_mod[i].hint; }
int mods_enabled(int i) { return g_mod[i].on; }
int mods_restart(int i) { return g_mod[i].replaced || (g_mod[i].files[0] && g_mod[i].on != g_mod[i].at_start); }
void mods_set(int i, int on) {
    mod *m = &g_mod[i];
    if (m->on == (on != 0)) return;
    m->on = on != 0;
    cheats_pack_enable(m->pack, m->on);
    if (m->boost[0] || m->pa_element) colours();
    if (m->extra_pa) combat();
    if (m->tex[0]) textures();
    if (m->tex[0] || m->boost[0]) gl_ge_reload_pack();
}

int mods_ini_owns(const char *l) { return !strncmp(l, "mod=", 4); }
int mods_ini_line(const char *l) {
    if (!mods_ini_owns(l)) return 0;
    if (g_nwant < MAX_MODS) g_want[g_nwant++] = strdup(l + 4);
    return 1;
}
void mods_ini_write(FILE *f) { for (int i = 0; i < g_n; i++) if (g_mod[i].on) fprintf(f, "mod=%s\n", g_mod[i].dir); }
