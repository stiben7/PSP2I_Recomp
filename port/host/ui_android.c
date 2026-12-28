/* Android in-game UI: a settings panel that slides in from the left, a floating settings button
   and a performance overlay, drawn with OpenGL ES at the screen's own resolution.

   Look: Phantasy Star Portable 2 Infinity's menus -- near-black panels, grey rows, white text and
   a red accent. Text is the system's Roboto, drawn from a signed-distance-field atlas so it stays
   sharp at every size.

   Threads: ui_frame and ui_touch run on the game thread (input, settings); ui_draw runs on the
   render thread and only reads that state. GL is touched in ui_draw alone. */
#include "hitch.h"
#include "compose.h"
#include "ui_android.h"
#include "texpack.h"
#include "movie_hd.h"
#include "font_hd.h"

#include "framerate.h"
#include "gl_ge.h"
#include "gl_load.h"
#include "perf_android.h"

#include <psprecomp/dispatch.h>
#include <psprecomp/hle.h>

#include <SDL3/SDL.h>

#include <math.h>
#include <stdlib.h>
#include "cheats.h"
#include "mods.h"
#include "target_lock.h"
#include "eyepatch.h"
#include "race_mod.h"
extern int g_r3_lock;   /* sdl_main.c: R3 sends L */
#include <string.h>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "third_party/stb_truetype.h"

#define GL_R8_ 0x8229
#define GL_SRC_ALPHA_ 0x0302
#define GL_ONE_MINUS_SRC_ALPHA_ 0x0303

/* ------------------------------------------------------------------ settings */

static struct {
    int aa, aniso, texf, drawd, step_fixed, pin, gpuv, theme;   /* theme: 0 Infinity, 1 Classic */
    int osd, osd_size, osd_alpha;     /* osd: 0 off, 1 compact, 2 full */
    float osd_x, osd_y;               /* top left, 0..1 of the window */
    int cog, cog_size, cog_alpha;     /* cog: 0 off, 1 auto (hidden with a gamepad), 2 on */
    float cog_x, cog_y;               /* centre, 0..1 */
    int touch_mode;                   /* 0 off, 1 auto (hidden with a gamepad), 2 on */
    int touch_full;                   /* on-screen buttons: 0 the PSP's, 1 full (second stick, L2, R2, L3, R3) */
    int combo;                        /* Select + Start opens the panel */
    int lock_toggle;                  /* L target lock: 0 hold (the game's way), 1 press to lock, press again to unlock */
    int r3_lock;                      /* R3: 0 free, 1 a second L (lock-on); g_r3_lock in sdl_main.c */
    int dump, hdui;                   /* dump new textures; HD UI (menus, icons, text) */
    int shadows;                      /* 0 off (the game's round ones), 1 low, 2 high */
    int char_light;                   /* 0 off, 1 soft, 2 full */
    int refl;                         /* reflections: 0 off, 1 low, 2 medium, 3 high */
    int glow;                         /* strength in percent, 0 off */
    int color_filter;                 /* 0 off, 1 Natural, 2 Enhanced, 3 PSU less, 4 PSU accurate */
    int rounding;                             /* models rounded on the GPU */
    int sun;                                  /* sun shading on the areas: 0 off, 1 gentle, 2 strong */
    int curtain;                              /* dark curtain: 0 as the game, 1 removed */
    int lift;                                 /* lift dark areas: 0 off, 1 gentle, 2 strong */
    int roomlt;                               /* room lights: the room's own light pass strengthened: 0 off, 1 gentle (x2), 2 strong (x3) */
    int photon;                               /* weapon photon light on the ground: 0 off, 1 on */
    int cloud;                                /* cloud shadows on the ground: 0 off, 1 gentle, 2 strong */
    int sh_obj, sh_con, ao, sh_src;           /* object shadows, contact shadows; ambient occlusion 0 to 2 */
    int movies_hd;                    /* HD movie replacement (off: the original movies) */
    int models;                       /* character models: 0 simple (the game), 1 detailed (the salon's) */
    int npcm;                         /* NPC models: 0 simple, 1 detailed (the story NPCs' larger _0 models) */
    int enm;                          /* Enemy models: 0 simple, 1 detailed (PSU's meshes, from enemy_models/enemies.p2ov) */
    int etex;                         /* Textures, one below the engine's: -1 very low (the PSP's), 0 low (the old pack), 1 medium (SeedVR2), 2 high (ChatGPT) */
    int hair_shine;                   /* band of light on hair, percent, 0 off; starts at 50 (below) */
    int armor_glow;                   /* armor lines in the Glow effect, percent: 50 as before this slider, 0 none, 100 double */
    int face_shading;                 /* deeper painted shading + shape shading on faces, percent, 0 off; starts at 80 */
    int eyepatch;                     /* Deuman eyepatch over the player's own ears: 0 off, 1-16 the style */
    int lock_strafe;                  /* locked on: 1 side-step (the game's way), 0 run freely */
    int dpad_pal;                     /* direction keys in play: 0 camera (the game's way), 1 Up/Down step the weapon palette */
} C = { 0, 1, 0, 0, 1, 1, 1, 1, 0, 100, 80, 0.012f, 0.02f, 2, 100, 70, 0.955f, 0.09f, 1, 1, 0, 1, .hair_shine = 50, .face_shading = 80, .armor_glow = 50, .lock_strafe = 1 };

static menu_state *M;

static const char *const SHADOW_N[] = { "Off", "Low", "High" };
static const char *const AA_N[] = { "Off", "FXAA" };
static const int ANISO_V[] = { 1, 2, 4, 8, 16 };
static const char *const ANISO_N[] = { "Off", "2x", "4x", "8x", "16x" };
static const char *const TEXF_N[] = { "Game", "Smooth", "Sharp" };
static const char *const DRAWD_N[] = { "Normal", "Far" };
static const char *const MODELS_N[] = { "Simple", "Detailed" };
static const char *const ETEX_N[] = { "Very Low", "Low", "Medium", "High" };
static const char *const SCALE_N[] = { "Native (272p)", "720p", "1080p", "1440p" };
static const char *const FPS_N[] = { "30", "60" };
static const char *const STEP_N[] = { "Adaptive", "Fixed" };
static const char *const ONOFF_N[] = { "Off", "On" };
static const char *const OSD_N[] = { "Off", "Compact", "Full" };
static const char *const MODE_N[] = { "Off", "Auto", "On" };

static int idx_of(const int *v, int n, int x) { for (int i = 0; i < n; i++) if (v[i] == x) return i; return 0; }

static const char *val(const char *line, const char *key) {
    const size_t n = strlen(key);
    return !strncmp(line, key, n) && line[n] == '=' ? line + n + 1 : NULL;
}

int ui_ini_line(const char *l) {
    const char *v;
    if (cheats_ini_line(l) || mods_ini_line(l)) return 1;
    if ((v = val(l, "anti_aliasing"))) C.aa = !strncmp(v, "fxaa", 4);
    else if ((v = val(l, "shadows"))) C.shadows = !strncmp(v, "high", 4) ? 3 : !strncmp(v, "medium", 6) ? 2 : !strncmp(v, "low", 3) ? 1 : 0;
    else if ((v = val(l, "object_shadows"))) C.sh_obj = !strncmp(v, "on", 2);
    else if ((v = val(l, "character_lighting"))) C.char_light = !strncmp(v, "psu", 3) ? 3 : !strncmp(v, "full", 4) ? 2 : !strncmp(v, "soft", 4) ? 1 : 0;
    else if ((v = val(l, "reflections"))) C.refl = !strncmp(v, "high", 4) ? 3 : !strncmp(v, "medium", 6) ? 2 : !strncmp(v, "low", 3) ? 1 : 0;
    else if ((v = val(l, "contact_shadows"))) C.sh_con = !strncmp(v, "on", 2);
    else if ((v = val(l, "rounding"))) C.rounding = !strncmp(v, "on", 2);
    else if ((v = val(l, "round_max"))) gl_ge_set_rounding_tune((float)atof(v), 0.0f, -1.0f);
    else if ((v = val(l, "round_px"))) gl_ge_set_rounding_tune(0.0f, (float)atof(v), -1.0f);
    else if ((v = val(l, "round_alpha"))) gl_ge_set_rounding_tune(0.0f, 0.0f, (float)atof(v));
    else if ((v = val(l, "line_glow"))) gl_ge_set_line_glow((float)atof(v));   /* debug: armor line glow strength, 1 = default */
    else if ((v = val(l, "dark_curtain"))) C.curtain = !strncmp(v, "off", 3);
    else if ((v = val(l, "dark_lift"))) C.lift = !strncmp(v, "strong", 6) ? 2 : !strncmp(v, "gentle", 6) ? 1 : 0;
    else if ((v = val(l, "room_lights"))) C.roomlt = !strncmp(v, "strong", 6) ? 2 : !strncmp(v, "gentle", 6) ? 1 : 0;
    else if ((v = val(l, "cloud_shadows"))) C.cloud = !strncmp(v, "strong", 6) ? 2 : !strncmp(v, "gentle", 6) ? 1 : 0;
    else if ((v = val(l, "sun_shading"))) C.sun = !strncmp(v, "strong", 6) ? 2 : !strncmp(v, "gentle", 6) ? 1 : 0;
    else if ((v = val(l, "shadow_light"))) C.sh_src = !strncmp(v, "area", 4) || !strncmp(v, "game", 4);
    else if ((v = val(l, "ambient_occlusion"))) C.ao = !strncmp(v, "high", 4) ? 2 : !strncmp(v, "low", 3) ? 1 : 0;
    else if ((v = val(l, "glow"))) C.glow = atoi(v);
    else if ((v = val(l, "debug_glow"))) gl_ge_debug_glow(v);
    else if ((v = val(l, "debug_merge"))) gl_ge_debug_merge(v);
    else if ((v = val(l, "debug_hold"))) framerate_debug_hold(v);
    else if ((v = val(l, "debug_photon"))) gl_ge_debug_photon(v);
    else if ((v = val(l, "photon_light"))) C.photon = !strncmp(v, "on", 2);
    else if ((v = val(l, "debug_level"))) gl_ge_debug_level(v);
    else if ((v = val(l, "debug_block"))) gl_ge_debug_block(v);
    else if ((v = val(l, "debug_sun_reload"))) gl_ge_sun_load(NULL);
    else if ((v = val(l, "debug_water"))) gl_ge_debug_water(v);
    else if ((v = val(l, "debug_tint"))) gl_ge_debug_tint(v);
    else if ((v = val(l, "debug_sunlit"))) gl_ge_debug_sunlit(atoi(v));
    else if ((v = val(l, "debug_lift"))) gl_ge_debug_lift(atoi(v));
    else if ((v = val(l, "debug_sun"))) { float a = 0, e = 0; gl_ge_debug_sun(sscanf(v, "%f,%f", &a, &e) == 2, a, e); }
    else if ((v = val(l, "debug_leaf"))) { float a = 0, e = 0; if (sscanf(v, "%f,%f", &a, &e) == 2) gl_ge_debug_leaf(a, e); }
    else if ((v = val(l, "debug_boss"))) { extern void compose_debug_boss(int on); compose_debug_boss(!strncmp(v, "on", 2)); }
    else if ((v = val(l, "debug_band"))) gl_ge_debug_band(!strncmp(v, "off", 3) ? 2 : !strncmp(v, "log", 3) ? 1 : 0);
    else if ((v = val(l, "debug_fog"))) gl_ge_debug_fog(!strncmp(v, "off", 3));
    else if ((v = val(l, "hair_shine"))) C.hair_shine = atoi(v);
    else if ((v = val(l, "face_shading"))) C.face_shading = atoi(v);
    else if ((v = val(l, "armor_glow"))) C.armor_glow = atoi(v);
    else if ((v = val(l, "eyepatch"))) C.eyepatch = atoi(v);
    else if ((v = val(l, "color_filter"))) C.color_filter = !strncmp(v, "natural", 7) ? 1 : !strncmp(v, "enhanced", 8) ? 2 : !strncmp(v, "psu_less", 8) ? 3 : !strncmp(v, "psu", 3) ? 4 : 0;
    else if ((v = val(l, "anisotropy"))) C.aniso = atoi(v) < 1 ? 1 : atoi(v);
    else if ((v = val(l, "texture_filter"))) C.texf = !strncmp(v, "smooth", 6) ? 1 : !strncmp(v, "sharp", 5) ? 2 : 0;
    else if ((v = val(l, "draw_distance"))) C.drawd = !strncmp(v, "far", 3);
    else if ((v = val(l, "enemy_models"))) { C.enm = !strncmp(v, "detailed", 8); g_enemy_models_detailed = C.enm; }
    else if ((v = val(l, "npc_models"))) { C.npcm = !strncmp(v, "detailed", 8); g_npc_models_detailed = C.npcm; }
    else if ((v = val(l, "textures"))) { C.etex = !strncmp(v, "high", 4) ? 2 : !strncmp(v, "medium", 6) ? 1 : !strncmp(v, "very_low", 8) ? -1 : 0; texpack_set_textures(C.etex + 1); }
    else if ((v = val(l, "enemy_textures"))) { C.etex = !strncmp(v, "high", 4) ? 2 : !strncmp(v, "medium", 6) ? 1 : 0; texpack_set_textures(C.etex + 1); }   /* the older key */
    else if ((v = val(l, "character_models"))) { C.models = !strncmp(v, "detailed", 8); g_char_models_detailed = C.models; }
    else if ((v = val(l, "frame_step"))) C.step_fixed = strncmp(v, "adaptive", 8) != 0;
    else if ((v = val(l, "ui_theme"))) C.theme = !strncmp(v, "classic", 7);
    else if ((v = val(l, "gpu_vertex"))) C.gpuv = strncmp(v, "off", 3) != 0;
    else if ((v = val(l, "texture_dump"))) C.dump = strncmp(v, "on", 2) == 0;
    else if ((v = val(l, "hd_ui"))) C.hdui = strncmp(v, "off", 3) != 0;
    else if ((v = val(l, "hd_movies"))) C.movies_hd = !strncmp(v, "on", 2);
    else if ((v = val(l, "pin_threads"))) C.pin = strncmp(v, "off", 3) != 0;
    else if ((v = val(l, "overlay"))) C.osd = !strncmp(v, "full", 4) ? 2 : !strncmp(v, "off", 3) ? 0 : 1;
    else if ((v = val(l, "overlay_size"))) C.osd_size = atoi(v);
    else if ((v = val(l, "overlay_opacity"))) C.osd_alpha = atoi(v);
    else if ((v = val(l, "overlay_pos"))) sscanf(v, "%f,%f", &C.osd_x, &C.osd_y);
    else if ((v = val(l, "settings_button"))) C.cog = !strncmp(v, "off", 3) ? 0 : !strncmp(v, "auto", 4) ? 1 : 2;
    else if ((v = val(l, "settings_button_size"))) C.cog_size = atoi(v);
    else if ((v = val(l, "settings_button_opacity"))) C.cog_alpha = atoi(v);
    else if ((v = val(l, "settings_button_pos"))) sscanf(v, "%f,%f", &C.cog_x, &C.cog_y);
    else if ((v = val(l, "touch_layout"))) C.touch_full = !strncmp(v, "full", 4);
    else if ((v = val(l, "touch_controls"))) C.touch_mode = !strncmp(v, "off", 3) ? 0 : !strncmp(v, "on", 2) ? 2 : 1;
    else if ((v = val(l, "touch"))) { if (!strncmp(v, "off", 3)) C.touch_mode = 0; }   /* the older key */
    else if ((v = val(l, "menu_combo"))) C.combo = strncmp(v, "off", 3) != 0;
    else if ((v = val(l, "dpad_in_play"))) { C.dpad_pal = !strncmp(v, "palette", 7); target_lock_set_dpad(C.dpad_pal); }
    else if ((v = val(l, "lock_strafe"))) { C.lock_strafe = strncmp(v, "off", 3) != 0; target_lock_set_strafe(C.lock_strafe); }
    else if ((v = val(l, "r3_button"))) { C.r3_lock = !strncmp(v, "lock", 4); g_r3_lock = C.r3_lock; }
    else if ((v = val(l, "target_lock"))) { C.lock_toggle = !strncmp(v, "toggle", 6); target_lock_set_toggle(C.lock_toggle); }
    else return 0;
    return 1;
}

