/* Optional real shadows (Graphics menu, off by default). Included by gl_ge.c, after tl_issue().
 *
 * The game draws the map, then the characters, then one flat round decal under each character, then
 * the bloom copy and the menus. While shadows are on, the characters' triangles are posed
 * on the CPU as they are issued, into one list. A full city is about 800 separate pieces; drawn one
 * by one again they cost 7 ms a frame, as one list next to nothing.
 * The first decal of the frame draws the list from the light into a shadow map,
 * and darkens the pixels of the finished scene that the map says are hidden from it. The map has three
 * parts: a sharp one for the ground near the camera, a wide one for the distance, and the sharp one again
 * with only the characters in it, for what falls on scenery that casts a shadow itself. The decals
 * themselves are never drawn while shadows are on. Characters that arrive after the first decal are
 * done at the next one. Characters do not receive shadows: they are masked out.
 *
 * Three more options build on this. Object shadows add the scenery that stands up from the ground
 * (trees, plants, fences, small props) to the list. Contact shadows follow the scene's depth a few
 * units towards the light, for what is too small or too close to the ground for the map. Ambient
 * occlusion darkens corners and creases, also without real shadows. The last two are worked out at
 * half the resolution and smoothed without crossing edges.
 *
 * Every matrix the game sends already includes the camera, so all of this happens in eye space. The
 * axes of the map itself give the world's up direction and a heading for the light. */

#define SH_VERTS 110000     /* fits one section of the vertex ring */
#define SH_IDX   600000
#define SH_SEGS  2048
#define SH_REACH 130.0f      /* half the side of the square the shadow map covers, in game units */
#define SH_WIDE  520.0f      /* the same for the wide half */
#define SH_FAR0  750.0f      /* shadows start fading here and are gone at SH_FAR1 */
#define SH_FAR1  950.0f
#define SH_VOTES 24
#define SH_AO_R  9.0f        /* how far ambient occlusion looks, about half a character */
#define SH_CON   4.5f        /* length of a contact shadow */

typedef struct { float p[3], uv[2]; } sh_vert;
typedef struct { float lo[3], hi[3]; } sh_box;
typedef struct { GLuint tex; float cut; uint32_t first, count; sh_box b; int thing; } sh_seg;   /* cut: 0 for characters */
typedef struct { uint32_t first, count; sh_box b; int thing; } sh_run;   /* solid triangles that lie together, and where; thing: 0 characters, 1 scenery, 2 a wall picture */
#define SH_RUNS 4096
static sh_run g_sh_run[SH_RUNS];
static int g_sh_nrun, g_sh_nrun0;
static const sh_box SH_NOBOX = { { 1e30f, 1e30f, 1e30f }, { -1e30f, -1e30f, -1e30f } };
typedef struct { float x[3], y[3], z[3], o[3]; uint32_t n; } sh_vote;

static volatile int g_sh_mode;          /* 0 off, 1 low, 2 medium, 3 high */
static volatile int g_sh_char;         /* character lighting: 1 soft, 2 full with shadows on themselves */
static volatile int g_sh_obj, g_sh_con, g_sh_ao;   /* object shadows, contact shadows, ambient occlusion (0 to 2) */
#define SH_ON (g_sh_mode || g_sh_ao)
static int g_pl_n;   /* photon lights noted in this picture */
static void pl_next(void);
static void rf_next(void);
/* What each pass costs: one picture in about a hundred, every pass is followed by a wait until the GPU has finished
   it, and the time is added up for the report. The waits cost time themselves, so only a few pictures take them.
   0 the scene's own drawing still pending, 1 shadow maps, 2 depth copy and marks, 3 ambient occlusion and contact
   shadows, 4 the darkening pass, 5 pending before the lights, 6 room lights, 7 glow */
static uint64_t g_tm_ns[8], g_tm_n[8], g_tm_t0, g_tm_calls[2];
static int g_tm_live;
static void tm_end(int k) { if (!g_tm_live) return; glFinish(); const uint64_t n = tm_now(); g_tm_ns[k] += n - g_tm_t0; g_tm_n[k]++; g_tm_t0 = n; }
/* off unless PSP2I_PASS_TIMES=1: the waits themselves cost a timed picture 10-20 ms, a visible stutter every 97 pictures */
static void tm_begin(int which, int k) {
    static int on = -1;
    if (on < 0) { const char *e = getenv("PSP2I_PASS_TIMES"); on = e && e[0] == '1'; }
    if (!on) return;
    g_tm_live = ++g_tm_calls[which] % 97u == 50u; if (g_tm_live) { g_tm_t0 = tm_now(); tm_end(k); } }
static GLuint g_sh_raw, g_ao_prog, g_ab_prog, g_ao_tex[2], g_ao_fbo[2];
static uint32_t g_ao_w, g_ao_h, g_sh_posed;
static GLint u_ao_p, u_ao_v, u_ao_a, u_ao_c, u_ao_l, u_ao_g, u_ab_d;
static uint64_t n_sh_obj, n_sh_ao;
static int g_sh_ok = -1, g_sh_size;     /* -1: not set up yet, 0: failed, 1: ready */
static sh_vert g_sh_v[SH_VERTS];
static uint32_t g_sh_i[SH_IDX], g_sh_ia[SH_IDX];   /* solid pieces; pieces cut out by their texture's alpha */
static sh_seg g_sh_seg[SH_SEGS];
static uint32_t g_sh_nv, g_sh_ni, g_sh_nia;
static int g_sh_nseg, g_sh_bits;
static int g_sh_n, g_sh_done, g_sh_full;
static int g_sh_n0, g_sh_nseg0;          /* casters already done this frame */
static GLuint g_sh_vao, g_sh_vb, g_sh_ib;
static rt_entry *g_sh_t;
static sh_vote g_shv[SH_VOTES];
static int g_shv_n;
static GLuint g_sh_cprog, g_sh_tex, g_sh_fbo, g_shm_tex, g_shm_dep, g_shm_fbo;
static GLint u_shc_lm;
static uint32_t g_shm_w, g_shm_h;
static GLint u_shc_sm, u_shc_k;
static uint64_t n_sh_frames, n_sh_casts, n_sh_hidden, n_sh_far, n_sh_late, n_sh_over;

void gl_ge_set_shadows(int mode) { g_sh_mode = mode < 0 || mode > 3 ? 0 : mode; }
static volatile int g_sh_sun;   /* sun shading on the areas: 0 off, 1 gentle, 2 strong */
void gl_ge_set_sun_shading(int m) { g_sh_sun = m < 0 || m > 2 ? 0 : m; }
static volatile int g_sh_cloud;   /* cloud shadows on the ground: 0 off, 1 gentle, 2 strong */
void gl_ge_set_cloud_shadows(int m) { g_sh_cloud = m < 0 || m > 2 ? 0 : m; }
static volatile int g_sh_psu;   /* character lighting in the PSU style: a clear lit and shaded side, a band of light on hair */
void gl_ge_set_char_light(int mode) { g_sh_psu = mode == 3; g_sh_char = mode < 0 || mode > 3 ? 0 : mode == 3 ? 2 : mode; }
static volatile int g_refl;            /* reflections: 0 off, 1 low, 2 medium, 3 high; only where the character light is */
void gl_ge_set_reflections(int mode) { g_refl = mode < 0 || mode > 3 ? 0 : mode; }
static volatile int g_sh_src;          /* where the shadow light comes from: 0 one fixed heading of the map, 1 the game's own light */
void gl_ge_set_shadow_light(int src) { g_sh_src = src == 1; }
/* tuning (set_now debug_water=level,fade / off): ground below this height (along the map's up, from its origin) is under water */
static volatile int g_sh_wet; static float g_sh_wlevel, g_sh_wfade = 4.0f;
/* A shadow stops at the first piece of the map between its caster and the place it would fall on: without this the
   shadow of somebody on a platform or a bench shows on it and once more on the floor below, because the map itself
   casts nothing. Looked for on the screen: from the shaded place towards the light, over "length" (a body is about
   13 high), a piece of the map that hides the path by less than "thick" is in the way. 0 length: off. */
static volatile float g_sh_blk_len = 0.0f /* off: its edge comes out stepped, and it does not do what the user asked for */, g_sh_blk_thick = 2.0f;
void gl_ge_debug_block(const char *v) {
    float a = 18.0f, b = 2.0f; sscanf(v, "%f,%f", &a, &b);
    g_sh_blk_len = a < 0.0f ? 0.0f : a > 80.0f ? 80.0f : a; g_sh_blk_thick = b < 0.2f ? 0.2f : b > 20.0f ? 20.0f : b;
    fprintf(stderr, "gl: shadows stop at the map: path %.1f long, hidden by less than %.1f\n", g_sh_blk_len, g_sh_blk_thick);
}
void gl_ge_debug_water(const char *v) {
    float a = 0, b = 4; const int n = sscanf(v, "%f,%f", &a, &b);
    if (n < 1) { g_sh_wet = 0; fprintf(stderr, "gl: water level: off\n"); return; }
    g_sh_wlevel = a; g_sh_wfade = b < 0.01f ? 0.01f : b; g_sh_wet++; if (!g_sh_wet) g_sh_wet = 1;
    fprintf(stderr, "gl: water level: %.2f, light gone %.2f below it\n", g_sh_wlevel, g_sh_wfade);
}
/* tuning (set_now debug_tint=N or N,wr,wg,wb,cr,cg,cb): sunlit places lean to the first tone, shade to the second; N percent, 0 off */
static volatile int g_sh_tint; static float g_sh_tw[3] = { 1.10f, 1.02f, 0.86f }, g_sh_tc[3] = { 0.82f, 0.95f, 1.16f };
void gl_ge_debug_tint(const char *v) {
    float a[7]; const int n = sscanf(v, "%f,%f,%f,%f,%f,%f,%f", a, a + 1, a + 2, a + 3, a + 4, a + 5, a + 6);
    if (n < 1) return;
    if (n == 7) { memcpy(g_sh_tw, a + 1, 12); memcpy(g_sh_tc, a + 4, 12); }
    g_sh_tint = a[0] < 0 ? 0 : a[0] > 100 ? 100 : (int)a[0];
    fprintf(stderr, "gl: sun tint: %d%% (sunlit %.2f %.2f %.2f, shade %.2f %.2f %.2f)\n", g_sh_tint, g_sh_tw[0], g_sh_tw[1], g_sh_tw[2], g_sh_tc[0], g_sh_tc[1], g_sh_tc[2]);
}
/* tuning (set_now debug_sunlit=N): sides turned to the sun brighter by up to N percent; 0 off */
static volatile int g_sh_lit;
void gl_ge_debug_sunlit(int pct) { g_sh_lit = pct < 0 ? 0 : pct > 100 ? 100 : pct; fprintf(stderr, "gl: sunlit sides: up to %d%% brighter\n", g_sh_lit); }
/* tuning (set_now debug_sun=heading,up in degrees; debug_sun=off): the sun on the map's own axes, heading 0 = +x, 90 = +z */
static volatile int g_sh_sunset; static float g_sh_sundir[3];
void gl_ge_debug_sun(int on, float heading_deg, float up_deg) {
    const float h = heading_deg * 0.01745329f, e = (up_deg < 12.0f ? 12.0f : up_deg > 89.0f ? 89.0f : up_deg) * 0.01745329f;
    g_sh_sundir[0] = cosf(e) * cosf(h); g_sh_sundir[1] = sinf(e); g_sh_sundir[2] = cosf(e) * sinf(h);
    g_sh_sunset = on;
    fprintf(stderr, "gl: sun: %s (heading %.0f, %.0f above the horizon; map axes %.2f %.2f %.2f)\n", on ? "set by debug_sun" : "the fixed light", heading_deg, up_deg, g_sh_sundir[0], g_sh_sundir[1], g_sh_sundir[2]);
}
void gl_ge_set_shadow_extras(int objects, int contact, int ao) {
    g_sh_obj = objects != 0; g_sh_con = contact != 0; g_sh_ao = ao < 0 || ao > 2 ? 0 : ao;
}

/* a pixel of the depth copy, back to eye space. f: real pixels to a PSP pixel */
#define SH_EYE_GLSL \
"float eye_z(float d) { float zc = (d * 65535.0 - V[1].z) / V[0].z; return (P[2].w - zc * P[3].w) / (zc * P[3].z - P[2].z); }\n" \
"vec3 eye_at(vec2 px, float d, float f) {\n" \
"  float ez = eye_z(d), w = P[3].z * ez + P[3].w;\n" \
"  vec2 c = (px / f - V[1].xy) / V[0].xy;\n" \
"  return vec3((c.x * w - P[0].z * ez - P[0].w) / P[0].x, (c.y * w - P[1].z * ez - P[1].w) / P[1].y, ez);\n" \
"}\n"

/* Half resolution: x how open the pixel is, y how much of the light something close by takes, z distance.
   A: ambient samples (0 none), radius, contact steps (0 none), length. C: pixels to a PSP pixel, size of the copy */
static const char *AO_FS =
GLSL_HEADER
"uniform sampler2D D; uniform sampler2D M; uniform sampler2D H; uniform vec4 P[4]; uniform vec4 V[2]; uniform vec4 A; uniform vec4 C; uniform vec4 L; uniform vec4 G;\n"
"out vec4 o_c;\n"
SH_EYE_GLSL
"ivec2 top;\n"
"float dep(ivec2 q) { return texelFetch(D, clamp(q, ivec2(0), top), 0).r; }\n"
"void main() {\n"
"  top = ivec2(C.yz) - 1;\n"
"  ivec2 at = min(ivec2(gl_FragCoord.xy) * 2, top);\n"
"  float d = dep(at);\n"
"  o_c = vec4(1.0, 0.0, 1.0e4, 1.0);\n"
"  if (d <= 0.0) return;\n"
"  vec2 px = vec2(at) + 0.5;\n"
"  vec3 e = eye_at(px, d, C.x);\n"
"  float w = P[3].z * e.z + P[3].w;\n"
"  if (w <= 0.0) return;\n"
"  o_c.z = w;\n"
"  if (w > 420.0) return;\n"
"  float rnd = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));\n"
"  float dl = dep(at - ivec2(1, 0)), dr = dep(at + ivec2(1, 0)), du = dep(at - ivec2(0, 1)), dd = dep(at + ivec2(0, 1));\n"
"  vec3 hx = abs(dr - d) < abs(d - dl) ? eye_at(px + vec2(1, 0), dr, C.x) - e : e - eye_at(px - vec2(1, 0), dl, C.x);\n"
"  vec3 hy = abs(dd - d) < abs(d - du) ? eye_at(px + vec2(0, 1), dd, C.x) - e : e - eye_at(px - vec2(0, 1), du, C.x);\n"
"  vec3 n = cross(hx, hy); float nl = length(n);\n"
"  if (nl <= 0.0) return;\n"
"  n /= nl; if (dot(n, e) > 0.0) n = -n;\n"
"  float unit = abs(P[0].x * V[0].x) * C.x / w;\n"           /* pixels to a game unit here */
"  float rad = min(A.y * unit, 0.12 * C.y);\n"
"  if (A.x > 0.0 && rad > 3.0) {\n"
"    float sum = 0.0, r2 = A.y * A.y;\n"
"    if (rad > 12.0 && C.w > 0.0) {\n"
"      ivec2 ht = ivec2(top.x >> 1, top.y >> 1);\n"
"      vec2 ip = 1.0 / vec2(P[0].x, P[1].y), cs = 2.0 / (C.x * V[0].xy), c0 = (0.5 / C.x - V[1].xy) / V[0].xy;\n"
"      vec2 pz = vec2(P[0].z, P[1].z), pw = vec2(P[0].w, P[1].w);\n"
"      float bias = 0.12 + 0.003 * w, ir2 = 1.0 / r2, ia = 1.0 / A.x, ca = cos(6.2831853 * rnd), sa = sin(6.2831853 * rnd);\n"
"      for (float i = 0.0; i < A.x; i += 1.0) {\n"
"        ivec2 q = ivec2(floor((px + vec2(ca, sa) * ((i + 0.5) * ia * rad + 1.5)) * 0.5));\n"
"        float k = ca; ca = ca * -0.73736888 - sa * 0.67549029; sa = sa * -0.73736888 + k * 0.67549029;\n"
"        if (any(lessThan(q, ivec2(0))) || any(greaterThan(q, ht))) continue;\n"
"        float z = texelFetch(H, q, 0).r;\n"
"        if (z > 1.0e8) continue;\n"
"        vec3 v = vec3(((c0 + vec2(q) * cs) * (P[3].z * z + P[3].w) - pz * z - pw) * ip, z) - e;\n"
"        float vv = dot(v, v);\n"
"        sum += max(1.0 - vv * ir2, 0.0) * max((dot(v, n) - bias) * inversesqrt(vv + 0.05), 0.0);\n"
"      }\n"
"    } else for (float i = 0.0; i < A.x; i += 1.0) {\n"
"      float a = (i + 0.5) / A.x, t = 6.2831853 * rnd + i * 2.3999632;\n"
"      ivec2 q = ivec2(px + vec2(cos(t), sin(t)) * (a * rad + 1.5));\n"
"      if (any(lessThan(q, ivec2(0))) || any(greaterThan(q, top))) continue;\n"
"      float dq = dep(q);\n"
"      if (dq <= 0.0) continue;\n"
"      vec3 v = eye_at(vec2(q) + 0.5, dq, C.x) - e;\n"
"      float vv = dot(v, v);\n"
"      sum += max(1.0 - vv / r2, 0.0) * max((dot(v, n) - 0.12 - 0.003 * w) / sqrt(vv + 0.05), 0.0);\n"
"    }\n"
"    o_c.x = clamp(1.0 - 2.4 * sum / A.x, 0.0, 1.0);\n"
"  }\n"
/* only on what faces up: on a wall it reads as a drop shadow beside everything that sticks out */
"  float flat_ = A.z > 0.0 && w < 260.0 ? smoothstep(0.75, 0.92, dot(n, G.xyz)) : 0.0;\n"
"  if (flat_ > 0.0) {\n"
"    vec3 s = e + n * (0.12 + 0.002 * w);\n"
"    for (float i = 0.0; i < A.z; i += 1.0) {\n"
"      float a = (i + 0.35 + 0.65 * rnd) / A.z;\n"
"      vec3 p = s + L.xyz * (a * A.w);\n"
"      float pw = P[3].z * p.z + P[3].w;\n"
"      if (pw <= 0.0) break;\n"
"      vec2 c = (vec2(P[0].x * p.x + P[0].z * p.z + P[0].w, P[1].y * p.y + P[1].z * p.z + P[1].w) / pw * V[0].xy + V[1].xy) * C.x;\n"
"      ivec2 q = ivec2(floor(c));\n"
"      if (any(lessThan(q, ivec2(0))) || any(greaterThan(q, top))) break;\n"
"      float dq = dep(q);\n"
"      if (dq <= 0.0) continue;\n"
"      float over = eye_z(dq) - p.z;\n"
"      if (over > 0.10 + 0.0015 * w && over < 2.0) {\n"
"        float kind = texelFetch(M, q, 0).r; if (kind > 0.1 && kind < 0.3) continue;\n"   /* a wall picture */
"        o_c.y = flat_ * 0.75 * (1.0 - a) * (1.0 - smoothstep(170.0, 260.0, w)); break; }\n"
"    }\n"
"  }\n"
"}\n";

/* The distance of every second pixel, for the ambient samples: those jump about, and in the full depth nearly each is a cache miss */
static const char *HZ_FS =
GLSL_HEADER
"uniform sampler2D D; uniform vec4 P[4]; uniform vec4 V[2]; uniform ivec4 T; out vec4 o_c;\n"
SH_EYE_GLSL
"void main() {\n"
"  float d = texelFetch(D, min(ivec2(gl_FragCoord.xy) * 2, T.xy), 0).r;\n"
"  o_c = vec4(d <= 0.0 ? 1.0e9 : eye_z(d));\n"
"}\n";

static const char *AB_FS =
GLSL_HEADER
"uniform sampler2D S; uniform ivec4 D; out vec4 o_c;\n"
"void main() {\n"
"  ivec2 at = ivec2(gl_FragCoord.xy), top = D.zw - 1;\n"
"  vec4 m = texelFetch(S, at, 0);\n"
"  vec2 sum = m.xy; float n = 1.0, k = 1.0 / (0.25 + 0.012 * m.z);\n"
"  for (int i = -3; i <= 3; i++) {\n"
"    if (i == 0) continue;\n"
"    vec4 t = texelFetch(S, clamp(at + D.xy * i, ivec2(0), top), 0);\n"
"    float g = max(1.0 - abs(t.z - m.z) * k, 0.0) * (1.0 - 0.18 * abs(float(i)));\n"
"    sum += t.xy * g; n += g;\n"
"  }\n"
"  o_c = vec4(sum / n, m.z, 1.0);\n"
"}\n";

static const char *SHC_VS =
GLSL_HEADER
"uniform vec4 SM[4]; uniform vec4 LM[3]; in vec4 a_p; in vec2 a_uv; out vec2 v_uv; out vec2 v_w;\n"
"void main() {\n"
"  vec4 e = vec4(a_p.xyz, 1.0);\n"
"  gl_Position = vec4(dot(SM[0], e), dot(SM[1], e), dot(SM[2], e), dot(SM[3], e));\n"
"  v_uv = a_uv;\n"
/* where on the map (its own axes, so the patches stay put when the camera moves); height leans in, so upright sheets break up too */
"  float h = dot(LM[1], e);\n"
"  v_w = vec2(dot(LM[0], e) + 0.37 * h, dot(LM[2], e) + 0.61 * h);\n"
"}\n";

static const char *SHC_FS =
GLSL_HEADER
"uniform sampler2D T; uniform vec4 K;\n"
"in vec2 v_uv; in vec2 v_w; out vec4 o_c;\n"
/* K.z > 0: a leaf card (a flat sheet with leaves painted on it). Its whole outline would fall on the ground as a slab with
   straight sides; real foliage lets light through in patches. Two sizes of smooth noise, fixed to the card, open about half of it. */
"float lh(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }\n"
"float ln(vec2 p) { vec2 i = floor(p), f = fract(p); f = f * f * (3.0 - 2.0 * f);\n"
"  return mix(mix(lh(i), lh(i + vec2(1.0, 0.0)), f.x), mix(lh(i + vec2(0.0, 1.0)), lh(i + vec2(1.0, 1.0)), f.x), f.y); }\n"
"void main() {\n"
"  if (K.x > 0.0 && texture(T, v_uv).a < K.x) discard;\n"
"  if (K.z > 0.0 && (ln(v_w * K.z) * 0.62 + ln(v_w * K.z * 2.7 + 5.3) * 0.38 < K.w\n"
/* and a third of what is left, in specks finer than the map's filter: thinner shade, as light leaks between leaves */
"      || lh(floor(v_w * 0.8)) < 0.34)) discard;\n"
"  o_c = vec4(K.y);\n"
"}\n";

/* Comes in parts: a GPU pays for what a shader could do, not only for what a pixel needs. LEVEL: 1 to 3, the shadow setting, 0 no
   shadows to draw. BODY: what an arm throws on the body. SHADE: ambient occlusion and contact shadows. */
static const char *SHR_FS =
"#ifdef GL_ES\nprecision highp sampler2DShadow;\n#endif\n"
"uniform sampler2D D; uniform sampler2D M; uniform sampler2D O; uniform sampler2DShadow Z; uniform sampler2D Y; uniform sampler2D N; uniform vec4 NS;\n"
"uniform vec4 SM[4]; uniform vec4 P[4]; uniform vec4 V[2]; uniform vec4 K; uniform vec4 F; uniform vec4 G; uniform vec4 W[4]; uniform vec4 Q; uniform vec4 R[3]; uniform vec4 SL; uniform vec4 SU; uniform vec4 TW; uniform vec4 TC; uniform vec4 WL; uniform vec4 BK; uniform vec4 DC[12]; uniform vec4 LV; uniform vec4 UPV; uniform sampler2D CT; uniform vec4 CA; uniform vec4 CB; uniform vec4 CC;\n"
"out vec4 o_c;\n"
SH_EYE_GLSL
/* How much of the light is blocked in one part of the map (left: which of the three): the average of 3 x 3 or 5 x 5 filtered reads
   next to each other. Those overlap, so the same sum takes 2 x 2 or 3 x 3 reads between the texels.
   b: the piece of this part that has anything in it */
"\n#if LEVEL > 0\n"
"float half_map(vec3 s, float left, vec4 b) {\n"
"  if (any(lessThan(s.xy, b.xy)) || any(greaterThan(s.xy, b.zw))) return 0.0;\n"
"  s = s * 0.5 + 0.5;\n"
"  const int r = LEVEL > 1 ? 2 : 1; float sum = 0.0;\n"
"  vec2 u = s.xy / K.y - 0.5, f = fract(u), a = (floor(u) + 0.5) * K.y;\n"
"  vec2 at[3], w[3];\n"
"  w[0] = 2.0 - f; w[2] = 1.0 + f; w[1] = vec2(2.0);\n"
"  at[0] = 1.0 / w[0] - float(r); at[2] = f / w[2] + float(r); at[1] = vec2(0.5);\n"
"  const int n = r > 1 ? 1 : 2;\n"
"  for (int y = 0; y < 3; y += n) for (int x = 0; x < 3; x += n) {\n"
"    vec2 q = clamp(a + vec2(at[x].x, at[y].y) * K.y, vec2(0.5 * K.y), vec2(1.0 - 0.5 * K.y));\n"
"    sum += w[x].x * w[y].y * textureLod(Z, vec3((q.x + left) / 3.0, q.y, s.z), 0.0);\n"
"  }\n"
"  float t = float(2 * r + 1);\n"
"  return 1.0 - sum / (t * t);\n"
"}\n"
/* is there surely nothing nearer to the light than z around here (SH_NEAR_PAD)? s: 0 to 1 */
"bool clear_of(vec2 s, float left, float z) {\n"
"  if (NS.x <= 0.0) return false;\n"
"  ivec2 c = ivec2(clamp(s, 0.0, 0.99999) * NS.x);\n"
"  return texelFetch(N, ivec2(c.x + int(left * NS.x), c.y), 0).r > z;\n"
"}\n"
/* High: the edge is as wide as a real light of some size would make it, sharp where the caster touches the
   ground and wider with every unit of distance. The reads near the middle count more, so the edge has no steps. */
