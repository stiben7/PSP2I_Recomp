/* HD movie replacement for Android.

   The game plays its movies through sceMpeg: each H.264 picture is decoded, converted to pixels
   by sceMpegAvcCsc into a buffer, and that buffer is drawn as a texture. Here a movie is
   recognised by a hash of its first access unit; if <movies dir>/movies.ini names an MP4 for it,
   that MP4 is decoded on a thread of its own (MediaCodec) and its frame N is drawn in place of the
   game's picture N. Sound and timing stay the game's. If the HD decoder falls behind, the frame
   before it shows; if it cannot start or stops, the original pictures show. Each movie has a
   player of its own, so the game never waits for a decoder that hangs: it is left behind. */
#include "movie_hd.h"

#define XXH_INLINE_ALL
#include "third_party/xxhash.h"

#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaFormat.h>
#include <pthread.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <errno.h>

#define SLOTS 4

static char g_dir[1024];
static struct { uint64_t id; char file[256]; } g_map[64];
static int g_nmap;

static pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;

/* One movie being played. The decoding thread and the game each hold it; whoever lets go last
   frees it. Everything but px contents, step and run is under g_mx. */
typedef struct {
    int refs, busy;                        /* busy: the slot the renderer is reading, or -1 */
    volatile int run, done, stuck;
    volatile int64_t want;                 /* the game's latest picture (0-based) */
    int64_t given;
    struct { uint8_t *px; int64_t idx; } slot[SLOTS];
    int fw, fh;
    const char *volatile step;             /* what the thread is doing, for the log */
    volatile int64_t k, beat;              /* pictures decoded; when the thread last moved (ms) */
    char path[1400];
} player;
static player *g_pl;                       /* the movie playing now, or NULL */
static player *g_reading;                  /* whose picture the renderer holds */

static int64_t g_want = -1;                /* the game's latest picture, also with no HD movie */
static uint32_t g_dest, g_span;            /* where the game's latest picture pixels are */
static struct { uint32_t dest, span; int64_t idx; } g_buf[2];   /* the game's two picture buffers */
static int g_pw, g_ph;
static int g_aus;

static int64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
static void at(player *p, const char *step) { p->step = step; p->beat = now_ms(); }
static void unref(player *p) {             /* with g_mx held */
    if (--p->refs) return;
    for (int s = 0; s < SLOTS; s++) free(p->slot[s].px);
    free(p);
}

void movie_hd_init(const char *dir) {
    snprintf(g_dir, sizeof g_dir, "%s", dir);
    char p[1200];
    snprintf(p, sizeof p, "%s/movies.ini", dir);
    FILE *f = fopen(p, "r");
    if (!f) { fprintf(stderr, "movie: no %s; movies play as they are\n", p); return; }
    char line[512];
    while (fgets(line, sizeof line, f) && g_nmap < 64) {
        char *l = line;
        while (isspace((unsigned char)*l)) l++;
        if (!*l || *l == '#' || *l == ';' || *l == '[') continue;
        char *eq = strchr(l, '=');
        if (!eq) continue;
        *eq = 0;
        char *v = eq + 1;
        while (isspace((unsigned char)*v)) v++;
        char *e = v + strlen(v);
        while (e > v && isspace((unsigned char)e[-1])) *--e = 0;
        g_map[g_nmap].id = strtoull(l, NULL, 16);
        snprintf(g_map[g_nmap].file, sizeof g_map[g_nmap].file, "%s", v);
        g_nmap++;
    }
    fclose(f);
    fprintf(stderr, "movie: %d HD movies listed in %s\n", g_nmap, p);
}

/* --- decoding thread --- */

static uint8_t clip8(int v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }

static void yuv_to_rgba(uint8_t *o, const uint8_t *src, int color, int stride, int slice, int cl, int ct, int w, int h, int bt709, int full) {
    const uint8_t *yp = src, *up, *vp;
    int cstride, cstep;
    if (color == 21) { up = src + (size_t)stride * slice; vp = up + 1; cstride = stride; cstep = 2; }
    else { up = src + (size_t)stride * slice; vp = up + (size_t)(stride / 2) * (slice / 2); cstride = stride / 2; cstep = 1; }
    /* 16.16 fixed point */
    const int ky = full ? 65536 : 76309;
    const int rv = bt709 ? (full ? 103206 : 117489) : (full ? 91881 : 104597);
    const int gu = bt709 ? (full ? 12276 : 13954) : (full ? 22554 : 25675);
    const int gv = bt709 ? (full ? 30679 : 34933) : (full ? 46802 : 53279);
    const int bu = bt709 ? (full ? 121609 : 138438) : (full ? 116130 : 132201);
    const int y0 = full ? 0 : 16;
    for (int y = 0; y < h; y++) {
        const uint8_t *yr = yp + (size_t)(y + ct) * stride + cl;
        const size_t crow = (size_t)((y + ct) >> 1) * cstride;
        uint8_t *op = o + (size_t)y * w * 4;
        for (int x = 0; x < w; x++) {
            const size_t c = crow + (size_t)((x + cl) >> 1) * cstep;
            const int Y = (yr[x] - y0) * ky, U = up[c] - 128, V = vp[c] - 128;
            op[0] = clip8((Y + rv * V + 32768) >> 16);
            op[1] = clip8((Y - gu * U - gv * V + 32768) >> 16);
            op[2] = clip8((Y + bu * U + 32768) >> 16);
            op[3] = 255;
            op += 4;
        }
    }
}