static const char *const OWNED[] = { "shadows=", "object_shadows=", "character_lighting=", "reflections=", "contact_shadows=", "shadow_light=", "sun_shading=", "cloud_shadows=", "photon_light=", "room_lights=", "dark_lift=", "dark_curtain=", "enemy_models=", "eyepatch=", "rounding=", "ambient_occlusion=", "glow=", "hair_shine=", "armor_glow=", "face_shading=", "color_filter=", "anti_aliasing=", "anisotropy=", "texture_filter=", "draw_distance=", "character_models=", "textures=", "enemy_textures=", "npc_models=", "frame_step=",
                                     "pin_threads=", "gpu_vertex=", "ui_theme=", "texture_dump=", "hd_ui=", "game_font=", "hd_movies=", "overlay=", "overlay_size=", "overlay_opacity=", "overlay_pos=",
                                     "settings_button=", "settings_button_size=", "settings_button_opacity=",
                                     "settings_button_pos=", "touch_controls=", "menu_combo=", "touch=", "target_lock=", "r3_button=", "lock_strafe=", "dpad_in_play=" };
int ui_ini_owns(const char *line) {
    if (cheats_ini_owns(line) || mods_ini_owns(line)) return 1;
    for (size_t k = 0; k < sizeof OWNED / sizeof OWNED[0]; k++) if (!strncmp(line, OWNED[k], strlen(OWNED[k]))) return 1;
    return 0;
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

void ui_ini_write(FILE *f) {
    fprintf(f, "anti_aliasing=%s\nanisotropy=%d\ntexture_filter=%s\ndraw_distance=%s\nframe_step=%s\npin_threads=%s\n",
            C.aa ? "fxaa" : "off", C.aniso, C.texf == 1 ? "smooth" : C.texf == 2 ? "sharp" : "game",
            C.drawd ? "far" : "normal", C.step_fixed ? "fixed" : "adaptive", C.pin ? "on" : "off");
    fprintf(f, "shadows=%s\n", C.shadows == 3 ? "high" : C.shadows == 2 ? "medium" : C.shadows ? "low" : "off");
    fprintf(f, "character_lighting=%s\n", C.char_light == 3 ? "psu" : C.char_light == 2 ? "full" : C.char_light ? "soft" : "off");
    fprintf(f, "reflections=%s\n", C.refl == 3 ? "high" : C.refl == 2 ? "medium" : C.refl ? "low" : "off");
    fprintf(f, "object_shadows=%s\ncontact_shadows=%s\nambient_occlusion=%s\n", C.sh_obj ? "on" : "off", C.sh_con ? "on" : "off",
            C.ao == 2 ? "high" : C.ao ? "low" : "off");
    fprintf(f, "shadow_light=%s\n", C.sh_src ? "area" : "fixed");
    fprintf(f, "rounding=%s\n", C.rounding ? "on" : "off");
    fprintf(f, "sun_shading=%s\n", C.sun == 2 ? "strong" : C.sun ? "gentle" : "off");
    fprintf(f, "dark_curtain=%s\n", C.curtain ? "off" : "game");
    fprintf(f, "dark_lift=%s\n", C.lift == 2 ? "strong" : C.lift ? "gentle" : "off");
    fprintf(f, "room_lights=%s\n", C.roomlt == 2 ? "strong" : C.roomlt ? "gentle" : "off");
    fprintf(f, "cloud_shadows=%s\n", C.cloud == 2 ? "strong" : C.cloud ? "gentle" : "off");
    fprintf(f, "photon_light=%s\n", C.photon ? "on" : "off");
    fprintf(f, "glow=%d\n", C.glow);
    fprintf(f, "hair_shine=%d\n", C.hair_shine);
    fprintf(f, "face_shading=%d\n", C.face_shading);
    fprintf(f, "armor_glow=%d\n", C.armor_glow);
    fprintf(f, "color_filter=%s\n", C.color_filter == 4 ? "psu" : C.color_filter == 3 ? "psu_less" : C.color_filter == 2 ? "enhanced" : C.color_filter == 1 ? "natural" : "off");
    fprintf(f, "character_models=%s\n", C.models ? "detailed" : "simple");
    fprintf(f, "npc_models=%s\n", C.npcm ? "detailed" : "simple");
    fprintf(f, "enemy_models=%s\n", C.enm ? "detailed" : "simple");
    fprintf(f, "textures=%s\n", C.etex == 2 ? "high" : C.etex == 1 ? "medium" : C.etex < 0 ? "very_low" : "low");
    fprintf(f, "gpu_vertex=%s\nui_theme=%s\ntexture_dump=%s\nhd_ui=%s\n", C.gpuv ? "on" : "off", C.theme ? "classic" : "infinity", C.dump ? "on" : "off", C.hdui ? "on" : "off");
    fprintf(f, "hd_movies=%s\n", C.movies_hd ? "on" : "off");
    fprintf(f, "overlay=%s\noverlay_size=%d\noverlay_opacity=%d\noverlay_pos=%.4f,%.4f\n",
            C.osd == 2 ? "full" : C.osd ? "compact" : "off", C.osd_size, C.osd_alpha, (double)C.osd_x, (double)C.osd_y);
    fprintf(f, "settings_button=%s\nsettings_button_size=%d\nsettings_button_opacity=%d\nsettings_button_pos=%.4f,%.4f\n",
            C.cog == 0 ? "off" : C.cog == 1 ? "auto" : "on", C.cog_size, C.cog_alpha,
            (double)C.cog_x, (double)C.cog_y);
    fprintf(f, "touch_layout=%s\n", C.touch_full ? "full" : "psp");
    fprintf(f, "touch_controls=%s\nmenu_combo=%s\n", C.touch_mode == 0 ? "off" : C.touch_mode == 1 ? "auto" : "on",
            C.combo ? "on" : "off");
    fprintf(f, "target_lock=%s\nr3_button=%s\nlock_strafe=%s\ndpad_in_play=%s\n", C.lock_toggle ? "toggle" : "hold", C.r3_lock ? "lock_on" : "free", C.lock_strafe ? "on" : "off", C.dpad_pal ? "palette" : "camera");
    cheats_ini_write(f);
    mods_ini_write(f);
}

void ui_apply_all(void) {
    C.osd_size = clampi(C.osd_size, 50, 200);
    C.osd_alpha = clampi(C.osd_alpha, 20, 100);
    C.cog_size = clampi(C.cog_size, 60, 160);
    C.cog_alpha = clampi(C.cog_alpha, 20, 100);
    C.osd_x = clampf(C.osd_x, 0, 0.95f); C.osd_y = clampf(C.osd_y, 0, 0.95f);
    C.cog_x = clampf(C.cog_x, 0.02f, 0.98f); C.cog_y = clampf(C.cog_y, 0.03f, 0.97f);
    gl_ge_set_fxaa(C.aa);
    gl_ge_set_shadows(C.shadows);
    gl_ge_set_char_light(C.char_light);
    gl_ge_set_reflections(C.refl);
    gl_ge_set_shadow_extras(C.sh_obj, C.sh_con, C.ao);
    gl_ge_set_shadow_light(C.sh_src);
    gl_ge_set_sun_shading(C.sun);
    gl_ge_set_cloud_shadows(C.cloud);
    gl_ge_set_photon_light(C.photon);
    gl_ge_set_room_lights(C.roomlt);
    gl_ge_set_dark_lift(C.lift);
    gl_ge_set_curtain(C.curtain);
    gl_ge_set_rounding(C.rounding);
    C.glow = clampi(C.glow, 0, 100);
    gl_ge_set_glow(C.glow);
    C.hair_shine = clampi(C.hair_shine, 0, 100);
    gl_ge_set_hair_shine(C.hair_shine);
    C.face_shading = clampi(C.face_shading, 0, 100);
    gl_ge_set_face_shading(C.face_shading);
    C.armor_glow = clampi(C.armor_glow, 0, 100);
    gl_ge_set_line_glow((float)C.armor_glow / 50.0f);
    gl_ge_set_color_filter(C.color_filter);
    gl_ge_set_aniso(C.aniso);
    gl_ge_set_tex_filter(C.texf);
    framerate_set_fixed_step(C.step_fixed);
    perf_set_pinning(C.pin);
}
/* debug: a file named set_now in the data folder holds settings lines (as in psp2i.ini); they are applied at once,
   without saving, so screenshots can be taken at each setting with no input */
void ui_set_now(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[512];
    int tex = 0;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, "textures=", 9) || !strncmp(line, "hd_ui=", 6)) tex = 1;
        if (ui_ini_line(line)) fprintf(stderr, "set_now: %s\n", line);
    }
    fclose(f);
    ui_apply_all();
    texpack_set_hdui(C.hdui); font_hd_set(C.hdui); gl_ge_textures_changed();
    char_models_patch();
    if (tex) { extern void gl_ge_reload_pack(void); gl_ge_reload_pack(); }
}
int ui_gpu_vertex(void) { return C.gpuv; }
int ui_texture_dump(void) { return C.dump; }
int ui_hd_ui(void) { return C.hdui; }
int ui_hd_movies(void) { return C.movies_hd; }

void ui_init(menu_state *m) {
    M = m;
    if (M->fps > 60) M->fps = 60;
    ui_apply_all();
}

/* ------------------------------------------------------------------ the settings list */

enum { T_GRAPHICS, T_PERF, T_CONTROLS, T_UI, T_AUDIO, T_SAVES, T_CHEATS, T_MODS, T_N };
static const char *const TAB_N[T_N] = { "GRAPHICS", "PERFORMANCE", "CONTROLS", "INTERFACE", "AUDIO", "SAVES", "CHEATS", "MODS" };

enum { K_CHOICE, K_SLIDER, K_ACTION };
enum { I_SCALE, I_AA, I_SHADOW, I_SH_OBJ, I_SH_CON, I_SH_SRC, I_AO, I_CHAR, I_REFL, I_HAIR, I_FACE, I_EYEP, I_GLOW, I_ANISO, I_TEXF, I_DRAWD, I_HDUI, I_MOVIE, I_DUMP,
       I_THEME, I_FPS, I_STEP, I_PIN, I_GPUV, I_OSD, I_OSD_SIZE, I_OSD_ALPHA, I_OSD_RESET,
       I_TOUCH, I_TOUCH_FULL, I_TOUCH_ALPHA, I_TOUCH_COLOR, I_SWAP, I_RS_ON, I_RS_SPEED, I_LOCK, I_STRAFE, I_DPAD, I_R3, I_COG, I_COG_SIZE, I_COMBO,
       I_VOL_MASTER, I_VOL_MUSIC, I_VOL_SFX, I_MODELS, I_ETEX, I_NPCM, I_SAVE_IMPORT, I_SAVE_KEYS, I_TEX_INSTALL, I_CFILTER, I_SUN, I_ROUND, I_CLOUD, I_ENM, I_ROOMLT, I_LIFT, I_CURTAIN, I_AGLOW, I_PHOTON };

typedef struct { int id, kind; const char *label, *hint; int lo, hi, step; } item;

static const item TAB0[] = {
    { I_SCALE, K_CHOICE, "Render resolution", "Sharper 3D. Applies the next time the game starts", 0, 0, 0 },
    { I_AA, K_CHOICE, "Anti-aliasing", "FXAA smooths jagged edges", 0, 0, 0 },
    { I_SHADOW, K_CHOICE, "Real shadows", "Experimental. Off: the game's round shadows", 0, 0, 0 },
    { I_SH_OBJ, K_CHOICE, "Object shadows", "Trees, plants and furniture. Needs Real shadows", 0, 0, 0 },
    { I_SH_CON, K_CHOICE, "Contact shadows", "Small shadows where things touch. Needs Real shadows", 0, 0, 0 },
    { I_SH_SRC, K_CHOICE, "Shadow light", "Fixed: one direction everywhere. Area light (experimental): found from each map's own painted light. Needs Real shadows", 0, 0, 0 },
    { I_ROUND, K_CHOICE, "Rounding (experimental)", "Rounds the corners of characters, enemies and objects. Heavy: it cost me about 9 fps. Thin details and reflections can sink into the skin", 0, 0, 0 },
    { I_SUN, K_CHOICE, "Sun shading", "Walls, slopes and sides that face away from the light are darker; flat ground stays as it is. Needs Real shadows", 0, 0, 0 },
    { I_CURTAIN, K_CHOICE, "Dark curtain", "In the seabed relic the game hangs a dark band over the top of the picture when you look up. Removed shows the ceiling", 0, 0, 0 },
    { I_LIFT, K_CHOICE, "Lift dark areas", "Some areas paint their light nearly black, like the cave relics' ceilings. This raises the darkest scenery light and leaves bright areas alone", 0, 0, 0 },
    { I_ROOMLT, K_CHOICE, "Room lights", "In your room, the lamps light the walls and floor: the faint light the game already draws there is strengthened. Strong is three times, Gentle twice", 0, 0, 0 },
    { I_PHOTON, K_CHOICE, "Photon light", "The photon blades, crystals and edges of weapons light the ground around them in their own colour, when they come near it. Needs Real shadows or Ambient occlusion", 0, 0, 0 },
    { I_CLOUD, K_CHOICE, "Cloud shadows", "The shadows of the clouds drift over the ground as in PSU, in areas whose sky has moving clouds. Strong is PSU's own. Needs Real shadows", 0, 0, 0 },
    { I_AO, K_CHOICE, "Ambient occlusion", "Softly darkens corners and creases", 0, 0, 0 },
    { I_CHAR, K_CHOICE, "Character lighting", "Full adds shadows on the characters themselves. PSU style: Full with a stronger lit side and a light band on hair", 0, 0, 0 },
    { I_REFL, K_CHOICE, "Reflections", "Shine on metal, armour and shells. Needs Character lighting", 0, 0, 0 },
    { I_HAIR, K_SLIDER, "Hair shine", "A band of light across hair. Higher is stronger. Needs Character lighting on PSU style", 0, 100, 5 },
    { I_FACE, K_SLIDER, "Face shading", "Deepens the shading painted on faces and adds shadow around the nose, eyes and lips. Needs HD UI", 0, 100, 5 },
    { I_GLOW, K_SLIDER, "Glow", "Light around blades, spells and lamps. Higher is stronger", 0, 100, 5 },
    { I_AGLOW, K_SLIDER, "Armor glow", "How much the glowing lines on clothes and armor shine, apart from the rest. Off: they do not glow. Needs Glow", 0, 100, 5 },
    { I_CFILTER, K_CHOICE, "Color filter", "Deeper shadows and fuller colour, like Phantasy Star Universe, in four steps from Natural to PSU accurate", 0, 0, 0 },
    { I_ANISO, K_CHOICE, "Anisotropic filtering", "Sharper ground and walls at an angle", 0, 0, 0 },
    { I_TEXF, K_CHOICE, "Texture filtering", "Game: as the PSP draws it", 0, 0, 0 },
    { I_DRAWD, K_CHOICE, "Draw distance", "Far keeps distant scenery and enemies drawn", 0, 0, 0 },
    { I_MODELS, K_CHOICE, "Character models", "Detailed: the salon's full heads and bodies everywhere. Applies the next time the game starts", 0, 0, 0 },
    { I_NPCM, K_CHOICE, "NPC models", "Detailed: 14 story NPCs use their larger second models; 5 story NPCs use their event models. Applies in the next area", 0, 0, 0 },
    { I_ENM, K_CHOICE, "Enemy models", "Detailed: enemies use the fuller meshes of Phantasy Star Universe, where it has them and they fit Infinity's skins. Applies in the next area", 0, 0, 0 },
    { I_ETEX, K_CHOICE, "Textures", "Very Low: the PSP's.  Low: SeedVR2 upscales first.  Medium: the HD pack first.  High: ChatGPT where there is one", 0, 0, 0 },
    { I_HDUI, K_CHOICE, "HD UI", "Sharp menus, icons and text", 0, 0, 0 },
    { I_MOVIE, K_CHOICE, "HD movies", "Upscaled cutscenes from the movies folder. Off: the original movies", 0, 0, 0 },
    { I_DUMP, K_CHOICE, "Dump new textures", "Saves textures the HD pack lacks to TEXTURES/NPJH50332/new", 0, 0, 0 },
};
static const item TAB1[] = {
    { I_FPS, K_CHOICE, "Frame rate", NULL, 0, 0, 0 },
    { I_STEP, K_CHOICE, "Frame pacing", "Fixed: smooth like the PPSSPP 60 fps cheat", 0, 0, 0 },
    { I_PIN, K_CHOICE, "Use the fastest CPU cores", "Keeps the game and GPU threads on the big cores", 0, 0, 0 },
    { I_GPUV, K_CHOICE, "Vertex processing", "Transform and lighting on the GPU or the CPU", 0, 0, 0 },
};
static const item TAB2[] = {
    { I_TOUCH, K_CHOICE, "On-screen controls", "Auto: hidden while a gamepad is connected", 0, 0, 0 },
    { I_TOUCH_FULL, K_CHOICE, "On-screen buttons", "Full adds a second stick, L2, R2, L3 and R3", 0, 0, 0 },
    { I_TOUCH_ALPHA, K_SLIDER, "Controls opacity", NULL, 20, 100, 10 },
    { I_TOUCH_COLOR, K_CHOICE, "Controls colour", NULL, 0, 0, 0 },
    { I_SWAP, K_CHOICE, "Swap Circle and Cross", NULL, 0, 0, 0 },
    { I_RS_ON, K_CHOICE, "Right stick camera", NULL, 0, 0, 0 },
    { I_RS_SPEED, K_CHOICE, "Camera speed", NULL, 0, 0, 0 },
    { I_LOCK, K_CHOICE, "L target lock", "Hold: locked while L is held.  Toggle: press L to lock, press again to unlock", 0, 0, 0 },
    { I_STRAFE, K_CHOICE, "Enable strafe when locking", "On: locked on, the character side-steps and keeps facing the target (the game's way).  Off: stays locked but runs freely", 0, 0, 0 },
    { I_DPAD, K_CHOICE, "D-pad in play", "Camera: the direction keys move the camera (the game's way).  Palette: they open the palette and move in it, no need to hold Cross", 0, 0, 0 },
    { I_R3, K_CHOICE, "R3 button", "Free: R3 does nothing.  Lock-on: R3 works like L", 0, 0, 0 },
    { I_COMBO, K_CHOICE, "Open with Select + Start", "Hold both for half a second", 0, 0, 0 },
};
static const item TAB_UI[] = {
    { I_THEME, K_CHOICE, "Theme", "Classic: PSP2 sky blue.  Infinity: grey and red", 0, 0, 0 },
    { I_OSD, K_CHOICE, "Performance overlay", "Long-press the overlay to move it", 0, 0, 0 },
    { I_OSD_SIZE, K_SLIDER, "Overlay size", NULL, 50, 200, 10 },
    { I_OSD_ALPHA, K_SLIDER, "Overlay opacity", NULL, 20, 100, 10 },
    { I_COG, K_CHOICE, "Settings button", "Long-press the button to move it", 0, 0, 0 },
    { I_COG_SIZE, K_SLIDER, "Settings button size", NULL, 60, 160, 10 },
    { I_OSD_RESET, K_ACTION, "Reset overlay and button positions", NULL, 0, 0, 0 },
};
static const item TAB3[] = {
    { I_VOL_MASTER, K_SLIDER, "Master volume", NULL, 0, 100, 10 },
    { I_VOL_MUSIC, K_SLIDER, "Music", NULL, 0, 100, 10 },
    { I_VOL_SFX, K_SLIDER, "Effects and voices", NULL, 0, 100, 10 },
};
static const item TAB_SAVES[] = {
    { I_SAVE_IMPORT, K_ACTION, "Import saves", "From PPSSPP or a PSP: pick its SAVEDATA folder. Your saves now are backed up first", 0, 0, 0 },
    { I_SAVE_KEYS, K_ACTION, "Keys file", "Your own psp_keys.txt, needed to read PSP and PPSSPP saves. Applies the next time the game starts", 0, 0, 0 },
    { I_TEX_INSTALL, K_ACTION, "HD texture pack", "Install a texture pack .zip from the project's Releases page. Applies the next time the game starts", 0, 0, 0 },
};
static const item *const TABS[T_N] = { TAB0, TAB1, TAB2, TAB_UI, TAB3, TAB_SAVES, NULL, NULL };
#define N_OF(a) ((int)(sizeof a / sizeof a[0]))   /* counted from the lists: a typed count hid items added later */
static const int TAB_LEN[T_N] = { N_OF(TAB0), N_OF(TAB1), N_OF(TAB2), N_OF(TAB_UI), N_OF(TAB3), N_OF(TAB_SAVES), 0, 0 };