"\n#if LEVEL == 3\n"
"float soft_map(vec3 s, float left, vec4 b) {\n"
"  if (any(lessThan(s.xy, b.xy - 0.02)) || any(greaterThan(s.xy, b.zw + 0.02))) return 0.0;\n"
"  s = s * 0.5 + 0.5;\n"
"  if (clear_of(s.xy, left, s.z - 0.00149)) return 0.0;\n"
/* reads on a fixed grid, each fading out before it leaves the circle: the distance then changes smoothly from pixel to pixel */
"  vec2 u = s.xy / (3.0 * K.y), g = floor(u);\n"
"  float far = 0.0, n = 0.0, all = 0.0;\n"
"  for (int y = -2; y <= 3; y++) for (int x = -2; x <= 3; x++) {\n"
"    vec2 c = g + vec2(x, y), o = (c - u) / 3.0; float k = 1.0 - dot(o, o); if (k <= 0.0) continue;\n"
"    k *= k; all += k;\n"
"    vec2 q = clamp((c * 3.0 + 0.5) * K.y, vec2(0.5 * K.y), vec2(1.0 - 0.5 * K.y));\n"
"    float z = textureLod(Y, vec2((q.x + left) / 3.0, q.y), 0.0).r;\n"
"    if (z < s.z - 0.0015) { far += k * (s.z - z); n += k; }\n"
"  }\n"
"  if (n <= 0.0) return 0.0;\n"
"  far *= F.w / n;\n"
"  float light = 1.0 - 0.12 * smoothstep(14.0, 50.0, far);\n"
"  if (n >= all * 0.9999) return light;\n"                       /* nothing but shadow around here */
"  float gap = clamp(far * 0.13, 0.6, 1.9) * K.y, sum = 0.0, t = 0.0;\n"
"  for (int y = -4; y <= 4; y++) for (int x = -4; x <= 4; x++) {\n"
"    float k = 1.0 - float(x * x + y * y) / 20.0; if (k <= 0.0) continue;\n"
"    vec2 q = clamp(s.xy + vec2(x, y) * gap, vec2(0.5 * K.y), vec2(1.0 - 0.5 * K.y));\n"
"    sum += k * textureLod(Z, vec3((q.x + left) / 3.0, q.y, s.z), 0.0); t += k;\n"
"  }\n"
"  return (1.0 - sum / t) * light;\n"
"}\n"
/* The same for the sharp parts, but soft and lighter the farther away the thing that casts it is: first how
   far that is on average, then reads up to two texels apart. */
"\n#else\n"
"float soft_map(vec3 s, float left, vec4 b) {\n"
"  if (any(lessThan(s.xy, b.xy - 0.02)) || any(greaterThan(s.xy, b.zw + 0.02))) return 0.0;\n"
"  s = s * 0.5 + 0.5;\n"
"  if (clear_of(s.xy, left, s.z - 0.00149)) return 0.0;\n"
"  float far = 0.0, n = 0.0;\n"
"  for (int y = -2; y <= 2; y++) for (int x = -2; x <= 2; x++) {\n"
"    vec2 q = clamp(s.xy + vec2(x, y) * 3.5 * K.y, vec2(0.5 * K.y), vec2(1.0 - 0.5 * K.y));\n"
"    float z = textureLod(Y, vec2((q.x + left) / 3.0, q.y), 0.0).r;\n"
"    if (z < s.z - 0.0015) { far += s.z - z; n += 1.0; }\n"
"  }\n"
"  if (n < 0.5) return 0.0;\n"
"  far *= F.w / n;\n"
"  const int r = LEVEL; float gap = mix(1.0, r > 1 ? 2.1 : 2.6, smoothstep(1.0, 14.0, far)) * K.y, sum = 0.0;\n"
"  for (int y = -r; y <= r; y++) for (int x = -r; x <= r; x++) {\n"
"    vec2 q = clamp(s.xy + vec2(x, y) * gap, vec2(0.5 * K.y), vec2(1.0 - 0.5 * K.y));\n"
"    sum += textureLod(Z, vec3((q.x + left) / 3.0, q.y, s.z), 0.0);\n"
"  }\n"
"  float t = float(2 * r + 1);\n"
"  return (1.0 - sum / (t * t)) * (1.0 - 0.12 * smoothstep(12.0, 45.0, far));\n"
"}\n"
/* What an arm or a coat throws onto the body: bodies are a few large flat faces, on which a sharp edge looks like
   a stain. So always wide and smooth, and only from things a little way off (K.w), not from the clothes themselves. */
"\n#endif\n#if BODY\n"
"float body_map(vec3 s, vec4 b) {\n"
"  s.z -= K.w;\n"
"  if (any(lessThan(s.xy, b.xy - 0.02)) || any(greaterThan(s.xy, b.zw + 0.02))) return 0.0;\n"
"  s = s * 0.5 + 0.5;\n"
"  if (clear_of(s.xy, 0.0, s.z + 0.00005)) return 0.0;\n"
"  float gap = 0.0008, sum = 0.0, t = 0.0;\n"
"  for (int y = -4; y <= 4; y++) for (int x = -4; x <= 4; x++) {\n"
"    float k = 1.0 - float(x * x + y * y) / 20.0; if (k <= 0.0) continue;\n"
"    k *= k;\n"
"    vec2 q = clamp(s.xy + vec2(x, y) * gap, vec2(0.5 * K.y), vec2(1.0 - 0.5 * K.y));\n"
"    sum += k * textureLod(Z, vec3(q.x / 3.0, q.y, s.z), 0.0); t += k;\n"
"  }\n"
"  return smoothstep(0.0, 1.0, 1.0 - sum / t);\n"
"}\n"
"\n#endif\n#endif\n"
"void main() {\n"
"  ivec2 at = ivec2(gl_FragCoord.xy);\n"
"  float d = texelFetch(D, at, 0).r;\n"
"  float kind = texelFetch(M, at, 0).r;\n"
"  bool body = kind > 0.75, thing = !body && kind > 0.25;\n"
"  if (d <= 0.0 || (body && Q.x <= 0.0 && Q.w <= 0.0 && CC.x <= 0.0)) discard;\n"
"  float zc = (d * 65535.0 - V[1].z) / V[0].z;\n"
"  float ez = (P[2].w - zc * P[3].w) / (zc * P[3].z - P[2].z);\n"
"  float w = P[3].z * ez + P[3].w;\n"
"  if (w <= 0.0 || w >= (CC.x > 0.0 ? CC.w : F.y)) discard;\n"
"  vec2 c = (gl_FragCoord.xy / F.z - V[1].xy) / V[0].xy;\n"
"  vec4 e = vec4((c.x * w - P[0].z * ez - P[0].w) / P[0].x, (c.y * w - P[1].z * ez - P[1].w) / P[1].y, ez, 1.0);\n"
"  float dark = 0.0, open = 1.0;\n"
/* which way the surface faces, from the depths around the pixel: once, for the shadows and for the sun shading */
"  vec3 nrm = vec3(0.0, 0.0, 1.0);\n"
"\n#if LEVEL > 0\n"
"  if (!body) {\n"
"\n#else\n"
"  if (!body && (SL.w > 0.0 || SU.w > 0.0 || TW.w > 0.0)) {\n"
"\n#endif\n"
"    float dl = texelFetch(D, max(at - ivec2(1, 0), ivec2(0)), 0).r, dr = texelFetch(D, at + ivec2(1, 0), 0).r, du = texelFetch(D, max(at - ivec2(0, 1), ivec2(0)), 0).r, dd = texelFetch(D, at + ivec2(0, 1), 0).r;\n"
"    vec2 px = gl_FragCoord.xy;\n"
"    vec3 hx = abs(dr - d) < abs(d - dl) ? eye_at(px + vec2(1, 0), dr, F.z) - e.xyz : e.xyz - eye_at(px - vec2(1, 0), dl, F.z);\n"
"    vec3 hy = abs(dd - d) < abs(d - du) ? eye_at(px + vec2(0, 1), dd, F.z) - e.xyz : e.xyz - eye_at(px - vec2(0, 1), du, F.z);\n"
"    vec3 n = cross(hx, hy); if (dot(n, e.xyz) > 0.0) n = -n;\n"
"    nrm = normalize(n + vec3(1e-9));\n"
"  }\n"
"\n#if LEVEL > 0\n"
"  vec3 s = vec3(dot(SM[0], e), dot(SM[1], e), dot(SM[2], e));\n"
"  float edge = max(max(abs(s.x), abs(s.y)), abs(s.z)), wide = body || thing ? 0.0 : smoothstep(0.85, 0.98, edge);\n"
/* a side the light only brushes shows less of a shadow, one turned away from it none.
   Worked out first: where it is none (a ceiling under a light from above, half of every wall) the many reads of the
   shadow maps below are skipped, the result being nothing either way. */
"  float facing = body ? 1.0 : smoothstep(0.02, 0.6, -dot(nrm, normalize(SM[2].xyz)));\n"
/* scenery that casts takes the characters' shadows, on the sides the light reaches */
"  float part = thing ? 1.0 - smoothstep(0.80, 0.95, edge) : 1.0 - wide;\n"
"  if (!body && part > 0.0 && facing > 0.0) dark = soft_map(s, thing ? 2.0 : 0.0, thing ? R[2] : R[0]) * part;\n"
/* below the level of whoever stands nearest (DC: where they stand, LV: fade from, gone at, how many, reach): no shadow */
"  if (dark > 0.01 && !body && LV.z > 0.0) {\n"
"    vec3 tl = -normalize(SM[2].xyz); float ul = max(dot(UPV.xyz, tl), 0.2), nr = 1e9, nh = 0.0;\n"
"    for (int i = 0; i < int(LV.z); i++) {\n"
"      float dh = dot(UPV.xyz, DC[i].xyz - e.xyz), r = length(e.xyz + tl * (dh / ul) - DC[i].xyz);\n"
"      if (r < nr) { nr = r; nh = dh; }\n"
"    }\n"
"    dark *= 1.0 - smoothstep(LV.x, LV.y, nh) * (1.0 - smoothstep(0.7 * LV.w, LV.w, nr));\n"
"  }\n"
"\n#if BODY\n"
"  if (body && edge < 0.95) dark = body_map(s, R[0]) * Q.w * (1.0 - smoothstep(0.80, 0.95, edge));\n"
"\n#endif\n"
"  if (wide > 0.0 && facing > 0.0) {\n"
"    s = vec3(dot(W[0], e), dot(W[1], e), dot(W[2], e));\n"
"    edge = max(max(abs(s.x), abs(s.y)), abs(s.z));\n"
"    if (edge < 1.0) dark += half_map(s, 1.0, R[1]) * wide * (1.0 - smoothstep(0.85, 0.98, edge));\n"
"  }\n"
"  dark *= facing;\n"
/* the map between this place and what shades it: the shadow does not reach here (BK: length, thickness, steps, start) */
"  if (dark > 0.01 && !body && BK.x > 0.0) {\n"
"    vec3 dir = -normalize(SM[2].xyz);\n"
"    float st = BK.x / BK.z, hit = 0.0;\n"
"    for (float i = 0.0; i < BK.z; i += 1.0) {\n"
"      vec3 p = e.xyz + dir * (BK.w + st * (i + 0.5));\n"
"      float pw = P[3].z * p.z + P[3].w; if (pw <= 0.0) break;\n"
"      ivec2 q = ivec2((vec2(P[0].x * p.x + P[0].z * p.z + P[0].w, P[1].y * p.y + P[1].z * p.z + P[1].w) / pw * V[0].xy + V[1].xy) * F.z);\n"
"      if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, textureSize(D, 0)))) break;\n"
"      float dq = texelFetch(D, q, 0).r; if (dq <= 0.0) continue;\n"
"      float behind = pw - (P[3].z * eye_z(dq) + P[3].w);\n"
"      float lo = 0.1 * BK.y + 0.0015 * pw;\n"      /* how far inside the map the path runs: a little counts a little, so the edge is smooth */
"      if (behind > lo && behind < BK.y && texelFetch(M, q, 0).r < 0.25) { hit = max(hit, smoothstep(lo, 3.0 * lo, behind) * (1.0 - smoothstep(0.6 * BK.y, BK.y, behind))); if (hit > 0.98) break; }\n"
"    }\n"
"    dark *= 1.0 - hit;\n"
"  }\n"
"  dark *= 1.0 - smoothstep(F.x, F.y, w);\n"
"\n#endif\n#if SHADE\n"
"  {\n"
/* the four half resolution pixels around this one, those at its own distance */
"    vec2 h = gl_FragCoord.xy * 0.5 - 0.5; ivec2 b = ivec2(floor(h)), top = (ivec2(ceil((V[1].xy + abs(V[0].xy)) * F.z)) + 1) / 2 - 1; vec2 f = h - vec2(b), sum = vec2(0.0); float n = 0.0;\n"
"    for (int i = 0; i < 4; i++) {\n"
"      ivec2 o = ivec2(i & 1, i >> 1);\n"
"      vec4 t = texelFetch(O, clamp(b + o, ivec2(0), min(top, textureSize(O, 0) - 1)), 0);\n"
"      vec2 g = mix(1.0 - f, f, vec2(o));\n"
"      float k = (g.x * g.y + 0.01) / (0.02 + abs(t.z - w) / (0.3 + 0.01 * w));\n"
"      sum += t.xy * k; n += k;\n"
"    }\n"
"    sum /= n;\n"
"    float touch = Q.y > 0.0 && !body ? sum.y : 0.0, both = min(dark, touch);\n"
"    dark = max(dark, touch);\n"
"    open = 1.0 - (1.0 - sum.x) * Q.x * (body ? 0.5 : 1.0) * (1.0 - smoothstep(260.0, 420.0, w));\n"
/* in the shadow of something else a figure still darkens the ground it stands on */
"    open *= 1.0 - 0.2 * both;\n"
"  }\n"
"\n#endif\n"
"  dark *= K.x;\n"
/* sun shading (SL: to the light, how strong; SU: up): the map's sides that face away from the light are darker, flat
   ground keeps its brightness. The way a surface faces comes from the depths around the pixel. Not on figures. */
"  float sun = 1.0, lift = 0.0, face = 1.0, near_ = 1.0 - smoothstep(F.x, F.y, w);\n"
"  if ((SL.w > 0.0 || SU.w > 0.0 || TW.w > 0.0) && !body) {\n"
"    vec3 n = nrm;\n"
"    float flat_ = 1.0 - SL.w * (1.0 - smoothstep(-0.45, 0.95, dot(SU.xyz, SL.xyz)));\n"
"    float here = 1.0 - SL.w * (1.0 - smoothstep(-0.45, 0.95, dot(n, SL.xyz)));\n"
"    sun = mix(1.0, min(here / flat_, 1.0), 1.0 - smoothstep(F.x, F.y, w));\n"
"    face = smoothstep(-0.15, 0.45, dot(n, SL.xyz));\n"
/* sunlit sides (SU.w: how much): walls and slopes turned to the light are brighter; flat ground stays as it is */
"    lift = SU.w * (1.0 - smoothstep(0.55, 0.92, dot(n, SU.xyz))) * smoothstep(-0.05, 0.75, dot(n, SL.xyz)) * (1.0 - smoothstep(F.x, F.y, w));\n"
"  }\n"
/* cloud shadows (CA, CB: where the pixel lies on the map's ground, already moved along with the clouds; CC: how dark,
   patches to a unit, where they fade out): soft patches that lie on the map, on ground and figures alike */
"  float cloud = 0.0;\n"
"  if (CC.x > 0.0) cloud = texture(CT, vec2(dot(CA.xyz, e.xyz) + CA.w, dot(CB.xyz, e.xyz) + CB.w) * CC.y).r * CC.x * (1.0 - smoothstep(CC.z, CC.w, w));\n"
"  if (G.z > 0.0) { float fog = clamp((ez + G.x) * G.y, 0.0, 1.0); dark *= fog; open = mix(1.0, open, fog); sun = mix(1.0, sun, fog); cloud *= fog; lift *= fog; }\n"
/* a side turned from the light is dark already: a shadow on it adds little */
"  float left = min(1.0 - dark, sun) * open * (1.0 - cloud);\n"
"  lift *= (1.0 - dark) * (1.0 - cloud);\n"
/* sunlight and shade have colours (TW: the sunlit tone, how much; TC: the tone in shade): where the sun reaches, what is
   there leans to the sun's tone, where it does not, to the sky's. Less on figures; none far off or in fog. */
/* under water (WL: the water's level as a plane, TC.w: how far below it the last of the light is gone): the bed is seen
   through the water, and neither sunlit sides nor tones belong on it */
"  float dry = smoothstep(-TC.w, 0.0, dot(WL.xyz, e.xyz) + WL.w);\n"
"  lift *= dry;\n"
"  float tw = TW.w * near_ * dry * (body ? 0.4 : 1.0);\n"
"  if (G.z > 0.0) tw *= clamp((ez + G.x) * G.y, 0.0, 1.0);\n"
"  if (left >= 0.998 && lift <= 0.002 && tw <= 0.002) discard;\n"
"  float lit = (1.0 - dark) * (1.0 - cloud) * face;\n"
"  vec3 f = left * mix(vec3(1.0), mix(TC.rgb, TW.rgb, lit), tw) + lift;\n"
"  float over = clamp(max(f.r, max(f.g, f.b)) - 1.0, 0.0, 1.0);\n"
"  o_c = vec4(clamp(f - over, 0.0, 1.0), over);\n"
"}\n";

static int sh_programs(void);
static void ob_frame(void);
static void cap_frame(void);
static void sh_light_heading(void);
static int g_sh_wait, g_sh_eager, g_sh_top;   /* top: something flat was drawn after the last pass */
static int g_sa_newarea = 1;   /* a new area was entered and no sky has been seen in it yet */
static int g_sky_n; static uint32_t g_sky_h[8];   /* the pictures on this frame's sky shells */
static void sh_frame(void) {
    g_sky_n = 0;
    /* nothing drawn on top of this picture (no status display): there the passes cannot wait */
    if (g_sh_wait) { g_sh_wait = 0; if (g_sh_n > g_sh_n0) g_sh_eager = 60; }
    else if (g_sh_eager > 0) g_sh_eager = g_sh_top ? g_sh_eager - 1 : 60;
    g_sh_top = 0;
    sh_light_heading();
    /* menus clear the depth a second time before their windows: that is not a new picture for the scenery.
       Counting it as one made every object look missing every other frame, and their shadows went away. */
    static uint64_t ob_last = ~0ull;
    const uint64_t fno = frame_no();
    if (g_sh_mode && fno != ob_last) { ob_last = fno; ob_frame(); }
    cap_frame();
    pl_next();
    rf_next();
    g_sh_n = 0; g_sh_done = 0; g_sh_full = 0; g_sh_nv = g_sh_ni = g_sh_nia = 0; g_sh_nseg = 0; g_sh_n0 = g_sh_nseg0 = 0; g_sh_nrun = g_sh_nrun0 = 0; g_sh_t = NULL; g_shv_n = 0; g_sh_posed = 0;
    /* compile when the setting is switched on, not when the first character comes into view */
    if (SH_ON && !g_ip && g_sh_ok < 0 && g_tlp.prog) {
        g_sh_ok = sh_programs();
        if (!g_sh_ok) fprintf(stderr, "gl: shadows unavailable (shaders); keeping the round ones\n");
    }
}

static float sh_dot(const float *a, const float *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static int sh_norm(float *v) {
    const float l = sqrtf(sh_dot(v, v));
    if (!(l > 1e-9f)) return 0;
    for (int k = 0; k < 3; k++) v[k] /= l;
    return 1;
}
static void sh_cross(const float *a, const float *b, float *o) {
    o[0] = a[1] * b[2] - a[2] * b[1]; o[1] = a[2] * b[0] - a[0] * b[2]; o[2] = a[0] * b[1] - a[1] * b[0];
}
/* view * world, as three rows of four */
static void sh_model(const float *u, float *o) {
    const float *w = u + 4 * PSP_TL_U_WORLD, *v = u + 4 * PSP_TL_U_VIEW;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++)
            o[r * 4 + c] = v[r * 4] * w[c] + v[r * 4 + 1] * w[4 + c] + v[r * 4 + 2] * w[8 + c] + (c == 3 ? v[r * 4 + 3] : 0.0f);
}

static float sh_comp(const uint8_t *p, int f, int sgn) {
    if (f == 1) return sgn ? (float)(int8_t)p[0] / 128.0f : (float)p[0] / 128.0f;
    if (f == 2) { uint16_t h; memcpy(&h, p, 2); return sgn ? (float)(int16_t)h / 32768.0f : (float)h / 32768.0f; }
    if (f == 3) { float x; memcpy(&x, p, 4); return x; }
    return 0.0f;
}
/* one vertex of the pending batch, posed, in eye space. m: view * world */
static void sh_pose(const uint8_t *v, const GLint *li, const float *m, float *e) {
    static const int SZ[4] = { 0, 1, 2, 4 };
    const int vt = li[4 * PSP_TL_I_LAYOUT0 + 2], nw = li[4 * PSP_TL_I_LAYOUT0 + 3], fp = (vt >> 7) & 3, fw = (vt >> 9) & 3;
    float p[3];
    for (int k = 0; k < 3; k++) p[k] = sh_comp(v + li[4 * PSP_TL_I_LAYOUT2] + k * SZ[fp], fp, 1);
    if (li[4 * PSP_TL_I_LAYOUT2 + 1] & PSP_TL_F_SKIN) {
        float q[3] = { 0, 0, 0 };
        for (int i = 0; i < nw && i < 8; i++) {
            const float w = sh_comp(v + li[4 * PSP_TL_I_LAYOUT1] + i * SZ[fw], fw, 0), *b = B.u + 4 * (PSP_TL_U_BONES + 3 * i);
            if (w == 0.0f) continue;
            for (int k = 0; k < 3; k++) q[k] += w * (b[4 * k] * p[0] + b[4 * k + 1] * p[1] + b[4 * k + 2] * p[2] + b[4 * k + 3]);
        }
        memcpy(p, q, sizeof p);
    }
    for (int k = 0; k < 3; k++) e[k] = m[4 * k] * p[0] + m[4 * k + 1] * p[1] + m[4 * k + 2] * p[2] + m[4 * k + 3];
}

/* ---- which pieces of scenery form one object ----
 * The game cuts its maps into strips of about twenty corners, sorted by texture, so a single strip says
 * nothing about what it belongs to. Corners at the very same place join strips into parts; parts whose
 * boxes touch join into objects (a table top and its legs). An object casts a shadow when it stands on
 * the floor the characters stand on, is no larger than furniture, and is not a flat panel (doors,
 * signs, wall pictures). What cannot be told apart from the building casts nothing.
 *
 * Furniture, wall pictures and doors are models of their own, each with its own place. They are measured
 * where they stand on the map, and one model never joins another or the building: it is judged alone.
 * What rests on another model (a vase on a cabinet, the head of a lamp) stands where that one stands. */
#define OB_BITS   16
#define OB_SIZE   (1 << OB_BITS)
#define OB_DIRS   8
#define OB_WIDE   55.0f
#define OB_HIGH   50.0f
typedef struct { float lo[OB_DIRS], hi[OB_DIRS], ylo, yhi; uint32_t own; } ob_box;   /* own: the model, 0 for the map */
static uint64_t g_ob_key[OB_SIZE];
static int32_t  g_ob_up[OB_SIZE];              /* union-find: the slot this one hangs from */
static ob_box   g_ob_box[OB_SIZE];             /* of a root: its part */
static uint8_t  g_ob_cast[OB_SIZE];            /* of a root: 1 the object it is in may cast, 2 it is a wall picture */
static float    g_ob_top[OB_SIZE];             /* of a model: its highest point */
static float    g_ob_bot[OB_SIZE];             /* of a root: the lowest point of that object */
static uint32_t g_ob_born[OB_SIZE];            /* the frame a corner was first seen in */
static uint32_t g_ob_frame = 1;
static int      g_ob_n, g_ob_dirty, g_ob_new, g_ob_known;
static int      g_ob_job, g_ob_calm;           /* judging: 0 idle, 1 under way; how often it changed nothing */
static uint32_t g_ob_ver = 1;
static uint32_t g_ob_wiped;                   /* the pass it last started over in */
static uint64_t g_ob_at, n_ob_reset, n_ob_objects, n_ob_judged;
typedef struct { uint64_t key; uint32_t none; } ob_batch;   /* none: the version in which nothing in it casts */
static ob_batch g_ob_b[8192];
static float g_ob_dir[OB_DIRS][2];
/* the models standing on the map: where, how turned, how large. Known once they kept still for a while (they
   may sway a little), so that what moves or spins never fills the tables. */
