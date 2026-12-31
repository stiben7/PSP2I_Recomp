#include <time.h>


#include "gl_load.h"
#include "gl_ge.h"
#include "texpack.h"
#include "buttons.h"
#include "texfetch.h"
#include "hitch.h"
#include "eyepatch.h"
#include "compose.h"
#include "font_hd.h"

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <ctype.h>

#include <psprecomp/hle.h>
#include <psprecomp/mem.h>
#include <psprecomp/render.h>

static struct {
    int valid;
    int en_scissor, en_blend, en_depth, en_cull;
    GLint vp[4], sc[4];
    GLboolean cmask[4];
    int dmask;
    GLenum dfunc, bf[4], beq[2];
    GLfloat bcol[4];
    GLuint prog, rfbo, dfbo, vao, abuf, tbuf, pbuf;
    GLenum unit;
    GLuint tex2d[4], texbuf[4], samp[4];
    GLenum front, cullf;
} S;
static uint64_t n_gl_calls, n_gl_skipped;

void gl_ge_state_reset(void) { memset(&S, 0, sizeof S); }
void gl_ge_state_counts(uint64_t *made, uint64_t *skipped) { *made = n_gl_calls; *skipped = n_gl_skipped; }
static void sc_valid(void) {
    if (S.valid) return;
    memset(&S, 0xFF, sizeof S);
    S.valid = 1;
}
#define SC_SAME(cond) do { sc_valid(); if (cond) { n_gl_skipped++; return; } n_gl_calls++; } while (0)

static int *sc_cap(GLenum cap) {
    switch (cap) {
    case GL_SCISSOR_TEST: return &S.en_scissor;
    case GL_BLEND:        return &S.en_blend;
    case GL_DEPTH_TEST:   return &S.en_depth;
    case GL_CULL_FACE:    return &S.en_cull;
    default:              return NULL;
    }
}
static void sc_enable(GLenum cap) {
    sc_valid();
    int *c = sc_cap(cap);
    if (c && *c == 1) { n_gl_skipped++; return; }
    n_gl_calls++;
    if (c) *c = 1;
    p_glEnable(cap);
}
static void sc_disable(GLenum cap) {
    sc_valid();
    int *c = sc_cap(cap);
    if (c && *c == 0) { n_gl_skipped++; return; }
    n_gl_calls++;
    if (c) *c = 0;
    p_glDisable(cap);
}
static void sc_viewport(GLint x, GLint y, GLsizei w, GLsizei h) {
    SC_SAME(S.vp[0] == x && S.vp[1] == y && S.vp[2] == w && S.vp[3] == h);
    S.vp[0] = x; S.vp[1] = y; S.vp[2] = w; S.vp[3] = h;
    p_glViewport(x, y, w, h);
}
static void sc_scissor(GLint x, GLint y, GLsizei w, GLsizei h) {
    SC_SAME(S.sc[0] == x && S.sc[1] == y && S.sc[2] == w && S.sc[3] == h);
    S.sc[0] = x; S.sc[1] = y; S.sc[2] = w; S.sc[3] = h;
    p_glScissor(x, y, w, h);
}
static void sc_color_mask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) {
    SC_SAME(S.cmask[0] == r && S.cmask[1] == g && S.cmask[2] == b && S.cmask[3] == a);
    S.cmask[0] = r; S.cmask[1] = g; S.cmask[2] = b; S.cmask[3] = a;
    p_glColorMask(r, g, b, a);
}
static void sc_depth_mask(GLboolean m) { SC_SAME(S.dmask == (int)m); S.dmask = m; p_glDepthMask(m); }
static void sc_depth_func(GLenum f) { SC_SAME(S.dfunc == f); S.dfunc = f; p_glDepthFunc(f); }
static void sc_blend_func(GLenum a, GLenum b, GLenum c, GLenum d) {
    SC_SAME(S.bf[0] == a && S.bf[1] == b && S.bf[2] == c && S.bf[3] == d);
    S.bf[0] = a; S.bf[1] = b; S.bf[2] = c; S.bf[3] = d;
    p_glBlendFuncSeparate(a, b, c, d);
}
static void sc_blend_eq(GLenum a, GLenum b) {
    SC_SAME(S.beq[0] == a && S.beq[1] == b);
    S.beq[0] = a; S.beq[1] = b;
    p_glBlendEquationSeparate(a, b);
}
static void sc_blend_color(GLfloat r, GLfloat g, GLfloat b, GLfloat a) {
    SC_SAME(!memcmp(S.bcol, (GLfloat[4]){ r, g, b, a }, sizeof S.bcol));
    S.bcol[0] = r; S.bcol[1] = g; S.bcol[2] = b; S.bcol[3] = a;
    p_glBlendColor(r, g, b, a);
}
static void sc_front_face(GLenum m) { SC_SAME(S.front == m); S.front = m; p_glFrontFace(m); }
static void sc_cull_face(GLenum m) { SC_SAME(S.cullf == m); S.cullf = m; p_glCullFace(m); }

#define SC_PROGS 16
#define SC_LOCS  64
static GLuint g_sc_prog_id[SC_PROGS];
static uint32_t g_sc_uni[SC_PROGS][SC_LOCS][5];
static int sc_prog_slot(GLuint prog) {
    for (int i = 0; i < SC_PROGS; i++) if (g_sc_prog_id[i] == prog) return i;
    for (int i = 0; i < SC_PROGS; i++)
        if (!g_sc_prog_id[i]) { g_sc_prog_id[i] = prog; memset(g_sc_uni[i], 0, sizeof g_sc_uni[i]); return i; }
    return -1;
}
static int g_sc_slot = -1;
static void sc_use_program(GLuint p) {
    SC_SAME(S.prog == p);
    S.prog = p;
    g_sc_slot = p ? sc_prog_slot(p) : -1;
    p_glUseProgram(p);
}
static int sc_uni_same(GLint loc, const uint32_t w[4]) {
    sc_valid();
    if (g_sc_slot < 0 || S.prog == (GLuint)-1 || loc < 0 || loc >= SC_LOCS) return 0;
    uint32_t *c = g_sc_uni[g_sc_slot][loc];
    if (c[4] && !memcmp(c, w, 16)) return 1;
    memcpy(c, w, 16); c[4] = 1;
    return 0;
}
static void sc_uniform4f(GLint loc, GLfloat a, GLfloat b, GLfloat c, GLfloat d) {
    const GLfloat v[4] = { a, b, c, d };
    uint32_t w[4];
    memcpy(w, v, 16);
    if (sc_uni_same(loc, w)) { n_gl_skipped++; return; }
    n_gl_calls++;
    p_glUniform4f(loc, a, b, c, d);
}
static void sc_uniform4ui(GLint loc, GLuint a, GLuint b, GLuint c, GLuint d) {
    const uint32_t w[4] = { a, b, c, d };
    if (sc_uni_same(loc, w)) { n_gl_skipped++; return; }
    n_gl_calls++;
    p_glUniform4ui(loc, a, b, c, d);
}

static uint64_t n_passes;
static void sc_bind_framebuffer(GLenum target, GLuint f) {
    sc_valid();
    const int r = target != GL_DRAW_FRAMEBUFFER, d = target != GL_READ_FRAMEBUFFER;
    if ((!r || S.rfbo == f) && (!d || S.dfbo == f)) { n_gl_skipped++; return; }
    n_gl_calls++;
    if (r) S.rfbo = f;
    if (d) { S.dfbo = f; n_passes++; }
    p_glBindFramebuffer(target, f);
}
static void sc_bind_vertex_array(GLuint v) { SC_SAME(S.vao == v); S.vao = v; p_glBindVertexArray(v); }
static void sc_bind_buffer(GLenum target, GLuint b) {
    sc_valid();
    GLuint *c = target == GL_ARRAY_BUFFER ? &S.abuf : target == GL_TEXTURE_BUFFER ? &S.tbuf
              : target == GL_PIXEL_PACK_BUFFER ? &S.pbuf : NULL;
    if (c && *c == b) { n_gl_skipped++; return; }
    n_gl_calls++;
    if (c) *c = b;
    p_glBindBuffer(target, b);
}
static void sc_active_texture(GLenum u) { SC_SAME(S.unit == u); S.unit = u; p_glActiveTexture(u); }
static void sc_bind_texture(GLenum target, GLuint t) {
    sc_valid();
    const GLuint u = S.unit == (GLenum)-1 ? 99u : S.unit - GL_TEXTURE0;
    GLuint *c = u < 4 ? (target == GL_TEXTURE_2D ? &S.tex2d[u] : target == GL_TEXTURE_BUFFER ? &S.texbuf[u] : NULL) : NULL;
    if (c && *c == t) { n_gl_skipped++; return; }
    n_gl_calls++;
    if (c) *c = t;
    p_glBindTexture(target, t);
}
static void sc_bind_sampler(GLuint unit, GLuint s) {
    sc_valid();
    if (unit < 4 && S.samp[unit] == s) { n_gl_skipped++; return; }
    n_gl_calls++;
    if (unit < 4) S.samp[unit] = s;
    p_glBindSampler(unit, s);
}

static void sc_forget(GLuint *slot, GLuint name) { if (*slot == name) *slot = (GLuint)-1; }
static void ob_textures_gone(GLsizei n, const GLuint *t);   /* gl_shadow.inc */
static void sc_delete_textures(GLsizei n, const GLuint *t) {
    for (GLsizei i = 0; i < n; i++) for (int u = 0; u < 4; u++) { sc_forget(&S.tex2d[u], t[i]); sc_forget(&S.texbuf[u], t[i]); }
    ob_textures_gone(n, t);
    p_glDeleteTextures(n, t);
}
static void sc_delete_framebuffers(GLsizei n, const GLuint *f) {
    for (GLsizei i = 0; i < n; i++) { sc_forget(&S.rfbo, f[i]); sc_forget(&S.dfbo, f[i]); }
    p_glDeleteFramebuffers(n, f);
}
static void sc_delete_buffers(GLsizei n, const GLuint *b) {
    for (GLsizei i = 0; i < n; i++) { sc_forget(&S.abuf, b[i]); sc_forget(&S.tbuf, b[i]); sc_forget(&S.pbuf, b[i]); }
    p_glDeleteBuffers(n, b);
}

#undef glEnable
#undef glDisable
#undef glViewport
#undef glScissor
#undef glColorMask
#undef glDepthMask
#undef glDepthFunc
#undef glBlendFuncSeparate
#undef glBlendEquationSeparate
#undef glBlendColor
#undef glFrontFace
#undef glCullFace
#undef glUseProgram
#undef glUniform4f
#undef glUniform4ui
#undef glBindFramebuffer
#undef glBindVertexArray
#undef glBindBuffer
#undef glActiveTexture
#undef glBindTexture
#undef glBindSampler
#undef glDeleteTextures
#undef glDeleteFramebuffers
#undef glDeleteBuffers
#define glEnable                sc_enable
#define glDisable               sc_disable
#define glViewport              sc_viewport
#define glScissor               sc_scissor
#define glColorMask             sc_color_mask
#define glDepthMask             sc_depth_mask
#define glDepthFunc             sc_depth_func
#define glBlendFuncSeparate     sc_blend_func
#define glBlendEquationSeparate sc_blend_eq
#define glBlendColor            sc_blend_color
#define glFrontFace             sc_front_face
#define glCullFace              sc_cull_face
#define glUseProgram            sc_use_program
#define glUniform4f             sc_uniform4f
#define glUniform4ui            sc_uniform4ui
#define glBindFramebuffer       sc_bind_framebuffer
#define glBindVertexArray       sc_bind_vertex_array
#define glBindBuffer            sc_bind_buffer
#define glActiveTexture         sc_active_texture
#define glBindTexture           sc_bind_texture
#define glBindSampler           sc_bind_sampler
#define glDeleteTextures        sc_delete_textures
#define glDeleteFramebuffers    sc_delete_framebuffers
#define glDeleteBuffers         sc_delete_buffers

#define VRAM_SIZE 0x200000u
#define MAX_RT    32
#define MAX_DEPTH 8
#define MAX_TEX   512
#define VB_VERTS  (400u * 1024u)

static int    g_ok;
static GLuint g_prog, g_xprog, g_vao, g_xvao, g_vb;
static GLint  u_xdst, u_xsrc, u_xrng, u_xtex, u_xsc;
static GLuint g_samp[16];
static int g_samp_mip;   /* only while binding an HD replacement (it has mipmaps) */
static int g_tex_rep;    /* the last texture_view() result is an HD replacement */
static uint32_t g_tex_recol;   /* 0x1RRGGBB: the last texture_view() texture is drawn as added light in that colour */
/* the same two, by GL texture name: draws are queued and set up later, after other textures were looked up */
#define FX_TEX_N 65536
static uint32_t g_fx_recol[FX_TEX_N], g_fx_map[FX_TEX_N][4]; static uint16_t g_fx_boost[FX_TEX_N];
static uint8_t g_fx_solid[FX_TEX_N];   /* every pixel of the texture has alpha 255 */
static int px_solid(const void *px, size_t n) {
    const uint32_t *p = (const uint32_t *)px;
    uint32_t a = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) a &= p[i];
    return a >> 24 == 0xFF;
}
static void fx_solid(GLuint t, int solid) { if (t && t < FX_TEX_N) g_fx_solid[t] = (uint8_t)(solid != 0); }
static void fx_forget(GLuint t) { if (t && t < FX_TEX_N) { g_fx_solid[t] = 0; g_fx_recol[t] = 0; g_fx_boost[t] = 0; memset(g_fx_map[t], 0, sizeof g_fx_map[t]); } }
static uint32_t g_tex_dh;     /* the last texture_view() texture's data hash, 0 if none */
static float g_tex_boost;   /* the last texture_view() texture's effect colour boost (hdui/boost.txt), 0 if none */
static uint32_t g_vb_pos;

#define IP_K 3

typedef struct {
    int used;
    uint32_t off, stride, w, h;
    int fmt;
    GLuint tex, fbo, depth_rb;
    int dirty;
    uint32_t dy0, dy1;
    uint64_t drow[8];
    uint32_t rows;
    uint64_t synced_hash;
    uint64_t check_frame;
    uint64_t last_use;
    uint64_t wstamp;
    uint32_t sw, sh;
    GLuint tex2[IP_K], fbo2[IP_K], depth_rb2[IP_K];
} rt_entry;

typedef struct {
    int used, cleared, cleared2[IP_K];
    uint32_t off, w, h;
    GLuint rb, rb2[IP_K];
    uint64_t last_use;
} depth_entry;

static int g_ip;
static float g_ipf[IP_K];
static int g_pass;
static int g_tw;
static GLuint g_view2[IP_K];
static int g_show2;
static void twin_flush(void);

typedef struct {
    int used;
    uint64_t key, hash, check_frame, last_use;
    uint32_t w, h;
    GLuint tex;
    GLuint rep;   /* HD replacement from the texture pack (not owned), or hd, or 0 */
    GLuint hd;    /* owned: the HD text version of this texture */
    uint32_t hdw, hdh, hdser;
    uint32_t fgen; int texty;   /* HD text: glyph generation it was composed with; it holds text */
    int charsel;                /* the character select screen's backdrop */
    uint32_t dhash;             /* the pack's data hash, when it was looked up */
    int hair;                   /* one of the game's hair textures (hair_tex.h) */
    int line;                   /* one of the game's armor line textures (line_tex.h) */
    int pent;                   /* rep is this pack image (entry + 1) */
    int wait;                   /* a worker is preparing this pack image (entry + 1); the game's own shows meanwhile */
} tex_entry;
#include "hair_tex.h"
#include "tint_mod.h"
static int g_tex_hair;   /* the texture just fetched for a draw is hair */
#include "line_tex.h"
static int g_tex_line;   /* the texture just fetched for a draw is an armor line pattern */
static int line_is(uint32_t h) {
    int lo = 0, hi = (int)(sizeof LINE_TEX / sizeof LINE_TEX[0]) - 1;
    while (lo <= hi) { const int m = (lo + hi) / 2; if (LINE_TEX[m] == h) return 1; if (LINE_TEX[m] < h) lo = m + 1; else hi = m - 1; }
    return 0;
}
static int hair_is(uint32_t h) {
    int lo = 0, hi = (int)(sizeof HAIR_TEX / sizeof HAIR_TEX[0]) - 1;
    while (lo <= hi) { const int m = (lo + hi) / 2; if (HAIR_TEX[m] == h) return 1; if (HAIR_TEX[m] < h) lo = m + 1; else hi = m - 1; }
    return 0;
}
extern uint32_t texpack_last_data;
/* the grey backdrop of the character select screen ("Continue", "Toggle character display"): only that
   screen draws it, so the right stick may turn the character there and nowhere else outside the salon */
#define CHARSEL_BACKDROP 0x075B06A5u
/* The mission terminal's star sheet stands in the middle of the planets: half of Moatoob's ring lies behind it and was
   cut off along a straight line. The sheet is drawn first and nothing belongs behind it, so it leaves no depth. */
#define TERMINAL_STARS 0x081B0BEEu
static int g_tex_stars;                 /* the last texture bound is that sheet */
static uint64_t g_charsel_frame;

static rt_entry    g_rt[MAX_RT];
static depth_entry g_depth[MAX_DEPTH];
static tex_entry   g_tex[MAX_TEX];
static GLuint g_scratch, g_scratch_fbo;
static uint32_t g_scratch_w, g_scratch_h;
static uint64_t g_use;

static uint64_t n_draws, n_tris, n_uploads, n_readbacks, n_tex_decodes, n_rt_tex, n_approx;

static float g_rs = 1.0f;
static GLuint g_res_tex, g_res_fbo;
static uint32_t g_res_w, g_res_h;

static int rs_px(uint32_t v) { return (int)((float)v * g_rs + 0.5f); }
static int res_ready(uint32_t w, uint32_t h);
/* How tall a target is made. The game draws 272 lines; a phone's chip that works in tiles (Mali above all) carries a
   whole target to memory and back at every change of target, so lines nobody uses cost as much as the picture.
   16 spare ones keep filtered reads at the last line off the first. set_now debug_tall=1: 512 for all, as before. */
static volatile int g_rt_tall;
static uint32_t rt_height(uint32_t rows) { return rows > 272 || g_rt_tall ? 512 : 288; }
static volatile int g_keep_depth;     /* set_now debug_keepdepth=1: the old depth is read back in before the game clears it, as before */
static uint64_t n_depth_dropped;
void gl_ge_debug_tall(int on) { g_rt_tall = on; fprintf(stderr, "gl: targets %s\n", on ? "512 lines tall" : "as tall as the game uses them"); }
void gl_ge_debug_keepdepth(int on) { g_keep_depth = on; fprintf(stderr, "gl: depth %s before a clear\n", on ? "read back" : "dropped"); }
static uint32_t rt_rowbytes(const rt_entry *t);
static void rs_down(const rt_entry *t, uint32_t y0, uint32_t y1);

void gl_ge_set_render_rows(int rows) {
    g_rs = rows > 272 ? (float)rows / 272.0f : 1.0f;
}
static volatile int g_rows_want;      /* measuring (set_now debug_rows=N): another resolution without a restart */
void gl_ge_debug_rows(int rows) { g_rows_want = rows; }

static uint8_t *vram(void) { return psp_mem.vram; }
static uint64_t frame_no(void) { return psp_display_flips(); }
static uint32_t vram_off(uint32_t addr) { return addr & 0x1FFFFFu; }

static uint64_t hash_bytes(const uint8_t *p, size_t n) {
    uint64_t h = 0xCBF29CE484222325ull;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t v;
        memcpy(&v, p + i, 8);
        h = (h ^ v) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 29;
    }
    for (; i < n; i++) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