static int choice_count(int id) {
    switch (id) {
    case I_SCALE: return 4;
    case I_AA: case I_PHOTON: return 2;
    case I_EYEP: return 17;   /* off and the 16 styles */
    case I_CFILTER: return 5;
    case I_SHADOW: return 4;
    case I_AO: return 3;
    case I_SUN: return 3;
    case I_CLOUD: case I_ROOMLT: case I_LIFT: return 3;
    case I_CURTAIN: return 2;
    case I_CHAR: return 4;
    case I_REFL: return 4;
    case I_ANISO: return 5;
    case I_TEXF: return 3;
    case I_ETEX: return 4;
    case I_FPS: return 2;
    case I_OSD: return 3;
    case I_TOUCH: case I_COG: return 3;
    case I_TOUCH_COLOR: return TOUCH_COLORS;
    case I_RS_SPEED: return MENU_RS_STEPS;
    default: return 2;
    }
}

static int get_val(int id) {
    switch (id) {
    case I_SCALE: return M->render_scale;
    case I_AA: return C.aa;
    case I_CFILTER: return C.color_filter;
    case I_SHADOW: return C.shadows;
    case I_SH_OBJ: return C.sh_obj;
    case I_SH_CON: return C.sh_con;
    case I_SH_SRC: return C.sh_src;
    case I_SUN: return C.sun;
    case I_CLOUD: return C.cloud;
    case I_PHOTON: return C.photon;
    case I_ROOMLT: return C.roomlt;
    case I_LIFT: return C.lift;
    case I_CURTAIN: return C.curtain;
    case I_ROUND: return C.rounding;
    case I_AO: return C.ao;
    case I_CHAR: return C.char_light;
    case I_REFL: return C.refl;
    case I_GLOW: return C.glow;
    case I_HAIR: return C.hair_shine;
    case I_FACE: return C.face_shading;
    case I_AGLOW: return C.armor_glow;
    case I_EYEP: return eyepatch_pick();
    case I_ANISO: return idx_of(ANISO_V, 5, C.aniso);
    case I_TEXF: return C.texf;
    case I_DRAWD: return C.drawd;
    case I_MODELS: return C.models;
    case I_ETEX: return C.etex + 1;
    case I_NPCM: return C.npcm;
    case I_ENM: return C.enm;
    case I_DUMP: return C.dump;
    case I_HDUI: return C.hdui;
    case I_MOVIE: return C.movies_hd;
    case I_FPS: return M->fps >= 60 ? 1 : 0;
    case I_STEP: return C.step_fixed;
    case I_PIN: return C.pin;
    case I_GPUV: return C.gpuv;
    case I_THEME: return C.theme;
    case I_OSD: return C.osd;
    case I_OSD_SIZE: return C.osd_size;
    case I_OSD_ALPHA: return C.osd_alpha;
    case I_TOUCH: return C.touch_mode;
    case I_TOUCH_FULL: return C.touch_full;
    case I_TOUCH_ALPHA: return M->touch_alpha * 10;
    case I_TOUCH_COLOR: return M->touch_color;
    case I_SWAP: return M->swap_oc;
    case I_RS_ON: return M->rs_on;
    case I_RS_SPEED: return M->rs_step;
    case I_COG: return C.cog;
    case I_COG_SIZE: return C.cog_size;
    case I_COMBO: return C.combo;
    case I_LOCK: return C.lock_toggle;
    case I_STRAFE: return C.lock_strafe;
    case I_DPAD: return C.dpad_pal;
    case I_R3: return C.r3_lock;
    case I_VOL_MASTER: return M->vol[VOL_MASTER] * 10;
    case I_VOL_MUSIC: return M->vol[VOL_MUSIC] * 10;
    case I_VOL_SFX: return M->vol[VOL_SFX] * 10;
    default: return 0;
    }
}

static int g_fx;   /* menu effects for sdl_main; MFX_TOUCH also means "save the ini" */

static void set_val(int id, int v) {
    switch (id) {
    case I_SCALE: M->render_scale = clampi(v, 0, 3); g_fx |= MFX_RENDER_SCALE; return;
    case I_AA: C.aa = v != 0; gl_ge_set_fxaa(C.aa); break;
    case I_CFILTER: C.color_filter = clampi(v, 0, 4); gl_ge_set_color_filter(C.color_filter); break;
    case I_SHADOW: C.shadows = clampi(v, 0, 3); gl_ge_set_shadows(C.shadows); break;
    case I_SH_OBJ: C.sh_obj = v != 0; gl_ge_set_shadow_extras(C.sh_obj, C.sh_con, C.ao); break;
    case I_SH_CON: C.sh_con = v != 0; gl_ge_set_shadow_extras(C.sh_obj, C.sh_con, C.ao); break;
    case I_SH_SRC: C.sh_src = v != 0; gl_ge_set_shadow_light(C.sh_src); break;
    case I_SUN: C.sun = clampi(v, 0, 2); gl_ge_set_sun_shading(C.sun); break;
    case I_CLOUD: C.cloud = clampi(v, 0, 2); gl_ge_set_cloud_shadows(C.cloud); break;
    case I_PHOTON: C.photon = v != 0; gl_ge_set_photon_light(C.photon); break;
    case I_ROOMLT: C.roomlt = clampi(v, 0, 2); gl_ge_set_room_lights(C.roomlt); break;
    case I_LIFT: C.lift = clampi(v, 0, 2); gl_ge_set_dark_lift(C.lift); break;
    case I_CURTAIN: C.curtain = clampi(v, 0, 1); gl_ge_set_curtain(C.curtain); break;
    case I_ROUND: C.rounding = v != 0; gl_ge_set_rounding(C.rounding); break;
    case I_CHAR: C.char_light = clampi(v, 0, 3); gl_ge_set_char_light(C.char_light); break;
    case I_REFL: C.refl = clampi(v, 0, 3); gl_ge_set_reflections(C.refl); break;
    case I_AO: C.ao = clampi(v, 0, 2); gl_ge_set_shadow_extras(C.sh_obj, C.sh_con, C.ao); break;
    case I_GLOW: C.glow = clampi(v, 0, 100); gl_ge_set_glow(C.glow); break;
    case I_HAIR: C.hair_shine = clampi(v, 0, 100); gl_ge_set_hair_shine(C.hair_shine); break;
    case I_FACE: C.face_shading = clampi(v, 0, 100); gl_ge_set_face_shading(C.face_shading); break;
    case I_AGLOW: C.armor_glow = clampi(v, 0, 100); gl_ge_set_line_glow((float)C.armor_glow / 50.0f); break;
    case I_EYEP: eyepatch_set_pick(clampi(v, 0, 17)); break;
    case I_ANISO: C.aniso = ANISO_V[clampi(v, 0, 4)]; gl_ge_set_aniso(C.aniso); break;
    case I_TEXF: C.texf = clampi(v, 0, 2); gl_ge_set_tex_filter(C.texf); break;
    case I_DRAWD: C.drawd = v != 0; break;
    case I_MODELS: C.models = v != 0; g_char_models_detailed = C.models; break;
    case I_NPCM: C.npcm = v != 0; g_npc_models_detailed = C.npcm; break;
    case I_ENM: C.enm = v != 0; g_enemy_models_detailed = C.enm; break;
    case I_ETEX: C.etex = clampi(v, 0, 3) - 1; texpack_set_textures(C.etex + 1); { extern void gl_ge_reload_pack(void); gl_ge_reload_pack(); } break;
    case I_DUMP: C.dump = v != 0; texpack_set_dump(C.dump, NULL); break;
    case I_MOVIE: C.movies_hd = v != 0; movie_hd_set(C.movies_hd); break;
    case I_HDUI: C.hdui = v != 0; texpack_set_hdui(C.hdui); font_hd_set(C.hdui); gl_ge_textures_changed(); break;
    case I_FPS: M->fps = v ? 60 : 30; g_fx |= MFX_FPS_CHANGED; return;
    case I_STEP: C.step_fixed = v != 0; framerate_set_fixed_step(C.step_fixed); break;
    case I_PIN: C.pin = v != 0; perf_set_pinning(C.pin); break;
    case I_GPUV: C.gpuv = v != 0; gl_ge_set_gpu_vertex(C.gpuv); break;
    case I_THEME: C.theme = v != 0; break;
    case I_OSD: C.osd = clampi(v, 0, 2); break;
    case I_OSD_SIZE: C.osd_size = clampi(v, 50, 200); break;
    case I_OSD_ALPHA: C.osd_alpha = clampi(v, 20, 100); break;
    case I_TOUCH: C.touch_mode = clampi(v, 0, 2); break;
    case I_TOUCH_FULL: C.touch_full = v ? 1 : 0; break;
    case I_TOUCH_ALPHA: M->touch_alpha = clampi(v / 10, TOUCH_ALPHA_MIN, 10); break;
    case I_TOUCH_COLOR: M->touch_color = clampi(v, 0, TOUCH_COLORS - 1); break;
    case I_SWAP: M->swap_oc = v != 0; g_fx |= MFX_SWAP_OC; return;
    case I_RS_ON: M->rs_on = v != 0; g_fx |= MFX_RS_ON; return;
    case I_RS_SPEED: M->rs_step = clampi(v, 0, MENU_RS_STEPS - 1); M->rs_step_y = M->rs_step; g_fx |= MFX_RS_SPEED; return;
    case I_COG: C.cog = clampi(v, 0, 2); break;
    case I_COG_SIZE: C.cog_size = clampi(v, 60, 160); break;
    case I_COMBO: C.combo = v != 0; break;
    case I_LOCK: C.lock_toggle = v != 0; target_lock_set_toggle(C.lock_toggle); break;
    case I_STRAFE: C.lock_strafe = v != 0; target_lock_set_strafe(C.lock_strafe); break;
    case I_DPAD: C.dpad_pal = v != 0; target_lock_set_dpad(C.dpad_pal); break;
    case I_R3: C.r3_lock = v != 0; g_r3_lock = C.r3_lock; break;
    case I_VOL_MASTER: M->vol[VOL_MASTER] = clampi(v / 10, 0, VOL_STEPS); g_fx |= MFX_AUDIO; return;
    case I_VOL_MUSIC: M->vol[VOL_MUSIC] = clampi(v / 10, 0, VOL_STEPS); g_fx |= MFX_AUDIO; return;
    case I_VOL_SFX: M->vol[VOL_SFX] = clampi(v / 10, 0, VOL_STEPS); g_fx |= MFX_AUDIO; return;
    default: return;
    }
    g_fx |= MFX_TOUCH;
}