#define OB_PLACES 256
#define OB_STILL  8
/* size: 0 not measured yet, 1 like furniture, 2 larger; leafy: has parts cut out by their texture. Both: a tree. */
typedef struct { float at[3], x[3], y[3], sc; uint32_t id, seen, last; int size, leafy, gone; uint32_t casts; } ob_place;
static ob_place g_ob_pl[OB_PLACES];
static uint32_t g_ob_ids;
static uint8_t  g_ob_stand[OB_SIZE];           /* of a root: seen standing on a floor once, so it always does */
/* The game does not draw what is behind the camera or beside the view, but its shadow may still fall into it:
   a copy of each standing model that casts, along the axes of the map. */
#define OB_KEEP_V 60000
#define OB_KEEP_I 180000
#define OB_KEEPS  1024
typedef struct { uint64_t key; uint32_t id, v0, nv, i0, ni; GLuint tex; float cut; int alpha, thing; sh_box b; } ob_keep;
static ob_place *g_ob_here;                    /* the model ob_model found last */
static ob_keep  g_ob_k[OB_KEEPS];
static sh_vert  g_ob_kv[OB_KEEP_V];
static uint32_t g_ob_ki[OB_KEEP_I];
static int      g_ob_kn;
static uint32_t g_ob_knv, g_ob_kni;
static uint64_t n_ob_absent, n_sh_menu;
static float g_sh_up[3] = { 0, 1, 0 }, g_sh_L[3] = { 0.30f, 0.85f, 0.43f };
/* The game's own light on the first character of the frame: the strongest directional one that is switched on.
   g_sh_gl: its heading as the game gives it (towards the light, same space as the map axes), g_sh_gd: its colour,
   g_sh_gok: 1 when there is one this frame. g_sh_gs: the heading in use, eased over frames so it never jumps. */
static float g_sh_gl[3], g_sh_gd[3], g_sh_gs[3];
static int g_sh_gok, g_sh_gs_ok;
/* The area's own light, read from the map: its ground and walls carry painted light (vertex colours), brighter
   where they face the sun or the lamps. Brightness is fitted against the way each face points, in the map's own
   axes, so the answer stays with the map however the camera turns. g_ar: sums of the fit, g_ar_L: the heading
   found (map axes), g_ar_r2: how well it fits (0 to 1). The game's light on characters rides with the camera,
   so it cannot be used for shadows. */
static double g_ar[5][5];
static float g_ar_L[3], g_ar_r2, g_ar_ax[3][3];
static int g_ar_ok, g_ar_axok, g_ar_ls_ok;
static float g_ar_Ls[3];   /* the heading in use, map axes: eased here, on the map, so turning the camera cannot drag it */
static uint64_t g_ar_n, g_ar_solved;
static void sh_area_reset(void) { g_sa_newarea = 1; memset(g_ar, 0, sizeof g_ar); g_ar_ok = 0; g_ar_n = 0; g_ar_solved = 0; g_sh_gs_ok = 0; g_ar_ls_ok = 0; }
static void sh_game_light(const float *u, int bits) {
    float best = 0.0f; g_sh_gok = 0;
    for (int l = 0; l < 4; l++) {
        const int b = (bits >> (8 * l)) & 0xFF;
        if (!(b & 1) || ((b >> 1) & 3) != 0) continue;            /* off, or a point or spot light */
        const float *p = u + 4 * (PSP_TL_U_LIGHTS + 8 * l), *d = p + 16;
        const float w = 0.3f * d[0] + 0.59f * d[1] + 0.11f * d[2];
        float v[3] = { p[0], p[1], p[2] };
        if (w <= best || !sh_norm(v)) continue;
        best = w; memcpy(g_sh_gl, v, 12); memcpy(g_sh_gd, d, 12); g_sh_gok = 1;
    }
}
/* The light to cast shadows with. Fixed: high, leaning to one heading of the map. Game: the game's light, kept
   at least about 35 degrees above the ground (a low or under-floor light would give endless or no shadows). */
static void sh_pick_light(const float *up, const float *ax, const float *az, float *L) {
    if (g_sh_sunset) for (int k = 0; k < 3; k++) L[k] = g_sh_sundir[0] * ax[k] + g_sh_sundir[1] * up[k] + g_sh_sundir[2] * az[k];
    else for (int k = 0; k < 3; k++) L[k] = up[k] + 0.45f * ax[k] + 0.35f * az[k];
    sh_norm(L);
    if (!g_sh_src || g_sh_sunset) { g_sh_gs_ok = 0; return; }   /* a light set for the area in the file decides */
    memcpy(g_ar_ax[0], ax, 12); memcpy(g_ar_ax[1], up, 12); memcpy(g_ar_ax[2], az, 12); g_ar_axok = 1;
    if (g_ar_ok) {
        float A[3], h[3], G[3];
        if (!g_ar_ls_ok) { memcpy(g_ar_Ls, g_ar_L, 12); g_ar_ls_ok = 1; }
        else { for (int k = 0; k < 3; k++) g_ar_Ls[k] += 0.05f * (g_ar_L[k] - g_ar_Ls[k]); if (!sh_norm(g_ar_Ls)) memcpy(g_ar_Ls, g_ar_L, 12); }
        for (int k = 0; k < 3; k++) A[k] = g_ar_Ls[0] * ax[k] + g_ar_Ls[1] * up[k] + g_ar_Ls[2] * az[k];
        const float d = sh_dot(A, up);
        for (int k = 0; k < 3; k++) h[k] = A[k] - d * up[k];
        const float hl = sqrtf(sh_dot(h, h));
        if (hl > 0.05f) {
            const float t = d > 0.05f ? fminf(hl / d, 1.4f) : 1.4f;   /* how far it leans */
            for (int k = 0; k < 3; k++) G[k] = up[k] + h[k] / hl * t;
        } else memcpy(G, up, 12);
        if (sh_norm(G)) {
            memcpy(g_sh_gs, G, 12); g_sh_gs_ok = 1;   /* straight from the map: no easing on screen */
        }
    }
    if (g_sh_gs_ok) memcpy(L, g_sh_gs, 12);
}
/* floor heights under the round decals, measured along the map's up from the camera: this frame, the one before */
/* Where each character stands or sits: the middle of the round shadow the game itself would draw there. A character's
   shadow is kept on that level and above; on a floor further down (below a bench, a platform, a ledge) it is dropped,
   as the game's own round shadow never shows there either. raw: this frame's, in eye space; map: last frame's, on the map */
static float g_dc_raw[16][3], g_dc_map[16][3], g_dc_ax[4][3];
static int g_dc_nraw, g_dc_n, g_dc_axok;
static volatile float g_sh_lv_lo = 2.5f, g_sh_lv_hi = 4.0f;   /* how far below: starts to fade, is gone (a seat is about 5 above its floor) */
void gl_ge_debug_level(const char *v) {
    float a = 2.5f, b = 4.0f; sscanf(v, "%f,%f", &a, &b);
    g_sh_lv_lo = a < 0.0f ? 0.0f : a; g_sh_lv_hi = b < a + 0.1f ? a + 0.1f : b;
    fprintf(stderr, "gl: shadows keep to their level: fade from %.1f below, gone at %.1f%s\n", g_sh_lv_lo, g_sh_lv_hi, a <= 0.0f ? " (off)" : "");
}
static float g_gr[2][16];
static int   g_gr_n[2];

/* Which of the things drawn is the map itself? Out of doors the sky comes first, and it travels with the camera:
   whatever is measured from it seems to move at every step. The map is the place most of the scenery is drawn
   from; its pieces are known again in the next frame by their sizes. */
#define OB_ORGS   64
#define OB_SCALES 48
typedef struct { float o[3], sc[12]; int ns; uint32_t n; } ob_org;
static ob_org  g_ob_o[OB_ORGS];
static int     g_ob_on, g_ob_mapn, g_ob_map_ok;
static float   g_ob_mapsc[OB_SCALES];
static sh_vote g_ob_map;                       /* its axes and origin in this frame */
static int ob_near(const float *a, const float *b) { return fabsf(a[0] - b[0]) + fabsf(a[1] - b[1]) + fabsf(a[2] - b[2]) <= 0.05f; }
static void ob_origin(const float ax[3][3], const float *t, float sc, uint32_t ni) {
    if (!g_ob_map_ok)
        for (int i = 0; i < g_ob_mapn; i++) if (fabsf(g_ob_mapsc[i] - sc) < 1e-4f * sc) {
            memcpy(g_ob_map.x, ax[0], 12); memcpy(g_ob_map.y, ax[1], 12); memcpy(g_ob_map.z, ax[2], 12); memcpy(g_ob_map.o, t, 12);
            g_ob_map_ok = 1;
            break;
        }
    int i = 0;
    while (i < g_ob_on && !ob_near(g_ob_o[i].o, t)) i++;
    if (i == OB_ORGS) return;
    ob_org *o = &g_ob_o[i];
    if (i == g_ob_on) { g_ob_on++; memcpy(o->o, t, 12); o->ns = 0; o->n = 0; }
    o->n += ni;
    for (int k = 0; k < o->ns; k++) if (fabsf(o->sc[k] - sc) < 1e-4f * sc) return;
    if (o->ns < 12) o->sc[o->ns++] = sc;
}
static void ob_origins_done(void) {
    const ob_org *b = NULL, *m = NULL;
    uint32_t all = 0;
    for (int i = 0; i < g_ob_on; i++) {
        const ob_org *o = &g_ob_o[i];
        all += o->n;
        if (!b || o->n > b->n) b = o;
        if (g_ob_map_ok && ob_near(o->o, g_ob_map.o)) m = o;
    }
    if (b && all >= 300) {   /* less is the status panel, not a scene */
        if (!m || b->n > 3 * m->n) { m = b; g_ob_mapn = 0; }
        for (int k = 0; k < m->ns; k++) {
            int j = 0;
            while (j < g_ob_mapn && fabsf(g_ob_mapsc[j] - m->sc[k]) >= 1e-4f * m->sc[k]) j++;
            if (j == g_ob_mapn && j < OB_SCALES) g_ob_mapsc[g_ob_mapn++] = m->sc[k];
        }
    }
    g_ob_on = 0; g_ob_map_ok = 0;
}

static uint64_t ob_mix(uint64_t h, uint64_t v) {
    h = (h ^ v) * 0x9E3779B97F4A7C15ull;
    return h ^ (h >> 29);
}
static int ob_find(int i) {
    while (g_ob_up[i] != i) { g_ob_up[i] = g_ob_up[g_ob_up[i]]; i = g_ob_up[i]; }
    return i;
}
static int ob_slot(uint64_t key, int add, uint32_t own) {
    if (!key) key = 1;
    uint32_t i = (uint32_t)(key >> (64 - OB_BITS));
    while (g_ob_key[i] && g_ob_key[i] != key) i = (i + 1) & (OB_SIZE - 1);
    if (!g_ob_key[i]) {
        if (!add || g_ob_n > OB_SIZE / 4 * 3) return -1;
        g_ob_key[i] = key; g_ob_up[i] = (int32_t)i; g_ob_cast[i] = 0; g_ob_stand[i] = 0; g_ob_n++;
        g_ob_born[i] = g_ob_frame; g_ob_dirty = 1;
        ob_box *b = &g_ob_box[i];
        b->ylo = 1e30f; b->yhi = -1e30f; b->own = own;
        for (int k = 0; k < OB_DIRS; k++) { b->lo[k] = 1e30f; b->hi[k] = -1e30f; }
    }
    return (int)i;
}
static void ob_join(ob_box *a, const ob_box *b) {
    if (b->ylo < a->ylo) a->ylo = b->ylo;
    if (b->yhi > a->yhi) a->yhi = b->yhi;
    for (int k = 0; k < OB_DIRS; k++) {
        if (b->lo[k] < a->lo[k]) a->lo[k] = b->lo[k];
        if (b->hi[k] > a->hi[k]) a->hi[k] = b->hi[k];
    }
}
static void ob_size(const ob_box *b, float *thin, float *wide) {
    *thin = 1e30f; *wide = 0.0f;
    for (int k = 0; k < OB_DIRS; k++) {
        const float w = b->hi[k] - b->lo[k];
        if (w < *thin) *thin = w;
        if (w > *wide) *wide = w;
    }
}
static void ob_reset(void) {
    memset(g_ob_key, 0, sizeof g_ob_key);
    memset(g_ob_b, 0, sizeof g_ob_b);
    memset(g_ob_pl, 0, sizeof g_ob_pl);
    g_ob_n = 0; g_ob_dirty = 0; g_ob_ver++;
    g_ob_job = 0; g_ob_calm = 0;
    g_ob_kn = 0; g_ob_knv = g_ob_kni = 0;
    g_ob_wiped = g_ob_frame;
    n_ob_reset++;
    sh_area_reset();   /* a new area: its light is found afresh */
}
typedef struct { float at; int part; } ob_key;
static int ob_cmp(const void *a, const void *b) {
    const ob_key *x = (const ob_key *)a, *y = (const ob_key *)b;
    return x->at < y->at ? -1 : x->at > y->at ? 1 : (x->part > y->part) - (x->part < y->part);
}
#if defined(__ARM_NEON) && defined(__aarch64__)
#include <arm_neon.h>
static inline int ob_apart(const ob_box *a, const ob_box *b, float gap) {
    if (b->ylo > a->yhi + gap || a->ylo > b->yhi + gap) return 1;
    const float32x4_t g = vdupq_n_f32(gap);
    uint32x4_t m = vorrq_u32(vcgtq_f32(vld1q_f32(b->lo), vaddq_f32(vld1q_f32(a->hi), g)), vcgtq_f32(vld1q_f32(a->lo), vaddq_f32(vld1q_f32(b->hi), g)));
    m = vorrq_u32(m, vorrq_u32(vcgtq_f32(vld1q_f32(b->lo + 4), vaddq_f32(vld1q_f32(a->hi + 4), g)), vcgtq_f32(vld1q_f32(a->lo + 4), vaddq_f32(vld1q_f32(b->hi + 4), g))));
    return vmaxvq_u32(m) != 0;
}
#else
static inline int ob_apart(const ob_box *a, const ob_box *b, float gap) {
    int apart = b->ylo > a->yhi + gap || a->ylo > b->yhi + gap;
    for (int k = 0; k < OB_DIRS && !apart; k++) apart = b->lo[k] > a->hi[k] + gap || a->lo[k] > b->hi[k] + gap;
    return apart;
}
#endif
/* Parts into objects, objects into verdicts. Works on a copy, a slice each frame, so that a large area
   never holds a frame up; the old verdicts stand until the new ones are complete. 1: done. */
#define OB_SLICE 60000
static int ob_judge(int slice) {
    static ob_key key[OB_SIZE];
    static int obj[OB_SIZE], none[OB_SIZE];
    static ob_box part[OB_SIZE], box[OB_SIZE];     /* the parts in order; the objects they grew into */
    static float rest[OB_SIZE];                    /* of a model: the floor under it, or under what it rests on */
    static int n, nn, at;
    static uint32_t last;
    float thin, wide;
    if (!g_ob_job) {
        n = nn = at = 0;
        /* how large each model is as a whole */
        static ob_box all[OB_PLACES];
        static uint8_t some[OB_PLACES];
        memset(some, 0, sizeof some);
        for (int i = 0; i < OB_SIZE; i++) {
            if (!g_ob_key[i] || g_ob_up[i] != i) continue;
            const ob_box *b = &g_ob_box[i];
            if (b->own)
                for (int k = 0; k < OB_PLACES; k++) {
                    if (g_ob_pl[k].id != b->own) continue;
                    if (some[k]) ob_join(&all[k], b); else { all[k] = *b; some[k] = 1; }
                    break;
                }
            ob_size(b, &thin, &wide);
            /* the building itself, and rugs or painted shadows, join nothing */
            if (b->yhi - b->ylo < 0.4f || b->yhi - b->ylo > OB_HIGH || wide > OB_WIDE) { none[nn++] = i; continue; }
            key[n].at = b->lo[0]; key[n++].part = i;
        }
        for (int k = 0; k < OB_PLACES; k++) {
            if (!some[k]) continue;
            ob_size(&all[k], &thin, &wide);
            g_ob_pl[k].size = all[k].yhi - all[k].ylo > 30.0f || wide > OB_WIDE ? 2 : 1;
        }
        if (n > 6000) { for (int i = 0; i < n; i++) none[nn++] = key[i].part; n = 0; }
        qsort(key, (size_t)n, sizeof key[0], ob_cmp);
        for (int i = 0; i < n; i++) { obj[i] = i; box[i] = part[i] = g_ob_box[key[i].part]; }
        g_ob_job = 1; g_ob_dirty = 0;
        if (slice) return 0;
    }
    const float gap = 0.4f;
    for (int left = slice ? slice : 0x7FFFFFFF; at < n; at++) {
        const ob_box *a = &part[at];
        if (left <= 0) return 0;
        int j = at + 1;
        for (; j < n; j++) {
            const ob_box *b = &part[j];
            if (b->lo[0] > a->hi[0] + gap) break;
            if (a->own != b->own || ob_apart(a, b, gap)) continue;
            int x = at, y = j;
            while (obj[x] != x) x = obj[x];
            while (obj[y] != y) y = obj[y];
            if (x == y) continue;
            ob_box u = box[x];
            ob_join(&u, &box[y]);
            ob_size(&u, &thin, &wide);
            if (wide > OB_WIDE || u.yhi - u.ylo > OB_HIGH) continue;
            obj[y] = x; box[x] = u;
        }
        left -= j - at;
    }
    static int mine[1024];
    int nm = 0;
    for (int i = 0; i < n && nm < 1024; i++) {
        if (obj[i] != i || !box[i].own) continue;
        ob_size(&box[i], &thin, &wide);
        const float tall = box[i].yhi - box[i].ylo;
        rest[i] = box[i].ylo;
        if (!(thin < 0.28f * wide && tall > 1.3f * thin)) mine[nm++] = i;
    }
    for (int again = 1, pass = 0; again && pass < 4; pass++) {
        again = 0;
        for (int i = 0; i < nm; i++)
            for (int j = 0; j < nm; j++)
                if (rest[mine[j]] < rest[mine[i]] - 0.01f && box[mine[j]].ylo < box[mine[i]].ylo &&
                    (box[mine[i]].own == box[mine[j]].own || !ob_apart(&box[mine[i]], &box[mine[j]], 0.8f))) { rest[mine[i]] = rest[mine[j]]; again = 1; }
    }
    static uint8_t stood[OB_SIZE];
    memset(stood, 0, (size_t)n);
    for (int i = 0; i < n; i++) {
        int x = i;
        while (obj[x] != x) x = obj[x];
        stood[x] |= g_ob_stand[ob_find(key[i].part)];
    }
    uint32_t sum = 0;
    n_ob_objects = 0;
    for (int i = 0; i < nn; i++) g_ob_cast[none[i]] = 0;
    for (int i = 0; i < n; i++) {
        int x = i;
        while (obj[x] != x) x = obj[x];
        const float tall = box[x].yhi - box[x].ylo;
        ob_size(&box[x], &thin, &wide);
        const int panel = thin < 0.28f * wide && tall > 1.3f * thin;
        /* a flat model is a picture on a wall: not even a contact shadow. The posters on the disc are
           0.4 to 1.0 thick, the framed picture 1.7. */
        g_ob_cast[key[i].part] = panel && box[x].own && thin < 1.2f ? 2 : tall >= 2.5f && !panel;
        if (stood[x]) g_ob_stand[key[i].part] = 1;
        g_ob_bot[key[i].part] = box[x].own ? rest[x] : box[x].ylo;
        g_ob_top[key[i].part] = box[x].own ? box[x].yhi : box[x].ylo;
        if (tall >= 2.5f && !panel) { sum += (uint32_t)key[i].part * 2654435761u; if (x == i) n_ob_objects++; }
    }
    /* nothing came of it: something in view moves all the time. Look less and less often. */
    if (sum == last) { if (g_ob_calm < 5) g_ob_calm++; } else g_ob_calm = 0;
    last = sum;
    g_ob_job = 0; g_ob_ver++;
    n_ob_judged++;
    return 1;
}

/* a corner's place as the game stores it, and in units of the scene */
static uint64_t ob_corner(const uint8_t *v, int fp, uint64_t seed) {
    uint32_t w[3] = { 0, 0, 0 };
    memcpy(w, v, fp == 3 ? 12 : fp == 2 ? 6 : 3);
    return ob_mix(ob_mix(seed, w[0] | (uint64_t)w[1] << 32), w[2]);
}

/* Which model stands here? ax, t, sc: its axes, place and size in eye space; o: the map's. 0: none that keeps still */
static uint32_t ob_model(const float ax[3][3], const float *t, float sc, const sh_vote *o) {
    const float *M[3] = { o->x, o->y, o->z }, d[3] = { t[0] - o->o[0], t[1] - o->o[1], t[2] - o->o[2] };
    ob_place n;
    memset(&n, 0, sizeof n);
    for (int k = 0; k < 3; k++) { n.at[k] = sh_dot(M[k], d); n.x[k] = sh_dot(M[k], ax[0]); n.y[k] = sh_dot(M[k], ax[1]); }
    ob_place *room = NULL;
    for (int i = 0; i < OB_PLACES; i++) {
        ob_place *p = &g_ob_pl[i];
        if (p->id && fabsf(p->at[0] - n.at[0]) < 1.5f && fabsf(p->at[1] - n.at[1]) < 1.5f && fabsf(p->at[2] - n.at[2]) < 1.5f &&
            fabsf(p->sc - sc) < 0.01f * sc && sh_dot(p->x, n.x) > 0.97f && sh_dot(p->y, n.y) > 0.97f) {
            if (p->last != g_ob_frame) { p->last = g_ob_frame; if (p->seen < OB_STILL) p->seen++; }
            g_ob_here = p; p->gone = 0;
            return p->seen >= OB_STILL ? p->id : 0;
        }
        /* a free one, else one that did not last, else the one out of sight the longest */
        if (p->id && (p->seen < OB_STILL ? g_ob_frame - p->last < 3 : g_ob_frame - p->last < 1800)) continue;
        if (!room || (room->id && (!p->id || p->last < room->last))) room = p;
    }
    if (!room) return 0;
    n.sc = sc; n.id = ++g_ob_ids; n.seen = 1; n.last = g_ob_frame;
    *room = n;
    return 0;
}

/* a frame ended: 1 if the objects changed */
static void ob_frame(void) {
    if (g_gr_n[0]) { memcpy(g_gr[1], g_gr[0], sizeof g_gr[0]); g_gr_n[1] = g_gr_n[0]; g_gr_n[0] = 0; }
    g_dc_n = 0;
    if (g_dc_axok) for (int i = 0; i < g_dc_nraw; i++) {
        const float d[3] = { g_dc_raw[i][0] - g_dc_ax[3][0], g_dc_raw[i][1] - g_dc_ax[3][1], g_dc_raw[i][2] - g_dc_ax[3][2] };
        for (int k = 0; k < 3; k++) g_dc_map[g_dc_n][k] = sh_dot(g_dc_ax[k], d);
        g_dc_n++;
    }
    g_dc_nraw = 0;
    /* everything is new: another area. Its objects must not mix with the last one's. Not again at once: a
       second small scene in the same picture (the status panel is one) would start it over for ever. */
    if ((g_ob_new >= 5 && !g_ob_known && g_ob_at && g_ob_frame - g_ob_wiped > 40u) || g_ob_n > OB_SIZE / 4 * 3 - 64) ob_reset();
    else if (g_ob_job || (g_ob_dirty && frame_no() - g_ob_at >= (12u << g_ob_calm))) { if (ob_judge(OB_SLICE)) g_ob_at = frame_no() + 1; }
    g_ob_new = g_ob_known = 0;
    ob_origins_done();
    g_ob_frame++;
}

static void box_add(sh_box *b, const sh_box *a) {
    for (int c = 0; c < 3; c++) { if (a->lo[c] < b->lo[c]) b->lo[c] = a->lo[c]; if (a->hi[c] > b->hi[c]) b->hi[c] = a->hi[c]; }
}
static void box_point(sh_box *b, const float *p) {
    for (int c = 0; c < 3; c++) { if (p[c] < b->lo[c]) b->lo[c] = p[c]; if (p[c] > b->hi[c]) b->hi[c] = p[c]; }
}
static void sh_run_add(uint32_t first, uint32_t count, const sh_box *b, int thing) {
    if (g_sh_nrun == SH_RUNS) { sh_run *r = &g_sh_run[SH_RUNS - 1]; r->count += count; box_add(&r->b, b); if (thing != r->thing) r->thing = 1; return; }
    g_sh_run[g_sh_nrun++] = (sh_run){ first, count, *b, thing };
}

static int sh_seg_add(GLuint tex, float cut, int thing) {
    sh_seg *g = g_sh_nseg ? &g_sh_seg[g_sh_nseg - 1] : NULL;
    if (!g || g->tex != tex || g->cut != cut || g->thing != thing) {
        if (g_sh_nseg >= SH_SEGS / 2) return 0;
        g = &g_sh_seg[g_sh_nseg++];
        g->tex = tex; g->cut = cut; g->thing = thing; g->first = g_sh_nia; g->count = 0; g->b = SH_NOBOX;
    }
    return 1;
}