static uint32_t expand16(int fmt, uint16_t p) {
    uint32_t r, g, b, a;
    switch (fmt) {
    case 0: r = p & 0x1F; g = (p >> 5) & 0x3F; b = (p >> 11) & 0x1F;
            return 0xFF000000u | (((b << 3) | (b >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((r << 3) | (r >> 2));
    case 1: r = p & 0x1F; g = (p >> 5) & 0x1F; b = (p >> 10) & 0x1F;
            return ((p & 0x8000) ? 0xFF000000u : 0) | (((b << 3) | (b >> 2)) << 16) | (((g << 3) | (g >> 2)) << 8) | ((r << 3) | (r >> 2));
    default: r = p & 0xF; g = (p >> 4) & 0xF; b = (p >> 8) & 0xF; a = (p >> 12) & 0xF;
            return ((a * 17) << 24) | ((b * 17) << 16) | ((g * 17) << 8) | (r * 17);
    }
}

static uint16_t pack16(int fmt, uint32_t c) {
    uint32_t r = c & 0xFF, g = (c >> 8) & 0xFF, b = (c >> 16) & 0xFF, a = c >> 24;
    switch (fmt) {
    case 0:  return (uint16_t)((r >> 3) | ((g >> 2) << 5) | ((b >> 3) << 11));
    case 1:  return (uint16_t)((r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10) | ((a >> 7) << 15));
    default: return (uint16_t)((r >> 4) | ((g >> 4) << 4) | ((b >> 4) << 8) | ((a >> 4) << 12));
    }
}

static int bpp_of(int fmt) { return fmt == 3 ? 4 : 2; }
static int overlaps(uint32_t a0, uint32_t a1, uint32_t b0, uint32_t b1) { return a0 < b1 && b0 < a1; }
static uint32_t rt_end(const rt_entry *t) { return t->off + t->rows * t->stride * (uint32_t)bpp_of(t->fmt); }

#define PG_SHIFT 12
#define NPG (VRAM_SIZE >> PG_SHIFT)
static uint8_t g_pg_dirty[NPG], g_pg_armed[NPG];

static void pages_set(uint8_t *map, uint32_t a0, uint32_t a1) {
    if (a1 > VRAM_SIZE) a1 = VRAM_SIZE;
    if (a0 >= a1) return;
    for (uint32_t p = a0 >> PG_SHIFT; p <= (a1 - 1) >> PG_SHIFT; p++) map[p] = 1;
}

static uint32_t row_addr(const rt_entry *t, uint32_t y) { return t->off + y * t->stride * (uint32_t)bpp_of(t->fmt); }
static int row_dirty(const rt_entry *t, uint32_t y) { return y < 512 && ((t->drow[y >> 6] >> (y & 63)) & 1); }

static void rows_bounds(rt_entry *t) {
    uint32_t lo = 512, hi = 0;
    for (uint32_t y = 0; y < 512; y++) if (row_dirty(t, y)) { if (y < lo) lo = y; hi = y + 1; }
    if (lo >= hi) { t->dirty = 0; t->dy0 = t->dy1 = 0; memset(t->drow, 0, sizeof t->drow); }
    else { t->dirty = 1; t->dy0 = lo; t->dy1 = hi; }
}

static void rows_mark(rt_entry *t, uint32_t y0, uint32_t y1) {
    if (y1 > 512) y1 = 512;
    if (y0 >= y1) return;
    int all = t->dirty && y0 >= t->dy0 && y1 <= t->dy1;
    for (uint32_t w = y0 >> 6; all && w <= (y1 - 1) >> 6; w++) {
        uint64_t m = ~0ull;
        if (w == y0 >> 6) m &= ~0ull << (y0 & 63);
        if (w == (y1 - 1) >> 6) m &= ~0ull >> (63 - ((y1 - 1) & 63));
        all = (t->drow[w] & m) == m;
    }
    if (all) return;
    for (uint32_t y = y0; y < y1; y++) t->drow[y >> 6] |= 1ull << (y & 63);
    if (!t->dirty) { t->dy0 = y0; t->dy1 = y1; }
    else { if (y0 < t->dy0) t->dy0 = y0; if (y1 > t->dy1) t->dy1 = y1; }
    t->dirty = 1;
    pages_set(g_pg_dirty, row_addr(t, y0), row_addr(t, y1));
}

static void rows_clear(rt_entry *t, uint32_t y0, uint32_t y1) {
    if (y1 > 512) y1 = 512;
    for (uint32_t y = y0; y < y1; y++) t->drow[y >> 6] &= ~(1ull << (y & 63));
    rows_bounds(t);
}

static const char *VS_SRC =
GLSL_HEADER
"uniform vec4 vp;\n"
"in vec4 a_p; in vec2 a_uv; in vec4 a_c; in float a_f;\n"
"out vec2 v_uv; out vec4 v_c; out float v_f; out vec3 v_n; out vec3 v_p;\n"
"void main() {\n"
"  v_n = vec3(0.0); v_p = vec3(0.0);\n"
"  float w = 1.0 / a_p.w;\n"
"  float nx = a_p.x / vp.x * 2.0 - 1.0;\n"
"  float ny = a_p.y / vp.y * 2.0 - 1.0;\n"
"  float nz = clamp(a_p.z / 65535.0, 0.0, 1.0);\n"
"  gl_Position = vec4(nx * w, ny * w, (nz * 2.0 - 1.0) * w, w);\n"
"  v_uv = a_uv * vp.zw; v_c = a_c / 255.0; v_f = a_f;\n"
"}\n";

static const char *FS_SRC =
GLSL_HEADER
"uniform vec4 env; uniform uvec4 tf; uniform uvec4 at; uniform uvec4 misc; uniform vec4 fogc; uniform uvec4 fxm;\n"
"vec3 rgb8(uint v) { return vec3(float((v >> 16) & 255u), float((v >> 8) & 255u), float(v & 255u)) / 255.0; }\n"
"vec3 swap_tint(vec3 c, uint from, uint to) {\n"
"  if (from == 0u) return c;\n"
"  vec3 f = rgb8(from); float mc = max(max(c.r, c.g), c.b), mf = max(max(f.r, f.g), f.b);\n"
"  if (mc < 0.02 || mf < 0.02 || distance(c / mc, f / mf) > 0.15) return c;\n"
"  return min(rgb8(to) * (mc / mf), vec3(1.0));\n"
"}\n"
"uniform sampler2D T;\n"
"uniform vec4 CL; uniform vec4 RF;\n"
"in vec2 v_uv; in vec4 v_c; in float v_f; in vec3 v_n; in vec3 v_p; out vec4 o_c;\n"
/* Hair tips (tint_mod.h): toward the tips' colour down the hair. Each point keeps how light it is next to the hair's
   main tone; what is of another hue, a clip or a horn in the same picture, keeps its own colour. */
"#ifdef TIPS\n"
"uniform vec4 HG; uniform vec4 HC; uniform vec4 HR; in float v_h;\n"
"vec3 tips(vec3 t) {\n"
"  float s = smoothstep(HG.x, HG.y, v_h); if (s <= 0.0) return t;\n"
"  const vec3 Y = vec3(0.299, 0.587, 0.114); float L = dot(t, Y), R = max(dot(HR.rgb, Y), 0.02);\n"
"  vec3 d = t / max(max(t.r, t.g), max(t.b, 0.02)) - HR.rgb / max(max(HR.r, HR.g), max(HR.b, 0.02));\n"
"  vec3 g = L <= R ? HC.rgb * (L / R) : mix(HC.rgb, vec3(1.0), (L - R) / max(1.0 - R, 0.05) * 0.6);\n"
"  return mix(t, clamp(g, 0.0, 1.0), s * (1.0 - smoothstep(0.45, 0.75, length(d))));\n"
"}\n"
"#endif\n"
"void main() {\n"
"  vec4 c = v_c;\n"
"  if (misc.x != 0u) { o_c = c; return; }\n"
"  if (fxm.x != 0u) { c.rgb = swap_tint(c.rgb, fxm.x, fxm.y); c.rgb = swap_tint(c.rgb, fxm.z, fxm.w); }\n"
"  if (misc.z != 0u) c.rgb *= min(float(misc.z) / 100.0, 1.0 / max(max(c.r, c.g), max(c.b, 0.001)));\n"
"  if (misc.w != 0u) c.rgb = vec3(float((misc.w >> 16) & 255u), float((misc.w >> 8) & 255u), float(misc.w & 255u)) / 255.0 * max(max(c.r, c.g), c.b);\n"
"  if (tf.x != 0u) {\n"
"    vec4 t = texture(T, v_uv);\n"
"#ifdef TIPS\n"
"    t.rgb = tips(t.rgb);\n"
"#endif\n"
"    vec3 rgb; float a = c.a;\n"
"    uint f = tf.y;\n"
"    if (f == 0u) { rgb = c.rgb * t.rgb; if (tf.z != 0u) a = c.a * t.a; }\n"
"    else if (f == 1u) { rgb = tf.z != 0u ? mix(c.rgb, t.rgb, t.a) : t.rgb; }\n"
"    else if (f == 2u) { rgb = mix(c.rgb, env.rgb, t.rgb); if (tf.z != 0u) a = c.a * t.a; }\n"
"    else if (f == 3u) { rgb = t.rgb; if (tf.z != 0u) a = t.a; }\n"
"    else { rgb = c.rgb + t.rgb; if (tf.z != 0u) a = c.a * t.a; }\n"
"    if (tf.w != 0u) rgb *= 2.0;\n"
"    c = vec4(clamp(rgb, 0.0, 1.0), a);\n"
"  }\n"
/* optional light on characters, per pixel: a soft key light, an edge light and a faint shine */
"  if (CL.w > 0.0 && dot(v_n, v_n) > 0.01) {\n"
"    vec3 n = normalize(v_n), e = normalize(-v_p);\n"
"    float ne = dot(n, e); if (ne < -0.3) { n = -n; ne = -ne; } ne = max(ne, 0.0);\n"
"    float nl = dot(n, CL.xyz);\n"
/* CL.w: up to 1 the amount; 2 the PSU style (a clear lit and shaded side); 3 the same on hair, which also gets a
   band of light across its strands (they run down the head; RF.xyz is up) */
"    bool psu = CL.w > 1.5;\n"
"    float tk = smoothstep(-0.30, 0.70, nl);\n"
"    float key = psu ? mix(0.60, 1.14, tk) : mix(0.80, 1.12, smoothstep(-0.55, 0.85, nl));\n"
"    float rim = pow(1.0 - ne, 3.5) * smoothstep(-0.35, 0.6, nl) * (psu ? 0.30 : 0.42);\n"
"    float shine = pow(max(dot(n, normalize(CL.xyz + e)), 0.0), 36.0) * (psu ? 0.10 : 0.12);\n"
"    vec3 b = c.rgb * key + rim * (c.rgb * 0.75 + 0.10) + shine * (c.rgb + 0.15);\n"
"    if (psu) b = c.rgb * key * vec3(1.0 + 0.035 * tk - 0.03 * (1.0 - tk), 1.0, 1.0 - 0.035 * tk + 0.05 * (1.0 - tk)) + rim * (c.rgb * 0.75 + 0.10) + shine * (c.rgb + 0.15);\n"
"    if (CL.w > 2.5) {\n"
"      vec3 tg = RF.xyz - n * dot(n, RF.xyz);\n"
"      if (dot(tg, tg) > 1e-6) {\n"
"        float lm = dot(c.rgb, vec3(0.3, 0.59, 0.11));\n"
"        float th = dot(normalize(normalize(tg) + n * (0.03 + (lm - 0.25) * 0.6)), normalize(CL.xyz + e));\n"
"        float band = pow(sqrt(max(1.0 - th * th, 0.0)), 110.0) * smoothstep(0.0, 0.5, nl) * smoothstep(0.0, 0.25, ne) * (CL.w - 3.0) * 0.84;\n"
"        b += band * min(0.2 + 1.6 * lm, 1.0) * (vec3(0.47, 0.48, 0.54) + 0.5 * c.rgb);\n"
"      }\n"
"    }\n"
/* optional reflections: hard, grey surfaces (metal, armour, shells) mirror a bright sky and a dark ground */
"    if (RF.w > 0.0) {\n"
"      float mx = max(max(c.r, c.g), c.b), mn = min(min(c.r, c.g), c.b);\n"
"      float metal = (1.0 - smoothstep(0.10, 0.30, mx - mn)) * smoothstep(0.15, 0.45, mx) * (1.0 - smoothstep(0.82, 0.97, mx));\n"
"      vec3 r = reflect(-e, n);\n"
"      vec3 env = mix(vec3(0.35), vec3(1.25), smoothstep(-0.30, 0.70, dot(r, RF.xyz)));\n"
"      float fres = 0.30 + 0.70 * pow(1.0 - ne, 3.0);\n"
"      float spec = pow(max(dot(r, CL.xyz), 0.0), 80.0);\n"
"      b = mix(b, b * env, metal * fres * RF.w) + spec * RF.w * (0.10 + 0.45 * metal) * (c.rgb + 0.35);\n"
"    }\n"
"    c.rgb = clamp(mix(c.rgb, b, min(CL.w, 1.0)), 0.0, 1.0);\n"
"  }\n"
"  if (misc.y != 0u) c.rgb = mix(fogc.rgb, c.rgb, clamp(v_f, 0.0, 1.0));\n"
"  if (at.x != 0u) {\n"
"    uint ai = uint(round(c.a * 255.0)) & at.w; uint r = at.z & at.w; bool ok;\n"
"    uint fn = at.y;\n"
"    if (fn == 0u) ok = false; else if (fn == 1u) ok = true;\n"
"    else if (fn == 2u) ok = ai == r; else if (fn == 3u) ok = ai != r;\n"
"    else if (fn == 4u) ok = ai < r; else if (fn == 5u) ok = ai <= r;\n"
"    else if (fn == 6u) ok = ai > r; else ok = ai >= r;\n"
"    if (!ok) discard;\n"
"  }\n"
"  o_c = c;\n"
"}\n";

/* The same drawing without the options (character light, recolouring): for everything while those are off. LEAN_CUT
   is the one that may throw pixels away (the game's alpha test). A shader that can do so keeps a phone's chip from
   skipping hidden pixels before it colours them, so solid things get the one that cannot. */
#define LFS_BODY(CUT) \
"uniform vec4 env; uniform uvec4 tf; uniform uvec4 at; uniform uvec4 misc; uniform vec4 fogc;\n" \
"uniform mediump sampler2D T;\n" \
"in vec2 v_uv; in vec4 v_c; in float v_f; out mediump vec4 o_c;\n" \
"void main() {\n" \
"  mediump vec4 c = v_c;\n" \
"  if (tf.x != 0u) {\n" \
"    mediump vec4 t = texture(T, v_uv);\n" \
"    mediump vec3 rgb; mediump float a = c.a;\n" \
"    uint f = tf.y;\n" \
"    if (f == 0u) { rgb = c.rgb * t.rgb; if (tf.z != 0u) a = c.a * t.a; }\n" \
"    else if (f == 1u) { rgb = tf.z != 0u ? mix(c.rgb, t.rgb, t.a) : t.rgb; }\n" \
"    else if (f == 2u) { rgb = mix(c.rgb, env.rgb, t.rgb); if (tf.z != 0u) a = c.a * t.a; }\n" \
"    else if (f == 3u) { rgb = t.rgb; if (tf.z != 0u) a = t.a; }\n" \
"    else { rgb = c.rgb + t.rgb; if (tf.z != 0u) a = c.a * t.a; }\n" \
"    if (tf.w != 0u) rgb *= 2.0;\n" \
"    c = vec4(clamp(rgb, 0.0, 1.0), a);\n" \
"  }\n" \
"  if (misc.y != 0u) c.rgb = mix(fogc.rgb, c.rgb, clamp(v_f, 0.0, 1.0));\n" CUT \
"  o_c = c;\n" \
"}\n"
#define LFS_CUT \
"  if (at.x != 0u) {\n" \
"    uint ai = uint(round(c.a * 255.0)) & at.w; uint r = at.z & at.w; bool ok;\n" \
"    uint fn = at.y;\n" \
"    if (fn == 0u) ok = false; else if (fn == 1u) ok = true;\n" \
"    else if (fn == 2u) ok = ai == r; else if (fn == 3u) ok = ai != r;\n" \
"    else if (fn == 4u) ok = ai < r; else if (fn == 5u) ok = ai <= r;\n" \
"    else if (fn == 6u) ok = ai > r; else ok = ai >= r;\n" \
"    if (!ok) discard;\n" \
"  }\n"
#define LEAN_SRC_ GLSL_HEADER LFS_BODY("")
#define LEAN_CUT_SRC_ GLSL_HEADER LFS_BODY(LFS_CUT)
/* and the commonest cases of all, each with only what it needs: colour times picture or plain colour, with or without
   the distance fog, with or without the alpha test (6 and 7 of the game's kinds) */
#define MFS_BODY(DECL, COL, FOG, CUT) GLSL_HEADER \
DECL "in mediump vec4 v_c; out mediump vec4 o_c;\n" \
"void main() {\n" \
"  mediump vec4 c = " COL ";\n" FOG CUT \
"  o_c = c;\n" \
"}\n"
#define MFS_TEX "uniform mediump sampler2D T; in vec2 v_uv;\n"
#define MFS_FOGD "uniform mediump vec4 fogc; in mediump float v_f;\n"
#define MFS_CUTD "uniform mediump vec4 af;\n"
#define MFS_MUL "clamp(v_c * texture(T, v_uv), 0.0, 1.0)"
#define MFS_FOG "  c.rgb = mix(fogc.rgb, c.rgb, clamp(v_f, 0.0, 1.0));\n"
/* af: the alpha a pixel needs, half a step under or over the game's 8-bit one: the same answer as comparing whole numbers */
#define MFS_CUT "  if (c.a < af.x) discard;\n"
#define TL_TIPS 12   /* after them: the full one for hair with tips */
#define LEAN_N 12   /* 0, 1 the full programs, 2, 3 LEAN_SRC, LEAN_CUT_SRC, from 4 these: +1 alpha test, +2 fog, +4 no picture */
static const char *const LEAN_SRCS[LEAN_N] = { NULL, NULL, LEAN_SRC_, LEAN_CUT_SRC_,
    MFS_BODY(MFS_TEX, MFS_MUL, "", ""), MFS_BODY(MFS_TEX MFS_CUTD, MFS_MUL, "", MFS_CUT),
    MFS_BODY(MFS_TEX MFS_FOGD, MFS_MUL, MFS_FOG, ""), MFS_BODY(MFS_TEX MFS_FOGD MFS_CUTD, MFS_MUL, MFS_FOG, MFS_CUT),
    MFS_BODY("", "v_c", "", ""), MFS_BODY(MFS_CUTD, "v_c", "", MFS_CUT),
    MFS_BODY(MFS_FOGD, "v_c", MFS_FOG, ""), MFS_BODY(MFS_FOGD MFS_CUTD, "v_c", MFS_FOG, MFS_CUT) };

static const char *TLVS_SRC =
GLSL_HEADER
"invariant gl_Position;\n"   /* several programs draw passes over one surface */
"uniform vec4 U[82]; uniform ivec4 LI[4]; uniform vec4 vp;\n"
"uniform usamplerBuffer VB;\n"
"out vec2 v_uv; out vec4 v_c; out float v_f; out vec3 v_n; out vec3 v_p; out vec3 v_rn;\n"
"#ifdef TIPS\n"
"uniform vec4 HG; out float v_h;\n"
"#endif\n"
"uint wd(int a) { return texelFetch(VB, a >> 2).r; }\n"
"uint b8(int a) { return (wd(a) >> uint((a & 3) * 8)) & 0xFFu; }\n"
"uint b16(int a) { return (wd(a) >> uint((a & 2) * 8)) & 0xFFFFu; }\n"
"int csz(int f) { return f == 1 ? 1 : f == 2 ? 2 : f == 3 ? 4 : 0; }\n"
"float cmp(int a, int f, bool sg) {\n"
"  if (f == 1) { uint b = b8(a); return (sg ? float(int(b << 24u) >> 24) : float(b)) * (1.0 / 128.0); }\n"
"  if (f == 2) { uint h = b16(a); return (sg ? float(int(h << 16u) >> 16) : float(h)) * (1.0 / 32768.0); }\n"
"  if (f == 3) return uintBitsToFloat(wd(a));\n"
"  return 0.0;\n"
"}\n"
"vec3 m43(int r, vec3 p) { vec4 q = vec4(p, 1.0); return vec3(dot(U[r], q), dot(U[r + 1], q), dot(U[r + 2], q)); }\n"
"vec3 m33(int r, vec3 p) { return vec3(dot(U[r].xyz, p), dot(U[r + 1].xyz, p), dot(U[r + 2].xyz, p)); }\n"
"float pw(float x, float y) { return x > 0.0 ? pow(x, y) : (y == 0.0 ? 1.0 : 0.0); }\n"
"vec4 light(vec4 color, vec3 pos, vec3 nrm) {\n"
"  int mu = LI[3].y;\n"
"  vec4 amb = (mu & 1) != 0 ? color : U[42];\n"
"  vec3 dif = (mu & 2) != 0 ? color.rgb : U[43].rgb;\n"
"  vec3 spc = (mu & 4) != 0 ? color.rgb : U[44].rgb;\n"
"  vec3 sum = U[41].rgb + U[45].rgb * amb.rgb;\n"
"  float sa = U[45].a * amb.a;\n"
"  vec3 spec = vec3(0.0);\n"
"  float sh = U[46].x;\n"
"  for (int l = 0; l < 4; l++) {\n"
"    int bits = (LI[3].x >> (8 * l)) & 0xFF;\n"
"    if ((bits & 1) == 0) continue;\n"
"    int type = (bits >> 1) & 3, comp = (bits >> 3) & 3, b = 47 + 8 * l;\n"
"    vec3 to = type == 0 ? U[b].xyz : U[b].xyz - pos;\n"
"    float dist = sqrt(dot(to, to)), d = 0.0;\n"
"    if (dist > 0.0) { to /= dist; d = dot(to, nrm); }\n"
"    if (d < 0.0) d = 0.0;\n"
"    if (comp == 2) d = pw(d, sh);\n"
"    float scale = 1.0;\n"
"    if (type != 0) {\n"
"      vec3 at = U[b + 2].xyz;\n"
"      float a = at.x + at.y * dist + at.z * dist * dist;\n"
"      scale = clamp(a > 0.0 ? 1.0 / a : 1.0, 0.0, 1.0);\n"
"      if (type >= 2) {\n"
"        float len = sqrt(dot(U[b + 1].xyz, U[b + 1].xyz));\n"
"        float ang = len > 0.0 ? dot(U[b + 1].xyz, to) / len : 0.0;\n"
"        scale = ang >= U[b + 6].y ? scale * pw(ang, U[b + 6].x) : 0.0;\n"
"      }\n"
"    }\n"
"    sum += (U[b + 3].rgb * amb.rgb + U[b + 4].rgb * dif * d) * scale;\n"
"    if (comp == 1) {\n"
"      vec3 h = vec3(to.x, to.y, to.z + 1.0);\n"
"      float hl = sqrt(dot(h, h)), s = hl > 0.0 ? dot(h, nrm) / hl : 0.0;\n"
"      if (s > 0.0) spec += U[b + 5].rgb * spc * (pw(s, sh) * scale);\n"
"    }\n"
"  }\n"
"  sum += spec;\n"
"  return clamp(vec4(sum, sa), 0.0, 1.0);\n"
"}\n"
"void main() {\n"
"  int base = LI[0].y + gl_VertexID * LI[0].x, vt = LI[0].z, nw = LI[0].w;\n"
"  int ft = vt & 3, fc = (vt >> 2) & 7, fn = (vt >> 5) & 3, fp = (vt >> 7) & 3, fw = (vt >> 9) & 3;\n"
"  int wo = LI[1].x, to = LI[1].y, co = LI[1].z, no = LI[1].w, po = LI[2].x, flags = LI[2].y;\n"
"  vec3 pos = vec3(0.0), nrm = vec3(0.0); vec2 uv = vec2(0.0); vec4 col;\n"
"  if (to >= 0) { uv.x = cmp(base + to, ft, false); uv.y = cmp(base + to + csz(ft), ft, false); }\n"
"  if (co >= 0) {\n"
"    if (fc == 4) { uint h = b16(base + co); uint r = h & 31u, g = (h >> 5) & 63u, bl = (h >> 11) & 31u;\n"
"      col = vec4(float((r << 3) | (r >> 2)), float((g << 2) | (g >> 4)), float((bl << 3) | (bl >> 2)), 255.0); }\n"
"    else if (fc == 5) { uint h = b16(base + co); uint r = h & 31u, g = (h >> 5) & 31u, bl = (h >> 10) & 31u;\n"
"      col = vec4(float((r << 3) | (r >> 2)), float((g << 3) | (g >> 2)), float((bl << 3) | (bl >> 2)), (h & 0x8000u) != 0u ? 255.0 : 0.0); }\n"
"    else if (fc == 6) { uint h = b16(base + co);\n"
"      col = vec4(float(h & 15u), float((h >> 4) & 15u), float((h >> 8) & 15u), float((h >> 12) & 15u)) * 17.0; }\n"
"    else { uint w = wd(base + co); col = vec4(float(w & 255u), float((w >> 8) & 255u), float((w >> 16) & 255u), float(w >> 24)); }\n"
"  } else col = U[42] * 255.0;\n"
"  if (no >= 0) for (int k = 0; k < 3; k++) nrm[k] = cmp(base + no + k * csz(fn), fn, true);\n"
"  for (int k = 0; k < 3; k++) pos[k] = cmp(base + po + k * csz(fp), fp, true);\n"
"#ifdef TIPS\n"      /* the point as the hair was made, before anything moves it: how far down it is */
"  v_h = -(HG.z > 0.5 ? pos.y : pos.x) * length(vec3(U[0].x, U[1].x, U[2].x)) * ((flags & 2) != 0 ? length(vec3(U[13].x, U[14].x, U[15].x)) : 1.0);\n"
"#endif\n"
"  vec3 mp = pos, mn = nrm;\n"
"  if ((flags & 2) != 0) {\n"
"    mp = vec3(0.0); mn = vec3(0.0);\n"
"    for (int i = 0; i < nw; i++) {\n"
"      float w = cmp(base + wo + i * csz(fw), fw, false);\n"
"      if (w == 0.0) continue;\n"
"      mp += w * m43(13 + 3 * i, pos);\n"
"      mn += w * m33(13 + 3 * i, nrm);\n"
"    }\n"
"  }\n"
"  vec3 wp = m43(0, mp), wn = vec3(0.0, 0.0, 1.0);\n"
"  bool lit = (flags & 1) != 0;\n"
"  int mapm = LI[2].z;\n"
"  if (lit || mapm == 2 || no >= 0) {\n"
"    if ((flags & 4) != 0) mn = -mn;\n"
"    wn = m33(0, mn);\n"
"    float l = sqrt(dot(wn, wn));\n"
"    if (l > 0.0) wn /= l;\n"
"  }\n"
"  if (lit) col = light(col / 255.0, wp, wn) * 255.0;\n"
"  else if (co >= 0 && (flags & 0xFF00) != 0) {\n"      /* Lift dark areas: the darkest painted-in scenery light comes up, bright stays */
"    float lf = float((flags >> 8) & 255) * 0.01, ll = max(col.r, max(col.g, col.b)) / 255.0, la = 1.0 - ll;\n"
"    col.rgb += lf * la * la * la * 255.0;\n"
"  }\n"
"  v_n = lit && no >= 0 ? m33(3, wn) : vec3(0.0); v_p = m43(3, wp);\n"
"  v_rn = no >= 0 ? m33(3, wn) : vec3(0.0);\n"
"  vec2 t;\n"
"  if (mapm == 1) {\n"
"    int src = LI[2].w;\n"
"    vec3 s3;\n"
"    if (src == 0) s3 = pos;\n"
"    else if (src == 1) s3 = vec3(uv, 0.0);\n"
"    else if (src == 2) { float l = sqrt(dot(nrm, nrm)); s3 = l > 0.0 ? nrm / l : vec3(0.0, 0.0, 1.0); }\n"
"    else s3 = nrm;\n"
"    vec3 q3 = m43(10, s3);\n"
"    float q = q3.z != 0.0 ? q3.z : 1.0;\n"
"    t = q3.xy / q * U[40].xy;\n"   /* projection map: no UV scale */
"  } else if (mapm == 2) {\n"
"    t = vec2(1.0 + dot(U[79].xyz, wn), 1.0 + dot(U[80].xyz, wn)) * 0.5 * U[40].xy;\n"   /* shade map: no UV scale */
"  } else t = (uv * U[39].xy + U[39].zw) * U[40].xy;\n"
"  vec4 q = vec4(m43(3, wp), 1.0);\n"
"  vec4 cl = vec4(dot(U[6], q), dot(U[7], q), dot(U[8], q), dot(U[9], q));\n"
"  vec2 s2 = 2.0 / vp.xy;\n"
"  gl_Position = vec4(cl.x * U[37].x * s2.x + cl.w * (U[38].x * s2.x - 1.0), cl.y * U[37].y * s2.y + cl.w * (U[38].y * s2.y - 1.0), (cl.z * U[37].z + cl.w * U[38].z) * (2.0 / 65535.0) - cl.w, cl.w);\n"
"  v_uv = t * vp.zw; v_c = col / 255.0;\n"
"  v_f = clamp((U[81].x + q.z) * U[81].y, 0.0, 1.0);\n"
"}\n";

/* Rounding (Graphics menu, off by default): lit models are drawn as patches. Each triangle is cut into smaller ones,
   more the larger it is on the screen, and the new points are pushed out toward the round surface that the
   directions at its three corners describe (Phong tessellation). A flat face, whose corners all look the way the
   face does, stays flat; so do unlit things, which have no directions.
   RND: x on, y most segments to an edge, z PSP pixels to a segment, w how far to the round surface */
static const char *TLTC_SRC =
GLSL_HEADER
"layout(vertices = 3) out;\n"
"uniform vec4 vp; uniform vec4 RND; uniform vec4 RC;\n"
"in vec2 r_uv[]; in vec4 r_c[]; in float r_f[]; in vec3 r_n[]; in vec3 r_p[]; in vec3 r_rn[];\n"
"out vec2 t_uv[]; out vec4 t_c[]; out float t_f[]; out vec3 t_n[]; out vec3 t_p[]; out vec3 t_rn[];\n"
/* how many pieces an edge is cut into: from its two ends alone, so both triangles at it agree. One, where the
   round surface would be less than a third of a PSP pixel from the straight edge. */
"float seg(int a, int b) {\n"
"  vec4 p = gl_in[a].gl_Position, q = gl_in[b].gl_Position;\n"
"  if (p.w <= 0.0 || q.w <= 0.0) return 1.0;\n"
"  float px = length((p.xy / p.w - q.xy / q.w) * vp.xy * 0.5);\n"
"  vec3 e = r_p[b] - r_p[a]; float len = length(e);\n"
"  if (len <= 0.0) return 1.0;\n"
"  float out_ = (abs(dot(e, normalize(r_rn[a]))) + abs(dot(e, normalize(r_rn[b])))) * 0.125 * RND.w * px / len;\n"
"  if (out_ < 0.33) return 1.0;\n"
"  return clamp(ceil(px / RND.z), 1.0, RND.y);\n"
"}\n"
/* a triangle with no area joins two strips, often across a seam where one place has two directions: rounded, it
   would open into a sliver */
"bool thin(vec3 a, vec3 b, vec3 c) {\n"
"  vec3 x = b - a, y = c - a, z = c - b; float l = max(dot(x, x), max(dot(y, y), dot(z, z)));\n"
"  vec3 n = cross(x, y);\n"
"  return dot(n, n) < 0.000001 * l * l;\n"
"}\n"
"void main() {\n"
"  gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position;\n"
"  t_uv[gl_InvocationID] = r_uv[gl_InvocationID]; t_c[gl_InvocationID] = r_c[gl_InvocationID]; t_f[gl_InvocationID] = r_f[gl_InvocationID];\n"
"  t_n[gl_InvocationID] = r_n[gl_InvocationID]; t_p[gl_InvocationID] = r_p[gl_InvocationID]; t_rn[gl_InvocationID] = r_rn[gl_InvocationID];\n"
"  if (gl_InvocationID == 0) {\n"
"    bool on = RND.x > 0.5 && dot(r_rn[0], r_rn[0]) > 0.01 && dot(r_rn[1], r_rn[1]) > 0.01 && dot(r_rn[2], r_rn[2]) > 0.01 && !thin(r_p[0], r_p[1], r_p[2]);\n"
"    float a = on ? seg(1, 2) : 1.0, b = on ? seg(2, 0) : 1.0, c = on ? seg(0, 1) : 1.0;\n"
"    gl_TessLevelOuter[0] = a; gl_TessLevelOuter[1] = b; gl_TessLevelOuter[2] = c;\n"
"    gl_TessLevelInner[0] = max(a, max(b, c));\n"
/* wholly off the screen: nothing to cut */
"    vec4 p0 = gl_in[0].gl_Position, p1 = gl_in[1].gl_Position, p2 = gl_in[2].gl_Position;\n"
"    if ((p0.x > p0.w && p1.x > p1.w && p2.x > p2.w) || (p0.x < -p0.w && p1.x < -p1.w && p2.x < -p2.w) ||\n"
"        (p0.y > p0.w && p1.y > p1.w && p2.y > p2.w) || (p0.y < -p0.w && p1.y < -p1.w && p2.y < -p2.w)) gl_TessLevelOuter[0] = 0.0;\n"
/* turned away, and the draw leaves such faces out (RC.x: 1 those wound counter-clockwise, 2 the others): nothing to cut either.
   Not the ones seen nearly edge on: rounded, part of them may come round to the front. */
"    if (RC.x > 0.5 && p0.w > 0.0 && p1.w > 0.0 && p2.w > 0.0) {\n"
"      vec2 a0 = p0.xy / p0.w * vp.xy * 0.5, a1 = p1.xy / p1.w * vp.xy * 0.5, a2 = p2.xy / p2.w * vp.xy * 0.5;\n"
"      float ar = (a1.x - a0.x) * (a2.y - a0.y) - (a2.x - a0.x) * (a1.y - a0.y);\n"
"      float lim = 0.15 * max(dot(a1 - a0, a1 - a0), max(dot(a2 - a0, a2 - a0), dot(a2 - a1, a2 - a1)));\n"
"      if (RC.x < 1.5 ? ar > lim : ar < -lim) gl_TessLevelOuter[0] = 0.0;\n"
"    }\n"
"  }\n"
"}\n";
static const char *TLTE_SRC =
GLSL_HEADER
"layout(triangles, equal_spacing, ccw) in;\n"
"uniform vec4 U[82]; uniform vec4 vp; uniform vec4 RND;\n"
"in vec2 t_uv[]; in vec4 t_c[]; in float t_f[]; in vec3 t_n[]; in vec3 t_p[]; in vec3 t_rn[];\n"
"out vec2 v_uv; out vec4 v_c; out float v_f; out vec3 v_n; out vec3 v_p;\n"
"void main() {\n"
"  vec3 b = gl_TessCoord;\n"
"  v_uv = b.x * t_uv[0] + b.y * t_uv[1] + b.z * t_uv[2];\n"
"  v_c = b.x * t_c[0] + b.y * t_c[1] + b.z * t_c[2];\n"
"  v_f = b.x * t_f[0] + b.y * t_f[1] + b.z * t_f[2];\n"
"  v_n = b.x * t_n[0] + b.y * t_n[1] + b.z * t_n[2];\n"
"  vec3 p = b.x * t_p[0] + b.y * t_p[1] + b.z * t_p[2];\n"
"  vec3 ex = t_p[1] - t_p[0], ey = t_p[2] - t_p[0], ez = t_p[2] - t_p[1], fn = cross(ex, ey);\n"
"  float el = max(dot(ex, ex), max(dot(ey, ey), dot(ez, ez)));\n"
"  if (RND.x > 0.5 && dot(t_rn[0], t_rn[0]) > 0.01 && dot(t_rn[1], t_rn[1]) > 0.01 && dot(t_rn[2], t_rn[2]) > 0.01 && dot(fn, fn) >= 0.000001 * el * el) {\n"
"    vec3 r = vec3(0.0);\n"
"    for (int i = 0; i < 3; i++) { vec3 n = normalize(t_rn[i]); r += b[i] * (p - dot(p - t_p[i], n) * n); }\n"
"    p = mix(p, r, RND.w);\n"
"  }\n"
"  v_p = p;\n"
"  vec4 q = vec4(p, 1.0);\n"
"  vec4 cl = vec4(dot(U[6], q), dot(U[7], q), dot(U[8], q), dot(U[9], q));\n"
"  vec2 s2 = 2.0 / vp.xy;\n"
"  gl_Position = vec4(cl.x * U[37].x * s2.x + cl.w * (U[38].x * s2.x - 1.0), cl.y * U[37].y * s2.y + cl.w * (U[38].y * s2.y - 1.0), (cl.z * U[37].z + cl.w * U[38].z) * (2.0 / 65535.0) - cl.w, cl.w);\n"
"}\n";

static const char *XVS_SRC =
GLSL_HEADER
"void main() {\n"
"  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
"  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
"}\n";

static const char *XFS_SRC =
GLSL_HEADER
"uniform uvec4 dst; uniform uvec4 src; uniform uvec4 rng;\n"
"uniform vec4 sc;\n"
"uniform sampler2D Y;\n"
"out vec4 o_c;\n"
"uint ld(uint i) {\n"
"  ivec2 q = ivec2((vec2(float(i % src.y), float(i / src.y)) + 0.5) * sc.x);\n"
"  uvec4 b = uvec4(round(clamp(texelFetch(Y, q, 0), 0.0, 1.0) * 255.0));\n"
"  return b.x | (b.y << 8) | (b.z << 16) | (b.w << 24);\n"
"}\n"
"uint pack16(uint f, uint c) {\n"
"  uint r = c & 255u, g = (c >> 8) & 255u, b = (c >> 16) & 255u, a = c >> 24;\n"
"  if (f == 0u) return (r >> 3) | ((g >> 2) << 5) | ((b >> 3) << 11);\n"
"  if (f == 1u) return (r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10) | ((a >> 7) << 15);\n"
"  return (r >> 4) | ((g >> 4) << 4) | ((b >> 4) << 8) | ((a >> 4) << 12);\n"
"}\n"
"uint expand16(uint f, uint p) {\n"
"  uint r, g, b, a;\n"
"  if (f == 0u) { r = p & 31u; g = (p >> 5) & 63u; b = (p >> 11) & 31u;\n"
"    return 0xFF000000u | (((b << 3) | (b >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((r << 3) | (r >> 2)); }\n"
"  if (f == 1u) { r = p & 31u; g = (p >> 5) & 31u; b = (p >> 10) & 31u;\n"
"    return ((p & 0x8000u) != 0u ? 0xFF000000u : 0u) | (((b << 3) | (b >> 2)) << 16) | (((g << 3) | (g >> 2)) << 8) | ((r << 3) | (r >> 2)); }\n"
"  r = p & 15u; g = (p >> 4) & 15u; b = (p >> 8) & 15u; a = (p >> 12) & 15u;\n"
"  return ((a * 17u) << 24) | ((b * 17u) << 16) | ((g * 17u) << 8) | (r * 17u);\n"
"}\n"
"vec4 bytes4(uint w) { return vec4(float(w & 255u), float((w >> 8) & 255u), float((w >> 16) & 255u), float(w >> 24)) / 255.0; }\n"
"void main() {\n"
"  uint x = uint(gl_FragCoord.x / sc.x), y = uint(gl_FragCoord.y / sc.x);\n"
"  uint A = dst.x + (y * dst.y + x) * dst.w;\n"
"  if (A < rng.x || A + dst.w > rng.y) discard;\n"
"  uint rel = A - src.x;\n"
"  if (dst.w == 4u) {\n"
"    uint w = src.w == 4u ? ld(rel >> 2) : (pack16(src.z, ld(rel >> 1)) | (pack16(src.z, ld((rel >> 1) + 1u)) << 16));\n"
"    o_c = bytes4(w); return;\n"
"  }\n"
"  uint p;\n"
"  if (src.w == 4u) { uint w = ld(rel >> 2); p = ((rel >> 1) & 1u) != 0u ? (w >> 16) : (w & 0xFFFFu); }\n"
"  else p = pack16(src.z, ld(rel >> 1));\n"
"  o_c = bytes4(expand16(dst.z, p));\n"
"}\n";

static void twin_free(rt_entry *t) {
    twin_flush();
    for (int k = 0; k < IP_K; k++) {
        if (t->fbo2[k]) glDeleteFramebuffers(1, &t->fbo2[k]);
        if (t->tex2[k]) { fx_forget(t->tex2[k]); glDeleteTextures(1, &t->tex2[k]); }
        t->fbo2[k] = t->tex2[k] = 0;
        t->depth_rb2[k] = 0;
    }
}

static void rt_free(rt_entry *t) {
    twin_free(t);
    if (t->fbo) glDeleteFramebuffers(1, &t->fbo);
    if (t->tex) { fx_forget(t->tex); glDeleteTextures(1, &t->tex); }
    memset(t, 0, sizeof *t);
}

static uint64_t n_rb_reason[7];
static int g_rb_reason;
static void rt_readback_inner(rt_entry *t);
static int trace_on(void);

static FILE *trace_out(void) {
    FILE *f = psp_gpu_dump_out();
    return f ? f : trace_on() ? stderr : NULL;
}
#if defined(__aarch64__) && defined(__ANDROID__)
/* nanoseconds from the CPU's own counter: asked for twice a draw, clock_gettime was 3% of this thread */
static uint64_t ring_now(void) {
    static uint64_t mul;
    uint64_t c;
    if (!mul) { uint64_t f; __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f)); mul = (uint64_t)(((unsigned __int128)1000000000u << 32) / f); }
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(c));
    return (uint64_t)(((unsigned __int128)c * mul) >> 32);
}
#else
static uint64_t ring_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
#endif
static const char *const RB_CAUSE[7] = { "relayout", "evict", "grow", "texture", "overlap", "sync", "cpu access" };
static void rt_readback(rt_entry *t) {
    if (t->dirty) n_rb_reason[g_rb_reason]++;
    FILE *tr = t->dirty ? trace_out() : NULL;
    const uint64_t t0 = tr ? psp_wall_us() : 0;
    const uint32_t y0 = t->dy0, y1 = t->dy1;
    rt_readback_inner(t);
    if (tr)
        fprintf(tr, "  gl: READBACK VRAM+0x%06X/%u fmt %d rows %u-%u (%s) %llu us\n", t->off, t->stride, t->fmt, y0, y1,
                RB_CAUSE[g_rb_reason > 6 ? 0 : g_rb_reason], (unsigned long long)(psp_wall_us() - t0));
}

static uint32_t *g_rb_buf;
static size_t g_rb_cap;

static const uint32_t *read_rows(const rt_entry *t, uint32_t y0, uint32_t y1) {
    const size_t need = (size_t)t->w * (y1 - y0);
    if (need > g_rb_cap) {
        uint32_t *p = (uint32_t *)realloc(g_rb_buf, need * 4);
        if (!p) return NULL;
        g_rb_buf = p; g_rb_cap = need;
    }
    if (g_rs != 1.0f) {
        if (!res_ready(t->w, t->h)) return NULL;
        rs_down(t, y0, y1);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, g_res_fbo);
    } else glBindFramebuffer(GL_READ_FRAMEBUFFER, t->fbo);
    glReadPixels(0, (GLint)y0, (GLsizei)t->w, (GLsizei)(y1 - y0), GL_RGBA, GL_UNSIGNED_BYTE, g_rb_buf);
    return g_rb_buf;
}

static void rt_readback_inner(rt_entry *t) {
    if (!t->dirty) return;
    uint8_t *v = vram();
    uint32_t y0 = t->dy0, y1 = t->dy1 > t->h ? t->h : t->dy1;
    if (!v || y0 >= y1) { t->dirty = 0; memset(t->drow, 0, sizeof t->drow); return; }
    const uint32_t *px = read_rows(t, y0, y1);
    if (!px) return;
    const int bpp = bpp_of(t->fmt);
    for (uint32_t y = y0; y < y1; y++) {
        if (!row_dirty(t, y)) continue;
        uint32_t o = t->off + y * t->stride * (uint32_t)bpp;
        if (o + t->stride * (uint32_t)bpp > VRAM_SIZE) break;
        const uint32_t *src = px + (size_t)(y - y0) * t->w;
        if (bpp == 4) memcpy(v + o, src, t->stride * 4u);
        else for (uint32_t x = 0; x < t->stride; x++) {
            uint16_t p = pack16(t->fmt, src[x]);
            memcpy(v + o + x * 2, &p, 2);
        }
    }
    t->dirty = 0;
    t->dy0 = t->dy1 = 0;
    memset(t->drow, 0, sizeof t->drow);
    uint32_t bytes = t->rows * t->stride * (uint32_t)bpp;
    if (t->off + bytes > VRAM_SIZE) bytes = VRAM_SIZE - t->off;
    t->synced_hash = hash_bytes(v + t->off, bytes);
    for (int i = 0; i < MAX_RT; i++)
        if (g_rt[i].used && &g_rt[i] != t && overlaps(t->off, t->off + bytes, g_rt[i].off, rt_end(&g_rt[i])))
            g_rt[i].check_frame = (uint64_t)-1;
    n_readbacks++;
}

static void twin_sync(rt_entry *t);
static void rt_upload(rt_entry *t) {
    t->wstamp = ++g_use;
    uint8_t *v = vram();
    if (!v) return;
    const int bpp = bpp_of(t->fmt);
    uint32_t *px = (uint32_t *)malloc((size_t)t->stride * t->rows * 4);
    if (!px) return;
    for (uint32_t y = 0; y < t->rows; y++) {
        uint32_t o = t->off + y * t->stride * (uint32_t)bpp;
        for (uint32_t x = 0; x < t->stride; x++) {
            uint32_t c = 0;
            if (o + (x + 1) * (uint32_t)bpp <= VRAM_SIZE) {
                if (bpp == 4) memcpy(&c, v + o + x * 4, 4);
                else { uint16_t p; memcpy(&p, v + o + x * 2, 2); c = expand16(t->fmt, p); }
            }
            px[y * t->stride + x] = c;
        }
    }
    if (g_rs != 1.0f && res_ready(t->w, t->h)) {
        glBindTexture(GL_TEXTURE_2D, g_res_tex);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (GLsizei)t->stride, (GLsizei)t->rows, GL_RGBA, GL_UNSIGNED_BYTE, px);
        glDisable(GL_SCISSOR_TEST);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, g_res_fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t->fbo);
        glBlitFramebuffer(0, 0, (GLint)t->stride, (GLint)t->rows, 0, 0, rs_px(t->stride), rs_px(t->rows),
                          GL_COLOR_BUFFER_BIT, GL_NEAREST);
    } else {
        glBindTexture(GL_TEXTURE_2D, t->tex);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (GLsizei)t->stride, (GLsizei)t->rows, GL_RGBA, GL_UNSIGNED_BYTE, px);
    }
    free(px);
    if (g_ip) twin_sync(t);
    uint32_t bytes = t->rows * t->stride * (uint32_t)bpp;
    if (t->off + bytes > VRAM_SIZE) bytes = VRAM_SIZE - t->off;
    t->synced_hash = hash_bytes(v + t->off, bytes);
    pages_set(g_pg_armed, t->off, t->off + bytes);
    n_uploads++;
    FILE *tr = trace_out();
    if (tr) fprintf(tr, "  gl: UPLOAD VRAM+0x%06X/%u fmt %d rows %u into its target\n", t->off, t->stride, t->fmt, t->rows);
}

static uint64_t n_new_tex, n_new_fbo;
static GLuint new_texture(uint32_t w, uint32_t h) {
    n_new_tex++;
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    fx_solid(tex, 0);
    return tex;
}

static GLuint new_fbo(GLuint tex) {
    n_new_fbo++;
    GLuint fbo = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glDeleteFramebuffers(1, &fbo);
        return 0;
    }
    return fbo;
}

static uint64_t n_twin_new, n_twin_sync;
static int twin_ready(const rt_entry *t) {
    for (int k = 0; k < g_ip; k++) if (!t->fbo2[k]) return 0;
    return g_ip > 0;
}
static void twin_copy(rt_entry *t, int k) {
    twin_flush();
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, t->fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t->fbo2[k]);
    glBlitFramebuffer(0, 0, (GLint)t->sw, (GLint)t->sh, 0, 0, (GLint)t->sw, (GLint)t->sh, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    n_twin_sync++;
}
static int twin_get(rt_entry *t) {
    if (twin_ready(t)) return 1;
    for (int k = 0; k < g_ip; k++) {
        if (t->fbo2[k]) continue;
        t->tex2[k] = new_texture(t->sw, t->sh);
        t->fbo2[k] = new_fbo(t->tex2[k]);
        if (!t->fbo2[k]) { if (t->tex2[k]) { fx_forget(t->tex2[k]); glDeleteTextures(1, &t->tex2[k]); } t->tex2[k] = 0; return 0; }
        t->depth_rb2[k] = 0;
        n_twin_new++;
        twin_copy(t, k);
    }
    return 1;
}

static void twin_sync(rt_entry *t) {
    if (!twin_ready(t)) { twin_get(t); return; }
    for (int k = 0; k < g_ip; k++) twin_copy(t, k);
}

static int res_ready(uint32_t w, uint32_t h) {
    if (g_res_fbo && g_res_w >= w && g_res_h >= h) return 1;
    if (g_res_fbo) glDeleteFramebuffers(1, &g_res_fbo);
    if (g_res_tex) { fx_forget(g_res_tex); glDeleteTextures(1, &g_res_tex); }
    g_res_w = w > g_res_w ? w : g_res_w; g_res_h = h > g_res_h ? h : g_res_h;
    g_res_tex = new_texture(g_res_w, g_res_h);
    g_res_fbo = new_fbo(g_res_tex);
    return g_res_fbo != 0;
}

static void rs_down(const rt_entry *t, uint32_t y0, uint32_t y1) {
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, t->fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_res_fbo);
    glBlitFramebuffer(0, rs_px(y0), (GLint)t->sw, rs_px(y1), 0, (GLint)y0, (GLint)t->w, (GLint)y1, GL_COLOR_BUFFER_BIT, GL_NEAREST);
}

static rt_entry *rt_find(uint32_t off, uint32_t stride, int fmt) {
    for (int i = 0; i < MAX_RT; i++)
        if (g_rt[i].used && g_rt[i].off == off && g_rt[i].stride == stride && g_rt[i].fmt == fmt) return &g_rt[i];
    return NULL;
}

static rt_entry *rt_get(uint32_t off, uint32_t stride, int fmt, uint32_t rows) {
    rt_entry *t = rt_find(off, stride, fmt);
    if (!t) {
        for (int i = 0; i < MAX_RT && !t; i++) if (!g_rt[i].used) t = &g_rt[i];
        if (!t) {
            t = &g_rt[0];
            for (int i = 1; i < MAX_RT; i++) if (g_rt[i].last_use < t->last_use) t = &g_rt[i];
            g_rb_reason = 1; rt_readback(t);
            rt_free(t);
        }
        t->off = off; t->stride = stride; t->fmt = fmt;
        t->w = stride; t->h = rt_height(rows);
        t->sw = (uint32_t)rs_px(t->w); t->sh = (uint32_t)rs_px(t->h);
        t->tex = new_texture(t->sw, t->sh);
        t->fbo = new_fbo(t->tex);
        if (!t->fbo) { if (t->tex) { fx_forget(t->tex); glDeleteTextures(1, &t->tex); } memset(t, 0, sizeof *t); return NULL; }
        t->used = 1;
        t->rows = rows;
        FILE *tr = trace_out();
        if (getenv("PSP2I_RT_TRACE") || tr)
            fprintf(tr ? tr : stderr, "  gl: NEW render target VRAM+0x%06X stride %u format %d rows %u (flip %llu)\n",
                    off, stride, fmt, rows, (unsigned long long)frame_no());
        rt_upload(t);
        t->check_frame = frame_no();
    }
    const uint32_t tall = rt_height(rows > t->rows ? rows : t->rows);
    if (rows > t->rows || tall != t->h) {
        if (t->dirty) { g_rb_reason = 2; rt_readback(t); }
        if (rows > t->rows) t->rows = rows;
        if (tall != t->h) {
            const GLuint tex = new_texture(t->sw, (uint32_t)rs_px(tall)), fbo = new_fbo(tex);
            if (fbo) {
                twin_free(t);
                glDeleteFramebuffers(1, &t->fbo);
                fx_forget(t->tex); glDeleteTextures(1, &t->tex);
                t->tex = tex; t->fbo = fbo; t->depth_rb = 0;
                t->h = tall; t->sh = (uint32_t)rs_px(tall);
            } else glDeleteTextures(1, &tex);
        }
        rt_upload(t);
    }
    t->last_use = t->wstamp = ++g_use;
    return t;
}

static void rt_check(rt_entry *t) {
    uint64_t f = frame_no();
    if (t->check_frame == f || t->dirty) return;
    t->check_frame = f;
    uint8_t *v = vram();
    uint32_t bytes = t->rows * t->stride * (uint32_t)bpp_of(t->fmt);
    if (t->off + bytes > VRAM_SIZE) bytes = VRAM_SIZE - t->off;
    if (v && hash_bytes(v + t->off, bytes) != t->synced_hash) rt_upload(t);
    pages_set(g_pg_armed, t->off, t->off + bytes);
}

