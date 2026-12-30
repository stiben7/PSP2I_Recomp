/* HD texture prefetch.
 *
 * Texture-pack images used to be decoded on the drawing thread the first time a draw needed them: a few
 * ms each, hundreds of them in the first frames of an area, which showed as a stutter right after every
 * loading screen. Here the images are decoded on worker threads ahead of time:
 *
 *  - Every disc read is noted by its place on the disc, in 1 MB steps ("buckets").
 *  - When the drawing thread has to load an image that nobody prepared, the image is remembered under the
 *    buckets read shortly before (learned.txt in the cache folder, kept between runs).
 *  - The next time one of those buckets is read (the loading screen of that area), its images are decoded
 *    by the workers and handed to the drawing thread, which uploads a few each frame before they are drawn.
 *  - Two minutes of play later the list is checked against what was drawn (texfetch_frame): an image that was used
 *    gains a point, one that was not loses one, and below 0 it leaves the list. Many places on the disc are
 *    read before every area, so without this each of them ends up asking for every image there is.
 *
 * What nobody prepared is asked for with texfetch_want: it goes to the front of the line, and the game's own
 * texture shows for the few frames that takes (gl_ge.c, pack_gl).
 */
#include "texfetch.h"
#include "texpack.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define WORKERS 3
#define QCAP 4096
#define READY_BYTES (160u << 20)   /* decoded pixels waiting for the drawing thread */
#define BUCKET_SHIFT 20
#define RECENT 4                   /* buckets an image is remembered under: the ones read last */
#define JUDGE_FRAMES 7200          /* how long after a batch started its images are checked for use: 2 minutes
                                      of play (frames, so that time in the background does not count) */
#define SCORE_NEW 1
#define SCORE_MAX 4
#define RECENT_NS 20000000000ull
#define RETRIGGER_NS 45000000000ull
#define LIST_MAX 600

static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }

typedef struct { int ent; uint8_t *px; int w, h; } ready_t;

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv_work = PTHREAD_COND_INITIALIZER, g_cv_done = PTHREAD_COND_INITIALIZER;
static int g_on, g_gen, g_paused;
static int g_q[QCAP], g_qh, g_qn;            /* entries waiting for a worker */
static ready_t g_ready[QCAP];
static int g_rh, g_rn;
static uint64_t g_ready_bytes;
static uint8_t *g_state;                     /* per pack entry: 0 none, 1 queued, 2 decoding, 3 ready, 4 handed over or failed */
static int g_nstate, g_busy;
static uint64_t n_prefetched, n_decoded_ns, n_stolen, n_triggers, n_judged, n_hit, n_pruned, n_wanted;
static uint64_t g_frame;                     /* the drawing thread's frame number, at most a second old */

/* ---- learned lists ---- */
typedef struct { int64_t bucket; int *ids; int8_t *sc; int n, cap; uint64_t last_read, last_trig, judge_at, trig_f; uint32_t reads; } blist;
#define BTAB 4096
static blist g_b[BTAB];
static char **g_name; static int g_nname, g_capname;
#define NTAB 65536
static int g_nhash[NTAB];                    /* name id + 1 */
static int *g_ent_of;                        /* name id -> pack entry, -1 unknown, -2 not looked up */
static int *g_id_of_ent;                     /* pack entry -> name id + 1 */
static char g_file[1200];
static int g_dirty;
static uint64_t g_saved_at;
static struct { int64_t bucket; uint64_t t; } g_recent[64];
static int g_nrecent;