/* Keep a copy of a model's piece that was just added at the end of the lists. */
static void ob_save(const uint32_t *idx, uint32_t ni, uint32_t nv, uint64_t key, int alpha, float cut, int thing) {
    g_ob_here->casts = g_ob_frame;
    if (thing != 1) return;
    for (int i = 0; i < g_ob_kn; i++) if (g_ob_k[i].key == key) { g_ob_k[i].tex = B.tex; return; }
    if (g_ob_kn >= OB_KEEPS || !g_ob_map_ok || g_ob_knv + nv > OB_KEEP_V || g_ob_kni + ni > OB_KEEP_I) return;
    const sh_vote *o = &g_ob_map;
    ob_keep *k = &g_ob_k[g_ob_kn++];
    *k = (ob_keep){ key, g_ob_here->id, g_ob_knv, nv, g_ob_kni, ni, B.tex, cut, alpha, thing, SH_NOBOX };
    for (uint32_t i = 0; i < nv; i++) {
        const sh_vert *v = g_sh_v + g_sh_nv + i;
        sh_vert *w = g_ob_kv + g_ob_knv + i;
        const float d[3] = { v->p[0] - o->o[0], v->p[1] - o->o[1], v->p[2] - o->o[2] };
        *w = *v;
        w->p[0] = sh_dot(o->x, d); w->p[1] = sh_dot(o->y, d); w->p[2] = sh_dot(o->z, d);
        box_point(&k->b, w->p);
    }
    for (uint32_t i = 0; i < ni; i++) g_ob_ki[g_ob_kni + i] = idx[i] - g_sh_nv;
    g_ob_knv += nv; g_ob_kni += ni;
}
static void ob_textures_gone(GLsizei n, const GLuint *t) {
    for (GLsizei j = 0; j < n; j++) for (int i = 0; t[j] && i < g_ob_kn; i++) if (g_ob_k[i].tex == t[j]) g_ob_k[i].tex = 0;
}
/* How far away scenery still casts: all that the wide part of the map covers. e: a box from the camera; 0 too far, 1 far, 2 near */
#define OB_NEAR 230.0f
#define OB_FAR  620.0f
static int ob_reach(const float *lo, const float *hi) {
    float n2 = 0.0f, f2 = 0.0f;
    for (int c = 0; c < 3; c++) {
        const float a = c == 2 ? -0.75f * SH_REACH : 0.0f, b = c == 2 ? -0.75f * SH_WIDE : 0.0f;
        const float g = a < lo[c] ? lo[c] - a : a > hi[c] ? a - hi[c] : 0.0f, h = b < lo[c] ? lo[c] - b : b > hi[c] ? b - hi[c] : 0.0f;
        n2 += g * g; f2 += h * h;
    }
    return n2 <= OB_NEAR * OB_NEAR ? 2 : f2 <= OB_FAR * OB_FAR;
}
/* The standing models the game left out of this picture still throw their shadows into it. */
static void ob_absent(void) {
    if (!g_ob_map_ok) return;
    const sh_vote *o = &g_ob_map;
    for (int i = 0; i < g_ob_kn; i++) {
        const ob_keep *k = &g_ob_k[i];
        ob_place *p = NULL;
        for (int j = 0; j < OB_PLACES; j++) if (g_ob_pl[j].id == k->id) { p = &g_ob_pl[j]; break; }
        if (!p || p->last == g_ob_frame || p->casts != p->last) continue;
        /* its box from the camera */
        sh_box e = SH_NOBOX;
        for (int c = 0; c < 8; c++) {
            const float q[3] = { c & 1 ? k->b.hi[0] : k->b.lo[0], c & 2 ? k->b.hi[1] : k->b.lo[1], c & 4 ? k->b.hi[2] : k->b.lo[2] };
            float v[3];
            for (int a = 0; a < 3; a++) v[a] = o->o[a] + o->x[a] * q[0] + o->y[a] * q[1] + o->z[a] * q[2];
            box_point(&e, v);
        }
        const int reach = ob_reach(e.lo, e.hi);
        if (!reach) continue;
        /* in plain view and still not drawn: it was broken or taken away */
        const float mx = 0.5f * (e.lo[0] + e.hi[0]), my = 0.5f * (e.lo[1] + e.hi[1]), mz = 0.5f * (e.lo[2] + e.hi[2]);
        if (p->size != 2 && mz < -10.0f && fabsf(mx) < -0.6f * mz && fabsf(my) < -0.35f * mz && ++p->gone > 20) { p->casts = 0; continue; }
        /* far away only those beside the view, whose shadow may still reach into it */
        if (reach == 1 && (mz > 0.0f || fabsf(mx) > 120.0f - 1.0f * mz || g_sh_nv + k->nv > SH_VERTS / 4)) continue;
        if (g_sh_nv + k->nv > SH_VERTS || g_sh_ni + g_sh_nia + k->ni > SH_IDX) return;
        if (k->alpha) {
            if (!k->tex || !sh_seg_add(k->tex, k->cut, k->thing)) continue;
        }
        for (uint32_t j = 0; j < k->nv; j++) {
            const sh_vert *w = g_ob_kv + k->v0 + j;
            sh_vert *v = g_sh_v + g_sh_nv + j;
            *v = *w;
            for (int a = 0; a < 3; a++) v->p[a] = o->o[a] + o->x[a] * w->p[0] + o->y[a] * w->p[1] + o->z[a] * w->p[2];
        }
        uint32_t *out = k->alpha ? g_sh_ia + g_sh_nia : g_sh_i + g_sh_ni;
        for (uint32_t j = 0; j < k->ni; j++) out[j] = g_sh_nv + g_ob_ki[k->i0 + j];
        if (k->alpha) { g_sh_seg[g_sh_nseg - 1].count += k->ni; box_add(&g_sh_seg[g_sh_nseg - 1].b, &e); g_sh_nia += k->ni; }
        else { sh_run_add(g_sh_ni, k->ni, &e, k->thing); g_sh_ni += k->ni; }
        g_sh_nv += k->nv; g_sh_n++; n_ob_absent++;
    }
}

/* Scenery: cut-out plants and trees as they are, everything else by the object it belongs to. */
static uint64_t n_sh_marker;   /* pieces of overhead bubbles and icons left out */
static void sh_note_object(const GLint *li, const psp_gpu_state *st) {
    if (B.self || !B.stride || B.vend <= B.base || !B.nidx) return;
    if (st->blend && (st->bsrc != 2 || st->bdst != 3 || st->beq != 0)) return;   /* light, water, glass */
    const uint32_t nv = (B.vend - B.base) / B.stride, ni = (uint32_t)B.nidx;
    const int alpha = st->tex && st->trgba && B.tex; int leaf = alpha && st->atest && st->afunc >= 6 && st->aref >= 0x40 && !B.cull;
    static uint32_t map[65536];
    static uint8_t use[TLB_IDX / 3];
    int thing = 1;
    if (nv > 65536 || ni > TLB_IDX) return;
    float m[12], ax[3][3], sc[3];
    sh_model(B.u, m);
    for (int k = 0; k < 3; k++) {
        for (int r = 0; r < 3; r++) ax[k][r] = m[4 * r + k];
        sc[k] = sqrtf(sh_dot(ax[k], ax[k]));
        if (!sh_norm(ax[k])) return;
    }
    /* drawn straight onto the screen in units of its own: a panel of the status display, not scenery */
    if (ax[0][0] > 0.99999f && ax[1][1] > 0.99999f && fabsf(sc[0] - sc[2]) > 0.01f * sc[2]) return;
    const float t[3] = { m[3], m[7], m[11] };
    /* placed at the camera itself: the menu's panels and lists, drawn as a flat scene on top. Nothing in the
       room can be there; taken for scenery, its rows cast stripes onto the floor. */
    if (fabsf(t[2]) < 0.01f) { n_sh_menu++; return; }
    /* the speech bubble and the icon that float over a person's head: signs, not things in the room. They spin and
       grow, so as casters they are new objects every few frames, and their shade lands on the floor. Known by the
       shape of the mesh (spread and reach of its corners over its scale, the same at any spin and size); the small
       piece drawn with one (the dots) has the same placement. */
    {
        static float last[12]; static uint64_t last_at;
        int mark = last_at == frame_no() && !memcmp(last, m, sizeof last);
        if (!mark && st->blend && st->zwrite && ((nv == 81 && ni == 237) || (nv == 93 && ni == 273)) && fabsf(sc[0] - sc[1]) < 0.01f * sc[1] && fabsf(sc[2] - sc[1]) < 0.01f * sc[1]) {
            static float e[93][6];
            float c[3] = { 0, 0, 0 }, sum = 0.0f, far = 0.0f;
            for (uint32_t k = 0; k < nv; k++) { memset(e[k], 0, sizeof e[k]); sh_pose(g_tlb_v + B.base + k * B.stride, li, m, e[k]); for (int j = 0; j < 3; j++) c[j] += e[k][j] / (float)nv; }
            for (uint32_t k = 0; k < nv; k++) { const float d[3] = { e[k][0] - c[0], e[k][1] - c[1], e[k][2] - c[2] }; const float q = sh_dot(d, d); sum += q; if (q > far) far = q; }
            const float spread = sqrtf(sum / (float)nv) / sc[1], reach = sqrtf(far) / sc[1];
            const float want[2] = { nv == 81 ? 0.3229f : 0.2709f, nv == 81 ? 0.3887f : 0.3282f };
            mark = fabsf(spread - want[0]) < 0.004f && fabsf(reach - want[1]) < 0.004f;
            if (mark) { memcpy(last, m, sizeof last); last_at = frame_no(); }
        }
        if (mark) { if (!n_sh_marker++) fprintf(stderr, "gl: shadows: a speech bubble or icon over a head, left out of the casters; sides turned from the light skip the shadow maps\n"); return; }
    }
    if (fabsf(ax[1][0]) <= 0.02f) ob_origin((const float (*)[3])ax, t, sc[1], ni);
    if (!g_sh_obj) return;   /* object shadows off: only where the map lies is wanted (cloud shadows, water level, levels hang on it) */
    const uint8_t *src = g_tlb_v + B.base;
    const int fp = (li[4 * PSP_TL_I_LAYOUT0 + 2] >> 7) & 3, po = li[4 * PSP_TL_I_LAYOUT2], cs = fp == 3 ? 4 : fp;
    static const int SZ[4] = { 0, 1, 2, 4 };
    for (uint32_t k = 0; k < ni; k++) if (g_tlb_i[k] >= nv) return;
    uint32_t own = 0;
    g_ob_here = NULL;
    if (leaf && g_ob_map_ok && fp && ni <= 30000) {
        /* a cut-out part of a model that stands still (a sign on a machine) goes with the whole model;
           the leaves of a tree or a hedge cast as they are */
        const sh_vote *o = &g_ob_map;
        if ((sh_dot(o->x, ax[0]) < 0.99999f || sh_dot(o->y, ax[1]) < 0.99999f || fabsf(t[0] - o->o[0]) + fabsf(t[1] - o->o[1]) + fabsf(t[2] - o->o[2]) > 0.05f) &&
            (own = ob_model((const float (*)[3])ax, t, sc[1], o))) { g_ob_here->leafy = 1; leaf = g_ob_here->size == 2; if (leaf) g_ob_known++; }
    }
    if (!leaf) {
        if (!fp || ni > 30000 || fabsf(ax[1][0]) > 0.02f) return;
        if (!g_ob_map_ok) return;   /* the sky */
        const sh_vote *map_at = &g_ob_map;
        const float *my = map_at->y;
        own = 0;
        if (sh_dot(map_at->x, ax[0]) < 0.99999f || sh_dot(my, ax[1]) < 0.99999f || fabsf(t[0] - map_at->o[0]) + fabsf(t[1] - map_at->o[1]) + fabsf(t[2] - map_at->o[2]) > 0.05f)
            if (!(own = ob_model((const float (*)[3])ax, t, sc[1], map_at))) return;
        /* the trunk of a tree: large, so nothing below would let it cast */
        if (own && g_ob_here->leafy && g_ob_here->size == 2) { memset(use, 1, ni / 3 + 1 < sizeof use ? ni / 3 + 1 : sizeof use); g_ob_known++; goto casts; }
        const uint64_t seed = ob_mix(ob_mix(0x51ED270B7F4A7C15ull, (uint64_t)(int64_t)lroundf(sc[1] * 8.0f)), own);
        uint64_t key = ob_mix(seed, ni);
        /* each corner once, however many triangles share it */
        static uint64_t ch[65536];
        static int32_t  cs_at[65536];
        static uint32_t seen[65536], pass;
        if (!++pass) { memset(seen, 0, sizeof seen); pass = 1; }
        for (uint32_t k = 0; k < ni; k++) {
            const uint32_t i = g_tlb_i[k];
            if (seen[i] != pass) { seen[i] = pass; ch[i] = ob_corner(src + i * B.stride + po, fp, seed); cs_at[i] = -1; }
            key = ob_mix(key, ch[i]);
        }
        if (!key) key = 1;
        ob_batch *b = &g_ob_b[key >> 51];
        if (b->key != key) {
            /* The game packs the same scenery into other batches whenever the view turns. Only corners, sizes
               or joints not known yet are news. */
            uint32_t old = 0, all = 0;
            if (!g_ob_dir[0][0]) for (int k = 0; k < OB_DIRS; k++) { g_ob_dir[k][0] = cosf((float)k * 3.14159265f / OB_DIRS); g_ob_dir[k][1] = sinf((float)k * 3.14159265f / OB_DIRS); }
            for (uint32_t k = 0; k + 2 < ni; k += 3) {
                int c[3];
                const uint32_t *q = g_tlb_i + k;
                if (q[0] == q[1] || q[1] == q[2] || q[0] == q[2]) continue;
                for (int j = 0; j < 3; j++) {
                    const uint8_t *v = src + q[j] * B.stride + po;
                    if (cs_at[q[j]] >= 0) { c[j] = ob_find(cs_at[q[j]]); all++; old += g_ob_born[cs_at[q[j]]] != g_ob_frame; continue; }
                    const int before = g_ob_n;
                    c[j] = ob_slot(ch[q[j]], 1, own);
                    if (c[j] < 0) return;
                    cs_at[q[j]] = c[j];
                    /* a corner known already is inside its part's box already */
                    if (g_ob_n == before) { all++; old += g_ob_born[c[j]] != g_ob_frame; c[j] = ob_find(c[j]); continue; }
                    float p[3];
                    for (int a = 0; a < 3; a++) p[a] = sh_comp(v + a * cs, fp, 1) * sc[a];
                    if (own) {
                        float e[3];
                        for (int a = 0; a < 3; a++) e[a] = ax[0][a] * p[0] + ax[1][a] * p[1] + ax[2][a] * p[2] + t[a] - map_at->o[a];
                        p[0] = sh_dot(map_at->x, e); p[1] = sh_dot(my, e); p[2] = sh_dot(map_at->z, e);
                    }
                    all++; old += g_ob_born[c[j]] != g_ob_frame;
                    c[j] = ob_find(c[j]);
                    ob_box *x = &g_ob_box[c[j]];
                    if (p[1] < x->ylo - 0.02f || p[1] > x->yhi + 0.02f) g_ob_dirty = 1;
                    if (p[1] < x->ylo) x->ylo = p[1];
                    if (p[1] > x->yhi) x->yhi = p[1];
                    for (int a = 0; a < OB_DIRS; a++) {
                        const float d = p[0] * g_ob_dir[a][0] + p[2] * g_ob_dir[a][1];
                        if (d < x->lo[a] - 0.02f || d > x->hi[a] + 0.02f) g_ob_dirty = 1;
                        if (d < x->lo[a]) x->lo[a] = d;
                        if (d > x->hi[a]) x->hi[a] = d;
                    }
                }
                for (int j = 1; j < 3; j++) {
                    const int a = ob_find(c[0]), d = ob_find(c[j]);
                    if (a != d) { ob_join(&g_ob_box[a], &g_ob_box[d]); g_ob_up[d] = a; g_ob_stand[a] |= g_ob_stand[d]; g_ob_dirty = 1; }
                }
            }
            b->key = key; b->none = 0;
            if (old * 2 < all) { g_ob_new++; return; }
        }
        g_ob_known++;
        if (b->none == g_ob_ver) return;
        /* its corners' heights along the up of the map, from the camera */
        const float t0 = sh_dot(g_sh_up, map_at->o);
        int any = 0, may = 0;
        for (uint32_t k = 0; k + 2 < ni; k += 3) {
            use[k / 3] = 0;
            const uint32_t i = g_tlb_i[k];
            if (cs_at[i] < 0 && (cs_at[i] = ob_slot(ch[i], 0, own)) < 0) continue;
            const int c = cs_at[i];
            const int r = ob_find(c);
            if (!g_ob_cast[r]) continue;
            may = 1;
            if (g_ob_cast[r] == 2) { use[k / 3] = 1; any = 1; thing = 2; continue; }   /* the whole model is */
            const float bot = g_ob_bot[r] + t0, high = g_ob_top[r] - g_ob_bot[r] - 2.5f;
            /* a model may also reach down through the floor: a well, a launcher */
            for (int j = 0; j < g_gr_n[1] && !g_ob_stand[r]; j++) {
                const float d = g_gr[1][j] - bot;
                if (d > -4.0f && (d < 4.0f || d < high)) g_ob_stand[r] = 1;
            }
            /* seen on the floor once is enough: on a slope the characters are soon higher or lower than it */
            if (g_ob_stand[r]) { use[k / 3] = 1; any = 1; }
        }
        if (!may) b->none = g_ob_ver;
        if (!any) return;
    }
casts:
    /* never more than about half the list: the characters come after the scenery */
    if (g_sh_nv + nv > SH_VERTS / 20 * 9 || g_sh_ni + g_sh_nia + ni > SH_IDX / 20 * 9) return;
    if (g_sh_posed + nv > 60000) return;
    g_sh_posed += nv;
    const int ft = li[4 * PSP_TL_I_LAYOUT0 + 2] & 3, to = li[4 * PSP_TL_I_LAYOUT1 + 1];
    const float *uv = B.u + 4 * PSP_TL_U_UV, *ts = B.u + 4 * PSP_TL_U_TEXSIZE;
    /* only corners in use: between two strips the buffer holds leftovers */
    memset(map, 0xFF, nv * sizeof map[0]);
    float lo = 1e30f, hi = -1e30f, elo[3] = { 1e30f, 1e30f, 1e30f }, ehi[3] = { -1e30f, -1e30f, -1e30f };
    uint32_t n = 0, no = 0;
    uint32_t *out = alpha ? g_sh_ia + g_sh_nia : g_sh_i + g_sh_ni;
    for (uint32_t k = 0; k < ni; k++) {
        if (!leaf && !use[k / 3]) continue;
        const uint32_t i = g_tlb_i[k];
        if (map[i] == 0xFFFFFFFFu) {
            sh_vert *o = g_sh_v + g_sh_nv + n;
            const uint8_t *v = src + i * B.stride;
            map[i] = n++;
            sh_pose(v, li, m, o->p);
            const float a = sh_dot(ax[1], o->p);
            if (a < lo) lo = a;
            if (a > hi) hi = a;
            for (int c = 0; c < 3; c++) { if (o->p[c] < elo[c]) elo[c] = o->p[c]; if (o->p[c] > ehi[c]) ehi[c] = o->p[c]; }
            o->uv[0] = o->uv[1] = 0.0f;
            if (alpha && to >= 0)
                for (int c = 0; c < 2; c++) o->uv[c] = (sh_comp(v + to + c * SZ[ft], ft, 0) * uv[c] + uv[2 + c]) * ts[c] * B.uvs[c];
        }
        out[no++] = g_sh_nv + map[i];
    }
    if (!no || (leaf && hi - lo < 2.0f)) return;
    sh_box eb;
    memcpy(eb.lo, elo, sizeof elo); memcpy(eb.hi, ehi, sizeof ehi);
    if (own && g_ob_here) ob_save(out, no, n, ob_mix(ob_mix(ob_corner(src + g_tlb_i[0] * B.stride + po, fp, own), ni), st->tex_addr), alpha, leaf ? (float)st->aref / 255.0f + 0.002f : 0.5f, thing);
    /* the far ones never take the room of the near ones and the characters */
    const int reach = ob_reach(elo, ehi);
    if (!reach || (reach == 1 && (g_sh_nv + n > SH_VERTS / 4 || g_sh_ni + g_sh_nia + no > SH_IDX / 4))) return;
    if (alpha) {
        if (!sh_seg_add(B.tex, leaf ? (float)st->aref / 255.0f + 0.002f : 0.5f, thing)) return;
        g_sh_seg[g_sh_nseg - 1].count += no;
        box_add(&g_sh_seg[g_sh_nseg - 1].b, &eb);
        g_sh_nia += no;
    } else { sh_run_add(g_sh_ni, no, &eb, thing); g_sh_ni += no; }
    g_sh_nv += n;
    g_sh_n++;
    n_sh_obj++;
}

/* debug: the whole scene of one frame in a file, to work on the rules above away from the device */
static FILE *g_cap_f, *g_cap_t;   /* the scene, and beside it a text list: each piece's texture and material */
static int g_cap_i;
static char g_cap_path[1024];
static volatile int g_cap_on;
void gl_ge_capture_scene(const char *path) { if (g_cap_on) return; snprintf(g_cap_path, sizeof g_cap_path, "%s", path); g_cap_on = 1; }
static void cap_note(const GLint *li, const psp_gpu_state *st) {
    const uint32_t nv = (B.vend - B.base) / (B.stride ? B.stride : 1), ni = (uint32_t)B.nidx;
    if (!g_cap_f || B.self || !B.stride) return;
    float m[12];
    sh_model(B.u, m);
    const uint32_t h[16] = { 0x43415031u, nv, ni, (uint32_t)li[4 * PSP_TL_I_LAYOUT2 + 1], (uint32_t)st->tex, (uint32_t)st->trgba, (uint32_t)st->atest, (uint32_t)st->afunc,
                             (uint32_t)st->aref, (uint32_t)B.cull, (uint32_t)st->blend, (uint32_t)(st->bsrc | st->bdst << 8 | st->beq << 16), (uint32_t)st->zwrite, (uint32_t)st->ztest, st->tex_addr, B.t == g_sh_t };
    fwrite(h, 4, 16, g_cap_f);
    if (g_cap_t) {
        const float *e = B.u + 4 * PSP_TL_U_EMISSIVE, *a = B.u + 4 * PSP_TL_U_AMBIENT, *d = B.u + 4 * PSP_TL_U_DIFFUSE, *g = B.u + 4 * PSP_TL_U_GLOBAL;
        fprintf(g_cap_t, "%d nv %u tex %d key %016llx addr %08x %ux%u psm %d tfunc %d trgba %d tdbl %d env %06x blend %d %d/%d/%d fix %06x %06x zw %d atest %d/%d/%u mask %06x/%02x layout2 %d em %.2f %.2f %.2f %.2f am %.2f %.2f %.2f %.2f di %.2f %.2f %.2f %.2f gl %.2f %.2f %.2f %.2f\n",
                g_cap_i, nv, st->tex, (unsigned long long)st->tex_key, st->tex_addr, st->tex_w, st->tex_h, st->tex_psm, st->tfunc, st->trgba, st->tdbl, st->env, st->blend, st->bsrc, st->bdst, st->beq, st->fixa, st->fixb, st->zwrite,
                st->atest, st->afunc, st->aref, st->mask_rgb, st->mask_a, (int)li[4 * PSP_TL_I_LAYOUT2 + 1], e[0], e[1], e[2], e[3], a[0], a[1], a[2], a[3], d[0], d[1], d[2], d[3], g[0], g[1], g[2], g[3]);
    }
    g_cap_i++;
    fwrite(m, 4, 12, g_cap_f);
    fwrite(B.u, 4, 4 * 13, g_cap_f);
    for (uint32_t k = 0; k < nv; k++) {
        const uint8_t *v = g_tlb_v + B.base + k * B.stride;
        const int vt = li[4 * PSP_TL_I_LAYOUT0 + 2], fn = (vt >> 5) & 3, no = li[4 * PSP_TL_I_LAYOUT1 + 3], cs = fn == 3 ? 4 : fn;
        float o[6] = { 0, 0, 0, 0, 0, 0 };
        sh_pose(v, li, m, o);
        if (no >= 0) for (int c = 0; c < 3; c++) o[3 + c] = sh_comp(v + no + c * cs, fn, 1);
        fwrite(o, 4, 6, g_cap_f);
    }
    fwrite(g_tlb_i, 4, ni, g_cap_f);
}
static void cap_frame(void) {
    static uint64_t from;
    if (g_cap_on == 1) { g_cap_f = fopen(g_cap_path, "wb"); { char tp[600]; snprintf(tp, sizeof tp, "%s.txt", g_cap_path); g_cap_t = fopen(tp, "w"); g_cap_i = 0; } from = frame_no(); g_cap_on = 2; }
    else if (g_cap_on == 2 && frame_no() > from + 1) { if (g_cap_f) fclose(g_cap_f); g_cap_f = NULL; if (g_cap_t) fclose(g_cap_t); g_cap_t = NULL; g_cap_on = 0; fprintf(stderr, "gl: scene saved\n"); }
}

