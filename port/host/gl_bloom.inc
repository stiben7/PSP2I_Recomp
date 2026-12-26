/* Optional glow (Graphics menu, a strength from 0 to 100, 0 by default). Included by gl_ge.c after gl_shadow.inc.
 *
 * The game has a glow of its own: it draws what shines (photon blades, effects) once more into a picture of its own,
 * shrinks that to 256x128, blurs it there and adds it to the finished scene, just before the status display.
 * This one starts from the same picture at the full render size, adds the brightest parts of the scene, spreads
 * both over five sizes and lays the result over the scene at that same moment. The game's own stays as it is, so
 * the strength runs smoothly from "as the game" upwards, and menus and text never glow. */
#define BL_N 5
static volatile int g_bl_pct;
void gl_ge_set_glow(int pct) { g_bl_pct = pct < 0 ? 0 : pct > 100 ? 100 : pct; }
static GLuint g_bl_tex[BL_N], g_bl_fbo[BL_N], g_bl_samp, g_bl_first, g_bl_down, g_bl_up;
static GLint u_blf_s, u_blf_k, u_bld_s, u_blu_s, u_blu_k;
static int g_bl_ok = -1, g_bl_w, g_bl_h;
static uint32_t g_bl_mask;             /* where this frame's shining things were drawn; 0: not seen */
static uint64_t n_bl;

/* Armor lines as light: each batch drawn with a line texture is kept (its vertices, indexes and state) and
   drawn once more just before the glow runs, into a picture of its own that shares the scene's depth.
   The scene is complete by then, so a body or object in front of a line hides its light, whatever the
   draw order was. The glow then takes that picture as one more source. */
#define BLL_MAX 96
#define BLL_BYTES (6u << 20)
static GLuint g_bll_tex, g_bll_fbo, g_bll_rb;
static int g_bll_w, g_bll_h, g_bll_live;
static uint64_t n_bll, g_bll_frame;
static volatile float g_bll_k = 1.0f;
void gl_ge_set_line_glow(float k) { g_bll_k = k < 0.0f ? 0.0f : k > 8.0f ? 8.0f : k; }
static struct { __typeof__(B) b; uint32_t off, vb, ib; } g_bllq[BLL_MAX];
static uint8_t *g_bll_mem;
static uint32_t g_bll_used;
static int g_bll_n;
static void bl_line_keep(void) {
    if (!g_bl_pct || g_bll_k <= 0.0f || g_ip || g_pass || !B.t || !B.d || !B.d->rb || B.st.fb_fmt != 3 || B.t->sw < 480 || !B.st.blend) return;
    if (g_bll_frame != frame_no()) { g_bll_frame = frame_no(); g_bll_n = 0; g_bll_used = 0; }
    const uint32_t vb = (B.vend + 3u) & ~3u, ib = (uint32_t)B.nidx * 4u;
    if (!g_bll_mem) g_bll_mem = (uint8_t *)malloc(BLL_BYTES);
    if (!g_bll_mem || g_bll_n >= BLL_MAX || g_bll_used + vb + ib > BLL_BYTES) return;
    g_bllq[g_bll_n].b = B; g_bllq[g_bll_n].off = g_bll_used; g_bllq[g_bll_n].vb = vb; g_bllq[g_bll_n].ib = ib;
    memcpy(g_bll_mem + g_bll_used, g_tlb_v, vb); memcpy(g_bll_mem + g_bll_used + vb, g_tlb_i, ib);
    g_bll_used += vb + ib; g_bll_n++;
}
/* called by tl_flush during the replay, after it set the draw up for the scene: aim it at the line picture instead */
static void bl_line_state(void) {
    glBindFramebuffer(GL_FRAMEBUFFER, g_bll_fbo);
    glColorMask(1, 1, 1, 1);
    glDepthMask(GL_FALSE);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ZERO, GL_ONE);
}
/* draws the kept line batches of this frame that belong to scene t; returns 1 if the line picture holds any */
static int bl_lines_draw(rt_entry *t) {
    if (!g_bll_n || g_bll_frame != frame_no()) { g_bll_n = 0; return 0; }
    depth_entry *d = NULL;
    for (int i = 0; i < g_bll_n && !d; i++) if (g_bllq[i].b.t == t) d = g_bllq[i].b.d;
    if (!d) { g_bll_n = 0; return 0; }
    if (!g_bll_tex) { glGenTextures(1, &g_bll_tex); glGenFramebuffers(1, &g_bll_fbo); }
    if (g_bll_w != (int)t->sw || g_bll_h != (int)t->sh) {
        g_bll_w = (int)t->sw; g_bll_h = (int)t->sh;
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, g_bll_tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, g_bll_w, g_bll_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        glBindTexture(GL_TEXTURE_2D, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, g_bll_fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_bll_tex, 0);
        g_bll_rb = 0;
        fprintf(stderr, "gl: glow: armor lines picture %dx%d\n", g_bll_w, g_bll_h);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, g_bll_fbo);
    if (g_bll_rb != d->rb) { glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, d->rb); g_bll_rb = d->rb; }
    glColorMask(1, 1, 1, 1);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    int drawn = 0;
    g_bll_replay = 1;
    for (int i = 0; i < g_bll_n; i++) {
        if (g_bllq[i].b.t != t || g_bllq[i].b.d != d) continue;
        B = g_bllq[i].b; B.on = 1;
        memcpy(g_tlb_v, g_bll_mem + g_bllq[i].off, g_bllq[i].vb); memcpy(g_tlb_i, g_bll_mem + g_bllq[i].off + g_bllq[i].vb, g_bllq[i].ib);
        tl_flush();
        drawn++;
    }
    g_bll_replay = 0;
    B.on = 0;
    if (!(n_bll++ & 0x3FF) && n_bll < 0x2000) fprintf(stderr, "gl: glow: %d armor line batches drawn as light against the finished scene (of %d kept)\n", drawn, g_bll_n);
    g_bll_n = 0;
    glDepthMask(GL_TRUE);
    return drawn > 0;
}