static uint32_t shash(const char *s) { uint32_t h = 2166136261u; while (*s) { h ^= (uint8_t)*s++; h *= 16777619u; } return h; }
static int name_id(const char *s, int add) {
    uint32_t k = shash(s) & (NTAB - 1);
    for (int probe = 0; probe < NTAB; probe++, k = (k + 1) & (NTAB - 1)) {
        if (!g_nhash[k]) {
            if (!add) return -1;
            if (g_nname == g_capname) {
                const int nc = g_capname ? g_capname * 2 : 1024;
                char **nn = (char **)realloc(g_name, (size_t)nc * sizeof *nn);
                int *ne = (int *)realloc(g_ent_of, (size_t)nc * sizeof *ne);
                if (!nn || !ne) { if (nn) g_name = nn; if (ne) g_ent_of = ne; return -1; }
                g_name = nn; g_ent_of = ne; g_capname = nc;
            }
            if (g_nname >= NTAB / 2) return -1;
            g_name[g_nname] = strdup(s);
            if (!g_name[g_nname]) return -1;
            g_ent_of[g_nname] = -2;
            g_nhash[k] = g_nname + 1;
            return g_nname++;
        }
        if (!strcmp(g_name[g_nhash[k] - 1], s)) return g_nhash[k] - 1;
    }
    return -1;
}
static blist *bucket_get(int64_t b, int add) {
    uint32_t k = (uint32_t)((uint64_t)b * 2654435761u) & (BTAB - 1);
    for (int probe = 0; probe < BTAB; probe++, k = (k + 1) & (BTAB - 1)) {
        if (!g_b[k].bucket) {   /* buckets are stored + 1, so 0 is an empty slot */
            if (!add) return NULL;
            g_b[k].bucket = b;
            return &g_b[k];
        }
        if (g_b[k].bucket == b) return &g_b[k];
    }
    return NULL;
}
static void list_add(blist *l, int id, int score) {
    for (int i = 0; i < l->n; i++) if (l->ids[i] == id) return;
    if (l->n >= LIST_MAX) return;
    if (l->n == l->cap) {
        const int nc = l->cap ? l->cap * 2 : 16;
        int *ni = (int *)realloc(l->ids, (size_t)nc * sizeof *ni);
        if (!ni) return;
        l->ids = ni;
        int8_t *ns = (int8_t *)realloc(l->sc, (size_t)nc);
        if (!ns) return;
        l->sc = ns; l->cap = nc;
    }
    l->sc[l->n] = (int8_t)score;
    l->ids[l->n++] = id;
    g_dirty = 1;
}

static void learned_load(void) {
    FILE *f = fopen(g_file, "r");
    if (!f) return;
    char line[2600];
    blist *cur = NULL;
    int nb = 0, ni = 0;
    while (fgets(line, sizeof line, f)) {
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        if (!n) continue;
        if (line[0] == '@') { cur = bucket_get((int64_t)strtoll(line + 1, NULL, 16), 1); nb++; continue; }
        if (!cur) continue;
        /* "<score>\t<name>"; a line without a score is from before there were any: one miss and it goes */
        int score = 0;
        const char *nm = line;
        if (line[0] >= '0' && line[0] <= '9' && line[1] == '\t') { score = line[0] - '0'; nm = line + 2; }
        const int id = name_id(nm, 1);
        if (id >= 0) { list_add(cur, id, score); ni++; }
    }
    fclose(f);
    g_dirty = 0;
    fprintf(stderr, "texfetch: learned lists: %d disc places, %d images (%d names)\n", nb, ni, g_nname);
}
/* On a worker, with the lock held; the lock is let go while the file is written. The file is on the SD card, which
   can take tens of ms (half a second while the game reads from it), and the game's thread and the drawing thread
   both take this lock: the list goes to memory first. */
static int g_saving, g_save_now;
static void learned_save_locked(void) {
    if (g_saving) return;
    size_t need = 1;
    for (int k = 0; k < BTAB; k++) {
        if (!g_b[k].n) continue;
        need += 20;
        for (int i = 0; i < g_b[k].n; i++) need += strlen(g_name[g_b[k].ids[i]]) + 6;
    }
    char *buf = (char *)malloc(need);
    if (!buf) return;
    size_t o = 0;
    for (int k = 0; k < BTAB; k++) {
        if (!g_b[k].n) continue;
        o += (size_t)snprintf(buf + o, need - o, "@%llx\n", (unsigned long long)g_b[k].bucket);
        for (int i = 0; i < g_b[k].n; i++) {
            const char *nm = g_name[g_b[k].ids[i]];
            const size_t nl = strlen(nm);
            buf[o++] = (char)('0' + g_b[k].sc[i]); buf[o++] = '\t';
            memcpy(buf + o, nm, nl); o += nl;
            buf[o++] = '\n';
        }
    }
    g_dirty = 0; g_save_now = 0; g_saving = 1;
    g_saved_at = now_ns();
    pthread_mutex_unlock(&g_mu);
    char tmp[1300];
    snprintf(tmp, sizeof tmp, "%s.tmp", g_file);
    FILE *f = fopen(tmp, "w");
    int ok = 0;
    if (f) { ok = fwrite(buf, 1, o, f) == o; if (fclose(f) != 0) ok = 0; }
    if (ok) rename(tmp, g_file);
    free(buf);
    pthread_mutex_lock(&g_mu);
    g_saving = 0;
    if (!ok) g_dirty = 1;   /* tried again at the next save */
}