static void *decode_main(void *arg) {
    player *const p = (player *)arg;
    AMediaExtractor *ex = NULL;
    AMediaCodec *codec = NULL;
    at(p, "opening the file");
    int fd = open(p->path, O_RDONLY);
    struct stat sb;
    if (fd < 0 || fstat(fd, &sb) != 0) { fprintf(stderr, "movie: cannot open %s\n", p->path); goto done; }
    ex = AMediaExtractor_new();
    if (AMediaExtractor_setDataSourceFd(ex, fd, 0, sb.st_size) != AMEDIA_OK) { fprintf(stderr, "movie: cannot read %s\n", p->path); goto done; }
    int track = -1;
    AMediaFormat *fmt = NULL;
    const char *mime = NULL;
    for (size_t i = 0; i < AMediaExtractor_getTrackCount(ex) && track < 0; i++) {
        AMediaFormat *f = AMediaExtractor_getTrackFormat(ex, i);
        if (AMediaFormat_getString(f, AMEDIAFORMAT_KEY_MIME, &mime) && !strncmp(mime, "video/", 6)) { track = (int)i; fmt = f; }
        else AMediaFormat_delete(f);
    }
    if (track < 0) { fprintf(stderr, "movie: no video in %s\n", p->path); goto done; }
    AMediaExtractor_selectTrack(ex, (size_t)track);
    at(p, "starting the decoder");
    codec = AMediaCodec_createDecoderByType(mime);
    AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_COLOR_FORMAT, 19);
    if (!codec || AMediaCodec_configure(codec, fmt, NULL, NULL, 0) != AMEDIA_OK || AMediaCodec_start(codec) != AMEDIA_OK) {
        fprintf(stderr, "movie: the decoder would not start for %s\n", p->path);
        AMediaFormat_delete(fmt);
        if (codec) { AMediaCodec_delete(codec); codec = NULL; }
        goto done;
    }
    AMediaFormat_delete(fmt);
    fprintf(stderr, "movie: playing %s in place of the game's movie\n", p->path);

    int color = 19, stride = 0, slice = 0, cl = 0, ct = 0, w = 0, h = 0, bt709 = 0, full = 0, in_eos = 0;
    int64_t k = 0, shown = 0, skipped = 0;
    while (p->run) {
        if (k > p->want + SLOTS - 1) { at(p, "waiting for the game"); usleep(2000); continue; }   /* far enough ahead of the game */
        if (!in_eos) {
            at(p, "asking for an input buffer");
            const ssize_t ii = AMediaCodec_dequeueInputBuffer(codec, 0);
            if (ii >= 0) {
                size_t cap = 0;
                at(p, "reading the file");
                uint8_t *b = AMediaCodec_getInputBuffer(codec, (size_t)ii, &cap);
                const ssize_t n = b ? AMediaExtractor_readSampleData(ex, b, cap) : -1;
                at(p, "handing over a packet");
                if (n < 0) { AMediaCodec_queueInputBuffer(codec, (size_t)ii, 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM); in_eos = 1; }
                else { AMediaCodec_queueInputBuffer(codec, (size_t)ii, 0, (size_t)n, AMediaExtractor_getSampleTime(ex), 0); AMediaExtractor_advance(ex); }
            }
        }
        AMediaCodecBufferInfo info;
        at(p, "waiting for a picture");
        const ssize_t oi = AMediaCodec_dequeueOutputBuffer(codec, &info, 4000);
        if (oi == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            at(p, "reading the picture format");
            AMediaFormat *f = AMediaCodec_getOutputFormat(codec);
            int32_t v, W = 0, H = 0;
            if (AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_COLOR_FORMAT, &v)) color = v;
            AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_WIDTH, &W);
            AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_HEIGHT, &H);
            stride = AMediaFormat_getInt32(f, "stride", &v) && v > 0 ? v : W;
            slice = AMediaFormat_getInt32(f, "slice-height", &v) && v > 0 ? v : H;
            int r = W - 1, b = H - 1;
            cl = ct = 0;
            if (AMediaFormat_getInt32(f, "crop-left", &v)) cl = v;
            if (AMediaFormat_getInt32(f, "crop-top", &v)) ct = v;
            if (AMediaFormat_getInt32(f, "crop-right", &v)) r = v;
            if (AMediaFormat_getInt32(f, "crop-bottom", &v)) b = v;
            w = (r - cl + 1) & ~1; h = (b - ct + 1) & ~1;
            bt709 = AMediaFormat_getInt32(f, "color-standard", &v) && v == 1;
            full = AMediaFormat_getInt32(f, "color-range", &v) && v == 1;
            AMediaFormat_delete(f);
            fprintf(stderr, "movie: HD frames %dx%d, colour format %d, stride %d, slice %d%s%s\n", w, h, color, stride, slice,
                    bt709 ? ", BT.709" : ", BT.601", full ? ", full range" : "");
            pthread_mutex_lock(&g_mx);
            for (int s = 0; s < SLOTS; s++) {
                while (p->busy == s && p->run) pthread_cond_wait(&g_cv, &g_mx);
                free(p->slot[s].px);
                p->slot[s].px = (uint8_t *)malloc((size_t)w * h * 4);
                p->slot[s].idx = -1;
            }
            p->fw = w; p->fh = h;
            pthread_mutex_unlock(&g_mx);
            continue;
        }
        if (oi < 0) continue;
        const int eos = (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0;
        if (info.size > 0 && w > 0 && (color == 19 || color == 21)) {
            if (k >= p->want) {
                const int s = (int)(k % SLOTS);
                pthread_mutex_lock(&g_mx);
                while (p->busy == s && p->run) pthread_cond_wait(&g_cv, &g_mx);
                p->slot[s].idx = -1;
                pthread_mutex_unlock(&g_mx);
                size_t cap = 0;
                at(p, "getting a picture");
                const uint8_t *src = AMediaCodec_getOutputBuffer(codec, (size_t)oi, &cap);
                if (src && p->slot[s].px) {
                    at(p, "converting a picture");
                    yuv_to_rgba(p->slot[s].px, src + info.offset, color, stride, slice, cl, ct, w, h, bt709, full);
                    pthread_mutex_lock(&g_mx);
                    p->slot[s].idx = k;
                    pthread_mutex_unlock(&g_mx);
                    shown++;
                }
            } else skipped++;
            p->k = ++k;
        }
        at(p, "giving a picture back");
        AMediaCodec_releaseOutputBuffer(codec, (size_t)oi, false);
        if (eos) break;
    }
    fprintf(stderr, "movie: HD playback ended: %lld frames decoded, %lld converted, %lld skipped to keep up\n",
            (long long)k, (long long)shown, (long long)skipped);