static void value_text(const item *it, char *b, size_t n) {
    const int v = get_val(it->id);
    switch (it->id) {
    case I_SCALE: snprintf(b, n, "%s", SCALE_N[clampi(v, 0, 3)]); return;
    case I_AA: snprintf(b, n, "%s", AA_N[v]); return;
    case I_CFILTER: snprintf(b, n, "%s", v == 4 ? "PSU accurate" : v == 3 ? "PSU less" : v == 2 ? "Enhanced" : v == 1 ? "Natural" : "Off"); return;
    case I_CHAR: snprintf(b, n, "%s", C.char_light == 3 ? "PSU style" : C.char_light == 2 ? "Full" : C.char_light ? "Soft" : "Off"); return;
    case I_REFL: snprintf(b, n, "%s", v == 3 ? "High" : v == 2 ? "Medium" : v ? "Low" : "Off"); return;
    case I_SHADOW: snprintf(b, n, "%s", v == 2 ? "Medium" : SHADOW_N[v > 2 ? 2 : v == 1]); return;
    case I_AO: snprintf(b, n, "%s", SHADOW_N[clampi(v, 0, 2)]); return;
    case I_SH_SRC: snprintf(b, n, "%s", v ? "Area light" : "Fixed"); return;
    case I_SUN: snprintf(b, n, "%s", v == 2 ? "Strong" : v ? "Gentle" : "Off"); return;
    case I_CURTAIN: snprintf(b, n, "%s", v ? "Removed" : "As the game"); return;
    case I_PHOTON: snprintf(b, n, "%s", v ? "On" : "Off"); return;
    case I_CLOUD: case I_ROOMLT: case I_LIFT: snprintf(b, n, "%s", v == 2 ? "Strong" : v ? "Gentle" : "Off"); return;
    case I_EYEP: if (v) snprintf(b, n, "Style %d", v); else snprintf(b, n, "Off"); return;
    case I_GLOW: case I_HAIR: case I_FACE: case I_AGLOW: if (v) snprintf(b, n, "%d%%", v); else snprintf(b, n, "Off"); return;
    case I_ANISO: snprintf(b, n, "%s", ANISO_N[v]); return;
    case I_TEXF: snprintf(b, n, "%s", TEXF_N[v]); return;
    case I_DRAWD: snprintf(b, n, "%s", DRAWD_N[v]); return;
    case I_MODELS: snprintf(b, n, "%s", MODELS_N[v]); return;
    case I_ETEX: snprintf(b, n, "%s", ETEX_N[clampi(v, 0, 3)]); return;
    case I_NPCM: case I_ENM: snprintf(b, n, "%s", MODELS_N[v]); return;
    case I_FPS: snprintf(b, n, "%s FPS", FPS_N[v]); return;
    case I_STEP: snprintf(b, n, "%s", STEP_N[v]); return;
    case I_GPUV: snprintf(b, n, "%s", v ? "GPU" : "CPU"); return;
    case I_LOCK: snprintf(b, n, "%s", v ? "Toggle" : "Hold"); return;
    case I_STRAFE: snprintf(b, n, "%s", v ? "On" : "Off"); return;
    case I_DPAD: snprintf(b, n, "%s", v ? "Palette" : "Camera"); return;
    case I_R3: snprintf(b, n, "%s", v ? "Lock-on" : "Free"); return;
    case I_THEME: snprintf(b, n, "%s", v ? "Classic" : "Infinity"); return;
    case I_OSD: snprintf(b, n, "%s", OSD_N[v]); return;
    case I_TOUCH: case I_COG: snprintf(b, n, "%s", MODE_N[v]); return;
    case I_TOUCH_FULL: snprintf(b, n, "%s", v ? "Full" : "PSP"); return;
    case I_TOUCH_COLOR: {
        const char *c = menu_touch_color_name(v);
        snprintf(b, n, "%c%s", c[0], c + 1);
        for (char *p = b + 1; *p; p++) if (*p >= 'A' && *p <= 'Z') *p += 32;
        return;
    }
    case I_RS_SPEED: snprintf(b, n, "%.2fx", 1.0 + 0.25 * v); return;
    case I_OSD_SIZE: case I_OSD_ALPHA: case I_TOUCH_ALPHA: case I_COG_SIZE:
    case I_VOL_MASTER: case I_VOL_MUSIC: case I_VOL_SFX: snprintf(b, n, "%d%%", v); return;
    default: snprintf(b, n, "%s", ONOFF_N[v ? 1 : 0]); return;
    }
}

static void step_item(const item *it, int dir) {
    if (it->kind == K_ACTION) {
        if (it->id == I_OSD_RESET) {
            C.osd_x = 0.012f; C.osd_y = 0.02f; C.cog_x = 0.955f; C.cog_y = 0.09f;
            g_fx |= MFX_TOUCH;
        }
        if (it->id == I_SAVE_IMPORT || it->id == I_SAVE_KEYS || it->id == I_TEX_INSTALL) {   /* the system picker, on a thread of its own (sdl_main.c) */
            extern void android_import(int what);
            android_import(it->id == I_TEX_INSTALL ? 2 : it->id == I_SAVE_KEYS);
        }
        return;
    }
    const int v = get_val(it->id);
    if (it->kind == K_SLIDER) { set_val(it->id, clampi(v + dir * it->step, it->lo, it->hi)); return; }
    const int n = choice_count(it->id);
    set_val(it->id, ((v + dir) % n + n) % n);
}

/* ------------------------------------------------------------------ open / close, pad input */

static volatile int g_open;
static uint64_t g_anim_t0;
static int g_tab, g_sel[T_N];
static int g_npads;

/* The Cheats and Mods pages: lists of any length that scroll by whole rows. */
static int g_top[T_N];
#define LIST_ROWS 9
#define EYEP_HINT "A Deuman eyepatch over your character's own ears, any race. Try one on in the salon, then save it: it is kept in the character itself. Needs HD UI"
static int g_eyep_fail;
static int is_list(int t) { return t == T_CHEATS || t == T_MODS; }
static void page_show(int n);
/* rows of the Mods list before the folder mods: the eyepatch picker, and under it, only while the style shown has
   not been saved, its Save button (drawn as part of the same card) */
/* Each picker's Save button is a row of its own right under it, there only while something is picked. */
enum { MR_EYEP, MR_EYEP_SAVE, MR_RACE, MR_RACE_SAVE, MR_MOD };
static int mods_extra(void) { return 2 + (eyepatch_pick() ? 1 : 0) + (race_pick() ? 1 : 0); }
static int mk(int r) {
    if (r == 0) return MR_EYEP;
    const int e = eyepatch_pick() ? 1 : 0;
    if (e && r == 1) return MR_EYEP_SAVE;
    if (r == 1 + e) return MR_RACE;
    if (race_pick() && r == 2 + e) return MR_RACE_SAVE;
    return MR_MOD;
}
static int mi(int r) { return r - mods_extra(); }
static int list_len(int t) { return t == T_CHEATS ? cheats_rows() ? cheats_rows() + 2 : 0 : t == T_MODS ? mods_count() + mods_extra() : 0; }
static int list_head(int t, int r) { return t == T_CHEATS && r >= 2 && cheats_row_kind(r - 2) == CR_HEAD; }

static void list_show(int t) {      /* scrolls until the chosen row shows, with its heading if that is right above */
    const int n = list_len(t), s = g_sel[t];
    int top = g_top[t];
    const int want = s > 0 && list_head(t, s - 1) ? s - 1 : s;
    if (want < top) top = want;
    if (s >= top + LIST_ROWS) top = s - LIST_ROWS + 1;
    g_top[t] = clampi(top, 0, n > LIST_ROWS ? n - LIST_ROWS : 0);
}
static void list_move(int t, int by) {
    const int n = list_len(t);
    if (!n) return;
    int s = g_sel[t] + by;
    if (by > 1 || by < -1) s = clampi(s, 0, n - 1);
    s = (s + n) % n;
    while (list_head(t, s)) s = (s + (by < 0 ? -1 : 1) + n) % n;
    g_sel[t] = s;
    list_show(t);
}
static void list_step(int t, int r, int dir) {
    if (r < 0 || r >= list_len(t) || list_head(t, r)) return;
    if (t == T_MODS) {      /* row 0 is the eyepatch picker, the folder mods follow */
        const int k = mk(r);
        if (k == MR_EYEP) { if (!eyepatch_can_pick()) return; eyepatch_set_pick((eyepatch_pick() + dir + 18) % 18); g_eyep_fail = 0; }
        else if (k == MR_EYEP_SAVE) { g_eyep_fail = !eyepatch_save(); if (!g_eyep_fail) g_sel[T_MODS] = r - 1; }
        else if (k == MR_RACE) { if (!race_can_pick()) return; int q = (race_pick() + dir + 6) % 6; if (q - 1 == race_current()) q = (q + dir + 6) % 6; race_set_pick(q); }   /* No change, then every race but its own */
        else if (k == MR_RACE_SAVE) { if (race_save()) g_sel[T_MODS] = r - 1; }
        else mods_set(mi(r), !mods_enabled(mi(r)));
    }
    else if (r == 0) cheats_set_on(!cheats_on());
    else if (r == 1) cheats_all_off();
    else {
        const int k = r - 2, n = cheats_row_choices(k) + 1;
        if (!cheats_row_ok(k)) return;
        cheats_row_set(k, (cheats_row_value(k) + dir + n) % n);
    }
    g_fx |= MFX_TOUCH;
}
static int g_cw = 1920, g_ch = 1080;

static uint64_t now_ns(void) { return SDL_GetTicksNS(); }

/* Collapsed: the panel slides away and one small bar stays, with the chosen setting and its value, so the game
   shows while a setting is tried out. Triangle, or the button in the header / on the bar. */
static int g_mini;
static uint64_t g_mini_t0;
static void set_mini(int on) {
    if (on == g_mini) return;
    g_mini = on;
    g_mini_t0 = now_ns();
}
static void set_open(int on) {
    if (on == g_open) return;
    g_open = on;
    g_anim_t0 = now_ns();
    if (on) { g_mini = 0; g_mini_t0 = 0; }
}

int ui_is_open(void) { return g_open; }

static int cog_visible(void) { return C.cog == 2 || (C.cog == 1 && g_npads == 0); }

int ui_touch_full(void) { return C.touch_full; }
int ui_touch_controls_visible(int npads) {
    return !g_open && (C.touch_mode == 2 || (C.touch_mode == 1 && npads == 0));
}

#define B_SELECT 0x0001u
#define B_START  0x0008u
#define B_UP     0x0010u
#define B_RIGHT  0x0020u
#define B_DOWN   0x0040u
#define B_LEFT   0x0080u
#define B_L      0x0100u
#define B_R      0x0200u
#define B_CIRCLE 0x2000u
#define B_CROSS  0x4000u
#define B_TRIANGLE 0x1000u

/* performance numbers, made on the game thread, read by the render thread */
static char g_osd[2][5][48];
static int g_osd_n[2];
static volatile int g_osd_cur;
static double g_fps_now = -1;

static void osd_update(void) {
    static uint64_t t0, last_flip_t, worst;
    static uint32_t flips0, last_flips;
    static double ft_sum;
    static int ft_n;
    static perf_stats_t st;
    static uint64_t st_t;
    const uint64_t t = now_ns();
    const uint32_t flips = (uint32_t)psp_display_flips();
    if (flips != last_flips) {
        if (last_flip_t) {
            const uint64_t d = t - last_flip_t;
            if (d > worst) worst = d;
            ft_sum += (double)d / 1e6;
            ft_n++;
        }
        hitch_flip(t);
        last_flip_t = t;
        last_flips = flips;
    }
    if (!t0) { t0 = t; flips0 = flips; return; }
    if (t - t0 < 500000000ull) return;
    g_fps_now = (double)(flips - flips0) * 1e9 / (double)(t - t0);
    const double ft = ft_n ? ft_sum / ft_n : 0, worst_ms = (double)worst / 1e6;
    t0 = t; flips0 = flips; worst = 0; ft_sum = 0; ft_n = 0;
    if ((C.osd == 2 && t - st_t > 2000000000ull) || t - st_t > 10000000000ull) {
        perf_stats(&st); st_t = t;
        fprintf(stderr, "perf: %.1f fps, frame %.1f ms, worst %.1f ms, GPU %d%%, %d C\n", g_fps_now, ft, worst_ms, st.gpu_pct, st.temp_c);
    }
    const int w = !g_osd_cur;
    int n = 0;
    snprintf(g_osd[w][n++], 48, "%.1f", g_fps_now);
    if (C.osd == 2) {
        snprintf(g_osd[w][n++], 48, "FRAME  %.1f ms   MAX %.1f", ft, worst_ms);
        snprintf(g_osd[w][n++], 48, "TARGET  %d FPS   %s", framerate_game_fps(), C.step_fixed ? "FIXED" : "ADAPTIVE");
        char a[24] = "", b[24] = "";
        if (st.gpu_pct >= 0) snprintf(a, sizeof a, "GPU %d%%   ", st.gpu_pct);
        if (st.temp_c >= 0) snprintf(b, sizeof b, "%d\xC2\xB0" "C", st.temp_c);
        snprintf(g_osd[w][n++], 48, "%s%s", a, b);
        char c[24] = "";
        if (st.battery >= 0) snprintf(c, sizeof c, "BAT %d%%   ", st.battery);
        snprintf(g_osd[w][n++], 48, "%sRAM %d MB", c, st.ram_mb);
    }
    g_osd_n[w] = n;
    g_osd_cur = w;
}

static uint32_t g_prev;
static uint64_t g_combo_t, g_rep_t;
static int g_combo_eaten;

static void draw_distance(void) {
    static uint64_t quiet_until;
    const uint64_t t = now_ns();
    if (psp_utility_savedata_busy()) quiet_until = t + 3000000000ull;
    const uint8_t on = C.drawd && t >= quiet_until;
    if (psp_switch[0] != on) psp_switch[0] = on;
}

static void touch_tick(void);

uint32_t ui_frame(uint32_t pad, int npads, int toggle, int *fx) {
    g_npads = npads;
    draw_distance();
    osd_update();
    touch_tick();
    static int pin_n;
    if (pin_n++ % 300 == 0) perf_pin_self(PERF_ROLE_GAME);

    const uint64_t t = now_ns();
    if (toggle) set_open(!g_open);

    /* Select + Start held together for half a second opens or closes the panel. */
    const uint32_t combo = B_SELECT | B_START;
    if (C.combo && (pad & combo) == combo) {
        if (!g_combo_t) g_combo_t = t;
        else if (!g_combo_eaten && t - g_combo_t >= 500000000ull) { set_open(!g_open); g_combo_eaten = 1; }
    } else {
        g_combo_t = 0;
        if (!(pad & combo)) g_combo_eaten = 0;
    }
    if (g_combo_eaten) pad &= ~combo;

    const uint32_t pressed = pad & ~g_prev;
    if (g_open) {
        const item *list = TABS[g_tab];
        const int n = TAB_LEN[g_tab], lst = is_list(g_tab);
        int *sel = &g_sel[g_tab];
        static uint64_t held_t;
        uint32_t rep = 0;
        const uint32_t dirs = pad & (B_UP | B_DOWN | B_LEFT | B_RIGHT);
        if (pressed & dirs) { g_rep_t = t + 350000000ull; held_t = t; }
        else if (dirs && t >= g_rep_t) { rep = dirs; g_rep_t = t + 80000000ull; }
        const uint32_t act = pressed | rep;
        if (lst) {
            const int fast = rep && t - held_t > 1500000000ull ? 4 : 1;   /* long lists go faster after a while */
            if (act & B_UP) list_move(g_tab, -fast);
            if (act & B_DOWN) list_move(g_tab, fast);
            if (act & B_LEFT) list_step(g_tab, *sel, -1);
            if (act & B_RIGHT) list_step(g_tab, *sel, 1);
            if (pressed & B_CROSS) list_step(g_tab, *sel, 1);
        } else {
            if (act & B_UP) { *sel = (*sel + n - 1) % n; page_show(n); }
            if (act & B_DOWN) { *sel = (*sel + 1) % n; page_show(n); }
            if (act & B_LEFT) step_item(&list[*sel], -1);
            if (act & B_RIGHT) step_item(&list[*sel], 1);
            if (pressed & B_CROSS) step_item(&list[*sel], 1);
        }
        if (pressed & B_L) g_tab = (g_tab + T_N - 1) % T_N;
        if (pressed & B_R) g_tab = (g_tab + 1) % T_N;
        if (pressed & B_TRIANGLE) set_mini(!g_mini);
        if (pressed & (B_CIRCLE | B_START)) set_open(0);
    }
    g_prev = pad;
    *fx |= g_fx;
    g_fx = 0;
    return g_open ? 0 : pad;
}

/* ------------------------------------------------------------------ layout (shared by draw and touch) */

typedef struct { float x, y, w, h; } box;
static int inside(box b, float x, float y) { return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h; }