static const char *BL_VS =
GLSL_HEADER
"uniform vec4 S; out vec2 v_uv;\n"
"void main() { vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)); v_uv = p * S.xy; gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }\n";
/* S: used part of the pictures, one of their pixels. K: 1 with the game's picture, weight of the scene's bright parts */
static const char *BL_FIRST_FS =
GLSL_HEADER
"uniform sampler2D F; uniform sampler2D M; uniform sampler2D L; uniform vec4 S; uniform vec4 K; in vec2 v_uv; out vec4 o_c;\n"
"vec3 hi(vec2 p) { vec3 c = texture(F, p).rgb; float m = 0.4 * max(c.r, max(c.g, c.b)) + dot(c, vec3(0.18, 0.33, 0.09)); return c * smoothstep(0.80, 1.0, m); }\n"
"void main() {\n"
"  vec2 a = S.zw, lim = S.xy - S.zw;\n"
"  vec2 p0 = min(v_uv + vec2(-a.x, -a.y), lim), p1 = min(v_uv + vec2(a.x, -a.y), lim), p2 = min(v_uv + vec2(-a.x, a.y), lim), p3 = min(v_uv + a, lim);\n"
"  vec3 c = K.y * 0.25 * (hi(p0) + hi(p1) + hi(p2) + hi(p3));\n"
"  if (K.x > 0.0) c += 0.25 * (texture(M, p0).rgb + texture(M, p1).rgb + texture(M, p2).rgb + texture(M, p3).rgb);\n"
"  if (K.z > 0.0) c += K.z * 0.25 * (texture(L, p0).rgb + texture(L, p1).rgb + texture(L, p2).rgb + texture(L, p3).rgb);\n"
"  o_c = vec4(min(c, vec3(1.0)), 1.0);\n"
"}\n";
static const char *BL_DOWN_FS =
GLSL_HEADER
"uniform sampler2D F; uniform vec4 S; in vec2 v_uv; out vec4 o_c;\n"
"void main() {\n"
"  vec2 a = S.zw; vec3 c = 4.0 * texture(F, v_uv).rgb;\n"
"  c += texture(F, v_uv - a).rgb + texture(F, v_uv + a).rgb + texture(F, v_uv + vec2(a.x, -a.y)).rgb + texture(F, v_uv + vec2(-a.x, a.y)).rgb;\n"
"  o_c = vec4(c * 0.125, 1.0);\n"
"}\n";
static const char *BL_UP_FS =
GLSL_HEADER
"uniform sampler2D F; uniform vec4 S; uniform vec4 K; in vec2 v_uv; out vec4 o_c;\n"
"void main() {\n"
"  vec2 a = S.zw; vec3 c = vec3(0.0);\n"
"  if (K.y > 0.0) { c = texture(F, v_uv).rgb * 6.0; }\n"      /* the last step is a whole screen: one read */
"  else {\n"
"    c += 2.0 * (texture(F, v_uv + vec2(-a.x, 0.0)).rgb + texture(F, v_uv + vec2(a.x, 0.0)).rgb + texture(F, v_uv + vec2(0.0, -a.y)).rgb + texture(F, v_uv + vec2(0.0, a.y)).rgb) * 0.5;\n"
"    c += 0.5 * (texture(F, v_uv - a).rgb + texture(F, v_uv + a).rgb + texture(F, v_uv + vec2(a.x, -a.y)).rgb + texture(F, v_uv + vec2(-a.x, a.y)).rgb);\n"
"  }\n"
"  c /= 6.0;\n"
"  o_c = vec4(K.y > 0.0 ? 1.0 - exp(-c * K.x) : c, 1.0);\n"      /* a large flash levels off instead of turning into a white sheet */
"}\n";