static depth_entry *depth_get(uint32_t off, uint32_t w, uint32_t h) {
    depth_entry *d = NULL;
    for (int i = 0; i < MAX_DEPTH; i++)
        if (g_depth[i].used && g_depth[i].off == off && g_depth[i].w == w && g_depth[i].h >= h && (!d || g_depth[i].last_use > d->last_use)) d = &g_depth[i];
    if (!d) {
        for (int i = 0; i < MAX_DEPTH && !d; i++) if (!g_depth[i].used) d = &g_depth[i];
        if (!d) {
            d = &g_depth[0];
            for (int i = 1; i < MAX_DEPTH; i++) if (g_depth[i].last_use < d->last_use) d = &g_depth[i];
            for (int i = 0; i < MAX_RT; i++) if (g_rt[i].used && g_rt[i].depth_rb == d->rb) g_rt[i].depth_rb = (GLuint)-1;
            for (int k = 0; k < IP_K; k++)
                for (int i = 0; i < MAX_RT; i++) if (g_rt[i].used && d->rb2[k] && g_rt[i].depth_rb2[k] == d->rb2[k]) g_rt[i].depth_rb2[k] = (GLuint)-1;
            twin_flush();
            if (d->rb) glDeleteRenderbuffers(1, &d->rb);
            for (int k = 0; k < IP_K; k++) if (d->rb2[k]) glDeleteRenderbuffers(1, &d->rb2[k]);
            memset(d, 0, sizeof *d);
        }
        glGenRenderbuffers(1, &d->rb);
        glBindRenderbuffer(GL_RENDERBUFFER, d->rb);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, rs_px(w), rs_px(h));
        d->off = off; d->w = w; d->h = h; d->used = 1; d->cleared = 0;
    }
    d->last_use = ++g_use;
    return d;
}

static void bind_target(rt_entry *t, depth_entry *d) {
    if (g_pass) {
        const int k = g_tw;
        if (!twin_get(t)) return;
        glBindFramebuffer(GL_FRAMEBUFFER, t->fbo2[k]);
        if (d && !d->rb2[k]) {
            glGenRenderbuffers(1, &d->rb2[k]);
            glBindRenderbuffer(GL_RENDERBUFFER, d->rb2[k]);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, rs_px(d->w), rs_px(d->h));
            d->cleared2[k] = 0;
        }
        const GLuint rb2 = d ? d->rb2[k] : 0;
        if (t->depth_rb2[k] != rb2) {
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rb2);
            t->depth_rb2[k] = rb2;
        }
        if (d && !d->cleared2[k]) {
            glDisable(GL_SCISSOR_TEST);
            glDepthMask(GL_TRUE);
            glClearDepth(0.0);
            glClear(GL_DEPTH_BUFFER_BIT);
            d->cleared2[k] = 1;
        }
        return;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    const GLuint rb = d ? d->rb : 0;
    if (t->depth_rb != rb) {
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rb);
        t->depth_rb = rb;
    }
    if (d && !d->cleared) {
        glDisable(GL_SCISSOR_TEST);
        glDepthMask(GL_TRUE);
        glClearDepth(0.0);
        glClear(GL_DEPTH_BUFFER_BIT);
        d->cleared = 1;
    }
}

#define TEX_INDEX 2048
static uint16_t g_tex_index[TEX_INDEX];

static uint32_t tex_slot(uint64_t key) { return (uint32_t)((key * 0x9E3779B97F4A7C15ull) >> 53) & (TEX_INDEX - 1); }

static void tex_index_add(int i) {
    uint32_t s = tex_slot(g_tex[i].key);
    while (g_tex_index[s]) s = (s + 1) & (TEX_INDEX - 1);
    g_tex_index[s] = (uint16_t)(i + 1);
}

static void tex_index_rebuild(void) {
    memset(g_tex_index, 0, sizeof g_tex_index);
    for (int i = 0; i < MAX_TEX; i++) if (g_tex[i].used) tex_index_add(i);
}

static tex_entry *tex_find(uint64_t key) {
    for (uint32_t s = tex_slot(key); g_tex_index[s]; s = (s + 1) & (TEX_INDEX - 1)) {
        tex_entry *t = &g_tex[g_tex_index[s] - 1];
        if (t->used && t->key == key) return t;
    }
    return NULL;
}

static const uint8_t *(*g_tex_source)(uint32_t addr, int *w, int *h);
static unsigned (*g_tex_source_gen)(void);
void gl_ge_set_texture_source(const uint8_t *(*fn)(uint32_t addr, int *w, int *h), unsigned (*gen)(void)) {
    g_tex_source = fn;
    g_tex_source_gen = gen;
}
#define REP_CACHE 1024
static struct { const uint8_t *img; GLuint tex; } g_rep_tex[REP_CACHE];
static unsigned g_rep_seen_gen;
static uint64_t n_tex_replaced;

static tex_entry *tex_replacement(const psp_gpu_state *st) {
    int w = 0, h = 0;
    const uint8_t *img = g_tex_source(st->tex_addr, &w, &h);
    if (!img || w <= 0 || h <= 0) return NULL;
    const unsigned gen = g_tex_source_gen ? g_tex_source_gen() : 0;
    if (gen != g_rep_seen_gen) {
        twin_flush();
        for (int i = 0; i < REP_CACHE; i++) { if (g_rep_tex[i].tex) { fx_forget(g_rep_tex[i].tex); glDeleteTextures(1, &g_rep_tex[i].tex); } g_rep_tex[i].tex = 0; g_rep_tex[i].img = NULL; }
        g_rep_seen_gen = gen;
    }
    static tex_entry e;
    int slot = -1;
    for (int i = 0; i < REP_CACHE && slot < 0; i++) if (g_rep_tex[i].img == img) slot = i;
    if (slot < 0) {
        for (int i = 0; i < REP_CACHE && slot < 0; i++) if (!g_rep_tex[i].img) slot = i;
        if (slot < 0) return NULL;
        g_rep_tex[slot].img = img;
        g_rep_tex[slot].tex = new_texture((uint32_t)w, (uint32_t)h);
        glBindTexture(GL_TEXTURE_2D, g_rep_tex[slot].tex);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, img);
        n_tex_replaced++;
    }
    e.tex = g_rep_tex[slot].tex;
    e.w = (uint32_t)w; e.h = (uint32_t)h;
    return &e;
}

/* GL textures for texture-pack images, by pack image index; loaded on first use, with mipmaps */
static GLuint *g_pack_gl;
static uint8_t *g_pack_bad;
static uint64_t *g_pack_use, g_pack_clock;
static uint32_t *g_pack_bytes;
static uint64_t g_pack_total;
#define PACK_BUDGET (1200ull << 20)   /* graphics memory for HD textures before the least recently used go */
static int g_pack_n;
static uint64_t *g_pack_drawn;   /* the frame each image was last drawn in, + 1; 0 = never */
static uint64_t *g_pack_since;   /* the frame it was uploaded in */
static uint64_t *g_pack_want;    /* a draw needs it and a worker is on it: the frame that was asked in, + 1 */
static int g_pack_nwant;
#define PACK_LATE 120            /* frames after which a wanted image is loaded on the spot after all */
/* frames after which an image may make room for a prepared one: not drawn for 3 s (a loading screen is enough
   to free the area before), or prepared 20 s ago and never drawn */
#define PACK_IDLE 180
#define PACK_IDLE_NEW 1200
#define PACK_WAIT 900            /* frames a prepared image waits for room before it is given up */
static uint64_t n_pack_evict, n_pack_noroom;
static int pack_undrawn(int i) { return g_pack_drawn[i] <= g_pack_since[i]; }   /* prepared ahead, not drawn since */
/* drop images until `need` more bytes fit. Images prepared ahead and never drawn go first, then the least
   recently drawn. ahead: the room is for a prepared image, which must not push out anything still in use, nor
   what was just prepared: 0 = no room for it now */
static int pack_evict(uint64_t need, int ahead) {
    const uint64_t f = frame_no();
    while (g_pack_total + need > PACK_BUDGET) {
        int lru = -1;
        for (int i = 0; i < g_pack_n; i++) {
            if (!g_pack_gl[i]) continue;
            if (ahead && (pack_undrawn(i) ? g_pack_since[i] + PACK_IDLE_NEW : g_pack_drawn[i] + PACK_IDLE) > f) continue;
            if (lru < 0 || pack_undrawn(i) > pack_undrawn(lru) || (pack_undrawn(i) == pack_undrawn(lru) && g_pack_use[i] < g_pack_use[lru])) lru = i;
        }
        if (lru < 0) return 0;
        n_pack_evict++;
        twin_flush();
        /* drop the texture and make cache entries that point at it look the texture up again */
        for (int k = 0; k < MAX_TEX; k++) if (g_tex[k].used && g_tex[k].rep == g_pack_gl[lru]) { g_tex[k].rep = 0; g_tex[k].hash = 0; g_tex[k].check_frame = 0; }
        { fx_forget(g_pack_gl[lru]); glDeleteTextures(1, &g_pack_gl[lru]); }
        g_pack_gl[lru] = 0;
        texfetch_forget(lru);
        g_pack_total -= g_pack_bytes[lru];
        g_pack_bytes[lru] = 0;
    }
    return 1;
}
static uint64_t n_tex_hd, n_tex_hd_loads, n_tex_hd_ns;
static uint64_t n_tex_hd_pre, n_tex_hd_pre_ns, n_tex_hd_ahead, n_tex_hd_ahead_ns;
/* the last images the drawing thread had to load on the spot, for the hitch log (hitch.c) */
#define HL_N 16
static struct { int ent; float ms; } g_hl[HL_N];
static uint64_t g_hl_seq;
static int pack_arrays(void) {
    if (g_pack_gl) return 1;
    g_pack_n = texpack_count();
    g_pack_gl = (GLuint *)calloc((size_t)g_pack_n, sizeof *g_pack_gl);
    g_pack_bad = (uint8_t *)calloc((size_t)g_pack_n, 1);
    g_pack_use = (uint64_t *)calloc((size_t)g_pack_n, sizeof *g_pack_use);
    g_pack_bytes = (uint32_t *)calloc((size_t)g_pack_n, sizeof *g_pack_bytes);
    g_pack_drawn = (uint64_t *)calloc((size_t)g_pack_n, sizeof *g_pack_drawn);
    g_pack_since = (uint64_t *)calloc((size_t)g_pack_n, sizeof *g_pack_since);
    g_pack_want = (uint64_t *)calloc((size_t)g_pack_n, sizeof *g_pack_want);
    g_pack_nwant = 0;
    if (!g_pack_gl || !g_pack_bad || !g_pack_use || !g_pack_bytes || !g_pack_drawn || !g_pack_since || !g_pack_want) { g_pack_n = 0; return 0; }
    return 1;
}
static void pack_unwant(int i) { if (g_pack_want[i]) { g_pack_want[i] = 0; g_pack_nwant--; } }
static void pack_keep(int i, GLuint t, int w, int h) {
    pack_unwant(i);
    g_pack_gl[i] = t;
    g_pack_bytes[i] = (uint32_t)((uint64_t)w * (uint64_t)h * 4u * 4u / 3u);   /* with mipmaps */
    g_pack_total += g_pack_bytes[i];
    g_pack_since[i] = frame_no();
    pack_evict(0, 0);
}
/* decoded pixels -> GL texture with mipmaps; frees px */
static GLuint pack_upload(int i, uint8_t *px, int w, int h) {
    twin_flush();
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    fx_solid(t, px_solid(px, (size_t)w * (size_t)h));
    if (p_glGenerateMipmap) glGenerateMipmap(GL_TEXTURE_2D);
    else glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    texpack_free(px);
    pack_keep(i, t, w, h);
    return g_pack_gl[i];   /* 0: larger than the whole budget */
}
/* A prepared image goes up in slices, over several frames when it is large: a 2048 x 2048 one in a single call,
   with its mipmaps, held a frame up for more than 10 ms. One at a time; a draw that needs it finishes it. */
static struct { int on, room, ent, w, h, row, see; GLuint tex; uint8_t *px; uint64_t f; } g_pu;
static int pu_run(uint64_t t0, uint64_t limit) {   /* limit 0: to the end. 1 = done */
    twin_flush();
    if (!g_pu.tex) {
        glGenTextures(1, &g_pu.tex);
        glBindTexture(GL_TEXTURE_2D, g_pu.tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, g_pu.w, g_pu.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    } else glBindTexture(GL_TEXTURE_2D, g_pu.tex);
    int rows = (int)((512u << 10) / ((uint32_t)g_pu.w * 4u));
    if (rows < 1) rows = 1;
    while (g_pu.row < g_pu.h) {
        const int n = g_pu.h - g_pu.row < rows ? g_pu.h - g_pu.row : rows;
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, g_pu.row, g_pu.w, n, GL_RGBA, GL_UNSIGNED_BYTE, g_pu.px + (size_t)g_pu.row * (size_t)g_pu.w * 4u);
        if (!g_pu.see) g_pu.see = !px_solid(g_pu.px + (size_t)g_pu.row * (size_t)g_pu.w * 4u, (size_t)n * (size_t)g_pu.w);
        g_pu.row += n;
        if (limit && ring_now() - t0 > limit) return 0;   /* the mipmaps too wait for the next frame */
    }
    if (p_glGenerateMipmap) glGenerateMipmap(GL_TEXTURE_2D);
    else glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    fx_solid(g_pu.tex, !g_pu.see);
    texpack_free(g_pu.px);
    pack_keep(g_pu.ent, g_pu.tex, g_pu.w, g_pu.h);
    memset(&g_pu, 0, sizeof g_pu);
    return 1;
}
static void pu_drop(void) {
    if (!g_pu.on) return;
    if (g_pu.tex) glDeleteTextures(1, &g_pu.tex);
    texpack_free(g_pu.px);
    memset(&g_pu, 0, sizeof g_pu);
}
/* An image nobody prepared used to be decoded here while the frame waited: 5 to 110 ms each, many of them in the
   first frames of a new place. Now a worker does it and the game's own texture shows for those few frames. 2D
   pictures (menus, the HUD) still load on the spot, up to a limit a frame: there the change would be seen. */
static uint64_t g_spot_f, g_spot_ns, n_tex_hd_wanted, n_tex_hd_late;
static int pack_defer(int i, int flat, uint64_t f) {
    if (g_spot_f != f) { g_spot_f = f; g_spot_ns = 0; }
    if (g_pack_want[i] && f + 1 - g_pack_want[i] > PACK_LATE) { n_tex_hd_late++; return 0; }
    const int uploading = g_pu.on && g_pu.ent == i;
    const uint64_t room = flat ? 12000000ull : !uploading && texfetch_ready(i) ? 4000000ull : 0;
    if (g_spot_ns < room) return 0;
    if (!g_pack_want[i]) {
        if (!uploading && !texfetch_want(i)) return 0;
        g_pack_want[i] = f + 1; g_pack_nwant++; n_tex_hd_wanted++;
    }
    return 1;
}
/* a texture that waits for this image is to be looked up again: it has come, or it never will */
static int pack_waited(int i, uint64_t f) {
    return !g_pack_gl || i >= g_pack_n || g_pack_gl[i] || g_pack_bad[i] || !g_pack_want[i] || f + 1 - g_pack_want[i] > PACK_LATE;
}
static GLuint pack_gl(int i, int flat) {
    if (!pack_arrays()) return 0;
    if (i < 0 || i >= g_pack_n || g_pack_bad[i]) return 0;
    g_pack_use[i] = ++g_pack_clock;
    g_pack_drawn[i] = frame_no() + 1;
    if (g_pack_gl[i]) return g_pack_gl[i];
    if (pack_defer(i, flat, frame_no())) return 0;
    const uint64_t t0 = ring_now();
    if (g_pu.on && g_pu.ent == i) pu_run(0, 0);
    if (g_pack_gl[i]) { g_spot_ns += ring_now() - t0; return g_pack_gl[i]; }
    int w = 0, h = 0;
    uint8_t *px = NULL;
    const int pre = texfetch_take(i, &px, &w, &h);   /* decoded by a worker already? */
    if (!pre) px = texpack_load(i, &w, &h);
    if (!px) { g_pack_bad[i] = 1; pack_unwant(i); return 0; }
    const GLuint t = pack_upload(i, px, w, h);
    if (!t) return 0;
    const uint64_t dt = ring_now() - t0;
    g_spot_ns += dt;
    if (pre) { n_tex_hd_pre++; n_tex_hd_pre_ns += dt; }
    else {
        n_tex_hd_loads++;
        n_tex_hd_ns += dt;
        g_hl[g_hl_seq % HL_N].ent = i; g_hl[g_hl_seq % HL_N].ms = (float)((double)dt / 1e6); g_hl_seq++;
    }
    return t;
}
/* once a frame: upload a few of the images the workers prepared, before any draw asks for them */
static void pack_pump(void) {
    static uint64_t last_f;
    const uint64_t f = frame_no();
    if (f == last_f) return;
    last_f = f;
    if (f % 120 == 0) {   /* a GL error means a draw went wrong somewhere in the last two seconds */
        const GLenum err = glGetError();
        if (err != GL_NO_ERROR) hitch_note("GL error 0x%04X (frame %llu)", (unsigned)err, (unsigned long long)f);
    }
    if (f % 64 == 0 && g_pack_gl) texfetch_frame(f + 1, g_pack_drawn, g_pack_n);
    const uint64_t t0 = ring_now(), limit = g_pack_nwant > 0 ? 4000000ull : 2000000ull;   /* 2 ms a frame, 4 while a draw waits for one */
    int ent, w, h;
    uint8_t *px;
    for (;;) {
        if (g_pu.on && !g_pu.room) {
            const int wanted = g_pack_want && g_pack_want[g_pu.ent] != 0;
            if (!wanted && !g_pack_nwant && f != g_pu.f && (f - g_pu.f) % 16) break;   /* looked at again every 16 frames */
            if (pack_evict((uint64_t)g_pu.w * (uint64_t)g_pu.h * 4u * 4u / 3u, !wanted)) g_pu.room = 1;
            else {
                if (!g_pack_nwant && f - g_pu.f < PACK_WAIT) break;   /* it must not stand in the way of one a draw needs */
                const int gone = g_pu.ent;
                pu_drop(); texfetch_forget(gone); n_pack_noroom++;
            }
        }
        if (g_pu.on) {
            if (!pu_run(t0, limit)) break;
            n_tex_hd_ahead++;
            if (ring_now() - t0 > limit) break;
        }
        if (!texfetch_next(&ent, &px, &w, &h)) break;
        if (!pack_arrays() || ent < 0 || ent >= g_pack_n || g_pack_gl[ent] || g_pack_bad[ent]) { texpack_free(px); continue; }
        g_pack_use[ent] = ++g_pack_clock;
        g_pu.on = 1; g_pu.ent = ent; g_pu.w = w; g_pu.h = h; g_pu.px = px; g_pu.f = f;
    }
    n_tex_hd_ahead_ns += ring_now() - t0;
}

/* Index maps (texpack_is_index): painted with the live palette into a GL texture per (image, palette),
   so the game's recolours (costume colours) keep working on HD textures. Least recently used go first. */
#define IDX_CACHE 192
static struct { int ent; uint64_t pal; GLuint tex; uint64_t use; } g_idx[IDX_CACHE];
static uint64_t g_idx_clock, n_idx_paint;
static void idx_drop_all(void) {
    for (int i = 0; i < IDX_CACHE; i++) if (g_idx[i].tex) { { fx_forget(g_idx[i].tex); glDeleteTextures(1, &g_idx[i].tex); } g_idx[i].tex = 0; }
}
static GLuint idx_gl(int ent) {
    uint32_t pal[256];
    psp_gpu_palette256(pal);
    uint64_t ph = 0xCBF29CE484222325ull;
    for (int i = 0; i < 256; i++) ph = (ph ^ pal[i]) * 1099511628211ull;
    int slot = -1;
    for (int i = 0; i < IDX_CACHE; i++) {
        if (g_idx[i].tex && g_idx[i].ent == ent && g_idx[i].pal == ph) { g_idx[i].use = ++g_idx_clock; return g_idx[i].tex; }
        if (slot < 0 && !g_idx[i].tex) slot = i;   /* the first free slot */
    }
    if (slot < 0) { slot = 0; for (int i = 1; i < IDX_CACHE; i++) if (g_idx[i].use < g_idx[slot].use) slot = i; }
    int w = 0, h = 0;
    uint8_t *ix = texpack_load_index(ent, &w, &h);
    if (!ix) return 0;
    uint32_t *px = (uint32_t *)malloc((size_t)w * h * 4);
    if (!px) { texpack_free(ix); return 0; }
    if (texpack_is_ramp(ent)) {
        for (size_t i = 0, n = (size_t)w * h; i < n; i++) {
            const uint32_t k = ix[i] >> 4, f = ix[i] & 15u, c0 = pal[k], c1 = pal[k < 15 ? k + 1 : 15];
            if (!f || c0 == c1) { px[i] = c0; continue; }
            const uint32_t a0 = c0 >> 24, a1 = c1 >> 24, a = (a0 * (16u - f) + a1 * f + 8u) >> 4;
            const uint32_t s0 = a0 ? c0 : c1, s1 = a1 ? c1 : c0;   /* an empty entry has no colour of its own */
            uint32_t o = a << 24;
            for (int sh = 0; sh < 24; sh += 8) o |= ((((s0 >> sh) & 255u) * (16u - f) + ((s1 >> sh) & 255u) * f + 8u) >> 4) << sh;
            px[i] = o;
        }
    } else for (size_t i = 0, n = (size_t)w * h; i < n; i++) px[i] = pal[ix[i]];
    texpack_free(ix);
    twin_flush();
    if (g_idx[slot].tex) {
        const GLuint old = g_idx[slot].tex;
        for (int k = 0; k < MAX_TEX; k++) if (g_tex[k].used && g_tex[k].rep == old) { g_tex[k].rep = 0; g_tex[k].hash = 0; g_tex[k].check_frame = 0; }
        { fx_forget(g_idx[slot].tex); glDeleteTextures(1, &g_idx[slot].tex); }
    }
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    fx_solid(t, px_solid(px, (size_t)w * (size_t)h));
    if (p_glGenerateMipmap) glGenerateMipmap(GL_TEXTURE_2D);
    else glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    free(px);
    g_idx[slot].ent = ent; g_idx[slot].pal = ph; g_idx[slot].tex = t; g_idx[slot].use = ++g_idx_clock;
    if (n_idx_paint++ < 8) fprintf(stderr, "texpack: index map %s painted with the live palette\n", texpack_path(ent));
    return t;
}

typedef struct {   /* as in texpack.c (psprecomp gpu.c fills it) */
    const uint8_t *data;  uint32_t w, h, bufw, bpp_bits, dim, psm;
    const uint8_t *clut;  uint32_t clut_load, clut_max, clut_base_bytes, cmode;
} psp_tex_raw;
extern int psp_gpu_tex_raw(psp_tex_raw *o);

/* Any-palette fallback (texpack_last_repal): a CLUT8 picture from the pack, dumped with another palette.
   It becomes an index map of the live texture: each HD pixel takes the nearest colour among the indices
   around it in the native texture, compared with the colour that index had in the picture. The map is kept
   per (picture, texture data); painting it with the live palette is cached per palette like idx_gl. */
#define RP_MAPS 24
static struct { int ent; uint32_t data; int w, h; uint8_t *ix; uint64_t use; } g_rpm[RP_MAPS];
#define RP_TEX 48
static struct { int ent; uint32_t data; uint64_t pal; GLuint tex; uint64_t use; } g_rpt[RP_TEX];
static uint64_t g_rp_clock;
static void repal_drop_all(void) {
    for (int i = 0; i < RP_TEX; i++) if (g_rpt[i].tex) { fx_forget(g_rpt[i].tex); glDeleteTextures(1, &g_rpt[i].tex); g_rpt[i].tex = 0; }
    for (int i = 0; i < RP_MAPS; i++) { free(g_rpm[i].ix); g_rpm[i].ix = NULL; }
}
static const uint8_t *repal_map(int ent, uint32_t data, int swz, int *ow, int *oh) {
    int slot = -1;
    for (int i = 0; i < RP_MAPS; i++) {
        if (g_rpm[i].ix && g_rpm[i].ent == ent && g_rpm[i].data == data) { g_rpm[i].use = ++g_rp_clock; *ow = g_rpm[i].w; *oh = g_rpm[i].h; return g_rpm[i].ix; }
        if (slot < 0 && !g_rpm[i].ix) slot = i;
    }
    if (slot < 0) { slot = 0; for (int i = 1; i < RP_MAPS; i++) if (g_rpm[i].use < g_rpm[slot].use) slot = i; }
    psp_tex_raw t;
    if (!psp_gpu_tex_raw(&t) || t.psm != 5 || !t.w || !t.h || t.bufw < t.w) return NULL;
    const int nw = (int)t.w, nh = (int)t.h, bw = (int)t.bufw;
    if (swz && (bw % 16 || nh % 8)) return NULL;
    int W = 0, H = 0;
    uint8_t *hd = texpack_load(ent, &W, &H);
    if (!hd) return NULL;
    if (W < nw || H < nh || W % nw || H % nh) { texpack_free(hd); return NULL; }
    const int sx = W / nw, sy = H / nh;
    uint8_t *nat = (uint8_t *)malloc((size_t)nw * nh), *ix = (uint8_t *)malloc((size_t)W * H);
    double (*sum)[5] = calloc(256, sizeof *sum);
    if (!nat || !ix || !sum) { free(nat); free(ix); free(sum); texpack_free(hd); return NULL; }
    for (int y = 0; y < nh; y++)
        for (int x = 0; x < nw; x++)
            nat[y * nw + x] = swz ? t.data[((y / 8) * (bw / 16) + x / 16) * 128 + (y % 8) * 16 + x % 16] : t.data[y * bw + x];
    for (int y = 0; y < H; y++)   /* the colour each index has in the picture */
        for (int x = 0; x < W; x++) {
            const uint8_t *p = hd + ((size_t)y * W + x) * 4;
            double *a = sum[nat[(y / sy) * nw + x / sx]];
            a[0] += p[0]; a[1] += p[1]; a[2] += p[2]; a[3] += p[3]; a[4] += 1;
        }
    float col[256][4];
    for (int i = 0; i < 256; i++) for (int c = 0; c < 4; c++) col[i][c] = sum[i][4] > 0 ? (float)(sum[i][c] / sum[i][4]) : -1e6f;
    free(sum);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const uint8_t *p = hd + ((size_t)y * W + x) * 4;
            const int cx = x / sx, cy = y / sy;
            float best = 1e30f; uint8_t bi = nat[cy * nw + cx];
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    int xx = cx + dx, yy = cy + dy;
                    xx = xx < 0 ? 0 : xx >= nw ? nw - 1 : xx; yy = yy < 0 ? 0 : yy >= nh ? nh - 1 : yy;
                    const uint8_t i = nat[yy * nw + xx];
                    const float d0 = p[0] - col[i][0], d1 = p[1] - col[i][1], d2 = p[2] - col[i][2], d3 = p[3] - col[i][3];
                    const float d = d0 * d0 + d1 * d1 + d2 * d2 + 0.5f * d3 * d3;
                    if (d < best) { best = d; bi = i; }
                }
            ix[(size_t)y * W + x] = bi;
        }
    free(nat); texpack_free(hd);
    free(g_rpm[slot].ix);
    g_rpm[slot].ent = ent; g_rpm[slot].data = data; g_rpm[slot].w = W; g_rpm[slot].h = H; g_rpm[slot].ix = ix; g_rpm[slot].use = ++g_rp_clock;
    *ow = W; *oh = H;
    return ix;
}
static GLuint repal_gl(int ent, uint32_t data, int swz) {
    uint32_t pal[256];
    psp_gpu_palette256(pal);
    uint64_t ph = 0xCBF29CE484222325ull;
    for (int i = 0; i < 256; i++) ph = (ph ^ pal[i]) * 1099511628211ull;
    int slot = -1;
    for (int i = 0; i < RP_TEX; i++) {
        if (g_rpt[i].tex && g_rpt[i].ent == ent && g_rpt[i].data == data && g_rpt[i].pal == ph) { g_rpt[i].use = ++g_rp_clock; return g_rpt[i].tex; }
        if (slot < 0 && !g_rpt[i].tex) slot = i;
    }
    if (slot < 0) { slot = 0; for (int i = 1; i < RP_TEX; i++) if (g_rpt[i].use < g_rpt[slot].use) slot = i; }
    int w = 0, h = 0;
    const uint8_t *ix = repal_map(ent, data, swz, &w, &h);
    if (!ix) return 0;
    uint32_t *px = (uint32_t *)malloc((size_t)w * h * 4);
    if (!px) return 0;
    for (size_t i = 0, n = (size_t)w * h; i < n; i++) px[i] = pal[ix[i]];
    twin_flush();
    if (g_rpt[slot].tex) {
        const GLuint old = g_rpt[slot].tex;
        for (int k = 0; k < MAX_TEX; k++) if (g_tex[k].used && g_tex[k].rep == old) { g_tex[k].rep = 0; g_tex[k].hash = 0; g_tex[k].check_frame = 0; }
        fx_forget(old); glDeleteTextures(1, &g_rpt[slot].tex);
    }
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    fx_solid(t, px_solid(px, (size_t)w * (size_t)h));
    if (p_glGenerateMipmap) glGenerateMipmap(GL_TEXTURE_2D);
    else glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    free(px);
    g_rpt[slot].ent = ent; g_rpt[slot].data = data; g_rpt[slot].pal = ph; g_rpt[slot].tex = t; g_rpt[slot].use = ++g_rp_clock;
    static int nlog;
    if (nlog++ < 8) fprintf(stderr, "texpack: %s repainted with the live palette (%dx%d)\n", texpack_path(ent), w, h);
    return t;
}

/* HD character sheets (compose.c): the game's body, face and hair textures rebuilt from HD parts,
   painted with the live palette. Keyed by (parts used, sheet data, palette). */
#define CMP_CACHE 48
static struct { uint64_t key; GLuint tex; uint64_t use; } g_cmp[CMP_CACHE];
static uint64_t g_cmp_clock;
static void cmp_drop_all(void) {
    for (int i = 0; i < CMP_CACHE; i++) if (g_cmp[i].tex) { fx_forget(g_cmp[i].tex); glDeleteTextures(1, &g_cmp[i].tex); g_cmp[i].tex = 0; }
}
/* base: the pack's finished picture for this sheet, if any (entry, or -1): it fills what no HD part covers */
/* Face shading (Graphics): on a rebuilt face sheet the painted shading is deepened (each colour's ratio to the
   plain skin colour raised to a power, so it follows whatever skin colour the player chose) and the baked shape
   shading (compose_face_shade) is multiplied in, leaning warm like painted skin shadow. */
static int g_face_shade = 80;
void gl_ge_set_face_shading(int pct) {
    pct = pct < 0 ? 0 : pct > 100 ? 100 : pct;
    if (pct != g_face_shade) { g_face_shade = pct; gl_ge_textures_changed(); }
}
static void face_shade_px(uint32_t *px, const uint8_t *ix, const uint8_t *fs, size_t n, const uint32_t *pal) {
    size_t hist[256] = { 0 };
    for (size_t i = 0; i < n; i++) if (fs[i]) hist[ix[i]]++;
    /* the plain skin colour = the middle one by brightness of the face's pixels. (Not the most common colour: on a
       face with no flat area that can be a highlight, and the whole face then went dark.) */
    int ord[256], mode = 0;
    float lum[256];
    size_t total = 0, run = 0;
    for (int i = 0; i < 256; i++) {
        lum[i] = 0.30f * (float)(pal[i] & 255u) + 0.59f * (float)((pal[i] >> 8) & 255u) + 0.11f * (float)((pal[i] >> 16) & 255u);
        total += hist[i];
        int j = i;
        for (; j > 0 && lum[ord[j - 1]] > lum[i]; j--) ord[j] = ord[j - 1];
        ord[j] = i;
    }
    if (!total) return;
    for (int i = 0; i < 256; i++) { run += hist[ord[i]]; if (run * 2 >= total) { mode = ord[i]; break; } }
    /* 100% here is half of the first version's range: the user found anything above that too much */
    const float k = 1.0f + 0.9f * (float)g_face_shade * 0.01f, t = 0.7f * (float)g_face_shade * 0.01f;
    uint32_t dp[256];
    for (int i = 0; i < 256; i++) {
        /* only shading of the skin itself is deepened: a colour of another hue (make-up, tattoos, brows) keeps its
           strength, and anything lighter than the plain skin stays as it is */
        float r[3], lo = 1e9f, hi = 0.0f, mean = 0.0f;
        for (int c = 0; c < 3; c++) {
            const float b = (float)((pal[mode] >> (8 * c)) & 255u);
            r[c] = (float)((pal[i] >> (8 * c)) & 255u) / (b < 1.0f ? 1.0f : b);
            lo = r[c] < lo ? r[c] : lo; hi = r[c] > hi ? r[c] : hi; mean += r[c] * (1.0f / 3.0f);
        }
        float wgt = 1.0f - ((hi - lo) / (mean < 0.05f ? 0.05f : mean) - 0.15f) / 0.35f;
        wgt = wgt < 0.0f ? 0.0f : wgt > 1.0f ? 1.0f : wgt;
        const float ke = 1.0f + (k - 1.0f) * wgt;
        uint32_t o = pal[i] & 0xFF000000u;
        for (int c = 0; c < 3; c++) {
            const float b = (float)((pal[mode] >> (8 * c)) & 255u);
            const float q = r[c] >= 1.0f ? (float)((pal[i] >> (8 * c)) & 255u) : b * powf(r[c] < 0.05f ? 0.05f : r[c], ke);
            o |= (uint32_t)(q > 255.0f ? 255.0f : q) << (8 * c);
        }
        dp[i] = o;
    }
    for (size_t i = 0; i < n; i++) {
        if (!fs[i]) continue;
        const uint32_t c = dp[ix[i]];
        /* shape shadow on skin is warm, not grey: red is taken down least, blue most */
        float d = t * (1.0f - (float)fs[i] * (1.0f / 255.0f));
        d = d > 0.7f ? 0.7f : d;
        const float mr = 1.0f - 0.80f * d, mg = 1.0f - 1.05f * d, mb = 1.0f - 1.22f * d;
        const uint32_t r = (uint32_t)((float)(c & 255u) * mr), g = (uint32_t)((float)((c >> 8) & 255u) * mg), b = (uint32_t)((float)((c >> 16) & 255u) * (mb < 0.0f ? 0.0f : mb));
        px[i] = (c & 0xFF000000u) | b << 16 | g << 8 | r;
    }
    static int once;
    if (!once) { once = 1; fprintf(stderr, "compose: face shading applied (strength %d%%)\n", g_face_shade); }
}

static GLuint compose_gl(const psp_gpu_state *st, uint32_t data_hash, int base) {
    uint64_t sig = 0;
    uint8_t *mask = NULL;
    if (texpack_dumping()) { extern void compose_dump_parts(uint32_t, const uint32_t *); uint32_t dp[256]; psp_gpu_palette256(dp); compose_dump_parts(st->tex_addr, dp); }
    uint8_t *ix = compose_build(st->tex_addr, (int)st->tex_w, (int)st->tex_h, &mask, &sig);
    if (!ix) return 0;
    if (base >= 0 && texpack_is_index(base)) base = -1;
    sig = (sig ^ (uint64_t)(base + 1)) * 1099511628211ull;
    uint32_t pal[256];
    psp_gpu_palette256(pal);
    uint64_t key = sig ^ ((uint64_t)data_hash << 17);
    key = (key ^ (uint64_t)g_face_shade) * 1099511628211ull;
    for (int i = 0; i < 256; i++) key = (key ^ pal[i]) * 1099511628211ull;
    int slot = -1;
    for (int i = 0; i < CMP_CACHE; i++) {
        if (g_cmp[i].tex && g_cmp[i].key == key) { g_cmp[i].use = ++g_cmp_clock; free(ix); free(mask); return g_cmp[i].tex; }
        if (slot < 0 && !g_cmp[i].tex) slot = i;
    }
    if (slot < 0) { slot = 0; for (int i = 1; i < CMP_CACHE; i++) if (g_cmp[i].use < g_cmp[slot].use) slot = i; }
    const int w = (int)st->tex_w * 4, h = (int)st->tex_h * 4;
    uint32_t *px = (uint32_t *)malloc((size_t)w * h * 4);
    if (!px) { free(ix); free(mask); return 0; }
    int bw = 0, bh = 0;
    uint8_t *bp = base >= 0 ? texpack_load(base, &bw, &bh) : NULL;
    if (bp && (bw != w || bh != h)) { texpack_free(bp); bp = NULL; }
    for (size_t i = 0, n = (size_t)w * h; i < n; i++) px[i] = bp && !mask[i] ? ((const uint32_t *)bp)[i] : pal[ix[i]];
    if (g_face_shade > 0) {
        extern uint8_t *compose_face_shade(uint32_t, int, int);
        uint8_t *fs = compose_face_shade(st->tex_addr, (int)st->tex_w, (int)st->tex_h);
        if (fs) { face_shade_px(px, ix, fs, (size_t)w * h, pal); free(fs); }
    }
    if (bp) texpack_free(bp);
    free(ix); free(mask);
    twin_flush();
    if (g_cmp[slot].tex) {
        const GLuint old = g_cmp[slot].tex;
        for (int k = 0; k < MAX_TEX; k++) if (g_tex[k].used && g_tex[k].rep == old) { g_tex[k].rep = 0; g_tex[k].hash = 0; g_tex[k].check_frame = 0; }
        fx_forget(old); glDeleteTextures(1, &g_cmp[slot].tex);
    }
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    fx_solid(t, px_solid(px, (size_t)w * (size_t)h));
    if (p_glGenerateMipmap) glGenerateMipmap(GL_TEXTURE_2D);
    else glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    free(px);
    g_cmp[slot].key = key; g_cmp[slot].tex = t; g_cmp[slot].use = ++g_cmp_clock;
    static int logged;
    if (logged++ < 8) fprintf(stderr, "compose: HD sheet for 0x%08X %ux%u built\n", st->tex_addr, st->tex_w, st->tex_h);
    return t;
}