/* pack entry for a learned name; the pack can change between runs, so names are matched again each run */
static void map_entries_locked(void) {
    const int n = texpack_count();
    if (n == g_nstate) return;
    uint8_t *ns = (uint8_t *)calloc((size_t)(n > 0 ? n : 1), 1);
    int *ni = (int *)calloc((size_t)(n > 0 ? n : 1), sizeof *ni);
    if (!ns || !ni) { free(ns); free(ni); return; }
    free(g_state); free(g_id_of_ent);
    g_state = ns; g_id_of_ent = ni; g_nstate = n;
    for (int i = 0; i < g_nname; i++) g_ent_of[i] = -1;
    for (int e = 0; e < n; e++) {
        const int id = name_id(texpack_path(e), 0);
        if (id >= 0) { g_ent_of[id] = e; g_id_of_ent[e] = id + 1; }
    }
}

static void enqueue_locked(int ent) {
    if (ent < 0 || ent >= g_nstate || g_state[ent] || g_qn >= QCAP) return;
    g_state[ent] = 1;
    g_q[(g_qh + g_qn++) % QCAP] = ent;
}

static void *worker(void *arg) {
    (void)arg;
    pthread_mutex_lock(&g_mu);
    for (;;) {
        while (g_on && (!g_qn || g_ready_bytes > READY_BYTES || g_rn >= QCAP)) {
            if (g_dirty && !g_saving && !g_qn && (g_save_now || now_ns() - g_saved_at > 30000000000ull)) { learned_save_locked(); continue; }
            struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); ts.tv_sec += 5;
            pthread_cond_timedwait(&g_cv_work, &g_mu, &ts);
        }
        if (!g_on) break;
        const int ent = g_q[g_qh]; g_qh = (g_qh + 1) % QCAP; g_qn--;
        if (ent < 0 || ent >= g_nstate || g_state[ent] != 1) continue;   /* taken by the drawing thread meanwhile */
        g_state[ent] = 2;
        const int gen = g_gen;
        g_busy++;
        pthread_mutex_unlock(&g_mu);
        const uint64_t t0 = now_ns();
        int w = 0, h = 0;
        uint8_t *px = texpack_is_index(ent) ? NULL : texpack_load(ent, &w, &h);
        const uint64_t dt = now_ns() - t0;
        pthread_mutex_lock(&g_mu);
        g_busy--;
        if (gen != g_gen || ent >= g_nstate) { if (px) texpack_free(px); pthread_cond_broadcast(&g_cv_done); continue; }
        if (!px) g_state[ent] = 4;
        else {
            g_state[ent] = 3;
            g_ready[(g_rh + g_rn++) % QCAP] = (ready_t){ ent, px, w, h };
            g_ready_bytes += (uint64_t)w * (uint64_t)h * 4u;
            n_prefetched++; n_decoded_ns += dt;
        }
        pthread_cond_broadcast(&g_cv_done);
    }
    pthread_mutex_unlock(&g_mu);
    return NULL;
}

void texfetch_init(const char *cache_dir) {
    if (g_on || !cache_dir || !cache_dir[0]) return;
    const char *off = getenv("PSP2I_TEXFETCH");
    if (off && off[0] == '0') { fprintf(stderr, "texfetch: off (PSP2I_TEXFETCH=0)\n"); return; }
    snprintf(g_file, sizeof g_file, "%s/texfetch_learned.txt", cache_dir);
    pthread_mutex_lock(&g_mu);
    learned_load();
    g_saved_at = now_ns();
    g_on = 1;
    pthread_mutex_unlock(&g_mu);
    for (int i = 0; i < WORKERS; i++) {
        pthread_t t;
        if (pthread_create(&t, NULL, worker, NULL) == 0) pthread_detach(t);
    }
}