/* Called for each batch of 3D draws just sent to the GPU. */
/* One map piece: add some of its faces to the fit of the area's light. */
static void sh_note_shade(const GLint *li) {
    if (!g_sh_src || g_sh_sunset || !g_ar_axok || B.self || !B.stride || B.vend <= B.base || B.nidx < 3) return;   /* sunset: the area's light is set in the file, nothing to fit */
    const int vt = li[4 * PSP_TL_I_LAYOUT0 + 2], fp = (vt >> 7) & 3, fc = (vt >> 2) & 7, po = li[4 * PSP_TL_I_LAYOUT2], co = li[4 * PSP_TL_I_LAYOUT1 + 2];
    if (!fp || fc < 4 || co < 0) return;
    const uint32_t nv = (B.vend - B.base) / B.stride, nt = (uint32_t)B.nidx / 3;
    const int cs = fp == 3 ? 4 : fp;
    float m[12];
    sh_model(B.u, m);
    const uint8_t *src = g_tlb_v + B.base;
    const uint32_t step = nt > 120 ? nt / 120 : 1;
    for (uint32_t t = 0; t < nt; t += step) {
        float P[3][3], lum = 0.0f;
        int bad = 0;
        for (int c = 0; c < 3 && !bad; c++) {
            const uint32_t ix = g_tlb_i[3 * t + c];
            if (ix >= nv) { bad = 1; break; }
            const uint8_t *v = src + ix * B.stride;
            float q[3];
            for (int k = 0; k < 3; k++) q[k] = sh_comp(v + po + k * cs, fp, 1);
            for (int r = 0; r < 3; r++) P[c][r] = m[4 * r] * q[0] + m[4 * r + 1] * q[1] + m[4 * r + 2] * q[2] + m[4 * r + 3];
            float R, G, Bl;
            if (fc == 7) { R = v[co] / 255.0f; G = v[co + 1] / 255.0f; Bl = v[co + 2] / 255.0f; }
            else {
                uint16_t h; memcpy(&h, v + co, 2);
                if (fc == 4) { R = (h & 31) / 31.0f; G = ((h >> 5) & 63) / 63.0f; Bl = (h >> 11) / 31.0f; }
                else if (fc == 5) { R = (h & 31) / 31.0f; G = ((h >> 5) & 31) / 31.0f; Bl = ((h >> 10) & 31) / 31.0f; }
                else { R = (h & 15) / 15.0f; G = ((h >> 4) & 15) / 15.0f; Bl = ((h >> 8) & 15) / 15.0f; }
            }
            lum += (0.3f * R + 0.59f * G + 0.11f * Bl) / 3.0f;
        }
        if (bad) continue;
        float e1[3], e2[3], nr[3], ce[3];
        for (int k = 0; k < 3; k++) { e1[k] = P[1][k] - P[0][k]; e2[k] = P[2][k] - P[0][k]; ce[k] = P[0][k] + P[1][k] + P[2][k]; }
        sh_cross(e1, e2, nr);
        if (!sh_norm(nr)) continue;
        if (sh_dot(nr, ce) > 0.0f) for (int k = 0; k < 3; k++) nr[k] = -nr[k];   /* what is seen faces the camera */
        const double X[5] = { 1.0, sh_dot(nr, g_ar_ax[0]), sh_dot(nr, g_ar_ax[1]), sh_dot(nr, g_ar_ax[2]), lum };
        for (int a = 0; a < 5; a++) for (int b = 0; b < 5; b++) g_ar[a][b] += X[a] * X[b];
        g_ar_n++;
    }
}
/* Solve the fit now and then: brightness = base + heading . facing. */
static void sh_area_solve(void) {
    if (!g_sh_src || g_ar_n < g_ar_solved + 4000) return;
    g_ar_solved = g_ar_n;
    double A[4][5];
    for (int a = 0; a < 4; a++) { for (int b = 0; b < 4; b++) A[a][b] = g_ar[a][b]; A[a][4] = g_ar[a][4]; }
    for (int c = 0; c < 4; c++) {
        int pv = c;
        for (int r = c + 1; r < 4; r++) if (fabs(A[r][c]) > fabs(A[pv][c])) pv = r;
        if (fabs(A[pv][c]) < 1e-9) return;
        if (pv != c) for (int k = 0; k < 5; k++) { const double x = A[c][k]; A[c][k] = A[pv][k]; A[pv][k] = x; }
        for (int r = 0; r < 4; r++) if (r != c) { const double f = A[r][c] / A[c][c]; for (int k = c; k < 5; k++) A[r][k] -= f * A[c][k]; }
    }
    double be[4], fit = 0.0;
    for (int c = 0; c < 4; c++) { be[c] = A[c][4] / A[c][c]; fit += be[c] * g_ar[c][4]; }
    const double nn = g_ar[0][0], my = g_ar[0][4] / nn, tot = g_ar[4][4] - nn * my * my;
    const float r2 = tot > 1e-9 ? (float)((fit - nn * my * my) / tot) : 0.0f;
    float L[3] = { (float)be[1], (float)be[2], (float)be[3] };
    const float strength = sqrtf(sh_dot(L, L));
    const int ok = sh_norm(L) && r2 > 0.06f && strength > 0.03f && L[1] > 0.15f;
    g_ar_r2 = r2;
    if (ok) { memcpy(g_ar_L, L, 12); g_ar_ok = 1; }
    static uint64_t said;
    if (g_ar_n > said + 40000 || said > g_ar_n) {
        said = g_ar_n;
        fprintf(stderr, "gl: area light: %llu faces, heading %.2f %.2f %.2f (side, up, ahead on the map), strength %.2f, fit %.2f: %s\n",
                (unsigned long long)g_ar_n, L[0], L[1], L[2], strength, r2, ok ? "used" : g_ar_ok ? "kept the last" : "not clear, fixed light");
    }
}

/* Cloud shadows, as PSU has them and Infinity left out. PSU's meadow ground carries a second picture, sf_lxx_kumo
   (black, see-through but for the cloud patches, at most 47% dark), laid flat over the map once every 240 units and
   moved 2 repeats in 1200 frames at 30 a second: one repeat in 20 seconds, along both axes. The same here, on
   everything the pixel shows. The picture is PSU's own, read from the pack (hdui/psu/clouds.png); without it,
   patches made here. Only where the sky has clouds that move: out of doors the game draws its sky as large shells
   around the camera and turns the cloud ones slowly about the map's up axis (Raffon Meadow: 0.24 and 0.60 degrees
   a second). */
#define CL_SHELLS 6
#define CL_TILE 240.0f           /* one repeat, in the map's units */
#define CL_PERIOD 20.0           /* seconds to move one repeat */
static float g_cl_x[CL_SHELLS][3], g_cl_was[CL_SHELLS], g_cl_rate[CL_SHELLS], g_cl_show;
static int g_cl_n, g_cl_wasn, g_cl_state = -1;
static GLuint g_cl_tex;
static void cl_note(const float *m) {   /* m: a map draw's placement, eye space */
    if (g_cl_n >= CL_SHELLS) return;
    float x[3] = { m[0], m[4], m[8] };
    const float sc = sqrtf(sh_dot(x, x));
    if (sc < 1000.0f || fabsf(m[3]) + fabsf(m[7]) + fabsf(m[11]) > 0.02f * sc) return;   /* large, and around the camera */
    for (int k = 0; k < 3; k++) g_cl_x[g_cl_n][k] = x[k] / sc;
    g_cl_n++;
}
/* once a frame, with the map's level axes: how far the clouds have turned; returns how strongly to show them, 0 to 1 */
static float cl_frame(const float *ax, const float *az) {
    float best = 0.0f;
    const int same = g_cl_n == g_cl_wasn;
    for (int i = 0; i < g_cl_n; i++) {
        const float a = atan2f(sh_dot(g_cl_x[i], az), sh_dot(g_cl_x[i], ax));
        if (same) {
            float d = a - g_cl_was[i];
            if (d > 3.14159265f) d -= 6.2831853f;
            if (d < -3.14159265f) d += 6.2831853f;
            if (fabsf(d) < 0.01f) g_cl_rate[i] += (d - g_cl_rate[i]) * 0.05f;   /* more in one frame is the axes changing, not clouds */
        } else g_cl_rate[i] = 0.0f;
        g_cl_was[i] = a;
        if (fabsf(g_cl_rate[i]) > fabsf(best)) best = g_cl_rate[i];
    }
    g_cl_wasn = g_cl_n;
    const int n = g_cl_n, on = fabsf(best) > 2e-5f;
    g_cl_n = 0;
    g_cl_show += ((on ? 1.0f : 0.0f) - g_cl_show) * 0.02f;
    const int state = g_cl_show > 0.5f;
    if (state != g_cl_state) {
        static int said;
        g_cl_state = state;
        if (said++ < 24) fprintf(stderr, "gl: cloud shadows %s: %d sky shells, the quickest turns %.3f degrees a second\n", state ? "on" : "off", n, best * 57.29578f * 60.0f);
    }
    return g_cl_show;
}
static void cl_upload(const uint8_t *px, int w, int h) {
    glGenTextures(1, &g_cl_tex);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_cl_tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, 0x8229 /* GL_R8 */, w, h, 0, GL_RED, GL_UNSIGNED_BYTE, px);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    if (p_glGenerateMipmap) { glGenerateMipmap(GL_TEXTURE_2D); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR); }
    else glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glBindTexture(GL_TEXTURE_2D, 0);
}
/* PSU's picture from the pack; else patches made here: smooth noise that repeats, about a third covered, soft edges,
   as dark as PSU's at most */
static void cl_texture(void) {
    int pw = 0, ph = 0;
    uint8_t *psu = texpack_load_grey("hdui/psu/clouds.png", &pw, &ph);
    if (psu && pw > 0 && ph > 0 && !(pw & (pw - 1)) && !(ph & (ph - 1))) {
        cl_upload(psu, pw, ph);
        texpack_free(psu);
        fprintf(stderr, "gl: cloud shadows: PSU's picture, %d x %d\n", pw, ph);
        return;
    }
    if (psu) texpack_free(psu);
    fprintf(stderr, "gl: cloud shadows: no hdui/psu/clouds.png in the pack, patches made here\n");
    enum { T = 256 };
    static const int G[4] = { 4, 8, 16, 32 };
    static const float AMP[4] = { 1.0f, 0.5f, 0.25f, 0.12f };
    float *f = (float *)calloc((size_t)T * T, sizeof *f);
    uint8_t *px = (uint8_t *)malloc((size_t)T * T);
    if (!f || !px) { free(f); free(px); return; }
    uint32_t seed = 0x2F6E2B1u;
    for (int o = 0; o < 4; o++) {
        const int g = G[o];
        float v[32 * 32];
        for (int i = 0; i < g * g; i++) { seed = seed * 1664525u + 1013904223u; v[i] = (float)(seed >> 8) / 16777216.0f; }
        for (int y = 0; y < T; y++)
            for (int x = 0; x < T; x++) {
                const float fx = (float)x * (float)g / T, fy = (float)y * (float)g / T;
                const int x0 = (int)fx, y0 = (int)fy, x1 = (x0 + 1) % g, y1 = (y0 + 1) % g;
                float tx = fx - (float)x0, ty = fy - (float)y0;
                tx = tx * tx * (3.0f - 2.0f * tx); ty = ty * ty * (3.0f - 2.0f * ty);
                f[y * T + x] += AMP[o] * ((v[y0 * g + x0] * (1 - tx) + v[y0 * g + x1] * tx) * (1 - ty) + (v[y1 * g + x0] * (1 - tx) + v[y1 * g + x1] * tx) * ty);
            }
    }
    /* the level that leaves two fifths above it */
    int hist[256] = { 0 };
    float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i < T * T; i++) { if (f[i] < lo) lo = f[i]; if (f[i] > hi) hi = f[i]; }
    for (int i = 0; i < T * T; i++) hist[(int)((f[i] - lo) / (hi - lo) * 255.0f)]++;
    int cut = 255, above = 0;
    while (cut > 0 && above < T * T / 3) above += hist[cut--];
    const float mid = lo + (hi - lo) * (float)cut / 255.0f, soft = (hi - lo) * 0.09f;
    for (int i = 0; i < T * T; i++) {
        float t = (f[i] - (mid - soft)) / (2.0f * soft);
        t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
        px[i] = (uint8_t)(t * t * (3.0f - 2.0f * t) * 119.0f + 0.5f);
    }
    cl_upload(px, T, T);
    free(f); free(px);
}

/* The sun of each area. An area out of doors is known by its sky: the game draws it as large shells around the camera,
   and the picture on a shell is the same wherever one stands in that area (and on every map that shares the sky). The
   file names one shell picture by its data hash and gives what belongs to it: where the sun stands (heading and height
   in degrees, on the map's axes), how much brighter the sides turned to it are and how strong the tones (percent), and
   the water's level with the depth at which the light is gone (0 0: no water). With no sky, or one the file does not
   know, the fixed light is used and nothing is toned: indoors stays as it was.
       <hash> <heading> <height> <sunlit> <tint> <water level> <water fade> <name> */
/* A last word "clouds" after the name: cloud shadows drift over this area's ground (Parum's open fields). Without it
   an area has none, however its sky turns: a colony under a turning field of stars has no clouds. */
typedef struct { uint32_t sky; float head, up, wlevel, wfade; int lit, tint, clouds; char name[24]; } sun_area;
static int g_sa_clouds;   /* the area the player is in has cloud shadows */
/* "<sky hash> clouds <name>": cloud shadows for an area whose sun is not set in the file yet; its light stays as fitted */
static uint32_t g_sc[64]; static int g_sc_n, g_sc_on;
static sun_area g_sa[96];
static int g_sa_n, g_sa_cur = -2;
static char g_sa_path[1100];
void gl_ge_sun_load(const char *path) {
    if (path) snprintf(g_sa_path, sizeof g_sa_path, "%s", path);
    g_sa_n = 0; g_sa_cur = -2; g_sc_n = 0; g_sc_on = 0;
    FILE *f = g_sa_path[0] ? fopen(g_sa_path, "r") : NULL;
    if (!f) { fprintf(stderr, "gl: sun areas: no file (%s)\n", g_sa_path); return; }
    char line[256];
    while (g_sa_n < 96 && fgets(line, sizeof line, f)) {
        sun_area a; memset(&a, 0, sizeof a); char word[16] = ""; int got;
        { unsigned sk = 0; char w2[16] = ""; if (line[0] != '#' && sscanf(line, "%x %15s", &sk, w2) == 2 && !strcmp(w2, "clouds")) { if (sk && g_sc_n < 64) g_sc[g_sc_n++] = sk; continue; } }
        if (line[0] == '#' || (got = sscanf(line, "%x %f %f %d %d %f %f %23s %15s", &a.sky, &a.head, &a.up, &a.lit, &a.tint, &a.wlevel, &a.wfade, a.name, word)) < 7 || (!a.sky && strcmp(a.name, "indoors"))) continue;
        a.clouds = got >= 9 && !strcmp(word, "clouds");
        g_sa[g_sa_n++] = a;
    }
    fclose(f);
    fprintf(stderr, "gl: sun areas: %d read from %s, %d more with cloud shadows only\n", g_sa_n, g_sa_path, g_sc_n);
}
static void sky_note(const float *m, uint32_t h) {   /* m: a map draw's placement, eye space; h: its picture */
    float x[3] = { m[0], m[4], m[8] };
    const float sc = sqrtf(sh_dot(x, x));
    if (!h || g_sky_n >= 8 || sc < 1000.0f || fabsf(m[3]) + fabsf(m[7]) + fabsf(m[11]) > 0.02f * sc) return;   /* large, and around the camera */
    for (int k = 0; k < g_sky_n; k++) if (g_sky_h[k] == h) return;
    g_sky_h[g_sky_n++] = h;
}
/* once a frame, before the light is chosen: the area this frame's sky belongs to, and its values put in place when it changes */
static void sun_area_pick(void) {
    int a = -1;
    for (int k = 0; k < g_sky_n && a < 0; k++) for (int i = 0; i < g_sa_n; i++) if (g_sa[i].sky == g_sky_h[k]) { a = i; break; }
    {   /* the skies seen, once each: what a new area's line in the file needs */
        static uint32_t was[8]; static int wasn = -1;
        if (wasn != g_sky_n || memcmp(was, g_sky_h, sizeof was[0] * (size_t)g_sky_n)) {
            char s[128] = ""; int o = 0;
            for (int k = 0; k < g_sky_n; k++) o += snprintf(s + o, sizeof s - (size_t)o, " %08x", g_sky_h[k]);
            fprintf(stderr, "gl: sky: %d shells:%s -> %s\n", g_sky_n, s, a >= 0 ? g_sa[a].name : g_sky_n ? "not in the file" : "indoors");
            wasn = g_sky_n; memcpy(was, g_sky_h, sizeof was);
        }
    }
    /* a sky is not in every view (a lobby shows it through its windows only): with none in sight the area stays what
       it was, until a new area is entered */
    if (!g_sky_n) { if (!g_sa_newarea) return; }
    {
        int on = 0;
        for (int k = 0; k < g_sky_n && !on; k++) for (int i = 0; i < g_sc_n; i++) if (g_sc[i] == g_sky_h[k]) { on = 1; break; }
        if (on != g_sc_on) { g_sc_on = on; fprintf(stderr, "gl: sun: cloud shadows %s for this sky (cloud-only line)\n", on ? "on" : "off"); }
    }
    g_sa_newarea = 0;
    /* a place with no sky at all (a room, a corridor, a shop) is lit by its ceiling: the file's line with sky 00000000,
       if it has one, is the light for all of them */
    if (a < 0 && !g_sky_n) for (int i = 0; i < g_sa_n; i++) if (!g_sa[i].sky) { a = i; break; }
    if (a == g_sa_cur) return;
    g_sa_cur = a;
    if (a < 0) { g_sh_sunset = 0; g_sh_lit = 0; g_sh_tint = 0; g_sh_wet = 0; g_sa_clouds = 0; return; }
    const sun_area *q = &g_sa[a];
    g_sa_clouds = q->clouds;
    const float h = q->head * 0.01745329f, e = (q->up < 12.0f ? 12.0f : q->up > 89.0f ? 89.0f : q->up) * 0.01745329f;
    g_sh_sundir[0] = cosf(e) * cosf(h); g_sh_sundir[1] = sinf(e); g_sh_sundir[2] = cosf(e) * sinf(h); g_sh_sunset = 1;
    g_sh_lit = q->lit < 0 ? 0 : q->lit > 100 ? 100 : q->lit;
    g_sh_tint = q->tint < 0 ? 0 : q->tint > 100 ? 100 : q->tint;
    if (q->wfade > 0.0f) { g_sh_wlevel = q->wlevel; g_sh_wfade = q->wfade; g_sh_wet++; if (g_sh_wet <= 0) g_sh_wet = 1; } else g_sh_wet = 0;
    fprintf(stderr, "gl: sun: area %s: heading %.0f, %.0f high, sunlit sides %d%%, tones %d%%, water %s, cloud shadows %s\n", q->name, q->head, q->up, g_sh_lit, g_sh_tint, q->wfade > 0.0f ? "known" : "none", q->clouds ? "yes" : "no");
}

/* The last piece of the map drawn: where and with which projection. While a character fades in (after sitting down,
   standing up, a cut of the camera) the game draws no round shadow for some frames, and the pass that waits for one
   never ran: the whole picture went without shadows and ambient shade and got them back a moment later. */
static psp_gpu_state g_sh_mst;
static float g_sh_mu[PSP_TL_NU * 4];
static uint64_t g_sh_mframe, n_sh_gap;
/* Photon light. A weapon's photon blade is a material of its own: no texture, added to the picture (source alpha,
   one), no depth written, not skinned, a short thin piece drawn with its weapon. Its colour is the material's. Such a
   piece is noted as a line of light, and after the shadows are laid down the surfaces near it take its colour, as
   under a lamp: more the nearer and the more they face it. Weapons with no such piece give no light.
   set_now debug_photon=strength,reach in percent (100,100 built in; 0 = off). */
#define PL_MAX 8
static volatile float g_pl_k = 1.0f, g_pl_reach = 1.0f;
static volatile int g_pl_on;   /* the Photon light setting; off unless the player turns it on */
void gl_ge_set_photon_light(int on) { g_pl_on = on != 0; fprintf(stderr, "gl: photon light %s\n", g_pl_on ? "on" : "off"); }
static float g_pl_a[PL_MAX][4], g_pl_b[PL_MAX][4], g_pl_c[PL_MAX][4];
static float g_pk_a[PL_MAX][4], g_pk_b[PL_MAX][4], g_pk_c[PL_MAX][4];   /* pieces drawn after the picture's shadows: they light the next picture */
static int g_pk_n;
static int g_pl_ok = -1;
static uint64_t n_pl_seen, n_pl_late, n_pl_lit;
static GLuint g_pl_prog;
static GLint u_pl_p, u_pl_v, u_pl_f, u_pl_a, u_pl_b, u_pl_c, u_pl_n;
void gl_ge_debug_photon(const char *v) {
    float a = 100, b = 100; sscanf(v, "%f,%f", &a, &b);
    g_pl_k = (a < 0 ? 0 : a > 400 ? 400 : a) * 0.01f; g_pl_reach = (b < 10 ? 10 : b > 400 ? 400 : b) * 0.01f;
    fprintf(stderr, "gl: photon light: strength x%.2f, reach x%.2f\n", g_pl_k, g_pl_reach);
}
/* A roof overhead: a cave shares its field's sky, so the sky cannot say that no cloud is above the ground there. The
   rock can: measured on the user's frames (2026-12-28), a cave has about as much level rock above the player's head as
   the circle it is measured in (0.95 of it), an open field next to none (0.00 to 0.01, trees and cliffs included).
   So: every 20th picture, add up the level faces of the map above the place the camera looks at (the player: 56 ahead),
   within 40 to the side; over a quarter of the circle the clouds fade, at a half they are gone. One answer for the whole
   picture, not for each pixel: at a cave's mouth the clouds fade for the field outside too. */