static volatile int g_tex_relook;
static uint64_t n_font_hd, n_font_ns;
/* the HD UI or HD text setting changed: every texture is looked up again on its next use */
void gl_ge_textures_changed(void) { g_tex_relook = 1; }
/* reload_tex trigger: drop every loaded replacement image and re-read the pack, so edited or newly added
   PNGs show without restarting the game (done on the GL thread, in tex_get) */
static volatile int g_pack_reload;
void gl_ge_reload_pack(void) { g_pack_reload = 1; }
static void pack_reload_now(void) {
    twin_flush();
    texfetch_reset();
    pu_drop();
    for (int k = 0; k < MAX_TEX; k++) if (g_tex[k].used) { if (g_tex[k].rep && g_tex[k].rep != g_tex[k].hd) g_tex[k].rep = 0; g_tex[k].hash = ~0ull; g_tex[k].check_frame = 0; g_tex[k].wait = 0; }
    if (g_pack_gl) {
        for (int i = 0; i < g_pack_n; i++) if (g_pack_gl[i]) { fx_forget(g_pack_gl[i]); glDeleteTextures(1, &g_pack_gl[i]); }
        free(g_pack_gl); free(g_pack_bad); free(g_pack_use); free(g_pack_bytes); free(g_pack_drawn); free(g_pack_since); free(g_pack_want);
        g_pack_drawn = NULL; g_pack_since = NULL; g_pack_want = NULL; g_pack_nwant = 0;
        g_pack_gl = NULL; g_pack_bad = NULL; g_pack_use = NULL; g_pack_bytes = NULL;
    }
    idx_drop_all();
    repal_drop_all();
    cmp_drop_all();
    compose_pack_reloaded();
    g_pack_total = 0; g_pack_n = 0;
    const int n = texpack_reload();
    texfetch_resume();
    fprintf(stderr, "texpack: reloaded (%d keys, %d images)\n", n, texpack_count());
}

void (*gl_ge_on_sheet)(const uint32_t *px);   /* the text keyboard looks for the emoticons (ui_sheet_seen) */
static tex_entry *tex_get_inner(const psp_gpu_state *st);
static tex_entry *eyepatch_tex(const psp_gpu_state *st) {   /* the eyepatch's own picture (eyepatch.c): not in the game's memory */
    static tex_entry e;
    static uint64_t have;
    int w = 0, h = 0;
    const uint8_t *px = eyepatch_art(st->tex_key, &w, &h);
    if (!px) return NULL;
    if (e.tex && ((int)e.w != w || (int)e.h != h)) { twin_flush(); fx_forget(e.tex); glDeleteTextures(1, &e.tex); e.tex = 0; }
    if (!e.tex) { e.tex = new_texture((uint32_t)w, (uint32_t)h); e.w = (uint32_t)w; e.h = (uint32_t)h; e.used = 1; have = 0; }
    if (have != st->tex_key) {
        have = st->tex_key;
        twin_flush();
        glBindTexture(GL_TEXTURE_2D, e.tex);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
    }
    e.key = st->tex_key;
    return &e;
}
/* a cached entry is drawn again: its pack image is in use */
static void pack_touch(const tex_entry *e, uint64_t f) {
    if (!e->pent || !e->rep || e->pent > g_pack_n || !g_pack_gl || g_pack_gl[e->pent - 1] != e->rep) return;
    g_pack_drawn[e->pent - 1] = f + 1; g_pack_use[e->pent - 1] = ++g_pack_clock;
}
static tex_entry *tex_get(const psp_gpu_state *st) {
    tex_entry *e = (st->tex_key & ~0xFFull) == EYEPATCH_TEX_KEY ? eyepatch_tex(st) : tex_get_inner(st);
    if (e && e->charsel) g_charsel_frame = frame_no();
    g_tex_stars = e && e->dhash == TERMINAL_STARS && st->tex_w == 512 && st->tex_h == 256;
    g_tex_hair = e && e->hair;
    g_tex_line = e && e->line;
    return e;
}
static tex_entry *tex_get_inner(const psp_gpu_state *st) {
    if (g_pack_reload) { g_pack_reload = 0; pack_reload_now(); }
    pack_pump();
    if (g_tex_relook) {
        g_tex_relook = 0;
        for (int i = 0; i < MAX_TEX; i++) if (g_tex[i].used) { g_tex[i].hash = ~0ull; g_tex[i].check_frame = 0; }
    }
    if (g_tex_source) {
        tex_entry *r = tex_replacement(st);
        if (r) return r;
    }
    tex_entry *e = tex_find(st->tex_key);
    uint64_t f = frame_no();
    const int refont = e && e->texty && font_hd_on() && e->fgen != font_hd_gen();
    if (e && e->check_frame == f && !refont) { e->last_use = ++g_use; return e; }
    uint64_t h = psp_gpu_texture_hash();
    if (e && e->hash == h && !refont && !(e->wait && pack_waited(e->wait - 1, f))) { e->check_frame = f; e->last_use = ++g_use; pack_touch(e, f); return e; }
    if (!e) {
        for (int i = 0; i < MAX_TEX && !e; i++) if (!g_tex[i].used) e = &g_tex[i];
        if (!e) {
            e = &g_tex[0];
            for (int i = 1; i < MAX_TEX; i++) if (g_tex[i].last_use < e->last_use) e = &g_tex[i];
        }
        const int evicted = e->used;
        if (e->used && (e->w != st->tex_w || e->h != st->tex_h)) { twin_flush(); { fx_forget(e->tex); glDeleteTextures(1, &e->tex); } e->tex = 0; }
        if (!e->tex) e->tex = new_texture(st->tex_w, st->tex_h);
        e->key = st->tex_key; e->w = st->tex_w; e->h = st->tex_h; e->used = 1; e->texty = 0;
        if (evicted) tex_index_rebuild(); else tex_index_add((int)(e - g_tex));
    }
    e->rep = 0; e->pent = 0; e->wait = 0;
    const int from_vram = (st->tex_addr & 0x0F000000u) == 0x04000000u;   /* rendered pictures: never dumped */
    int dump = 0;
    if (texpack_loaded() || (texpack_dumping() && !from_vram)) {
        const int ent = texpack_find_current();
        e->charsel = texpack_last_data == CHARSEL_BACKDROP;
        e->dhash = texpack_last_data;
        { extern int compose_sheet_has(uint32_t, int (*)(uint32_t)); e->hair = !from_vram && (hair_is(e->dhash) || (st->tex_psm == 5 && compose_sheet_has(st->tex_addr, hair_is))); }
        e->line = !from_vram && line_is(e->dhash);
        dump = ent < 0 && !from_vram && texpack_dumping();
        /* CLUT8 character sheets: built from HD parts (compose.c), ahead of a finished picture from the pack
           (those bake in old eyes and soft hair); the finished picture still fills what no HD part covers */
        GLuint r = !from_vram && st->tex_psm == 5 ? compose_gl(st, texpack_last_data, ent) : 0;
        if (!r) r = texpack_is_index(ent) ? idx_gl(ent) : texpack_last_repal && !from_vram ? repal_gl(ent, texpack_last_data, st->tex_swz) : pack_gl(ent, st->through);
        if (r) {
            e->rep = r;
            e->pent = ent >= 0 && g_pack_gl && ent < g_pack_n && g_pack_gl[ent] == r ? ent + 1 : 0;
            e->hash = h; e->check_frame = f; e->last_use = ++g_use;
            n_tex_hd++;
            return e;
        }
        if (ent >= 0 && g_pack_want && ent < g_pack_n && g_pack_want[ent]) e->wait = ent + 1;
    }
    uint32_t *px = (uint32_t *)malloc((size_t)st->tex_w * st->tex_h * 4);
    if (!px) return NULL;
    twin_flush();
    const uint64_t rb0 = n_readbacks, dt0 = ring_now();
    psp_gpu_decode_texture(px);
    if (dump) texpack_dump_current(px, (int)st->tex_w, (int)st->tex_h);
    if (btn_active() && !from_vram && btn_sheet_size((int)st->tex_w, (int)st->tex_h)) btn_patch_sheet(texpack_hash_current(), (uint8_t *)px, (int)st->tex_w, (int)st->tex_h, 0);
    if (gl_ge_on_sheet && st->tex_w == 256 && st->tex_h == 512) gl_ge_on_sheet(px);
    if ((st->tex_addr & 0x0F000000u) == 0x04000000u) {
        /* a texture decoded from VRAM on the CPU: if it overlaps a render target, every change
           of that target costs a full GPU sync. Log the first few to find such textures. */
        static int logged;
        if (logged < 24 || n_readbacks != rb0) {
            if (logged < 24) {
                const uint32_t toff = vram_off(st->tex_addr);
                int ri = -1;
                for (int i = 0; i < MAX_RT && ri < 0; i++)
                    if (g_rt[i].used && overlaps(toff, toff + st->tex_bufw * st->tex_h * 4u, g_rt[i].off, rt_end(&g_rt[i]))) ri = i;
                fprintf(stderr, "gl: VRAM texture decoded on the CPU: 0x%08X psm %d %ux%u bufw %u swz %d; %s rt %d fmt %d off 0x%06X stride %u %ux%u; %llu readbacks, %.2f ms\n",
                        st->tex_addr, st->tex_psm, st->tex_w, st->tex_h, st->tex_bufw, st->tex_swz,
                        ri >= 0 ? "overlaps" : "no", ri, ri >= 0 ? g_rt[ri].fmt : -1, ri >= 0 ? g_rt[ri].off : 0,
                        ri >= 0 ? g_rt[ri].stride : 0, ri >= 0 ? g_rt[ri].w : 0, ri >= 0 ? g_rt[ri].h : 0,
                        (unsigned long long)(n_readbacks - rb0), (double)(ring_now() - dt0) / 1e6);
                logged++;
            }
        }
    }
    glBindTexture(GL_TEXTURE_2D, e->tex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (GLsizei)st->tex_w, (GLsizei)st->tex_h, GL_RGBA, GL_UNSIGNED_BYTE, px);
    fx_solid(e->tex, px_solid(px, (size_t)st->tex_w * st->tex_h));
    {
        static int nlog;
        if (font_hd_on() && nlog < 60 && st->tex_w >= 256 && st->tex_h >= 128) {
            nlog++;
            fprintf(stderr, "font: big texture 0x%08X %ux%u psm %d bufw %u swz %d\n", st->tex_addr, st->tex_w, st->tex_h, st->tex_psm, st->tex_bufw, st->tex_swz);
        }
    }
    if (font_hd_on() && (st->tex_psm == 4 || st->tex_psm == 5)) {   /* paletted: never a render target, VRAM copies included */
        const uint64_t ft0 = ring_now();
        e->fgen = font_hd_gen();
        int rc[4];
        uint32_t base, ser;
        uint32_t *hd = font_hd_compose(st->tex_addr, (int)st->tex_w, (int)st->tex_h, (int)st->tex_bufw, st->tex_psm, st->tex_swz, px, &e->texty,
                                       rc, &base, &ser);
        n_font_ns += ring_now() - ft0;
        if (hd) {
            const uint32_t w4 = st->tex_w * FONT_HD_SCALE, h4 = st->tex_h * FONT_HD_SCALE;
            int fresh = 0;
            if (!e->hd || e->hdw != w4 || e->hdh != h4) {
                if (e->hd) { fx_forget(e->hd); glDeleteTextures(1, &e->hd); }
                glGenTextures(1, &e->hd);
                fx_solid(e->hd, 0);
                glBindTexture(GL_TEXTURE_2D, e->hd);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)w4, (GLsizei)h4, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
                e->hdw = w4; e->hdh = h4;
                fresh = 1;
            }
            if (fresh || !base || e->hdser != base) { rc[0] = 0; rc[1] = 0; rc[2] = (int)w4; rc[3] = (int)h4; }
            if (rc[2] > 0 && rc[3] > 0) {
                glBindTexture(GL_TEXTURE_2D, e->hd);
                glPixelStorei(GL_UNPACK_ROW_LENGTH, (GLint)w4);
                glTexSubImage2D(GL_TEXTURE_2D, 0, rc[0], rc[1], rc[2], rc[3], GL_RGBA, GL_UNSIGNED_BYTE, hd + (size_t)rc[1] * w4 + (size_t)rc[0]);
                glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
            }
            e->hdser = ser;
            e->rep = e->hd;
            n_font_hd++;
        }
    }
    free(px);
    e->hash = h; e->check_frame = f; e->last_use = ++g_use;
    n_tex_decodes++;
    {
        FILE *tr = trace_out();
        if (tr) fprintf(tr, "  gl: TEXTURE decoded 0x%08X psm %d %ux%u\n", st->tex_addr, st->tex_psm, st->tex_w, st->tex_h);
    }
    return e;
}

static GLenum map_factor(int f, int is_src, uint32_t fix, uint32_t *blend_factor, int *approx) {
    switch (f) {
    case 0:  return is_src ? GL_DST_COLOR : GL_SRC_COLOR;
    case 1:  return is_src ? GL_ONE_MINUS_DST_COLOR : GL_ONE_MINUS_SRC_COLOR;
    case 2:  return GL_SRC_ALPHA;
    case 3:  return GL_ONE_MINUS_SRC_ALPHA;
    case 4:  return GL_DST_ALPHA;
    case 5:  return GL_ONE_MINUS_DST_ALPHA;
    case 6:  *approx = 1; return GL_SRC_ALPHA;
    case 7:  *approx = 1; return GL_ONE_MINUS_SRC_ALPHA;
    case 8:  *approx = 1; return GL_DST_ALPHA;
    case 9:  *approx = 1; return GL_ONE_MINUS_DST_ALPHA;
    default:
        if (fix == 0xFFFFFF) return GL_ONE;
        if (fix == 0) return GL_ZERO;
        if (*blend_factor == 0xFFFFFFFFu || *blend_factor == fix) { *blend_factor = fix; return GL_CONSTANT_COLOR; }
        if (*blend_factor == (~fix & 0xFFFFFF)) return GL_ONE_MINUS_CONSTANT_COLOR;
        *approx = 1;
        return GL_CONSTANT_COLOR;
    }
}

static void apply_blend(const psp_gpu_state *st, int *approx) {
    GLboolean wr = 0, wg = 0, wb = 0, wa = 0;
    if (st->clear) {
        if (st->clear_which & 1) wr = wg = wb = 1;
        if (st->clear_which & 2) wa = 1;
    } else {
        GLboolean *w[3] = { &wr, &wg, &wb };
        for (int ch = 0; ch < 3; ch++) {
            uint32_t m = (st->mask_rgb >> (ch * 8)) & 0xFF;
            if (m != 0xFF) *w[ch] = 1;
            if (m != 0 && m != 0xFF) *approx = 1;
        }
        if (st->mask_a != 0xFF) wa = 1;
        if (st->mask_a != 0 && st->mask_a != 0xFF) *approx = 1;
    }
    if (st->fb_fmt == 0) wa = 0;
    glColorMask(wr, wg, wb, wa);
    uint32_t bf = 0xFFFFFFFFu;
    if (st->blend && !st->clear) {
        const GLenum s = map_factor(st->bsrc, 1, st->fixa, &bf, approx);
        const GLenum d = map_factor(st->bdst, 0, st->fixb, &bf, approx);
        static const GLenum OPS[6] = { GL_FUNC_ADD, GL_FUNC_SUBTRACT, GL_FUNC_REVERSE_SUBTRACT, GL_MIN, GL_MAX, GL_MAX };
        if (st->beq >= 5) *approx = 1;
        glEnable(GL_BLEND);
        glBlendFuncSeparate(s, d, GL_ONE, GL_ZERO);
        glBlendEquationSeparate(OPS[st->beq < 6 ? st->beq : 0], GL_FUNC_ADD);
    } else glDisable(GL_BLEND);
    if (bf == 0xFFFFFFFFu) bf = 0;
    glBlendColor((float)(bf & 0xFF) / 255.0f, (float)((bf >> 8) & 0xFF) / 255.0f, (float)((bf >> 16) & 0xFF) / 255.0f, 1.0f);
}

static void apply_depth(const psp_gpu_state *st, int have_depth) {
    static const GLenum F[8] = { GL_NEVER, GL_ALWAYS, GL_EQUAL, GL_NOTEQUAL, GL_LESS, GL_LEQUAL, GL_GREATER, GL_GEQUAL };
    int enable, write;
    GLenum fn;
    if (st->clear) { enable = (st->clear_which & 4) != 0; write = 1; fn = GL_ALWAYS; }
    else { enable = st->ztest; write = st->zwrite; fn = F[st->zfunc & 7]; }
    if (!have_depth) enable = 0;
    if (enable) { glEnable(GL_DEPTH_TEST); glDepthFunc(fn); glDepthMask(write ? GL_TRUE : GL_FALSE); }
    else { glDisable(GL_DEPTH_TEST); glDepthMask(GL_FALSE); }
}

/* Graphics settings (menu GRAPHICS): texture filter override, anisotropic filtering, FXAA. */
static int g_tex_filter;      /* 0 = as the game asks, 1 = always smooth, 2 = always sharp */
static int g_aniso = 1;       /* 1 = off, else 2 / 4 / 8 / 16 */
static int g_fxaa;
static float g_aniso_max = -1.0f;

static volatile int g_samp_dirty;   /* set from the UI thread; samplers are rebuilt on the render thread */
static int g_blit_tw, g_blit_th;     /* size of the texture the next present draws, for FXAA */
void gl_ge_set_tex_filter(int mode) { g_tex_filter = mode < 0 || mode > 2 ? 0 : mode; g_samp_dirty = 1; }
void gl_ge_set_aniso(int n) { g_aniso = n < 1 ? 1 : n > 16 ? 16 : n; g_samp_dirty = 1; }
void gl_ge_set_fxaa(int on) { g_fxaa = on != 0; }
int  gl_ge_aniso_max(void) {
    if (g_aniso_max < 0) {
        const char *ext = (const char *)glGetString(0x1F03 /* GL_EXTENSIONS */);
        g_aniso_max = 1.0f;
        if (ext && strstr(ext, "texture_filter_anisotropic")) glGetFloatv(0x84FF /* MAX_TEXTURE_MAX_ANISOTROPY */, &g_aniso_max);
    }
    return (int)g_aniso_max;
}

static GLuint sampler(int linear, int cu, int cv) {
    if (g_samp_dirty) {
        g_samp_dirty = 0;
        for (int k = 0; k < 16; k++) if (g_samp[k]) { glDeleteSamplers(1, &g_samp[k]); g_samp[k] = 0; }
    }
    if (g_tex_filter == 1) linear = 1;
    else if (g_tex_filter == 2) linear = 0;
    const int mip = g_samp_mip == 1 && p_glGenerateMipmap;
    if (g_samp_mip) linear = 1;   /* HD textures and movies are always filtered */
    const int k = (linear ? 1 : 0) | (cu ? 2 : 0) | (cv ? 4 : 0) | (mip ? 8 : 0);
    if (!g_samp[k]) {
        glGenSamplers(1, &g_samp[k]);
        glSamplerParameteri(g_samp[k], GL_TEXTURE_MIN_FILTER, mip ? GL_LINEAR_MIPMAP_LINEAR : linear ? GL_LINEAR : GL_NEAREST);
        glSamplerParameteri(g_samp[k], GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
        if (linear && g_aniso > 1) {
            const int mx = gl_ge_aniso_max();
            if (mx > 1) glSamplerParameterf(g_samp[k], 0x84FE /* TEXTURE_MAX_ANISOTROPY */, (float)(g_aniso < mx ? g_aniso : mx));
        }
        glSamplerParameteri(g_samp[k], GL_TEXTURE_WRAP_S, cu ? GL_CLAMP_TO_EDGE : GL_REPEAT);
        glSamplerParameteri(g_samp[k], GL_TEXTURE_WRAP_T, cv ? GL_CLAMP_TO_EDGE : GL_REPEAT);
    }
    return g_samp[k];
}

static int rt_resolve_copy(rt_entry *r);
static int xfer_enabled(void);
static int g_tex_self;

static GLuint scratch_copy(const rt_entry *t, uint32_t y0, uint32_t y1) {
    if (!g_scratch || g_scratch_w != t->sw || g_scratch_h != t->sh) {
        if (g_scratch_fbo) glDeleteFramebuffers(1, &g_scratch_fbo);
        if (g_scratch) { fx_forget(g_scratch); glDeleteTextures(1, &g_scratch); }
        g_scratch = new_texture(t->sw, t->sh);
        g_scratch_fbo = new_fbo(g_scratch);
        g_scratch_w = t->sw; g_scratch_h = t->sh;
    }
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, t->fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_scratch_fbo);
    if (y1 > t->h) y1 = t->h;
    if (y0 >= y1) { y0 = 0; y1 = t->h; }
    glBlitFramebuffer(0, rs_px(y0), (GLint)t->sw, rs_px(y1), 0, rs_px(y0), (GLint)t->sw, rs_px(y1), GL_COLOR_BUFFER_BIT, GL_NEAREST);
    return g_scratch;
}

static GLuint g_scratch2[IP_K], g_scratch2_fbo[IP_K];
static uint32_t g_scratch2_w[IP_K], g_scratch2_h[IP_K];
static GLuint scratch_copy2(rt_entry *t, int k, uint32_t y0, uint32_t y1) {
    if (!twin_get(t)) return 0;
    twin_flush();
    if (!g_scratch2[k] || g_scratch2_w[k] != t->sw || g_scratch2_h[k] != t->sh) {
        if (g_scratch2_fbo[k]) glDeleteFramebuffers(1, &g_scratch2_fbo[k]);
        if (g_scratch2[k]) { fx_forget(g_scratch2[k]); glDeleteTextures(1, &g_scratch2[k]); }
        g_scratch2[k] = new_texture(t->sw, t->sh);
        g_scratch2_fbo[k] = new_fbo(g_scratch2[k]);
        g_scratch2_w[k] = t->sw; g_scratch2_h[k] = t->sh;
    }
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, t->fbo2[k]);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_scratch2_fbo[k]);
    if (y1 > t->h) y1 = t->h;
    if (y0 >= y1) { y0 = 0; y1 = t->h; }
    glBlitFramebuffer(0, rs_px(y0), (GLint)t->sw, rs_px(y1), 0, rs_px(y0), (GLint)t->sw, rs_px(y1), GL_COLOR_BUFFER_BIT, GL_NEAREST);
    return g_scratch2[k];
}

static void view2_target(rt_entry *r, rt_entry *target, uint32_t y0, uint32_t y1) {
    for (int k = 0; k < g_ip; k++)
        g_view2[k] = r != target ? (twin_get(r) ? r->tex2[k] : r->tex) : scratch_copy2(r, k, y0, y1);
}

static GLuint texture_view_real(const psp_gpu_state *st, rt_entry *target, float scale[2]);
static GLuint texture_view(const psp_gpu_state *st, rt_entry *target, float scale[2]) {
    for (int k = 0; k < IP_K; k++) g_view2[k] = 0;
    const GLuint tex = texture_view_real(st, target, scale);
    if (!g_ip || !tex) return tex;
    for (int k = 0; k < g_ip; k++) if (!g_view2[k]) g_view2[k] = tex;
    return tex;
}

/* HD movie frames: the game's movie picture buffer is drawn from an upscaled MP4 instead */
static int (*g_movie_frame)(uint32_t addr, int *w, int *h, const uint8_t **px, int *fw, int *fh);
static void (*g_movie_release)(void);
static GLuint g_movie_tex;
static int g_movie_tw, g_movie_th;
static uint64_t n_movie_frames;
void gl_ge_set_movie_source(int (*frame)(uint32_t, int *, int *, const uint8_t **, int *, int *), void (*release)(void)) {
    g_movie_frame = frame;
    g_movie_release = release;
}
static GLuint movie_texture(const psp_gpu_state *st) {
    int pw, ph, fw = 0, fh = 0;
    const uint8_t *px = NULL;
    if (!g_movie_frame || !g_movie_frame(st->tex_addr, &pw, &ph, &px, &fw, &fh)) return 0;
    if (px) {
        /* the picture covers pw x ph of the game's tex_w x tex_h texture: keep that proportion */
        const int tw = (int)(((int64_t)fw * st->tex_w + pw - 1) / pw), th = (int)(((int64_t)fh * st->tex_h + ph - 1) / ph);
        twin_flush();
        if (!g_movie_tex || tw != g_movie_tw || th != g_movie_th) {
            if (g_movie_tex) { fx_forget(g_movie_tex); glDeleteTextures(1, &g_movie_tex); }
            glGenTextures(1, &g_movie_tex);
            glBindTexture(GL_TEXTURE_2D, g_movie_tex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, tw, th, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            g_movie_tw = tw; g_movie_th = th;
        }
        glBindTexture(GL_TEXTURE_2D, g_movie_tex);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, fw, fh, GL_RGBA, GL_UNSIGNED_BYTE, px);
        g_movie_release();
        n_movie_frames++;
    }
    return g_movie_tex;
}

static GLuint texture_view_real(const psp_gpu_state *st, rt_entry *target, float scale[2]) {
    g_tex_rep = 0;
    g_tex_boost = 0.0f;
    g_tex_recol = 0;
    {
        const GLuint mt = movie_texture(st);
        if (mt) {
            scale[0] = 1.0f / (float)st->tex_w;
            scale[1] = 1.0f / (float)st->tex_h;
            g_tex_rep = 2;   /* filtered, no mipmaps */
            return mt;
        }
    }
    const uint32_t toff = vram_off(st->tex_addr);
    const int in_vram = (st->tex_addr & 0x0F000000u) == 0x04000000u;
    if (in_vram) {
        static const int tbpp[11] = { 16, 16, 16, 32, 4, 8, 16, 32, 4, 8, 8 };
        uint32_t tend = toff + st->tex_bufw * st->tex_h * (uint32_t)tbpp[st->tex_psm > 10 ? 3 : st->tex_psm] / 8;
        if (xfer_enabled() && st->tex_psm <= 3 && !st->tex_swz) {
            rt_entry *r = rt_find(toff, st->tex_bufw, st->tex_psm);
            if (r && tend <= rt_end(r) && rt_resolve_copy(r)) {
                n_rt_tex++;
                scale[0] = 1.0f / (float)r->w;
                scale[1] = 1.0f / (float)r->h;
                if (r == target) g_tex_self = 1;
                const uint32_t y0 = (toff - r->off) / rt_rowbytes(r), y1 = (tend - r->off + rt_rowbytes(r) - 1) / rt_rowbytes(r);
                if (g_ip) view2_target(r, target, y0, y1);
                return r != target ? r->tex : scratch_copy(r, y0, y1);
            }
        }
        for (int i = 0; i < MAX_RT; i++) {
            rt_entry *t = &g_rt[i];
            if (!t->used || !overlaps(toff, tend, t->off, rt_end(t))) continue;
            const int same_fmt = st->tex_psm <= 3 && st->tex_psm == t->fmt && !st->tex_swz;
            if (t->dirty && t->off == toff && st->tex_bufw == t->stride && same_fmt) {
                n_rt_tex++;
                scale[0] = 1.0f / (float)t->w;
                scale[1] = 1.0f / (float)t->h;
                if (t == target) g_tex_self = 1;
                const uint32_t y1 = (tend - t->off + rt_rowbytes(t) - 1) / rt_rowbytes(t);
                if (g_ip) view2_target(t, target, 0, y1);
                return t != target ? t->tex : scratch_copy(t, 0, y1);
            }
            if (t->dirty && overlaps(toff, tend, row_addr(t, t->dy0), row_addr(t, t->dy1))) { g_rb_reason = 3; rt_readback(t); }
        }
    }
    tex_entry *e = tex_get(st);
    scale[0] = 1.0f / (float)st->tex_w;
    scale[1] = 1.0f / (float)st->tex_h;
    g_tex_dh = e ? e->dhash : 0;
    g_tex_boost = e ? texpack_boost(e->dhash) : 0.0f;
    g_tex_recol = e ? texpack_recolour(e->dhash) : 0;
    {
        const GLuint tn = e ? (e->rep ? e->rep : e->tex) : 0;
        if (tn && tn < FX_TEX_N) { g_fx_recol[tn] = g_tex_recol; g_fx_boost[tn] = (uint16_t)(g_tex_boost * 100.0f); texpack_tintmap(e->dhash, g_fx_map[tn]); }
    }
    g_tex_rep = e && e->rep ? (e->rep == e->hd ? 2 : 1) : 0;   /* 2: filtered, no mipmaps */
    return e ? (e->rep ? e->rep : e->tex) : 0;
}

static int g_clear_all;   /* the draw being set up clears the depth of the whole picture */
static uint64_t g_trace_flip = (uint64_t)-1;
static int trace_on(void) {
    static int init;
    if (!init) { const char *e = getenv("PSP2I_DRAW_TRACE"); if (e) g_trace_flip = strtoull(e, NULL, 0); init = 1; }
    return frame_no() == g_trace_flip;
}

static uint64_t n_xfer;

static int xfer_enabled(void) {
    static int on = -1;
    if (on < 0) { const char *e = getenv("PSP2I_XFER"); on = !(e && e[0] == '0'); }
    return on && g_xprog;
}

static uint32_t rt_rowbytes(const rt_entry *t) { return t->stride * (uint32_t)bpp_of(t->fmt); }

static int xfer_rows(const rt_entry *o, const rt_entry *t, uint32_t *r0, uint32_t *r1) {
    const uint32_t ro = rt_rowbytes(o), oe = o->off + o->h * ro;
    const uint32_t lo = o->off > t->off ? o->off : t->off, e = rt_end(t), hi = oe < e ? oe : e;
    *r0 = *r1 = 0;
    if (lo >= hi) return 1;
    uint32_t a = (lo - o->off) / ro, b = (hi - o->off + ro - 1) / ro;
    if (b > o->h) b = o->h;
    if ((lo - o->off) % ro && row_dirty(o, a)) return 0;
    if ((hi - o->off) % ro && row_dirty(o, b - 1)) return 0;
    if ((lo - o->off) % ro) a++;
    if ((hi - o->off) % ro) b--;
    if (((row_addr(o, a) - t->off) % (uint32_t)bpp_of(t->fmt))) return 0;
    *r0 = a; *r1 = b > a ? b : a;
    return 1;
}