void texfetch_disc_read(int64_t at, size_t len) {
    if (!g_on || g_paused || at < 0 || !len) return;
    const int64_t b0 = at >> BUCKET_SHIFT, b1 = (at + (int64_t)len - 1) >> BUCKET_SHIFT;
    const uint64_t t = now_ns();
    pthread_mutex_lock(&g_mu);
    for (int64_t b = b0; b <= b1 && b < b0 + 8; b++) {
        blist *l = bucket_get(b + 1, 1);   /* +1: bucket 0 marks an empty slot */
        if (!l) continue;
        l->reads++;
        const int again = t - l->last_trig > RETRIGGER_NS || !l->last_trig;
        l->last_read = t;
        int k = -1;
        for (int i = 0; i < g_nrecent; i++) if (g_recent[i].bucket == b + 1) { k = i; break; }
        if (k < 0) {
            if (g_nrecent == 64) { memmove(g_recent, g_recent + 1, 63 * sizeof g_recent[0]); g_nrecent = 63; }
            g_recent[g_nrecent].bucket = b + 1; g_recent[g_nrecent].t = t; g_nrecent++;
        } else g_recent[k].t = t;
        if (again && l->n) {
            l->last_trig = t;
            map_entries_locked();
            if (!l->judge_at) { l->judge_at = g_frame + JUDGE_FRAMES; l->trig_f = g_frame; }
            int q = 0;
            for (int i = 0; i < l->n; i++) { const int e = g_ent_of[l->ids[i]]; if (e >= 0 && !g_state[e]) { enqueue_locked(e); q++; } }
            if (q) { n_triggers++; pthread_cond_broadcast(&g_cv_work); }
        }
    }
    pthread_mutex_unlock(&g_mu);
}

/* nobody prepared it: remember it under the disc places read just before */
static void learn_locked(int ent) {
    const uint64_t t = now_ns();
    int id = g_id_of_ent[ent] - 1;
    if (id < 0) {
        id = name_id(texpack_path(ent), 1);
        if (id >= 0) { g_ent_of[id] = ent; g_id_of_ent[ent] = id + 1; }
    }
    uint64_t below = ~0ull;
    for (int used = 0; id >= 0 && used < RECENT; used++) {   /* the places read last, newest first */
        int best = -1;
        for (int i = 0; i < g_nrecent; i++)
            if (g_recent[i].t < below && t - g_recent[i].t <= RECENT_NS && (best < 0 || g_recent[i].t > g_recent[best].t)) best = i;
        if (best < 0) break;
        below = g_recent[best].t;
        blist *l = bucket_get(g_recent[best].bucket, 0);
        if (l) list_add(l, id, SCORE_NEW);
    }
}

int texfetch_take(int ent, uint8_t **px, int *w, int *h) {
    if (!g_on) return 0;
    pthread_mutex_lock(&g_mu);
    map_entries_locked();
    if (ent < 0 || ent >= g_nstate) { pthread_mutex_unlock(&g_mu); return 0; }
    if (g_state[ent] == 1) { g_state[ent] = 0; n_stolen++; }           /* not started: the caller decodes it now */
    while (g_state[ent] == 2) pthread_cond_wait(&g_cv_done, &g_mu);     /* a worker is on it */
    int got = 0;
    if (g_state[ent] == 3) {
        for (int i = 0; i < g_rn; i++) {
            ready_t *r = &g_ready[(g_rh + i) % QCAP];
            if (r->ent != ent || !r->px) continue;
            *px = r->px; *w = r->w; *h = r->h;
            g_ready_bytes -= (uint64_t)r->w * (uint64_t)r->h * 4u;
            r->px = NULL;
            got = 1;
            break;
        }
        while (g_rn && !g_ready[g_rh].px) { g_rh = (g_rh + 1) % QCAP; g_rn--; }
        pthread_cond_broadcast(&g_cv_work);
    }
    if (!got) learn_locked(ent);
    g_state[ent] = 4;
    pthread_mutex_unlock(&g_mu);
    return got;
}

int texfetch_ready(int ent) {
    if (!g_on) return 0;
    pthread_mutex_lock(&g_mu);
    const int r = ent >= 0 && ent < g_nstate && g_state[ent] == 3;
    pthread_mutex_unlock(&g_mu);
    return r;
}

int texfetch_want(int ent) {
    if (!g_on) return 0;
    pthread_mutex_lock(&g_mu);
    map_entries_locked();
    int ok = 0;
    if (ent >= 0 && ent < g_nstate && g_state[ent] != 4) {
        ok = 1;
        if (g_state[ent] == 0) learn_locked(ent);
        if (g_state[ent] <= 1) {
            if (g_qn >= QCAP) ok = g_state[ent] == 1;   /* no room to put it first */
            else {   /* first in the line; an older place further back is passed over when its turn comes */
                g_state[ent] = 1;
                g_qh = (g_qh + QCAP - 1) % QCAP; g_q[g_qh] = ent; g_qn++;
                n_wanted++;
                pthread_cond_signal(&g_cv_work);
            }
        }
    }
    pthread_mutex_unlock(&g_mu);
    return ok;
}