static float g_rf_up[3] = { 0, 1, 0 }, g_rf_acc, g_rf_cover, g_rf_open = 1.0f;
static int g_rf_live, g_rf_want;
static void rf_next(void) {
    static uint64_t at; static int said = -1;
    if (at == frame_no()) return;
    at = frame_no();
    if (g_rf_live) {
        g_rf_cover = g_rf_acc / (3.14159f * 40.0f * 40.0f);
        const int under = g_rf_cover > 0.375f;
        if (under != said) { said = under; fprintf(stderr, "gl: cloud shadows: %s (level rock overhead: %.2f of the circle)\n", under ? "a roof overhead, the clouds fade out" : "open sky overhead", g_rf_cover); }
#ifndef __ANDROID__
        if (getenv("RFDBG")) fprintf(stderr, "rf: cover %.3f open %.2f\n", g_rf_cover, g_rf_open);
#endif
    }
#ifndef __ANDROID__
    if (getenv("RFDBG")) g_rf_want = 1;   /* the test renderer has no sky to switch the clouds on */
#endif
    g_rf_acc = 0.0f;
    g_rf_live = g_rf_want && frame_no() % 20u == 0u;
    if (!g_rf_want) { g_rf_cover = 0.0f; g_rf_open = 1.0f; return; }
    float t = (g_rf_cover - 0.25f) / 0.25f; t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
    g_rf_open += ((1.0f - t * t * (3.0f - 2.0f * t)) - g_rf_open) * 0.06f;   /* about a second to fade */
}
static void rf_note(const GLint *li, const psp_gpu_state *st) {
    int tex = st->tex;
#ifndef __ANDROID__
    if (getenv("RFDBG")) tex = 1;   /* the test renderer draws everything untextured */
#endif
    if (!g_rf_live || !tex || !st->zwrite || st->clear || st->through || !B.stride || B.self) return;
    if (li[4 * PSP_TL_I_LAYOUT2 + 1] & PSP_TL_F_SKIN) return;
    const uint32_t nv = (B.vend - B.base) / B.stride, ni = (uint32_t)B.nidx;
    if (nv < 3 || nv > 4096 || ni < 3) return;
    static float e[4096][6];
    float m[12], lo[3] = { 1e9f, 1e9f, 1e9f }, hi[3] = { -1e9f, -1e9f, -1e9f };
    sh_model(B.u, m);
    for (uint32_t k = 0; k < nv; k++) { sh_pose(g_tlb_v + B.base + k * B.stride, li, m, e[k]); for (int j = 0; j < 3; j++) { if (e[k][j] < lo[j]) lo[j] = e[k][j]; if (e[k][j] > hi[j]) hi[j] = e[k][j]; } }
    if (hi[0] - lo[0] > 3000.0f || hi[1] - lo[1] > 3000.0f || hi[2] - lo[2] > 3000.0f) return;   /* the sky's shells, far hills */
    const float f[3] = { 0.0f, -3.0f, -56.0f }, *up = g_rf_up;
    for (uint32_t i = 0; i + 2 < ni; i += 3) {
        const uint32_t a = g_tlb_i[i], b = g_tlb_i[i + 1], c = g_tlb_i[i + 2];
        if (a >= nv || b >= nv || c >= nv) continue;
        float cen[3], p[3], q[3], n[3];
        for (int j = 0; j < 3; j++) { cen[j] = (e[a][j] + e[b][j] + e[c][j]) / 3.0f - f[j]; p[j] = e[b][j] - e[a][j]; q[j] = e[c][j] - e[a][j]; }
        const float h = sh_dot(cen, up);
        if (h < 12.0f || h > 210.0f) continue;   /* above the head (the look-at point is at the waist of a figure 18 tall) */
        const float side2 = sh_dot(cen, cen) - h * h;
        if (side2 > 1600.0f) continue;
        n[0] = p[1] * q[2] - p[2] * q[1]; n[1] = p[2] * q[0] - p[0] * q[2]; n[2] = p[0] * q[1] - p[1] * q[0];
        const float ar2 = sqrtf(sh_dot(n, n));
        if (ar2 > 0.0f && fabsf(sh_dot(n, up)) > 0.5f * ar2) g_rf_acc += 0.5f * ar2;
    }
}
static void pl_next(void) {   /* a new picture: it starts with the pieces the last one drew too late */
    /* once a shown picture: the depth is cleared several times in one (scene, weapons, menus), and each clear comes
       here; handing over at every one emptied the list before the shadows were laid */
    static uint64_t at = ~0ull;
    if (at == frame_no()) return;
    at = frame_no();
    memcpy(g_pl_a, g_pk_a, sizeof g_pl_a); memcpy(g_pl_b, g_pk_b, sizeof g_pl_b); memcpy(g_pl_c, g_pk_c, sizeof g_pl_c); g_pl_n = g_pk_n; g_pk_n = 0;
}
static void pl_note(const GLint *li, const psp_gpu_state *st) {
#ifndef __ANDROID__
    if (getenv("PLDBG") && st->blend && st->bdst == 10) fprintf(stderr, "pl? tex %d beq %d bsrc %d zw %d clear %d thr %d stride %d nv %u skin %d\n", st->tex, st->beq, st->bsrc, st->zwrite, st->clear, st->through, (int)B.stride, B.stride ? (unsigned)((B.vend - B.base) / B.stride) : 0, li[4 * PSP_TL_I_LAYOUT2 + 1] & PSP_TL_F_SKIN);
#endif
    if (!g_pl_on || g_pl_k <= 0.0f || st->tex || !st->blend || st->beq != 0 || st->bsrc != 2 || st->bdst != 10 || st->zwrite || st->clear || st->through || !B.stride) return;
    if (li[4 * PSP_TL_I_LAYOUT2 + 1] & PSP_TL_F_SKIN) return;
    const uint32_t nv = (B.vend - B.base) / B.stride;
    if (nv < 6 || nv > 200) return;   /* every weapon photon part on the disc has 170 vertices or fewer */
    static float e[400][6];
    float m[12], c[3] = { 0, 0, 0 };
    sh_model(B.u, m);
    for (uint32_t k = 0; k < nv; k++) { sh_pose(g_tlb_v + B.base + k * B.stride, li, m, e[k]); for (int j = 0; j < 3; j++) c[j] += e[k][j] / (float)nv; }
    int ia = 0, ib = 0; float best = -1.0f;
    for (uint32_t k = 0; k < nv; k++) { float d[3] = { e[k][0] - c[0], e[k][1] - c[1], e[k][2] - c[2] }; const float q = sh_dot(d, d); if (q > best) { best = q; ia = (int)k; } }
    best = -1.0f;
    for (uint32_t k = 0; k < nv; k++) { float d[3] = { e[k][0] - e[ia][0], e[k][1] - e[ia][1], e[k][2] - e[ia][2] }; const float q = sh_dot(d, d); if (q > best) { best = q; ib = (int)k; } }
    const float len = sqrtf(best);
    if (len < 1.5f || len > 40.0f || c[2] > -2.0f || c[2] < -900.0f) return;
    float ax[3] = { (e[ib][0] - e[ia][0]) / len, (e[ib][1] - e[ia][1]) / len, (e[ib][2] - e[ia][2]) / len }, thick = 0.0f;
    for (uint32_t k = 0; k < nv; k++) {   /* a blade or an edge: long and thin */
        float d[3] = { e[k][0] - e[ia][0], e[k][1] - e[ia][1], e[k][2] - e[ia][2] };
        const float t = sh_dot(d, ax), q = sh_dot(d, d) - t * t;
        if (q > thick) thick = q;
    }
    thick = sqrtf(thick);
#ifndef __ANDROID__
    if (getenv("PLDBG")) fprintf(stderr, "pl: nv %u len %.1f thick %.1f c %.0f %.0f %.0f\n", nv, len, thick, c[0], c[1], c[2]);
#endif
    (void)thick;   /* no shape test: photon parts are thin blades, crystals, and wide blades, wings and axe heads alike; every one on the disc is 37.5 long at most */
    const float *em = B.u + 4 * PSP_TL_U_EMISSIVE, *am = B.u + 4 * PSP_TL_U_AMBIENT, *di = B.u + 4 * PSP_TL_U_DIFFUSE;
    const float *col = am[0] + am[1] + am[2] > 0.05f ? am : em[0] + em[1] + em[2] > 0.05f ? em : di;
#ifndef __ANDROID__
    static const float mint[4] = { 0.18f, 0.67f, 0.41f, 1.0f }; if (getenv("PLCOL")) col = mint;   /* the test rig has no material colours */
#endif
    static uint32_t seen_nv[12]; static int seen_n; int fresh = seen_n < 12;
    for (int k = 0; k < seen_n; k++) if (seen_nv[k] == nv) fresh = 0;
    if (fresh) seen_nv[seen_n++] = nv;
    if (fresh || n_pl_seen < 4) fprintf(stderr, "gl: photon light: a piece of %u vertices, %.1f long, %.1f thick, at %.0f %.0f %.0f; material ambient %.2f %.2f %.2f %.2f, emissive %.2f %.2f %.2f, diffuse %.2f %.2f %.2f\n",
                                nv, len, thick, c[0], c[1], c[2], am[0], am[1], am[2], am[3], em[0], em[1], em[2], di[0], di[1], di[2]);
    n_pl_seen++;
    float mx = col[0] > col[1] ? col[0] : col[1]; if (col[2] > mx) mx = col[2];
    float mn = col[0] < col[1] ? col[0] : col[1]; if (col[2] < mn) mn = col[2];
    if (mx < 0.05f) return;
    const float sat = (mx - mn) / mx;
    if (sat < 0.15f) return;   /* a white or grey piece: a core or something else, no photon colour to give */
    /* the coloured layer is drawn with the see-through things, after this picture's shadows: it is kept for the next picture */
#ifndef __ANDROID__
    const int late = g_sh_done != 0 || getenv("PLLATE");   /* the test rig: as in the game, where the coloured layer comes after the shadows */
#else
    const int late = g_sh_done != 0;
#endif
    float (*A)[4] = late ? g_pk_a : g_pl_a, (*Bq)[4] = late ? g_pk_b : g_pl_b, (*C)[4] = late ? g_pk_c : g_pl_c;
    int *N = late ? &g_pk_n : &g_pl_n;
    if (late && !n_pl_late++) fprintf(stderr, "gl: photon light: the coloured piece comes after the shadows; it lights the next picture\n");
    int i = -1;
    for (int k = 0; k < *N; k++) {   /* two layers in one place: one light, the more coloured one */
        float d[3] = { A[k][0] - e[ia][0], A[k][1] - e[ia][1], A[k][2] - e[ia][2] };
        if (sh_dot(d, d) < 1.0f) { if (sat <= Bq[k][3]) return; i = k; break; }
    }
    if (i < 0) { if (*N >= PL_MAX) return; i = (*N)++; }
    for (int j = 0; j < 3; j++) { A[i][j] = e[ia][j]; Bq[i][j] = e[ib][j]; C[i][j] = col[j] / mx; }   /* its hue at full strength */
    A[i][3] = 16.0f * g_pl_reach; Bq[i][3] = sat; C[i][3] = 1.0f;   /* reach: a little under a character's height */
}
static const char *PL_FS =
GLSL_HEADER
"uniform sampler2D D; uniform sampler2D M; uniform vec4 P[4]; uniform vec4 V[2]; uniform vec4 F; uniform vec4 LA[8]; uniform vec4 LB[8]; uniform vec4 LC[8]; uniform int N; out vec4 o_c;\n"
SH_EYE_GLSL
"void main() {\n"
"  ivec2 at = ivec2(gl_FragCoord.xy);\n"
"  float d = texelFetch(D, at, 0).r;\n"
"  if (d <= 0.0 || texelFetch(M, at, 0).r > 0.75) discard;\n"   /* not on people and creatures: the light is for the ground and the things around, their own colours stay */
"  vec3 p = eye_at(vec2(at) + 0.5, d, F.z);\n"
"  vec3 s = vec3(0.0); float ks = 0.0;\n"
"  for (int i = 0; i < N; i++) {\n"
"    vec3 a = LA[i].xyz, ab = LB[i].xyz - a;\n"
"    vec3 l = a + ab * clamp(dot(p - a, ab) / max(dot(ab, ab), 1.0e-6), 0.0, 1.0) - p;\n"
"    float dist = length(l), k = clamp(1.0 - dist / LA[i].w, 0.0, 1.0);\n"
"    k = k * k * (3.0 - 2.0 * k); s += LC[i].rgb * k; ks += k;\n"
"  }\n"
"  if (s.r + s.g + s.b <= 0.002) discard;\n""  if (ks > 1.0) s /= ks;\n"   /* two blades side by side light no more than one at its brightest: no glare where they meet */
"  o_c = vec4(s * F.w, clamp(max(s.r, max(s.g, s.b)) * F.y, 0.0, 1.0));\n"
"}\n";
/* inside sh_apply, after the darkening: the scene is the target, the depth copy is on unit 0 */
static void pl_draw(const float *P, const float *u) {
    if (!g_pl_on || !g_pl_n || g_pl_k <= 0.0f) return;
    if (g_pl_ok < 0) {
        g_pl_prog = gl_program("photon light", XVS_SRC, PL_FS);
        g_pl_ok = g_pl_prog != 0;
        if (g_pl_ok) {
            u_pl_p = glGetUniformLocation(g_pl_prog, "P"); u_pl_v = glGetUniformLocation(g_pl_prog, "V"); u_pl_f = glGetUniformLocation(g_pl_prog, "F");
            u_pl_a = glGetUniformLocation(g_pl_prog, "LA"); u_pl_b = glGetUniformLocation(g_pl_prog, "LB"); u_pl_c = glGetUniformLocation(g_pl_prog, "LC"); u_pl_n = glGetUniformLocation(g_pl_prog, "N");
            glUseProgram(g_pl_prog); glUniform1i(glGetUniformLocation(g_pl_prog, "D"), 0); glUniform1i(glGetUniformLocation(g_pl_prog, "M"), 3);
        }
        fprintf(stderr, "gl: photon light %s\n", g_pl_ok ? "ready" : "unavailable (shader)");
    }
    if (!g_pl_ok) return;
    glUseProgram(g_pl_prog);
    glUniform4fv(u_pl_p, 4, P); glUniform4fv(u_pl_v, 2, u + 4 * PSP_TL_U_VSCALE);
    glUniform4f(u_pl_f, 0.0f, 0.32f * g_pl_k, g_rs, 0.55f * g_pl_k);
    glDisable(GL_SCISSOR_TEST);   /* the light is not held to the shadows' box */
    glUniform4fv(u_pl_a, g_pl_n, &g_pl_a[0][0]); glUniform4fv(u_pl_b, g_pl_n, &g_pl_b[0][0]); glUniform4fv(u_pl_c, g_pl_n, &g_pl_c[0][0]);
    glUniform1i(u_pl_n, g_pl_n);
    glEnable(GL_BLEND); glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    glBlendFuncSeparate(GL_DST_COLOR, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);   /* a tint: the light's colour kept, the others held back, so nothing burns to white. the surface's own colour times the light, added: dark things take little */
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glUniform4f(u_pl_f, 0.0f, 0.0f, g_rs, 0.09f * g_pl_k);   /* and a little of the light itself, so dark ground shows it too */
    glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ZERO, GL_ONE);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    if (!(n_pl_lit++ % 3600u)) fprintf(stderr, "gl: photon light: %d weapon light(s) laid on the scene (colour %.2f %.2f %.2f, reach %.0f)\n", g_pl_n, g_pl_c[0][0], g_pl_c[0][1], g_pl_c[0][2], g_pl_a[0][3]);
}
static void sh_note(const GLint *li, uint32_t ifirst) {
    (void)ifirst;
    const psp_gpu_state *st = &B.st;
    if (g_cap_f) cap_note(li, st);
    pl_note(li, st);
    rf_note(li, st);
    if (g_sh_mode && !g_sh_done && !st->clear && !st->through && !(li[4 * PSP_TL_I_LAYOUT2 + 1] & (PSP_TL_F_LIT | PSP_TL_F_SKIN))) {
        float cm[12];
        sh_model(B.u, cm);
        if (st->tex) sky_note(cm, g_tex_dh);
        if (g_sh_cloud && (g_sa_clouds || g_sc_on)) cl_note(cm);
    }
    if (!g_sh_mode && !(g_sh_char && !g_sh_done)) return;
    if ((g_sh_done && g_sh_t != B.t) || st->clear || st->through) return;
    /* a figure that fades in or out (sitting down, standing up, coming into view) is drawn see-through and leaves the depth
       alone: it casts all the same, or its shadow would come a moment after the figure */
    const int skin = (li[4 * PSP_TL_I_LAYOUT2 + 1] & PSP_TL_F_SKIN) != 0;
    const int fading = skin && st->ztest && !st->zwrite && st->blend && st->beq == 0 && st->bsrc == 2 && st->bdst == 3;
    if (!st->ztest || (!st->zwrite && !fading)) {
        if (skin && g_sh_mode) {   /* which other figures are left out: a line for each kind, to know them by */
            static uint32_t seen[8]; static int ns;
            const uint32_t key = 1u | (uint32_t)st->ztest << 1 | (uint32_t)st->zwrite << 2 | (uint32_t)st->blend << 3 | (uint32_t)st->beq << 4 | (uint32_t)st->bsrc << 8 | (uint32_t)st->bdst << 12;
            int k = 0; while (k < ns && seen[k] != key) k++;
            if (k == ns && ns < 8) { seen[ns++] = key; fprintf(stderr, "gl: shadows: a figure that casts nothing: ztest %d zwrite %d blend %d eq %d src %d dst %d\n", st->ztest, st->zwrite, st->blend, st->beq, st->bsrc, st->bdst); }
        }
        return;
    }
    if (fading) { static uint64_t n; if (!n++) fprintf(stderr, "gl: shadows: a fading figure casts\n"); }
    if (!(li[4 * PSP_TL_I_LAYOUT2 + 1] & (PSP_TL_F_LIT | PSP_TL_F_SKIN))) {
        /* map: count which axes most of it is drawn with */
        if (g_sh_done) return;
        sh_note_shade(li);
        if (g_sh_mode && !g_sh_obj) sh_note_object(li, st);   /* object shadows off: still learn where the map lies; without it the sky's origin is used, and that follows the camera */
        if (g_sh_mode && g_sh_obj) {
            if (g_sh_t && g_sh_t != B.t) sh_frame();
            g_sh_t = B.t;
            sh_note_object(li, st);
        }
        float m[12];
        sh_vote v;
        sh_model(B.u, m);
        for (int k = 0; k < 3; k++) { v.x[k] = m[k * 4]; v.y[k] = m[k * 4 + 1]; v.z[k] = m[k * 4 + 2]; v.o[k] = m[k * 4 + 3]; }
        if (!sh_norm(v.x) || !sh_norm(v.y) || !sh_norm(v.z)) return;
        /* the camera never rolls, so the world's up has no sideways part */
        if (fabsf(v.y[0]) > 0.02f || v.y[1] < 0.05f || fabsf(sh_dot(v.x, v.y)) > 0.02f) return;
        v.n = (uint32_t)B.nidx;
        g_sh_mst = *st; memcpy(g_sh_mu, B.u, sizeof g_sh_mu); g_sh_mframe = frame_no();
        for (int i = 0; i < g_shv_n; i++)
            if (sh_dot(g_shv[i].x, v.x) > 0.99999f && sh_dot(g_shv[i].y, v.y) > 0.99999f) { g_shv[i].n += v.n; return; }
        if (g_shv_n < SH_VOTES) g_shv[g_shv_n++] = v;
        return;
    }
    if (!g_sh_mode) return;
    if (st->blend && st->bdst >= 10 && st->fixb != 0) return;   /* glows add light; they cast nothing */
    if (B.self || !B.stride || B.vend <= B.base) return;
    if (g_sh_t && g_sh_t != B.t) sh_frame();   /* another picture: start over */
    g_sh_t = B.t;
    const uint8_t *src = g_tlb_v + B.base;
    const uint32_t nv = (B.vend - B.base) / B.stride, ni = (uint32_t)B.nidx;
    float m[12], e[3];
    sh_model(B.u, m);
    if (g_tlb_i[0] >= nv) return;
    sh_pose(src + g_tlb_i[0] * B.stride, li, m, e);
    /* behind the camera by more than a shadow's length, beside the view, or beyond the wide half;
       with room for a big enemy. The distance may use most of the list, never all of it. */
    const float dz = e[2] + 0.75f * SH_REACH, side = 140.0f + (e[2] < 0.0f ? -0.85f * e[2] : 0.0f);
    if (e[2] > 60.0f || e[2] < -SH_FAR1 || fabsf(e[0]) > side) { n_sh_far++; return; }
    if (e[0] * e[0] + e[1] * e[1] + dz * dz > 210.0f * 210.0f &&
        (g_sh_nv + nv > SH_VERTS / 10 * 6 || g_sh_ni + g_sh_nia + ni > SH_IDX / 10 * 6)) { n_sh_far++; return; }
    const int alpha = st->blend && st->tex && st->trgba && B.tex;
    uint32_t *out = alpha ? g_sh_ia + g_sh_nia : g_sh_i + g_sh_ni;
    if (g_sh_nv + nv > SH_VERTS || g_sh_ni + g_sh_nia + ni > SH_IDX || (alpha && g_sh_nseg >= SH_SEGS)) { if (!g_sh_full++) n_sh_over++; return; }
    for (uint32_t k = 0; k < ni; k++) {
        if (g_tlb_i[k] >= nv) return;
        out[k] = g_sh_nv + g_tlb_i[k];
    }
    static const int SZ[4] = { 0, 1, 2, 4 };
    const int ft = li[4 * PSP_TL_I_LAYOUT0 + 2] & 3, to = li[4 * PSP_TL_I_LAYOUT1 + 1];
    const float *uv = B.u + 4 * PSP_TL_U_UV, *ts = B.u + 4 * PSP_TL_U_TEXSIZE;
    sh_box eb = SH_NOBOX;
    sh_vert *o = g_sh_v + g_sh_nv;
    for (uint32_t k = 0; k < nv; k++, o++, src += B.stride) {
        sh_pose(src, li, m, o->p);
        box_point(&eb, o->p);
        o->uv[0] = o->uv[1] = 0.0f;
        if (alpha && to >= 0)
            for (int c = 0; c < 2; c++) o->uv[c] = (sh_comp(src + to + c * SZ[ft], ft, 0) * uv[c] + uv[2 + c]) * ts[c] * B.uvs[c];
    }
    if (alpha) {
        sh_seg *g = g_sh_nseg ? &g_sh_seg[g_sh_nseg - 1] : NULL;
        if (!g || g->tex != B.tex || g->cut != 0.0f || g_sh_nseg == g_sh_nseg0) { g = &g_sh_seg[g_sh_nseg++]; g->tex = B.tex; g->cut = 0.0f; g->thing = 0; g->first = g_sh_nia; g->count = 0; g->b = SH_NOBOX; }
        g->count += ni;
        box_add(&g->b, &eb);
        g_sh_nia += ni;
    } else { sh_run_add(g_sh_ni, ni, &eb, 0); g_sh_ni += ni; }
    g_sh_nv += nv;
    if (!g_sh_n++) { g_sh_bits = li[4 * PSP_TL_I_LIGHT]; sh_game_light(B.u, g_sh_bits); }
}

/* The picture of the round shadow, learned from the plain ones. A boss may draw the same picture in another way
   (several at once, or by the CPU path): it is the same shadow all the same. */
static uint32_t g_round_tex;
static int sh_is_round(const psp_gpu_state *st) {
    return g_round_tex && st->tex && st->tex_addr == g_round_tex && st->tex_w == 32 && st->tex_h == 32 && st->tex_psm == 4 &&
           st->blend && st->beq == 2 && !st->zwrite && !st->through && !st->clear;
}
/* Anything else that takes light away: one line in the log for each kind, to know it by. */
static void sh_note_dark(const psp_gpu_state *st, int n, const char *path) {
    static struct { uint32_t tex, how, n; } seen[48];
    static int ns;
    if (!g_sh_mode || !st->blend || st->beq != 2 || st->zwrite || st->through || st->clear || ns >= 48) return;
    const uint32_t how = (uint32_t)(st->bsrc | st->bdst << 4 | st->ztest << 8 | st->tex_psm << 12 | (st->tex != 0) << 16) ^ (uint32_t)path[0] << 20;
    const uint32_t tex = st->tex ? st->tex_addr : 0;
    for (int i = 0; i < ns; i++) if (seen[i].tex == tex && seen[i].how == how && seen[i].n == (uint32_t)n) return;
    seen[ns].tex = tex; seen[ns].how = how; seen[ns++].n = (uint32_t)n;
    fprintf(stderr, "gl: dark patch kept: %s %d corners, tex %d 0x%08X psm %d %dx%d, blend %d %d fix %06X %06X, ztest %d, frame %llu (round one is 0x%08X)\n",
            path, n, st->tex, st->tex_addr, st->tex_psm, st->tex_w, st->tex_h, st->bsrc, st->bdst, (unsigned)st->fixa, (unsigned)st->fixb, st->ztest,
            (unsigned long long)n_sh_frames, g_round_tex);
}
static int sh_is_decal(const psp_gpu_state *st, const psp_gpu_tl *tl) {
    if (tl->i[4 * PSP_TL_I_LAYOUT2 + 1] & (PSP_TL_F_LIT | PSP_TL_F_SKIN)) return 0;
    if (st->tex && st->tex_w == 32 && st->tex_h == 32 && st->tex_psm == 4 && st->blend && st->beq == 2 && st->bsrc == 2 &&
        st->bdst >= 10 && (st->fixb & 0xFFFFFFu) == 0xFFFFFFu && st->ztest && !st->zwrite && tl->nidx == 6) { g_round_tex = st->tex_addr; return 1; }
    return sh_is_round(st);
}

static GLuint sh_texture(GLint ifmt, GLenum fmt, GLenum type, uint32_t w, uint32_t h, GLint filter) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, ifmt, (GLsizei)w, (GLsizei)h, 0, fmt, type, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}

/* helpers that only save time; without them everything looks the same */
static GLuint g_hz_prog, g_hz_tex, g_hz_fbo, g_near_tex;
static GLint u_hz_p, u_hz_v, u_hz_t;
static int g_sh_quick = 1;
static int sh_target(GLuint *tex, GLuint *fbo, uint32_t w, uint32_t h) {
    if (*fbo) glDeleteFramebuffers(1, fbo);
    if (*tex) glDeleteTextures(1, tex);
    *tex = sh_texture(0x822E /* GL_R32F */, GL_RED, GL_FLOAT, w, h, GL_NEAREST);
    glGenFramebuffers(1, fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, *fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, *tex, 0);
    return glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}