static void rt_xfer(rt_entry *t, rt_entry *o, uint32_t a, uint32_t b, int own) {
    t->wstamp = ++g_use;
    const uint32_t i0 = row_addr(o, a), i1 = row_addr(o, b);
    if (i0 >= i1) return;
    const uint32_t rt = rt_rowbytes(t);
    uint32_t y0 = (i0 - t->off) / rt, y1 = (i1 - t->off + rt - 1) / rt;
    if (y1 > t->h) y1 = t->h;
    const int64_t dofs = (int64_t)o->off - (int64_t)t->off;
    if (g_rs != 1.0f && o->fmt == t->fmt && o->stride == t->stride && dofs % (int64_t)rt == 0 && y0 < y1) {
        const int64_t dy = dofs / (int64_t)rt;
        const uint32_t sa = (uint32_t)((int64_t)y0 - dy), sb = (uint32_t)((int64_t)y1 - dy);
        const GLint w = (GLint)(o->sw < t->sw ? o->sw : t->sw);
        glDisable(GL_SCISSOR_TEST);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, o->fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t->fbo);
        glBlitFramebuffer(0, rs_px(sa), w, rs_px(sb), 0, rs_px(y0), w, rs_px(y1), GL_COLOR_BUFFER_BIT, GL_NEAREST);
        if (g_ip && twin_get(t) && twin_get(o)) {
            twin_flush();
            for (int k = 0; k < g_ip; k++) {
                glDisable(GL_SCISSOR_TEST);
                glBindFramebuffer(GL_READ_FRAMEBUFFER, o->fbo2[k]);
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t->fbo2[k]);
                glBlitFramebuffer(0, rs_px(sa), w, rs_px(sb), 0, rs_px(y0), w, rs_px(y1), GL_COLOR_BUFFER_BIT, GL_NEAREST);
            }
        }
        if (own) rows_mark(t, y0, y1);
        n_xfer++;
        FILE *tr = trace_out();
        if (tr) fprintf(tr, "  gl: GPU blit VRAM+0x%06X/%u fmt %d -> VRAM+0x%06X/%u fmt %d rows %u-%u\n",
                        o->off, o->stride, o->fmt, t->off, t->stride, t->fmt, y0, y1);
        return;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    glViewport(0, 0, (GLsizei)t->sw, (GLsizei)t->sh);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, rs_px(y0), (GLsizei)t->sw, rs_px(y1) - rs_px(y0));
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glColorMask(1, 1, 1, 1);
    glUseProgram(g_xprog);
    glUniform4ui(u_xdst, t->off, t->stride, (GLuint)t->fmt, (GLuint)bpp_of(t->fmt));
    glUniform4ui(u_xsrc, o->off, o->stride, (GLuint)o->fmt, (GLuint)bpp_of(o->fmt));
    glUniform4ui(u_xrng, i0, i1, 0, 0);
    glUniform4f(u_xsc, g_rs, 0.0f, 0.0f, 0.0f);
    glActiveTexture(GL_TEXTURE0 + 1);
    glBindTexture(GL_TEXTURE_2D, o->tex);
    glBindSampler(1, 0);
    glBindVertexArray(g_xvao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    if (g_ip && twin_get(t) && twin_get(o)) {
        twin_flush();
        glUseProgram(g_xprog);
        glBindVertexArray(g_xvao);
        glActiveTexture(GL_TEXTURE0 + 1);
        for (int k = 0; k < g_ip; k++) {
            glBindFramebuffer(GL_FRAMEBUFFER, t->fbo2[k]);
            glViewport(0, 0, (GLsizei)t->sw, (GLsizei)t->sh);
            glDisable(GL_BLEND);
            glDisable(GL_DEPTH_TEST);
            glDepthMask(GL_FALSE);
            glColorMask(1, 1, 1, 1);
            glEnable(GL_SCISSOR_TEST);
            glScissor(0, rs_px(y0), (GLsizei)t->sw, rs_px(y1) - rs_px(y0));
            glBindTexture(GL_TEXTURE_2D, o->tex2[k]);
            glDrawArrays(GL_TRIANGLES, 0, 3);
        }
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    if (own) rows_mark(t, y0, y1);
    n_xfer++;
    FILE *tr = trace_out();
    if (tr) fprintf(tr, "  gl: GPU copy VRAM+0x%06X/%u fmt %d -> VRAM+0x%06X/%u fmt %d rows %u-%u\n",
                    o->off, o->stride, o->fmt, t->off, t->stride, t->fmt, y0, y1);
}

static int rt_resolve_copy(rt_entry *r) {
    const uint32_t r0 = r->off, r1 = rt_end(r);
    int flushed = 0, newer = r->dirty;
    for (int i = 0; i < MAX_RT; i++) {
        rt_entry *o = &g_rt[i];
        if (!o->used || o == r || !o->dirty || !overlaps(r0, r1, row_addr(o, o->dy0), row_addr(o, o->dy1))) continue;
        uint32_t a, b;
        if (xfer_rows(o, r, &a, &b)) continue;
        g_rb_reason = 3; rt_readback(o); flushed = 1;
    }
    if (flushed && !r->dirty) r->check_frame = (uint64_t)-1;
    rt_check(r);
    for (int i = 0; i < MAX_RT; i++) {
        rt_entry *o = &g_rt[i];
        if (!o->used || o == r || !o->dirty || !overlaps(r0, r1, row_addr(o, o->dy0), row_addr(o, o->dy1))) continue;
        uint32_t a, b;
        if (!xfer_rows(o, r, &a, &b) || a >= b) continue;
        for (uint32_t y = a; y < b; ) {
            if (!row_dirty(o, y)) { y++; continue; }
            uint32_t z = y;
            while (z < b && row_dirty(o, z)) z++;
            rt_xfer(r, o, y, z, 0);
            newer = 1;
            y = z;
        }
    }
    return newer;
}

typedef struct { GLuint prog; GLint vp, env, tf, at, misc, fogc, fxm, af; } draw_prog;
static draw_prog g_dp, g_tlp;
static GLint  u_tl_u, u_tl_li, u_tl_cl, u_tl_rf;
/* the two programs the vertex work can use: [0] plain, [1] with rounding. g_tlp and the u_tl_ locations are the one in use */
static struct { draw_prog p; GLint u, li, cl, rf, group[4], rnd, rc; int rc_sent;
                float sent_u[PSP_TL_NU * 4], cl_sent[4], rf_sent[4]; GLint sent_i[PSP_TL_NI * 4]; int sent; } g_tlv[LEAN_N + 1];   /* from 2: LEAN_SRCS */
static draw_prog g_dpv[LEAN_N];            /* the same choice for what the CPU has worked out: menus, the HUD */   /* and what each was last sent */
static float g_tl_cl_sent[4], g_tl_rf_sent[4];
static volatile int g_round;          /* wanted: 0 off, 1 on */
static int g_round_on, g_prog_on;     /* rounding in use; the program in use (g_tlv) */
void gl_ge_set_rounding(int on) { g_round = on != 0; }
/* test knobs (settings lines round_max, round_px): most pieces to an edge, PSP pixels to a piece */
static volatile float g_round_max = 4.0f, g_round_px = 6.0f, g_round_alpha = 0.75f;
static volatile int g_round_tune;
void gl_ge_set_rounding_tune(float most, float px, float alpha) { if (most >= 1.0f) g_round_max = most; if (px >= 1.0f) g_round_px = px; if (alpha >= 0.0f) g_round_alpha = alpha; g_round_tune = 1; }
static void tl_pick(const GLint *li, const psp_gpu_state *st, GLuint tex);
static const draw_prog *dp_pick(const psp_gpu_state *st, GLuint tex);
static volatile int g_lean = 2;
static uint64_t n_lean[LEAN_N + 1], n_lean2d[LEAN_N], n_cut_free;
void gl_ge_debug_lean(int on) { g_lean = on; fprintf(stderr, "gl: lean programs %d\n", on); }

static const int TL_GROUPS[][2] = { { 0, 13 }, { 13, 24 }, { 37, 10 }, { 47, 35 } };
static GLint u_tl_group[4];
static float g_tl_sent_u[PSP_TL_NU * 4];
static GLint g_tl_sent_i[PSP_TL_NI * 4];
static int g_tl_sent;
static GLuint g_tlvao, g_tlvb, g_tlib, g_tltex;
static uint32_t g_tlvb_pos, g_tlib_pos;
static uint64_t n_tl_draws;
static uint32_t g_tlvb_bytes = 64u << 20;
#define TLIB_BYTES (32u << 20)

/* The game keeps its glow pictures in the memory of the picture it will show next: every frame that memory changes
   format twice, and each change copied the old bytes over although the draw then painted over them. g_cover says what
   the draw being set up paints without looking at what is there: 2 all of its target, 1 a good part of it. */
static volatile int g_cover_on = 1;
static int g_cover;
static uint64_t n_cover_skip, n_cover_clear;
void gl_ge_debug_cover(int on) { g_cover_on = on; fprintf(stderr, "gl: painted-over copies %s\n", on ? "left out" : "made"); }
static int cover_state(const psp_gpu_state *st) {
    return g_cover_on && !g_ip && !st->clear && !st->blend && !(st->atest && st->afunc != 1) && !(st->ztest && st->zfunc != 1) &&
           !st->mask_rgb && !st->mask_a && st->sx0 == 0 && st->sy0 == 0;
}
static int cover_of(const psp_gpu_state *st, const float (*p)[2], int n) {
    double area = 0;
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (int i = 0; i + 2 < n; i += 3) {
        const float *a = p[i], *b = p[i + 1], *c = p[i + 2];
        for (int k = 0; k < 3; k++) {
            const float *q = p[i + k];
            if (!(q[0] > -1.0f && q[1] > -1.0f && q[0] < 1025.0f && q[1] < 1025.0f)) return 0;
            if (q[0] < x0) x0 = q[0]; if (q[0] > x1) x1 = q[0];
            if (q[1] < y0) y0 = q[1]; if (q[1] > y1) y1 = q[1];
        }
        /* halves of upright rectangles only */
        if (!((a[0] == b[0] || b[0] == c[0] || a[0] == c[0]) && (a[1] == b[1] || b[1] == c[1] || a[1] == c[1]))) return 0;
        const double t = ((double)b[0] - a[0]) * ((double)c[1] - a[1]) - ((double)c[0] - a[0]) * ((double)b[1] - a[1]);
        area += (t < 0 ? -t : t) / 2;
    }
    const float w = (float)(st->sx1 + 1), h = (float)(st->sy1 + 1);
    if (x0 > 0.01f || y0 > 0.01f || area < ((double)x1 - x0) * ((double)y1 - y0) - 0.5) return 0;
    if (x1 >= w - 0.01f && y1 >= h - 0.01f) return 2;
    return area >= 0.25 * w * h;
}
static int cover_cpu(const psp_gpu_state *st, const psp_gpu_vertex *v, int n) {
    float p[192][2];
    if (n < 6 || n > 192 || !cover_state(st)) return 0;
    for (int i = 0; i < n; i++) { p[i][0] = v[i].x; p[i][1] = v[i].y; }
    return cover_of(st, (const float (*)[2])p, n);
}
/* the corners of a small 3D draw on the screen, in PSP pixels; 0 if it is not a plain one. *flat: all at one depth */
static int tl_corners(const psp_gpu_tl *tl, float (*p)[2], int *flat) {
    const int n = tl->nidx, vt = tl->i[4 * PSP_TL_I_LAYOUT0 + 2], fp = (vt >> 7) & 3;
    if (n < 6 || n > 192 || fp < 2 || (tl->i[4 * PSP_TL_I_LAYOUT2 + 1] & 2)) return 0;
    const uint32_t stride = (uint32_t)tl->i[4 * PSP_TL_I_LAYOUT0], at = (uint32_t)tl->i[4 * PSP_TL_I_LAYOUT0 + 1] + (uint32_t)tl->i[4 * PSP_TL_I_LAYOUT2];
    const float (*U)[4] = (const float (*)[4])tl->u;
    float w0 = 0;
    *flat = 1;
#define CV_DOT(r, q) (U[r][0] * (q)[0] + U[r][1] * (q)[1] + U[r][2] * (q)[2] + U[r][3] * (q)[3])
    for (int i = 0; i < n; i++) {
        const uint32_t o = at + tl->idx[i] * stride;
        float a[4] = { 0, 0, 0, 1 }, b[4];
        if (o + (fp == 3 ? 12u : 6u) > tl->vbytes) return 0;
        const uint8_t *s = (const uint8_t *)tl->vdata + o;
        if (fp == 3) memcpy(a, s, 12);
        else { int16_t h[3]; memcpy(h, s, 6); for (int k = 0; k < 3; k++) a[k] = (float)h[k] / 32768.0f; }
        for (int k = 0; k < 3; k++) b[k] = CV_DOT(PSP_TL_U_WORLD + k, a);
        b[3] = 1;
        for (int k = 0; k < 3; k++) a[k] = CV_DOT(PSP_TL_U_VIEW + k, b);
        a[3] = 1;
        for (int k = 0; k < 4; k++) b[k] = CV_DOT(PSP_TL_U_PROJ + k, a);
        if (!(b[3] > 0.0f)) return 0;
        if (!i) w0 = b[3]; else if (fabsf(b[3] - w0) > 1e-3f * w0) *flat = 0;
        /* a hundredth of a pixel: the rows and columns of one grid come out equal */
        p[i][0] = floorf((b[0] / b[3] * U[PSP_TL_U_VSCALE][0] + U[PSP_TL_U_VCENTRE][0]) * 100.0f + 0.5f) / 100.0f;
        p[i][1] = floorf((b[1] / b[3] * U[PSP_TL_U_VSCALE][1] + U[PSP_TL_U_VCENTRE][1]) * 100.0f + 0.5f) / 100.0f;
    }
#undef CV_DOT
    return n;
}
static int cover_tl(const psp_gpu_state *st, const psp_gpu_tl *tl) {
    float p[192][2];
    int flat, n;
    if (tl->nidx > 192 || !cover_state(st) || !(n = tl_corners(tl, p, &flat))) return 0;
    return cover_of(st, (const float (*)[2])p, n);
}
/* the draw reads from the memory it paints over */
static int cover_reads(const psp_gpu_state *st, uint32_t t0, uint32_t t1) {
    if (!st->tex || (st->tex_addr & 0x0F000000u) != 0x04000000u) return 0;
    const uint32_t a = vram_off(st->tex_addr);
    return overlaps(a, a + st->tex_bufw * st->tex_h * 4u, t0, t1);
}

/* Aspect ratio. The game draws 480 x 272. For another shape everything drawn is made smaller about the middle, in one
   direction only, and the finished picture is stretched back by as much when it is shown: shapes stay right and a
   taller or wider piece of the scene comes into the picture. What fills the whole screen by itself (fades, the glow,
   the copy to the display) stays full; a flat picture that does (a title card, a movie) keeps its shape on black. */
static volatile float g_asp_want = 1.0f;       /* > 1: x made smaller by this; < 1: y made smaller by this */
static float g_ax = 1.0f, g_ay = 1.0f;
static int g_asp_blank;
static uint64_t n_asp, n_asp_full;
void gl_ge_set_aspect(float ratio) { g_asp_want = ratio > 0.5f && ratio < 5.0f ? ratio / (480.0f / 272.0f) : 1.0f; }
static int asp_on(const psp_gpu_state *st) {
    const float a = g_asp_want;
    g_asp_blank = 0;
    g_ax = a > 1.003f ? 1.0f / a : 1.0f;
    g_ay = a < 0.997f ? a : 1.0f;
    return (g_ax != 1.0f || g_ay != 1.0f) && !st->clear && st->fb_stride == 512 && (st->fb_addr & 0x0F000000u) == 0x04000000u;
}
static int asp_px(int v, int mid, float k, int up) {
    const float r = (float)mid + ((float)v - (float)mid) * k;
    return (int)(up ? ceilf(r - 0.01f) : floorf(r + 0.01f));
}
static void asp_scissor(psp_gpu_state *st) {
    if (st->sx0 > 0 || st->sx1 < 479) { st->sx0 = asp_px(st->sx0, 240, g_ax, 0); st->sx1 = asp_px(st->sx1 + 1, 240, g_ax, 1) - 1; }
    if (st->sy0 > 0 || st->sy1 < 271) { st->sy0 = asp_px(st->sy0, 136, g_ay, 0); st->sy1 = asp_px(st->sy1 + 1, 136, g_ay, 1) - 1; }
}
/* the draw stays as it is: it fills the screen and is not a picture of its own */
static int asp_full(const psp_gpu_state *st, float x0, float y0, float x1, float y1) {
    if (x0 > 1.0f || y0 > 1.0f || x1 < 479.0f || y1 < 271.0f) return 0;
    if (!st->blend && st->tex && (st->tex_addr & 0x0F000000u) != 0x04000000u && x0 > -40.0f && y0 > -40.0f && x1 < 560.0f && y1 < 320.0f) { g_asp_blank = cover_state(st); return 0; }
    n_asp_full++;
    return 1;
}
static const psp_gpu_tl *asp_tl(const psp_gpu_state **st, const psp_gpu_tl *tl) {
    static psp_gpu_state s2;
    static psp_gpu_tl t2;
    static float u2[4 * PSP_TL_NU];
    if (!asp_on(*st) || !tl->u || !tl->i) return tl;
    float p[192][2];
    int flat, n;
    if (tl->nidx <= 192 && (n = tl_corners(tl, p, &flat)) && flat) {
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        for (int i = 0; i < n; i++) {
            if (p[i][0] < x0) x0 = p[i][0]; if (p[i][0] > x1) x1 = p[i][0];
            if (p[i][1] < y0) y0 = p[i][1]; if (p[i][1] > y1) y1 = p[i][1];
        }
        if (asp_full(*st, x0, y0, x1, y1)) return tl;
    }
    memcpy(u2, tl->u, sizeof u2);
    float *vs = u2 + 4 * PSP_TL_U_VSCALE, *vc = u2 + 4 * PSP_TL_U_VCENTRE;
    vs[0] *= g_ax; vs[1] *= g_ay;
    vc[0] = 240.0f + (vc[0] - 240.0f) * g_ax; vc[1] = 136.0f + (vc[1] - 136.0f) * g_ay;
    t2 = *tl; t2.u = u2;
    s2 = **st; asp_scissor(&s2);
    *st = &s2;
    n_asp++;
    return &t2;
}
static int asp_cpu(const psp_gpu_state *st, const psp_gpu_vertex *v, int n, psp_gpu_state *st2, const psp_gpu_vertex **out) {
    static psp_gpu_vertex buf[VB_VERTS];
    if (!asp_on(st)) return 0;
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (int i = 0; i < n; i++) {
        if (v[i].x < x0) x0 = v[i].x; if (v[i].x > x1) x1 = v[i].x;
        if (v[i].y < y0) y0 = v[i].y; if (v[i].y > y1) y1 = v[i].y;
    }
    if ((st->through || v[0].rhw == v[n - 1].rhw) && asp_full(st, x0, y0, x1, y1)) return 0;
    for (int i = 0; i < n; i++) {
        buf[i] = v[i];
        buf[i].x = 240.0f + (v[i].x - 240.0f) * g_ax;
        buf[i].y = 136.0f + (v[i].y - 136.0f) * g_ay;
    }
    *st2 = *st; asp_scissor(st2);
    *out = buf;
    n_asp++;
    return 1;
}

float gl_win_k = 1.0f;
int gl_ge_render_rows(void) { return (int)(272.0f * g_rs + 0.5f); }

static rt_entry *draw_target(const psp_gpu_state *st, depth_entry **dp, GLuint *texp, float uvs[2]) {
    int cover = g_cover;
    g_cover = 0;
    if (!g_ok || (st->fb_addr & 0x0F000000u) != 0x04000000u || !st->fb_stride) return NULL;
    const uint32_t off = vram_off(st->fb_addr);
    uint32_t rows = (uint32_t)st->sy1 + 1;
    if (rows > 512) rows = 512;
    rt_entry *t = rt_get(off, st->fb_stride, st->fb_fmt, rows);
    if (!t) return NULL;
    if (g_ip) twin_get(t);
    {
        const uint32_t t0 = t->off, t1 = rt_end(t);
        int flushed = 0;
        if (cover && cover_reads(st, t0, t1)) cover = 0;
        for (int i = 0; i < MAX_RT; i++) {
            rt_entry *o = &g_rt[i];
            if (!o->used || o == t || !o->dirty || !overlaps(t0, t1, o->off, rt_end(o))) continue;
            uint32_t a, b;
            if (xfer_enabled() && xfer_rows(o, t, &a, &b)) continue;
            g_rb_reason = 4; rt_readback(o); flushed = 1;
        }
        if (flushed && !t->dirty) t->check_frame = (uint64_t)-1;
        rt_check(t);
        for (int i = 0; i < MAX_RT; i++) {
            rt_entry *o = &g_rt[i];
            if (!o->used || o == t || !overlaps(t0, t1, o->off, rt_end(o))) continue;
            o->check_frame = (uint64_t)-1;
            uint32_t a, b;
            if (!o->dirty || !xfer_rows(o, t, &a, &b) || a >= b) continue;
            if (cover == 2 || (cover && bpp_of(o->fmt) != bpp_of(t->fmt))) { rows_clear(o, a, b); n_cover_skip++; continue; }
            for (uint32_t y = a; y < b; ) {
                if (!row_dirty(o, y)) { y++; continue; }
                uint32_t z = y;
                while (z < b && row_dirty(o, z)) z++;
                rt_xfer(t, o, y, z, 1);
                y = z;
            }
            rows_clear(o, a, b);
        }
        const int blank = g_asp_blank;
        g_asp_blank = 0;
        if (blank || (cover == 2 && (!t->dirty || t->dy1 <= (uint32_t)st->sy1 + 1))) {   /* nothing of the old picture is wanted: spare tile-based chips loading it */
            glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
            glDisable(GL_SCISSOR_TEST);
            glColorMask(1, 1, 1, 1);
            glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            n_cover_clear++;
        }
    }

    depth_entry *d = NULL;
    if (st->zb_stride && (st->ztest || (st->clear && (st->clear_which & 4))))
        d = depth_get(vram_off(st->zb_addr), t->w, t->h);

    GLuint tex = 0;
    memset(g_view2, 0, sizeof g_view2);
    uvs[0] = uvs[1] = 1.0f;
    if (st->tex) {
        tex = texture_view(st, t, uvs);
        if (!tex) return NULL;
    }
    *dp = d;
    *texp = tex;
    return t;
}

/* Room lights. The rooms carry their own light pass: plain coloured geometry (16-bit colour, 16-bit positions, no
 * picture, no normals) added over the room with depth writes off: a beam under each lamp, pools on the floor.
 * It is stored very dim. When the option is on, that pass is drawn again once or twice with a blend that
 * cannot overshoot (new = light + old * (1 - light)), so bright floors keep their detail. */
/* Lift dark areas: scenery carries its light painted into its vertex colours, and some areas (the relic caves)
 * store it nearly black. 1 gentle, 2 strong: tl_flush marks plain scenery batches and the vertex program raises
 * their darkest colours. Lit things (characters), effects and anything drawn without depth writes are left alone. */
static volatile int g_lift;
static volatile int g_lift_pct;      /* tuning (set_now debug_lift=N): how far black comes up, in percent of full light; 0 = the option's own value */
void gl_ge_set_dark_lift(int m) { g_lift = m < 0 || m > 2 ? 0 : m; }
void gl_ge_debug_lift(int pct) { g_lift_pct = pct < 0 ? 0 : pct > 255 ? 255 : pct; fprintf(stderr, "gl: lift dark areas: tuning value %d%%\n", g_lift_pct); }
static volatile int g_roomlt;
static int g_roomlt_st, g_roomlt_said;
void gl_ge_set_room_lights(int m) { g_roomlt = m < 0 || m > 2 ? 0 : m; g_roomlt_said = 0; }
static int roomlt_state(const psp_gpu_state *st) {
    return g_roomlt && st->blend && !st->clear && !st->through && !st->tex && st->bsrc == 2 && st->bdst == 10 && st->beq == 0 &&
           (st->fixb & 0xFFFFFF) == 0xFFFFFF && !st->zwrite && st->ztest;
}

/* diagnostic (set_now debug_fog=off): the game's distance fog left out, to tell fog from dark surfaces */
static volatile int g_curtain_off;
static int g_curtain_said;
void gl_ge_set_curtain(int off) { g_curtain_off = off != 0; g_curtain_said = 0; }
static volatile int g_dbg_band;      /* diagnostic (set_now debug_band=log|off|on): the camera-near untextured band layer logged (1) or left out (2) */
static int g_dbg_band_said;
void gl_ge_debug_band(int m) { g_dbg_band = m; g_dbg_band_said = 0; fprintf(stderr, "gl: band layer: debug_band %d\n", m); }
static volatile int g_dbg_nofog;
static uint32_t g_dbg_fog_col = 0xFFFFFFFFu;
static int g_dbg_fog_said;
void gl_ge_debug_fog(int off) { g_dbg_nofog = off; g_dbg_fog_said = 0; g_dbg_fog_col = 0xFFFFFFFFu; fprintf(stderr, "gl: fog: %s by debug_fog\n", off ? "left out" : "as the game sets it"); }

static void draw_state(const psp_gpu_state *st, rt_entry *t, depth_entry *d, GLuint tex, const draw_prog *p,
                       const float uvs[2]) {
    bind_target(t, d);
    if (g_clear_all && d && !g_pass && p_glInvalidateFramebuffer && !g_keep_depth) {
        static const GLenum depth = GL_DEPTH_ATTACHMENT;
        glInvalidateFramebuffer(GL_DRAW_FRAMEBUFFER, 1, &depth);
        n_depth_dropped++;
    }
    g_clear_all = 0;
    glViewport(0, 0, (GLsizei)t->sw, (GLsizei)t->sh);
    glEnable(GL_SCISSOR_TEST);
    if (g_rs != 1.0f) {
        const int x0 = rs_px((uint32_t)st->sx0), y0 = rs_px((uint32_t)st->sy0);
        glScissor(x0, y0, rs_px((uint32_t)st->sx1 + 1) - x0, rs_px((uint32_t)st->sy1 + 1) - y0);
    } else glScissor(st->sx0, st->sy0, st->sx1 - st->sx0 + 1, st->sy1 - st->sy0 + 1);
    int approx = 0;
    apply_blend(st, &approx);
    if (approx) n_approx++;
    g_roomlt_st = roomlt_state(st);
    const uint32_t recol = tex && tex < FX_TEX_N && st->tex && st->blend && !st->clear ? g_fx_recol[tex] : 0;
    const uint32_t boost = tex && tex < FX_TEX_N && st->tex && !recol ? g_fx_boost[tex] : 0;
    if (recol && st->beq != 0) glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);   /* subtracted light: added instead */
    apply_depth(st, d != NULL);

    glUseProgram(p->prog);
    glUniform4f(p->vp, (float)t->w, (float)t->h, uvs[0], uvs[1]);
    glUniform4f(p->env, (float)(st->env & 0xFF) / 255.0f, (float)((st->env >> 8) & 0xFF) / 255.0f,
                (float)((st->env >> 16) & 0xFF) / 255.0f, 0.0f);
    glUniform4ui(p->tf, (GLuint)(st->tex != 0), (GLuint)st->tfunc, (GLuint)st->trgba, (GLuint)st->tdbl);
    if (p->af >= 0) glUniform4f(p->af, ((float)st->aref + (st->afunc == 6 ? 0.5f : -0.5f)) / 255.0f, 0, 0, 0);
    glUniform4ui(p->at, (GLuint)(st->atest && !st->clear), (GLuint)st->afunc, st->aref, st->amask);
    if (st->fog && !st->clear && !st->through && g_dbg_fog_said < 24 && st->fog_color != g_dbg_fog_col) { g_dbg_fog_col = st->fog_color; g_dbg_fog_said++; fprintf(stderr, "gl: fog: colour %06X (b g r)\n", st->fog_color); }
    glUniform4ui(p->misc, (GLuint)st->clear, (GLuint)(st->fog && !st->clear && !g_dbg_nofog), (GLuint)boost, (GLuint)recol);
    {
        static const uint32_t none[4];
        const uint32_t *m = tex && tex < FX_TEX_N && st->tex && !recol ? g_fx_map[tex] : none;
        glUniform4ui(p->fxm, m[0], m[1], m[2], m[3]);
    }
    glUniform4f(p->fogc, (float)(st->fog_color & 0xFF) / 255.0f, (float)((st->fog_color >> 8) & 0xFF) / 255.0f,
                (float)((st->fog_color >> 16) & 0xFF) / 255.0f, 0.0f);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);

    g_samp_mip = g_tex_rep;
    /* HD UI: menus and HUD drawn smooth, not with the PSP's blocky nearest-pixel sampling */
    glBindSampler(0, tex ? sampler(st->tex_linear || !st->through || font_hd_on(), st->tex_clamp_u, st->tex_clamp_v) : 0);
    g_samp_mip = 0;
}

static void draw_rows(rt_entry *t, const psp_gpu_state *st, float ymin, float ymax) {
    int y0 = (int)ymin - 1, y1 = (int)ymax + 2;
    if (y0 < st->sy0) y0 = st->sy0;
    if (y1 > st->sy1 + 1) y1 = st->sy1 + 1;
    if (y0 < y1) rows_mark(t, (uint32_t)y0, (uint32_t)y1);
}

typedef struct {
    int kind;
    psp_gpu_state st;
    depth_entry *d;
    GLuint tex[IP_K];
    float uvs[2];
    GLint first, count;
    int cull;
    GLint li[PSP_TL_NI * 4];
    float u[PSP_TL_NU * 4];
    float up[PSP_TL_NU * 4];
} tq_entry;
#define TQ_MAX 2048
static tq_entry g_tq[TQ_MAX];
static int g_tq_n, g_tlq_n;
static rt_entry *g_tq_t;
static uint64_t n_tq_runs, n_tq_draws;

static void tl_issue(const GLint *li, uint32_t ifirst, int nidx, int cull);
static void sh_note(const GLint *li, uint32_t ifirst);
static void sh_frame(void);
static void sh_late(const psp_gpu_state *st);
static void bl_note(const psp_gpu_state *st);
static void bl_late(const psp_gpu_state *st);
static void bl_line_keep(void);
static void bl_line_state(void);
static int rl_keep(void);
static int g_bll_replay;   /* tl_flush is re-drawing a kept armor line batch into the glow's line picture */
static int sh_is_decal_cpu(const psp_gpu_state *st, int nverts);
static void sh_note_dark(const psp_gpu_state *st, int n, const char *path);
static uint64_t n_sh_hidden;
static volatile int g_sh_mode, g_sh_ao, g_sh_char;
static uint64_t g_tm_note_ns, g_tm_note_frames, g_tm_note_at;   /* pass timing: see gl_shadow.inc */
static uint64_t tm_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
static volatile int g_cap_on;
static void sh_char_light(const psp_gpu_state *st, const GLint *li, float *o);
static void sh_reflect(const GLint *li, const float *cl, float *o);
static void tl_send_u(const float *u);
static void tl_send_tips(const psp_gpu_state *st);

static void twin_flush(void) {
    if (!g_tq_n) return;
    const int n = g_tq_n;
    rt_entry *t = g_tq_t;
    g_tq_n = 0; g_tlq_n = 0; g_tq_t = NULL;
    if (!t || !twin_ready(t)) return;
    static float u2[PSP_TL_NU * 4];
    g_pass = 1;
    for (int k = 0; k < g_ip; k++) {
        g_tw = k;
        const float f = g_ipf[k];
        for (int i = 0; i < n; i++) {
            tq_entry *q = &g_tq[i];
            if (q->kind == 0) {
                draw_state(&q->st, t, q->d, q->tex[k], dp_pick(&q->st, q->tex[k]), q->uvs);
                glBindVertexArray(g_vao);
                glDrawArrays(GL_TRIANGLES, q->first, q->count);
            } else {
                for (int j = 0; j < PSP_TL_NU * 4; j++) u2[j] = q->up[j] + f * (q->u[j] - q->up[j]);
                tl_pick(q->li, &q->st, q->tex[k]);
                draw_state(&q->st, t, q->d, q->tex[k], &g_tlp, q->uvs);
                glBindVertexArray(g_tlvao);
                tl_send_u(u2);
                tl_send_tips(&q->st);
                tl_issue(q->li, (uint32_t)q->first, q->count, q->cull);
            }
        }
    }
    g_pass = 0;
    g_tw = 0;
    n_tq_runs++;
    n_tq_draws += (uint64_t)n * (uint64_t)g_ip;
}

static tq_entry *tq_add(rt_entry *t) {
    if (g_tq_n && (g_tq_t != t || g_tq_n >= TQ_MAX)) twin_flush();
    g_tq_t = t;
    return &g_tq[g_tq_n++];
}

static float g_ui_scale = 1.0f;
static uint64_t n_ui_scaled;
void gl_ge_set_ui_scale(float s) { g_ui_scale = s < 0.25f ? 0.25f : s > 4.0f ? 4.0f : s; }

static float ui_anchor(float c, float size) { return c < size / 3.0f ? 0.0f : c > size * 2.0f / 3.0f ? size : size * 0.5f; }

static int ui_scale_draw(const psp_gpu_state *st, const psp_gpu_vertex *v, int nverts, psp_gpu_state *st2,
                         psp_gpu_vertex **out) {
    static psp_gpu_vertex buf[VB_VERTS];
    if (g_ui_scale == 1.0f || !st->through || st->clear || (uint32_t)nverts > VB_VERTS) return 0;
    if ((st->fb_addr & 0x0F000000u) != 0x04000000u || st->fb_stride < 480) return 0;
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (int i = 0; i < nverts; i++) {
        if (v[i].x < x0) x0 = v[i].x; if (v[i].x > x1) x1 = v[i].x;
        if (v[i].y < y0) y0 = v[i].y; if (v[i].y > y1) y1 = v[i].y;
    }
    if (x1 - x0 >= 440.0f || y1 - y0 >= 240.0f) return 0;
    const float ax = ui_anchor((x0 + x1) * 0.5f, 480.0f), ay = ui_anchor((y0 + y1) * 0.5f, 272.0f), s = g_ui_scale;
    for (int i = 0; i < nverts; i++) {
        buf[i] = v[i];
        buf[i].x = ax + (v[i].x - ax) * s;
        buf[i].y = ay + (v[i].y - ay) * s;
    }
    *st2 = *st;
    if (!(st->sx0 == 0 && st->sy0 == 0 && st->sx1 >= 479 && st->sy1 >= 271)) {
        float a = ax + ((float)st->sx0 - ax) * s, b = ax + ((float)st->sx1 + 1.0f - ax) * s;
        float c = ay + ((float)st->sy0 - ay) * s, d = ay + ((float)st->sy1 + 1.0f - ay) * s;
        if (a < 0.0f) a = 0.0f; if (c < 0.0f) c = 0.0f;
        if (b > 480.0f) b = 480.0f; if (d > 272.0f) d = 272.0f;
        if (b <= a || d <= c) return 0;
        st2->sx0 = (int)a; st2->sy0 = (int)c; st2->sx1 = (int)(b + 0.999f) - 1; st2->sy1 = (int)(d + 0.999f) - 1;
    }
    *out = buf;
    n_ui_scaled++;
    return 1;
}

/* Upload rings: persistently mapped buffers (GL_EXT_buffer_storage) in RING_SEGS sections,
   each fenced when the writer leaves it and waited on before it is written again. An upload is
   then a memcpy: no driver allocation (per-draw glBufferData spent about half the GE thread in
   kgsl alloc/free on Adreno) and no implicit sync (glBufferSubData into a buffer the GPU still
   reads stalls on Adreno). PSP2I_VB_RING=0 turns them off. */
#define RING_SEGS 8u
typedef struct {
    uint8_t *map;
    uint32_t size, seg, pos, s0, s1;
    GLsync f[RING_SEGS];
    uint64_t ft[RING_SEGS];   /* when each fence was made */
    const char *name;
    uint64_t bytes, waits, wait_ns;
} ring_t;
static ring_t g_vring, g_tlvring, g_tliring;
static uint64_t n_ring_waits, n_ring_wait_ns, n_ring_wait_max;

static int ring_ok(void) {
    static int ok = -1;
    if (ok < 0) {
        const char *e = getenv("PSP2I_VB_RING");
        const char *ext = (const char *)glGetString(0x1F03 /* GL_EXTENSIONS */);
        ok = !(e && e[0] == '0') && p_glBufferStorageEXT && ext && strstr(ext, "GL_EXT_buffer_storage");
    }
    return ok;
}

/* the buffer must be bound to target; leaves it with immutable storage of size bytes */
static int ring_init(ring_t *r, GLenum target, uint32_t size) {
    if (!ring_ok()) return 0;
    const GLbitfield fl = GL_MAP_WRITE_BIT | 0x40 /* PERSISTENT */ | 0x80 /* COHERENT */;
    glBufferStorageEXT(target, (GLsizeiptr)size, NULL, fl);
    if (glGetError() != GL_NO_ERROR) return 0;
    r->map = glMapBufferRange(target, 0, (GLsizeiptr)size, fl);
    if (!r->map) { glGetError(); return 0; }
    r->size = size; r->seg = size / RING_SEGS; r->pos = 0; r->s0 = r->s1 = 0;
    return 1;
}

