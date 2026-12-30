#include "gl_load.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define GL_DEFINE(ret, name, args) PFN_##name p_##name;
GL_FUNCS(GL_DEFINE)
GL_FUNCS_OPT(GL_DEFINE)
#undef GL_DEFINE

int gl_load(void *(*get)(const char *name)) {
    int missing = 0;
#define GL_GET(ret, name, args) \
    p_##name = (PFN_##name)get(#name); \
    if (!p_##name) { fprintf(stderr, "gl: missing %s\n", #name); missing++; }
    GL_FUNCS(GL_GET)
#undef GL_GET
#define GL_GET_OPT(ret, name, args) p_##name = (PFN_##name)get(#name);
    GL_FUNCS_OPT(GL_GET_OPT)
#undef GL_GET_OPT
    return missing;
}

/* ---- linked programs kept between runs ----
 * Compiling a program takes the driver tens of ms, and most are first needed in the first frames of a scene.
 * The driver's own binary of each linked program is saved under a hash of its sources and of the driver's
 * name and version; a driver that refuses it (updated, damaged file) just gets the sources again. */
static char g_pc_dir[1100];
void gl_program_cache(const char *dir) {
    if (!dir || !dir[0]) return;
    snprintf(g_pc_dir, sizeof g_pc_dir, "%s/shaders", dir);
#ifdef _WIN32
    g_pc_dir[0] = 0;   /* phones only for now */
#else
    mkdir(g_pc_dir, 0777);
#endif
}
static double pc_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6; }
static uint64_t pc_hash(uint64_t h, const char *s) {
    if (s) while (*s) h = (h ^ (uint8_t)*s++) * 1099511628211ull;
    return (h ^ 0xFFu) * 1099511628211ull;
}
static int pc_on(void) { return g_pc_dir[0] && p_glGetProgramBinary && p_glProgramBinary && p_glProgramParameteri; }
static uint64_t pc_key(const char *what, const char *const *src, int n) {
    uint64_t h = pc_hash(0xCBF29CE484222325ull, what);
    h = pc_hash(h, (const char *)glGetString(GL_RENDERER));
    h = pc_hash(h, (const char *)glGetString(GL_VERSION));
    for (int i = 0; i < n; i++) h = pc_hash(h, src[i]);
    return h;
}
typedef struct { uint32_t magic, format, len; uint32_t sum; uint64_t key; } pc_head;
static uint32_t pc_sum(const uint8_t *p, uint32_t n) { uint32_t h = 2166136261u; while (n--) h = (h ^ *p++) * 16777619u; return h; }
static GLuint pc_load(const char *what, uint64_t key) {
    if (!pc_on()) return 0;
    const double t0 = pc_ms();
    char p[1200];
    snprintf(p, sizeof p, "%s/%016llx.bin", g_pc_dir, (unsigned long long)key);
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    pc_head h;
    uint8_t *b = NULL;
    GLuint prog = 0;
    if (fread(&h, sizeof h, 1, f) == 1 && h.magic == 0x31425350u && h.key == key && h.len && h.len < (16u << 20) && (b = (uint8_t *)malloc(h.len))
        && fread(b, 1, h.len, f) == h.len && pc_sum(b, h.len) == h.sum) {
        prog = glCreateProgram();
        p_glProgramBinary(prog, h.format, b, (GLsizei)h.len);
        GLint ok = 0;
        glGetProgramiv(prog, GL_LINK_STATUS, &ok);
        while (glGetError() != GL_NO_ERROR) { }
        if (!ok) { glDeleteProgram(prog); prog = 0; }
    }
    free(b);
    fclose(f);
    if (prog) fprintf(stderr, "gl: %s program: from the cache in %.1f ms\n", what, pc_ms() - t0);
    else remove(p);
    return prog;
}
static void pc_save(const char *what, GLuint prog, uint64_t key, double t0) {
    fprintf(stderr, "gl: %s program: compiled in %.1f ms\n", what, pc_ms() - t0);
    if (!pc_on()) return;
    GLint len = 0;
    glGetProgramiv(prog, 0x8741 /* GL_PROGRAM_BINARY_LENGTH */, &len);
    uint8_t *b = len > 0 && len < (16 << 20) ? (uint8_t *)malloc((size_t)len) : NULL;
    if (b) {
        GLsizei got = 0;
        GLenum fmt = 0;
        p_glGetProgramBinary(prog, len, &got, &fmt, b);
        char p[1200], q[1210];
        snprintf(p, sizeof p, "%s/%016llx.bin", g_pc_dir, (unsigned long long)key);
        snprintf(q, sizeof q, "%s.tmp", p);
        FILE *f = got > 0 ? fopen(q, "wb") : NULL;
        if (f) {
            const pc_head h = { 0x31425350u, fmt, (uint32_t)got, pc_sum(b, (uint32_t)got), key };
            const int ok = fwrite(&h, sizeof h, 1, f) == 1 && fwrite(b, 1, (size_t)got, f) == (size_t)got;
            if (fclose(f) == 0 && ok) rename(q, p); else remove(q);
        }
        free(b);
    }
    while (glGetError() != GL_NO_ERROR) { }
}