done:
    at(p, "closing the decoder");
    if (codec) { AMediaCodec_stop(codec); AMediaCodec_delete(codec); }
    if (ex) AMediaExtractor_delete(ex);
    if (fd >= 0) close(fd);
    pthread_mutex_lock(&g_mx);
    if (p->stuck) fprintf(stderr, "movie: the HD player that was left behind has finished after all\n");
    p->done = 1;
    pthread_cond_broadcast(&g_cv);
    unref(p);
    pthread_mutex_unlock(&g_mx);
    return NULL;
}

#define CLOSE_WAIT_MS 400                  /* a healthy player ends in far less */

static void stop_player(void) {
    pthread_mutex_lock(&g_mx);
    player *p = g_pl;
    g_pl = NULL;
    if (p) {
        p->run = 0;
        pthread_cond_broadcast(&g_cv);
        /* let it end before the next movie needs a decoder, but never hang the game on it */
        struct timespec t;
        clock_gettime(CLOCK_REALTIME, &t);
        t.tv_nsec += CLOSE_WAIT_MS * 1000000L;
        if (t.tv_nsec >= 1000000000L) { t.tv_nsec -= 1000000000L; t.tv_sec++; }
        while (!p->done && !p->stuck && pthread_cond_timedwait(&g_cv, &g_mx, &t) != ETIMEDOUT) {}
        if (!p->done) {
            if (!p->stuck) fprintf(stderr, "movie: the HD player did not end (%s for %lld ms, %lld pictures decoded); going on without it\n",
                                   p->step, (long long)(now_ms() - p->beat), (long long)p->k);
            p->stuck = 1;
        }
        unref(p);
    }
    pthread_mutex_unlock(&g_mx);
}

/* --- hooks from the game's decoder --- */

static volatile int g_on;   /* the "HD movies" setting; off: the game's own movies */
void movie_hd_set(int on) { g_on = on; }

void movie_hd_open(void) {
    stop_player();
    pthread_mutex_lock(&g_mx);
    g_aus = 0;
    g_want = -1;
    g_span = 0;
    memset(g_buf, 0, sizeof g_buf);
    pthread_mutex_unlock(&g_mx);
}