static void twin_flush(void);
/* copies n bytes in at an offset aligned to align; returns the offset */
static uint32_t ring_put(ring_t *r, const void *src, uint32_t n, uint32_t align) {
    uint32_t a = (r->pos + align - 1) / align * align;
    /* never straddle into the next section from the open one: that would fence the open section
       and then wait on that fresh fence, a full GPU drain. Start at the next section instead. */
    if (a % r->seg && a / r->seg != (a + n - 1) / r->seg) a = (a / r->seg + 1) * r->seg;
    if (a + n > r->size) a = 0;
    const uint32_t s0 = a / r->seg, s1 = (a + n - 1) / r->seg;
    if (s0 != r->s1 || s1 != r->s1) {
        /* leaving the open sections: replay what still points into them, then fence them */
        twin_flush();
        for (uint32_t s = r->s0;; s = (s + 1) % RING_SEGS) {
            if (r->f[s]) glDeleteSync(r->f[s]);
            r->f[s] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
            r->ft[s] = ring_now();
            if (s == r->s1) break;
        }
        for (uint32_t s = s0; s <= s1; s++) {
            if (!r->f[s]) continue;
            if (glClientWaitSync(r->f[s], GL_SYNC_FLUSH_COMMANDS_BIT, 0) == GL_TIMEOUT_EXPIRED) {
                n_ring_waits++;
                r->waits++;
                const uint64_t w0 = ring_now();
                glClientWaitSync(r->f[s], GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
                const uint64_t w = ring_now() - w0;
                n_ring_wait_ns += w;
                r->wait_ns += w;
                static int wl;
                if (wl < 12) {
                    wl++;
                    fprintf(stderr, "gl: ring %s waited %.2f ms for section %u fenced %.1f ms ago (%u sections, at %u)\n",
                            r == &g_vring ? "plain" : r == &g_tlvring ? "gpu-vertex" : "index", (double)w / 1e6, s,
                            (double)(w0 - r->ft[s]) / 1e6, RING_SEGS, r->s1);
                }
                if (w > n_ring_wait_max) n_ring_wait_max = w;
            }
            glDeleteSync(r->f[s]);
            r->f[s] = 0;
        }
        r->s0 = s0;
        r->s1 = s1;
    }
    memcpy(r->map + a, src, n);
    r->pos = a + n;
    r->bytes += n;
    return a;
}

static void tl_flush(void);
/* ---- game text re-spaced with the HD font's own letter widths ----
   The game (its English patch) places each letter sprite with its own fixed width table, made for
   the PSP font, so a different font sits unevenly in those slots. Each line of letter sprites from
   a text sheet is split into words at the game's spaces; each word is laid out again with the
   font's advances and centred where the game put it, so word gaps, alignment and box fit stay the
   game's own. PSP2I_TEXT_RESPACE=0 turns it off. */
#define RS_MAX 4096
static psp_gpu_vertex g_rs_v[VB_VERTS];
static uint64_t n_respaced;
static int text_respace(const psp_gpu_state *st, const psp_gpu_vertex *v, int nverts, const psp_gpu_vertex **out) {
    static int on = -1;
    if (on < 0) { const char *e = getenv("PSP2I_TEXT_RESPACE"); on = !(e && e[0] == '0'); }
    if (!on || !font_hd_on() || nverts % 6 || nverts / 6 > RS_MAX || (st->tex_psm != 4 && st->tex_psm != 5)) return 0;
    const float cap = font_hd_cap_px();
    if (cap <= 0) return 0;
    const int ns = nverts / 6;
    static float pen[RS_MAX], adv[RS_MAX], sc[RS_MAX], y0[RS_MAX], nx[RS_MAX];
    static uint32_t col[RS_MAX];
    static uint8_t ok[RS_MAX], used[RS_MAX];
    int any = 0;
    for (int i = 0; i < ns; i++) {
        const psp_gpu_vertex *q = v + i * 6;   /* sprite: TL, TR, BL, TR, BR, BL */
        ok[i] = 0; used[i] = 0;
        if (q[0].y != q[1].y || q[0].x != q[2].x || q[1].x == q[0].x) continue;
        float u0 = q[0].u, u1 = q[1].u, v0 = q[0].v, v1 = q[2].v;
        if (fabsf(u1) <= 1.5f && fabsf(v1) <= 1.5f) { u0 *= (float)st->tex_w; u1 *= (float)st->tex_w; v0 *= (float)st->tex_h; v1 *= (float)st->tex_h; }
        if (u1 == u0) continue;
        float pu, a;
        if (!font_hd_sprite_letter(st->tex_addr, u0, v0, u1, v1, &pu, &a)) continue;
        sc[i] = (q[1].x - q[0].x) / (u1 - u0);
        pen[i] = q[0].x + (pu - u0) * sc[i];
        adv[i] = a * sc[i];
        y0[i] = q[0].y;
        col[i] = ((uint32_t)(q[0].r * 255.0f) << 24) ^ ((uint32_t)(q[0].g * 255.0f) << 16) ^ ((uint32_t)(q[0].b * 255.0f) << 8) ^ (uint32_t)(q[0].a * 255.0f);
        nx[i] = pen[i];
        ok[i] = 1; any = 1;
    }
    if (!any) return 0;
    /* lines: sprites of one colour on one baseline, in draw order, pen moving right */
    static int line[RS_MAX];
    for (int i = 0; i < ns; i++) {
        if (!ok[i] || used[i]) continue;
        int n = 0;
        line[n++] = i; used[i] = 1;
        for (int j = i + 1; j < ns; j++) {
            if (!ok[j] || used[j] || col[j] != col[i] || fabsf(y0[j] - y0[i]) > 0.5f) continue;
            if (pen[j] <= pen[line[n - 1]]) break;
            line[n++] = j; used[j] = 1;
        }
        /* words: a gap wider than the letter's own advance plus a quarter of a capital */
        int w0 = 0;
        for (int k = 1; k <= n; k++) {
            const int a = line[k - 1];
            const int brk = k == n || pen[line[k]] - pen[a] > adv[a] + cap * 0.25f * sc[a];
            if (!brk) continue;
            /* word line[w0..k-1]: exactly the game's span, shared out by the font's own advances,
               so letters sit evenly and the word never grows into its neighbours or out of its box */
            const int f = line[w0], l = line[k - 1];
            float run = 0;
            for (int m = w0; m < k - 1; m++) run += adv[line[m]];
            const float span = pen[l] - pen[f];
            /* the difference is shared out equally between the gaps, not in proportion to the
               advances: the ink keeps its width, so scaling took the most space from wide letters
               and left a thin gap after w or h and a wide one after i or l */
            if (run > 0 && span > 0 && k - 1 > w0) {
                const float extra = (span - run) / (float)(k - 1 - w0);
                float c = 0;
                for (int m = w0; m < k; m++) { nx[line[m]] = pen[f] + c + extra * (float)(m - w0); c += adv[line[m]]; }
            }
            w0 = k;
        }
    }
    memcpy(g_rs_v, v, (size_t)nverts * sizeof *v);
    for (int i = 0; i < ns; i++) {
        if (!ok[i]) continue;
        const float d = nx[i] - pen[i];
        if (d == 0) continue;
        for (int k = 0; k < 6; k++) g_rs_v[i * 6 + k].x += d;
    }
    n_respaced++;
    *out = g_rs_v;
    return 1;
}

/* the game's depth clear over the whole picture, in one draw of flat pieces that leave no gap */
static int clears_all(const psp_gpu_state *st, const psp_gpu_vertex *v, int nverts) {
    if (!st->clear || !(st->clear_which & 4) || !st->zb_stride || !st->through || st->sx0 > 0 || st->sy0 > 0 || st->sx1 < 479 || st->sy1 < 271 || nverts % 6) return 0;
    double area = 0;
    for (int i = 0; i < nverts; i += 3) {
        const psp_gpu_vertex *a = &v[i], *b = &v[i + 1], *c = &v[i + 2];
        for (int k = 0; k < 3; k++) if (v[i + k].x < 0 || v[i + k].y < 0 || v[i + k].x > 512 || v[i + k].y > 512) return 0;
        double t = ((double)b->x - a->x) * ((double)c->y - a->y) - ((double)c->x - a->x) * ((double)b->y - a->y);
        area += (t < 0 ? -t : t) / 2;
    }
    float x0 = 1e9f, y0 = 1e9f, x1 = -1, y1 = -1;
    for (int i = 0; i < nverts; i++) { if (v[i].x < x0) x0 = v[i].x; if (v[i].x > x1) x1 = v[i].x; if (v[i].y < y0) y0 = v[i].y; if (v[i].y > y1) y1 = v[i].y; }
    return x0 <= 0 && y0 <= 0 && x1 >= 480 && y1 >= 272 && area >= ((double)x1 - x0) * ((double)y1 - y0) - 0.5;
}

static void rows_apply(void) {
    const int rows = g_rows_want;
    g_rows_want = 0;
    for (int i = 0; i < MAX_RT; i++) if (g_rt[i].used && g_rt[i].dirty) { g_rb_reason = 5; rt_readback(&g_rt[i]); }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    for (int i = 0; i < MAX_RT; i++) if (g_rt[i].used) rt_free(&g_rt[i]);
    for (int i = 0; i < MAX_DEPTH; i++) {
        depth_entry *d = &g_depth[i];
        if (d->rb) glDeleteRenderbuffers(1, &d->rb);
        for (int k = 0; k < IP_K; k++) if (d->rb2[k]) glDeleteRenderbuffers(1, &d->rb2[k]);
        memset(d, 0, sizeof *d);
    }
    gl_ge_set_render_rows(rows);
    fprintf(stderr, "gl: measuring at %d rows\n", rows);
}

static int gl_draw_inner(const psp_gpu_state *st_in, const psp_gpu_vertex *v_in, int nverts) {
    tl_flush();
    if (nverts <= 0 || (uint32_t)nverts > VB_VERTS) return 1;
    if (g_rows_want && !g_ip && clears_all(st_in, v_in, nverts)) rows_apply();
    g_clear_all = clears_all(st_in, v_in, nverts);
    if ((st_in->through || st_in->clear) && !g_ip) { sh_late(st_in); bl_late(st_in); }
    bl_note(st_in);
    if (st_in->clear && (st_in->clear_which & 4)) sh_frame();
    if (sh_is_decal_cpu(st_in, nverts)) { n_sh_hidden++; return 0; }
    sh_note_dark(st_in, nverts, "cpu");
    psp_gpu_state st_ui;
    psp_gpu_vertex *v_ui = NULL;
    const int ui = ui_scale_draw(st_in, v_in, nverts, &st_ui, &v_ui);
    const psp_gpu_state *st = ui ? &st_ui : st_in;
    const psp_gpu_vertex *v = ui ? v_ui : v_in;
    {
        const psp_gpu_vertex *rv;
        if (text_respace(st, v, nverts, &rv)) v = rv;
    }
    {
        static psp_gpu_state st_asp;
        const psp_gpu_vertex *av;
        if (asp_cpu(st, v, nverts, &st_asp, &av)) { st = &st_asp; v = av; }
    }
    depth_entry *d;
    GLuint tex;
    float uvs[2];
    g_cover = cover_cpu(st, v, nverts);
    rt_entry *t = draw_target(st, &d, &tex, uvs);
    if (!t) return 1;

    GLint first;
    glBindBuffer(GL_ARRAY_BUFFER, g_vb);
#ifdef PSP2I_GLES
    /* Writing into a buffer that queued draws still use makes Adreno wait for the GPU
       (map and glBufferSubData alike): one full sync per draw. Give each draw fresh
       storage instead, as PPSSPP's GL backend does. Interpolation replays old ranges
       of the stream buffer, so it keeps the old path; PSP2I_VB_STREAM=1 forces it. */
    if (g_vring.map) {
        first = (GLint)(ring_put(&g_vring, v, (uint32_t)nverts * (uint32_t)sizeof(psp_gpu_vertex), sizeof(psp_gpu_vertex))
                        / sizeof(psp_gpu_vertex));
        goto uploaded;
    }
    static int orphan = -1;
    if (orphan < 0) { const char *e = getenv("PSP2I_VB_STREAM"); orphan = !(e && e[0] == '1'); }
    if (orphan && !g_ip) {
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)nverts * (GLsizeiptr)sizeof(psp_gpu_vertex), v, GL_STREAM_DRAW);
        g_vb_pos = VB_VERTS; /* the stream path reallocates the full buffer first */
        first = 0;
        goto uploaded;
    }
#endif
    if (g_vb_pos + (uint32_t)nverts > VB_VERTS) {
        twin_flush();
        glBindBuffer(GL_ARRAY_BUFFER, g_vb);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)VB_VERTS * (GLsizeiptr)sizeof(psp_gpu_vertex), NULL, GL_STREAM_DRAW);
        g_vb_pos = 0;
    }
#ifdef PSP2I_GLES

    {
        const GLsizeiptr n = (GLsizeiptr)nverts * (GLsizeiptr)sizeof(psp_gpu_vertex);
        /* Adreno waits for the GPU on every glMapBufferRange here, unsynchronized or not:
           one full CPU/GPU sync per draw. glBufferSubData into the unused part of the
           stream buffer does not wait, so map only when asked (PSP2I_VB_MAP=1). */
        static int use_map = -1;
        if (use_map < 0) { const char *e = getenv("PSP2I_VB_MAP"); use_map = e && e[0] == '1'; }
        void *dst = !use_map ? NULL
                  : glMapBufferRange(GL_ARRAY_BUFFER, (GLintptr)g_vb_pos * (GLintptr)sizeof(psp_gpu_vertex), n,
                                     GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT | GL_MAP_INVALIDATE_RANGE_BIT);
        if (dst) {
            memcpy(dst, v, (size_t)n);
            glUnmapBuffer(GL_ARRAY_BUFFER);
        } else {
            glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)g_vb_pos * (GLintptr)sizeof(psp_gpu_vertex), n, v);
        }
    }
#else
    glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)g_vb_pos * (GLintptr)sizeof(psp_gpu_vertex),
                    (GLsizeiptr)nverts * (GLsizeiptr)sizeof(psp_gpu_vertex), v);
#endif
    first = (GLint)g_vb_pos;
    g_vb_pos += (uint32_t)nverts;
#ifdef PSP2I_GLES
uploaded:
#endif

    draw_state(st, t, d, tex, dp_pick(st, tex), uvs);
    glBindVertexArray(g_vao);
    glDrawArrays(GL_TRIANGLES, first, nverts);
    if (g_ip && twin_ready(t)) {
        tq_entry *q = tq_add(t);
        q->kind = 0; q->st = *st; q->d = d; q->uvs[0] = uvs[0]; q->uvs[1] = uvs[1];
        memcpy(q->tex, g_view2, sizeof q->tex);
        q->first = first; q->count = nverts;
    }

    float ymin = 1e9f, ymax = -1e9f;
    for (int i = 0; i < nverts; i++) { if (v[i].y < ymin) ymin = v[i].y; if (v[i].y > ymax) ymax = v[i].y; }
    draw_rows(t, st, ymin, ymax);
    n_draws++;
    n_tris += (uint64_t)nverts / 3;
    return 0;
}

#define TLB_VBYTES (4u << 20)
#define TLB_IDX    (1u << 20)
static uint8_t  g_tlb_v[TLB_VBYTES];
static uint32_t g_tlb_i[TLB_IDX];
static struct {
    int on, self, cull;
    psp_gpu_state st;
    float u[PSP_TL_NU * 4];
    float up[PSP_TL_NU * 4];
    int32_t i[PSP_TL_NI * 4];
    rt_entry *t;
    depth_entry *d;
    GLuint tex, tex2[IP_K];
    float uvs[2];
    uint32_t base, stride, vend;
    int nidx;
    int hair;   /* drawn with a hair texture */
    int line;   /* drawn with an armor line texture */
} B;
static uint64_t n_tl_gl_draws, n_tl_merged;

/* GPU vertex work on or off; read per draw on the GE thread, so the setting applies at once.
   The GPU path is set up at start either way; a draw it declines goes to the CPU path. */
static volatile int g_gpu_vertex = 1;
void gl_ge_set_gpu_vertex(int on) { g_gpu_vertex = on != 0; }

static int tl_solid(const psp_gpu_state *st, GLuint tex, const GLint *li, const float *u, const uint8_t *v, uint32_t stride, const uint32_t *idx, int nidx);
/* debug_skip=N leaves one kind of 3D draw out, to see what it costs: 1 solid, 2 see-through that writes depth,
   3 see-through that does not, 4 added light, 5 lit models, 6 cut-outs without blending; 9 all 3D */
static volatile int g_skip;
void gl_ge_debug_skip(int n) { g_skip = n; fprintf(stderr, "gl: skip %d\n", n); }
static int tl_skip(const psp_gpu_state *st, const GLint *li, int solid) {
    if (g_skip == 10) return st->fb_stride <= 256;
    if (g_skip == 9) return 1;
    if (li[4 * PSP_TL_I_LAYOUT2 + 1] & 1) return g_skip == 5;
    if (solid) return g_skip == 1;
    if (!st->blend) return g_skip == 6;
    if (st->bdst != 3) return g_skip == 4;
    return g_skip == (st->zwrite ? 2 : 3);
}
static void tl_flush(void) {
    g_clear_all = 0;
    if (!B.on) return;
    B.on = 0;
    const uint32_t vb = (B.vend + 3u) & ~3u, ib = (uint32_t)B.nidx * 4u;
    uint32_t vfirst, ifirst;
    if (g_tlvring.map) {
        vfirst = ring_put(&g_tlvring, g_tlb_v, vb, 4);
        ifirst = ring_put(&g_tliring, g_tlb_i, ib, 4);
        glBindVertexArray(g_tlvao);
        goto tl_uploaded;
    }
    if (g_tlq_n && (g_tlvb_pos + vb > g_tlvb_bytes || g_tlib_pos + ib > TLIB_BYTES)) twin_flush();
    glBindBuffer(GL_TEXTURE_BUFFER, g_tlvb);
    if (g_tlvb_pos + vb > g_tlvb_bytes) {
        glBufferData(GL_TEXTURE_BUFFER, (GLsizeiptr)g_tlvb_bytes, NULL, GL_STREAM_DRAW);
        g_tlvb_pos = 0;
        sh_frame();
    }
    glBufferSubData(GL_TEXTURE_BUFFER, (GLintptr)g_tlvb_pos, (GLsizeiptr)vb, g_tlb_v);
    vfirst = g_tlvb_pos;
    g_tlvb_pos += vb;
    glBindVertexArray(g_tlvao);
    if (g_tlib_pos + ib > TLIB_BYTES) {
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)TLIB_BYTES, NULL, GL_STREAM_DRAW);
        g_tlib_pos = 0;
        sh_frame();
    }
    glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, (GLintptr)g_tlib_pos, (GLsizeiptr)ib, g_tlb_i);
    ifirst = g_tlib_pos;
    g_tlib_pos += ib;
tl_uploaded:;

    GLint li[PSP_TL_NI * 4];
    memcpy(li, B.i, sizeof li);
    li[4 * PSP_TL_I_LAYOUT0 + 1] = (GLint)(vfirst + B.base);
    if ((g_lift || g_lift_pct) && !B.st.through && !B.st.clear && B.st.zwrite && B.st.ztest && (!B.st.blend || (B.st.bsrc == 2 && B.st.bdst == 3 && B.st.beq == 0)) &&
        !(li[4 * PSP_TL_I_LAYOUT2 + 1] & 1) && ((li[4 * PSP_TL_I_LAYOUT0 + 2] >> 2) & 7) != 0 && ((li[4 * PSP_TL_I_LAYOUT0 + 2] >> 7) & 3) == 2)
        li[4 * PSP_TL_I_LAYOUT2 + 1] |= (g_lift_pct ? g_lift_pct : g_lift == 2 ? 90 : 50) << 8;
    const psp_gpu_state *ds = &B.st;
    static psp_gpu_state solid_st;
    if (!g_ip && !B.line && !g_bll_replay && tl_solid(&B.st, B.tex, li, B.u, g_tlb_v + B.base, B.stride, g_tlb_i, B.nidx)) {
        solid_st = B.st;
        solid_st.blend = 0; solid_st.atest = 0;
        ds = &solid_st;
    }
    if (g_skip && !B.st.clear && tl_skip(&B.st, li, ds == &solid_st)) return;
    tl_pick(li, ds, B.tex);
    draw_state(ds, B.t, B.d, B.tex, &g_tlp, B.uvs);
    tl_send_u(B.u);
    tl_send_tips(&B.st);
    {
        float cl[4];
        sh_char_light(&B.st, li, cl);
        if ((cl[3] > 0.0f || g_tl_cl_sent[3] > 0.0f) && memcmp(cl, g_tl_cl_sent, sizeof cl)) { glUniform4f(u_tl_cl, cl[0], cl[1], cl[2], cl[3]); memcpy(g_tl_cl_sent, cl, sizeof cl); }   /* a new program starts with zeros */
        float rf[4];
        sh_reflect(li, cl, rf);
        if ((rf[3] > 0.0f || g_tl_rf_sent[3] > 0.0f || cl[3] > 1.5f) && memcmp(rf, g_tl_rf_sent, sizeof rf)) { glUniform4f(u_tl_rf, rf[0], rf[1], rf[2], rf[3]); memcpy(g_tl_rf_sent, rf, sizeof rf); }
    }
    if (g_bll_replay) { bl_line_state(); g_roomlt_st = 0; tl_issue(li, ifirst, B.nidx, B.cull); return; }
    /* Dark curtain: some areas (the seabed relic) hang a near-black see-through band in front of the camera that slides
       over the picture when the view tilts up. Graphics > Dark curtain = Removed leaves that one batch out. It is told
       apart by all of: untextured, plain alpha blend, no depth write, 24 vertices of colour + float position, 36 indices,
       and a first vertex that is black and almost opaque. */
    if (g_curtain_off && !B.st.tex && B.st.blend && B.st.bsrc == 2 && B.st.bdst == 3 && B.st.beq == 0 && !B.st.zwrite && !B.st.through &&
        B.nidx == 36 && vb == 384 && li[4 * PSP_TL_I_LAYOUT0 + 2] == 0x19C) {
        const uint8_t *c0 = (const uint8_t *)g_tlb_v;
        if (c0[0] < 16 && c0[1] < 16 && c0[2] < 16 && c0[3] >= 0xE0) {
            if (!g_curtain_said) { g_curtain_said = 1; fprintf(stderr, "gl: dark curtain: the camera-near band (alpha %02X) is left out\n", c0[3]); }
            return;
        }
    }
    if (g_dbg_band && !B.st.tex && B.st.blend && B.st.bsrc == 2 && B.st.bdst == 3 && B.st.beq == 0 && !B.st.zwrite && !B.st.through && B.nidx == 36) {
        if (g_dbg_band_said < 2) {
            g_dbg_band_said++;
            char hx[3 * 96 + 1]; int n = 0;
            for (int k = 0; k < 96 && (size_t)k < vb; k++) n += snprintf(hx + n, sizeof hx - (size_t)n, "%02X ", ((const uint8_t *)g_tlb_v)[k]);
            fprintf(stderr, "gl: band layer: vertex type %X, stride %d, %u bytes, ztest %d, first bytes %s\n", li[4 * PSP_TL_I_LAYOUT0 + 2], li[4 * PSP_TL_I_LAYOUT0], (unsigned)vb, B.st.ztest, hx);
        }
        if (g_dbg_band == 2) return;
    }
    if (g_roomlt_st && (li[4 * PSP_TL_I_LAYOUT0 + 2] & 0x1FF) == (6 << 2 | 2 << 7) && rl_keep()) return;   /* drawn softened at the end of the scene */
    tl_issue(li, ifirst, B.nidx, B.cull);
    if (B.line) bl_line_keep();
    if ((g_sh_mode || g_sh_char || g_cap_on) && !g_ip) {
        if (frame_no() % 61u) sh_note(li, ifirst);
        else {   /* one picture in 61: what noting the casters costs this thread */
            if (g_tm_note_at != frame_no()) { g_tm_note_at = frame_no(); g_tm_note_frames++; }
            const uint64_t t0 = tm_now(); sh_note(li, ifirst); g_tm_note_ns += tm_now() - t0;
        }
    }
    if (g_ip && twin_ready(B.t)) {
        tq_entry *q = tq_add(B.t);
        q->kind = 1; q->st = B.st; q->d = B.d; q->uvs[0] = B.uvs[0]; q->uvs[1] = B.uvs[1];
        memcpy(q->tex, B.tex2, sizeof q->tex);
        memcpy(q->li, li, sizeof q->li);
        q->first = (GLint)ifirst; q->count = B.nidx; q->cull = B.cull;
        memcpy(q->u, B.u, sizeof q->u);
        memcpy(q->up, B.up, sizeof q->up);
        g_tlq_n++;
    }
}

static void tl_send_u(const float *u) {
    for (int k = 0; k < 4; k++) {
        const int first = TL_GROUPS[k][0], n = TL_GROUPS[k][1];
        const size_t bytes = (size_t)n * 4 * sizeof(float);
        if (g_tl_sent && !memcmp(g_tl_sent_u + 4 * first, u + 4 * first, bytes)) continue;
        glUniform4fv(u_tl_group[k], n, u + 4 * first);
        memcpy(g_tl_sent_u + 4 * first, u + 4 * first, bytes);
    }
}

static void tl_issue(const GLint *li, uint32_t ifirst, int nidx, int cull) {
    if (!g_tl_sent || memcmp(g_tl_sent_i, li, sizeof g_tl_sent_i)) {
        glUniform4iv(u_tl_li, PSP_TL_NI, li);
        memcpy(g_tl_sent_i, li, sizeof g_tl_sent_i);
    }
    g_tl_sent = 1;
    glActiveTexture(GL_TEXTURE0 + 2);
    glBindTexture(GL_TEXTURE_BUFFER, g_tltex);
    glActiveTexture(GL_TEXTURE0);

    if (cull) {
        glEnable(GL_CULL_FACE);
        glFrontFace(GL_CCW);
        glCullFace(cull == 1 ? GL_FRONT : GL_BACK);
    }
    if (g_round_on) {
        if (g_tlv[1].rc_sent != cull + 1) { glUniform4f(g_tlv[1].rc, (float)cull, 0, 0, 0); g_tlv[1].rc_sent = cull + 1; }
        if (g_round_tune) { g_round_tune = 0; glUniform4f(g_tlv[1].rnd, 1.0f, g_round_max, g_round_px, g_round_alpha); fprintf(stderr, "gl: rounding: up to %.0f pieces, %.0f px each, strength %.2f\n", (double)g_round_max, (double)g_round_px, (double)g_round_alpha); }
    }
    glDrawElements(g_round_on ? 0x000E /* GL_PATCHES */ : GL_TRIANGLES, nidx, GL_UNSIGNED_INT, (const void *)(uintptr_t)ifirst);
    if (g_roomlt_st && (li[4 * PSP_TL_I_LAYOUT0 + 2] & 0x1FF) == (6 << 2 | 2 << 7)) {   /* colour 4444, 16-bit positions, nothing else */
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_COLOR, GL_ONE, GL_ZERO);
        for (int k = 0; k < g_roomlt; k++) glDrawElements(g_round_on ? 0x000E : GL_TRIANGLES, nidx, GL_UNSIGNED_INT, (const void *)(uintptr_t)ifirst);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ONE, GL_ZERO);
        if (!g_roomlt_said) { g_roomlt_said = 1; fprintf(stderr, "gl: room lights: a light pass of %d triangles drawn %d more times\n", nidx / 3, g_roomlt); }
    }
    if (cull) glDisable(GL_CULL_FACE);
    n_tl_gl_draws++;
}

/* Which of the two programs draws this: the rounding one only for what it can round, things with directions
   (the splitter costs time on every triangle it is given, the whole map included). Each program has its own
   uniform locations and remembers what it was last sent. */
/* nothing on this picture asks for more than the lean programs do */
static int tl_lean(const psp_gpu_state *st, GLuint tex) {
    if (!g_lean || st->clear) return 0;
    if (tex && tex < FX_TEX_N && st->tex) {
        const uint32_t *m = g_fx_map[tex];
        if ((g_fx_recol[tex] && st->blend) || g_fx_boost[tex] || m[0] || m[2]) return 0;
    }
    const int fog = st->fog && !st->through && !g_dbg_nofog, mod = g_lean > 1 && (!st->tex || (st->tfunc == 0 && st->trgba && !st->tdbl));
    int cut = st->atest && st->afunc != 1;
    const int step = (st->afunc == 6 || st->afunc == 7) && (st->amask & 0xFF) == 0xFF;
    /* "nothing at alpha 0" on something laid over the picture by its alpha: such a pixel adds nothing anyway, so the
       test goes, if the draw writes neither depth nor the picture's own alpha */
    if (cut && ((st->afunc == 6 && st->aref == 0) || (st->afunc == 7 && st->aref <= 1)) && step && st->blend && st->beq == 0 && st->bsrc == 2 && (st->bdst == 3 || st->bdst == 10) &&
        !(st->bdst == 10 && (st->fixb & 0xFFFFFF) != 0xFFFFFF) && (st->fb_fmt == 0 || st->mask_a == 0xFF) && !(st->ztest && st->zwrite)) { cut = 0; n_cut_free++; }
    return mod && (!cut || step) ? 4 + cut + (fog ? 2 : 0) + (st->tex ? 0 : 4) : 2 + cut;
}
/* Much of the game's scenery is drawn "see-through" with an empty-pixel test although nothing in it is: every texture
   pixel and every corner has alpha 255. Drawn as a solid surface the picture is the same, and phone GPUs that leave
   out hidden pixels before shading them can do so, which blending and the test prevent. */
static volatile int g_solid = 1;
static uint64_t n_solid, n_solid_tex, n_solid_vtx, n_solid_no;
void gl_ge_debug_solid(int on) { g_solid = on; fprintf(stderr, "gl: solid scenery %d\n", on); }
static int tl_solid(const psp_gpu_state *st, GLuint tex, const GLint *li, const float *u, const uint8_t *v, uint32_t stride, const uint32_t *idx, int nidx) {
    if (!g_solid || st->clear || st->through || !tl_lean(st, tex)) return 0;
    if (!st->blend && !(st->atest && st->afunc != 1)) return 0;
    if (st->blend && !(st->beq == 0 && st->bsrc == 2 && st->bdst == 3)) return 0;
    if (st->atest && st->afunc != 1 && !(st->afunc == 6 && (st->aref & st->amask & 0xFF) < (st->amask & 0xFF)) && st->afunc != 7) return 0;
    if (st->tex && st->trgba && !(tex && tex < FX_TEX_N && g_fx_solid[tex])) { n_solid_tex++; return 0; }
    const int co = li[4 * PSP_TL_I_LAYOUT1 + 2], fc = (li[4 * PSP_TL_I_LAYOUT0 + 2] >> 2) & 7, lit = li[4 * PSP_TL_I_LAYOUT2 + 1] & 1;
    if (lit && u[4 * PSP_TL_U_GLOBAL + 3] < 1.0f) { n_solid_no++; return 0; }
    if (co < 0 || (lit && !(li[4 * PSP_TL_I_LIGHT + 1] & 1))) {
        if (u[4 * PSP_TL_U_AMBIENT + 3] < 1.0f) { n_solid_no++; return 0; }
    } else if (fc != 4) {
        const uint32_t at = (uint32_t)co + (fc == 7 ? 3u : 1u), m = fc == 7 ? 0xFFu : fc == 6 ? 0xF0u : 0x80u;
        uint32_t a = 0xFF;
        for (int i = 0; i < nidx; i++) a &= v[at + idx[i] * stride];
        if ((a & m) != m) { n_solid_vtx++; return 0; }
    }
    n_solid++;
    return 1;
}
static const draw_prog *dp_pick(const psp_gpu_state *st, GLuint tex) {
    const int k = tl_lean(st, tex);
    const draw_prog *p = k && g_dpv[k].prog ? &g_dpv[k] : &g_dp;
    n_lean2d[p == &g_dp ? 0 : k]++;
    return p;
}
/* ---- hair tips (tint_mod.h) ---- */

/* How far down a character's hair reaches, from the points themselves: the lowest of all its pieces in the last frame.
   Up is x in most styles (the crown at 2.3); in those made as part of a whole body it is y. */
static struct { uint32_t tex; int y; float low, top, low1, top1; uint64_t f; } g_hair[TINT_FADES];
static void hair_measure(uint32_t tex, const psp_gpu_tl *tl) {
    const int32_t *I = tl->i;
    const uint32_t stride = (uint32_t)I[4 * PSP_TL_I_LAYOUT0], at = (uint32_t)I[4 * PSP_TL_I_LAYOUT0 + 1] + (uint32_t)I[4 * PSP_TL_I_LAYOUT2];
    if (((I[4 * PSP_TL_I_LAYOUT0 + 2] >> 7) & 3) != 2 || !tl->nverts) return;   /* 16-bit points: all hair has them */
    const float *u = tl->u, *m = u + 4 * PSP_TL_U_BONES;
    float k = sqrtf(u[0] * u[0] + u[4] * u[4] + u[8] * u[8]) / 32768.0f;
    if (I[4 * PSP_TL_I_LAYOUT2 + 1] & 2) k *= sqrtf(m[0] * m[0] + m[4] * m[4] + m[8] * m[8]);
    int lo[2] = { 32767, 32767 }, hi[2] = { -32768, -32768 };
    for (uint32_t i = 0; i < (uint32_t)tl->nverts; i++) {
        int16_t p[2];
        memcpy(p, tl->vdata + at + i * stride, sizeof p);
        for (int j = 0; j < 2; j++) { if (p[j] < lo[j]) lo[j] = p[j]; if (p[j] > hi[j]) hi[j] = p[j]; }
    }
    int e = 0;
    for (int i = 0; i < TINT_FADES; i++) { if (g_hair[i].tex == tex) { e = i; break; } if (g_hair[i].f < g_hair[e].f) e = i; }
    const int y = lo[1] > 0 && (float)lo[1] * k > 5;   /* a whole body's: the head is far above its zero */
    const float low = (float)lo[y] * k, top = (float)hi[y] * k;
    const uint64_t f = frame_no();
    const int fresh = g_hair[e].tex != tex || g_hair[e].y != y;
    if (fresh) { g_hair[e].tex = tex; g_hair[e].y = y; g_hair[e].low1 = low; g_hair[e].top1 = top; }
    if (fresh || g_hair[e].f != f) {
        if (!fresh) { g_hair[e].low1 = g_hair[e].low; g_hair[e].top1 = g_hair[e].top; }
        g_hair[e].low = low; g_hair[e].top = top; g_hair[e].f = f;
    } else { g_hair[e].low = fminf(g_hair[e].low, low); g_hair[e].top = fmaxf(g_hair[e].top, top); }
}
static void tl_send_tips(const psp_gpu_state *st) {
    static float was[12];
    static GLint hg = -2, hc, hr;
    tint_fade t;
    if (g_prog_on != TL_TIPS || !tint_fade_of(st->tex_addr, &t)) return;
    if (hg == -2) { const GLuint p = g_tlv[TL_TIPS].p.prog; hg = glGetUniformLocation(p, "HG"); hc = glGetUniformLocation(p, "HC"); hr = glGetUniformLocation(p, "HR"); }
    float low = 0, top = 2.3f;
    int y = 0;
    for (int i = 0; i < TINT_FADES; i++) if (g_hair[i].tex == t.tex) {
        y = g_hair[i].y; low = fminf(g_hair[i].low, g_hair[i].low1);
        if (y) top = fmaxf(g_hair[i].top, g_hair[i].top1);
    }
    const float len = fmaxf(top - low, 0.5f);
    const float v[12] = { len * t.start - top, len * fminf(t.start + 0.6f, 1.0f) - top, (float)y, 0, t.tip[0], t.tip[1], t.tip[2], 0, t.root[0], t.root[1], t.root[2], 0 };
    if (!memcmp(v, was, sizeof v)) return;
    memcpy(was, v, sizeof v);
    glUniform4f(hg, v[0], v[1], v[2], 0); glUniform4f(hc, v[4], v[5], v[6], 0); glUniform4f(hr, v[8], v[9], v[10], 0);
}
/* a shader with its TIPS parts: the word goes in after the #version line */
static char *tips_src(const char *src) {
    static const char DEF[] = "#define TIPS\n";
    const char *nl = strchr(src, '\n');
    char *o = nl ? malloc(strlen(src) + sizeof DEF) : NULL;
    if (!o) return NULL;
    const size_t n = (size_t)(nl + 1 - src);
    memcpy(o, src, n); memcpy(o + n, DEF, sizeof DEF - 1); strcpy(o + n + sizeof DEF - 1, nl + 1);
    return o;
}

static void tl_pick(const GLint *li, const psp_gpu_state *st, GLuint tex) {
    const int rnd = g_round && g_tlv[1].p.prog && li[4 * 1 + 3] >= 0;   /* anything with directions: the passes over one surface must all move alike */
    static int said = -1;
    if ((g_round != 0) != said) { said = g_round != 0; fprintf(stderr, "gl: rounding %s\n", said ? (g_tlv[1].p.prog ? "on" : "wanted, but unavailable") : "off"); }
    tint_fade hair;
    int want = tint_fades && tint_fade_of(st->tex_addr, &hair) && g_tlv[TL_TIPS].p.prog ? TL_TIPS : rnd ? 1 : g_sh_char ? 0 : tl_lean(st, tex);
    if (!g_tlv[want].p.prog) want = 0;
    n_lean[want]++;
    if (want == g_prog_on) return;
    const int old = g_prog_on;
    memcpy(g_tlv[old].sent_u, g_tl_sent_u, sizeof g_tl_sent_u); memcpy(g_tlv[old].sent_i, g_tl_sent_i, sizeof g_tl_sent_i);
    memcpy(g_tlv[old].cl_sent, g_tl_cl_sent, sizeof g_tl_cl_sent); memcpy(g_tlv[old].rf_sent, g_tl_rf_sent, sizeof g_tl_rf_sent);
    g_tlv[old].sent = g_tl_sent;
    g_prog_on = want; g_round_on = want == 1;
    g_tlp = g_tlv[want].p;
    u_tl_u = g_tlv[want].u; u_tl_li = g_tlv[want].li; u_tl_cl = g_tlv[want].cl; u_tl_rf = g_tlv[want].rf;
    memcpy(u_tl_group, g_tlv[want].group, sizeof u_tl_group);
    memcpy(g_tl_sent_u, g_tlv[want].sent_u, sizeof g_tl_sent_u); memcpy(g_tl_sent_i, g_tlv[want].sent_i, sizeof g_tl_sent_i);
    memcpy(g_tl_cl_sent, g_tlv[want].cl_sent, sizeof g_tl_cl_sent); memcpy(g_tl_rf_sent, g_tlv[want].rf_sent, sizeof g_tl_rf_sent);
    g_tl_sent = g_tlv[want].sent;
}

static int tl_place(uint32_t misalign, uint32_t vbytes, uint32_t *off, uint32_t *k) {
    const uint32_t s = B.stride;
    uint32_t kk = (B.vend + misalign - B.base + s - 1) / s;
    for (int t = 0; t < 4; t++, kk++) {
        const uint32_t o = B.base + kk * s - misalign;
        if ((o & 3u) == 0 && o >= B.vend && o + vbytes <= TLB_VBYTES) { *off = o; *k = kk; return 1; }
    }
    return 0;
}

#define IP_MAX   4096
#define IP_HASH  8192
#define IP_MATS  (PSP_TL_U_BONES + 24)
typedef struct { uint64_t key; float u[IP_MATS * 4]; } ip_rec;
static ip_rec   g_iprec[2][IP_MAX];
static uint16_t g_ipidx[2][IP_HASH];
static uint64_t g_ipcnt_key[IP_HASH];
static uint16_t g_ipcnt_n[IP_HASH];
static int      g_ipcur, g_ipn[2], g_ipprev_ok;
static uint64_t g_ip_frame = (uint64_t)-1;
static uint64_t n_ip_blend, n_ip_still, n_ip_new, n_ip_guard, n_ip_frames, n_ip_cam;
#define IP_VIEWS 16
static float    g_ipview[2][IP_VIEWS][12];
static float    g_ipproj[2][IP_VIEWS][16];
static int      g_ipnv[2];