typedef struct {
    float u;                 /* 1 = 1080p-sized pixels */
    box panel, header, close, mini, rail, content;
    box tab[T_N];
    float row_h;
} layout;

static layout lay(int cw, int ch, float slide) {
    layout L;
    const float u = (float)(cw < ch ? cw : ch) / 1080.0f;
    L.u = u;
    float pw = 1240.0f * u;
    if (pw > (float)cw * 0.72f) pw = (float)cw * 0.72f;
    L.panel = (box){ -pw * (1.0f - slide), 0, pw, (float)ch };
    L.header = (box){ L.panel.x, 0, pw, 128 * u };
    L.close = (box){ L.panel.x + pw - 120 * u, 20 * u, 96 * u, 88 * u };
    L.mini = (box){ L.close.x - 112 * u, 20 * u, 96 * u, 88 * u };
    L.rail = (box){ L.panel.x, L.header.h, 300 * u, (float)ch - L.header.h };
    L.content = (box){ L.rail.x + L.rail.w, L.header.h, pw - L.rail.w, (float)ch - L.header.h };
    for (int i = 0; i < T_N; i++) L.tab[i] = (box){ L.rail.x + 18 * u, L.rail.y + (24 + i * 94) * u, L.rail.w - 36 * u, 80 * u };
    L.row_h = 104 * u;
    return L;
}

/* Settings pages: rows shrink to fit down to a readable height; past that the page scrolls (g_top) */
#define ROW_MIN 78
static int page_rows(const layout *L, int n) {
    const int v = (int)((L->content.h - 112 * L->u) / (ROW_MIN * L->u));
    return n < v ? n : v < 1 ? 1 : v;
}
static int page_top(const layout *L, int n) { const int v = page_rows(L, n); return clampi(g_top[g_tab], 0, n > v ? n - v : 0); }
static int row_shown(const layout *L, int i, int n) { const int t = page_top(L, n); return i >= t && i < t + page_rows(L, n); }
static box row_box(const layout *L, int i, int n) {
    float rh = L->row_h;
    const float avail = L->content.h - 112 * L->u;
    const int v = page_rows(L, n);
    if (rh * (float)v > avail) rh = avail / (float)v;
    i -= page_top(L, n);
    return (box){ L->content.x + 24 * L->u, L->content.y + 24 * L->u + rh * (float)i, L->content.w - 48 * L->u, rh - 10 * L->u };
}
static void page_show(int n) {   /* scrolls until the chosen row shows */
    const layout L = lay(g_cw, g_ch, 1.0f);
    const int v = page_rows(&L, n), s = g_sel[g_tab];
    int top = page_top(&L, n);
    if (s < top) top = s;
    if (s >= top + v) top = s - v + 1;
    g_top[g_tab] = clampi(top, 0, n > v ? n - v : 0);
}
static box list_box(const layout *L, int slot) {
    const float rh = (L->content.h - 112 * L->u) / (float)LIST_ROWS;
    return (box){ L->content.x + 24 * L->u, L->content.y + 24 * L->u + rh * (float)slot, L->content.w - 64 * L->u, rh - 10 * L->u };
}
static box value_box(const layout *L, box r) { const float w = 420 * L->u; return (box){ r.x + r.w - w - 20 * L->u, r.y + 12 * L->u, w, r.h - 24 * L->u }; }

/* the collapsed bar (a = 1 fully up), its value box and its button back to the full menu */
static box bar_box(float a) {
    const float u = (float)(g_cw < g_ch ? g_cw : g_ch) / 1080.0f;
    float w = 1040 * u;
    if (w > (float)g_cw - 48 * u) w = (float)g_cw - 48 * u;
    return (box){ 24 * u, (float)g_ch - 136 * u + (1.0f - a) * 180 * u, w, 112 * u };
}
static box bar_more(box b) { const float u = b.h / 112.0f; return (box){ b.x + b.w - 108 * u, b.y + 12 * u, 96 * u, b.h - 24 * u }; }
static box bar_value(box b) { const float u = b.h / 112.0f; return (box){ b.x + b.w - 108 * u - 16 * u - 400 * u, b.y + 12 * u, 400 * u, b.h - 24 * u }; }

static box cog_box(void) {
    const float u = (float)(g_cw < g_ch ? g_cw : g_ch) / 1080.0f, s = 96.0f * u * (float)C.cog_size / 100.0f;
    return (box){ C.cog_x * (float)g_cw - s / 2, C.cog_y * (float)g_ch - s / 2, s, s };
}
static box list_value(const layout *L, box r) {   /* narrower: the names here are long */
    box v = value_box(L, r);
    const float cut = v.w * 0.24f;
    v.x += cut; v.w -= cut;
    return v;
}
static float g_osd_w = 200, g_osd_h = 60;   /* last drawn size, for touch */
static box osd_box(void) { return (box){ C.osd_x * (float)g_cw, C.osd_y * (float)g_ch, g_osd_w, g_osd_h }; }

/* ------------------------------------------------------------------ touch */

enum { TG_NONE, TG_COG, TG_OSD, TG_MENU };
#define UI_FINGERS 4
static struct { int64_t id; int used, target, dragging, row, slider, outside, list, top0; float x0, y0, x, y, gx, gy; uint64_t t0; } g_f[UI_FINGERS];

static float slider_frac(const layout *L, box r, float x) {
    const box v = value_box(L, r);
    const float x0 = v.x + 10 * L->u, x1 = v.x + v.w - 150 * L->u;
    return clampf((x - x0) / (x1 - x0), 0, 1);
}

static void slider_set(const item *it, float f) {
    const int steps = (it->hi - it->lo) / it->step;
    set_val(it->id, it->lo + (int)(f * (float)steps + 0.5f) * it->step);
}

int ui_touch(int kind, int64_t id, float x, float y) {
    int i = 0;
    while (i < UI_FINGERS && !(g_f[i].used && g_f[i].id == id)) i++;
    if (kind == 0) {
        if (i < UI_FINGERS) return 1;
        int target = TG_NONE;
        if (g_open) target = TG_MENU;
        else if (cog_visible() && inside(cog_box(), x, y)) target = TG_COG;
        else if (C.osd && inside(osd_box(), x, y)) target = TG_OSD;
        if (target == TG_NONE) return 0;
        for (i = 0; i < UI_FINGERS && g_f[i].used; i++) {}
        if (i == UI_FINGERS) return 1;
        memset(&g_f[i], 0, sizeof g_f[i]);
        g_f[i].used = 1; g_f[i].id = id; g_f[i].target = target;
        g_f[i].x0 = g_f[i].x = x; g_f[i].y0 = g_f[i].y = y; g_f[i].t0 = now_ns();
        g_f[i].row = -1;
        if (target == TG_COG) { const box b = cog_box(); g_f[i].gx = x - (b.x + b.w / 2); g_f[i].gy = y - (b.y + b.h / 2); }
        if (target == TG_OSD) { const box b = osd_box(); g_f[i].gx = x - b.x; g_f[i].gy = y - b.y; }
        if (target == TG_MENU) {
            if (g_mini) { g_f[i].list = 3; return 1; }   /* collapsed: only taps on the bar count, on release */
            const layout L = lay(g_cw, g_ch, 1.0f);
            if (!inside(L.panel, x, y)) { g_f[i].outside = 1; return 1; }
            for (int t = 0; t < T_N; t++) if (inside(L.tab[t], x, y)) { g_tab = t; return 1; }
            if (is_list(g_tab)) {
                if (!inside(L.content, x, y)) return 1;
                g_f[i].list = 1; g_f[i].top0 = g_top[g_tab];
                for (int s = 0; s < LIST_ROWS; s++) {
                    const int r = g_top[g_tab] + s;
                    if (r >= list_len(g_tab) || !inside(list_box(&L, s), x, y)) continue;
                    if (!list_head(g_tab, r)) { g_sel[g_tab] = r; g_f[i].row = r; }
                }
                return 1;
            }
            const int n = TAB_LEN[g_tab];
            if (inside(L.content, x, y)) { g_f[i].list = 2; g_f[i].top0 = page_top(&L, n); }   /* a drag scrolls a long page */
            for (int r = 0; r < n; r++) {
                if (!row_shown(&L, r, n)) continue;
                const box rb = row_box(&L, r, n);
                if (!inside(rb, x, y)) continue;
                const item *it = &TABS[g_tab][r];
                g_sel[g_tab] = r;
                g_f[i].row = r;
                if (it->kind == K_SLIDER && inside(value_box(&L, rb), x, y)) { g_f[i].slider = 1; slider_set(it, slider_frac(&L, rb, x)); }
                return 1;
            }
        }
        return 1;
    }
    if (i == UI_FINGERS) return 0;
    g_f[i].x = x; g_f[i].y = y;
    if (g_f[i].list && g_open && is_list(g_tab)) {
        const layout L = lay(g_cw, g_ch, 1.0f);
        const float rh = (L.content.h - 112 * L.u) / (float)LIST_ROWS, d = (g_f[i].y0 - y) / rh;
        const int n = list_len(g_tab), by = (int)(d < 0 ? d - 0.5f : d + 0.5f);
        if (fabsf(g_f[i].y0 - y) > 30 * L.u) g_f[i].row = -1;      /* a drag scrolls, it does not press */
        if (by || g_top[g_tab] != g_f[i].top0) g_top[g_tab] = clampi(g_f[i].top0 + by, 0, n > LIST_ROWS ? n - LIST_ROWS : 0);
    }
    if (g_f[i].list == 2 && g_open && !is_list(g_tab) && !g_f[i].slider) {
        const layout L = lay(g_cw, g_ch, 1.0f);
        const int n = TAB_LEN[g_tab], v = page_rows(&L, n);
        if (n > v) {
            const float rh = (L.content.h - 112 * L.u) / (float)v, d = (g_f[i].y0 - y) / rh;
            const int by = (int)(d < 0 ? d - 0.5f : d + 0.5f);
            if (fabsf(g_f[i].y0 - y) > 30 * L.u) g_f[i].row = -1;
            g_top[g_tab] = clampi(g_f[i].top0 + by, 0, n - v);
        }
    }
    if (g_f[i].target == TG_MENU && g_f[i].slider && g_open) {
        const layout L = lay(g_cw, g_ch, 1.0f);
        const int n = TAB_LEN[g_tab];
        if (g_f[i].row >= 0 && g_f[i].row < n) slider_set(&TABS[g_tab][g_f[i].row], slider_frac(&L, row_box(&L, g_f[i].row, n), x));
    }
    if (g_f[i].dragging) {
        if (g_f[i].target == TG_COG) { C.cog_x = clampf((x - g_f[i].gx) / (float)g_cw, 0.02f, 0.98f); C.cog_y = clampf((y - g_f[i].gy) / (float)g_ch, 0.03f, 0.97f); }
        if (g_f[i].target == TG_OSD) { C.osd_x = clampf((x - g_f[i].gx) / (float)g_cw, 0, 0.98f); C.osd_y = clampf((y - g_f[i].gy) / (float)g_ch, 0, 0.98f); }
    }
    if (kind == 2) {
        const float moved = fabsf(x - g_f[i].x0) + fabsf(y - g_f[i].y0);
        const float tap = 30.0f * (float)(g_cw < g_ch ? g_cw : g_ch) / 1080.0f;
        if (g_f[i].dragging) g_fx |= MFX_TOUCH;
        else if (g_f[i].target == TG_COG && moved < tap) set_open(1);
        else if (g_f[i].target == TG_MENU && g_open && moved < tap) {
            const layout L = lay(g_cw, g_ch, 1.0f);
            if (g_mini || g_f[i].list == 3) {
                const box b = bar_box(1.0f), vb = bar_value(b);
                if (g_mini && g_f[i].list == 3) {
                    if (inside(bar_more(b), x, y)) set_mini(0);
                    else if (inside(vb, x, y) && g_tab == T_MODS) list_step(g_tab, g_sel[g_tab], x < vb.x + vb.w / 2 ? -1 : 1);
                    else if (inside(vb, x, y) && !is_list(g_tab) && g_sel[g_tab] < TAB_LEN[g_tab]) step_item(&TABS[g_tab][g_sel[g_tab]], x < vb.x + vb.w / 2 ? -1 : 1);
                }
            }
            else if (g_f[i].outside && !inside(L.panel, x, y)) set_open(0);
            else if (inside(L.close, x, y)) set_open(0);
            else if (inside(L.mini, x, y)) set_mini(1);
            else if (g_f[i].list == 1) {
                if (g_f[i].row >= 0 && is_list(g_tab)) {
                    const box vb = list_value(&L, list_box(&L, g_f[i].row - g_top[g_tab]));
                    list_step(g_tab, g_f[i].row, inside(vb, x, y) && x < vb.x + vb.w / 2 ? -1 : 1);
                }
            }
            else if (g_f[i].row >= 0 && !g_f[i].slider) {
                const int n = TAB_LEN[g_tab];
                const box rb = row_box(&L, g_f[i].row, n), vb = value_box(&L, rb);
                const item *it = &TABS[g_tab][g_f[i].row];
                step_item(it, inside(vb, x, y) && x < vb.x + vb.w / 2 ? -1 : 1);
            }
        }
        g_f[i].used = 0;
    }
    return 1;
}

static void touch_tick(void) {
    const uint64_t t = now_ns();
    const float tol = 24.0f * (float)(g_cw < g_ch ? g_cw : g_ch) / 1080.0f;
    for (int i = 0; i < UI_FINGERS; i++) {
        if (!g_f[i].used || g_f[i].dragging || (g_f[i].target != TG_COG && g_f[i].target != TG_OSD)) continue;
        if (fabsf(g_f[i].x - g_f[i].x0) + fabsf(g_f[i].y - g_f[i].y0) > tol) continue;
        if (t - g_f[i].t0 >= 450000000ull) g_f[i].dragging = 1;
    }
}

static int dragging(int target) {
    for (int i = 0; i < UI_FINGERS; i++) if (g_f[i].used && g_f[i].dragging && g_f[i].target == target) return 1;
    return 0;
}

/* ------------------------------------------------------------------ drawing */

typedef struct { float x, y, lx, ly, hx, hy, rad, kind, thick, weight, r, g, b, a, u, v; } vtx;
#define MAXV 24000
static vtx g_v[MAXV];
static int g_nv;
static GLuint g_prog, g_vao, g_vbo, g_atlas;
static GLint u_view;
static int g_gl_failed;

typedef struct { float r, g, b, a; } col;
typedef struct {
    col accent, text, sub, dim, warn, label;
    col osd_bg, cog_bg, cog_rim, sheet, rail, edge, close_bg, tab_on, row, row_focus, track, action_bg, chip;
} theme;
static const theme THEMES[2] = {
    { /* Infinity: PSP2i's near-black panels, grey rows, white text, red accent */
      { 0.84f, 0.11f, 0.16f, 1 }, { 0.95f, 0.95f, 0.96f, 1 }, { 0.64f, 0.65f, 0.68f, 1 }, { 0.42f, 0.43f, 0.46f, 1 },
      { 0.84f, 0.11f, 0.16f, 1 }, { 0.85f, 0.85f, 0.87f, 1 },
      { 0.04f, 0.04f, 0.05f, 0.82f }, { 0.05f, 0.05f, 0.06f, 0.62f }, { 0.85f, 0.85f, 0.87f, 0.35f },
      { 0.07f, 0.07f, 0.08f, 0.97f }, { 0.045f, 0.045f, 0.05f, 1 }, { 0.22f, 0.22f, 0.24f, 1 }, { 0.16f, 0.16f, 0.18f, 1 },
      { 0.17f, 0.04f, 0.06f, 1 }, { 0.11f, 0.11f, 0.125f, 1 }, { 0.17f, 0.17f, 0.19f, 1 }, { 0.27f, 0.27f, 0.30f, 1 },
      { 0.22f, 0.06f, 0.08f, 1 }, { 0.07f, 0.07f, 0.08f, 1 } },
    { /* Classic: PSP2's sky-blue glass menus, white text, cyan highlights */
      { 0.36f, 0.86f, 1.00f, 1 }, { 0.97f, 0.99f, 1.00f, 1 }, { 0.68f, 0.84f, 0.95f, 1 }, { 0.47f, 0.62f, 0.76f, 1 },
      { 1.00f, 0.45f, 0.35f, 1 }, { 0.88f, 0.94f, 0.99f, 1 },
      { 0.03f, 0.10f, 0.20f, 0.82f }, { 0.04f, 0.13f, 0.26f, 0.62f }, { 0.60f, 0.86f, 1.00f, 0.45f },
      { 0.05f, 0.15f, 0.29f, 0.95f }, { 0.03f, 0.10f, 0.21f, 1 }, { 0.28f, 0.62f, 0.86f, 1 }, { 0.10f, 0.27f, 0.46f, 1 },
      { 0.09f, 0.32f, 0.54f, 1 }, { 0.08f, 0.21f, 0.38f, 1 }, { 0.14f, 0.36f, 0.60f, 1 }, { 0.20f, 0.36f, 0.52f, 1 },
      { 0.10f, 0.38f, 0.62f, 1 }, { 0.04f, 0.12f, 0.24f, 1 } },
};
#define TH (&THEMES[C.theme ? 1 : 0])
#define RED (TH->accent)
#define WHITE (TH->text)
#define GREY (TH->sub)
#define DIM (TH->dim)
static col alpha(col c, float a) { c.a *= a; return c; }

