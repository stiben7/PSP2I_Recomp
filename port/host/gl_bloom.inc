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

static const char *BL_VS =
GLSL_HEADER
"uniform vec4 S; out vec2 v_uv;\n"
"void main() { vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)); v_uv = p * S.xy; gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }\n";
/* S: used part of the pictures, one of their pixels. K: 1 with the game's picture, weight of the scene's bright parts */
static const char *BL_FIRST_FS =
GLSL_HEADER
"uniform sampler2D F; uniform sampler2D M; uniform vec4 S; uniform vec4 K; in vec2 v_uv; out vec4 o_c;\n"
"vec3 hi(vec2 p) { vec3 c = texture(F, p).rgb; float m = 0.4 * max(c.r, max(c.g, c.b)) + dot(c, vec3(0.18, 0.33, 0.09)); return c * smoothstep(0.80, 1.0, m); }\n"
"void main() {\n"
"  vec2 a = S.zw, lim = S.xy - S.zw;\n"
"  vec2 p0 = min(v_uv + vec2(-a.x, -a.y), lim), p1 = min(v_uv + vec2(a.x, -a.y), lim), p2 = min(v_uv + vec2(-a.x, a.y), lim), p3 = min(v_uv + a, lim);\n"
"  vec3 c = K.y * 0.25 * (hi(p0) + hi(p1) + hi(p2) + hi(p3));\n"
"  if (K.x > 0.0) c += 0.25 * (texture(M, p0).rgb + texture(M, p1).rgb + texture(M, p2).rgb + texture(M, p3).rgb);\n"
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
        glUniform1i(glGetUniformLocation(g_bl_first, "F"), 0); glUniform1i(glGetUniformLocation(g_bl_first, "M"), 1);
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
    const float ux = 480.0f * g_rs / (float)t->sw, uy = 272.0f * g_rs / (float)t->sh;
    glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND); glDisable(GL_CULL_FACE); glDisable(GL_DEPTH_TEST);
    glColorMask(1, 1, 1, 1);
    glBindVertexArray(g_xvao);
    glUseProgram(g_bl_first);
    /* four reads, each between four pixels: at 1080p the whole 4x4 block is seen, so thin blades do not flicker */
    const float d = g_rs >= 3.0f ? 1.0f : 0.25f * g_rs;
    glUniform4f(u_blf_s, ux, uy, d / (float)t->sw, d / (float)t->sh);
    glUniform4f(u_blf_k, m ? 1.0f : 0.0f, 0.16f, 0.0f, 0.0f);
    glActiveTexture(GL_TEXTURE0 + 1); glBindTexture(GL_TEXTURE_2D, m ? m->tex : 0); glBindSampler(1, g_bl_samp);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, t->tex); glBindSampler(0, g_bl_samp);
    glBindFramebuffer(GL_FRAMEBUFFER, g_bl_fbo[0]); sh_forget(GL_COLOR_ATTACHMENT0, 1);
    glViewport(0, 0, g_bl_w, g_bl_h);
    glDrawArrays(GL_TRIANGLES, 0, 3);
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