static GLuint shader(const char *what, GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetShaderInfoLog(s, (GLsizei)sizeof log, NULL, log);
        fprintf(stderr, "gl: %s %s shader: %s\n", what, type == GL_VERTEX_SHADER ? "vertex" : type == GL_FRAGMENT_SHADER ? "fragment" : "tessellation", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

/* the same with the two tessellation stages between */
GLuint gl_program_tess(const char *what, const char *vs, const char *tcs, const char *tes, const char *fs) {
    const char *const src[4] = { vs, tcs, tes, fs };
    const uint64_t key = pc_key(what, src, 4);
    const GLuint kept = pc_load(what, key);
    if (kept) return kept;
    const double t0 = pc_ms();
    GLuint s[4] = { shader(what, GL_VERTEX_SHADER, vs), shader(what, 0x8E88 /* GL_TESS_CONTROL_SHADER */, tcs),
                    shader(what, 0x8E87 /* GL_TESS_EVALUATION_SHADER */, tes), shader(what, GL_FRAGMENT_SHADER, fs) };
    GLuint p = s[0] && s[1] && s[2] && s[3] ? glCreateProgram() : 0;
    for (int i = 0; i < 4; i++) { if (p && s[i]) glAttachShader(p, s[i]); if (s[i]) glDeleteShader(s[i]); }
    if (!p) return 0;
    if (pc_on()) p_glProgramParameteri(p, 0x8257 /* GL_PROGRAM_BINARY_RETRIEVABLE_HINT */, GL_TRUE);
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog(p, (GLsizei)sizeof log, NULL, log);
        fprintf(stderr, "gl: %s program: %s\n", what, log);
        return 0;
    }
    pc_save(what, p, key, t0);
    return p;
}

GLuint gl_program(const char *what, const char *vs, const char *fs) {
    const char *const src[2] = { vs, fs };
    const uint64_t key = pc_key(what, src, 2);
    const GLuint kept = pc_load(what, key);
    if (kept) return kept;
    const double t0 = pc_ms();
    GLuint v = shader(what, GL_VERTEX_SHADER, vs), f = shader(what, GL_FRAGMENT_SHADER, fs);
    if (!v || !f) { if (v) glDeleteShader(v); if (f) glDeleteShader(f); return 0; }
    GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glBindAttribLocation(p, 0, "a_p");
    glBindAttribLocation(p, 1, "a_uv");
    glBindAttribLocation(p, 2, "a_c");
    glBindAttribLocation(p, 3, "a_f");
    glBindFragDataLocation(p, 0, "o_c");
    if (pc_on()) p_glProgramParameteri(p, 0x8257, GL_TRUE);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog(p, (GLsizei)sizeof log, NULL, log);
        fprintf(stderr, "gl: %s program: %s\n", what, log);
        return 0;
    }
    pc_save(what, p, key, t0);
    return p;
}