static void quad(float x, float y, float w, float h, float kind, float rad, float thick, float weight, col c,
                 float u0, float v0, float u1, float v1) {
    if (g_nv + 6 > MAXV) return;
    const float hx = w / 2, hy = h / 2;
    const float px[4] = { x, x + w, x + w, x }, py[4] = { y, y, y + h, y + h };
    const float uu[4] = { u0, u1, u1, u0 }, vv[4] = { v0, v0, v1, v1 };
    static const int ord[6] = { 0, 1, 2, 0, 2, 3 };
    for (int k = 0; k < 6; k++) {
        const int j = ord[k];
        g_v[g_nv++] = (vtx){ px[j], py[j], px[j] - x - hx, py[j] - y - hy, hx, hy, rad, kind, thick, weight,
                             c.r, c.g, c.b, c.a, uu[j], vv[j] };
    }
}
static void rect(box b, float rad, col c) { quad(b.x, b.y, b.w, b.h, 0, rad, 0, 0, c, 0, 0, 0, 0); }
static void ring(box b, float rad, float th, col c) { quad(b.x, b.y, b.w, b.h, 1, rad, th, 0, c, 0, 0, 0, 0); }
static void gear(float cx, float cy, float r, col c) { quad(cx - r, cy - r, 2 * r, 2 * r, 2, 0, 0, 0, c, 0, 0, 0, 0); }

static void tri_line(float cx, float cy, float r, float th, col c) { quad(cx - r - th, cy - r - th, 2 * (r + th), 2 * (r + th), 4, 0, th, 0, c, 0, 0, 0, 0); }
static void cross_line(float cx, float cy, float r, float th, col c) { quad(cx - r - th, cy - r - th, 2 * (r + th), 2 * (r + th), 5, 0, th, 0, c, 0, 0, 0, 0); }
/* dir: quarter turns clockwise from up. round: corner rounding in pixels */
static void arrow(float cx, float cy, float r, int dir, float round, col c) { quad(cx - r * 1.3f, cy - r * 1.3f, r * 2.6f, r * 2.6f, 6, round, 0, (float)dir, c, 0, 0, 0, 0); }

/* font */
#define SDF_PX 48.0f
#define SDF_PAD 6
#define ATLAS 1024
typedef struct { int cp, ok; float adv, xo, yo, w, h, u0, v0, u1, v1; } glyph;
static glyph g_gl[256];
static int g_ng;
static float g_asc;
static int g_font_ok;

static const glyph *find_glyph(int cp) {
    if (cp >= 32 && cp < 127) return g_gl[cp - 32].ok ? &g_gl[cp - 32] : NULL;
    for (int i = 95; i < g_ng; i++) if (g_gl[i].cp == cp) return g_gl[i].ok ? &g_gl[i] : NULL;
    return NULL;
}

static int font_load(void) {
    static const char *const FILES[] = { "/system/fonts/Roboto-Regular.ttf", "/system/fonts/RobotoStatic-Regular.ttf",
                                         "/system/fonts/DroidSans.ttf", "/system/fonts/NotoSans-Regular.ttf" };
    unsigned char *ttf = NULL;
    for (size_t k = 0; k < sizeof FILES / sizeof FILES[0] && !ttf; k++) {
        FILE *f = fopen(FILES[k], "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        const long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        ttf = n > 0 ? malloc((size_t)n) : NULL;
        if (ttf && fread(ttf, 1, (size_t)n, f) != (size_t)n) { free(ttf); ttf = NULL; }
        fclose(f);
    }
    static stbtt_fontinfo fi;
    if (!ttf || !stbtt_InitFont(&fi, ttf, stbtt_GetFontOffsetForIndex(ttf, 0))) {
        fprintf(stderr, "ui: no system font; settings text will be missing\n");
        return 0;
    }
    const float sc = stbtt_ScaleForPixelHeight(&fi, SDF_PX);
    int asc, desc, gap;
    stbtt_GetFontVMetrics(&fi, &asc, &desc, &gap);
    g_asc = (float)asc * sc;
    unsigned char *atlas = calloc(ATLAS, ATLAS);
    int cps[110], n = 0;
    for (int c = 32; c < 127; c++) cps[n++] = c;
    cps[n++] = 0xB0;     /* degree */
    cps[n++] = 0x221E;   /* infinity */
    cps[n++] = 0xD7;     /* times */
    cps[n++] = 0x2039;   /* single angle quotes, the value arrows */
    cps[n++] = 0x203A;
    int px = 1, py = 1, shelf = 0;
    for (int i = 0; i < n; i++) {
        glyph *g = &g_gl[i];
        g->cp = cps[i];
        int adv, lsb, w = 0, h = 0, xo = 0, yo = 0;
        stbtt_GetCodepointHMetrics(&fi, cps[i], &adv, &lsb);
        g->adv = (float)adv * sc;
        unsigned char *bm = stbtt_FindGlyphIndex(&fi, cps[i]) || cps[i] == 32
                                ? stbtt_GetCodepointSDF(&fi, sc, cps[i], SDF_PAD, 128, 128.0f / SDF_PAD, &w, &h, &xo, &yo) : NULL;
        if (cps[i] == 32) { g->ok = 1; if (bm) stbtt_FreeSDF(bm, NULL); g->w = 0; continue; }
        if (!bm) continue;
        if (px + w + 1 >= ATLAS) { px = 1; py += shelf + 1; shelf = 0; }
        if (py + h + 1 >= ATLAS) { stbtt_FreeSDF(bm, NULL); break; }
        for (int y = 0; y < h; y++) memcpy(atlas + (py + y) * ATLAS + px, bm + y * w, (size_t)w);
        stbtt_FreeSDF(bm, NULL);
        g->ok = 1;
        g->xo = (float)xo; g->yo = (float)yo; g->w = (float)w; g->h = (float)h;
        g->u0 = (float)px / ATLAS; g->v0 = (float)py / ATLAS; g->u1 = (float)(px + w) / ATLAS; g->v1 = (float)(py + h) / ATLAS;
        px += w + 1;
        if (h > shelf) shelf = h;
    }
    g_ng = n;
    glGenTextures(1, &g_atlas);
    glBindTexture(GL_TEXTURE_2D, g_atlas);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8_, ATLAS, ATLAS, 0, GL_RED, GL_UNSIGNED_BYTE, atlas);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    free(atlas);
    return 1;
}

static int utf8(const char **s) {
    const unsigned char *p = (const unsigned char *)*s;
    int c = *p++;
    if (c >= 0xF0 && p[0] && p[1] && p[2]) { c = (c & 7) << 18 | (p[0] & 63) << 12 | (p[1] & 63) << 6 | (p[2] & 63); p += 3; }
    else if (c >= 0xE0 && p[0] && p[1]) { c = (c & 15) << 12 | (p[0] & 63) << 6 | (p[1] & 63); p += 2; }
    else if (c >= 0xC0 && p[0]) { c = (c & 31) << 6 | (p[0] & 63); p += 1; }
    *s = (const char *)p;
    return c;
}

static float text_w(const char *s, float size, float spacing) {
    const float k = size / SDF_PX;
    float w = 0;
    while (*s) { const glyph *g = find_glyph(utf8(&s)); if (g) w += g->adv * k + spacing; }
    return w;
}

/* align: 0 left, 1 centre, 2 right. y = top of the line. weight: 0 regular, ~0.08 bold */
static float text(float x, float y, float size, const char *s, col c, int align, float weight, float spacing) {
    if (!g_font_ok) return 0;
    const float k = size / SDF_PX, w = text_w(s, size, spacing);
    if (align == 1) x -= w / 2;
    else if (align == 2) x -= w;
    const float base = y + g_asc * k;
    while (*s) {
        const glyph *g = find_glyph(utf8(&s));
        if (!g) continue;
        if (g->w > 0) quad(x + g->xo * k, base + g->yo * k, g->w * k, g->h * k, 3, 0, 0, weight, c, g->u0, g->v0, g->u1, g->v1);
        x += g->adv * k + spacing;
    }
    return w;
}

static const char *VS =
GLSL_HEADER
"uniform vec2 V;\n"
"layout(location=0) in vec2 a_p; layout(location=1) in vec2 a_l; layout(location=2) in vec2 a_h;\n"
"layout(location=3) in vec4 a_k; layout(location=4) in vec4 a_c; layout(location=5) in vec2 a_uv;\n"
"out vec2 l; out vec2 h; out vec4 k; out vec4 c; out vec2 uv;\n"
"void main() { l = a_l; h = a_h; k = a_k; c = a_c; uv = a_uv;\n"
"  gl_Position = vec4(a_p.x / V.x * 2.0 - 1.0, 1.0 - a_p.y / V.y * 2.0, 0.0, 1.0); }\n";
static const char *FS =
GLSL_HEADER
"uniform sampler2D T;\n"
"in vec2 l; in vec2 h; in vec4 k; in vec4 c; in vec2 uv; out vec4 o;\n"
"float box(vec2 q, vec2 b, float r) { vec2 d = abs(q) - b + r; return length(max(d, 0.0)) + min(max(d.x, d.y), 0.0) - r; }\n"
"float tri(vec2 p, float r) {\n"   /* equilateral triangle, point up (y up), half side r: distance to its edge */
"  const float q = 1.7320508;\n"
"  p.x = abs(p.x) - r; p.y = p.y + r / q;\n"
"  if (p.x + q * p.y > 0.0) p = vec2(p.x - q * p.y, -q * p.x - p.y) / 2.0;\n"
"  p.x -= clamp(p.x, -2.0 * r, 0.0);\n"
"  return -length(p) * sign(p.y);\n"
"}\n"
"void main() {\n"
"  float a;\n"
"  if (k.y < 0.5) a = clamp(0.5 - box(l, h, k.x), 0.0, 1.0);\n"
"  else if (k.y < 1.5) a = clamp(0.5 - (abs(box(l, h - k.z * 0.5, max(k.x - k.z * 0.5, 0.0))) - k.z * 0.5), 0.0, 1.0);\n"
"  else if (k.y < 2.5) {\n"
"    float r = length(l), R = h.x, t = clamp(cos(atan(l.y, l.x) * 8.0) * 2.2, -1.0, 1.0) * 0.5 + 0.5;\n"
"    float d = max(r - R * (0.66 + 0.2 * t), R * 0.27 - r);\n"
"    a = clamp(0.5 - d, 0.0, 1.0);\n"
"  } else if (k.y < 3.5) {\n"
"    float s = texture(T, uv).r, w = max(fwidth(s), 0.0001) * 0.75, e = 0.5 - k.w;\n"
"    a = smoothstep(e - w, e + w, s);\n"
"  } else if (k.y < 4.5) {\n"                                   /* 4: triangle outline, point up */
"    float rs = (h.x - k.z) * 0.8;\n"
"    a = clamp(0.5 - (abs(tri(vec2(l.x, rs * 0.2 - l.y), rs)) - k.z * 0.5), 0.0, 1.0);\n"
"  } else if (k.y < 5.5) {\n"                                   /* 5: cross of two strokes */
"    vec2 q = abs(l); float d = abs(q.x - q.y) * 0.7071;\n"
"    d = max(d, max(q.x, q.y) - (h.x - k.z));\n"
"    a = clamp(0.5 - (d - k.z * 0.5), 0.0, 1.0);\n"
"  } else {\n"                                                  /* 6: filled arrow; k.w = quarter turns from up */
"    vec2 q = k.w < 0.5 ? vec2(l.x, -l.y) : k.w < 1.5 ? vec2(l.y, l.x) : k.w < 2.5 ? vec2(l.x, l.y) : vec2(l.y, -l.x);\n"
"    float rs = h.x * 0.62;\n"
"    a = clamp(0.5 - (tri(vec2(q.x, q.y + rs * 0.289), rs) - k.x), 0.0, 1.0);\n"
"  }\n"
"  o = vec4(c.rgb, c.a * a);\n"
"}\n";

static int gl_setup(void) {
    if (g_prog) return 1;
    if (g_gl_failed) return 0;
    g_prog = gl_program("ui", VS, FS);
    if (!g_prog) { g_gl_failed = 1; return 0; }
    u_view = glGetUniformLocation(g_prog, "V");
    glGenVertexArrays(1, &g_vao);
    glGenBuffers(1, &g_vbo);
    glBindVertexArray(g_vao);
    glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    const int st = (int)sizeof(vtx);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, st, (void *)0);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, st, (void *)(2 * sizeof(float)));
    glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, st, (void *)(4 * sizeof(float)));
    glEnableVertexAttribArray(3); glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, st, (void *)(6 * sizeof(float)));
    glEnableVertexAttribArray(4); glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, st, (void *)(10 * sizeof(float)));
    glEnableVertexAttribArray(5); glVertexAttribPointer(5, 2, GL_FLOAT, GL_FALSE, st, (void *)(14 * sizeof(float)));
    glBindVertexArray(0);
    g_font_ok = font_load();
    return 1;
}

static float ease(float t) { t = clampf(t, 0, 1); return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t); }

static void draw_osd(float u) {
    if (!C.osd) return;
    const int cur = g_osd_cur, n = g_osd_n[cur];
    if (n <= 0) return;
    const float s = (float)C.osd_size / 100.0f, a = (float)C.osd_alpha / 100.0f;
    const float pad = 14 * u * s, big = 40 * u * s, small = 21 * u * s, lh = 30 * u * s;
    const double fps = atof(g_osd[cur][0]);
    const int target = framerate_game_fps();
    const col fc = fps > 0 && fps < target * 0.9 ? TH->warn : WHITE;
    char head[64];
    snprintf(head, sizeof head, "%s", g_osd[cur][0]);
    float w = text_w(head, big, 0) + text_w("FPS", small, 2 * u * s) + 12 * u * s;
    for (int i = 1; i < n; i++) { const float lw = text_w(g_osd[cur][i], small, 1.5f * u * s); if (lw > w) w = lw; }
    const float bw = w + pad * 2 + 8 * u * s, bh = pad * 2 + big + (float)(n - 1) * lh;
    g_osd_w = bw; g_osd_h = bh;
    const box b = { C.osd_x * (float)g_cw, C.osd_y * (float)g_ch, bw, bh };
    rect(b, 12 * u * s, alpha(TH->osd_bg, a));
    rect((box){ b.x, b.y + 10 * u * s, 5 * u * s, b.h - 20 * u * s }, 2 * u * s, alpha(RED, a));
    if (dragging(TG_OSD)) ring(b, 12 * u * s, 3 * u * s, RED);
    float x = b.x + pad + 8 * u * s;
    const float hw = text(x, b.y + pad - 4 * u * s, big, head, alpha(fc, a), 0, 0.06f, 0);
    text(x + hw + 10 * u * s, b.y + pad + big - small - 6 * u * s, small, "FPS", alpha(GREY, a), 0, 0.04f, 2 * u * s);
    for (int i = 1; i < n; i++)
        text(x, b.y + pad + big + (float)(i - 1) * lh + 4 * u * s, small, g_osd[cur][i], alpha(GREY, a), 0, 0.02f, 1.5f * u * s);
}