static int sh_programs(void) {
    g_sh_cprog = gl_program("shadow casters", SHC_VS, SHC_FS);
    g_ao_prog = g_sh_cprog ? gl_program("ambient and contact", XVS_SRC, AO_FS) : 0;
    g_ab_prog = g_ao_prog ? gl_program("ambient blur", XVS_SRC, AB_FS) : 0;
    if (!g_ab_prog) return 0;
    u_ao_p = glGetUniformLocation(g_ao_prog, "P");
    u_ao_v = glGetUniformLocation(g_ao_prog, "V");
    u_ao_a = glGetUniformLocation(g_ao_prog, "A");
    u_ao_c = glGetUniformLocation(g_ao_prog, "C");
    u_ao_l = glGetUniformLocation(g_ao_prog, "L");
    u_ao_g = glGetUniformLocation(g_ao_prog, "G");
    glUseProgram(g_ao_prog);
    glUniform1i(glGetUniformLocation(g_ao_prog, "D"), 0);
    glUniform1i(glGetUniformLocation(g_ao_prog, "M"), 3);
    glUniform1i(glGetUniformLocation(g_ao_prog, "H"), 1);
    if ((g_hz_prog = gl_program("half distance", XVS_SRC, HZ_FS))) {
        u_hz_p = glGetUniformLocation(g_hz_prog, "P");
        u_hz_v = glGetUniformLocation(g_hz_prog, "V");
        u_hz_t = glGetUniformLocation(g_hz_prog, "T");
        glUseProgram(g_hz_prog);
        glUniform1i(glGetUniformLocation(g_hz_prog, "D"), 0);
    }
    u_ab_d = glGetUniformLocation(g_ab_prog, "D");
    glUseProgram(g_ab_prog);
    glUniform1i(glGetUniformLocation(g_ab_prog, "S"), 0);
    u_shc_sm = glGetUniformLocation(g_sh_cprog, "SM");
    u_shc_k = glGetUniformLocation(g_sh_cprog, "K");
    u_shc_lm = glGetUniformLocation(g_sh_cprog, "LM");
    glUseProgram(g_sh_cprog);
    glUniform1i(glGetUniformLocation(g_sh_cprog, "T"), 0);
    /* the shadow map once more, read as plain depths */
    glGenSamplers(1, &g_sh_raw);
    glSamplerParameteri(g_sh_raw, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glSamplerParameteri(g_sh_raw, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glSamplerParameteri(g_sh_raw, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(g_sh_raw, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return 1;
}

typedef struct { GLuint prog; GLint sm, p, v, f, k, g, w, r, ns, o, sl, su, ca, cb, cc, tw, tc, wl, bk, dc, lv, upv; } shr_prog;
static shr_prog g_shr[16];
static const shr_prog *shr_get(int level, int body, int shade) {
    shr_prog *q = &g_shr[level | (body && level) << 2 | shade << 3];
    if (q->prog) return q;
    static char src[24576];
    if (snprintf(src, sizeof src, "%s#define LEVEL %d\n#define BODY %d\n#define SHADE %d\n%s", GLSL_HEADER, level, body && level, shade, SHR_FS) >= (int)sizeof src) return NULL;
    if (!(q->prog = gl_program("shadow apply", XVS_SRC, src))) return NULL;
    static const struct { const char *n; size_t at; } U[] = {
        { "SM", offsetof(shr_prog, sm) }, { "P", offsetof(shr_prog, p) }, { "V", offsetof(shr_prog, v) }, { "F", offsetof(shr_prog, f) }, { "K", offsetof(shr_prog, k) },
        { "G", offsetof(shr_prog, g) }, { "W", offsetof(shr_prog, w) }, { "R", offsetof(shr_prog, r) }, { "NS", offsetof(shr_prog, ns) }, { "Q", offsetof(shr_prog, o) }, { "SL", offsetof(shr_prog, sl) }, { "SU", offsetof(shr_prog, su) }, { "TW", offsetof(shr_prog, tw) }, { "TC", offsetof(shr_prog, tc) }, { "WL", offsetof(shr_prog, wl) }, { "BK", offsetof(shr_prog, bk) }, { "DC", offsetof(shr_prog, dc) }, { "LV", offsetof(shr_prog, lv) }, { "UPV", offsetof(shr_prog, upv) },
        { "CA", offsetof(shr_prog, ca) }, { "CB", offsetof(shr_prog, cb) }, { "CC", offsetof(shr_prog, cc) } };
    for (size_t i = 0; i < sizeof U / sizeof *U; i++) *(GLint *)((char *)q + U[i].at) = glGetUniformLocation(q->prog, U[i].n);
    static const struct { const char *n; int unit; } T[] = { { "D", 0 }, { "Z", 1 }, { "M", 3 }, { "O", 4 }, { "Y", 5 }, { "N", 6 }, { "CT", 7 } };
    glUseProgram(q->prog);
    for (size_t i = 0; i < sizeof T / sizeof *T; i++) glUniform1i(glGetUniformLocation(q->prog, T[i].n), T[i].unit);
    return q;
}

static int sh_ready(const rt_entry *t, int size) {
    if (g_sh_ok <= 0) return 0;
    /* all that this setting needs at once, not in the middle of a fight */
    static int made = -1;
    const int now = g_sh_mode | (g_sh_char == 2) << 2 | (g_sh_ao || (g_sh_mode && g_sh_con)) << 3;
    if (made != now) {
        made = now;
        for (int k = 0; k < 4; k++) if ((now & 8) || !(k & 1))
            if (!shr_get(k & 2 ? 0 : g_sh_mode, g_sh_char == 2, k & 1)) { fprintf(stderr, "gl: shadows unavailable (shaders); keeping the round ones\n"); return g_sh_ok = 0; }
    }
    if (g_sh_size != size) {
        if (g_sh_fbo) glDeleteFramebuffers(1, &g_sh_fbo);
        if (g_sh_tex) glDeleteTextures(1, &g_sh_tex);
        g_sh_tex = sh_texture(0x81A5 /* GL_DEPTH_COMPONENT16: half the memory to move, steps of 0.008 units */, 0x1902 /* GL_DEPTH_COMPONENT */, 0x1403 /* GL_UNSIGNED_SHORT */, 3u * (uint32_t)size, (uint32_t)size, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, 0x884C /* COMPARE_MODE */, 0x884E /* COMPARE_REF_TO_TEXTURE */);
        glTexParameteri(GL_TEXTURE_2D, 0x884D /* COMPARE_FUNC */, GL_LEQUAL);
        glGenFramebuffers(1, &g_sh_fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, g_sh_fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, g_sh_tex, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            fprintf(stderr, "gl: shadows unavailable (shadow map); keeping the round ones\n");
            return g_sh_ok = 0;
        }
        g_sh_size = size;
        fprintf(stderr, "gl: shadows on, three %d x %d maps\n", size, size);
    }
    if (g_shm_w != t->sw || g_shm_h != t->sh) {
        if (g_shm_fbo) glDeleteFramebuffers(1, &g_shm_fbo);
        if (g_shm_tex) glDeleteTextures(1, &g_shm_tex);
        if (g_shm_dep) glDeleteTextures(1, &g_shm_dep);
        g_shm_tex = sh_texture(0x8229 /* GL_R8 */, GL_RED, GL_UNSIGNED_BYTE, t->sw, t->sh, GL_NEAREST);
        g_shm_dep = sh_texture(GL_DEPTH_COMPONENT24, 0x1902, GL_UNSIGNED_INT, t->sw, t->sh, GL_NEAREST);
        glGenFramebuffers(1, &g_shm_fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, g_shm_fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_shm_tex, 0);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, g_shm_dep, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            fprintf(stderr, "gl: shadows unavailable (mask); keeping the round ones\n");
            return g_sh_ok = 0;
        }
        g_shm_w = t->sw; g_shm_h = t->sh;
    }
    if ((g_sh_ao || (g_sh_mode && g_sh_con)) && (g_ao_w != (t->sw + 1) / 2 || g_ao_h != (t->sh + 1) / 2)) {
        g_ao_w = (t->sw + 1) / 2; g_ao_h = (t->sh + 1) / 2;
        for (int k = 0; k < 2; k++) {
            if (g_ao_fbo[k]) glDeleteFramebuffers(1, &g_ao_fbo[k]);
            if (g_ao_tex[k]) glDeleteTextures(1, &g_ao_tex[k]);
            g_ao_tex[k] = sh_texture(0x881A /* GL_RGBA16F */, GL_RGBA, 0x140B /* GL_HALF_FLOAT */, g_ao_w, g_ao_h, GL_NEAREST);
            glGenFramebuffers(1, &g_ao_fbo[k]);
            glBindFramebuffer(GL_FRAMEBUFFER, g_ao_fbo[k]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_ao_tex[k], 0);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
                fprintf(stderr, "gl: no ambient occlusion or contact shadows (half float target)\n");
                g_sh_ao = g_sh_con = 0;
                g_ao_w = g_ao_h = 0;
                break;
            }
        }
        if (g_ao_w && g_hz_prog && !sh_target(&g_hz_tex, &g_hz_fbo, g_ao_w, g_ao_h)) g_hz_prog = 0;
        if (g_ao_w) fprintf(stderr, "gl: ambient occlusion and contact shadows at %u x %u\n", g_ao_w, g_ao_h);
    }
    return 1;
}

/* Upload the list once. vfirst: its first vertex, *ifirst: byte offset of its indices */
static uint32_t sh_upload(uint32_t *ifirst) {
    const uint32_t vb = g_sh_nv * (uint32_t)sizeof(sh_vert), ib = (g_sh_ni + g_sh_nia) * 4u;
    const int ring = g_vring.map && g_tliring.map;
    uint32_t base = 0;
    *ifirst = 0;
    memcpy(g_sh_i + g_sh_ni, g_sh_ia, (size_t)g_sh_nia * 4u);
    if (ring) base = ring_put(&g_vring, g_sh_v, vb, sizeof(sh_vert)) / (uint32_t)sizeof(sh_vert);
    if (!g_sh_vao) {
        if (!ring) { glGenBuffers(1, &g_sh_vb); glGenBuffers(1, &g_sh_ib); }
        glGenVertexArrays(1, &g_sh_vao);
        glBindVertexArray(g_sh_vao);
        glBindBuffer(GL_ARRAY_BUFFER, ring ? g_vb : g_sh_vb);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ring ? g_tlib : g_sh_ib);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, (GLsizei)sizeof(sh_vert), (const void *)0);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, (GLsizei)sizeof(sh_vert), (const void *)12);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
    }
    glBindVertexArray(g_sh_vao);
    if (base) for (uint32_t k = 0; k < g_sh_ni + g_sh_nia; k++) g_sh_i[k] += base;
    if (ring) *ifirst = ring_put(&g_tliring, g_sh_i, ib, 4);
    else {
        glBindBuffer(GL_ARRAY_BUFFER, g_sh_vb);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)vb, g_sh_v, GL_STREAM_DRAW);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)ib, g_sh_i, GL_STREAM_DRAW);
    }
    return base;
}

/* The caster nearest to the light in each square of the three maps, from the boxes around them. A pixel with nothing
   over it then needs one look instead of 36 reads of the map. */
#define SH_NEAR 64
#define SH_NEAR_PAD 0.01f   /* of a map: more than the widest set of reads reaches */
static float g_near[SH_NEAR][3 * SH_NEAR];
static int g_near_at = -1;   /* where the part being filled starts, or -1 */
static float g_near_z;
static void near_put(float x0, float y0, float x1, float y1, float z) {
    x0 = (x0 * 0.5f + 0.5f - SH_NEAR_PAD) * SH_NEAR; x1 = (x1 * 0.5f + 0.5f + SH_NEAR_PAD) * SH_NEAR;
    y0 = (y0 * 0.5f + 0.5f - SH_NEAR_PAD) * SH_NEAR; y1 = (y1 * 0.5f + 0.5f + SH_NEAR_PAD) * SH_NEAR;
    const int a = x0 > 0.0f ? x0 < SH_NEAR ? (int)x0 : SH_NEAR : 0, b = x1 > 0.0f ? x1 < SH_NEAR - 1 ? (int)x1 : SH_NEAR - 1 : -1;
    const int c = y0 > 0.0f ? y0 < SH_NEAR ? (int)y0 : SH_NEAR : 0, d = y1 > 0.0f ? y1 < SH_NEAR - 1 ? (int)y1 : SH_NEAR - 1 : -1;
    z = z * 0.5f + 0.5f - 0.0005f;
    for (int y = c; y <= d; y++) for (int x = a; x <= b; x++) { float *q = &g_near[y][g_near_at + x]; if (z < *q) *q = z; }
}

/* Is any of a box inside the picture m draws? lim: its right and lower edge. Grows ext to what it covers. */
static int box_seen(const float *m, const sh_box *b, const float *lim, float *ext) {
    int out = 63, front = 1;
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f, z0 = 1e30f;
    for (int k = 0; k < 8; k++) {
        const float p[3] = { k & 1 ? b->hi[0] : b->lo[0], k & 2 ? b->hi[1] : b->lo[1], k & 4 ? b->hi[2] : b->lo[2] };
        float c[4];
        for (int r = 0; r < 4; r++) c[r] = m[4 * r] * p[0] + m[4 * r + 1] * p[1] + m[4 * r + 2] * p[2] + m[4 * r + 3];
        out &= (c[0] < -c[3]) | (c[0] > lim[0] * c[3]) << 1 | (c[1] < -c[3]) << 2 | (c[1] > lim[1] * c[3]) << 3 | (c[2] < -c[3]) << 4 | (c[2] > c[3]) << 5;
        if (c[3] <= 0.0f) front = 0;
        else {
            const float x = c[0] / c[3], y = c[1] / c[3];
            if (x < x0) x0 = x;
            if (x > x1) x1 = x;
            if (y < y0) y0 = y;
            if (y > y1) y1 = y;
            if (c[2] / c[3] < z0) z0 = c[2] / c[3];
        }
    }
    if (out && front) return 0;
    if (ext && g_near_at >= 0) near_put(x0, y0, x1, y1, z0);   /* the light has no perspective: always in front */
    if (ext && z0 < g_near_z) g_near_z = z0;
    if (ext) { if (x0 < ext[0]) ext[0] = x0; if (y0 < ext[1]) ext[1] = y0; if (x1 > ext[2]) ext[2] = x1; if (y1 > ext[3]) ext[3] = y1; }
    return 1;
}

static int g_sh_leaf_shade = 1; static float g_sh_leaf_size = 0.13f, g_sh_leaf_open = 0.50f;   /* leaf cards: patches per map unit, how much is open */
void gl_ge_debug_leaf(float size, float open) { g_sh_leaf_size = size; g_sh_leaf_open = open; g_sh_leaf_shade = size > 0.0f; fprintf(stderr, "gl: leaf shade: %.3f patches a unit, %.2f open\n", size, open); }
static uint64_t n_sh_cdraw[4], n_sh_cseg, n_sh_cjoin;   /* GL draws for casters: by kind of pass; cut-out groups; cut-out groups joined to the one before */
static uint64_t n_sh_tri, n_sh_tri_all, n_sh_part;   /* part: percent of the screen the late passes covered, summed */
/* run0, seg0: leave out the casters before these. who: 0 all that cast, 1 the characters, 2 the scenery, 3 wall pictures. ext: gets the
   part of the picture they cover, or NULL. 1: something was drawn */
static int sh_draw_casters(const float *sm, uint32_t ifirst, float cut, int run0, int seg0, const float *lim, float *ext, int who) {
    int drew = 0;
    const float mark = who == 3 ? 0.2f : who == 2 ? 0.5f : 1.0f;   /* what the mask gets */
    glUseProgram(g_sh_cprog);
    glBindVertexArray(g_sh_vao);
    glUniform4fv(u_shc_sm, 4, sm);
    {   /* eye space to the map's axes; with no map known, eye space itself (patches then move with the view) */
        float lm[12] = { 1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0 };
        if (g_ob_map_ok) {
            const float *ax[3] = { g_ob_map.x, g_ob_map.y, g_ob_map.z };
            for (int k = 0; k < 3; k++) {
                const float n = sqrtf(sh_dot(ax[k], ax[k]));
                if (n > 1e-6f) { for (int j = 0; j < 3; j++) lm[4 * k + j] = ax[k][j] / n; lm[4 * k + 3] = -sh_dot(ax[k], g_ob_map.o) / n; }
            }
        }
        glUniform4fv(u_shc_lm, 3, lm);
    }
    glUniform4f(u_shc_k, 0, mark, 0, 0);
    uint32_t first = 0, count = 0;
    for (int i = run0; i <= g_sh_nrun; i++) {
        const sh_run *r = &g_sh_run[i];
        if (i < g_sh_nrun) {
            const int other = who ? who - 1 != r->thing : r->thing == 2;
            if (!other) {
                n_sh_tri_all += r->count / 3;
                if (!box_seen(sm, &r->b, lim, ext)) continue;
                n_sh_tri += r->count / 3;
                if (!count) { first = r->first; count = r->count; continue; }
                /* a short gap costs less than another draw */
                if (r->first - (first + count) <= 600u) { count = r->first + r->count - first; continue; }
            } else if (!count) continue;   /* a gap never reaches over the other kind */
            glDrawElements(GL_TRIANGLES, (GLsizei)count, GL_UNSIGNED_INT, (const void *)(uintptr_t)(ifirst + 4u * first));
            drew = 1; n_sh_cdraw[who]++;
            first = r->first; count = other ? 0 : r->count;
        } else if (count) {
            glDrawElements(GL_TRIANGLES, (GLsizei)count, GL_UNSIGNED_INT, (const void *)(uintptr_t)(ifirst + 4u * first));
            drew = 1; n_sh_cdraw[who]++;
        }
    }
    if (g_sh_nseg <= seg0) return drew;
    glActiveTexture(GL_TEXTURE0);
    glBindSampler(0, sampler(1, 0, 0));
    glUniform4f(u_shc_k, cut, mark, 0, 0);
    float last = cut; int leaf = 0;
    /* cut-out groups that follow one another in the index buffer with the same picture and the same settings go out as
       one draw: a place full of tables and chairs has hundreds of them, and each draw costs the driver time */
    uint32_t jf = 0, jc = 0; GLuint jt = 0;
    for (int i = seg0; i < g_sh_nseg; i++) {
        if (who ? who - 1 != g_sh_seg[i].thing : g_sh_seg[i].thing == 2) continue;
        n_sh_tri_all += g_sh_seg[i].count / 3;
        if (!box_seen(sm, &g_sh_seg[i].b, lim, ext)) continue;
        n_sh_tri += g_sh_seg[i].count / 3;
        const float c = g_sh_seg[i].cut > 0.0f ? g_sh_seg[i].cut : cut;
        const int lf = g_sh_leaf_shade && g_sh_seg[i].thing == 1 && g_sh_seg[i].cut != 0.5f;   /* leaf cards only: a crate or a fence with holes in its picture casts its own shape */
        if (who == 0) { static uint32_t nl, ns, fr; if (lf) nl++; else if (g_sh_seg[i].thing == 1) ns++; if (i == g_sh_nseg - 1 && ++fr % 3600 == 1) { fprintf(stderr, "gl: leaf shade: %u leaf-card groups dappled, %u other cut-out groups cast their own shape (since the last line)\n", nl, ns); nl = ns = 0; } }
        n_sh_cseg++;
#ifndef __ANDROID__
        static int nojoin = -1; if (nojoin < 0) nojoin = getenv("NOJOIN") != NULL;   /* test rig: the old way, to compare */
        if (nojoin) jc = jc ? (glDrawElements(GL_TRIANGLES, (GLsizei)jc, GL_UNSIGNED_INT, (const void *)(uintptr_t)(ifirst + 4u * (g_sh_ni + jf))), 0u) : 0u;
#endif
        if (jc && c == last && lf == leaf && g_sh_seg[i].tex == jt && g_sh_seg[i].first == jf + jc) { jc += g_sh_seg[i].count; n_sh_cjoin++; continue; }
        if (jc) { glDrawElements(GL_TRIANGLES, (GLsizei)jc, GL_UNSIGNED_INT, (const void *)(uintptr_t)(ifirst + 4u * (g_sh_ni + jf))); n_sh_cdraw[who]++; }
        if (c != last || lf != leaf) glUniform4f(u_shc_k, last = c, mark, (leaf = lf) ? g_sh_leaf_size : 0.0f, g_sh_leaf_open);
        glBindTexture(GL_TEXTURE_2D, jt = g_sh_seg[i].tex);
        jf = g_sh_seg[i].first; jc = g_sh_seg[i].count;
        drew = 1;
    }
    if (jc) { glDrawElements(GL_TRIANGLES, (GLsizei)jc, GL_UNSIGNED_INT, (const void *)(uintptr_t)(ifirst + 4u * (g_sh_ni + jf))); n_sh_cdraw[who]++; }
    return drew;
}
/* what a frame buffer holds is not needed: a tiled GPU need not read it back in */
static void sh_forget(GLenum at, int n) {
    const GLenum a[2] = { at, GL_COLOR_ATTACHMENT0 };
    if (p_glInvalidateFramebuffer) glInvalidateFramebuffer(GL_FRAMEBUFFER, n, a);
}

/* One half of the map: the square of half side R before the camera, moved in whole texels of the map */
static void sh_square(float *sm, float R, int size, const float *r, const float *q, const float *L, const float *org) {
    const float texel = 2.0f * R / (float)size, ctr[3] = { 0, 0, -0.75f * R };
    const float ox = sh_dot(r, org), oy = sh_dot(q, org), cz = sh_dot(L, ctr);
    const float cx = ox + floorf((sh_dot(r, ctr) - ox) / texel + 0.5f) * texel;
    const float cy = oy + floorf((sh_dot(q, ctr) - oy) / texel + 0.5f) * texel;
    const float m[16] = { r[0] / R, r[1] / R, r[2] / R, -cx / R,
                          q[0] / R, q[1] / R, q[2] / R, -cy / R,
                          -L[0] / (2 * R), -L[1] / (2 * R), -L[2] / (2 * R), cz / (2 * R),
                          0, 0, 0, 1 };
    memcpy(sm, m, sizeof m);
}

/* The light of the frame that ended: characters are drawn before this frame's own is known. */
static void sh_light_heading(void) {
    const sh_vote *v = NULL;
    for (int i = 0; i < g_shv_n; i++) if (!v || g_shv[i].n > v->n) v = &g_shv[i];
    /* No map in the frame (salon, character select, wardrobe: a figure before a flat backdrop): the heading left
       over from the last area would light it from anywhere, often from behind. A studio light instead, from
       above the camera's left shoulder, so the face and chest are the lit side. Three frames in a row, so one
       frame without a map inside an area does not flash. */
    static int none, studio;
    none = v ? 0 : none + 1;
    if (!v) {
        if (none < 3) return;
        static const float S[3] = { -0.42f, 0.50f, 0.76f };
        if (!studio) { studio = 1; static int said; if (said++ < 12) fprintf(stderr, "gl: character light: no map, studio light\n"); }
        memcpy(g_sh_L, S, sizeof S); g_sh_up[0] = 0; g_sh_up[1] = 1; g_sh_up[2] = 0;
        return;
    }
    if (studio) { studio = 0; static int said; if (said++ < 12) fprintf(stderr, "gl: character light: map light\n"); }
    float L[3];
    for (int k = 0; k < 3; k++) g_sh_up[k] = v->y[k];
    if (g_sh_src && g_sh_gs_ok) memcpy(L, g_sh_gs, 12);          /* the heading the shadows used last */
    else { for (int k = 0; k < 3; k++) L[k] = v->y[k] + 0.45f * v->x[k] + 0.35f * v->z[k]; }
    if (sh_norm(L)) memcpy(g_sh_L, L, sizeof L);
}
/* xyz the light, w how much of it: for the draw about to be sent. Bodies only, not glows or shine on top. */
static int g_hair_shine = 50;
void gl_ge_set_hair_shine(int pct) { g_hair_shine = pct < 0 ? 0 : pct > 100 ? 100 : pct; }
static void sh_char_light(const psp_gpu_state *st, const GLint *li, float *o) {
    memcpy(o, g_sh_L, 12);
    /* Blending with a fixed 0 for what is behind adds nothing: a solid surface, not a glow. Hair draws its solid part
       that way and its tips the usual way; lighting only the tips left a hard line between the two. */
    const int solid = st->bdst == 3 || (st->bdst >= 10 && !(st->fixb & 0xFFFFFFu));
    const int on = g_sh_char && (li[4 * PSP_TL_I_LAYOUT2 + 1] & PSP_TL_F_LIT) && st->tex && st->ztest && st->zwrite && !st->clear &&
                   !(st->blend && (st->bsrc != 2 || !solid || st->beq != 0));
    const int hair = on && g_sh_psu && B.hair && g_hair_shine > 0;
    if (hair) { static int once; if (!once) { once = 1; fprintf(stderr, "gl: hair shine drawn (strength %d%%)\n", g_hair_shine); } }
    /* 2 the PSU style; 3..4 the same on hair, the part above 3 being the strength of its band of light */
    o[3] = !on ? 0.0f : g_sh_psu ? (hair ? 3.0f + (float)g_hair_shine * 0.01f : 2.0f) : g_sh_char == 2 ? 1.0f : 0.6f;
}

/* xyz the world's up, w how strong the reflections: for the draw about to be sent, lit like a character */
static void sh_reflect(const GLint *li, const float *cl, float *o) {
    static const float K[4] = { 0.0f, 0.55f, 0.78f, 1.0f };   /* off, low, medium, high */
    (void)li;
    memcpy(o, g_sh_up, 12);
    o[3] = cl[3] > 0.0f && g_refl ? K[g_refl] : 0.0f;
}