static int bl_ready(void) {
    if (g_bl_ok < 0) {
        g_bl_first = gl_program("glow first", BL_VS, BL_FIRST_FS);
        g_bl_down = gl_program("glow down", BL_VS, BL_DOWN_FS);
        g_bl_up = gl_program("glow up", BL_VS, BL_UP_FS);
        g_bl_ok = g_bl_first && g_bl_down && g_bl_up;
        if (!g_bl_ok) { fprintf(stderr, "gl: glow unavailable (shaders)\n"); return 0; }
        u_blf_s = glGetUniformLocation(g_bl_first, "S"); u_blf_k = glGetUniformLocation(g_bl_first, "K");
        u_bld_s = glGetUniformLocation(g_bl_down, "S");
        u_blu_s = glGetUniformLocation(g_bl_up, "S"); u_blu_k = glGetUniformLocation(g_bl_up, "K");
        glUseProgram(g_bl_first);
        glUniform1i(glGetUniformLocation(g_bl_first, "F"), 0); glUniform1i(glGetUniformLocation(g_bl_first, "M"), 1); glUniform1i(glGetUniformLocation(g_bl_first, "L"), 3);
        glGenSamplers(1, &g_bl_samp);
        glSamplerParameteri(g_bl_samp, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glSamplerParameteri(g_bl_samp, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glSamplerParameteri(g_bl_samp, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glSamplerParameteri(g_bl_samp, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        g_bl_w = 480; g_bl_h = 272;
        glGenTextures(BL_N, g_bl_tex); glGenFramebuffers(BL_N, g_bl_fbo);
        glActiveTexture(GL_TEXTURE0);
        for (int k = 0; k < BL_N; k++) {
            glBindTexture(GL_TEXTURE_2D, g_bl_tex[k]);
            glTexImage2D(GL_TEXTURE_2D, 0, 0x8059 /* GL_RGB10_A2 */, g_bl_w >> k, g_bl_h >> k, 0, GL_RGBA, 0x8368 /* 2_10_10_10_REV */, NULL);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
            glBindFramebuffer(GL_FRAMEBUFFER, g_bl_fbo[k]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_bl_tex[k], 0);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) g_bl_ok = 0;
        }
        glBindTexture(GL_TEXTURE_2D, 0);
        fprintf(stderr, "gl: glow %s\n", g_bl_ok ? "ready" : "unavailable (targets)");
    }
    return g_bl_ok;
}

static void bl_run(rt_entry *t, rt_entry *m, float s) {
    const int lines = bl_lines_draw(t);   /* before any glow state: it draws with the game's own programs */
    const float ux = 480.0f * g_rs / (float)t->sw, uy = 272.0f * g_rs / (float)t->sh;
    glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND); glDisable(GL_CULL_FACE); glDisable(GL_DEPTH_TEST);
    glColorMask(1, 1, 1, 1);
    glBindVertexArray(g_xvao);
    glUseProgram(g_bl_first);
    /* four reads, each between four pixels: at 1080p the whole 4x4 block is seen, so thin blades do not flicker */
    const float d = g_rs >= 3.0f ? 1.0f : 0.25f * g_rs;
    glUniform4f(u_blf_s, ux, uy, d / (float)t->sw, d / (float)t->sh);
    glUniform4f(u_blf_k, m ? 1.0f : 0.0f, 0.16f, lines ? 0.55f * g_bll_k : 0.0f, 0.0f);
    glActiveTexture(GL_TEXTURE0 + 3); glBindTexture(GL_TEXTURE_2D, lines ? g_bll_tex : 0); glBindSampler(3, g_bl_samp);
    glActiveTexture(GL_TEXTURE0 + 1); glBindTexture(GL_TEXTURE_2D, m ? m->tex : 0); glBindSampler(1, g_bl_samp);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, t->tex); glBindSampler(0, g_bl_samp);
    glBindFramebuffer(GL_FRAMEBUFFER, g_bl_fbo[0]); sh_forget(GL_COLOR_ATTACHMENT0, 1);
    glViewport(0, 0, g_bl_w, g_bl_h);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glActiveTexture(GL_TEXTURE0 + 3); glBindTexture(GL_TEXTURE_2D, 0); glBindSampler(3, 0);
    glActiveTexture(GL_TEXTURE0 + 1); glBindTexture(GL_TEXTURE_2D, 0); glBindSampler(1, 0);
    glActiveTexture(GL_TEXTURE0);
    glUseProgram(g_bl_down);
    for (int k = 1; k < BL_N; k++) {
        glUniform4f(u_bld_s, 1.0f, 1.0f, 1.0f / (float)(g_bl_w >> (k - 1)), 1.0f / (float)(g_bl_h >> (k - 1)));
        glBindTexture(GL_TEXTURE_2D, g_bl_tex[k - 1]);
        glBindFramebuffer(GL_FRAMEBUFFER, g_bl_fbo[k]); sh_forget(GL_COLOR_ATTACHMENT0, 1);
        glViewport(0, 0, g_bl_w >> k, g_bl_h >> k);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    /* back up: every size keeps a share of its own, the rest comes from the wider ones */
    glUseProgram(g_bl_up);
    glUniform4f(u_blu_k, 1.0f, 0.0f, 0.0f, 0.0f);
    glEnable(GL_BLEND);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    glBlendColor(0, 0, 0, 0.72f);
    glBlendFuncSeparate(0x8003 /* constant alpha */, 0x8004 /* 1 - constant alpha */, GL_ZERO, GL_ONE);
    for (int k = BL_N - 1; k > 0; k--) {
        glUniform4f(u_blu_s, 1.0f, 1.0f, 0.5f / (float)(g_bl_w >> k), 0.5f / (float)(g_bl_h >> k));
        glBindTexture(GL_TEXTURE_2D, g_bl_tex[k]);
        glBindFramebuffer(GL_FRAMEBUFFER, g_bl_fbo[k - 1]);
        glViewport(0, 0, g_bl_w >> (k - 1), g_bl_h >> (k - 1));
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    /* over the scene as "screen": white stays white, nothing clips */
    bind_target(t, NULL);
    glViewport(0, 0, rs_px(480), rs_px(272));
    glColorMask(1, 1, 1, 0);
    glBlendFuncSeparate(GL_ONE_MINUS_DST_COLOR, GL_ONE, GL_ZERO, GL_ONE);
    glUniform4f(u_blu_s, 1.0f, 1.0f, 0.0f, 0.0f);
    glUniform4f(u_blu_k, 12.0f * s, 1.0f, 0.0f, 0.0f);
    glBindTexture(GL_TEXTURE_2D, g_bl_tex[0]);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisable(GL_BLEND);
    glColorMask(1, 1, 1, 1);
    glBindTexture(GL_TEXTURE_2D, 0); glBindSampler(0, 0);
    n_bl++;
}

/* Every draw comes by here: notes the game's picture of shining things, and runs just before the game adds its own glow. */
static void bl_note(const psp_gpu_state *st) {
    if (!g_bl_pct || g_ip || !st->tex || st->tex_psm != 3 || st->through || st->clear || st->fb_fmt != 3) return;
    if ((st->tex_addr & 0x0F000000u) != 0x04000000u) return;
    if (st->fb_stride == 256 && st->tex_w == 512 && st->tex_h == 512 && st->tex_bufw == 512 && !st->blend) { g_bl_mask = vram_off(st->tex_addr); return; }
    if (!g_bl_mask || st->fb_stride != 512 || st->tex_w != 256 || st->tex_h != 128 || st->tex_bufw != 256 || !st->blend || st->beq != 0 ||
        st->bsrc != 10 || st->bdst != 10 || st->fixa != 0xFFFFFF || st->fixb != 0xFFFFFF) return;
    const uint32_t mask = g_bl_mask;
    g_bl_mask = 0;
    tl_flush();
    rt_entry *t = rt_find(vram_off(st->fb_addr), 512, 3), *m = rt_find(mask, 512, 3);
    if (!t || !t->dirty || t == m || t->w < 480 || t->h < 272 || (m && (m->sw != t->sw || m->sh < rs_px(272)))) return;
    sh_late(st);   /* shadows still waiting belong under the glow */
    if (bl_ready()) bl_run(t, m, (float)g_bl_pct / 100.0f);
}