static uint64_t ip_mix(uint64_t h, uint64_t v) {
    uint64_t z = (h * 31u) ^ v;
    z += 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

static void ip_frame_check(void) {
    const uint64_t f = frame_no();
    if (f == g_ip_frame) return;
    g_ipprev_ok = g_ip_frame != (uint64_t)-1 && f == g_ip_frame + 1 && g_ipn[g_ipcur] > 0;
    g_ip_frame = f;
    g_ipcur ^= 1;
    g_ipn[g_ipcur] = 0;
    g_ipnv[g_ipcur] = 0;
    memset(g_ipidx[g_ipcur], 0, sizeof g_ipidx[g_ipcur]);
    memset(g_ipcnt_n, 0, sizeof g_ipcnt_n);
    n_ip_frames++;
}

static int ip_ok43(const float *p, const float *c, float tmin) {
    float f = 0, d = 0, tc = 0, td = 0;
    for (int r = 0; r < 3; r++) {
        for (int k = 0; k < 3; k++) { const float a = c[r * 4 + k], b = p[r * 4 + k] - a; f += a * a; d += b * b; }
        const float t = c[r * 4 + 3], dt = p[r * 4 + 3] - t;
        tc += t * t; td += dt * dt;
    }
    if (d > 0.7f * 0.7f * f) return 0;
    if (tmin >= 0) { const float lim = 0.5f * sqrtf(tc) + tmin; if (td > lim * lim) return 0; }
    return 1;
}

static void ip_half(float *o, const float *p, const float *c, int n) {
    (void)c;
    for (int i = 0; i < n; i++) o[i] = p[i];
}

static void ip_blend(const psp_gpu_state *st, const psp_gpu_tl *tl, float *u2) {
    memcpy(u2, tl->u, sizeof(float) * 4 * PSP_TL_NU);
    ip_frame_check();
    uint64_t base = ip_mix(ip_mix(ip_mix((uint64_t)(uintptr_t)tl->vdata, tl->nverts), (uint64_t)(uint32_t)tl->i[4 * PSP_TL_I_LAYOUT0 + 2]),
                           ip_mix(ip_mix(st->tex_addr, st->fb_addr), (uint64_t)tl->nidx));
    if (!base) base = 1;
    uint32_t s = (uint32_t)(base >> 51) & (IP_HASH - 1);
    while (g_ipcnt_n[s] && g_ipcnt_key[s] != base) s = (s + 1) & (IP_HASH - 1);
    g_ipcnt_key[s] = base;
    const uint64_t key = ip_mix(base, g_ipcnt_n[s]++) | 1;
    const int cur = g_ipcur;
    if (g_ipn[cur] < IP_MAX) {
        ip_rec *r = &g_iprec[cur][g_ipn[cur]];
        r->key = key;
        memcpy(r->u, tl->u, sizeof r->u);
        uint32_t h = (uint32_t)(key >> 51) & (IP_HASH - 1);
        while (g_ipidx[cur][h]) h = (h + 1) & (IP_HASH - 1);
        g_ipidx[cur][h] = (uint16_t)(++g_ipn[cur]);
    }
    const float *cvv = tl->u + 4 * PSP_TL_U_VIEW;
    {
        int seen = 0;
        for (int k = 0; k < g_ipnv[cur] && !seen; k++) seen = !memcmp(g_ipview[cur][k], cvv, sizeof g_ipview[cur][k]);
        if (!seen && g_ipnv[cur] < IP_VIEWS) {
            memcpy(g_ipproj[cur][g_ipnv[cur]], tl->u + 4 * PSP_TL_U_PROJ, sizeof g_ipproj[cur][0]);
            memcpy(g_ipview[cur][g_ipnv[cur]++], cvv, sizeof g_ipview[cur][0]);
        }
    }
    if (!g_ipprev_ok) { n_ip_new++; return; }
    const int prv = cur ^ 1;
    const ip_rec *p = NULL;
    for (uint32_t h = (uint32_t)(key >> 51) & (IP_HASH - 1); g_ipidx[prv][h]; h = (h + 1) & (IP_HASH - 1)) {
        const ip_rec *q = &g_iprec[prv][g_ipidx[prv][h] - 1];
        if (q->key == key) { p = q; break; }
    }
    if (!p) {

        const float *best = NULL, *bestp = NULL;
        float bd = 0;
        for (int k = 0; k < g_ipnv[prv]; k++) {
            float d = 0;
            for (int i = 0; i < 12; i++) { const float e = g_ipview[prv][k][i] - cvv[i]; d += e * e; }
            if (!best || d < bd) { best = g_ipview[prv][k]; bestp = g_ipproj[prv][k]; bd = d; }
        }
        if (best && ip_ok43(best, cvv, 16.0f)) {
            ip_half(u2 + 4 * PSP_TL_U_VIEW, best, cvv, 12);
            const float *cp = tl->u + 4 * PSP_TL_U_PROJ;
            float f = 0, d = 0;
            for (int i = 0; i < 16; i++) { f += cp[i] * cp[i]; d += (bestp[i] - cp[i]) * (bestp[i] - cp[i]); }
            if (d <= 0.4f * 0.4f * f) ip_half(u2 + 4 * PSP_TL_U_PROJ, bestp, cp, 16);
            n_ip_cam++;
        }
        n_ip_new++;
        return;
    }
    const float *c = tl->u;
    if (!memcmp(p->u, c, sizeof p->u)) { n_ip_still++; return; }
    const float *pw = p->u + 4 * PSP_TL_U_WORLD, *cw = c + 4 * PSP_TL_U_WORLD;
    const float *pv = p->u + 4 * PSP_TL_U_VIEW, *cv = c + 4 * PSP_TL_U_VIEW;
    if (!ip_ok43(pw, cw, 16.0f) || !ip_ok43(pv, cv, 16.0f)) { n_ip_guard++; return; }
    ip_half(u2 + 4 * PSP_TL_U_WORLD, pw, cw, 12);
    ip_half(u2 + 4 * PSP_TL_U_VIEW, pv, cv, 12);
    {
        const float *pp = p->u + 4 * PSP_TL_U_PROJ, *cp = c + 4 * PSP_TL_U_PROJ;
        float f = 0, d = 0;
        for (int i = 0; i < 16; i++) { f += cp[i] * cp[i]; d += (pp[i] - cp[i]) * (pp[i] - cp[i]); }
        if (d <= 0.4f * 0.4f * f) ip_half(u2 + 4 * PSP_TL_U_PROJ, pp, cp, 16);
    }
    if (tl->i[4 * PSP_TL_I_LAYOUT2 + 1] & PSP_TL_F_SKIN)
        for (int b = 0; b < 8; b++) {
            const int o = 4 * (PSP_TL_U_BONES + 3 * b);
            if (ip_ok43(p->u + o, c + o, -1.0f)) ip_half(u2 + o, p->u + o, c + o, 12);
        }
    n_ip_blend++;
}

static char *gles32(const char *src);
#include "gl_shadow.inc"
#include "gl_bloom.inc"

static int gl_draw_tl_inner(const psp_gpu_state *st, const psp_gpu_tl *tl) {
    if (!g_tlp.prog || !g_gpu_vertex || tl->nidx <= 0) return 1;   /* 1: the CPU path draws it */
    if ((g_sh_mode || g_sh_ao) && !g_ip && sh_is_decal(st, tl) && sh_decal(st, tl)) return 0;
    sh_note_dark(st, tl->nidx, "gpu");
    bl_note(st);
    { tint_fade t; if (tint_fades && tint_fade_of(st->tex_addr, &t)) hair_measure(st->tex_addr, tl); }
    static float u2[PSP_TL_NU * 4];
    if (g_ip) ip_blend(st, tl, u2);
    const uint32_t vb = tl->vbytes, ib = (uint32_t)tl->nidx * 4u;
    if (vb > g_tlvb_bytes || vb > TLB_VBYTES || ib > TLIB_BYTES || (uint32_t)tl->nidx > TLB_IDX) return 1;
    const uint32_t misalign = (uint32_t)tl->i[4 * PSP_TL_I_LAYOUT0 + 1], stride = (uint32_t)tl->i[4 * PSP_TL_I_LAYOUT0 + 0];
    if (B.on) {
        int same = !B.self && B.cull == tl->cull && B.stride == stride && stride &&
                   (uint32_t)(B.nidx + tl->nidx) <= TLB_IDX && !memcmp(&B.st, st, sizeof *st) &&
                   !memcmp(B.u, tl->u, sizeof B.u) && (!g_ip || !memcmp(B.up, u2, sizeof B.up));
        if (same) {
            int32_t ci[PSP_TL_NI * 4];
            memcpy(ci, tl->i, sizeof ci);
            ci[4 * PSP_TL_I_LAYOUT0 + 1] = 0;
            same = !memcmp(B.i, ci, sizeof ci);
        }
        uint32_t off, k;
        if (same && tl_place(misalign, vb, &off, &k)) {
            memcpy(g_tlb_v + off, tl->vdata, vb);
            B.vend = off + vb;
            for (int j = 0; j < tl->nidx; j++) g_tlb_i[B.nidx + j] = tl->idx[j] + k;
            B.nidx += tl->nidx;
            n_draws++;
            n_tl_draws++;
            n_tl_merged++;
            n_tris += (uint64_t)tl->nidx / 3;
            return 0;
        }
        tl_flush();
    }
    depth_entry *d;
    GLuint tex;
    float uvs[2];
    g_tex_self = 0; g_tex_hair = 0; g_tex_line = 0; g_tex_stars = 0;
    g_cover = cover_tl(st, tl);
    rt_entry *t = draw_target(st, &d, &tex, uvs);
    if (!t) return 1;
    B.on = 1; B.hair = g_tex_hair; B.line = g_tex_line;
    B.self = g_tex_self;
    B.cull = tl->cull;
    B.st = *st;
    if (g_tex_stars) B.st.zwrite = 0;
    memcpy(B.u, tl->u, sizeof B.u);
    memcpy(B.i, tl->i, sizeof B.i);
    B.i[4 * PSP_TL_I_LAYOUT0 + 1] = 0;
    B.t = t; B.d = d; B.tex = tex; B.uvs[0] = uvs[0]; B.uvs[1] = uvs[1];
    memcpy(B.tex2, g_view2, sizeof B.tex2);
    if (g_ip) memcpy(B.up, u2, sizeof B.up);
    memcpy(g_tlb_v, tl->vdata, vb);
    B.base = misalign; B.stride = stride; B.vend = vb;
    memcpy(g_tlb_i, tl->idx, ib);
    B.nidx = tl->nidx;
    draw_rows(t, st, (float)st->sy0, (float)st->sy1);
    n_draws++;
    n_tl_draws++;
    n_tris += (uint64_t)tl->nidx / 3;
    return 0;
}

static void gl_sync_vram(uint32_t addr, uint32_t bytes) {
    tl_flush();
    if ((addr & 0x0F000000u) != 0x04000000u) return;
    uint32_t a0 = vram_off(addr), a1 = a0 + bytes;
    for (int i = 0; i < MAX_RT; i++)
        if (g_rt[i].used && g_rt[i].dirty && overlaps(a0, a1, g_rt[i].off, rt_end(&g_rt[i])))
            { g_rb_reason = 5; rt_readback(&g_rt[i]); }
}

static void gl_vram_written(uint32_t addr, uint32_t bytes) {
    tl_flush();
    if ((addr & 0x0F000000u) != 0x04000000u) return;
    uint32_t a0 = vram_off(addr), a1 = a0 + bytes;
    for (int i = 0; i < MAX_RT; i++)
        if (g_rt[i].used && overlaps(a0, a1, g_rt[i].off, rt_end(&g_rt[i])))
            g_rt[i].check_frame = (uint64_t)-1;
}

static void gl_cpu_access(uint32_t off, uint32_t size) {
    const uint32_t a0 = off, a1 = off + size > VRAM_SIZE ? VRAM_SIZE : off + size;
    if (a0 >= a1) return;
    const uint32_t p0 = a0 >> PG_SHIFT, p1 = (a1 - 1) >> PG_SHIFT;
    int dirty = 0, armed = 0;
    for (uint32_t p = p0; p <= p1; p++) { dirty |= g_pg_dirty[p]; armed |= g_pg_armed[p]; }
    if (!dirty && !armed) return;
    tl_flush();
    const uint32_t q0 = p0 << PG_SHIFT, q1 = (p1 + 1) << PG_SHIFT;
    if (dirty) {
        for (int i = 0; i < MAX_RT; i++)
            if (g_rt[i].used && g_rt[i].dirty && overlaps(a0, a1, g_rt[i].off, rt_end(&g_rt[i])))
                { g_rb_reason = 6; rt_readback(&g_rt[i]); g_rt[i].check_frame = (uint64_t)-1; }
        memset(g_pg_dirty + p0, 0, p1 - p0 + 1);
        for (int i = 0; i < MAX_RT; i++) {
            const rt_entry *t = &g_rt[i];
            if (!t->used || !t->dirty) continue;
            uint32_t d0 = row_addr(t, t->dy0), d1 = row_addr(t, t->dy1);
            if (d0 < q0) d0 = q0;
            if (d1 > q1) d1 = q1;
            pages_set(g_pg_dirty, d0, d1);
        }
    }
    if (armed) {
        for (int i = 0; i < MAX_RT; i++)
            if (g_rt[i].used && overlaps(a0, a1, g_rt[i].off, rt_end(&g_rt[i])))
                g_rt[i].check_frame = (uint64_t)-1;
        memset(g_pg_armed + p0, 0, p1 - p0 + 1);
        for (int i = 0; i < MAX_RT; i++) {
            const rt_entry *t = &g_rt[i];
            if (!t->used || t->check_frame == (uint64_t)-1) continue;
            uint32_t d0 = t->off, d1 = rt_end(t);
            if (d0 < q0) d0 = q0;
            if (d1 > q1) d1 = q1;
            pages_set(g_pg_armed, d0, d1);
        }
    }
}

static void cpu_access_job(void *p) { const uint32_t *a = (const uint32_t *)p; gl_cpu_access(a[0], a[1]); }
static uint64_t n_cpu_access_calls, n_vram_waits, vram_wait_us;
static struct { uint32_t ra; uint64_t n, us; } g_vw[8];

void gl_ge_vram_waits(uint64_t *n, uint64_t *us, char *top, size_t cap) {
    *n = n_vram_waits; *us = vram_wait_us;
    top[0] = 0;
    int used[8] = { 0 };
    size_t len = 0;
    for (int r = 0; r < 3; r++) {
        int b = -1;
        for (int k = 0; k < 8; k++) if (g_vw[k].ra && !used[k] && (b < 0 || g_vw[k].us > g_vw[b].us)) b = k;
        if (b < 0) break;
        used[b] = 1;
        len += (size_t)snprintf(top + len, len < cap ? cap - len : 0, "%s%08X:%.0f", r ? " " : "", g_vw[b].ra, g_vw[b].us / 1000.0);
        if (len >= cap) break;
    }
}
static void gl_vram_hook(uint32_t off, uint32_t size) {
    if (!psp_ge_threaded() || psp_ge_on_thread()) { gl_cpu_access(off, size); return; }
    {
        const uint64_t t0 = psp_sched_now_us();
        psp_ge_wait_idle();
        const uint64_t dt = psp_sched_now_us() - t0;
        if (dt >= 20) {
            const uint32_t ra = psp_cpu.r[31];
            n_vram_waits++; vram_wait_us += dt;
            int k = 0;
            while (k < 8 && g_vw[k].ra && g_vw[k].ra != ra) k++;
            if (k == 8) { k = 0; for (int j = 1; j < 8; j++) if (g_vw[j].us < g_vw[k].us) k = j; g_vw[k].ra = ra; g_vw[k].n = 0; g_vw[k].us = 0; }
            g_vw[k].ra = ra; g_vw[k].n++; g_vw[k].us += dt;
        }
    }
    const uint32_t a1 = off + size > VRAM_SIZE ? VRAM_SIZE : off + size;
    if (off >= a1) return;
    int hit = 0;
    for (uint32_t p = off >> PG_SHIFT; p <= (a1 - 1) >> PG_SHIFT; p++) hit |= g_pg_dirty[p] | g_pg_armed[p];
    if (!hit) return;
    uint32_t a[2] = { off, size };
    n_cpu_access_calls++;
    psp_ge_call(cpu_access_job, a, 1);
}

#define PRESENT_RING 3
static GLuint g_pbo[PRESENT_RING];
static GLsync g_fence[PRESENT_RING];
static size_t g_pbo_bytes[PRESENT_RING];
static int g_present_fmt[PRESENT_RING], g_present_pending[PRESENT_RING], g_present_w[PRESENT_RING];
static uint64_t g_present_seq[PRESENT_RING], g_present_next;
static int g_present_head;
static uint64_t n_present_async, n_present_vram, n_present_kept, n_present_direct;

static void fence_drop(int k) {
    if (g_fence[k]) { glDeleteSync(g_fence[k]); g_fence[k] = NULL; }
}

static const rt_entry *g_q_t;
static uint64_t g_q_stamp;
static int g_scaled_shown;
static uint64_t n_present_skipped;

int gl_ge_present(uint32_t addr, uint32_t stride, int fmt, uint32_t *out, int w, int h) {
    tl_flush();
    if (!g_ok || (addr & 0x0F000000u) != 0x04000000u) return 0;
    rt_entry *t = rt_find(vram_off(addr), stride, fmt);
    const int ahead = t && t->dirty && t->stride == stride && t->fmt == fmt && t->w >= (uint32_t)w;
    if (!ahead) {
        for (int k = 0; k < PRESENT_RING; k++) { g_present_pending[k] = 0; fence_drop(k); }
        g_q_t = NULL;
        n_present_vram++;
        return 0;
    }

    if ((g_rs != 1.0f || g_ip) && g_scaled_shown) {
        if (t == g_q_t && t->wstamp == g_q_stamp) return 2;
        g_q_t = t;
        g_q_stamp = t->wstamp;
        n_present_skipped++;
        return 1;
    }

    if (t != g_q_t || t->wstamp != g_q_stamp) {
        g_q_t = t;
        g_q_stamp = t->wstamp;
        const int k = g_present_head;
        g_present_head = (g_present_head + 1) % PRESENT_RING;
        const size_t bytes = (size_t)w * (size_t)h * 4;
        if (!g_pbo[k]) glGenBuffers(1, &g_pbo[k]);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, g_pbo[k]);
        if (g_pbo_bytes[k] != bytes) { glBufferData(GL_PIXEL_PACK_BUFFER, (GLsizeiptr)bytes, NULL, GL_STREAM_READ); g_pbo_bytes[k] = bytes; }
        if (g_rs != 1.0f && res_ready(t->w, t->h)) {
            glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
            rs_down(t, 0, (uint32_t)h);
            glBindBuffer(GL_PIXEL_PACK_BUFFER, g_pbo[k]);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, g_res_fbo);
        } else glBindFramebuffer(GL_READ_FRAMEBUFFER, t->fbo);
        glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, (void *)0);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        fence_drop(k);
        g_fence[k] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        glFlush();
        g_present_fmt[k] = fmt;
        g_present_w[k] = w;
        g_present_pending[k] = 1;
        g_present_seq[k] = ++g_present_next;
    }
    static int verify = -1;
    if (verify < 0) verify = getenv("PSP2I_PRESENT_VERIFY") != NULL;
    int shown = 2;
    for (int pass = 0; pass < PRESENT_RING; pass++) {
        int best = -1;
        for (int k = 0; k < PRESENT_RING; k++)
            if (g_present_pending[k] == 1 && (best < 0 || g_present_seq[k] > g_present_seq[best])) best = k;
        if (best < 0) break;
        const GLenum r = glClientWaitSync(g_fence[best], verify ? GL_SYNC_FLUSH_COMMANDS_BIT : 0, verify ? 1000000000ull : 0);
        if (r == GL_TIMEOUT_EXPIRED) { g_present_pending[best] = 2; continue; }
        if (r == GL_WAIT_FAILED) break;
        glBindBuffer(GL_PIXEL_PACK_BUFFER, g_pbo[best]);
        const uint8_t *m = (const uint8_t *)glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, (GLsizeiptr)g_pbo_bytes[best], GL_MAP_READ_BIT);
        if (!m) { glBindBuffer(GL_PIXEL_PACK_BUFFER, 0); break; }
        static uint32_t lut[4][3][256];
        static int lut_ready;
        if (!lut_ready) {
            for (int fm = 0; fm < 4; fm++)
                for (uint32_t c = 0; c < 256; c++) {
                    uint32_t rr, gg, bb;
                    switch (fm) {
                    case 0:  rr = (c >> 3) * 255 / 31; gg = (c >> 2) * 255 / 63; bb = (c >> 3) * 255 / 31; break;
                    case 1:  rr = gg = bb = (c >> 3) * 255 / 31; break;
                    case 2:  rr = gg = bb = (c >> 4) * 17; break;
                    default: rr = gg = bb = c; break;
                    }
                    lut[fm][0][c] = 0xFF000000u | (rr << 16);
                    lut[fm][1][c] = gg << 8;
                    lut[fm][2][c] = bb;
                }
            lut_ready = 1;
        }
        const uint32_t (*L)[256] = lut[g_present_fmt[best] & 3];
        const int pw = g_present_w[best];
        for (int y = 0; y < h; y++) {
            const uint32_t *src = (const uint32_t *)(m + (size_t)y * (size_t)pw * 4);
            uint32_t *dst = out + (size_t)y * (size_t)w;
            for (int x = 0; x < w; x++) {
                const uint32_t c = src[x];
                dst[x] = L[0][c & 0xFF] | L[1][(c >> 8) & 0xFF] | L[2][(c >> 16) & 0xFF];
            }
        }
        glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        const uint64_t s = g_present_seq[best];
        for (int k = 0; k < PRESENT_RING; k++)
            if (g_present_pending[k] && g_present_seq[k] <= s) { g_present_pending[k] = 0; fence_drop(k); }
        shown = 1;
        n_present_async++;
        break;
    }
    for (int k = 0; k < PRESENT_RING; k++) if (g_present_pending[k] == 2) g_present_pending[k] = 1;
    if (shown == 2) n_present_kept++;
    return shown;
}

static GLuint g_bprog, g_btex;
static GLint u_bscale, u_bgrade;
/* Color filter (menu GRAPHICS): 0 off, 1 Enhanced (a slight colour boost only), 2 PSU less, 3 PSU accurate. The PSP picture is flat and pale, made for its unlit screen; PSU on PC and
   Xbox 360 has deeper shadows and fuller colour. Applied to the final picture: contrast, saturation, gamma. */
static int g_color_filter;
void gl_ge_set_color_filter(int mode) { g_color_filter = mode < 0 || mode > 4 ? 0 : mode; }
static void grade_uniform(GLint u) {
    if (u < 0) return;
    static const float V[5][3] = {   /* contrast, saturation, gamma */
        { 0.0f, 1.0f, 1.0f }, { 1.05f, 1.02f, 1.08f }, { 1.05f, 1.06f, 1.04f }, { 1.06f, 1.06f, 1.07f }, { 1.10f, 1.12f, 1.08f } };   /* off, Natural, Enhanced, PSU less, PSU accurate */
    glUniform4f(u, V[g_color_filter][0], V[g_color_filter][1], V[g_color_filter][2], 0.0f);
}
static int g_btex_w, g_btex_h;

static const char *BVS_SRC =
GLSL_HEADER
"uniform vec4 S; out vec2 v_uv;\n"
"void main() {\n"
"  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
"  v_uv = vec2(p.x, 1.0 - p.y) * S.xy;\n"
"  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
"}\n";

static const char *BFS_SRC =
GLSL_HEADER
"uniform sampler2D F; in vec2 v_uv; out vec4 o_c;\n"
"uniform vec4 G;\n"
"vec3 grade(vec3 c) {\n"
"  if (G.x <= 0.0) return c;\n"
"  vec3 c0 = c; float k0 = smoothstep(0.06, 0.40, max(c.r, max(c.g, c.b)));\n"   /* dark tones stay as the game drew them */
"  c = pow(c, vec3(G.z));\n"
"  c = (c - 0.5) * G.x + 0.5;\n"
"  float l = dot(c, vec3(0.299, 0.587, 0.114));\n"
"  return mix(c0, clamp(mix(vec3(l), c, G.y), 0.0, 1.0), k0);\n"
"}\n"
"void main() { o_c = vec4(grade(texture(F, v_uv).rgb), 1.0); }\n";

/* FXAA 3.11-style (console quality) on the final picture, at the screen's resolution. */
static const char *FXAA_SRC =
GLSL_HEADER
"uniform sampler2D F; uniform vec4 S; uniform vec2 P; in vec2 v_uv; out vec4 o_c;\n"
"uniform vec4 G;\n"
"vec3 grade(vec3 c) {\n"
"  if (G.x <= 0.0) return c;\n"
"  vec3 c0 = c; float k0 = smoothstep(0.06, 0.40, max(c.r, max(c.g, c.b)));\n"   /* dark tones stay as the game drew them */
"  c = pow(c, vec3(G.z));\n"
"  c = (c - 0.5) * G.x + 0.5;\n"
"  float l = dot(c, vec3(0.299, 0.587, 0.114));\n"
"  return mix(c0, clamp(mix(vec3(l), c, G.y), 0.0, 1.0), k0);\n"
"}\n"
"float L(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }\n"
"void main() {\n"
"  vec2 uv = v_uv;\n"
"  vec3 m = texture(F, uv).rgb;\n"
"  float lm = L(m);\n"
"  float nw = L(texture(F, uv + vec2(-1.0, -1.0) * P).rgb), ne = L(texture(F, uv + vec2(1.0, -1.0) * P).rgb);\n"
"  float sw = L(texture(F, uv + vec2(-1.0, 1.0) * P).rgb), se = L(texture(F, uv + vec2(1.0, 1.0) * P).rgb);\n"
"  float lo = min(lm, min(min(nw, ne), min(sw, se))), hi = max(lm, max(max(nw, ne), max(sw, se)));\n"
"  if (hi - lo < max(0.0312, hi * 0.125)) { o_c = vec4(grade(m), 1.0); return; }\n"
"  vec2 d = vec2(-((nw + ne) - (sw + se)), (nw + sw) - (ne + se));\n"
"  float r = max((nw + ne + sw + se) * 0.03125, 0.0078125);\n"
"  d = clamp(d / (min(abs(d.x), abs(d.y)) + r), -8.0, 8.0) * P;\n"
"  vec3 a = 0.5 * (texture(F, uv + d * (1.0/3.0 - 0.5)).rgb + texture(F, uv + d * (2.0/3.0 - 0.5)).rgb);\n"
"  vec3 b = a * 0.5 + 0.25 * (texture(F, uv - d * 0.5).rgb + texture(F, uv + d * 0.5).rgb);\n"
"  float lb = L(b);\n"
"  o_c = vec4(grade((lb < lo || lb > hi) ? a : b), 1.0);\n"
"}\n";
static GLuint g_fprog;
static GLint u_fscale, u_fpix, u_fgrade;

static int blit_ready(void) {
    if (!g_ok) return 0;
    if (!g_bprog) {
        g_bprog = gl_program("present", BVS_SRC, BFS_SRC);
        if (!g_bprog) return 0;
        u_bscale = glGetUniformLocation(g_bprog, "S");
        u_bgrade = glGetUniformLocation(g_bprog, "G");
    }
    return 1;
}

static void blit_draw(float sx, float sy, int x, int y, int vw, int vh, int cw, int ch) {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glColorMask(1, 1, 1, 1);
    glViewport(0, 0, WIN_PX(cw), WIN_PX(ch));
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glViewport(WIN_PX(x), WIN_PX(ch - y - vh), WIN_PX(vw), WIN_PX(vh));
    if (g_fxaa && !g_fprog) {
        g_fprog = gl_program("fxaa", BVS_SRC, FXAA_SRC);
        if (g_fprog) { u_fscale = glGetUniformLocation(g_fprog, "S"); u_fpix = glGetUniformLocation(g_fprog, "P"); u_fgrade = glGetUniformLocation(g_fprog, "G"); }
        else g_fxaa = 0;
    }
    const int tw = g_blit_tw, th = g_blit_th;
    g_blit_tw = g_blit_th = 0;
    if (g_fxaa && tw > 0 && th > 0) {
        glUseProgram(g_fprog);
        glUniform4f(u_fscale, sx, sy, 0.0f, 0.0f);
        glUniform2f(u_fpix, 1.0f / (float)tw, 1.0f / (float)th);
        grade_uniform(u_fgrade);
        glBindSampler(0, sampler(1, 1, 1) );
    } else {
        glUseProgram(g_bprog);
        glUniform4f(u_bscale, sx, sy, 0.0f, 0.0f);
        grade_uniform(u_bgrade);
        glBindSampler(0, sampler(g_rs != 1.0f, 1, 1));
    }
    glBindVertexArray(g_xvao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

static uint64_t n_ip_shown1, n_ip_shown2;

/* HD movie shown in place of a display buffer the game filled with a movie picture */
static GLuint g_mshow_tex;
static int g_mshow_w, g_mshow_h;
int gl_ge_present_movie(uint32_t addr, int x, int y, int vw, int vh, int cw, int ch) {
    int pw, ph, fw = 0, fh = 0;
    const uint8_t *px = NULL;
    if (!g_movie_frame || !g_movie_frame(addr, &pw, &ph, &px, &fw, &fh)) return 0;
    tl_flush();
    twin_flush();
    if (!blit_ready()) { if (px) g_movie_release(); return 0; }
    glActiveTexture(GL_TEXTURE0);
    if (px) {
        if (!g_mshow_tex || fw != g_mshow_w || fh != g_mshow_h) {
            if (g_mshow_tex) { fx_forget(g_mshow_tex); glDeleteTextures(1, &g_mshow_tex); }
            glGenTextures(1, &g_mshow_tex);
            glBindTexture(GL_TEXTURE_2D, g_mshow_tex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, fw, fh, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            g_mshow_w = fw; g_mshow_h = fh;
        }
        glBindTexture(GL_TEXTURE_2D, g_mshow_tex);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, fw, fh, GL_RGBA, GL_UNSIGNED_BYTE, px);
        g_movie_release();
        n_movie_frames++;
    }
    if (!g_mshow_tex) return 0;
    glBindTexture(GL_TEXTURE_2D, g_mshow_tex);
    g_blit_tw = g_blit_th = 0;   /* no FXAA on movie frames */
    const float rs = g_rs;
    g_rs = 2.0f;                 /* any value but 1 gives a filtered sampler */
    blit_draw(1.0f, 1.0f, x, y, vw, vh, cw, ch);
    g_rs = rs;
    return 1;
}

void gl_ge_set_interp(int n) {
    tl_flush();
    twin_flush();
    n = n <= 0 ? 0 : n >= IP_K ? IP_K : 1;
    if (n == g_ip) return;
    for (int i = 0; i < MAX_RT; i++) if (g_rt[i].used) twin_free(&g_rt[i]);
    for (int i = 0; i < MAX_DEPTH; i++)
        for (int k = 0; k < IP_K; k++)
            if (g_depth[i].rb2[k]) { glDeleteRenderbuffers(1, &g_depth[i].rb2[k]); g_depth[i].rb2[k] = 0; g_depth[i].cleared2[k] = 0; }
    g_ip = n;
    g_show2 = 0;
    for (int k = 0; k < n; k++) g_ipf[k] = (float)(k + 1) / (float)(n + 1);
    g_ip_frame = (uint64_t)-1;
    g_ipn[0] = g_ipn[1] = 0;
    g_ipnv[0] = g_ipnv[1] = 0;
}
int  gl_ge_interp(void) { return g_ip; }
void gl_ge_show_twin(int k) { g_show2 = k > 0 && k <= g_ip ? k : 0; }

void gl_ge_interp_stats(char *out, size_t cap) {
    snprintf(out, cap, "%llu frames; 3D draws blended %llu, unmoved %llu, not in the frame before %llu (camera blended %llu), moved too far %llu; "
             "shown blended %llu, real %llu; twins made %llu, copied from their target %llu",
             (unsigned long long)n_ip_frames, (unsigned long long)n_ip_blend, (unsigned long long)n_ip_still,
             (unsigned long long)n_ip_new, (unsigned long long)n_ip_cam, (unsigned long long)n_ip_guard, (unsigned long long)n_ip_shown2,
             (unsigned long long)n_ip_shown1, (unsigned long long)n_twin_new, (unsigned long long)n_twin_sync);
}

int gl_ge_present_direct(uint32_t addr, uint32_t stride, int fmt, int w, int h,
                         int x, int y, int vw, int vh, int cw, int ch) {
    tl_flush();
    twin_flush();
    if (!blit_ready() || (addr & 0x0F000000u) != 0x04000000u) return 0;
    rt_entry *t = rt_find(vram_off(addr), stride, fmt);
    if (!t || !t->dirty || t->w < (uint32_t)w || t->h < (uint32_t)h) return 0;
    glActiveTexture(GL_TEXTURE0);
    const int twin = g_ip && g_show2 && t->tex2[g_show2 - 1];
    glBindTexture(GL_TEXTURE_2D, twin ? t->tex2[g_show2 - 1] : t->tex);
    if (g_ip) { if (twin) n_ip_shown2++; else n_ip_shown1++; }
    g_blit_tw = rs_px(t->w); g_blit_th = rs_px(t->h);
    blit_draw((float)w / (float)t->w, (float)h / (float)t->h, x, y, vw, vh, cw, ch);
    n_present_direct++;
    return 1;
}

static GLuint g_lprog, g_ltex;
static GLint u_lscale;
static int g_ltex_w, g_ltex_h;
static const char *LFS_SRC =
GLSL_HEADER
"uniform sampler2D F; in vec2 v_uv; out vec4 o_c;\n"
"void main() { o_c = texture(F, v_uv); }\n";

int gl_ge_show_scaled(uint32_t addr, uint32_t stride, int fmt, const uint32_t *layer, int w, int h,
                      int x, int y, int vw, int vh, int cw, int ch) {
    if (g_rs == 1.0f && !g_ip) return 0;
    g_scaled_shown = gl_ge_present_direct(addr, stride, fmt, w, h, x, y, vw, vh, cw, ch);
    if (!g_scaled_shown) return 0;
    if (!layer) return 1;
    if (!g_lprog) {
        g_lprog = gl_program("layer", BVS_SRC, LFS_SRC);
        if (!g_lprog) return 1;
        u_lscale = glGetUniformLocation(g_lprog, "S");
    }
    glActiveTexture(GL_TEXTURE0);
    if (!g_ltex || g_ltex_w != w || g_ltex_h != h) {
        if (g_ltex) { fx_forget(g_ltex); glDeleteTextures(1, &g_ltex); }
        g_ltex = new_texture((uint32_t)w, (uint32_t)h);
        g_ltex_w = w; g_ltex_h = h;
    }
    glBindTexture(GL_TEXTURE_2D, g_ltex);
#ifdef PSP2I_GLES
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, GL_BLUE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, GL_RED);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, layer);
#else
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, layer);
#endif
    glViewport(WIN_PX(x), WIN_PX(ch - y - vh), WIN_PX(vw), WIN_PX(vh));
    glEnable(GL_BLEND);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    glUseProgram(g_lprog);
    glUniform4f(u_lscale, 1.0f, 1.0f, 0.0f, 0.0f);
    glBindSampler(0, sampler(0, 1, 1));
    glBindVertexArray(g_xvao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisable(GL_BLEND);
    return 1;
}

#define GPU_Q 8
static GLuint g_gq[GPU_Q];
static int g_gq_head, g_gq_tail, g_gq_open, g_gq_ok = -1;
static uint64_t n_gpu_frames, g_gpu_ns, g_gpu_hist[4];

void gl_ge_frame_mark(void) {
#ifdef PSP2I_GLES
    return;
#else
    if (g_gq_ok < 0) {
        g_gq_ok = p_glGenQueries && p_glBeginQuery && p_glEndQuery && p_glGetQueryObjectiv && p_glGetQueryObjectui64v;
        if (g_gq_ok) glGenQueries(GPU_Q, g_gq);
    }
    if (!g_gq_ok) return;
    if (g_gq_open) { glEndQuery(GL_TIME_ELAPSED); g_gq_open = 0; g_gq_head = (g_gq_head + 1) % GPU_Q; }
    while (g_gq_tail != g_gq_head) {
        GLint avail = 0;
        glGetQueryObjectiv(g_gq[g_gq_tail], GL_QUERY_RESULT_AVAILABLE, &avail);
        if (!avail) break;
        GLuint64 ns = 0;
        glGetQueryObjectui64v(g_gq[g_gq_tail], GL_QUERY_RESULT, &ns);
        n_gpu_frames++;
        g_gpu_ns += ns;
        g_gpu_hist[ns < 8333333u ? 0 : ns < 16666667u ? 1 : ns < 33333333u ? 2 : 3]++;
        g_gq_tail = (g_gq_tail + 1) % GPU_Q;
    }
    if ((g_gq_head + 1) % GPU_Q == g_gq_tail) return;
    glBeginQuery(GL_TIME_ELAPSED, g_gq[g_gq_head]);
    g_gq_open = 1;
#endif
}