void movie_hd_au(const uint8_t *au, int size) {
    if (g_aus++ != 0 || size <= 0) return;
    const uint64_t id = XXH64(au, (size_t)(size < 4096 ? size : 4096), 0);
    if (!g_on) { fprintf(stderr, "movie: id %016llx (HD movies off)\n", (unsigned long long)id); return; }
    for (int i = 0; i < g_nmap; i++) {
        if (g_map[i].id != id) continue;
        player *p = (player *)calloc(1, sizeof *p);
        if (!p) return;
        snprintf(p->path, sizeof p->path, "%s/%s", g_dir, g_map[i].file);
        p->run = 1; p->refs = 2; p->busy = -1; p->want = p->given = -1;
        for (int s = 0; s < SLOTS; s++) p->slot[s].idx = -1;
        at(p, "starting");
        pthread_t th;
        if (pthread_create(&th, NULL, decode_main, p) != 0) { free(p); return; }
        pthread_detach(th);
        pthread_mutex_lock(&g_mx);
        g_pl = p;
        pthread_mutex_unlock(&g_mx);
        fprintf(stderr, "movie: id %016llx -> %s\n", (unsigned long long)id, g_map[i].file);
        return;
    }
    fprintf(stderr, "movie: id %016llx (no HD version listed)\n", (unsigned long long)id);
}

void movie_hd_close(void) { stop_player(); }

void movie_hd_csc(uint32_t dest, uint32_t stride, int bpp, int w, int h) {
    pthread_mutex_lock(&g_mx);
    player *p = g_pl;
    if (p) {
        if (g_want < 3) fprintf(stderr, "movie: picture %lld -> 0x%08X stride %u, %d bytes/pixel, %dx%d\n", (long long)g_want + 1, dest, stride, bpp, w, h);
        g_dest = dest; g_span = stride * (uint32_t)h * (uint32_t)bpp;
        g_pw = w; g_ph = h;
        const int64_t idx = g_want + 1;
        int b = g_buf[0].dest == dest ? 0 : g_buf[1].dest == dest ? 1 : (g_buf[0].idx <= g_buf[1].idx ? 0 : 1);
        g_buf[b].dest = dest; g_buf[b].span = g_span; g_buf[b].idx = idx;
        g_want = p->want = idx;
        if (!p->stuck && !p->done && now_ms() - p->beat > 1500) {
            p->stuck = 1;                  /* the renderer goes back to the game's own pictures */
            fprintf(stderr, "movie: the HD player stopped while %s, %lld pictures decoded, the game at %lld; showing the game's own movie\n",
                    p->step, (long long)p->k, (long long)idx);
        }
    }
    pthread_mutex_unlock(&g_mx);
}

/* --- renderer side --- */

int movie_hd_frame(uint32_t addr, int *w, int *h, const uint8_t **px, int *fw, int *fh) {
    *px = NULL;
    int have = 0;
    pthread_mutex_lock(&g_mx);
    player *p = g_pl;
    if (!p || p->stuck || !g_span) { pthread_mutex_unlock(&g_mx); return 0; }
    int64_t want = -1;
    for (int b = 0; b < 2; b++)
        if (g_buf[b].span && addr >= g_buf[b].dest && addr < g_buf[b].dest + g_buf[b].span) want = g_buf[b].idx;
    if (want < 0) {
        static uint32_t seen[16];
        static int ns;
        int k = 0;
        while (k < ns && seen[k] != addr) k++;
        if (k == ns && ns < 16) { seen[ns++] = addr; fprintf(stderr, "movie: drawn texture 0x%08X is not the picture (0x%08X)\n", addr, g_dest); }
    } else {
        int best = -1;
        for (int s = 0; s < SLOTS; s++)
            if (p->slot[s].idx >= 0 && p->slot[s].idx <= want && (best < 0 || p->slot[s].idx > p->slot[best].idx)) best = s;
        if (best >= 0 && p->slot[best].idx != p->given) {
            p->busy = best;
            p->refs++;                     /* the picture stays while the renderer reads it */
            g_reading = p;
            p->given = p->slot[best].idx;
            *px = p->slot[best].px; *fw = p->fw; *fh = p->fh;
        }
        have = p->given >= 0;
        *w = g_pw; *h = g_ph;
    }
    pthread_mutex_unlock(&g_mx);
    return have;
}

void movie_hd_release(void) {
    pthread_mutex_lock(&g_mx);
    if (g_reading) {
        player *p = g_reading;
        g_reading = NULL;
        p->busy = -1;
        pthread_cond_broadcast(&g_cv);
        unref(p);
    }
    pthread_mutex_unlock(&g_mx);
}