/* Draw the shadows of the frame so far into t. u: the decal's transform, shared by the whole scene. */
static int sh_apply(rt_entry *t, depth_entry *d, const float *u, int fog) {
    if (g_sh_mode && g_sh_obj && !g_sh_done && g_sh_t == t) ob_absent();
    const int n = g_sh_mode && g_sh_t == t ? g_sh_n : 0;
    const float *P = u + 4 * PSP_TL_U_PROJ;
    if ((!n && (g_sh_done || !(g_sh_ao || (g_sh_mode && (g_sh_con || g_sh_sun || g_sh_cloud || g_sh_lit || g_sh_tint))))) || !d || P[0] == 0.0f || P[5] == 0.0f || u[4 * PSP_TL_U_VSCALE + 2] == 0.0f) return 0;
    static GLint most;
    if (!most) glGetIntegerv(0x0D33 /* GL_MAX_TEXTURE_SIZE */, &most);
    const int size = g_sh_mode == 3 && most >= 3 * 3072 ? 3072 : g_sh_mode >= 2 ? 2048 : 1024;
    if (!sh_ready(t, size)) return 0;
    const int ao = g_sh_done ? 0 : g_sh_ao, con = !g_sh_done && g_sh_mode && g_sh_con;   /* once a frame */

    /* light: high, leaning to one fixed heading of the map */
    float up[3] = { 0, 1, 0 }, ax[3] = { 1, 0, 0 }, az[3] = { 0, 0, 1 }, org[3] = { 0, 0, 0 };
    const sh_vote *v = NULL;
    for (int i = 0; i < g_shv_n; i++) if (!v || g_shv[i].n > v->n) v = &g_shv[i];
    if (v) { memcpy(up, v->y, 12); memcpy(ax, v->x, 12); memcpy(az, v->z, 12); memcpy(org, v->o, 12); }
    memcpy(g_rf_up, up, 12);
    if (g_ob_map_ok) memcpy(org, g_ob_map.o, 12);   /* not the sky's: the edges would crawl with every step */
    memcpy(g_dc_ax[0], ax, 12); memcpy(g_dc_ax[1], up, 12); memcpy(g_dc_ax[2], az, 12); memcpy(g_dc_ax[3], org, 12); g_dc_axok = 1;
    float L[3], r[3], q[3];
    sh_area_solve();
    if (!g_sh_done) sun_area_pick();
    sh_pick_light(up, ax, az, L);
    sh_cross(ax, L, r);
    if (!sh_norm(r)) { sh_cross(az, L, r); sh_norm(r); }
    sh_cross(L, r, q);

    float sm[16], wide[16];
    sh_square(sm, SH_REACH, size, r, q, L, org);
    sh_square(wide, SH_WIDE, size, r, q, L, org);

    /* the part of the target the game shows: the buffer itself is about twice as large */
    const float *vp = u + 4 * PSP_TL_U_VSCALE;
    GLint vw = (GLint)ceilf((vp[4] + fabsf(vp[0])) * g_rs), vh = (GLint)ceilf((vp[5] + fabsf(vp[1])) * g_rs);
    if (vw < 2 || vw > (GLint)t->sw) vw = (GLint)t->sw;
    if (vh < 2 || vh > (GLint)t->sh) vh = (GLint)t->sh;
    const GLint aw = (vw + 1) / 2, ah = (vh + 1) / 2;

    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);

    tm_begin(0, 0);
    /* 1: the characters from the light */
    uint32_t ifirst = 0;
    const float all[2] = { 1.0f, 1.0f };
    float reach[12] = { 1e30f, 1e30f, -1e30f, -1e30f, 1e30f, 1e30f, -1e30f, -1e30f, 1e30f, 1e30f, -1e30f, -1e30f };   /* what the casters cover of each part */
    float near_z[2] = { 1.0f, 1.0f };
    if (n) {
    glBindFramebuffer(GL_FRAMEBUFFER, g_sh_fbo);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
    glColorMask(0, 0, 0, 0);
    glClearDepth(1.0);
    glClear(GL_DEPTH_BUFFER_BIT);
    sh_upload(&ifirst);
    for (int y = 0; y < SH_NEAR; y++) for (int x = 0; x < 3 * SH_NEAR; x++) g_near[y][x] = 2.0f;
    g_near_at = 0; g_near_z = 1.0f;
    glViewport(0, 0, size, size);
    sh_draw_casters(sm, ifirst, 0.5f, g_sh_nrun0, g_sh_nseg0, all, reach, 0);
    near_z[0] = g_near_z; g_near_z = 1.0f;
    g_near_at = -1;   /* the wide map takes few reads anyway */
    glViewport(size, 0, size, size);
    sh_draw_casters(wide, ifirst, 0.5f, g_sh_nrun0, g_sh_nseg0, all, reach + 4, 0);
    near_z[1] = g_near_z;
    if (g_sh_obj) {
        g_near_at = 2 * SH_NEAR;
        glViewport(2 * size, 0, size, size);
        sh_draw_casters(sm, ifirst, 0.5f, g_sh_nrun0, g_sh_nseg0, all, reach + 8, 1);
    }
    g_near_at = -1;
    glActiveTexture(GL_TEXTURE0 + 6); glBindSampler(6, 0);
    if (!g_near_tex) { g_near_tex = sh_texture(0x822E /* GL_R32F */, GL_RED, GL_FLOAT, 3 * SH_NEAR, SH_NEAR, GL_NEAREST); glActiveTexture(GL_TEXTURE0 + 6); }
    glBindTexture(GL_TEXTURE_2D, g_near_tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 3 * SH_NEAR, SH_NEAR, GL_RED, GL_FLOAT, g_near);
    glActiveTexture(GL_TEXTURE0);
    /* and the blur around it */
    for (int k = 0; k < 12; k++) reach[k] += (k & 2 ? 8.0f : -8.0f) / (float)size;
    }

    /* A pass that came later only adds the shadows of a few more figures: find the part of the screen they can reach.
       What a map holds lies in a block from its nearest caster away from the light; the corners of that block, seen by the camera. */
    GLint bx = 0, by = 0, bw = vw, bh = vh;
    if (n && g_sh_done && g_sh_quick) {
        float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
        for (int part = 0; part < 2; part++) {
            const float *m = part ? wide : sm, *e = reach + 4 * part;
            if (e[2] < e[0]) continue;   /* holds nothing */
            for (int k = 0; k < 8; k++) {
                float at[3] = { k & 1 ? e[2] : e[0], k & 2 ? e[3] : e[1], k & 4 ? 1.0f : near_z[part] }, p[3] = { 0, 0, 0 };
                for (int r = 0; r < 3; r++) {
                    if (at[r] < -1.0f) at[r] = -1.0f;
                    if (at[r] > 1.0f) at[r] = 1.0f;
                    const float *a = m + 4 * r, by_ = (at[r] - a[3]) / sh_dot(a, a);   /* its axes stand square to each other */
                    for (int i = 0; i < 3; i++) p[i] += a[i] * by_;
                }
                const float w = P[14] * p[2] + P[15];
                if (w < 0.5f) { x0 = y0 = -1e30f; x1 = y1 = 1e30f; break; }   /* reaches behind the camera */
                const float x = ((P[0] * p[0] + P[2] * p[2] + P[3]) / w * vp[0] + vp[4]) * g_rs, y = ((P[5] * p[1] + P[6] * p[2] + P[7]) / w * vp[1] + vp[5]) * g_rs;
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
                if (y < y0) y0 = y;
                if (y > y1) y1 = y;
            }
        }
        x0 -= 4; y0 -= 4; x1 += 5; y1 += 5;
        const GLint l = x0 > 0 ? x0 < vw ? (GLint)x0 : vw : 0, b = y0 > 0 ? y0 < vh ? (GLint)y0 : vh : 0;
        const GLint r_ = x1 < vw ? x1 > 0 ? (GLint)x1 : 0 : vw, t_ = y1 < vh ? y1 > 0 ? (GLint)y1 : 0 : vh;
        if (r_ <= l || t_ <= b) return 1;   /* none of it in view */
        bx = l; by = b; bw = r_ - l; bh = t_ - b;
        n_sh_part += (uint64_t)bw * (uint64_t)bh * 100u / ((uint64_t)vw * (uint64_t)vh);
    }

    tm_end(1);
    /* 2: a copy of the scene's depth, and which of its pixels are characters */
    glBindFramebuffer(GL_FRAMEBUFFER, g_shm_fbo);
    sh_forget(GL_DEPTH_ATTACHMENT, 2);
    bind_target(t, d);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_shm_fbo);
    glDisable(GL_SCISSOR_TEST);
    glBlitFramebuffer(bx, by, bx + bw, by + bh, bx, by, bx + bw, by + bh, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, g_shm_fbo);
    glViewport(0, 0, (GLsizei)t->sw, (GLsizei)t->sh);
    glEnable(GL_SCISSOR_TEST);
    glScissor(bx, by, bw, bh);
    glColorMask(1, 1, 1, 1);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glDepthMask(GL_FALSE);
    glDepthFunc(GL_GEQUAL);
    if (n) {
        /* the camera's own projection, a hair nearer so that a character covers itself */
        const float *vs = u + 4 * PSP_TL_U_VSCALE, *o = u + 4 * PSP_TL_U_VCENTRE;
        const float sx = 2.0f / (float)t->w, sy = 2.0f / (float)t->h, sz = 2.0f / 65535.0f;
        float m[16];
        for (int k = 0; k < 4; k++) {
            const float w = P[12 + k];
            m[k] = P[k] * vs[0] * sx + w * (o[0] * sx - 1.0f);
            m[4 + k] = P[4 + k] * vs[1] * sy + w * (o[1] * sy - 1.0f);
            m[8 + k] = (P[8 + k] * vs[2] + w * (o[2] + 1.5f)) * sz - w;
            m[12 + k] = w;
        }
        /* rounding pushes a figure's surface out a little, and these are its unrounded shapes: a little nearer, so they still cover it */
        if (g_round && g_tlv[1].p.prog) for (int r = 0; r < 4; r++) m[4 * r + 3] += m[4 * r + 2] * 0.25f;
        const float seen[2] = { 2.0f * (float)vw / (float)t->sw - 1.0f, 2.0f * (float)vh / (float)t->sh - 1.0f };
        if (g_sh_obj) for (int k = 3; k > 1; k--) sh_draw_casters(m, ifirst, 0.004f, 0, 0, seen, NULL, k);
        sh_draw_casters(m, ifirst, 0.004f, 0, 0, seen, NULL, 1);
    }

    tm_end(2);
    /* 2b: ambient occlusion and contact shadows at half the resolution */
    if (ao || con) {
        glDisable(GL_DEPTH_TEST);
        glBindVertexArray(g_xvao);
        glViewport(0, 0, aw, ah);
        glActiveTexture(GL_TEXTURE0); glBindSampler(0, 0);
        const int half_ = ao && g_hz_prog && g_hz_fbo && g_sh_quick;
        if (half_) {
            glUseProgram(g_hz_prog);
            glUniform4fv(u_hz_p, 4, P);
            glUniform4fv(u_hz_v, 2, u + 4 * PSP_TL_U_VSCALE);
            { const GLint last[4] = { vw - 1, vh - 1, 0, 0 }; glUniform4iv(u_hz_t, 1, last); }
            glBindFramebuffer(GL_FRAMEBUFFER, g_hz_fbo);
            sh_forget(GL_COLOR_ATTACHMENT0, 1);
            glBindTexture(GL_TEXTURE_2D, g_shm_dep);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            glActiveTexture(GL_TEXTURE0 + 1); glBindTexture(GL_TEXTURE_2D, g_hz_tex); glBindSampler(1, 0);
            glActiveTexture(GL_TEXTURE0);
        }
        glUseProgram(g_ao_prog);
        glUniform4fv(u_ao_p, 4, P);
        glUniform4fv(u_ao_v, 2, u + 4 * PSP_TL_U_VSCALE);
        glUniform4f(u_ao_a, (ao == 2 ? 16.0f : ao ? 8.0f : 0.0f) * (g_sh_mode == 3 ? 1.5f : 1.0f), SH_AO_R, !con ? 0.0f : g_sh_mode == 3 ? 20.0f : g_sh_mode == 2 ? 14.0f : 8.0f, SH_CON);
        glUniform4f(u_ao_c, g_rs, (float)vw, (float)vh, half_ ? 1.0f : 0.0f);
        glUniform4f(u_ao_l, L[0], L[1], L[2], 0);
        glUniform4f(u_ao_g, up[0], up[1], up[2], 0);
        glBindFramebuffer(GL_FRAMEBUFFER, g_ao_fbo[0]);
        sh_forget(GL_COLOR_ATTACHMENT0, 1);
        glActiveTexture(GL_TEXTURE0 + 3); glBindTexture(GL_TEXTURE_2D, g_shm_tex); glBindSampler(3, 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, g_shm_dep);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glUseProgram(g_ab_prog);
        for (int k = 0; k < 2; k++) {
            const GLint q[4] = { !k, k, aw, ah };
            glUniform4iv(u_ab_d, 1, q);
            glBindFramebuffer(GL_FRAMEBUFFER, g_ao_fbo[!k]);
            sh_forget(GL_COLOR_ATTACHMENT0, 1);
            glBindTexture(GL_TEXTURE_2D, g_ao_tex[k]);
            glDrawArrays(GL_TRIANGLES, 0, 3);
        }
        n_sh_ao++;
    }

    tm_end(3);
    /* 3: darken what the light does not reach */
    bind_target(t, d);
    glViewport(0, 0, (GLsizei)t->sw, (GLsizei)t->sh);
    glEnable(GL_SCISSOR_TEST);
    glScissor(bx, by, bw, bh);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    glBlendFuncSeparate(GL_DST_COLOR, GL_SRC_ALPHA, GL_ZERO, GL_ONE);   /* what is there x (left + lift) */
    glColorMask(1, 1, 1, 0);
    const shr_prog *q_ = shr_get(n ? g_sh_mode : 0, g_sh_char == 2, ao || con);
    glUseProgram(q_->prog);
    glUniform4fv(q_->sm, 4, sm);
    glUniform4fv(q_->p, 4, P);
    glUniform4fv(q_->v, 2, u + 4 * PSP_TL_U_VSCALE);
    glUniform4f(q_->k, 0.45f, 1.0f / (float)size, (float)(g_sh_mode > 0 ? g_sh_mode : 1), 2.6f / (2.0f * SH_REACH));
    glUniform4fv(q_->w, 4, wide);
    glUniform4fv(q_->r, 3, reach);
    glUniform4f(q_->g, u[4 * PSP_TL_U_FOG], u[4 * PSP_TL_U_FOG + 1], fog ? 1.0f : 0.0f, 0);
    glUniform4f(q_->f, SH_FAR0, SH_FAR1, g_rs, 4.0f * SH_REACH);
    glUniform4f(q_->o, ao ? 0.85f : 0.0f, con ? 1.0f : 0.0f, n ? 1.0f : 0.0f, n && g_sh_char == 2 ? 0.5f : 0.0f);
    glUniform4f(q_->ns, n && g_sh_quick ? (float)SH_NEAR : 0.0f, 0, 0, 0);
    glUniform4f(q_->sl, L[0], L[1], L[2], g_sh_done || !g_sh_mode ? 0.0f : g_sh_sun == 2 ? 0.42f : g_sh_sun ? 0.26f : 0.0f);   /* once a frame; the figures are only marked with real shadows on */
    { const float tk = g_sh_done || !g_sh_mode ? 0.0f : (float)g_sh_tint * 0.01f;
      glUniform4f(q_->tw, g_sh_tw[0], g_sh_tw[1], g_sh_tw[2], tk); glUniform4f(q_->tc, g_sh_tc[0], g_sh_tc[1], g_sh_tc[2], g_sh_wet ? g_sh_wfade : 1.0f);
      if (g_sh_wet) glUniform4f(q_->wl, up[0], up[1], up[2], -sh_dot(up, org) - g_sh_wlevel); else glUniform4f(q_->wl, 0, 0, 0, 1.0f);
      glUniform4f(q_->bk, g_sh_blk_len, g_sh_blk_thick, 16.0f, 0.5f);
      { float dc[12 * 4]; int n = 0;
        if (g_sh_lv_lo > 0.0f && g_dc_axok) for (int i = 0; i < g_dc_n && n < 12; i++, n++) {
            for (int k = 0; k < 3; k++) dc[4 * n + k] = g_dc_ax[3][k] + g_dc_map[i][0] * g_dc_ax[0][k] + g_dc_map[i][1] * g_dc_ax[1][k] + g_dc_map[i][2] * g_dc_ax[2][k];
            dc[4 * n + 3] = 1.0f;
        }
        const float ul = sh_dot(g_dc_ax[1], g_sh_L) < 0.2f ? 0.2f : sh_dot(g_dc_ax[1], g_sh_L);
        float reach = 5.0f + 13.0f * sqrtf(1.0f - (ul > 1.0f ? 1.0f : ul * ul)) / ul; if (reach > 24.0f) reach = 24.0f;
#ifndef __ANDROID__
        if (getenv("DCSET")) { n = 1; sscanf(getenv("DCSET"), "%f,%f,%f", &dc[0], &dc[1], &dc[2]); }
#endif
        if (n) glUniform4fv(q_->dc, n, dc);
        glUniform4f(q_->lv, g_sh_lv_lo, g_sh_lv_hi, (float)n, reach);
        glUniform4f(q_->upv, g_dc_ax[1][0], g_dc_ax[1][1], g_dc_ax[1][2], 0.0f);
        { static uint32_t said; if (n && !(said++ % 3600u)) fprintf(stderr, "gl: shadows keep to their level: %d places where somebody stands, reach %.1f\n", n, reach); } }
      { static int said; if (g_sh_wet && said != g_sh_wet) { said = g_sh_wet; fprintf(stderr, "gl: water level: camera is %.1f above the map's origin along up\n", -sh_dot(up, org)); } } }
    glUniform4f(q_->su, up[0], up[1], up[2], g_sh_done || !g_sh_mode ? 0.0f : (float)g_sh_lit * 0.01f);
    {   /* cloud shadows: once a frame */
        float show = 0.0f;
        g_rf_want = g_sh_cloud && (g_sa_clouds || g_sc_on) && g_sh_mode;
        if (g_sh_cloud && (g_sa_clouds || g_sc_on) && g_sh_mode && !g_sh_done) {
            float lx[3], lz[3];   /* the map's level axes: square to up */
            for (int k = 0; k < 3; k++) { lx[k] = ax[k] - up[k] * sh_dot(ax, up); }
            if (sh_norm(lx)) {
                sh_cross(lx, up, lz);
                show = cl_frame(lx, lz);
                if (show > 0.004f && !g_cl_tex) cl_texture();
                struct timespec ts;
                clock_gettime(CLOCK_MONOTONIC, &ts);
                const float by = (float)fmod((double)ts.tv_sec + (double)ts.tv_nsec * 1e-9, CL_PERIOD) * (float)(CL_TILE / CL_PERIOD);   /* PSU: u falls, v rises */
                glUniform4f(q_->ca, lx[0], lx[1], lx[2], -by - sh_dot(lx, org));
                glUniform4f(q_->cb, lz[0], lz[1], lz[2], by - sh_dot(lz, org));
            }
        }
        show *= g_rf_open;   /* under a roof (a cave of an open field) no cloud is overhead */
        glUniform4f(q_->cc, g_cl_tex && show > 0.004f ? show * (g_sh_cloud == 2 ? 1.0f : 0.6f) : 0.0f, 1.0f / CL_TILE, 2200.0f, 3200.0f);   /* strong: as PSU */
        glActiveTexture(GL_TEXTURE0 + 7); glBindTexture(GL_TEXTURE_2D, g_cl_tex); glBindSampler(7, 0);
    }
    glActiveTexture(GL_TEXTURE0 + 6); glBindTexture(GL_TEXTURE_2D, n ? g_near_tex : 0); glBindSampler(6, 0);
    glActiveTexture(GL_TEXTURE0 + 4); glBindTexture(GL_TEXTURE_2D, ao || con ? g_ao_tex[0] : 0); glBindSampler(4, 0);
    glActiveTexture(GL_TEXTURE0 + 3); glBindTexture(GL_TEXTURE_2D, g_shm_tex); glBindSampler(3, 0);
    glActiveTexture(GL_TEXTURE0 + 1); glBindTexture(GL_TEXTURE_2D, g_sh_tex); glBindSampler(1, 0);
    glActiveTexture(GL_TEXTURE0 + 5); glBindTexture(GL_TEXTURE_2D, g_sh_tex); glBindSampler(5, g_sh_raw);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, g_shm_dep); glBindSampler(0, 0);
    glBindVertexArray(g_xvao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    tm_end(4); g_tm_live = 0;
    pl_draw(P, u);
    glDisable(GL_SCISSOR_TEST);
    glActiveTexture(GL_TEXTURE0 + 1); glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0 + 3); glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0 + 4); glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0 + 5); glBindTexture(GL_TEXTURE_2D, 0); glBindSampler(5, 0);
    glActiveTexture(GL_TEXTURE0 + 6); glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0 + 7); glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, 0);
    glDisable(GL_BLEND);

    if (!n) return 1;
    n_sh_frames++; n_sh_casts += (uint64_t)n;
    if (n_sh_frames <= 3 || n_sh_frames % 1800 == 0) {
        /* what the game lights the first character with, to compare with the heading chosen above */
        const int bits = g_sh_bits;
        fprintf(stderr, "gl: shadows frame %llu: %d casters (%u triangles, %d cut-out), %d map axes (best %u), up %.2f %.2f %.2f, light %.2f %.2f %.2f (%s), game lights %08X: %s %.2f %.2f %.2f colour %.2f %.2f %.2f\n",
                (unsigned long long)n_sh_frames, n, (g_sh_ni + g_sh_nia) / 3, g_sh_nseg, g_shv_n, v ? v->n : 0u, up[0], up[1], up[2], L[0], L[1], L[2], g_sh_src ? (g_ar_ok ? "area" : "area, not found yet") : "fixed", (unsigned)bits,
                g_sh_gok ? "strongest" : "none", g_sh_gl[0], g_sh_gl[1], g_sh_gl[2], g_sh_gd[0], g_sh_gd[1], g_sh_gd[2]);
    }
    return 1;
}

static int sh_pass(const psp_gpu_state *decal, const float *u) {
    /* Only where to draw is wanted. The decal's own texture must not be looked up: a pass that waited runs when the
       GE registers already describe another texture, and that one would be decoded into a buffer of the decal's size. */
    psp_gpu_state plain = *decal;
    plain.tex = 0;
    const psp_gpu_state *st = &plain;
    depth_entry *d;
    GLuint tex;
    float uvs[2];
    g_tex_self = 0;
    rt_entry *t = draw_target(st, &d, &tex, uvs);
    if (t && !g_sh_t) g_sh_t = t;   /* nobody in the list yet: those who come later belong to this picture, too */
    if (!t || !sh_apply(t, d, u, st->fog)) return 0;
    if (g_sh_done++) n_sh_late++;
    g_sh_top = 0;
    g_sh_n0 = g_sh_n; g_sh_nseg0 = g_sh_nseg; g_sh_nrun0 = g_sh_nrun;
    return 1;
}
/* The game draws figure, decal, figure, decal. A pass for each decal costs a whole map and a whole screen every
   time; so the ones after the first wait, and are done together when the status display begins. */
static psp_gpu_state g_sh_wst;
static float g_sh_wu[PSP_TL_NU * 4];
static uint64_t g_sh_wframe;
static void sh_late(const psp_gpu_state *st) {
    /* no round shadow in this picture, but there was one a moment ago: the pass runs here, as the status display begins */
    if (g_sh_wframe != frame_no() && !g_sh_done && (g_sh_mode || g_sh_ao || g_sh_con) && g_sh_mframe == frame_no() &&
        frame_no() - g_sh_wframe <= 90u && st->fb_addr == g_sh_mst.fb_addr) {
        if (sh_pass(&g_sh_mst, g_sh_mu) && !n_sh_gap++) fprintf(stderr, "gl: shadows: a picture without a round shadow, pass run at the status display\n");
        return;
    }
    if (g_sh_wframe != frame_no()) return;   /* the next picture already: too late for this one */
    if (g_sh_done) g_sh_top = 1;
    if (!g_sh_wait || st->fb_addr != g_sh_wst.fb_addr) return;
    g_sh_wait = 0;
    if (g_sh_mode && g_sh_n > g_sh_n0 && g_sh_done < 4) sh_pass(&g_sh_wst, g_sh_wu);
}

/* A round decal arrived. 1: do not draw it. */
static int sh_decal(const psp_gpu_state *st, const psp_gpu_tl *tl) {
    tl_flush();
    if (!g_sh_ok) return 0;   /* this GPU cannot do real shadows at all */
    if (g_sh_mode) n_sh_hidden++;
    if (g_dc_nraw < 16 && tl->nidx == 6) {
        const uint32_t base = (uint32_t)tl->i[4 * PSP_TL_I_LAYOUT0 + 1], stride = (uint32_t)tl->i[4 * PSP_TL_I_LAYOUT0];
        float m[12], a[3], b[3];
        sh_model(tl->u, m);
        if (base + (tl->idx[1] + 1) * stride <= tl->vbytes && base + (tl->idx[2] + 1) * stride <= tl->vbytes) {
            sh_pose(tl->vdata + base + tl->idx[1] * stride, (const GLint *)tl->i, m, a);
            sh_pose(tl->vdata + base + tl->idx[2] * stride, (const GLint *)tl->i, m, b);
            for (int k = 0; k < 3; k++) g_dc_raw[g_dc_nraw][k] = 0.5f * (a[k] + b[k]);
            g_dc_nraw++;
        }
    }
    if (g_sh_obj && g_gr_n[0] < 16 && tl->nidx == 6) {
        const uint32_t base = (uint32_t)tl->i[4 * PSP_TL_I_LAYOUT0 + 1], stride = (uint32_t)tl->i[4 * PSP_TL_I_LAYOUT0];
        float m[12], a[3], b[3];
        sh_model(tl->u, m);
        if (base + (tl->idx[1] + 1) * stride <= tl->vbytes && base + (tl->idx[2] + 1) * stride <= tl->vbytes) {
            sh_pose(tl->vdata + base + tl->idx[1] * stride, (const GLint *)tl->i, m, a);   /* two opposite corners */
            sh_pose(tl->vdata + base + tl->idx[2] * stride, (const GLint *)tl->i, m, b);
            g_gr[0][g_gr_n[0]++] = 0.5f * (sh_dot(g_sh_up, a) + sh_dot(g_sh_up, b));
        }
    }
    g_sh_wframe = frame_no();
    if (((g_sh_mode && g_sh_n > g_sh_n0) || (!g_sh_done && (g_sh_ao || g_sh_con))) && g_sh_done < 4) {
        if (!g_sh_done || g_sh_eager) sh_pass(st, tl->u);
    }
    if (g_sh_mode && g_sh_done && !g_sh_eager) {
        g_sh_wst = *st; memcpy(g_sh_wu, tl->u, sizeof g_sh_wu); g_sh_wait = 1;
    }
    return g_sh_mode != 0;   /* ambient occlusion alone keeps the round ones */
}

/* the same decal by way of the CPU path */
static int sh_is_decal_cpu(const psp_gpu_state *st, int nverts) {
    if (g_sh_mode && !g_ip && g_sh_ok > 0 && sh_is_round(st)) return 1;
    return g_sh_mode && !g_ip && g_sh_ok && !st->through && !st->clear && st->tex && st->tex_w == 32 && st->tex_h == 32 &&
           st->tex_psm == 4 && st->blend && st->beq == 2 && st->bsrc == 2 && st->bdst >= 10 &&
           (st->fixb & 0xFFFFFFu) == 0xFFFFFFu && st->ztest && !st->zwrite && nverts <= 18;
}