int gl_draw_overlay(const uint32_t *px, int w, int h, int x, int y, int vw, int vh, int cw, int ch) {
    tl_flush();
    static GLuint tex;
    static int tw, th;
    if (!blit_ready()) return -1;
    if (!tex || tw != w || th != h) {
        if (tex) { fx_forget(tex); glDeleteTextures(1, &tex); }
        tex = new_texture((uint32_t)w, (uint32_t)h);
        tw = w; th = h;
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, GL_BLUE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, GL_RED);
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glColorMask(1, 1, 1, 1);
    glViewport(WIN_PX(x), WIN_PX(ch - y - vh), WIN_PX(vw), WIN_PX(vh));
    (void)cw;
    glUseProgram(g_bprog);
    glUniform4f(u_bscale, 1.0f, 1.0f, 0.0f, 0.0f);
    grade_uniform(u_bgrade);
    glBindSampler(0, sampler(0, 1, 1));
    glBindVertexArray(g_xvao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    return 0;
}

int gl_blit_frame(const uint32_t *px, int w, int h, int x, int y, int vw, int vh, int cw, int ch) {
    tl_flush();
    if (!blit_ready()) return -1;
    if (!g_btex || g_btex_w != w || g_btex_h != h) {
        if (g_btex) { fx_forget(g_btex); glDeleteTextures(1, &g_btex); }
        g_btex = new_texture((uint32_t)w, (uint32_t)h);
        g_btex_w = w; g_btex_h = h;
#ifdef PSP2I_GLES
        glBindTexture(GL_TEXTURE_2D, g_btex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, GL_BLUE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, GL_RED);
#endif
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_btex);
#ifdef PSP2I_GLES
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
#else
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, px);
#endif
    blit_draw(1.0f, 1.0f, x, y, vw, vh, cw, ch);
    return 0;
}

/* Spike finder: a single draw that blocks the GE thread for more than 4 ms is logged with what
   happened inside it, to find one-off hitches (the first few dozen per run). */
typedef struct { uint64_t t, rb, dec, tex, fbo, waits, wait_ns, xfer; } spike_mark;
static volatile uint64_t g_hdraw_max;
static volatile uint32_t g_hdraw_tex;
/* hitch log (hitch.c): running totals, read from the game thread once a frame */
void gl_ge_hitch_counts(gl_hitch_counts *c) {
    c->hd_loads = n_tex_hd_loads; c->hd_ns = n_tex_hd_ns;
    c->hd_pre = n_tex_hd_pre + n_tex_hd_ahead; c->hd_pre_ns = n_tex_hd_pre_ns + n_tex_hd_ahead_ns;
    c->decodes = n_tex_decodes; c->new_tex = n_new_tex; c->new_fbo = n_new_fbo; c->readbacks = n_readbacks;
    c->gpu_waits = n_ring_waits; c->gpu_wait_ns = n_ring_wait_ns; c->copies = n_xfer; c->draws = n_draws;
    c->hl_seq = g_hl_seq;
    c->draw_max_ns = g_hdraw_max; c->draw_max_tex = g_hdraw_tex;
    g_hdraw_max = 0;
}
/* names of the images loaded on the spot since hl_seq was `since` */
void gl_ge_hitch_names(uint64_t since, char *out, size_t cap) {
    size_t n = 0;
    if (cap) out[0] = 0;
    const uint64_t end = g_hl_seq;
    if (end - since > HL_N) since = end - HL_N;
    for (uint64_t k = since; k < end && n + 8 < cap; k++) {
        const char *p = texpack_path(g_hl[k % HL_N].ent), *b = strrchr(p, '/');
        n += (size_t)snprintf(out + n, cap - n, "%s%s %.1f ms", n ? ", " : "", b ? b + 1 : p, (double)g_hl[k % HL_N].ms);
        if (n >= cap) break;
    }
}
static spike_mark spike_now(void) {
    return (spike_mark){ ring_now(), n_readbacks, n_tex_decodes, n_new_tex, n_new_fbo, n_ring_waits, n_ring_wait_ns, n_xfer };
}
static void spike_check(const char *what, const spike_mark *a, const psp_gpu_state *st) {
    static int logged;
    const uint64_t dt = ring_now() - a->t;
    if (dt > g_hdraw_max) { g_hdraw_max = dt; g_hdraw_tex = st->tex_addr; }
    if (dt < 4000000ull || logged >= 60) return;
    logged++;
    fprintf(stderr, "gl: slow %s draw %.1f ms: fb 0x%08X tex 0x%08X psm %d %ux%u; readbacks %llu, decodes %llu, new textures %llu, "
                    "new FBOs %llu, GPU waits %llu (%.1f ms), copies %llu\n",
            what, (double)dt / 1e6, st->fb_addr, st->tex_addr, st->tex_psm, st->tex_w, st->tex_h,
            (unsigned long long)(n_readbacks - a->rb), (unsigned long long)(n_tex_decodes - a->dec),
            (unsigned long long)(n_new_tex - a->tex), (unsigned long long)(n_new_fbo - a->fbo),
            (unsigned long long)(n_ring_waits - a->waits), (double)(n_ring_wait_ns - a->wait_ns) / 1e6,
            (unsigned long long)(n_xfer - a->xfer));
}
static int gl_draw(const psp_gpu_state *st, const psp_gpu_vertex *v, int nverts) {
    const spike_mark m = spike_now();
    const int r = gl_draw_inner(st, v, nverts);
    spike_check("plain", &m, st);
    return r;
}
/* Turntable: menu screens (salon, dressing room) draw the character with the camera at the origin
   (view = identity) and the game has no control to turn it. The right stick turns it here: each lit
   draw of that character is turned about the upright axis through its middle (the mean of its root
   bones, from the frame before). Only while a frame has no lit 3D drawn with a real camera, so the
   field, where the stick moves the camera, is never touched; back to facing front after leaving. */
static volatile float g_turn_in;
static volatile int g_turn_ok;
static float g_turn_a;
static uint64_t g_turn_fr;
static int g_turn_idle;
static double g_tc_sx, g_tc_sz, g_tc_x, g_tc_z;
static int g_tc_n, g_tc_ok, g_tc_menu, g_tc_field, g_tc_props;
static float g_tc_lo[2], g_tc_hi[2];
/* a salon or dressing room shows one character and almost nothing else; a menu opened in the lobby or
   the field (a terminal, a shop counter, talking) still draws the room and the people around: there the
   right stick must move nothing */
#define TURN_MAX_PROPS 24
#define TURN_MAX_SPREAD 0.5f
static uint64_t n_turned;
void gl_ge_set_turn(float v, int ok) { g_turn_in = v; g_turn_ok = ok; if (!ok) g_turn_a = 0.0f; }
static int is_ident43(const float *m) {
    static const float I[12] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
    for (int k = 0; k < 12; k++) if (fabsf(m[k] - I[k]) > 1e-4f) return 0;
    return 1;
}
static const psp_gpu_tl *turn_tl(const psp_gpu_state *st, const psp_gpu_tl *tl, psp_gpu_tl *tmp, float *u) {
    const uint64_t f = frame_no();
    if (f != g_turn_fr) {
        /* character select draws characters and no scenery at all (props 0): turning is wanted there too */
        const int charsel = g_charsel_frame + 10 >= f;   /* its backdrop was drawn in the last few frames */
        g_tc_ok = g_tc_menu && !g_tc_field && g_tc_n > 0 &&
                  (charsel || (g_tc_props <= TURN_MAX_PROPS &&
                               g_tc_hi[0] - g_tc_lo[0] < TURN_MAX_SPREAD && g_tc_hi[1] - g_tc_lo[1] < TURN_MAX_SPREAD));
        { static int was = -1;
          if (g_tc_ok != was && g_tc_menu && !g_tc_field) {
              was = g_tc_ok;
              fprintf(stderr, "turn: %s (props %d, pieces %d, spread %.2f %.2f, character select %d)\n", was ? "one character on its own, the stick turns it" : "a room or other people too, the stick does nothing",
                      g_tc_props, g_tc_n, g_tc_hi[0] - g_tc_lo[0], g_tc_hi[1] - g_tc_lo[1], charsel);
          } }
        if (g_tc_ok) { g_tc_x = g_tc_sx / g_tc_n; g_tc_z = g_tc_sz / g_tc_n; }
        if (g_tc_ok) {
            g_turn_idle = 0;
            g_turn_a += g_turn_in * 0.06f * (float)(f > g_turn_fr && f - g_turn_fr < 4 ? f - g_turn_fr : 1);
            if (g_turn_a > 6.2831853f) g_turn_a -= 6.2831853f;
            if (g_turn_a < -6.2831853f) g_turn_a += 6.2831853f;
        } else if (++g_turn_idle > 20) g_turn_a = 0.0f;
        g_tc_sx = g_tc_sz = 0; g_tc_n = g_tc_menu = g_tc_field = g_tc_props = 0;
        g_tc_lo[0] = g_tc_lo[1] = 1e30f; g_tc_hi[0] = g_tc_hi[1] = -1e30f;
        g_turn_fr = f;
    }
    if (st->through || st->clear || !tl->u || !tl->i) return tl;
    const int fl = tl->i[4 * PSP_TL_I_LAYOUT2 + 1];
    if (!(fl & PSP_TL_F_LIT)) return tl;
    const float *w = tl->u + 4 * PSP_TL_U_WORLD;
    if (!is_ident43(tl->u + 4 * PSP_TL_U_VIEW)) { g_tc_field = 1; return tl; }
    /* the middle comes from the root bones of skinned pieces; every lit piece is turned (a piece left
       out, an arm or a sleeve drawn apart from the body, stayed facing front: arms came off) */
    if (fl & PSP_TL_F_SKIN) {
        const float *b = tl->u + 4 * PSP_TL_U_BONES;
        if (is_ident43(w) && b[11] < -0.5f) {
            g_tc_sx += b[3]; g_tc_sz += b[11]; g_tc_n++; g_tc_menu = 1;
            if (b[3] < g_tc_lo[0]) g_tc_lo[0] = b[3];
            if (b[3] > g_tc_hi[0]) g_tc_hi[0] = b[3];
            if (b[11] < g_tc_lo[1]) g_tc_lo[1] = b[11];
            if (b[11] > g_tc_hi[1]) g_tc_hi[1] = b[11];
        }
    } else if (fabsf(w[8]) + fabsf(w[9]) + fabsf(w[10]) < 1e-3f) return tl;   /* flat screen quads */
    else g_tc_props++;
    if (!g_turn_ok || !g_tc_ok || g_turn_a == 0.0f) return tl;
    memcpy(u, tl->u, sizeof(float) * 4 * PSP_TL_NU);
    const float c = cosf(g_turn_a), s = sinf(g_turn_a), cx = (float)g_tc_x, cz = (float)g_tc_z;
    float *o = u + 4 * PSP_TL_U_WORLD;
    for (int k = 0; k < 4; k++) {
        const float x = w[k] - (k == 3 ? cx : 0.0f), z = w[8 + k] - (k == 3 ? cz : 0.0f);
        o[k] = c * x + s * z + (k == 3 ? cx : 0.0f);
        o[8 + k] = -s * x + c * z + (k == 3 ? cz : 0.0f);
    }
    *tmp = *tl;
    tmp->u = u;
    n_turned++;
    return tmp;
}

static int gl_draw_tl(const psp_gpu_state *st, const psp_gpu_tl *tl) {
    const spike_mark m = spike_now();
    static psp_gpu_tl tt;
    static float tu[4 * PSP_TL_NU];
    tl = turn_tl(st, tl, &tt, tu);
    tl = asp_tl(&st, tl);
    const int r = gl_draw_tl_inner(st, tl);
    if (!r) {   /* the player's ears were just drawn: the eyepatch goes over them (eyepatch.c) */
        static psp_gpu_state est;
        static psp_gpu_tl etl;
        if (eyepatch_overlay(st, tl, &est, &etl)) gl_draw_tl_inner(&est, &etl);
    }
    spike_check("gpu-vertex", &m, st);
    return r;
}

static psp_gpu_backend GL_BACKEND = { "gl", gl_draw, gl_sync_vram, gl_vram_written, 1, NULL };

static void prog_uniforms(draw_prog *p) {
    p->vp = glGetUniformLocation(p->prog, "vp");
    p->env = glGetUniformLocation(p->prog, "env");
    p->tf = glGetUniformLocation(p->prog, "tf");
    p->at = glGetUniformLocation(p->prog, "at");
    p->misc = glGetUniformLocation(p->prog, "misc");
    p->fogc = glGetUniformLocation(p->prog, "fogc");
    p->fxm = glGetUniformLocation(p->prog, "fxm");
    p->af = glGetUniformLocation(p->prog, "af");
    glUseProgram(p->prog);
    glUniform1i(glGetUniformLocation(p->prog, "T"), 0);
}

static char *gles32(const char *src) {
#ifdef PSP2I_GLES
    /* buffer textures need GLSL ES 3.20; both stages of a program must share the version */
    static const char from[] = "#version 300 es\n", to[] = "#version 320 es\nprecision highp usamplerBuffer;\n";
    if (strncmp(src, from, sizeof from - 1)) return NULL;
    char *o = malloc(strlen(src) + sizeof to);
    if (!o) return NULL;
    strcpy(o, to);
    strcat(o, src + sizeof from - 1);
    return o;
#else
    (void)src;
    return NULL;
#endif
}


static void tl_init(void) {
#ifdef PSP2I_GLES
    {
        const char *e = getenv("PSP2I_GPU_VERTEX");
        const char *ver = (const char *)glGetString(GL_VERSION);
        if ((e && e[0] == '0') || !ver || !strstr(ver, "OpenGL ES 3.2") || !ring_ok()) {
            fprintf(stderr, "gl: the vertex work stays on the CPU (needs GLES 3.2 and buffer storage)\n");
            return;
        }
    }
#endif
    if (!p_glTexBuffer || !p_glUniform4fv || !p_glUniform4iv || !p_glDrawElements || !p_glCullFace || !p_glFrontFace) {
        fprintf(stderr, "gl: no buffer textures; the vertex work stays on the CPU\n");
        return;
    }
#ifdef PSP2I_GLES
    {
        char *vs = gles32(TLVS_SRC), *fs = gles32(FS_SRC);
        g_tlp.prog = vs && fs ? gl_program("ge vertex work", vs, fs) : 0;
        free(vs);
        free(fs);
    }
#else
    g_tlp.prog = gl_program("ge vertex work", TLVS_SRC, FS_SRC);
#endif
    if (!g_tlp.prog) { fprintf(stderr, "gl: the vertex work stays on the CPU\n"); return; }
    prog_uniforms(&g_tlp);
    u_tl_u = glGetUniformLocation(g_tlp.prog, "U");
    for (int k = 0; k < 4; k++) {
        char name[16];
        snprintf(name, sizeof name, "U[%d]", TL_GROUPS[k][0]);
        u_tl_group[k] = glGetUniformLocation(g_tlp.prog, name);
    }
    u_tl_li = glGetUniformLocation(g_tlp.prog, "LI");
    u_tl_cl = glGetUniformLocation(g_tlp.prog, "CL");
    u_tl_rf = glGetUniformLocation(g_tlp.prog, "RF");
    glUniform1i(glGetUniformLocation(g_tlp.prog, "VB"), 2);
    g_tlv[0].p = g_tlp; g_tlv[0].u = u_tl_u; g_tlv[0].li = u_tl_li; g_tlv[0].cl = u_tl_cl; g_tlv[0].rf = u_tl_rf;
    memcpy(g_tlv[0].group, u_tl_group, sizeof u_tl_group);
    {   /* hair tips */
        char *vs = tips_src(TLVS_SRC), *fs = tips_src(FS_SRC);
#ifdef PSP2I_GLES
        char *v3 = vs ? gles32(vs) : NULL, *f3 = fs ? gles32(fs) : NULL;
        free(vs); free(fs);
        vs = v3; fs = f3;
#endif
        const GLuint p = vs && fs ? gl_program("ge vertex work, hair tips", vs, fs) : 0;
        free(vs); free(fs);
        if (p) {
            g_tlv[TL_TIPS].p.prog = p;
            prog_uniforms(&g_tlv[TL_TIPS].p);
            g_tlv[TL_TIPS].u = glGetUniformLocation(p, "U");
            for (int k = 0; k < 4; k++) { char un[16]; snprintf(un, sizeof un, "U[%d]", TL_GROUPS[k][0]); g_tlv[TL_TIPS].group[k] = glGetUniformLocation(p, un); }
            g_tlv[TL_TIPS].li = glGetUniformLocation(p, "LI"); g_tlv[TL_TIPS].cl = glGetUniformLocation(p, "CL"); g_tlv[TL_TIPS].rf = glGetUniformLocation(p, "RF");
            glUniform1i(glGetUniformLocation(p, "VB"), 2);
        }
    }
    for (int i = 2; i < LEAN_N; i++) {
        char name[40];
        const char *src = LEAN_SRCS[i];
        snprintf(name, sizeof name, "ge vertex work, light %d", i);
#ifdef PSP2I_GLES
        char *vs = gles32(TLVS_SRC), *fs = gles32(src);
        const GLuint p = vs && fs ? gl_program(name, vs, fs) : 0;
        free(vs); free(fs);
#else
        const GLuint p = gl_program(name, TLVS_SRC, src);
#endif
        if (!p) continue;
        g_tlv[i].p.prog = p;
        glUseProgram(p);
        prog_uniforms(&g_tlv[i].p);
        g_tlv[i].u = glGetUniformLocation(p, "U");
        for (int k = 0; k < 4; k++) { char un[16]; snprintf(un, sizeof un, "U[%d]", TL_GROUPS[k][0]); g_tlv[i].group[k] = glGetUniformLocation(p, un); }
        g_tlv[i].li = glGetUniformLocation(p, "LI"); g_tlv[i].cl = -1; g_tlv[i].rf = -1;
        glUniform1i(glGetUniformLocation(p, "VB"), 2);
    }
#ifdef PSP2I_GLES
    if (p_glPatchParameteri) {
        /* the same vertex shader, its outputs under other names: the last stage before the fragment shader owns v_... */
        char *vs = gles32(TLVS_SRC), *tc = gles32(TLTC_SRC), *te = gles32(TLTE_SRC), *fs = gles32(FS_SRC);
        static const char *const OUTS[] = { "v_uv", "v_c", "v_f", "v_n", "v_p", "v_rn" };
        for (char *c = vs; c && *c; c++) {
            if (c[0] != 'v' || c[1] != '_' || (c > vs && (isalnum((unsigned char)c[-1]) || c[-1] == '_'))) continue;
            for (int k = 0; k < 6; k++) { const size_t n = strlen(OUTS[k]); if (!strncmp(c, OUTS[k], n) && !isalnum((unsigned char)c[n]) && c[n] != '_') { c[0] = 'r'; break; } }
        }
        GLuint p = vs && tc && te && fs ? gl_program_tess("ge vertex work, rounded", vs, tc, te, fs) : 0;
        free(vs); free(tc); free(te); free(fs);
        if (p) {
            g_tlv[1].p.prog = p;
            prog_uniforms(&g_tlv[1].p);
            g_tlv[1].u = glGetUniformLocation(p, "U");
            for (int k = 0; k < 4; k++) { char name[16]; snprintf(name, sizeof name, "U[%d]", TL_GROUPS[k][0]); g_tlv[1].group[k] = glGetUniformLocation(p, name); }
            g_tlv[1].li = glGetUniformLocation(p, "LI"); g_tlv[1].cl = glGetUniformLocation(p, "CL"); g_tlv[1].rf = glGetUniformLocation(p, "RF");
            g_tlv[1].rnd = glGetUniformLocation(p, "RND"); g_tlv[1].rc = glGetUniformLocation(p, "RC");
            glUniform1i(glGetUniformLocation(p, "VB"), 2);
            glUniform4f(g_tlv[1].rnd, 1.0f, 4.0f, 6.0f, 0.75f);
            p_glPatchParameteri(0x8E72 /* GL_PATCH_VERTICES */, 3);
            fprintf(stderr, "gl: rounding available\n");
        } else fprintf(stderr, "gl: rounding unavailable (shaders)\n");
    }
#endif
    glUseProgram(0);
    {
        GLint texels = 0;
        glGetIntegerv(GL_MAX_TEXTURE_BUFFER_SIZE, &texels);
        if ((uint64_t)texels * 4u < g_tlvb_bytes) g_tlvb_bytes = (uint32_t)texels * 4u;
        if (g_tlvb_bytes < (1u << 20)) {
            fprintf(stderr, "gl: buffer textures of %d texels only; the vertex work stays on the CPU\n", (int)texels);
            g_tlp.prog = 0;
            return;
        }
    }
    glGenBuffers(1, &g_tlvb);
    glBindBuffer(GL_TEXTURE_BUFFER, g_tlvb);
#ifdef PSP2I_GLES
    if (!ring_init(&g_tlvring, GL_TEXTURE_BUFFER, g_tlvb_bytes)) { fprintf(stderr, "gl: vertex work ring failed; it stays on the CPU\n"); g_tlp.prog = 0; return; }
#else
    glBufferData(GL_TEXTURE_BUFFER, (GLsizeiptr)g_tlvb_bytes, NULL, GL_STREAM_DRAW);
#endif
    glGenTextures(1, &g_tltex);
    glBindTexture(GL_TEXTURE_BUFFER, g_tltex);
    glTexBuffer(GL_TEXTURE_BUFFER, GL_R32UI, g_tlvb);
    glBindTexture(GL_TEXTURE_BUFFER, 0);
    glGenVertexArrays(1, &g_tlvao);
    glBindVertexArray(g_tlvao);
    glGenBuffers(1, &g_tlib);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_tlib);
#ifdef PSP2I_GLES
    if (!ring_init(&g_tliring, GL_ELEMENT_ARRAY_BUFFER, TLIB_BYTES)) { glBindVertexArray(0); fprintf(stderr, "gl: index ring failed; the vertex work stays on the CPU\n"); g_tlp.prog = 0; return; }
#else
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)TLIB_BYTES, NULL, GL_STREAM_DRAW);
#endif
    glBindVertexArray(0);
    if (glGetError() != GL_NO_ERROR) { fprintf(stderr, "gl: vertex work setup failed; it stays on the CPU\n"); g_tlp.prog = 0; return; }
    GL_BACKEND.draw_tl = gl_draw_tl;
    fprintf(stderr, "gl: the vertex work of 3D draws runs on the GPU\n");
}

int gl_ge_init(void) {
    g_prog = gl_program("ge", VS_SRC, FS_SRC);
    if (!g_prog) return -1;
    g_dp.prog = g_prog;
    prog_uniforms(&g_dp);
    for (int i = 2; i < LEAN_N; i++) {
        char name[24];
        snprintf(name, sizeof name, "ge, light %d", i);
        g_dpv[i].prog = gl_program(name, VS_SRC, LEAN_SRCS[i]);
        if (g_dpv[i].prog) { glUseProgram(g_dpv[i].prog); prog_uniforms(&g_dpv[i]); }
    }
    g_xprog = gl_program("transfer", XVS_SRC, XFS_SRC);
    if (g_xprog) {
        u_xdst = glGetUniformLocation(g_xprog, "dst");
        u_xsrc = glGetUniformLocation(g_xprog, "src");
        u_xrng = glGetUniformLocation(g_xprog, "rng");
        u_xtex = glGetUniformLocation(g_xprog, "Y");
        u_xsc = glGetUniformLocation(g_xprog, "sc");
        glUseProgram(g_xprog);
        glUniform1i(u_xtex, 1);
    } else fprintf(stderr, "gl: transfer shader unavailable; overlaps go through VRAM\n");
    glUseProgram(0);

    glGenBuffers(1, &g_vb);
    glBindBuffer(GL_ARRAY_BUFFER, g_vb);
#ifdef PSP2I_GLES
    if (ring_init(&g_vring, GL_ARRAY_BUFFER, VB_VERTS * (uint32_t)sizeof(psp_gpu_vertex)))
        fprintf(stderr, "gl: upload rings, persistently mapped\n");
    else
#endif
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)VB_VERTS * (GLsizeiptr)sizeof(psp_gpu_vertex), NULL, GL_STREAM_DRAW);
    glGenVertexArrays(1, &g_vao);
    glBindVertexArray(g_vao);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, (GLsizei)sizeof(psp_gpu_vertex), (const void *)0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, (GLsizei)sizeof(psp_gpu_vertex), (const void *)16);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, (GLsizei)sizeof(psp_gpu_vertex), (const void *)24);
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, (GLsizei)sizeof(psp_gpu_vertex), (const void *)40);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    glEnableVertexAttribArray(3);
    glGenVertexArrays(1, &g_xvao);
    glBindVertexArray(0);

    glDisable(GL_CULL_FACE);
    glDisable(GL_DITHER);
#ifndef PSP2I_GLES
    glEnable(GL_DEPTH_CLAMP);
#endif
    glDepthRange(0.0, 1.0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    if (glGetError() != GL_NO_ERROR) { fprintf(stderr, "gl: setup failed\n"); return -1; }
    tl_init();
    g_ok = 1;
    psp_gpu_set_backend(&GL_BACKEND);
    psp_mem_set_vram_hook(gl_vram_hook);
    fprintf(stderr, "gl: rendering on the GPU (%s; %s)\n", (const char *)glGetString(GL_RENDERER), (const char *)glGetString(GL_VERSION));
    return 0;
}

void gl_ge_report(FILE *out) {
    if (!g_ok) return;
    fprintf(out, "  gl                  %llu draws, %llu triangles; %llu VRAM uploads, %llu readbacks; "
                 "%llu texture decodes, %llu render-to-texture samples; %llu draws approximated\n",
            (unsigned long long)n_draws, (unsigned long long)n_tris, (unsigned long long)n_uploads,
            (unsigned long long)n_readbacks, (unsigned long long)n_tex_decodes,
            (unsigned long long)n_rt_tex, (unsigned long long)n_approx);
    if (n_ui_scaled) fprintf(out, "  gl ui scale         %.0f%%: %llu 2D draws moved toward their screen edge\n",
                             (double)(g_ui_scale * 100.0f), (unsigned long long)n_ui_scaled);
    if (n_ip_frames) {
        char s[512];
        gl_ge_interp_stats(s, sizeof s);
        fprintf(out, "  gl interpolation    %s; twin draws %llu in %llu runs\n", s,
                (unsigned long long)n_tq_draws, (unsigned long long)n_tq_runs);
    }
    fprintf(out, "  gl HD textures      %llu prepared ahead by workers and uploaded in %.0f ms (%llu before any draw asked)\n",
            (unsigned long long)(n_tex_hd_pre + n_tex_hd_ahead), (double)(n_tex_hd_pre_ns + n_tex_hd_ahead_ns) / 1e6, (unsigned long long)n_tex_hd_ahead);
    texfetch_report(out);
    fprintf(out, "  HD on demand        %llu images asked for by a 3D draw and prepared behind it, %d on the way, %llu came too late and were loaded on the spot\n",
            (unsigned long long)n_tex_hd_wanted, g_pack_nwant, (unsigned long long)n_tex_hd_late);
    fprintf(out, "  HD texture room     %llu dropped to make room, %llu prepared ones left out for lack of it\n", (unsigned long long)n_pack_evict, (unsigned long long)n_pack_noroom);
    if (n_tex_hd_loads || texpack_loaded())
        fprintf(out, "  gl HD textures      %llu uses, %llu images loaded in %.0f ms, %.0f MB resident\n", (unsigned long long)n_tex_hd,
                (unsigned long long)n_tex_hd_loads, (double)n_tex_hd_ns / 1e6, (double)g_pack_total / 1048576.0);
    texpack_report(out);
    compose_report(out);
    font_hd_report(out);
    fprintf(out, "  text re-spaced     %llu draws\n", (unsigned long long)n_respaced);
    if (n_font_hd || n_font_ns) fprintf(out, "  gl HD text textures %llu uploads, %.1f ms searching\n", (unsigned long long)n_font_hd, (double)n_font_ns / 1e6);
    if (n_movie_frames) fprintf(out, "  gl HD movie frames  %llu\n", (unsigned long long)n_movie_frames);
    fprintf(out, "  gl allocations      %llu textures, %llu framebuffers created\n", (unsigned long long)n_new_tex, (unsigned long long)n_new_fbo);
    {
        const ring_t *rs[3] = { &g_vring, &g_tlvring, &g_tliring };
        static const char *const nm[3] = { "plain vertices", "gpu-vertex data", "indices" };
        static uint64_t last_b[3], last_t;
        const uint64_t now = ring_now();
        const double secs = last_t ? (double)(now - last_t) / 1e9 : 0;
        for (int k = 0; k < 3; k++) {
            if (!rs[k]->map) continue;
            fprintf(out, "  gl ring %-15s %u MB: %.1f MB/s lately, %llu waits (%.1f ms)\n", nm[k], rs[k]->size >> 20,
                    secs > 0 ? (double)(rs[k]->bytes - last_b[k]) / 1048576.0 / secs : 0.0,
                    (unsigned long long)rs[k]->waits, (double)rs[k]->wait_ns / 1e6);
            last_b[k] = rs[k]->bytes;
        }
        last_t = now;
    }
    if (g_vring.map) fprintf(out, "  gl upload rings     %llu waits for the GPU to free a section, %.1f ms in all, longest %.2f ms\n",
                         (unsigned long long)n_ring_waits, (double)n_ring_wait_ns / 1e6, (double)n_ring_wait_max / 1e6);
    fprintf(out, "  gl vertex work     %llu draws transformed and lit on the GPU%s\n", (unsigned long long)n_tl_draws,
            g_tlp.prog ? "" : " (unavailable: on the CPU)");
    if (n_sh_frames) fprintf(out, "  gl shadows          %llu frames, %.1f casters each, %llu round ones hidden, %llu late passes (%.0f%% of the screen each), %llu full lists\n", (unsigned long long)n_sh_frames,
                             (double)n_sh_casts / (double)n_sh_frames, (unsigned long long)n_sh_hidden,
                             (unsigned long long)n_sh_late, n_sh_late ? (double)n_sh_part / (double)n_sh_late : 0.0, (unsigned long long)n_sh_over);
    if (n_sh_frames) fprintf(out, "  gl shadow draws     %.0f a frame for casters (maps %.0f, figures' mark %.0f, objects' marks %.0f); %.0f triangles of %.0f in reach; cut-out groups %.0f a frame, %.0f joined to the one before; %llu bubble or icon pieces left out [totals %llu %llu %llu %llu %llu]\n",
                             (double)(n_sh_cdraw[0] + n_sh_cdraw[1] + n_sh_cdraw[2] + n_sh_cdraw[3]) / (double)n_sh_frames, (double)n_sh_cdraw[0] / (double)n_sh_frames, (double)n_sh_cdraw[1] / (double)n_sh_frames,
                             (double)(n_sh_cdraw[2] + n_sh_cdraw[3]) / (double)n_sh_frames, (double)n_sh_tri / (double)n_sh_frames, (double)n_sh_tri_all / (double)n_sh_frames, (double)n_sh_cseg / (double)n_sh_frames, (double)n_sh_cjoin / (double)n_sh_frames, (unsigned long long)n_sh_marker,
                             (unsigned long long)n_sh_frames, (unsigned long long)(n_sh_cdraw[0] + n_sh_cdraw[1] + n_sh_cdraw[2] + n_sh_cdraw[3]), (unsigned long long)n_sh_cseg, (unsigned long long)n_sh_cjoin, (unsigned long long)n_sh_tri);
    if (g_tm_n[0] || g_tm_n[5]) {
        double v[8]; for (int k = 0; k < 8; k++) v[k] = g_tm_n[k] ? (double)g_tm_ns[k] / (double)g_tm_n[k] / 1e6 : 0.0;
        fprintf(out, "  gl pass times       %llu pictures timed, ms each with a wait for the GPU after every pass: scene pending %.2f, shadow maps %.2f, depth copy and marks %.2f, ambient occlusion and contact %.2f, darkening %.2f; pending before the lights %.2f, room lights %.2f, glow %.2f (%llu timed); noting casters %.2f ms of this thread a picture\n",
                (unsigned long long)g_tm_n[0], v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], (unsigned long long)g_tm_n[5], g_tm_note_frames ? (double)g_tm_note_ns / (double)g_tm_note_frames / 1e6 : 0.0);
    }
    if (n_ob_objects || n_ob_reset) fprintf(out, "  gl scenery objects  %llu objects can cast, %d corners known, sorted out %llu times, started over %llu times\n",
                             (unsigned long long)n_ob_objects, g_ob_n, (unsigned long long)n_ob_judged, (unsigned long long)n_ob_reset);
    if (n_sh_obj || n_sh_ao) fprintf(out, "  gl scenery shadows  %.1f objects a frame, %.1f more from outside the view (%d pieces kept); ambient occlusion or contact shadows in %llu frames\n",
                             n_sh_frames ? (double)n_sh_obj / (double)n_sh_frames : 0.0, n_sh_frames ? (double)n_ob_absent / (double)n_sh_frames : 0.0, g_ob_kn, (unsigned long long)n_sh_ao);
    fprintf(out, "  gl merged draws     %llu merged into the draw before; %llu GL draws for them\n",
            (unsigned long long)n_tl_merged, (unsigned long long)n_tl_gl_draws);
    fprintf(out, "  gl readbacks by cause: relayout %llu, evict %llu, grow %llu, texture %llu, overlap %llu, sync %llu, cpu access %llu\n",
            (unsigned long long)n_rb_reason[0], (unsigned long long)n_rb_reason[1], (unsigned long long)n_rb_reason[2],
            (unsigned long long)n_rb_reason[3], (unsigned long long)n_rb_reason[4], (unsigned long long)n_rb_reason[5],
            (unsigned long long)n_rb_reason[6]);
    if (psp_ge_threaded())
        fprintf(out, "  gl on the GE thread %llu game accesses to VRAM handed to it\n", (unsigned long long)n_cpu_access_calls);
    fprintf(out, "  gl state calls      %llu made, %llu skipped as unchanged\n", (unsigned long long)n_gl_calls, (unsigned long long)n_gl_skipped);
    fprintf(out, "  gl transfers        %llu GPU-side target-to-target transfers\n", (unsigned long long)n_xfer);
    if (n_asp) fprintf(out, "  gl aspect ratio     %llu draws made narrower or lower, %llu that fill the screen left\n", (unsigned long long)n_asp, (unsigned long long)n_asp_full);
    fprintf(out, "  gl painted over     %llu copies left out, %llu targets started blank\n", (unsigned long long)n_cover_skip, (unsigned long long)n_cover_clear);
    fprintf(out, "  gl solid scenery    %llu batches drawn solid; not: %llu see-through texture, %llu see-through corners, %llu light\n", (unsigned long long)n_solid, (unsigned long long)n_solid_tex, (unsigned long long)n_solid_vtx, (unsigned long long)n_solid_no);
    fprintf(out, "  gl light programs   3D");
    for (int i = 0; i <= LEAN_N; i++) fprintf(out, " %llu", (unsigned long long)n_lean[i]);
    fprintf(out, "; 2D");
    for (int i = 0; i < LEAN_N; i++) fprintf(out, " %llu", (unsigned long long)n_lean2d[i]);
    fprintf(out, "; %llu tests left out\n", (unsigned long long)n_cut_free);
    fprintf(out, "  gl passes           %llu changes of target; the old depth dropped before a clear %llu times\n", (unsigned long long)n_passes, (unsigned long long)n_depth_dropped);
    fprintf(out, "  gl present          %llu frames from asynchronous copies, %llu from VRAM, %llu vblanks kept the last picture\n",
            (unsigned long long)n_present_async, (unsigned long long)n_present_vram, (unsigned long long)n_present_kept);
    fprintf(out, "  gl present direct   %llu vblanks drawn straight from the render target\n",
            (unsigned long long)n_present_direct);
    if (g_rs != 1.0f)
        fprintf(out, "  gl render scale     %.2fx; %llu frames shown without a copy for the CPU\n",
                (double)g_rs, (unsigned long long)n_present_skipped);
    if (n_gpu_frames)
        fprintf(out, "  gl GPU time         %llu frames, avg %.2f ms; <8.3 ms %llu, <16.7 %llu, <33.3 %llu, more %llu\n",
                (unsigned long long)n_gpu_frames, (double)g_gpu_ns / 1e6 / (double)n_gpu_frames,
                (unsigned long long)g_gpu_hist[0], (unsigned long long)g_gpu_hist[1],
                (unsigned long long)g_gpu_hist[2], (unsigned long long)g_gpu_hist[3]);
}

void gl_ge_counts(uint64_t *draws, uint64_t *uploads) {
    if (draws) *draws = n_draws;
    if (uploads) *uploads = n_uploads;
}