static void draw_cog(float u) {
    if (g_open || !cog_visible()) return;
    const box b = cog_box();
    const float a = (float)C.cog_alpha / 100.0f, r = b.w / 2, cx = b.x + r, cy = b.y + r;
    const int drag = dragging(TG_COG);
    rect(b, r, alpha(TH->cog_bg, drag ? 1.0f : a));
    ring(b, r, 3 * u, drag ? RED : alpha(TH->cog_rim, a));
    gear(cx, cy, r * 0.62f, drag ? RED : alpha(WHITE, 0.92f * a + 0.08f));
}

/* text no wider than w: smaller first, then cut short */
static void text_fit(float x, float y, float size, const char *s, col c, int align, float weight, float spacing, float w) {
    char b[200];
    snprintf(b, sizeof b, "%s", s);
    const float full = text_w(b, size, spacing);
    if (full > w) {
        const float k = clampf(w / full, 0.72f, 1);
        y += size * (1 - k) * 0.5f;
        size *= k;
        for (size_t n = strlen(b); n > 4 && text_w(b, size, spacing) > w; n--) { memcpy(b + n - 4, "...", 4); }
    }
    text(x, y, size, b, c, align, weight, spacing);
}

/* The chosen settings row's hint in full, when the row has to cut it short (it stops at the value box) */
static const char *row_note(void) {
    static char b[300];
    b[0] = 0;
    if (is_list(g_tab) || g_sel[g_tab] >= TAB_LEN[g_tab]) return b;
    const int r = g_sel[g_tab], n = TAB_LEN[g_tab];
    const item *it = &TABS[g_tab][r];
    const layout L = lay(g_cw, g_ch, 1.0f);
    const float u = L.u;
    const box rb = row_box(&L, r, n), vb = value_box(&L, rb);
    const float size = rb.h <= 70 * u ? 18 * u : 20 * u;
    if (it->hint && text_w(it->hint, size, 0.5f * u) > vb.x - rb.x - 58 * u) snprintf(b, sizeof b, "%s", it->hint);
    return b;
}

/* The chosen row in full, for the ones the list has to cut short. */
static const char *list_note(void) {
    static char b[300];
    const int r = g_sel[g_tab];
    b[0] = 0;
    if (r >= list_len(g_tab)) return b;
    if (g_tab == T_MODS) {
        if (mk(r) == MR_EYEP) snprintf(b, sizeof b, "%s", EYEP_HINT);
        else if (mk(r) == MR_RACE) snprintf(b, sizeof b, "Changes your character's race. Pick one in the salon, then save it: it is written once, into this character only. Its parts stay as they are.");
        else if (mk(r) == MR_RACE_SAVE) snprintf(b, sizeof b, "Writes the race into your character. Then save the game as usual.");
        else if (mk(r) == MR_EYEP_SAVE) snprintf(b, sizeof b, "Writes the eyepatch into your character itself. Then save the game as usual. Until it is saved, only you see it.");
        else if (strlen(mods_hint(mi(r))) > 48) snprintf(b, sizeof b, "%s", mods_hint(mi(r)));
    }
    else if (r == 0) snprintf(b, sizeof b, "Your saves are copied first. Some cheats change a save for good.");
    else if (r >= 2) {
        const char *l = cheats_row_label(r - 2), *h = cheats_row_hint(r - 2);
        const int v = cheats_row_value(r - 2);
        const char *c = v ? cheats_row_choice(r - 2, v) : "";
        if (strlen(l) > 34 || (h && strlen(h) > 48) || strlen(c) > 16) snprintf(b, sizeof b, "%s%s%s%s%s", l, strlen(c) > 16 ? ": " : "", strlen(c) > 16 ? c : "", h ? "  -  " : "", h ? h : "");
    }
    return b;
}

static void draw_list(const layout *L) {
    const float u = L->u;
    const int t = g_tab, n = list_len(t);
    if (!n) {
        const float x = L->content.x + 34 * u, y = L->content.y + 60 * u;
        if (t == T_CHEATS) {
            text(x, y, 34 * u, "No cheat file found", WHITE, 0, 0.05f, 0.5f * u);
            text(x, y + 60 * u, 24 * u, "Put NPJH50332.ini in PPSSPP's PSP/Cheats folder,", GREY, 0, 0, 0.5f * u);
            text(x, y + 96 * u, 24 * u, "or in a folder named cheats next to GameData.", GREY, 0, 0, 0.5f * u);
        } else {
            text(x, y, 34 * u, "No mods yet", WHITE, 0, 0.05f, 0.5f * u);
            text(x, y + 60 * u, 24 * u, "Give each mod its own folder inside the mods folder", GREY, 0, 0, 0.5f * u);
            text(x, y + 96 * u, 24 * u, "next to GameData, then start the game again.", GREY, 0, 0, 0.5f * u);
            text(x, y + 150 * u, 24 * u, "README.txt in there says what a mod can hold.", GREY, 0, 0, 0.5f * u);
        }
        return;
    }
    for (int s = 0; s < LIST_ROWS && g_top[t] + s < n; s++) {
        const int r = g_top[t] + s;
        const box rb = list_box(L, s);
        if (list_head(t, r)) {
            char h[96];
            int k = 0;
            for (const char *p = cheats_row_label(r - 2); *p && k < 95; p++) h[k++] = *p >= 'a' && *p <= 'z' ? (char)(*p - 32) : *p;
            h[k] = 0;
            text(rb.x + 10 * u, rb.y + rb.h - 38 * u, 24 * u, h, RED, 0, 0.07f, 2.5f * u);
            rect((box){ rb.x + 10 * u, rb.y + rb.h - 4 * u, rb.w - 20 * u, 2 * u }, 0, alpha(RED, 0.35f));
            continue;
        }
        const int focus = r == g_sel[t];
        const char *label, *hint = NULL, *value;
        char note[96];
        int on = 0, ok = 1, warn = 0, action = 0;
        if (t == T_MODS && (mk(r) == MR_EYEP_SAVE || mk(r) == MR_RACE_SAVE)) {     /* the Save button: the lower half of its picker's card */
            const int race = mk(r) == MR_RACE_SAVE;
            const box vb = list_value(L, rb);
            rect((box){ rb.x, rb.y - 21 * u, rb.w, rb.h + 21 * u }, 12 * u, focus || g_sel[t] == r - 1 ? TH->row_focus : TH->row);
            if (focus) rect((box){ rb.x, rb.y + 14 * u, 6 * u, rb.h - 28 * u }, 3 * u, RED);
            text_fit(rb.x + 34 * u, rb.y + rb.h / 2 - 12 * u, 22 * u, race ? "Not saved yet: nothing has changed" : g_eyep_fail ? "Could not save on this character" : "Not saved yet: only you see it", TH->warn, 0, 0, 0.5f * u, vb.x - rb.x - 50 * u);
            rect(vb, 10 * u, TH->action_bg);
            text(vb.x + vb.w / 2, vb.y + vb.h / 2 - 16 * u, 28 * u, "SAVE", WHITE, 1, 0.08f, 3 * u);
            continue;
        }
        if (t == T_MODS && mk(r) == MR_RACE) {
            const int can = race_can_pick(), p = race_pick(), cur = race_current();
            static char rh[96];
            label = "Race"; ok = can; on = can && p > 0;
            value = p ? race_name(p - 1) : can ? "No change" : cur >= 0 ? race_name(cur) : "-";
            if (cur < 0) snprintf(rh, sizeof rh, "Load your character first");
            else snprintf(rh, sizeof rh, "This character is %s%s", race_name(cur), can ? ". Pick another, then save it" : ". Change it in the salon");
            hint = rh;
        } else if (t == T_MODS && mk(r) == MR_EYEP) {
            const int can = eyepatch_can_pick(), p = eyepatch_pick(), sv = eyepatch_saved_style();
            static char eh[96];
            label = "Eyepatch"; ok = can; on = can && p > 0;
            if (!can) { if (sv) snprintf(note, sizeof note, "Style %d", sv); value = sv ? note : "None"; }
            else if (p == 17) value = "Take off";
            else if (p) { snprintf(note, sizeof note, "Style %d", p); value = note; }
            else value = "None";
            if (sv) snprintf(eh, sizeof eh, "This character has Style %d saved%s", sv, can ? "" : ". Change it in the salon");
            else snprintf(eh, sizeof eh, "%s", can ? "Try one on, then save it to the character" : eyepatch_own() ? "This character already wears one from the salon's own list" : "Can be changed in the salon only");
            hint = eh;
        } else if (t == T_MODS) {
            const int m = mi(r);
            label = mods_label(m); hint = mods_hint(m); on = mods_enabled(m); value = on ? "On" : "Off";
            if (mods_restart(m)) { hint = "Restart the game to apply"; warn = 1; }
        } else if (r == 0) {
            label = "Use cheats"; on = cheats_on(); value = on ? "On" : "Off";
            hint = "Your saves are backed up first";
        } else if (r == 1) {
            label = "Switch every cheat off"; value = "ALL OFF"; action = 1;
            snprintf(note, sizeof note, "%d chosen%s", cheats_active(), cheats_active() && !cheats_on() ? ", waiting for Use cheats" : "");
            hint = note;
        } else {
            const int v = cheats_row_value(r - 2);
            label = cheats_row_label(r - 2); hint = cheats_row_hint(r - 2); on = v > 0; ok = cheats_row_ok(r - 2);
            value = !ok ? "-" : v ? cheats_row_choice(r - 2, v) : "Off";
        }
        rect(rb, 12 * u, focus ? TH->row_focus : TH->row);
        if (focus) rect((box){ rb.x, rb.y + 14 * u, 6 * u, rb.h - 28 * u }, 3 * u, RED);
        const box vb = list_value(L, rb);
        const float w = vb.x - rb.x - 50 * u, ty = rb.y + rb.h / 2 - (hint ? 34 : 17) * u;
        text_fit(rb.x + 34 * u, ty, 28 * u, label, !ok ? DIM : focus ? WHITE : TH->label, 0, 0.03f, 0.5f * u, w);
        if (hint) text_fit(rb.x + 34 * u, ty + 38 * u, 20 * u, hint, warn ? TH->warn : GREY, 0, 0, 0.5f * u, w);
        rect(vb, 10 * u, action ? TH->action_bg : on ? TH->tab_on : TH->chip);
        if (!action && ok) {
            text(vb.x + 26 * u, vb.y + vb.h / 2 - 17 * u, 30 * u, "\xE2\x80\xB9", focus ? RED : DIM, 0, 0.1f, 0);
            text(vb.x + vb.w - 26 * u, vb.y + vb.h / 2 - 17 * u, 30 * u, "\xE2\x80\xBA", focus ? RED : DIM, 2, 0.1f, 0);
        }
        text_fit(vb.x + vb.w / 2, vb.y + vb.h / 2 - 16 * u, 28 * u, value, on || action ? WHITE : GREY, 1, 0.05f, 0, vb.w - 100 * u);
    }
    if (n > LIST_ROWS) {     /* how far down the list */
        const box a = list_box(L, 0), z = list_box(L, LIST_ROWS - 1);
        const float x = L->content.x + L->content.w - 28 * u, h = z.y + z.h - a.y, part = (float)LIST_ROWS / (float)n;
        rect((box){ x, a.y, 8 * u, h }, 4 * u, TH->track);
        rect((box){ x, a.y + h * (float)g_top[t] / (float)n, 8 * u, h * part < 40 * u ? 40 * u : h * part }, 4 * u, RED);
    }
}

static void draw_bar(float a) {
    const box b = bar_box(a), vb = bar_value(b), mb = bar_more(b);
    const float u = b.h / 112.0f;
    rect(b, 16 * u, TH->sheet);
    ring(b, 16 * u, 2 * u, TH->edge);
    rect((box){ b.x + 20 * u, b.y + 26 * u, 6 * u, b.h - 52 * u }, 3 * u, RED);
    const int lst = is_list(g_tab), ok = !lst && g_sel[g_tab] < TAB_LEN[g_tab];
    const item *it = ok ? &TABS[g_tab][g_sel[g_tab]] : NULL;
    const int mrow = g_tab == T_MODS && g_sel[g_tab] < list_len(g_tab) ? g_sel[g_tab] : -1;
    text_fit(b.x + 44 * u, b.y + 22 * u, 30 * u, it ? it->label : mrow < 0 ? TAB_N[g_tab] : mk(mrow) == MR_EYEP ? "Eyepatch" : mk(mrow) == MR_EYEP_SAVE ? "Save eyepatch to character" : mk(mrow) == MR_RACE ? "Race" : mk(mrow) == MR_RACE_SAVE ? "Save race to character" : mods_label(mi(mrow)), WHITE, 0, 0.03f, 0.5f * u, vb.x - b.x - 64 * u);
    text_fit(b.x + 44 * u, b.y + 64 * u, 19 * u, it || mrow >= 0 ? "D-pad: choose and change   Triangle: full menu" : "Triangle: full menu", GREY, 0, 0, 0.5f * u, vb.x - b.x - 64 * u);
    if (g_tab == T_MODS && g_sel[g_tab] < list_len(g_tab)) {     /* a row of the Mods list: the eyepatch, or a mod's switch */
        const int r = g_sel[g_tab];
        char v[48];
        if (mk(r) == MR_RACE) {
            const int can = race_can_pick(), q = race_pick(), cur = race_current();
            snprintf(v, sizeof v, "%s", q ? race_name(q - 1) : can ? "No change" : cur >= 0 ? race_name(cur) : "Salon only");
        }
        else if (mk(r) == MR_RACE_SAVE) snprintf(v, sizeof v, "SAVE");
        else if (mk(r) == MR_EYEP) {
            const int can = eyepatch_can_pick(), q = can ? eyepatch_pick() : eyepatch_saved_style();
            if (q == 17) snprintf(v, sizeof v, "Take off"); else if (q) snprintf(v, sizeof v, "Style %d", q); else snprintf(v, sizeof v, can ? "None" : "Salon only");
        }
        else if (mk(r) == MR_EYEP_SAVE) snprintf(v, sizeof v, "SAVE");
        else snprintf(v, sizeof v, "%s", mods_enabled(mi(r)) ? "On" : "Off");
        rect(vb, 10 * u, TH->chip);
        text(vb.x + 26 * u, vb.y + vb.h / 2 - 17 * u, 30 * u, "\xE2\x80\xB9", RED, 0, 0.1f, 0);
        text(vb.x + vb.w - 26 * u, vb.y + vb.h / 2 - 17 * u, 30 * u, "\xE2\x80\xBA", RED, 2, 0.1f, 0);
        text(vb.x + vb.w / 2, vb.y + vb.h / 2 - 16 * u, 28 * u, v, WHITE, 1, 0.05f, 0);
    }
    if (it) {
        char v[48];
        value_text(it, v, sizeof v);
        rect(vb, 10 * u, it->kind == K_ACTION ? TH->action_bg : TH->chip);
        if (it->kind == K_ACTION) text(vb.x + vb.w / 2, vb.y + vb.h / 2 - 15 * u, 26 * u, it->id == I_SAVE_IMPORT ? "IMPORT" : it->id == I_SAVE_KEYS || it->id == I_TEX_INSTALL ? "CHOOSE" : "RESET", WHITE, 1, 0.08f, 3 * u);
        else {
            text(vb.x + 26 * u, vb.y + vb.h / 2 - 17 * u, 30 * u, "\xE2\x80\xB9", RED, 0, 0.1f, 0);
            text(vb.x + vb.w - 26 * u, vb.y + vb.h / 2 - 17 * u, 30 * u, "\xE2\x80\xBA", RED, 2, 0.1f, 0);
            text(vb.x + vb.w / 2, vb.y + vb.h / 2 - 16 * u, 28 * u, v, WHITE, 1, 0.05f, 0);
        }
    }
    rect(mb, 14 * u, TH->close_bg);
    text(mb.x + mb.w / 2 - 9 * u, mb.y + mb.h / 2 - 22 * u, 38 * u, "\xE2\x80\xBA", WHITE, 1, 0.1f, 0);
    text(mb.x + mb.w / 2 + 9 * u, mb.y + mb.h / 2 - 22 * u, 38 * u, "\xE2\x80\xBA", WHITE, 1, 0.1f, 0);
}