int texfetch_next(int *ent, uint8_t **px, int *w, int *h) {
    if (!g_on || !g_rn) return 0;
    pthread_mutex_lock(&g_mu);
    int got = 0;
    while (g_rn && !got) {
        ready_t *r = &g_ready[g_rh];
        if (r->px) {
            *ent = r->ent; *px = r->px; *w = r->w; *h = r->h;
            g_ready_bytes -= (uint64_t)r->w * (uint64_t)r->h * 4u;
            if (r->ent < g_nstate) g_state[r->ent] = 4;
            r->px = NULL;
            got = 1;
        }
        g_rh = (g_rh + 1) % QCAP; g_rn--;
    }
    if (got) pthread_cond_broadcast(&g_cv_work);
    pthread_mutex_unlock(&g_mu);
    return got;
}

void texfetch_forget(int ent) {
    if (!g_on) return;
    pthread_mutex_lock(&g_mu);
    if (ent >= 0 && ent < g_nstate && g_state[ent] == 4) g_state[ent] = 0;
    pthread_mutex_unlock(&g_mu);
}

void texfetch_frame(uint64_t frame, const uint64_t *drawn, int n) {
    if (!g_on) return;
    pthread_mutex_lock(&g_mu);
    g_frame = frame;
    if (!g_paused && drawn && n == g_nstate) for (int k = 0; k < BTAB; k++) {
        blist *l = &g_b[k];
        if (!l->judge_at || frame < l->judge_at) continue;
        l->judge_at = 0;
        int o = 0;
        for (int i = 0; i < l->n; i++) {
            const int e = g_ent_of[l->ids[i]];
            int s = l->sc[i];
            if (e >= 0 && e < n) {   /* not in the pack with these settings: left as it is */
                n_judged++;
                if (drawn[e] && drawn[e] >= l->trig_f) { n_hit++; if (s < SCORE_MAX) s++; } else s--;
                if (s != l->sc[i]) g_dirty = 1;
                if (s < 0) { n_pruned++; continue; }
            }
            l->ids[o] = l->ids[i]; l->sc[o++] = (int8_t)s;
        }
        l->n = o;
        break;   /* one list a call */
    }
    pthread_mutex_unlock(&g_mu);
}

void texfetch_reset(void) {
    if (!g_on) return;
    pthread_mutex_lock(&g_mu);
    g_gen++;
    g_qn = 0; g_qh = 0;
    while (g_busy) pthread_cond_wait(&g_cv_done, &g_mu);
    for (int i = 0; i < g_rn; i++) { ready_t *r = &g_ready[(g_rh + i) % QCAP]; if (r->px) texpack_free(r->px); r->px = NULL; }
    g_rn = 0; g_rh = 0; g_ready_bytes = 0;
    /* g_nstate is -1 from the reset before this one until the entries are matched again; with a small or
       empty pack that can still be so here, and -1 as a size ran the memset off the end of memory */
    if (g_state && g_nstate > 0) memset(g_state, 0, (size_t)g_nstate);
    g_nstate = -1;   /* the pack is being read again: match names to entries again afterwards */
    g_paused = 1;
    for (int k = 0; k < BTAB; k++) { g_b[k].last_trig = 0; g_b[k].judge_at = 0; }
    pthread_mutex_unlock(&g_mu);
}

void texfetch_resume(void) {
    pthread_mutex_lock(&g_mu);
    g_paused = 0;
    pthread_mutex_unlock(&g_mu);
}

void texfetch_save(void) {
    if (!g_on) return;
    pthread_mutex_lock(&g_mu);
    if (g_dirty) { g_save_now = 1; pthread_cond_signal(&g_cv_work); }
    pthread_mutex_unlock(&g_mu);
}

void texfetch_report(FILE *out) {
    if (!g_on) return;
    fprintf(out, "  texture prefetch    %llu images prepared by workers (%.0f ms of decoding off the drawing thread), "
                 "%llu taken back unstarted, %llu disc reads started a batch, %llu asked for by a draw\n",
            (unsigned long long)n_prefetched, (double)n_decoded_ns / 1e6, (unsigned long long)n_stolen, (unsigned long long)n_triggers, (unsigned long long)n_wanted);
    fprintf(out, "  prefetch lists      %llu guesses checked, %llu were drawn, %llu taken off the lists\n",
            (unsigned long long)n_judged, (unsigned long long)n_hit, (unsigned long long)n_pruned);
}