static void draw_panel(float slide) {
    /* collapsed (g_mini): the panel slides out as the bar comes up, and the dimming lifts */
    const float mt = (float)((double)(now_ns() - g_mini_t0) / 1e6);
    const float c = g_mini ? ease(mt / 260.0f) : 1.0f - ease(mt / 220.0f);
    if (c > 0.001f) draw_bar(c * slide);
    slide *= 1.0f - c;
    if (slide <= 0.001f) return;
    const layout L = lay(g_cw, g_ch, slide);
    const float u = L.u;
    /* scrim */
    rect((box){ 0, 0, (float)g_cw, (float)g_ch }, 0, (col){ 0, 0, 0, 0.55f * slide });
    /* sheet */
    rect(L.panel, 0, TH->sheet);
    rect(L.rail, 0, TH->rail);
    rect((box){ L.panel.x + L.panel.w - 3 * u, 0, 3 * u, (float)g_ch }, 0, TH->edge);
    /* header: red mark, title, subtitle, close */
    rect((box){ L.panel.x + 36 * u, 34 * u, 8 * u, 60 * u }, 2 * u, RED);
    text(L.panel.x + 64 * u, 22 * u, 46 * u, "SETTINGS", WHITE, 0, 0.08f, 4 * u);
    text(L.panel.x + 66 * u, 80 * u, 22 * u, "PHANTASY STAR PORTABLE 2 \xE2\x88\x9E", GREY, 0, 0.0f, 3 * u);
    rect((box){ L.header.x, L.header.h - 3 * u, L.header.w, 3 * u }, 0, RED);
    const float xc = L.close.x + L.close.w / 2, yc = L.close.y + L.close.h / 2;
    rect(L.close, 14 * u, TH->close_bg);
    text(xc, yc - 26 * u, 44 * u, "\xC3\x97", WHITE, 1, 0.0f, 0);
    rect(L.mini, 14 * u, TH->close_bg);   /* collapse to the bar */
    text(L.mini.x + L.mini.w / 2 - 9 * u, L.mini.y + L.mini.h / 2 - 22 * u, 38 * u, "\xE2\x80\xB9", WHITE, 1, 0.1f, 0);
    text(L.mini.x + L.mini.w / 2 + 9 * u, L.mini.y + L.mini.h / 2 - 22 * u, 38 * u, "\xE2\x80\xB9", WHITE, 1, 0.1f, 0);
    /* tabs */
    for (int t = 0; t < T_N; t++) {
        const box b = L.tab[t];
        const int on = t == g_tab;
        if (on) {
            rect(b, 10 * u, TH->tab_on);
            rect((box){ b.x, b.y + 16 * u, 6 * u, b.h - 32 * u }, 3 * u, RED);
        }
        text(b.x + 30 * u, b.y + b.h / 2 - 16 * u, 27 * u, TAB_N[t], on ? WHITE : GREY, 0, on ? 0.07f : 0.02f, 2.5f * u);
    }
    text(L.rail.x + 30 * u, (float)g_ch - 154 * u, 20 * u, "Triangle   collapse", DIM, 0, 0, 1.5f * u);
    text(L.rail.x + 30 * u, (float)g_ch - 120 * u, 20 * u, "L / R   switch tab", DIM, 0, 0, 1.5f * u);
    text(L.rail.x + 30 * u, (float)g_ch - 86 * u, 20 * u, "Circle   close", DIM, 0, 0, 1.5f * u);
    text(L.rail.x + 30 * u, (float)g_ch - 52 * u, 20 * u, "Select + Start   open", DIM, 0, 0, 1.5f * u);
    /* rows */
    if (is_list(g_tab)) draw_list(&L);
    const int n = TAB_LEN[g_tab];
    for (int r = 0; r < n; r++) {
        if (!row_shown(&L, r, n)) continue;
        const item *it = &TABS[g_tab][r];
        const box rb = row_box(&L, r, n);
        const int focus = r == g_sel[g_tab];
        rect(rb, 12 * u, focus ? TH->row_focus : TH->row);
        if (focus) rect((box){ rb.x, rb.y + 14 * u, 6 * u, rb.h - 28 * u }, 3 * u, RED);
        const int restart = it->id == I_SCALE && M->render_scale != M->render_scale_now;
        const char *hint = restart ? "Restart the game to apply" : it->hint;
        const int small = rb.h <= 70 * u;   /* a long page: smaller text keeps both lines */
        const int two = hint && rb.h > 52 * u;
        const float ty = rb.y + rb.h / 2 - (two ? small ? 28 : 34 : 17) * u;
        text(rb.x + 34 * u, ty, (two && small ? 26 : 30) * u, it->label, focus ? WHITE : TH->label, 0, 0.03f, 0.5f * u);
        const box vb = value_box(&L, rb);
        if (two) text_fit(rb.x + 34 * u, ty + (small ? 32 : 40) * u, (small ? 18 : 20) * u, hint, restart ? TH->warn : GREY, 0, 0, 0.5f * u,
                          vb.x - rb.x - 58 * u);   /* stops at the value box; the chosen row's hint is in full at the bottom */
        char v[48];
        value_text(it, v, sizeof v);
        if (it->kind == K_SLIDER) {
            const float f = (float)(get_val(it->id) - it->lo) / (float)(it->hi - it->lo);
            const float x0 = vb.x + 10 * u, x1 = vb.x + vb.w - 150 * u, cy = vb.y + vb.h / 2;
            rect((box){ x0, cy - 4 * u, x1 - x0, 8 * u }, 4 * u, TH->track);
            rect((box){ x0, cy - 4 * u, (x1 - x0) * f, 8 * u }, 4 * u, RED);
            rect((box){ x0 + (x1 - x0) * f - 14 * u, cy - 14 * u, 28 * u, 28 * u }, 14 * u, WHITE);
            text(vb.x + vb.w - 10 * u, cy - 16 * u, 28 * u, v, WHITE, 2, 0.04f, 0);
        } else if (it->kind == K_ACTION) {
            rect(vb, 10 * u, TH->action_bg);
            text(vb.x + vb.w / 2, vb.y + vb.h / 2 - 15 * u, 26 * u, it->id == I_SAVE_IMPORT ? "IMPORT" : it->id == I_SAVE_KEYS || it->id == I_TEX_INSTALL ? "CHOOSE" : "RESET", WHITE, 1, 0.08f, 3 * u);
        } else {
            rect(vb, 10 * u, TH->chip);
            text(vb.x + 26 * u, vb.y + vb.h / 2 - 17 * u, 30 * u, "\xE2\x80\xB9", focus ? RED : DIM, 0, 0.1f, 0);
            text(vb.x + vb.w - 26 * u, vb.y + vb.h / 2 - 17 * u, 30 * u, "\xE2\x80\xBA", focus ? RED : DIM, 2, 0.1f, 0);
            text(vb.x + vb.w / 2, vb.y + vb.h / 2 - 16 * u, 28 * u, v, WHITE, 1, 0.05f, 0);
        }
    }
    if (!is_list(g_tab) && n > page_rows(&L, n)) {   /* scroll bar: the page is longer than the screen */
        const int v = page_rows(&L, n), t = page_top(&L, n);
        const float y0 = L.content.y + 24 * u, h = L.content.h - 112 * u - 10 * u;
        rect((box){ L.content.x + L.content.w - 18 * u, y0, 6 * u, h }, 3 * u, TH->track);
        rect((box){ L.content.x + L.content.w - 18 * u, y0 + h * (float)t / (float)n, 6 * u, h * (float)v / (float)n }, 3 * u, RED);
    }
    text_fit(L.content.x + 34 * u, (float)g_ch - 70 * u, 21 * u, is_list(g_tab) ? list_note()[0] ? list_note() : "D-pad: choose and change   Cross: change   Touch: drag to scroll, tap to change"
                                                                                   : row_note()[0] ? row_note() : "D-pad: choose and change   Cross: change   Touch: tap a value, drag a slider",
         (is_list(g_tab) ? list_note()[0] : row_note()[0]) ? GREY : DIM, 0, 0, 0.5f * u, L.content.w - 80 * u);
}

/* The on-screen pad: PSP-style keys. Dark glass buttons with a light rim; the four action buttons carry their
   symbol in its own colour, the direction keys an arrow, the rest their name. A colour preset tints all of it. */
typedef struct { float cx, cy, rx, ry, r, g, b; int pressed; } pad_view;
extern int sdl_pad_view(pad_view *v, int max, float knob[4], float *alpha, int *preset);
static void draw_pad(float u) {
    enum { PV_STICK, PV_UP, PV_DOWN, PV_LEFT, PV_RIGHT, PV_TRI, PV_CIR, PV_CRO, PV_SQU, PV_L, PV_R, PV_SELECT, PV_START, PV_PSP,
           PV_L2 = PV_PSP, PV_R2, PV_L3, PV_R3, PV_RSTICK, PV_N };
    static const float PRESET[][3] = { { 0, 0, 0 }, { 1.0f, 1.0f, 1.0f }, { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.85f, 0.1f }, { 0.2f, 0.9f, 1.0f }, { 1.0f, 0.4f, 0.75f } };
    pad_view v[PV_N];
    float knob[4], base;
    int pre;
    const int nv = sdl_pad_view(v, PV_N, knob, &base, &pre);
    if (nv < PV_PSP) return;
    const int full = nv == PV_N;
    const int last = full ? PV_RSTICK : PV_PSP;
    if (pre < 0 || pre >= (int)(sizeof PRESET / sizeof PRESET[0])) pre = 0;
    const int dark = pre == 2;                            /* the black preset: light glass under black marks */
    const col ink = pre ? (col){ PRESET[pre][0], PRESET[pre][1], PRESET[pre][2], 1 } : (col){ 0.93f, 0.94f, 0.96f, 1 };
    const col glass = dark ? (col){ 0.9f, 0.9f, 0.92f, 1 } : (col){ 0.03f, 0.035f, 0.05f, 1 };
    const float th = 3.0f * u < 1.5f ? 1.5f : 3.0f * u;   /* rim and symbol stroke */
    #define A(x) ((x) > 1.0f ? 1.0f : (x))
    for (int i = PV_UP; i < last; i++) {
        const pad_view *c = &v[i];
        const int face = i >= PV_TRI && i <= PV_SQU;
        const col own = pre ? ink : (col){ c->r, c->g, c->b, 1 };   /* the symbol's own colour */
        const float on = c->pressed ? 1.0f : 0.0f;
        const box b = { c->cx - c->rx, c->cy - c->ry, 2 * c->rx, 2 * c->ry };
        const int round = face || i == PV_L3 || i == PV_R3;
        const float rad = round ? c->rx : i >= PV_L ? c->ry : c->rx * 0.34f;
        rect(b, rad, alpha(glass, A(base * 0.62f)));
        if (c->pressed) rect(b, rad, alpha(face ? own : ink, A(base * 0.75f)));
        const char *name = NULL;
        ring(b, rad, th, alpha(face && c->pressed ? own : ink, A(base * (0.85f + 0.6f * on))));
        const col mark = c->pressed ? (dark ? (col){ 1, 1, 1, 1 } : (col){ 0.02f, 0.02f, 0.03f, 1 }) : (face ? own : ink);
        const col m = alpha(mark, A(base * 1.9f));
        const float sr = c->rx * 0.46f, st = c->rx * 0.16f;
        switch (i) {
        case PV_TRI: tri_line(c->cx, c->cy, sr * 1.12f, st, m); break;
        case PV_CIR: ring((box){ c->cx - sr, c->cy - sr, 2 * sr, 2 * sr }, sr, st, m); break;
        case PV_CRO: cross_line(c->cx, c->cy, sr * 0.88f, st, m); break;
        case PV_SQU: ring((box){ c->cx - sr * 0.9f, c->cy - sr * 0.9f, 1.8f * sr, 1.8f * sr }, st * 0.5f, st, m); break;
        case PV_UP: arrow(c->cx, c->cy, c->rx * 0.42f, 0, th * 0.6f, m); break;
        case PV_RIGHT: arrow(c->cx, c->cy, c->rx * 0.42f, 1, th * 0.6f, m); break;
        case PV_DOWN: arrow(c->cx, c->cy, c->rx * 0.42f, 2, th * 0.6f, m); break;
        case PV_LEFT: arrow(c->cx, c->cy, c->rx * 0.42f, 3, th * 0.6f, m); break;
        case PV_L: name = full ? "L1" : "L"; break;
        case PV_R: name = full ? "R1" : "R"; break;
        case PV_L2: name = "L2"; break;
        case PV_R2: name = "R2"; break;
        case PV_L3: name = "L3"; break;
        case PV_R3: name = "R3"; break;
        case PV_SELECT: name = "SELECT"; break;
        case PV_START: name = "START"; break;
        default: break;
        }
        if (name) {   /* fitted to the button: short names by height, long ones by width */
            float sz = c->ry * (round ? 0.95f : name[2] ? (name[3] ? 0.92f : 1.05f) : 1.15f);
            const float sp = name[2] && name[3] ? sz * 0.06f : 0;
            const float w = text_w(name, sz, sp), room = c->rx * 1.62f;
            if (w > room) sz *= room / w;
            text(c->cx, c->cy - sz * 0.6f, sz, name, m, 1, 0.06f, sp);
        }
    }
    /* the analog sticks: a well with a rim, and the cap that follows the thumb */
    for (int k = 0; k < (full ? 2 : 1); k++) {
        const pad_view *s = &v[k ? PV_RSTICK : PV_STICK];
        const float kx = knob[k * 2], ky = knob[k * 2 + 1];
        const box well = { s->cx - s->rx, s->cy - s->ry, 2 * s->rx, 2 * s->ry };
        rect(well, s->rx, alpha(glass, A(base * 0.38f)));
        ring(well, s->rx, th * 1.6f, alpha(ink, A(base * 0.8f)));
        const float kr = s->rx * 0.47f, cx = s->cx + kx * s->rx * 0.6f, cy = s->cy + ky * s->ry * 0.6f;
        const int moved = kx != 0 || ky != 0;
        rect((box){ cx - kr, cy - kr, 2 * kr, 2 * kr }, kr, alpha(moved ? ink : glass, A(base * (moved ? 0.9f : 0.8f))));
        ring((box){ cx - kr, cy - kr, 2 * kr, 2 * kr }, kr, th, alpha(ink, A(base * 1.5f)));
        ring((box){ cx - kr * 0.55f, cy - kr * 0.55f, 1.1f * kr, 1.1f * kr }, kr * 0.55f, th * 0.7f, alpha(moved ? glass : ink, A(base * 0.9f)));
    }
    #undef A
}

void ui_draw(int cw, int ch) {
    g_cw = cw > 0 ? cw : 1; g_ch = ch > 0 ? ch : 1;
    static int pin_n;
    if (pin_n++ % 300 == 0) perf_pin_self(PERF_ROLE_RENDER);
    if (!gl_setup()) return;
    const float u = (float)(cw < ch ? cw : ch) / 1080.0f;
    const float t = (float)((double)(now_ns() - g_anim_t0) / 1e6);
    const float slide = g_open ? ease(t / 220.0f) : 1.0f - ease(t / 160.0f);
    g_nv = 0;
    draw_pad(u);
    draw_osd(u);
    draw_cog(u);
    if (slide > 0.001f) draw_panel(slide);
    if (!g_nv) return;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, cw, ch);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glColorMask(1, 1, 1, 1);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA_, GL_ONE_MINUS_SRC_ALPHA_, 1 /* ONE */, GL_ONE_MINUS_SRC_ALPHA_);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    glUseProgram(g_prog);
    glUniform2f(u_view, (float)cw, (float)ch);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_atlas);
    glBindSampler(0, 0);
    glBindVertexArray(g_vao);
    glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(g_nv * (int)sizeof(vtx)), g_v, GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, g_nv);
    glBindVertexArray(0);
    glDisable(GL_BLEND);
    gl_ge_state_reset();
}
