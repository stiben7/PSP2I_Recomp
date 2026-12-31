/* Android in-game UI: a settings panel that slides in from the left, a floating settings button
   and a performance overlay, drawn with OpenGL ES at the screen's own resolution.

   Look: Phantasy Star Portable 2 Infinity's menus -- near-black panels, grey rows, white text and
   a red accent. Text is the system's Roboto, drawn from a signed-distance-field atlas so it stays
   sharp at every size.

   Threads: ui_frame and ui_touch run on the game thread (input, settings); ui_draw runs on the
   render thread and only reads that state. GL is touched in ui_draw alone. */
#include "multi.h"
#include "hitch.h"
#include "compose.h"
#include "psu_music.h"
#include "psu_import.h"
#include "psu_sfx.h"
#include "enemy_pitch.h"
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
#include "tint_mod.h"
#include "name_mod.h"
extern int g_r3_lock;   /* sdl_main.c: R3 sends L */
#include <string.h>

#include "game_kb.h"
#include "buttons.h"
#include "terrain.h"
void gl_ge_reload_pack(void);   /* gl_ge.c */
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
    int btype;                        /* button signs: BTYPE_PS, BTYPE_XBOX */
    int kbd;                          /* 1 our keyboard in the game, 0 its own */
    int kbb;                          /* the button that opens the chat: 0 off, 1 auto (hidden with a gamepad), 2 on */
    float fw_x, fw_y;                 /* the small window of the colours, eyepatch and race: its middle and its top, 0..1 */
    float kbb_x, kbb_y;               /* centre, 0..1; size and opacity are the settings button's */
    int dump, hdui;                   /* dump new textures; HD UI (menus, icons, text) */
    int shadows;                      /* 0 off (the game's round ones), 1 low, 2 high */
    int char_light;                   /* 0 off, 1 soft, 2 full */
    int refl;                         /* reflections: 0 off, 1 low, 2 medium, 3 high */
    int glow;                         /* strength in percent, 0 off */
    int color_filter;                 /* 0 off, 1 Natural, 2 Enhanced, 3 PSU less, 4 PSU accurate */
    int rounding;                             /* models rounded on the GPU */
    int sun;                                  /* sun shading on the areas: 0 off, 1 gentle, 2 strong */
    int aspect;                               /* shape of the picture: ASPECT_T */
    int curtain;                              /* dark curtain: 0 as the game, 1 removed */
    int lift;                                 /* lift dark areas: 0 off, 1 gentle, 2 strong */
    int roomlt;                               /* room lights: the room's own light pass strengthened: 0 off, 1 gentle (x2), 2 strong (x3) */
    int photon;                               /* weapon photon light on the ground: 0 off, 1 on */
    int cloud;                                /* cloud shadows on the ground: 0 off, 1 gentle, 2 strong */
    int sh_obj, sh_con, ao, sh_src;           /* object shadows, contact shadows; ambient occlusion 0 to 2 */
    int enemy_pitch;                  /* enemy sounds at a new pitch each time, as in PSU (off: the game's) */
    int psu_effects;                  /* sound effects from psu_sounds.bin (off: the game's) */
    int psu_music;                    /* music from the player's own PSU files (off: the game's) */
    int movies_hd;                    /* HD movie replacement (off: the original movies) */
    int models;                       /* character models: 0 simple (the game), 1 detailed (the salon's) */
    int npcm;                         /* NPC models: 0 simple, 1 detailed (the story NPCs' larger _0 models) */
    int terrain;                      /* Terrain detail: 0 simple, 1 detailed (PSU's fuller maps, from terrain/terrain.p2tr) */
    int enm;                          /* Enemy models: 0 simple, 1 detailed (PSU's meshes, from enemy_models/enemies.p2ov) */
    int wpd;                          /* Weapon detail: 0 simple, 1 detailed (PSU's models, from weapon_models/weapons.p2ov) */
    int etex;                         /* Textures, one below the engine's: -1 very low (the PSP's), 0 low (the old pack), 1 medium (SeedVR2), 2 high (ChatGPT) */
    int hair_shine;                   /* band of light on hair, percent, 0 off; starts at 50 (below) */
    int armor_glow;                   /* armor lines in the Glow effect, percent: 50 as before this slider, 0 none, 100 double */
    int face_shading;                 /* deeper painted shading + shape shading on faces, percent, 0 off; starts at 80 */
    int eyepatch;                     /* Deuman eyepatch over the player's own ears: 0 off, 1-16 the style */
    int lock_strafe;                  /* locked on: 1 side-step (the game's way), 0 run freely */
    int dpad_pal;                     /* direction keys in play: 0 camera (the game's way), 1 Up/Down step the weapon palette */
} C = { 0, 1, 0, 0, 1, 1, 1, 1, 0, 100, 80, 0.012f, 0.02f, 2, 100, 70, 0.955f, 0.09f, 1, 1, 0, 1, .hair_shine = 50, .face_shading = 80, .armor_glow = 50, .lock_strafe = 1, .enemy_pitch = 1, .kbd = 1, .kbb = 2, .kbb_x = 0.364f, .kbb_y = 0.083f, .fw_x = 1.0f, .fw_y = 0.30f };

#define ASPECTS 8
static const struct { const char *ini, *name; float r; } ASPECT_T[ASPECTS] = {
    { "game", "16:9", 0.0f }, { "16:10", "16:10", 1.6f }, { "3:2", "3:2", 1.5f }, { "4:3", "4:3", 4.0f / 3.0f },
    { "18:9", "18:9", 2.0f }, { "20:9", "20:9", 20.0f / 9.0f }, { "21:9", "21:9", 21.0f / 9.0f }, { "stretch", "Stretch", -1.0f } };
static void aspect_apply(void) { const float r = ASPECT_T[C.aspect >= 0 && C.aspect < ASPECTS ? C.aspect : 0].r; gl_ge_set_aspect(r > 0.0f ? r : 0.0f); }
float ui_aspect(float window) { const float r = ASPECT_T[C.aspect >= 0 && C.aspect < ASPECTS ? C.aspect : 0].r; return r < 0.0f ? window : r; }

static menu_state *M;

static const char *const SHADOW_N[] = { "Off", "Low", "High" };
static const char *const AA_N[] = { "Off", "FXAA" };
static const int ANISO_V[] = { 1, 2, 4, 8, 16 };
static const char *const ANISO_N[] = { "Off", "2x", "4x", "8x", "16x" };
static const char *const TEXF_N[] = { "Game", "Smooth", "Sharp" };
static const char *const DRAWD_N[] = { "Normal", "Far" };
static const char *const MODELS_N[] = { "Simple", "Detailed" };
static const char *const ETEX_N[] = { "Very Low", "Low", "Medium", "High" };
static const char *const SCALE_N[] = { "Native (272p)", "408p (1.5x)", "544p (2x)", "612p", "720p", "1080p", "1440p" };
static const char *const FPS_N[] = { "30", "60", "120" };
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
    else if ((v = val(l, "aspect_ratio"))) { for (int i = 0; i < ASPECTS; i++) if (!strncmp(v, ASPECT_T[i].ini, strlen(ASPECT_T[i].ini))) C.aspect = i; aspect_apply(); }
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
    else if ((v = val(l, "debug_solid"))) gl_ge_debug_solid(atoi(v));
    else if ((v = val(l, "debug_skip"))) gl_ge_debug_skip(atoi(v));
    else if ((v = val(l, "debug_cover"))) gl_ge_debug_cover(atoi(v));
#ifdef SDL_PLATFORM_ANDROID
    else if ((v = val(l, "debug_queue"))) { extern volatile int g_swap_want; g_swap_want = atoi(v); }
    else if ((v = val(l, "debug_pictures"))) { extern volatile int g_pq_max; g_pq_max = atoi(v) == 1 ? 1 : atoi(v) == 2 ? 2 : 0; }   /* 0: as needed */
    else if ((v = val(l, "debug_refresh"))) { extern volatile int g_refresh_on; g_refresh_on = atoi(v); }
#endif
    else if ((v = val(l, "debug_hz"))) { const double hz = atof(v); psp_sched_set_refresh(hz > 20 ? (uint64_t)(1e9 / hz) : 0, 1000000000u); }   /* stand in for a screen of that rate */
    else if ((v = val(l, "debug_phase"))) psp_sched_refresh_phase(atoi(v));
    else if ((v = val(l, "debug_screen"))) { extern volatile int g_screen_scale; g_screen_scale = atoi(v); }
    else if ((v = val(l, "debug_lean"))) gl_ge_debug_lean(atoi(v));
    else if ((v = val(l, "debug_rows"))) { if (atoi(v) >= 272 && atoi(v) <= 1440) gl_ge_debug_rows(atoi(v)); }
    else if ((v = val(l, "debug_tall"))) gl_ge_debug_tall(atoi(v) != 0);
    else if ((v = val(l, "debug_keepdepth"))) gl_ge_debug_keepdepth(atoi(v) != 0);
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
    else if ((v = val(l, "terrain_detail"))) { C.terrain = !strncmp(v, "detailed", 8); terrain_set(C.terrain); }
    else if ((v = val(l, "enemy_models"))) { C.enm = !strncmp(v, "detailed", 8); g_enemy_models_detailed = C.enm; }
    else if ((v = val(l, "weapon_detail"))) { C.wpd = !strncmp(v, "detailed", 8); g_weapon_detail = C.wpd; }
    else if ((v = val(l, "npc_models"))) { C.npcm = !strncmp(v, "detailed", 8); g_npc_models_detailed = C.npcm; }
    else if ((v = val(l, "textures"))) { C.etex = !strncmp(v, "high", 4) ? 2 : !strncmp(v, "medium", 6) ? 1 : !strncmp(v, "very_low", 8) ? -1 : 0; texpack_set_textures(C.etex + 1); }
    else if ((v = val(l, "enemy_textures"))) { C.etex = !strncmp(v, "high", 4) ? 2 : !strncmp(v, "medium", 6) ? 1 : 0; texpack_set_textures(C.etex + 1); }   /* the older key */
    else if ((v = val(l, "character_models"))) { C.models = !strncmp(v, "detailed", 8); g_char_models_detailed = C.models; }
    else if ((v = val(l, "frame_step"))) C.step_fixed = strncmp(v, "adaptive", 8) != 0;
    else if ((v = val(l, "ui_theme"))) C.theme = !strncmp(v, "classic", 7);
    else if ((v = val(l, "gpu_vertex"))) C.gpuv = strncmp(v, "off", 3) != 0;
    else if ((v = val(l, "texture_dump"))) C.dump = strncmp(v, "on", 2) == 0;
    else if ((v = val(l, "text_keyboard"))) C.kbd = strncmp(v, "game", 4) != 0;
    else if ((v = val(l, "hd_ui"))) C.hdui = strncmp(v, "off", 3) != 0;
    else if ((v = val(l, "enemy_pitch"))) { C.enemy_pitch = !strncmp(v, "on", 2); enemy_pitch_enable(C.enemy_pitch); }
    else if ((v = val(l, "psu_effects"))) { C.psu_effects = !strncmp(v, "on", 2); psu_sfx_enable(C.psu_effects); }
    else if ((v = val(l, "psu_music"))) { C.psu_music = !strncmp(v, "on", 2); psu_music_enable(C.psu_music); }
    else if ((v = val(l, "hd_movies"))) C.movies_hd = !strncmp(v, "on", 2);
    else if ((v = val(l, "pin_threads"))) C.pin = strncmp(v, "off", 3) != 0;
    else if ((v = val(l, "overlay"))) C.osd = !strncmp(v, "full", 4) ? 2 : !strncmp(v, "off", 3) ? 0 : 1;
    else if ((v = val(l, "overlay_size"))) C.osd_size = atoi(v);
    else if ((v = val(l, "overlay_opacity"))) C.osd_alpha = atoi(v);
    else if ((v = val(l, "overlay_pos"))) sscanf(v, "%f,%f", &C.osd_x, &C.osd_y);
    else if ((v = val(l, "settings_button"))) C.cog = !strncmp(v, "off", 3) ? 0 : !strncmp(v, "auto", 4) ? 1 : 2;
    else if ((v = val(l, "button_type"))) { const int cl = strstr(v, "colour") != NULL; C.btype = !strncmp(v, "xbox", 4) ? cl ? BTYPE_XBOX_COLOUR : BTYPE_XBOX : cl ? BTYPE_PS_COLOUR : BTYPE_PS; }
    else if ((v = val(l, "chat_button"))) C.kbb = !strncmp(v, "off", 3) ? 0 : !strncmp(v, "auto", 4) ? 1 : 2;
    else if ((v = val(l, "text_colors"))) {   /* the player's own, newest first */
        for (int i = 0; i < GKB_OWN; i++) {
            char *e;
            const long c = strtol(v, &e, 16);
            if (e == v || c < 0 || c > 0xFFFFFF) break;
            gkb_own_set(i, (int)c);
            v = *e == ',' ? e + 1 : e;
        }
    }
    else if ((v = val(l, "float_window"))) { int on = 0; sscanf(v, "%f,%f,%d", &C.fw_x, &C.fw_y, &on); gkb_set_float(on); }
    else if ((v = val(l, "chat_button_pos"))) sscanf(v, "%f,%f", &C.kbb_x, &C.kbb_y);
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

static const char *const OWNED[] = { "shadows=", "object_shadows=", "character_lighting=", "reflections=", "contact_shadows=", "shadow_light=", "sun_shading=", "cloud_shadows=", "photon_light=", "room_lights=", "dark_lift=", "dark_curtain=", "aspect_ratio=", "enemy_models=", "weapon_detail=", "terrain_detail=", "eyepatch=", "rounding=", "ambient_occlusion=", "glow=", "hair_shine=", "armor_glow=", "face_shading=", "color_filter=", "anti_aliasing=", "anisotropy=", "texture_filter=", "draw_distance=", "character_models=", "textures=", "enemy_textures=", "npc_models=", "frame_step=",
                                     "pin_threads=", "gpu_vertex=", "ui_theme=", "texture_dump=", "hd_ui=", "text_keyboard=", "game_font=", "hd_movies=", "psu_music=", "psu_effects=", "enemy_pitch=", "overlay=", "overlay_size=", "overlay_opacity=", "overlay_pos=",
                                     "touch_layout=", "button_type=", "chat_button=", "chat_button_pos=", "text_colors=", "settings_button=", "settings_button_size=", "settings_button_opacity=",
                                     "settings_button_pos=", "touch_controls=", "menu_combo=", "touch=", "target_lock=", "r3_button=", "lock_strafe=", "dpad_in_play=", "float_window=" };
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
    fprintf(f, "aspect_ratio=%s\n", ASPECT_T[clampi(C.aspect, 0, ASPECTS - 1)].ini);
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
    fprintf(f, "weapon_detail=%s\n", C.wpd ? "detailed" : "simple");
    fprintf(f, "terrain_detail=%s\n", C.terrain ? "detailed" : "simple");
    fprintf(f, "textures=%s\n", C.etex == 2 ? "high" : C.etex == 1 ? "medium" : C.etex < 0 ? "very_low" : "low");
    fprintf(f, "button_type=%s\n", C.btype == BTYPE_XBOX ? "xbox" : C.btype == BTYPE_PS_COLOUR ? "ps_colour" : C.btype == BTYPE_XBOX_COLOUR ? "xbox_colour" : "ps");
    fprintf(f, "chat_button=%s\nchat_button_pos=%.4f,%.4f\n", C.kbb == 0 ? "off" : C.kbb == 1 ? "auto" : "on", (double)C.kbb_x, (double)C.kbb_y);
    fprintf(f, "float_window=%.4f,%.4f,%d\n", (double)C.fw_x, (double)C.fw_y, gkb_float());
    if (gkb_own(0) >= 0) {
        fprintf(f, "text_colors=%06X", gkb_own(0));
        for (int i = 1; i < GKB_OWN && gkb_own(i) >= 0; i++) fprintf(f, ",%06X", gkb_own(i));
        fputc('\n', f);
    }
    fprintf(f, "text_keyboard=%s\n", C.kbd ? "new" : "game");
    fprintf(f, "gpu_vertex=%s\nui_theme=%s\ntexture_dump=%s\nhd_ui=%s\n", C.gpuv ? "on" : "off", C.theme ? "classic" : "infinity", C.dump ? "on" : "off", C.hdui ? "on" : "off");
    fprintf(f, "hd_movies=%s\n", C.movies_hd ? "on" : "off");
    fprintf(f, "psu_music=%s\npsu_effects=%s\nenemy_pitch=%s\n", C.psu_music ? "on" : "off", C.psu_effects ? "on" : "off", C.enemy_pitch ? "on" : "off");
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
    btn_set_type(C.btype);
    gkb_set_on(C.kbd);
    C.osd_size = clampi(C.osd_size, 50, 200);
    C.osd_alpha = clampi(C.osd_alpha, 20, 100);
    C.cog_size = clampi(C.cog_size, 60, 160);
    C.cog_alpha = clampi(C.cog_alpha, 20, 100);
    C.osd_x = clampf(C.osd_x, 0, 0.95f); C.osd_y = clampf(C.osd_y, 0, 0.95f);
    C.cog_x = clampf(C.cog_x, 0.02f, 0.98f); C.cog_y = clampf(C.cog_y, 0.03f, 0.97f);
    C.kbb_x = clampf(C.kbb_x, 0.02f, 0.98f); C.kbb_y = clampf(C.kbb_y, 0.03f, 0.97f);
    C.fw_x = clampf(C.fw_x, 0, 1); C.fw_y = clampf(C.fw_y, 0, 1);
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
    aspect_apply();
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
    ui_apply_all();
}

/* ------------------------------------------------------------------ the settings list */

enum { T_GRAPHICS, T_PERF, T_CONTROLS, T_UI, T_AUDIO, T_MULTI, T_SAVES, T_CHEATS, T_MODS, T_N };
static const char *const TAB_N[T_N] = { "GRAPHICS", "PERFORMANCE", "CONTROLS", "INTERFACE", "AUDIO", "MULTIPLAYER", "SAVES", "CHEATS", "MODS" };

enum { K_CHOICE, K_SLIDER, K_ACTION, K_INFO };   /* K_INFO: shown, not changed */
enum { I_SCALE, I_AA, I_SHADOW, I_SH_OBJ, I_SH_CON, I_SH_SRC, I_AO, I_CHAR, I_REFL, I_HAIR, I_FACE, I_EYEP, I_GLOW, I_ANISO, I_TEXF, I_DRAWD, I_HDUI, I_MOVIE, I_DUMP,
       I_THEME, I_FPS, I_STEP, I_PIN, I_GPUV, I_OSD, I_OSD_SIZE, I_OSD_ALPHA, I_OSD_RESET,
       I_TOUCH, I_TOUCH_FULL, I_TOUCH_ALPHA, I_TOUCH_COLOR, I_SWAP, I_RS_ON, I_RS_SPEED, I_LOCK, I_STRAFE, I_DPAD, I_R3, I_COG, I_COG_SIZE, I_COMBO,
       I_VOL_MASTER, I_VOL_MUSIC, I_VOL_SFX, I_MODELS, I_ETEX, I_NPCM, I_SAVE_IMPORT, I_SAVE_KEYS, I_SAVE_HELP, I_TEX_INSTALL, I_CFILTER, I_SUN, I_ROUND, I_CLOUD, I_ENM, I_WPD, I_TERRAIN, I_ROOMLT, I_LIFT, I_CURTAIN, I_AGLOW, I_PHOTON, I_ASPECT,
       I_MP_ADDR, I_MP_PORT, I_MP_VPN, I_MP_ROOM, I_MP_PLAYERS, I_MP_LAST, I_MP_PSN, I_KBD, I_KBB, I_BTYPE, I_PSU_MUSIC, I_PSU_SFX, I_PSU_IMPORT, I_ENEMY_PITCH };

typedef struct { int id, kind; const char *label, *hint; int lo, hi, step; } item;

static const item TAB0[] = {
    { I_SCALE, K_CHOICE, "Render resolution", "Sharper 3D. Applies the next time the game starts", 0, 0, 0 },
    { I_ASPECT, K_CHOICE, "Aspect ratio", "The shape of the picture. The game is made for 16:9; the others show more of the scene and keep menus and the HUD in shape. Stretch fills the screen and pulls everything along", 0, 0, 0 },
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
    { I_WPD, K_CHOICE, "Weapon detail", "Detailed: weapons use the fuller models of Phantasy Star Universe, where it has them and they fit. Applies the next time a weapon loads: change area or equip it again", 0, 0, 0 },
    { I_TERRAIN, K_CHOICE, "Terrain detail", "Detailed: maps are drawn from the fuller meshes of Phantasy Star Universe, where the terrain file has them (Raffon Meadow so far)", 0, 0, 0 },
    { I_ETEX, K_CHOICE, "Textures", "Very Low: the PSP's.  Low: SeedVR2 upscales first.  Medium: the HD pack first.  High: ChatGPT where there is one", 0, 0, 0 },
    { I_HDUI, K_CHOICE, "HD UI", "Sharp menus, icons and text", 0, 0, 0 },
    { I_MOVIE, K_CHOICE, "HD movies", "Upscaled cutscenes from the movies folder. Off: the original movies", 0, 0, 0 },
    { I_DUMP, K_CHOICE, "Dump new textures", "Saves textures the HD pack lacks to TEXTURES/NPJH50332/new", 0, 0, 0 },
};
static const item TAB1[] = {
    { I_FPS, K_CHOICE, "Frame rate", "120 needs a 120 Hz screen and a fast device. If the game slows down, use 60", 0, 0, 0 },
    { I_STEP, K_CHOICE, "Frame pacing", "Fixed: smooth like the PPSSPP 60 fps cheat", 0, 0, 0 },
    { I_PIN, K_CHOICE, "Use the fastest CPU cores", "Keeps the game and GPU threads on the big cores", 0, 0, 0 },
    { I_GPUV, K_CHOICE, "Vertex processing", "Transform and lighting on the GPU or the CPU", 0, 0, 0 },
};
static const item TAB2[] = {
    { I_TOUCH, K_CHOICE, "On-screen controls", "Auto: hidden while a gamepad is connected", 0, 0, 0 },
    { I_TOUCH_FULL, K_CHOICE, "On-screen buttons", "Full adds a second stick, {L2}, {R2}, {L3} and {R3}", 0, 0, 0 },
    { I_TOUCH_ALPHA, K_SLIDER, "Controls opacity", NULL, 20, 100, 10 },
    { I_TOUCH_COLOR, K_CHOICE, "Controls colour", NULL, 0, 0, 0 },
    { I_SWAP, K_CHOICE, "Swap {Circle} and {Cross}", "On: {Circle} and {Cross} change places everywhere, and so do their signs", 0, 0, 0 },
    { I_RS_ON, K_CHOICE, "Right stick camera", NULL, 0, 0, 0 },
    { I_RS_SPEED, K_CHOICE, "Camera speed", NULL, 0, 0, 0 },
    { I_LOCK, K_CHOICE, "L target lock", "Hold: locked while L is held.  Toggle: press L to lock, press again to unlock", 0, 0, 0 },
    { I_STRAFE, K_CHOICE, "Enable strafe when locking", "On: locked on, the character side-steps and keeps facing the target (the game's way).  Off: stays locked but runs freely", 0, 0, 0 },
    { I_DPAD, K_CHOICE, "D-pad in play", "Camera: the direction keys move the camera (the game's way).  Palette: they open the palette and move in it, no need to hold {Cross}", 0, 0, 0 },
    { I_R3, K_CHOICE, "{R3} button", "Free: {R3} does nothing.  Lock-on: {R3} works like {L}", 0, 0, 0 },
    { I_COMBO, K_CHOICE, "Open with {Select} + {Start}", "Hold both for half a second", 0, 0, 0 },
};
static int g_swapped;   /* Circle and Cross changed places while one may be held */
static const item TAB_UI[] = {
    { I_THEME, K_CHOICE, "Theme", "Classic: PSP2 sky blue.  Infinity: grey and red", 0, 0, 0 },
    { I_KBD, K_CHOICE, "Text keyboard", "New: full width, for chat and names.  Game: the small one from the PSP", 0, 0, 0 },
    { I_OSD, K_CHOICE, "Performance overlay", "Long-press the overlay to move it", 0, 0, 0 },
    { I_OSD_SIZE, K_SLIDER, "Overlay size", NULL, 50, 200, 10 },
    { I_OSD_ALPHA, K_SLIDER, "Overlay opacity", NULL, 20, 100, 10 },
    { I_COG, K_CHOICE, "Settings button", "Long-press the button to move it", 0, 0, 0 },
    { I_BTYPE, K_CHOICE, "Button type", "The button signs everywhere: menus, weapon actions, touch controls and the keyboard, in white or in colour", 0, 0, 0 },
    { I_KBB, K_CHOICE, "Chat button", "Tap it to type in chat. Long-press the button to move it", 0, 0, 0 },
    { I_COG_SIZE, K_SLIDER, "Button size", NULL, 60, 160, 10 },
    { I_OSD_RESET, K_ACTION, "Reset overlay and button positions", NULL, 0, 0, 0 },
};
static const item TAB3[] = {
    { I_VOL_MASTER, K_SLIDER, "Master volume", NULL, 0, 100, 10 },
    { I_VOL_MUSIC, K_SLIDER, "Music", NULL, 0, 100, 10 },
    { I_VOL_SFX, K_SLIDER, "Effects and voices", NULL, 0, 100, 10 },
    { I_PSU_MUSIC, K_CHOICE, "PSU music", "Clearer music, from your own copy of Phantasy Star Universe. Import it first", 0, 0, 0 },
    { I_PSU_SFX, K_CHOICE, "PSU sound effects", "Clearer weapon, enemy, step and menu sounds from your copy of PSU. Import it first", 0, 0, 0 },
    { I_ENEMY_PITCH, K_CHOICE, "Enemy sound variety", "Cries change pitch each time, as in PSU", 0, 0, 0 },
    { I_PSU_IMPORT, K_ACTION, "Import PSU/Enhanced sounds", "Choose your PSU (PC) folder, or a zip of it, once. The game takes the music and effects it needs, about 800 MB", 0, 0, 0 },
};
static const item TAB_MULTI[] = {
    { I_MP_ADDR, K_INFO, "Your local address", "Friends on the same Wi-Fi type this to join you", 0, 0, 0 },
    { I_MP_PORT, K_INFO, "Port", "Friends need it only if you change it", 0, 0, 0 },
    { I_MP_VPN, K_INFO, "Your VPN address", "For friends elsewhere, with Tailscale or ZeroTier", 0, 0, 0 },
    { I_MP_ROOM, K_INFO, "Room", "Mode Select, Multi Mode, Form or Join Party", 0, 0, 0 },
    { I_MP_PLAYERS, K_INFO, "Players", "In your room now, you included", 0, 0, 0 },
    { I_MP_LAST, K_INFO, "Last address you joined", "Filled in for you the next time you join", 0, 0, 0 },
    { I_MP_PSN, K_CHOICE, "Internet missions", "Adds the online-only missions to local play", 0, 0, 0 },
};
static const item TAB_SAVES[] = {
    { I_SAVE_IMPORT, K_ACTION, "Import saves", "From PPSSPP or a PSP: a zip, or its SAVEDATA folder. Your saves now are backed up first", 0, 0, 0 },
#ifndef PSP2I_BUILTIN_KEYS
    { I_SAVE_KEYS, K_ACTION, "Keys file", "A psp_keys.txt, needed to read locked PSP and PPSSPP saves. Applies the next time the game starts", 0, 0, 0 },
    { I_SAVE_HELP, K_ACTION, "No keys file?", "How to bring a PPSSPP save over without one", 0, 0, 0 },
#endif
    { I_TEX_INSTALL, K_ACTION, "HD texture pack", "Install a texture pack .zip you downloaded. Applies the next time the game starts", 0, 0, 0 },
};
static const item *const TABS[T_N] = { TAB0, TAB1, TAB2, TAB_UI, TAB3, TAB_MULTI, TAB_SAVES, NULL, NULL };
#define N_OF(a) ((int)(sizeof a / sizeof a[0]))   /* counted from the lists: a typed count hid items added later */
static const int TAB_LEN[T_N] = { N_OF(TAB0), N_OF(TAB1), N_OF(TAB2), N_OF(TAB_UI), N_OF(TAB3), N_OF(TAB_MULTI), N_OF(TAB_SAVES), 0, 0 };

static int choice_count(int id) {
    switch (id) {
    case I_SCALE: return RS_CHOICES;
    case I_AA: case I_PHOTON: return 2;
    case I_EYEP: return 17;   /* off and the 16 styles */
    case I_CFILTER: return 5;
    case I_SHADOW: return 4;
    case I_AO: return 3;
    case I_SUN: return 3;
    case I_CLOUD: case I_ROOMLT: case I_LIFT: return 3;
    case I_CURTAIN: return 2;
    case I_ASPECT: return ASPECTS;
    case I_CHAR: return 4;
    case I_REFL: return 4;
    case I_ANISO: return 5;
    case I_TEXF: return 3;
    case I_ETEX: return 4;
    case I_FPS: return 3;
    case I_BTYPE: return BTYPE_N;
    case I_OSD: return 3;
    case I_TOUCH: case I_COG: case I_KBB: return 3;
    case I_TOUCH_COLOR: return TOUCH_COLORS;
    case I_RS_SPEED: return MENU_RS_STEPS;
    default: return 2;
    }
}

static int get_val(int id) {
    switch (id) {
    case I_MP_PSN: return multi_psn_missions();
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
    case I_ASPECT: return C.aspect;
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
    case I_WPD: return C.wpd;
    case I_TERRAIN: return C.terrain;
    case I_DUMP: return C.dump;
    case I_KBD: return C.kbd;
    case I_HDUI: return C.hdui;
    case I_MOVIE: return C.movies_hd;
    case I_PSU_MUSIC: return C.psu_music;
    case I_PSU_SFX: return C.psu_effects;
    case I_ENEMY_PITCH: return C.enemy_pitch;
    case I_FPS: return M->fps > 60 ? 2 : M->fps == 60;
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
    case I_KBB: return C.kbb;
    case I_BTYPE: return C.btype;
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
    case I_SCALE: M->render_scale = clampi(v, 0, RS_CHOICES - 1); g_fx |= MFX_RENDER_SCALE; return;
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
    case I_ASPECT: C.aspect = clampi(v, 0, ASPECTS - 1); aspect_apply(); break;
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
    case I_WPD: C.wpd = v != 0; g_weapon_detail = C.wpd; break;
    case I_ENM: C.enm = v != 0; g_enemy_models_detailed = C.enm; break;
    case I_TERRAIN: C.terrain = v != 0; terrain_set(C.terrain); break;
    case I_ETEX: C.etex = clampi(v, 0, 3) - 1; texpack_set_textures(C.etex + 1); { extern void gl_ge_reload_pack(void); gl_ge_reload_pack(); } break;
    case I_DUMP: C.dump = v != 0; texpack_set_dump(C.dump, NULL); break;
    case I_MOVIE: C.movies_hd = v != 0; movie_hd_set(C.movies_hd); break;
    case I_PSU_MUSIC: C.psu_music = v != 0; psu_music_enable(C.psu_music); break;
    case I_ENEMY_PITCH: C.enemy_pitch = v != 0; enemy_pitch_enable(C.enemy_pitch); break;
    case I_PSU_SFX: C.psu_effects = v != 0; psu_sfx_enable(C.psu_effects); break;
    case I_KBD: C.kbd = v != 0; gkb_set_on(C.kbd); break;
    case I_HDUI: C.hdui = v != 0; texpack_set_hdui(C.hdui); font_hd_set(C.hdui); gl_ge_textures_changed(); break;
    case I_FPS: M->fps = v == 2 ? 120 : v ? 60 : 30; g_fx |= MFX_FPS_CHANGED; return;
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
    case I_SWAP: M->swap_oc = v != 0; g_fx |= MFX_SWAP_OC; g_swapped = 1; return;
    case I_RS_ON: M->rs_on = v != 0; g_fx |= MFX_RS_ON; return;
    case I_RS_SPEED: M->rs_step = clampi(v, 0, MENU_RS_STEPS - 1); M->rs_step_y = M->rs_step; g_fx |= MFX_RS_SPEED; return;
    case I_COG: C.cog = clampi(v, 0, 2); break;
    case I_KBB: C.kbb = clampi(v, 0, 2); break;
    case I_BTYPE: C.btype = clampi(v, 0, BTYPE_N - 1); btn_set_type(C.btype); gl_ge_reload_pack(); break;
    case I_COG_SIZE: C.cog_size = clampi(v, 60, 160); break;
    case I_COMBO: C.combo = v != 0; break;
    case I_LOCK: C.lock_toggle = v != 0; target_lock_set_toggle(C.lock_toggle); break;
    case I_STRAFE: C.lock_strafe = v != 0; target_lock_set_strafe(C.lock_strafe); break;
    case I_DPAD: C.dpad_pal = v != 0; target_lock_set_dpad(C.dpad_pal); break;
    case I_R3: C.r3_lock = v != 0; g_r3_lock = C.r3_lock; break;
    case I_MP_PSN: multi_set_psn_missions(v != 0); break;
    case I_VOL_MASTER: M->vol[VOL_MASTER] = clampi(v / 10, 0, VOL_STEPS); g_fx |= MFX_AUDIO; return;
    case I_VOL_MUSIC: M->vol[VOL_MUSIC] = clampi(v / 10, 0, VOL_STEPS); g_fx |= MFX_AUDIO; return;
    case I_VOL_SFX: M->vol[VOL_SFX] = clampi(v / 10, 0, VOL_STEPS); g_fx |= MFX_AUDIO; return;
    default: return;
    }
    g_fx |= MFX_TOUCH;
}

/* The Multiplayer page's values: read twice a second at most, by the thread that draws */
static void multi_value(int id, char *b, size_t n) {
    static multi_info m;
    static uint64_t next;
    const uint64_t t = SDL_GetTicksNS();
    if (t >= next) { multi_get_info(&m); next = t + 500000000ull; }
    switch (id) {
    case I_MP_ADDR: snprintf(b, n, "%s", m.local[0] ? m.local : "No Wi-Fi"); return;
    case I_MP_PORT: snprintf(b, n, "%d", m.port); return;
    case I_MP_VPN: snprintf(b, n, "%s", m.vpn[0] ? m.vpn : "None"); return;
    case I_MP_ROOM: snprintf(b, n, "%s", m.room == 2 ? "Hosting" : m.room ? "Joined" : "Not in a room"); return;
    case I_MP_PLAYERS: if (m.room) snprintf(b, n, "%d of 4", m.players); else snprintf(b, n, "-"); return;
    default: snprintf(b, n, "%s", m.host[0] ? m.host : "None yet"); return;
    }
}

static void value_text(const item *it, char *b, size_t n) {
    if (it->kind == K_INFO) { multi_value(it->id, b, n); return; }
    const int v = get_val(it->id);
    switch (it->id) {
    case I_SCALE: snprintf(b, n, "%s", SCALE_N[clampi(v, 0, RS_CHOICES - 1)]); return;
    case I_AA: snprintf(b, n, "%s", AA_N[v]); return;
    case I_CFILTER: snprintf(b, n, "%s", v == 4 ? "PSU accurate" : v == 3 ? "PSU less" : v == 2 ? "Enhanced" : v == 1 ? "Natural" : "Off"); return;
    case I_CHAR: snprintf(b, n, "%s", C.char_light == 3 ? "PSU style" : C.char_light == 2 ? "Full" : C.char_light ? "Soft" : "Off"); return;
    case I_REFL: snprintf(b, n, "%s", v == 3 ? "High" : v == 2 ? "Medium" : v ? "Low" : "Off"); return;
    case I_SHADOW: snprintf(b, n, "%s", v == 2 ? "Medium" : SHADOW_N[v > 2 ? 2 : v == 1]); return;
    case I_AO: snprintf(b, n, "%s", SHADOW_N[clampi(v, 0, 2)]); return;
    case I_SH_SRC: snprintf(b, n, "%s", v ? "Area light" : "Fixed"); return;
    case I_SUN: snprintf(b, n, "%s", v == 2 ? "Strong" : v ? "Gentle" : "Off"); return;
    case I_ASPECT: snprintf(b, n, "%s", ASPECT_T[clampi(v, 0, ASPECTS - 1)].name); return;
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
    case I_NPCM: case I_ENM: case I_WPD: case I_TERRAIN: snprintf(b, n, "%s", MODELS_N[v]); return;
    case I_FPS: snprintf(b, n, "%s FPS", FPS_N[v]); return;
    case I_STEP: snprintf(b, n, "%s", STEP_N[v]); return;
    case I_GPUV: snprintf(b, n, "%s", v ? "GPU" : "CPU"); return;
    case I_LOCK: snprintf(b, n, "%s", v ? "Toggle" : "Hold"); return;
    case I_STRAFE: snprintf(b, n, "%s", v ? "On" : "Off"); return;
    case I_DPAD: snprintf(b, n, "%s", v ? "Palette" : "Camera"); return;
    case I_R3: snprintf(b, n, "%s", v ? "Lock-on" : "Free"); return;
    case I_THEME: snprintf(b, n, "%s", v ? "Classic" : "Infinity"); return;
    case I_OSD: snprintf(b, n, "%s", OSD_N[v]); return;
    case I_TOUCH: case I_COG: case I_KBB: snprintf(b, n, "%s", MODE_N[v]); return;
    case I_PSU_SFX: snprintf(b, n, "%s", !v ? "Off" : psu_sfx_count() ? "On" : "On, no file yet"); return;
    case I_PSU_MUSIC: snprintf(b, n, "%s", !v ? "Off" : psu_music_count() ? "On" : "On, no files yet"); return;
    case I_BTYPE: snprintf(b, n, "%s", btn_type_name(v)); return;
    case I_KBD: snprintf(b, n, "%s", v ? "New" : "Game"); return;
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

static const char *action_text(int id) {
    static char busy[8];
    if (id == I_PSU_IMPORT) {
        const int at = psu_import_progress();
        if (at < 0) return psu_music_count() && psu_sfx_count() ? "AGAIN" : "CHOOSE";
        snprintf(busy, sizeof busy, "%d%%", at);
        return busy;
    }
    return id == I_SAVE_IMPORT ? "IMPORT" : id == I_SAVE_HELP ? "SHOW" : id == I_SAVE_KEYS || id == I_TEX_INSTALL ? "CHOOSE" : "RESET";
}

static void step_item(const item *it, int dir) {
    if (it->kind == K_INFO) return;
    if (it->kind == K_ACTION) {
        if (it->id == I_OSD_RESET) {
            C.osd_x = 0.012f; C.osd_y = 0.02f; C.cog_x = 0.955f; C.cog_y = 0.09f; C.kbb_x = 0.364f; C.kbb_y = 0.083f;
            g_fx |= MFX_TOUCH;
        }
        if (it->id == I_SAVE_IMPORT || it->id == I_SAVE_KEYS || it->id == I_SAVE_HELP || it->id == I_TEX_INSTALL || it->id == I_PSU_IMPORT) {   /* the system picker, on a thread of its own (sdl_main.c) */
            extern void android_import(int what);
            android_import(it->id == I_PSU_IMPORT ? 4 : it->id == I_SAVE_HELP ? 3 : it->id == I_TEX_INSTALL ? 2 : it->id == I_SAVE_KEYS);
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
static int g_eyep_fail, g_tint_fail[TINT_N];
static int is_list(int t) { return t == T_CHEATS || t == T_MODS; }
static void page_show(int n);
/* rows of the Mods list before the folder mods: the name, the eyepatch picker, and under it, only while the style shown has
   not been saved, its Save button (drawn as part of the same card) */
/* Each picker's Save button is a row of its own right under it, there only while something is picked. */
enum { MR_IMPORT, MR_NAME, MR_EYEP, MR_EYEP_SAVE, MR_SKIN, MR_SKIN_SAVE, MR_HAIR, MR_HAIR_SAVE, MR_TIPS, MR_TIPS_SAVE, MR_EYE, MR_EYE_SAVE, MR_RACE, MR_RACE_SAVE, MR_MOD };
static int mr_shown(int k) {
#if !defined(__ANDROID__) && !defined(PSP2I_TEST_IMPORT)
    if (k == MR_IMPORT) return 0;      /* the system picker it needs is Android's */
#endif
    return k == MR_EYEP_SAVE ? eyepatch_pick() != 0 : k == MR_RACE_SAVE ? race_pick() != 0 :
           k == MR_SKIN_SAVE ? tint_pick(TINT_SKIN) != TINT_NONE : k == MR_HAIR_SAVE ? tint_pick(TINT_HAIR) != TINT_NONE : k == MR_TIPS_SAVE ? tint_pick(TINT_TIPS) != TINT_NONE : k == MR_EYE_SAVE ? tint_pick(TINT_EYE) != TINT_NONE : 1;
}
static int mr_is_save(int k) { return k == MR_EYEP_SAVE || k == MR_RACE_SAVE || k == MR_SKIN_SAVE || k == MR_HAIR_SAVE || k == MR_TIPS_SAVE || k == MR_EYE_SAVE; }
static int mr_tint(int k) { return k == MR_SKIN || k == MR_SKIN_SAVE ? TINT_SKIN : k == MR_HAIR || k == MR_HAIR_SAVE ? TINT_HAIR : k == MR_TIPS || k == MR_TIPS_SAVE ? TINT_TIPS : k == MR_EYE || k == MR_EYE_SAVE ? TINT_EYE : -1; }   /* -1: not a colour's row */
static const char *const TINT_LABEL[TINT_N] = { "Skin color", "Hair color", "Eye color", "Hair tips" };
static int mods_extra(void) { int n = 0; for (int k = 0; k < MR_MOD; k++) n += mr_shown(k); return n; }
static int mk(int r) {
    for (int k = 0; k < MR_MOD; k++) if (mr_shown(k) && r-- == 0) return k;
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
static void set_open(int on);
static int g_mini;
static uint64_t g_mini_t0;
/* Skin color and Hair color: the right side opens the sliders, the left goes back to the salon's own colour. */
static int g_tint_edit = -1, g_tint_was;     /* the one in the colour page, and its pick before */
static void tint_step(int k, int dir) {
    if (!tint_can_pick() || g_tint_edit >= 0) return;
    g_tint_fail[k] = 0;
    if (dir > 0) {
        if (g_mini) gkb_set_float(1);
        const int now = tint_shown(k);
        if (!gkb_color_open(TINT_LABEL[k], now & 0xFFFFFF, k == TINT_TIPS ? TINT_START(now) : -1)) return;
        g_tint_was = tint_pick(k);
        g_tint_edit = k;
        set_open(0);
    } else tint_set_pick(k, tint_pick(k) == TINT_NONE ? TINT_ORIGINAL : TINT_NONE);
}
/* once a frame: what the colour page shows is on the character at once; Use keeps it as the pick, Back drops it */
static void tint_edit_tick(void) {
    if (g_tint_edit < 0) return;
    static gkb_view v;
    int rgb = 0;
    const int said = gkb_color_said(&rgb), k = g_tint_edit;
    if (!said) {
        gkb_get(&v);
        if (v.open == 4 && strlen(v.hex) == 6) tint_set_pick(k, (int)strtol(v.hex, NULL, 16) | (v.tips ? v.hsv[3] << 24 : 0));
        return;
    }
    g_tint_edit = -1;
    if (!tint_can_pick()) return;
    tint_set_pick(k, said == 1 ? rgb : g_tint_was);
    set_open(1);
    if (g_tab != T_MODS) return;
    for (int r = 0; r < list_len(T_MODS); r++) if (mr_tint(mk(r)) == k && !mr_is_save(mk(r))) g_sel[T_MODS] = r + (tint_pick(k) != TINT_NONE);   /* its Save */
    list_show(T_MODS);
    if (gkb_float()) { g_mini = 1; g_mini_t0 = 0; }   /* small again, not over the character */
}
static const char *tint_none(int k) { return k == TINT_TIPS ? "No fade" : "Original"; }
static const char *tint_words(int k, int rgb, char *b, size_t n) { if (rgb >= 0) snprintf(b, n, "#%06X", (unsigned)rgb); else snprintf(b, n, "%s", tint_none(k)); return b; }
static int tint_value(int k) { const int p = tint_pick(k), c = p == TINT_NONE ? tint_saved(k) : p; return c < 0 ? c : c & 0xFFFFFF; }   /* the colour alone */
static void list_step(int t, int r, int dir) {
    if (r < 0 || r >= list_len(t) || list_head(t, r)) return;
    if (t == T_MODS) {      /* the name and the pickers first, the folder mods follow */
        const int k = mk(r);
        if (k == MR_IMPORT) { extern void android_import(int what); android_import(5); }   /* PSP2iActivity.importMods */
        else if (k == MR_NAME) { if (gkb_name_open()) set_open(0); }
        else if (k == MR_EYEP) { if (!eyepatch_can_pick()) return; eyepatch_set_pick((eyepatch_pick() + dir + 18) % 18); g_eyep_fail = 0; }
        else if (k == MR_EYEP_SAVE) { g_eyep_fail = !eyepatch_save(); if (!g_eyep_fail) g_sel[T_MODS] = r - 1; }
        else if (mr_tint(k) >= 0 && !mr_is_save(k)) { tint_step(mr_tint(k), dir); if (g_tint_edit >= 0) return; }
        else if (mr_tint(k) >= 0) { g_tint_fail[mr_tint(k)] = !tint_save(mr_tint(k)); if (!g_tint_fail[mr_tint(k)]) g_sel[T_MODS] = r - 1; }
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

/* Collapsed on the eyepatch, a colour or the race: a small window with its value and its Save, which can be moved. The
   picker's row kind, or -1. */
static int is_pick(int k) { return k >= MR_EYEP && k <= MR_RACE_SAVE; }
static int fw_kind(void) {
    if (!g_mini || g_tab != T_MODS || g_sel[T_MODS] >= list_len(T_MODS)) return -1;
    const int k = mk(g_sel[T_MODS]);
    return !is_pick(k) ? -1 : mr_is_save(k) ? k - 1 : k;
}
static void fw_side(int side) { C.fw_x = side < 0 ? 0 : 1; g_fx |= MFX_TOUCH; }

int ui_is_open(void) { return g_open; }
int ui_small(void) { return g_open && fw_kind() >= 0; }

static volatile int g_in_play;
void ui_set_in_play(int yes) {   /* once a vblank; a short gap does not make the button blink */
    static int left;
    if (yes) left = 20; else if (left > 0) left--;
    g_in_play = left > 0;
}
static int kbb_visible(void) { return g_in_play && !gkb_open() && !multi_prompt_open() && (C.kbb == 2 || (C.kbb == 1 && g_npads == 0)); }
static int cog_visible(void) { return C.cog == 2 || (C.cog == 1 && g_npads == 0); }

int ui_touch_full(void) { return C.touch_full; }
int ui_touch_controls_visible(int npads) {
    return !g_open && !multi_prompt_open() && !gkb_open() && (C.touch_mode == 2 || (C.touch_mode == 1 && npads == 0));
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

static volatile int g_psu_on;
void ui_psu_on(int what) { g_psu_on = what; }

/* A Save row that comes or goes by itself (the salon was left) moves the rows below it: the chosen one stays chosen. */
static int g_row_kind = -1, g_row_extra;
static void mods_row_note(void) { g_row_kind = list_len(T_MODS) ? mk(g_sel[T_MODS]) : -1; g_row_extra = mods_extra(); }
static void mods_row_follow(void) {
    const int e = mods_extra();
    if (g_row_kind < 0 || e == g_row_extra) return;
    int *s = &g_sel[T_MODS];
    if (g_row_kind == MR_MOD) *s += e - g_row_extra;
    else {
        const int want = mr_shown(g_row_kind) ? g_row_kind : g_row_kind - 1;   /* a Save row that is gone: the row it belonged to */
        for (int r = 0; r < e; r++) if (mk(r) == want) *s = r;
    }
    list_show(T_MODS);
}

uint32_t ui_frame(uint32_t pad, int npads, int toggle, int *fx) {
    g_npads = npads;
    if (g_psu_on) {
        const int what = g_psu_on;
        g_psu_on = 0;
        if (what & PSU_MUSIC) { C.psu_music = 1; psu_music_enable(1); }
        if (what & PSU_EFFECTS) { C.psu_effects = 1; psu_sfx_enable(1); }
        g_fx |= MFX_TOUCH;
    }
    draw_distance();
    osd_update();
    touch_tick();
    static int pin_n;
    if (pin_n++ % 300 == 0) perf_pin_self(PERF_ROLE_GAME);

    const uint64_t t = now_ns();
    const int was_open = g_open;
    mods_row_follow();
    if (toggle) { if (g_tint_edit >= 0) gkb_fn(GKF_CLOSE, 0); else set_open(!g_open); }   /* over the colour page: its Back */
    tint_edit_tick();
    {
        static int was = -1;
        const int side = gkb_side(), fl = gkb_float();
        if (side) fw_side(side);
        if (fl != was) { if (was >= 0) g_fx |= MFX_TOUCH; was = fl; }
    }
    const int said = gkb_name_said();
    if (said) ui_toast(said == 1 ? "Your character's name is changed.\nSave the game to keep it." : "A name needs at least one letter.", 5000);

    /* Select + Start held together for half a second opens or closes the panel. */
    const uint32_t combo = B_SELECT | B_START;
    if (C.combo && (pad & combo) == combo) {
        if (!g_combo_t) g_combo_t = t;
        else if (!g_combo_eaten && t - g_combo_t >= 500000000ull) { if (g_tint_edit < 0) set_open(!g_open); g_combo_eaten = 1; }
    } else {
        g_combo_t = 0;
        if (!(pad & combo)) g_combo_eaten = 0;
    }
    if (g_combo_eaten) pad &= ~combo;

    if (g_swapped) {   /* the held button has just become the other one: not a new press */
        if (pad & (B_CIRCLE | B_CROSS)) pad &= ~(B_CIRCLE | B_CROSS); else g_swapped = 0;
    }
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
        const int small = fw_kind() >= 0;
        if (lst) {
            const int fast = !small && rep && t - held_t > 1500000000ull ? 4 : 1;   /* long lists go faster after a while */
            if (act & B_UP) do list_move(g_tab, -fast); while (small && fw_kind() < 0);   /* the small window keeps to its pickers */
            if (act & B_DOWN) do list_move(g_tab, fast); while (small && fw_kind() < 0);
            if (act & B_LEFT) list_step(g_tab, *sel, -1);
            if (act & B_RIGHT) list_step(g_tab, *sel, 1);
            if (pressed & B_CIRCLE) list_step(g_tab, *sel, 1);
        } else {
            if (act & B_UP) { *sel = (*sel + n - 1) % n; page_show(n); }
            if (act & B_DOWN) { *sel = (*sel + 1) % n; page_show(n); }
            if (act & B_LEFT) step_item(&list[*sel], -1);
            if (act & B_RIGHT) step_item(&list[*sel], 1);
            if (pressed & B_CIRCLE) step_item(&list[*sel], 1);
        }
        if (small && pressed & (B_L | B_R)) fw_side(pressed & B_L ? -1 : 1);
        else if (pressed & B_L) g_tab = (g_tab + T_N - 1) % T_N;
        else if (pressed & B_R) g_tab = (g_tab + 1) % T_N;
        if (pressed & B_TRIANGLE) set_mini(!g_mini);
        if (pressed & (B_CROSS | B_START)) set_open(0);
    }
    g_prev = pad;
    *fx |= g_fx;
    g_fx = 0;
    mods_row_note();
    static uint32_t eat;   /* what was down when it closed or opened the colour page is not the game's until it is let go */
    if (was_open && !g_open) eat = pad;
    eat &= pad;
    return g_open || was_open ? 0 : pad & ~eat;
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
    for (int i = 0; i < T_N; i++) L.tab[i] = (box){ L.rail.x + 18 * u, L.rail.y + (16 + i * 86) * u, L.rail.w - 36 * u, 74 * u };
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

static box kbb_box(void) {
    const float u = (float)(g_cw < g_ch ? g_cw : g_ch) / 1080.0f, s = 96.0f * u * (float)C.cog_size / 100.0f;
    return (box){ C.kbb_x * (float)g_cw - s / 2, C.kbb_y * (float)g_ch - s / 2, s, s };
}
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
static box list_float(const layout *L, box r) {   /* a picker's button for the small window, before its value */
    const box v = list_value(L, r);
    return (box){ v.x - 84 * L->u, v.y, 72 * L->u, v.h };
}
/* the small window: with the colour page in it, or a picker of the Mods tab */
static float fw_unit(void) { const float a = (float)g_cw / 1920.0f, b = (float)g_ch / 1080.0f; return a < b ? a : b; }
static box fw_box(int color) {
    const float v = fw_unit(), w = 700 * v, h = (color ? gkb_tips() ? 528 : 450 : 294) * v, e = 16 * v;
    return (box){ clampf(C.fw_x * (float)g_cw - w / 2, e, (float)g_cw - w - e), clampf(C.fw_y * (float)g_ch, e, (float)g_ch - h - e), w, h };
}
static void fw_to(float x, float y, int color) {   /* its corner there, as far as the screen goes */
    const float w = fw_box(color).w;
    C.fw_x = (x + w / 2) / (float)g_cw; C.fw_y = y / (float)g_ch;
    const box b = fw_box(color);
    C.fw_x = (b.x + w / 2) / (float)g_cw; C.fw_y = b.y / (float)g_ch;
}
static box fw_btn(box b, int i) { const float v = fw_unit(); return (box){ b.x + b.w - (92 + 88 * (float)i) * v, b.y + 10 * v, 80 * v, 60 * v }; }   /* 0 the outer one */
static box fw_line(box b, int i) { const float v = fw_unit(); return (box){ b.x + 20 * v, b.y + (84 + 80 * (float)i) * v, b.w - 40 * v, 70 * v }; }

static float g_osd_w = 200, g_osd_h = 60;   /* last drawn size, for touch */
static box osd_box(void) { return (box){ C.osd_x * (float)g_cw, C.osd_y * (float)g_ch, g_osd_w, g_osd_h }; }

/* ------------------------------------------------------------------ touch */

enum { TG_NONE, TG_COG, TG_OSD, TG_MENU, TG_KBB };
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

/* ------------------------------------------------------------------ Multi Mode's prompt (multi.c) */

typedef struct { box all, field[3], ok, cancel, key[JP_OSK_ROWS][JP_OSK_COLS], del, shift, done; float u, note_y, foot_y; } prompt_lay;
static prompt_lay prompt_wide(prompt_lay L, const join_prompt *p) {
    const float a = (float)g_cw / 1920.0f, u = a < L.u ? a : L.u, top = (float)g_ch - 520 * u;   /* the keyboard's upper edge (kb_layout) */
    int nf = 0;
    for (int f = JP_ADDR; f <= JP_PASS; f++) nf += jp_shown(p, f);
    const int note = p->mode != JP_HOST;
    const float h = (118 + (note ? 46 : 0) + 84 * (float)nf + 26) * u;
    L.u = u;
    L.all = (box){ 24 * u, (top - h) / 2, (float)g_cw - 48 * u, h };
    float y = L.all.y + 112 * u;
    if (note) { L.note_y = y - 8 * u; y += 46 * u; }
    for (int f = JP_ADDR; f <= JP_PASS; f++) {
        if (!jp_shown(p, f)) continue;
        L.field[f] = (box){ L.all.x + 36 * u, y, L.all.w - 72 * u, 74 * u };
        y += 84 * u;
    }
    L.ok = L.cancel = (box){ -9, -9, 0, 0 };
    return L;
}
static prompt_lay prompt_layout(const join_prompt *p) {
    prompt_lay L;
    memset(&L, 0, sizeof L);
    const float u = (float)(g_cw < g_ch ? g_cw : g_ch) / 1080.0f;
    L.u = u;
    int nf = 0;
    for (int f = JP_ADDR; f <= JP_PASS; f++) nf += jp_shown(p, f);
    const int note = p->mode != JP_HOST;
    float w = 1240 * u, h = (150 + (note ? 50 : 0) + 96 * (float)nf + (p->osk ? 460 : 60 + 116)) * u;
    if (w > (float)g_cw - 40 * u) w = (float)g_cw - 40 * u;
    L.all = (box){ ((float)g_cw - w) / 2, ((float)g_ch - h) / 2, w, h };
    float y = L.all.y + 120 * u;
    if (note) { L.note_y = y; y += 50 * u; }
    for (int f = JP_ADDR; f <= JP_PASS; f++) {
        if (!jp_shown(p, f)) continue;
        L.field[f] = (box){ L.all.x + 40 * u, y, w - 80 * u, 84 * u };
        y += 96 * u;
    }
    if (p->osk && !gkb_has_ui()) {
        const float kw = (w - 80 * u) / JP_OSK_COLS;
        for (int r = 0; r < JP_OSK_ROWS; r++)
            for (int c = 0; c < JP_OSK_COLS; c++) L.key[r][c] = (box){ L.all.x + 40 * u + kw * (float)c, y + 86 * u * (float)r, kw - 8 * u, 78 * u };
        y += 86 * u * JP_OSK_ROWS + 6 * u;
        const float bw = (w - 80 * u) / 3;
        L.shift = (box){ L.all.x + 40 * u, y, bw - 8 * u, 80 * u };
        L.del = (box){ L.all.x + 40 * u + bw, y, bw - 8 * u, 80 * u };
        L.done = (box){ L.all.x + 40 * u + 2 * bw, y, bw - 8 * u, 80 * u };
    } else {
        L.foot_y = y + 8 * u;
        y += 60 * u;
        L.ok = (box){ L.all.x + w / 2 - 340 * u, y, 320 * u, 88 * u };
        L.cancel = (box){ L.all.x + w / 2 + 20 * u, y, 320 * u, 88 * u };
    }
    if (p->osk && gkb_has_ui()) {   /* the full-width keyboard is below: a wide box in what is left above it */
        L = prompt_wide(L, p);
    }
    return L;
}

static void prompt_touch(float x, float y) {
    const join_prompt *p = multi_prompt();
    const prompt_lay L = prompt_layout(p);
    for (int f = JP_ADDR; f <= JP_PASS; f++) if (jp_shown(p, f) && inside(L.field[f], x, y)) { multi_tap_row(f); return; }
    if (p->osk) {
        if (gkb_has_ui()) { if (!inside(L.all, x, y)) gkb_fn(GKF_CLOSE, 0); return; }
        for (int r = 0; r < JP_OSK_ROWS; r++)
            for (int c = 0; c < JP_OSK_COLS; c++) if (inside(L.key[r][c], x, y)) { multi_tap_key(jp_osk_char(p->osk_shift, r, c)); return; }
        if (inside(L.shift, x, y)) multi_tap_key(MULTI_TAP_SHIFT);
        else if (inside(L.del, x, y)) multi_tap_key(MULTI_TAP_DELETE);
        else if (inside(L.done, x, y)) multi_tap_key(MULTI_TAP_DONE);
        return;
    }
    if (inside(L.ok, x, y)) multi_tap_row(JP_OK);
    else if (inside(L.cancel, x, y)) multi_tap_row(JP_CANCEL);
}

/* ------------------------------------------------------------------ the text keyboard (game_kb.c) */

/* Places are those of a 1920x1080 picture standing on the window's lower edge; the width is always the whole window. */
typedef struct { float v, y0, m, g, span; } kb_lay;
static kb_lay kb_layout(int floating) {
    kb_lay L;
    const float a = (float)g_cw / 1920.0f, b = (float)g_ch / 1080.0f;
    L.v = a < b ? a : b;
    L.y0 = (float)g_ch - 1080 * L.v;
    L.m = 24 * L.v; L.g = 8 * L.v;
    L.span = (float)g_cw - 2 * L.m + L.g;
    if (floating) {
        const box w = fw_box(1);
        L.m = w.x + 20 * L.v; L.span = w.w - 40 * L.v + L.g;
        L.y0 = w.y + (84 - 642) * L.v;
    }
    return L;
}
static box kb_key_box(const kb_lay *L, const gkb_key *k) {
    return (box){ L->m + L->span * (float)k->x / 10000.0f, L->y0 + (642 + 78 * (float)k->row) * L->v, L->span * (float)k->w / 10000.0f - L->g, 70 * L->v };
}
static box kb_bar_box(const kb_lay *L) { return (box){ 164 * L->v, L->y0 + 442 * L->v, (float)g_cw - 328 * L->v, 84 * L->v }; }
static int kb_tabs(const gkb_view *k, int page[GKB_PAGES]) {   /* Multi Mode's window has the two plain ones */
    int n = 0;
    if (k->open == 4) return 0;
    if (k->open == 2) { page[n++] = GKB_ABC; page[n++] = GKB_SYM; return n; }
    while (n < k->npages) { page[n] = n; n++; }
    return n;
}
static box kb_tab_box(const kb_lay *L, int i, int n) {
    const float x0 = L->m + 62 * L->v, w = ((float)g_cw - 2 * x0) / (float)n;
    return (box){ x0 + w * (float)i + 3 * L->v, L->y0 + 578 * L->v, w - 6 * L->v, 52 * L->v };
}
static box kb_float_box(const kb_lay *L) { return (box){ (float)g_cw - L->m - 250 * L->v, L->y0 + 574 * L->v, 250 * L->v, 58 * L->v }; }   /* the page's button for the small window */
static int g_fw_drag;   /* a finger moves the small window */
static int64_t g_fw_id;
static float g_fw_gx, g_fw_gy;
static struct { box b; int fn, arg; } g_kb_hint[10];   /* as last drawn: the hints can be tapped too */
static volatile int g_kb_nhint;
static int64_t g_kb_del_id;
static int g_kb_del;
/* the text as last drawn: where each character starts in the window. Written by the drawing, read by a finger. */
static struct { float x[129]; int n; float lo, hi; } g_kb_txt;
static SDL_SpinLock g_kb_txt_lock;
static int64_t g_kb_cur_id;
static int g_kb_cur, g_kb_cur_at;

/* the bar of a slider inside its key */
static box kb_slide_box(const kb_lay *L, const gkb_key *k) {
    const box b = kb_key_box(L, k);
    return (box){ b.x + 200 * L->v, b.y + b.h / 2 - 13 * L->v, b.w - 240 * L->v, 26 * L->v };
}
static int g_kb_slide;   /* the slider a finger holds, from 1 */
static box g_kb_slide_at;
static void kb_slide_to(float x) { gkb_fn(GKF_SLIDE, g_kb_slide << 16 | (int)(clampf((x - g_kb_slide_at.x) / g_kb_slide_at.w, 0, 1) * 1000)); }

/* A finger on the text: the cursor goes to the nearest gap between two characters, and follows the finger. */
static void kb_cursor_to(float x) {
    int best = -1;
    float bd = 0;
    SDL_LockSpinlock(&g_kb_txt_lock);
    x = clampf(x, g_kb_txt.lo, g_kb_txt.hi);
    for (int i = 0; i <= g_kb_txt.n; i++) {
        const float d = x > g_kb_txt.x[i] ? x - g_kb_txt.x[i] : g_kb_txt.x[i] - x;
        if (best < 0 || d < bd) { best = i; bd = d; }
    }
    SDL_UnlockSpinlock(&g_kb_txt_lock);
    if (best < 0 || best == g_kb_cur_at) return;
    g_kb_cur_at = best;
    gkb_fn(GKF_AT, best);
}

static int kb_touch(int64_t id, float x, float y) {
    gkb_view k;
    gkb_get(&k);
    if (!k.open) return 0;
    const kb_lay L = kb_layout(k.floating);
    if (k.floating) {
        if (!inside(fw_box(1), x, y)) return 1;
        if (inside(fw_btn(fw_box(1), 0), x, y)) { gkb_fn(GKF_FLOAT, 0); return 1; }
    } else if (y < L.y0 + 560 * L.v) {   /* a tap on the game beside the text closes it; Multi Mode's window has its own fields */
        if (k.open == 2) return 0;
        if (k.open == 4) return 1;   /* the character is being looked at */
        const box b = kb_bar_box(&L);
        if (!inside((box){ b.x - 20 * L.v, b.y - 20 * L.v, b.w + 40 * L.v, b.h + 100 * L.v }, x, y)) gkb_fn(GKF_CLOSE, 0);
        else { g_kb_cur = 1; g_kb_cur_id = id; g_kb_cur_at = -1; kb_cursor_to(x); }
        return 1;
    }
    else if (k.open == 4 && inside(kb_float_box(&L), x, y)) { gkb_fn(GKF_FLOAT, 0); return 1; }
    for (int i = 0; i < k.nkeys; i++) {
        box b = kb_key_box(&L, &k.key[i]);
        b.x -= L.g / 2; b.w += L.g; b.y -= L.g / 2; b.h += L.g;   /* no dead gaps between the keys */
        if (!inside(b, x, y)) continue;
        gkb_tap(i);
        if (k.key[i].fn == GKF_SLIDE) { g_kb_slide = k.key[i].cp + 1; g_kb_slide_at = kb_slide_box(&L, &k.key[i]); g_kb_cur_id = id; kb_slide_to(x); }
        if (k.key[i].fn == GKF_DEL) { g_kb_del = 1; g_kb_del_id = id; gkb_hold(1); }
        return 1;
    }
    if (k.floating) {   /* anywhere else on it: it moves with the finger */
        const box w = fw_box(1);
        g_fw_drag = 1; g_fw_id = id; g_fw_gx = x - w.x; g_fw_gy = y - w.y;
        return 1;
    }
    int page[GKB_PAGES];
    const int n = kb_tabs(&k, page);
    for (int i = 0; i < n; i++) if (inside(kb_tab_box(&L, i, n), x, y)) { gkb_fn(GKF_PAGE, page[i]); return 1; }
    for (int i = 0; i < g_kb_nhint; i++) if (inside(g_kb_hint[i].b, x, y)) { gkb_fn(g_kb_hint[i].fn, g_kb_hint[i].arg); break; }
    return 1;
}

static void fw_tap(float x, float y) {   /* the picker's window */
    const box b = fw_box(0), vb = fw_line(b, 0);
    const int k = fw_kind();
    int r = 0;
    while (r < list_len(T_MODS) && mk(r) != k) r++;
    if (inside(fw_btn(b, 0), x, y)) set_open(0);
    else if (inside(fw_btn(b, 1), x, y)) set_mini(0);
    else if (inside(vb, x, y)) { g_sel[T_MODS] = r; list_step(T_MODS, r, x < vb.x + vb.w / 2 ? -1 : 1); }
    else if (inside(fw_line(b, 1), x, y) && mr_shown(k + 1)) { g_sel[T_MODS] = r + 1; list_step(T_MODS, r + 1, 1); }
}

int ui_touch(int kind, int64_t id, float x, float y) {
    if (g_fw_drag && id == g_fw_id && kind) { fw_to(x - g_fw_gx, y - g_fw_gy, 1); if (kind == 2) { g_fw_drag = 0; g_fx |= MFX_TOUCH; } return 1; }
    if (g_kb_del && id == g_kb_del_id && kind == 2) { g_kb_del = 0; gkb_hold(0); return 1; }
    if (g_kb_slide && id == g_kb_cur_id && kind) { if (kind == 1) kb_slide_to(x); else g_kb_slide = 0; return 1; }
    if (g_kb_cur && id == g_kb_cur_id && kind) { if (kind == 1 && gkb_open()) kb_cursor_to(x); if (kind == 2) g_kb_cur = 0; return 1; }
    if (kind == 0 && !g_open && kb_touch(id, x, y)) return 1;
    if (multi_prompt_open() && kind == 0) { prompt_touch(x, y); return 1; }
    int i = 0;
    while (i < UI_FINGERS && !(g_f[i].used && g_f[i].id == id)) i++;
    if (kind == 0) {
        if (i < UI_FINGERS) return 1;
        int target = TG_NONE;
        if (g_open) target = TG_MENU;
        else if (cog_visible() && inside(cog_box(), x, y)) target = TG_COG;
        else if (kbb_visible() && inside(kbb_box(), x, y)) target = TG_KBB;
        else if (C.osd && inside(osd_box(), x, y)) target = TG_OSD;
        if (target == TG_NONE) return 0;
        for (i = 0; i < UI_FINGERS && g_f[i].used; i++) {}
        if (i == UI_FINGERS) return 1;
        memset(&g_f[i], 0, sizeof g_f[i]);
        g_f[i].used = 1; g_f[i].id = id; g_f[i].target = target;
        g_f[i].x0 = g_f[i].x = x; g_f[i].y0 = g_f[i].y = y; g_f[i].t0 = now_ns();
        g_f[i].row = -1;
        if (target == TG_COG) { const box b = cog_box(); g_f[i].gx = x - (b.x + b.w / 2); g_f[i].gy = y - (b.y + b.h / 2); }
        if (target == TG_KBB) { const box b = kbb_box(); g_f[i].gx = x - (b.x + b.w / 2); g_f[i].gy = y - (b.y + b.h / 2); }
        if (target == TG_OSD) { const box b = osd_box(); g_f[i].gx = x - b.x; g_f[i].gy = y - b.y; }
        if (target == TG_MENU) {
            if (g_mini) {   /* collapsed: only taps on the bar count, on release; the small window can be moved */
                const box w = fw_box(0);
                g_f[i].list = 3;
                if (fw_kind() >= 0 && inside(w, x, y) && !inside(fw_btn(w, 0), x, y) && !inside(fw_btn(w, 1), x, y) && !inside(fw_line(w, 0), x, y) && !inside(fw_line(w, 1), x, y)) {
                    g_f[i].list = 4; g_f[i].gx = x - w.x; g_f[i].gy = y - w.y;
                }
                return 1;
            }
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
    if (g_f[i].list == 4) fw_to(x - g_f[i].gx, y - g_f[i].gy, 0);
    if (g_f[i].list == 1 && g_open && is_list(g_tab)) {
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
        if (g_f[i].target == TG_KBB) { C.kbb_x = clampf((x - g_f[i].gx) / (float)g_cw, 0.02f, 0.98f); C.kbb_y = clampf((y - g_f[i].gy) / (float)g_ch, 0.03f, 0.97f); }
        if (g_f[i].target == TG_OSD) { C.osd_x = clampf((x - g_f[i].gx) / (float)g_cw, 0, 0.98f); C.osd_y = clampf((y - g_f[i].gy) / (float)g_ch, 0, 0.98f); }
    }
    if (kind == 2) {
        const float moved = fabsf(x - g_f[i].x0) + fabsf(y - g_f[i].y0);
        const float tap = 30.0f * (float)(g_cw < g_ch ? g_cw : g_ch) / 1080.0f;
        if (g_f[i].dragging || g_f[i].list == 4) g_fx |= MFX_TOUCH;
        else if (g_f[i].target == TG_COG && moved < tap) set_open(1);
        else if (g_f[i].target == TG_KBB && moved < tap) gkb_call();
        else if (g_f[i].target == TG_MENU && g_open && moved < tap) {
            const layout L = lay(g_cw, g_ch, 1.0f);
            if (g_mini || g_f[i].list == 3) {
                const box b = bar_box(1.0f), vb = bar_value(b);
                if (fw_kind() >= 0) { if (g_f[i].list == 3) fw_tap(x, y); }
                else if (g_mini && g_f[i].list == 3) {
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
                    const int pk = g_tab == T_MODS ? mk(g_f[i].row) : MR_NAME;
                    if (is_pick(pk) && !mr_is_save(pk) && inside(list_float(&L, list_box(&L, g_f[i].row - g_top[g_tab])), x, y)) set_mini(1);
                    else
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
        if (!g_f[i].used || g_f[i].dragging || (g_f[i].target != TG_COG && g_f[i].target != TG_OSD && g_f[i].target != TG_KBB)) continue;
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

/* icons of r either way from the middle; th: line width, 0 filled */
enum { IC_SHIFT, IC_BACKSPACE, IC_DOWN };
static void icon(int which, float cx, float cy, float r, float th, col c) { quad(cx - r * 1.2f, cy - r * 1.2f, 2.4f * r, 2.4f * r, 8, 0, th, (float)which, c, 0, 0, 0, 0); }

/* font */
#define SDF_PX 48.0f
#define SDF_PAD 6
#define ATLAS 2048
typedef struct { int cp, ok; float adv, xo, yo, w, h, u0, v0, u1, v1; } glyph;
static glyph g_gl[700];
static int g_ng;
static float g_asc;
static int g_font_ok;

static const glyph *jp_glyph(int cp);
static const glyph *find_glyph(int cp) {
    if (cp >= 32 && cp < 127) return g_gl[cp - 32].ok ? &g_gl[cp - 32] : NULL;
    for (int i = 95; i < g_ng; i++) if (g_gl[i].cp == cp) return g_gl[i].ok ? &g_gl[i] : NULL;
    return jp_glyph(cp);
}

static int font_load(void) {
    static const char *const FILES[] = {
#ifndef SDL_PLATFORM_ANDROID
        "/System/Library/Fonts/SFNS.ttf", "/System/Library/Fonts/Helvetica.ttc", "/System/Library/Fonts/Geneva.ttf",
        "/usr/share/fonts/truetype/roboto/unhinted/RobotoTTF/Roboto-Regular.ttf", "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/noto/NotoSans-Regular.ttf", "/usr/share/fonts/google-noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf", "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf", "/usr/share/fonts/liberation-sans/LiberationSans-Regular.ttf",
#endif
                                         "/system/fonts/Roboto-Regular.ttf", "/system/fonts/RobotoStatic-Regular.ttf",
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

/* Japanese characters, full-width letters and signs for the text keyboard: made by a thread into the lower part of
   the atlas, so nothing waits for them. */
#define JP_Y 512
static glyph g_jp[420];
static int g_njp;
static unsigned char *g_jp_px;
static volatile int g_jp_state;   /* 0 not asked for, 1 a thread makes them, 2 made, 3 in the atlas */

/* squared distance to the nearest zero along one line (Felzenszwalb and Huttenlocher) */
static void edt_line(float *f, int n, int stride, float *d, int *v, float *z) {
    int k = 0;
    v[0] = 0; z[0] = -1e20f; z[1] = 1e20f;
    for (int q = 1; q < n; q++) {
        float s;
        for (;;) {
            const int p = v[k];
            s = ((f[q * stride] + (float)(q * q)) - (f[p * stride] + (float)(p * p))) / (float)(2 * q - 2 * p);
            if (s > z[k] || k == 0) break;
            k--;
        }
        if (s <= z[k]) s = z[k];
        k++;
        v[k] = q; z[k] = s; z[k + 1] = 1e20f;
    }
    k = 0;
    for (int q = 0; q < n; q++) {
        while (z[k + 1] < (float)q) k++;
        d[q] = (float)((q - v[k]) * (q - v[k])) + f[v[k] * stride];
    }
    for (int q = 0; q < n; q++) f[q * stride] = d[q];
}
/* stb_truetype's own distance fields leave out the cubic curves these fonts are drawn with: from a 4x picture instead */
static unsigned char *jp_sdf(const stbtt_fontinfo *fi, float sc, int cp, int *w, int *h, int *xo, int *yo) {
    enum { U = 4 };
    int bw = 0, bh = 0, bx = 0, by = 0;
    unsigned char *bm = stbtt_GetCodepointBitmap(fi, sc * U, sc * U, cp, &bw, &bh, &bx, &by);
    if (!bm || bw < 1 || bh < 1) { stbtt_FreeBitmap(bm, NULL); return NULL; }
    *xo = (int)floorf((float)bx / U) - SDF_PAD; *yo = (int)floorf((float)by / U) - SDF_PAD;
    *w = (bx + bw + U - 1 - *xo * U) / U + SDF_PAD; *h = (by + bh + U - 1 - *yo * U) / U + SDF_PAD;
    const int W = *w * U, H = *h * U, most = W > H ? W : H;
    float *in = malloc(sizeof(float) * (size_t)(W * H) * 2), *d = malloc(sizeof(float) * (size_t)(2 * most + 2));
    int *v = malloc(sizeof(int) * (size_t)most);
    unsigned char *o = malloc((size_t)(*w * *h));
    if (in && d && v && o) {
        float *out = in + W * H;
        for (int i = 0; i < W * H; i++) { in[i] = 0; out[i] = 1e12f; }
        for (int y = 0; y < bh; y++)
            for (int x = 0; x < bw; x++) if (bm[y * bw + x] >= 128) {
                const int i = (y + by - *yo * U) * W + x + bx - *xo * U;
                in[i] = 1e12f; out[i] = 0;
            }
        for (int k = 0; k < 2; k++) {
            float *f = k ? out : in;
            for (int x = 0; x < W; x++) edt_line(f + x, H, W, d, v, d + most);
            for (int y = 0; y < H; y++) edt_line(f + y * W, W, 1, d, v, d + most);
        }
        for (int y = 0; y < *h; y++)
            for (int x = 0; x < *w; x++) {
                float a = 0;
                for (int j = 1; j <= 2; j++) for (int i = 1; i <= 2; i++) { const int q = (y * U + j) * W + x * U + i; a += sqrtf(in[q]) - sqrtf(out[q]); }
                a = 128 + a / 4 / U * (128.0f / SDF_PAD);
                o[y * *w + x] = (unsigned char)(a < 0 ? 0 : a > 255 ? 255 : a);
            }
    } else { free(o); o = NULL; }
    free(in); free(d); free(v); stbtt_FreeBitmap(bm, NULL);
    return o;
}

static int jp_thread(void *arg) {
    (void)arg;
    static const char *const FILES[] = { "/system/fonts/NotoSansCJK-Regular.ttc", "/system/fonts/NotoSansCJKjp-Regular.otf", "/system/fonts/NotoSansJP-Regular.otf",
                                         "/system/fonts/DroidSansFallback.ttf",
#ifndef SDL_PLATFORM_ANDROID
                                         "/System/Library/Fonts/\u30D2\u30E9\u30AE\u30CE\u89D2\u30B4\u30B7\u30C3\u30AF W3.ttc",
#endif
                                         "/system/fonts/NotoSerifCJK-Regular.ttc" };
    static const unsigned short MORE[] = { 0x2019, 0x2018, 0x201C, 0x201D, 0x3000, 0x3001, 0x3002, 0x300C, 0x300D, 0x300E, 0x300F, 0x309B, 0x309C, 0x30FB, 0x30FC,
        0x301C, 0x2026, 0x203B, 0x221E, 0x266A, 0x2190, 0x2191, 0x2192, 0x2193, 0x25CB, 0x25CF, 0x25CE, 0x25B3, 0x25B2, 0x25BD, 0x25BC, 0x25A1, 0x25A0,
        0x25C7, 0x25C6, 0x2606, 0x2605, 0xFFE5, 0x00D7 };
    unsigned char *ttf = NULL;
    stbtt_fontinfo fi;
    int ok = 0;
    const uint64_t t0 = now_ns();
    for (size_t k = 0; k < sizeof FILES / sizeof FILES[0] && !ok; k++) {
        FILE *f = fopen(FILES[k], "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        const long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        ttf = n > 0 ? malloc((size_t)n) : NULL;
        ok = ttf && fread(ttf, 1, (size_t)n, f) == (size_t)n && stbtt_InitFont(&fi, ttf, stbtt_GetFontOffsetForIndex(ttf, 0)) && stbtt_FindGlyphIndex(&fi, 0x3042);
        fclose(f);
        if (!ok) { free(ttf); ttf = NULL; }
    }
    g_jp_px = ok ? calloc(ATLAS, ATLAS - JP_Y) : NULL;
    if (g_jp_px) {
        const float sc = stbtt_ScaleForMappingEmToPixels(&fi, 42.0f);
        int n = 0, px = 1, py = 1, shelf = 0, lost = 0;
        for (int c = 0x3041; c <= 0x3096; c++) g_jp[n++].cp = c;
        for (int c = 0x30A1; c <= 0x30F6; c++) g_jp[n++].cp = c;
        for (int c = 0xFF01; c <= 0xFF5E; c++) g_jp[n++].cp = c;
        for (size_t i = 0; i < sizeof MORE / sizeof MORE[0]; i++) g_jp[n++].cp = MORE[i];
        for (int i = 0; i < n; i++) {
            glyph *g = &g_jp[i];
            int adv, lsb, w = 0, h = 0, xo = 0, yo = 0;
            if (!stbtt_FindGlyphIndex(&fi, g->cp)) { lost++; continue; }
            stbtt_GetCodepointHMetrics(&fi, g->cp, &adv, &lsb);
            g->adv = (float)adv * sc;
            unsigned char *bm = jp_sdf(&fi, sc, g->cp, &w, &h, &xo, &yo);
            if (!bm) { g->ok = g->cp == 0x3000; continue; }
            if (px + w + 1 >= ATLAS) { px = 1; py += shelf + 1; shelf = 0; }
            if (py + h + 1 >= ATLAS - JP_Y) { free(bm); lost++; continue; }
            for (int y = 0; y < h; y++) memcpy(g_jp_px + (py + y) * ATLAS + px, bm + y * w, (size_t)w);
            free(bm);
            g->ok = 1;
            g->xo = (float)xo; g->yo = (float)yo; g->w = (float)w; g->h = (float)h;
            g->u0 = (float)px / ATLAS; g->v0 = (float)(JP_Y + py) / ATLAS; g->u1 = (float)(px + w) / ATLAS; g->v1 = (float)(JP_Y + py + h) / ATLAS;
            px += w + 1;
            if (h > shelf) shelf = h;
        }
        g_njp = n;
        fprintf(stderr, "keyboard: %d Japanese characters and signs made in %.0f ms, %d missing\n", n - lost, (double)(now_ns() - t0) / 1e6, lost);
    } else fprintf(stderr, "keyboard: no font with Japanese characters\n");
    free(ttf);
    __atomic_store_n(&g_jp_state, 2, __ATOMIC_RELEASE);
    return 0;
}
static void jp_tick(void) {
    if (!g_font_ok) { gkb_no_font(); return; }
    if (g_jp_state == 0) {
        g_jp_state = 1;
        SDL_Thread *t = SDL_CreateThread(jp_thread, "kana font", NULL);
        if (t) SDL_DetachThread(t); else g_jp_state = 3;
    } else if (__atomic_load_n(&g_jp_state, __ATOMIC_ACQUIRE) == 2) {
        if (g_jp_px) {
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, g_atlas);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, JP_Y, ATLAS, ATLAS - JP_Y, GL_RED, GL_UNSIGNED_BYTE, g_jp_px);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            gl_ge_state_reset();
            free(g_jp_px);
            g_jp_px = NULL;
        }
        g_jp_state = 3;
    }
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

static const glyph *jp_glyph(int cp) {
    if (g_jp_state != 3) return NULL;
    for (int i = 0; i < g_njp; i++) if (g_jp[i].cp == cp) return g_jp[i].ok ? &g_jp[i] : NULL;
    return cp > 0xFF && cp != 0x25A1 ? jp_glyph(0x25A1) : NULL;   /* a box for what the font lacks */
}

static float text_w(const char *s, float size, float spacing) {
    s = btn_text(s);
    const float k = size / SDF_PX;
    float w = 0;
    while (*s) { const glyph *g = find_glyph(utf8(&s)); if (g) w += g->adv * k + spacing; }
    return w;
}

/* align: 0 left, 1 centre, 2 right. y = top of the line. weight: 0 regular, ~0.08 bold */
static float text(float x, float y, float size, const char *s, col c, int align, float weight, float spacing) {
    if (!g_font_ok) return 0;
    s = btn_text(s);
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
"uniform sampler2D T; uniform sampler2D E;\n"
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
"  if (k.y > 7.5) {\n"                                          /* 8: icons of corners; k.w which, k.z line width or 0 filled */
"    vec2 P[8]; float R = h.x / 1.2; vec2 q = l / R;\n"
"    if (k.w < 0.5) {\n"                                        /* shift */
"      P[0] = vec2(0.0, -0.95); P[1] = vec2(0.95, 0.05); P[2] = vec2(0.45, 0.05); P[3] = vec2(0.45, 0.8);\n"
"      P[4] = vec2(-0.45, 0.8); P[5] = vec2(-0.45, 0.05); P[6] = vec2(-0.95, 0.05);\n"
"    } else if (k.w < 1.5) {\n"                                 /* backspace */
"      P[0] = vec2(-1.05, 0.0); P[1] = vec2(-0.45, -0.68); P[2] = vec2(1.05, -0.68); P[3] = vec2(1.05, 0.68);\n"
"      P[4] = vec2(-0.45, 0.68); P[5] = P[0]; P[6] = P[0];\n"
"    } else {\n"                                                /* a wide v, point down */
"      P[0] = vec2(-0.95, -0.28); P[1] = vec2(-0.75, -0.48); P[2] = vec2(0.0, 0.27); P[3] = vec2(0.75, -0.48);\n"
"      P[4] = vec2(0.95, -0.28); P[5] = vec2(0.0, 0.67); P[6] = P[0];\n"
"    }\n"
"    P[7] = P[0];\n"
"    float d = dot(q - P[0], q - P[0]), sg = 1.0;\n"
"    for (int i = 0; i < 7; i++) {\n"
"      vec2 e = P[i] - P[i + 1], w = q - P[i + 1], b = w - e * clamp(dot(w, e) / max(dot(e, e), 1e-5), 0.0, 1.0);\n"
"      d = min(d, dot(b, b));\n"
"      bvec3 t = bvec3(q.y >= P[i + 1].y, q.y < P[i].y, e.x * w.y > e.y * w.x);\n"
"      if (all(t) || !any(t)) sg = -sg;\n"
"    }\n"
"    d = sg * sqrt(d) * R;\n"
"    if (k.z > 0.0) d = abs(d) - k.z * 0.5;\n"
"    o = vec4(c.rgb, c.a * clamp(0.5 - d, 0.0, 1.0)); return;\n"
"  }\n"
"  if (k.y > 6.5) { vec4 t = texture(E, uv); o = vec4(t.rgb, t.a * c.a); return; }\n"   /* 7: a picture (the emoticons) */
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
    glUseProgram(g_prog);
    glUniform1i(glGetUniformLocation(g_prog, "T"), 0);
    glUniform1i(glGetUniformLocation(g_prog, "E"), 1);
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
    gl_ge_state_reset();   /* it bound textures the renderer does not know of */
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

/* a small keyboard: two rows of keys and the space bar */
static void draw_kbb(void) {
    if (g_open || !kbb_visible()) return;
    const box b = kbb_box();
    const float a = (float)C.cog_alpha / 100.0f, r = b.w / 2, cx = b.x + r, cy = b.y + r, s = r / 48.0f;
    const int drag = dragging(TG_KBB);
    const col ink = drag ? RED : alpha(WHITE, 0.92f * a + 0.08f);
    rect(b, r, alpha(TH->cog_bg, drag ? 1.0f : a));
    ring(b, r, 3 * s, drag ? RED : alpha(TH->cog_rim, a));
    ring((box){ cx - 28 * s, cy - 19 * s, 56 * s, 38 * s }, 7 * s, 4 * s, ink);
    for (int row = 0; row < 2; row++)
        for (int k = 0; k < 4; k++) rect((box){ cx + (-19.0f + 11 * (float)k) * s, cy + (-11.0f + 9 * (float)row) * s, 5 * s, 5 * s }, 1.5f * s, ink);
    rect((box){ cx - 12 * s, cy + 7 * s, 24 * s, 5 * s }, 2 * s, ink);
}

/* text no wider than w: smaller first, then cut short */
static void text_fit(float x, float y, float size, const char *s, col c, int align, float weight, float spacing, float w) {
    char b[200];
    snprintf(b, sizeof b, "%s", btn_text(s));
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
        if (mk(r) == MR_IMPORT) snprintf(b, sizeof b, "Pick a zip with one or more mods in it, or a mod's folder. New mods show up below, switched off.");
        else if (mk(r) == MR_NAME) snprintf(b, sizeof b, "Rename the character you are playing. Colors and emojis work too. Save the game to keep it.");
        else if (mk(r) == MR_EYEP) snprintf(b, sizeof b, "%s", EYEP_HINT);
        else if (mk(r) == MR_SKIN) snprintf(b, sizeof b, "Any color for your character's skin, in the salon only. Right opens the sliders, left is the original.");
        else if (mk(r) == MR_HAIR) snprintf(b, sizeof b, "Any color for hair and brows, in the salon only. Right opens the sliders, left is the original.");
        else if (mk(r) == MR_TIPS) snprintf(b, sizeof b, "A second color the hair fades into toward its tips, in the salon only. Right opens the sliders, left is no fade.");
        else if (mk(r) == MR_EYE) snprintf(b, sizeof b, "Any color for the eyes, in the salon only. Right opens the sliders, left is the original.");
        else if (mr_tint(mk(r)) >= 0) snprintf(b, sizeof b, "Writes the color into your character itself. Then save the game as usual. Until it is saved, only you see it.");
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

/* the name in letters alone: this font has neither the colour codes nor the emojis */
static const char *utf8_of(int c, char b[5]);
static void name_words(char *b, size_t size) {
    uint16_t s[NAME_MAX_LEN + 1];
    char c8[5];
    const int n = name_get(s);
    size_t k = (size_t)snprintf(b, size, "Now: ");
    for (int i = 0; i < n; i++) {
        const int ink = gkb_ink_len(s, i, n, NULL);
        if (ink) { i += ink - 1; continue; }
        if (s[i] >= 0xE000 && s[i] < 0xF900) continue;
        const char *u = utf8_of(s[i], c8);
        if (k + strlen(u) + 1 > size) break;
        k += (size_t)snprintf(b + k, size - k, "%s", u);
    }
}

/* a screen with the small window on it, or (whole) with the page along its bottom */
static void fw_icon(float cx, float cy, float s, int whole, col c) {
    ring((box){ cx - 20 * s, cy - 14 * s, 40 * s, 28 * s }, 4 * s, 2.5f * s, c);
    rect(whole ? (box){ cx - 15 * s, cy, 30 * s, 9 * s } : (box){ cx - 1 * s, cy - 9 * s, 16 * s, 12 * s }, 2 * s, c);
}
/* the small window's ground and its top line: what it is for, the colour if it has one, the button back to the whole page */
static void fw_head(box b, const char *title, const char *hex, int rgb, int close) {
    const float v = fw_unit(), cy = b.y + 40 * v;
    rect((box){ b.x - 6 * v, b.y - 4 * v, b.w + 12 * v, b.h + 14 * v }, 22 * v, (col){ 0, 0, 0, 0.28f });
    rect(b, 18 * v, alpha(TH->sheet, 0.97f));
    ring(b, 18 * v, 2 * v, TH->edge);
    rect((box){ b.x + 22 * v, cy - 17 * v, 6 * v, 34 * v }, 3 * v, RED);
    const box q = fw_btn(b, close ? 1 : 0), x = fw_btn(b, 0);
    rect(q, 12 * v, TH->close_bg);
    fw_icon(q.x + q.w / 2, q.y + q.h / 2, v, 1, WHITE);
    if (close) { rect(x, 12 * v, TH->close_bg); text(x.x + x.w / 2, x.y + x.h / 2 - 24 * v, 40 * v, "\xC3\x97", WHITE, 1, 0, 0); }
    float right = q.x - 14 * v;
    if (hex) {
        const box c = { right - 170 * v, cy - 24 * v, 170 * v, 48 * v };
        const int light = rgb >= 0 && (rgb >> 16 & 255) * 3 + (rgb >> 8 & 255) * 6 + (rgb & 255) > 1300;
        rect(c, 10 * v, rgb >= 0 ? (col){ (float)(rgb >> 16 & 255) / 255, (float)(rgb >> 8 & 255) / 255, (float)(rgb & 255) / 255, 1 } : TH->chip);
        ring(c, 10 * v, 2 * v, GREY);
        text(c.x + c.w / 2, cy - 16 * v, 27 * v, hex, light ? (col){ 0.05f, 0.05f, 0.055f, 1 } : WHITE, 1, 0.03f, 0);
        right = c.x - 14 * v;
    }
    text_fit(b.x + 42 * v, cy - 19 * v, 32 * v, title, WHITE, 0, 0.05f, 0.5f * v, right - b.x - 42 * v);
}
static void fw_foot(box b, const char *pad, const char *touch) {
    const float v = fw_unit();
    text_fit(b.x + b.w / 2, b.y + b.h - 38 * v, 20 * v, g_npads ? pad : touch, GREY, 1, 0, 0.5f * v, b.w - 40 * v);
}
/* a picker's window: its value, and its Save */
static void draw_pick(float a) {
    const int k = fw_kind(), tk = mr_tint(k);
    const float v = fw_unit();
    box b = fw_box(0);
    b.y += (1 - a) * 40 * v;
    char s[48], h[10];
    int rgb = -1, can;
    if (tk >= 0) {
        rgb = tint_value(tk); can = tint_can_pick();
        if (can || tint_saved(tk) >= 0) tint_words(tk, rgb, s, sizeof s); else snprintf(s, sizeof s, "Salon only");
    } else if (k == MR_EYEP) {
        can = eyepatch_can_pick();
        const int q = can ? eyepatch_pick() : eyepatch_saved_style();
        if (q == 17) snprintf(s, sizeof s, "Take off"); else if (q) snprintf(s, sizeof s, "Style %d", q); else snprintf(s, sizeof s, can ? "None" : "Salon only");
    } else {
        can = race_can_pick();
        const int q = race_pick(), cur = race_current();
        snprintf(s, sizeof s, "%s", q ? race_name(q - 1) : can ? "No change" : cur >= 0 ? race_name(cur) : "Salon only");
    }
    if (rgb >= 0) snprintf(h, sizeof h, "#%06X", (unsigned)rgb);
    fw_head(b, tk >= 0 ? TINT_LABEL[tk] : k == MR_EYEP ? "Eyepatch" : "Race", rgb >= 0 ? h : NULL, rgb, 1);
    const box vb = fw_line(b, 0), sb = fw_line(b, 1);
    const int save = mr_shown(k + 1), on_save = mr_is_save(mk(g_sel[T_MODS]));
    const float ty = vb.y + vb.h / 2;
    rect(vb, 10 * v, on_save ? TH->chip : TH->row_focus);
    if (!on_save) ring(vb, 10 * v, 3 * v, RED);
    if (can) {
        text(vb.x + 24 * v, ty - 20 * v, 34 * v, "\xE2\x80\xB9", RED, 0, 0.1f, 0);
        text(vb.x + vb.w - 24 * v, ty - 20 * v, 34 * v, "\xE2\x80\xBA", RED, 2, 0.1f, 0);
        if (tk >= 0) { text(vb.x + 50 * v, ty - 13 * v, 22 * v, tint_none(tk), GREY, 0, 0, 0); text(vb.x + vb.w - 50 * v, ty - 13 * v, 22 * v, "Change", GREY, 2, 0, 0); }
    }
    text(vb.x + vb.w / 2, ty - 18 * v, 30 * v, s, can ? WHITE : GREY, 1, 0.05f, 0);
    const int failed = tk >= 0 ? g_tint_fail[tk] : k == MR_EYEP && g_eyep_fail;
    rect(sb, 10 * v, save ? RED : TH->chip);
    if (on_save) ring(sb, 10 * v, 4 * v, WHITE);
    text(sb.x + sb.w / 2, sb.y + sb.h / 2 - 17 * v, 28 * v, failed ? "Could not save, try again" : save ? "Save to character" : "Nothing to save", save ? (col){ 1, 1, 1, 1 } : DIM, 1, 0.05f, 0);
    fw_foot(b, "{L1} {R1}: left or right side   {Triangle}: full menu   {Cross}: close", "Drag this window to move it");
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
        int on = 0, ok = 1, warn = 0, action = 0, dot = -1;
        if (t == T_MODS && mr_is_save(mk(r))) {     /* the Save button: the lower half of its picker's card */
            const int race = mk(r) == MR_RACE_SAVE, failed = mk(r) == MR_EYEP_SAVE ? g_eyep_fail : mr_tint(mk(r)) >= 0 && g_tint_fail[clampi(mr_tint(mk(r)), 0, TINT_N - 1)];
            const box vb = list_value(L, rb);
            rect((box){ rb.x, rb.y - 21 * u, rb.w, rb.h + 21 * u }, 12 * u, focus || g_sel[t] == r - 1 ? TH->row_focus : TH->row);
            if (focus) rect((box){ rb.x, rb.y + 14 * u, 6 * u, rb.h - 28 * u }, 3 * u, RED);
            text_fit(rb.x + 34 * u, rb.y + rb.h / 2 - 12 * u, 22 * u, race ? "Not saved yet: nothing has changed" : failed ? "Could not save on this character" : "Not saved yet: only you see it", TH->warn, 0, 0, 0.5f * u, vb.x - rb.x - 50 * u);
            rect(vb, 10 * u, TH->action_bg);
            text(vb.x + vb.w / 2, vb.y + vb.h / 2 - 16 * u, 28 * u, "SAVE", WHITE, 1, 0.08f, 3 * u);
            continue;
        }
        if (t == T_MODS && mk(r) == MR_IMPORT) {
            label = "Import mods"; value = "IMPORT"; action = 1;
            hint = "From a zip or a folder on this device";
        } else if (t == T_MODS && mk(r) == MR_NAME) {
            static char nh[128];
            label = "Character name"; ok = name_can(); value = ok ? "CHANGE" : "-"; action = ok;
            if (ok) name_words(nh, sizeof nh);
            hint = ok ? nh : "Load your character first";
        } else if (t == T_MODS && mr_tint(mk(r)) >= 0) {
            const int k = clampi(mr_tint(mk(r)), 0, TINT_N - 1), can = tint_can_pick(), sv = tint_saved(k);
            static char th[96];
            label = TINT_LABEL[k]; ok = can; on = can && tint_pick(k) != TINT_NONE;
            value = tint_words(k, tint_value(k), note, sizeof note);
            dot = tint_value(k);
            if (sv >= 0) snprintf(th, sizeof th, "This character has #%06X saved%s", (unsigned)sv & 0xFFFFFFu, can ? "" : ". Change it in the salon");
            else snprintf(th, sizeof th, "%s", can ? k == TINT_TIPS ? "Fades the hair into a second color" : "Hex, hue, saturation and brightness. Then save it" : "Can be changed in the salon only");
            hint = th;
        } else if (t == T_MODS && mk(r) == MR_RACE) {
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
        const int fl = t == T_MODS && is_pick(mk(r));
        const float w = vb.x - rb.x - (fl ? 134 : 50) * u, ty = rb.y + rb.h / 2 - (hint ? 34 : 17) * u;
        if (fl) { const box q = list_float(L, rb); rect(q, 10 * u, TH->chip); fw_icon(q.x + q.w / 2, q.y + q.h / 2, u, 0, ok ? WHITE : DIM); }
        text_fit(rb.x + 34 * u, ty, 28 * u, label, !ok ? DIM : focus ? WHITE : TH->label, 0, 0.03f, 0.5f * u, w);
        if (hint) text_fit(rb.x + 34 * u, ty + 38 * u, 20 * u, hint, warn ? TH->warn : GREY, 0, 0, 0.5f * u, w);
        rect(vb, 10 * u, action ? TH->action_bg : on ? TH->tab_on : TH->chip);
        if (!action && ok) {
            text(vb.x + 26 * u, vb.y + vb.h / 2 - 17 * u, 30 * u, "\xE2\x80\xB9", focus ? RED : DIM, 0, 0.1f, 0);
            text(vb.x + vb.w - 26 * u, vb.y + vb.h / 2 - 17 * u, 30 * u, "\xE2\x80\xBA", focus ? RED : DIM, 2, 0.1f, 0);
        }
        if (dot >= 0) {     /* the colour itself, before its number */
            const float d = 26 * u, x = vb.x + vb.w / 2 - text_w(value, 28 * u, 0) / 2 - d / 2 - 6 * u;
            rect((box){ x - 2 * u, vb.y + vb.h / 2 - d / 2 - 2 * u, d + 4 * u, d + 4 * u }, d / 2 + 2 * u, WHITE);
            rect((box){ x, vb.y + vb.h / 2 - d / 2, d, d }, d / 2, (col){ (float)(dot >> 16) / 255, (float)(dot >> 8 & 255) / 255, (float)(dot & 255) / 255, 1 });
        }
        text_fit(vb.x + vb.w / 2 + (dot >= 0 ? 18 * u : 0), vb.y + vb.h / 2 - 16 * u, 28 * u, value, on || action ? WHITE : GREY, 1, 0.05f, 0, vb.w - (dot >= 0 ? 136 : 100) * u);
    }
    if (n > LIST_ROWS) {     /* how far down the list */
        const box a = list_box(L, 0), z = list_box(L, LIST_ROWS - 1);
        const float x = L->content.x + L->content.w - 28 * u, h = z.y + z.h - a.y, part = (float)LIST_ROWS / (float)n;
        rect((box){ x, a.y, 8 * u, h }, 4 * u, TH->track);
        rect((box){ x, a.y + h * (float)g_top[t] / (float)n, 8 * u, h * part < 40 * u ? 40 * u : h * part }, 4 * u, RED);
    }
}

/* a face button's sign alone: the shape, or the type's letter. q: half its size, t: line width */
static void btn_mark(int button, float cx, float cy, float q, float t, col c) {
    const char l[2] = { (char)btn_letter(button), 0 };
    button = btn_shown(button);
    if (l[0]) { text(cx, cy - q * 2.7f * 0.6f, q * 2.7f, l, c, 1, 0.09f, 0); return; }
    if (button == BTN_CROSS) cross_line(cx, cy, q * 0.92f, t, c);
    else if (button == BTN_CIRCLE) ring((box){ cx - q, cy - q, 2 * q, 2 * q }, q, t, c);
    else if (button == BTN_SQUARE) ring((box){ cx - q * 0.91f, cy - q * 0.91f, 1.82f * q, 1.82f * q }, t * 0.5f, t, c);
    else tri_line(cx, cy, q * 1.13f, t, c);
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
    text_fit(b.x + 44 * u, b.y + 22 * u, 30 * u, it ? it->label : mrow < 0 ? TAB_N[g_tab] : mk(mrow) == MR_IMPORT ? "Import mods" : mk(mrow) == MR_NAME ? "Character name" : mk(mrow) == MR_EYEP ? "Eyepatch" : mk(mrow) == MR_EYEP_SAVE ? "Save eyepatch to character" : mk(mrow) == MR_SKIN ? "Skin color" : mk(mrow) == MR_SKIN_SAVE ? "Save skin color to character" : mk(mrow) == MR_HAIR ? "Hair color" : mk(mrow) == MR_HAIR_SAVE ? "Save hair color to character" : mk(mrow) == MR_TIPS ? "Hair tips" : mk(mrow) == MR_TIPS_SAVE ? "Save hair tips to character" : mk(mrow) == MR_EYE ? "Eye color" : mk(mrow) == MR_EYE_SAVE ? "Save eye color to character" : mk(mrow) == MR_RACE ? "Race" : mk(mrow) == MR_RACE_SAVE ? "Save race to character" : mods_label(mi(mrow)), WHITE, 0, 0.03f, 0.5f * u, vb.x - b.x - 64 * u);
    text_fit(b.x + 44 * u, b.y + 64 * u, 19 * u, it || mrow >= 0 ? "D-pad: choose and change   {Triangle}: full menu" : "{Triangle}: full menu", GREY, 0, 0, 0.5f * u, vb.x - b.x - 64 * u);
    if (g_tab == T_MODS && g_sel[g_tab] < list_len(g_tab)) {     /* a row of the Mods list: the eyepatch, or a mod's switch */
        const int r = g_sel[g_tab];
        char v[48];
        if (mk(r) == MR_IMPORT) snprintf(v, sizeof v, "IMPORT");
        else if (mk(r) == MR_NAME) snprintf(v, sizeof v, "%s", name_can() ? "CHANGE" : "-");
        else if (mk(r) == MR_RACE) {
            const int can = race_can_pick(), q = race_pick(), cur = race_current();
            snprintf(v, sizeof v, "%s", q ? race_name(q - 1) : can ? "No change" : cur >= 0 ? race_name(cur) : "Salon only");
        }
        else if (mr_is_save(mk(r))) snprintf(v, sizeof v, "SAVE");
        else if (mr_tint(mk(r)) >= 0) { if (tint_can_pick() || tint_saved(mr_tint(mk(r))) >= 0) tint_words(mr_tint(mk(r)), tint_value(mr_tint(mk(r))), v, sizeof v); else snprintf(v, sizeof v, "Salon only"); }
        else if (mk(r) == MR_EYEP) {
            const int can = eyepatch_can_pick(), q = can ? eyepatch_pick() : eyepatch_saved_style();
            if (q == 17) snprintf(v, sizeof v, "Take off"); else if (q) snprintf(v, sizeof v, "Style %d", q); else snprintf(v, sizeof v, can ? "None" : "Salon only");
        }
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
        if (it->kind == K_INFO) text_fit(vb.x + vb.w / 2, vb.y + vb.h / 2 - 16 * u, 28 * u, v, WHITE, 1, 0.05f, 0, vb.w - 24 * u);
        else if (it->kind == K_ACTION) text(vb.x + vb.w / 2, vb.y + vb.h / 2 - 15 * u, 26 * u, action_text(it->id), WHITE, 1, 0.08f, 3 * u);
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
    if (c > 0.001f) { if (fw_kind() >= 0) draw_pick(c * slide); else draw_bar(c * slide); }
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
    text(L.rail.x + 30 * u, (float)g_ch - 154 * u, 20 * u, "{Triangle}   collapse", DIM, 0, 0, 1.5f * u);
    text(L.rail.x + 30 * u, (float)g_ch - 120 * u, 20 * u, "{L} / {R}   switch tab", DIM, 0, 0, 1.5f * u);
    text(L.rail.x + 30 * u, (float)g_ch - 86 * u, 20 * u, "{Cross}   close", DIM, 0, 0, 1.5f * u);
    text(L.rail.x + 30 * u, (float)g_ch - 52 * u, 20 * u, "{Select} + {Start}   open", DIM, 0, 0, 1.5f * u);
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
        } else if (it->kind == K_INFO) {
            text_fit(vb.x + vb.w - 20 * u, vb.y + vb.h / 2 - 17 * u, 30 * u, v, WHITE, 2, 0.05f, 0.5f * u, vb.w - 20 * u);
        } else if (it->kind == K_ACTION) {
            rect(vb, 10 * u, TH->action_bg);
            text(vb.x + vb.w / 2, vb.y + vb.h / 2 - 15 * u, 26 * u, action_text(it->id), WHITE, 1, 0.08f, 3 * u);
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
    text_fit(L.content.x + 34 * u, (float)g_ch - 70 * u, 21 * u, is_list(g_tab) ? list_note()[0] ? list_note() : "D-pad: choose and change   {Circle}: change   Touch: drag to scroll, tap to change"
                                                                                   : row_note()[0] ? row_note() : "D-pad: choose and change   {Circle}: change   Touch: tap a value, drag a slider",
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
        float rgb[3];
        if (face) btn_colour(btn_shown(i == PV_TRI ? BTN_TRIANGLE : i == PV_CIR ? BTN_CIRCLE : i == PV_CRO ? BTN_CROSS : BTN_SQUARE), rgb);   /* the button itself, not what the game calls it */
        const col own = pre ? ink : face && btn_type() ? (col){ rgb[0], rgb[1], rgb[2], 1 } : (col){ c->r, c->g, c->b, 1 };   /* the symbol's own colour */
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
        case PV_TRI: btn_mark(BTN_TRIANGLE, c->cx, c->cy, sr, st, m); break;
        case PV_CIR: btn_mark(btn_shown(BTN_CIRCLE), c->cx, c->cy, sr, st, m); break;
        case PV_CRO: btn_mark(btn_shown(BTN_CROSS), c->cx, c->cy, sr, st, m); break;
        case PV_SQU: btn_mark(BTN_SQUARE, c->cx, c->cy, sr, st, m); break;
        case PV_UP: arrow(c->cx, c->cy, c->rx * 0.42f, 0, th * 0.6f, m); break;
        case PV_RIGHT: arrow(c->cx, c->cy, c->rx * 0.42f, 1, th * 0.6f, m); break;
        case PV_DOWN: arrow(c->cx, c->cy, c->rx * 0.42f, 2, th * 0.6f, m); break;
        case PV_LEFT: arrow(c->cx, c->cy, c->rx * 0.42f, 3, th * 0.6f, m); break;
        case PV_L: name = btn_cap(full ? BTN_L1 : BTN_L); break;
        case PV_R: name = btn_cap(full ? BTN_R1 : BTN_R); break;
        case PV_L2: name = btn_cap(BTN_L2); break;
        case PV_R2: name = btn_cap(BTN_R2); break;
        case PV_L3: name = btn_cap(BTN_L3); break;
        case PV_R3: name = btn_cap(BTN_R3); break;
        case PV_SELECT: name = btn_cap(BTN_SELECT); break;
        case PV_START: name = btn_cap(BTN_START); break;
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

static void draw_button(box b, float u, const char *s, int focus) {
    rect(b, 12 * u, focus ? TH->row_focus : TH->chip);
    if (focus) ring(b, 12 * u, 3 * u, RED);
    text(b.x + b.w / 2, b.y + b.h / 2 - 18 * u, 32 * u, s, WHITE, 1, 0.06f, 1 * u);
}

static void draw_prompt(void) {
    static join_prompt P;
    static char mine[96];
    static uint64_t mine_t;
    P = *multi_prompt();   /* one picture's worth: the game's thread may be typing */
    for (int f = 0; f < 3; f++) P.text[f][sizeof P.text[f] - 1] = 0;
    P.error[sizeof P.error - 1] = 0;
    const prompt_lay L = prompt_layout(&P);
    const float u = L.u;
    rect((box){ 0, 0, (float)g_cw, (float)g_ch }, 0, (col){ 0, 0, 0, 0.55f });
    rect(L.all, 18 * u, TH->sheet);
    ring(L.all, 18 * u, 2 * u, TH->edge);
    rect((box){ L.all.x + 40 * u, L.all.y + 36 * u, 8 * u, 52 * u }, 2 * u, RED);
    text(L.all.x + 66 * u, L.all.y + 38 * u, 42 * u, P.mode == JP_HOST ? "HOST A ROOM" : P.mode == JP_JOIN ? "JOIN A ROOM" : "ROOM PASSWORD", WHITE, 0, 0.08f, 3 * u);
    if (P.mode == JP_JOIN) text_fit(L.all.x + 40 * u, L.note_y, 26 * u, P.error[0] ? P.error : "Type the address the host's screen shows", P.error[0] ? TH->warn : GREY, 0, 0, 0.5f * u, L.all.w - 80 * u);
    if (P.mode == JP_PASSWORD) text(L.all.x + 40 * u, L.note_y, 26 * u, P.wrong ? "Wrong password: try again" : "This room needs a password", P.wrong ? TH->warn : GREY, 0, 0, 0.5f * u);
    for (int f = JP_ADDR; f <= JP_PASS; f++) {
        if (!jp_shown(&P, f)) continue;
        const box b = L.field[f];
        const int focus = P.sel == f;
        rect(b, 12 * u, focus ? TH->row_focus : TH->row);
        if (focus) rect((box){ b.x, b.y + 14 * u, 6 * u, b.h - 28 * u }, 3 * u, RED);
        text(b.x + 30 * u, b.y + b.h / 2 - 17 * u, 30 * u, f == JP_ADDR ? "Host address" : f == JP_PORT ? "Port" : P.mode == JP_HOST ? "Password (optional)" : "Password", focus ? WHITE : TH->label, 0, 0.03f, 0.5f * u);
        char v[72];
        if (f == JP_PASS) { size_t n = strlen(P.text[f]); if (n > 60) n = 60; memset(v, '*', n); v[n] = 0; }
        else snprintf(v, sizeof v, "%s", P.text[f]);
        if (focus) strcat(v, "_");
        text_fit(b.x + 400 * u, b.y + b.h / 2 - 19 * u, 34 * u, v, WHITE, 0, 0.03f, 0.5f * u, b.w - 430 * u);
    }
    if (P.osk && gkb_has_ui()) return;   /* draw_keyboard */
    if (P.osk) {
        for (int r = 0; r < JP_OSK_ROWS; r++)
            for (int c = 0; c < JP_OSK_COLS; c++) {
                const char k[2] = { jp_osk_char(P.osk_shift, r, c), 0 };
                draw_button(L.key[r][c], u, k, r == P.osk_y && c == P.osk_x);
            }
        draw_button(L.shift, u, P.osk_shift ? "{Triangle}: a b c" : "{Triangle}: A B C", 0);
        draw_button(L.del, u, "{Square}: delete", 0);
        draw_button(L.done, u, "{Cross}: done", 0);
        return;
    }
    if (P.mode == JP_HOST) {
        const uint64_t t = now_ns();
        if (!mine_t || t - mine_t > 2000000000ull) { snprintf(mine, sizeof mine, "%s", multi_my_address()); mine_t = t; }
        char line[180];
        if (mine[0]) snprintf(line, sizeof line, "Friends join with this address: %s", mine);
        else snprintf(line, sizeof line, "No network: turn Wi-Fi on so friends can join");
        text_fit(L.all.x + 40 * u, L.foot_y, 26 * u, line, WHITE, 0, 0.02f, 0.5f * u, L.all.w - 80 * u);
    } else text(L.all.x + 40 * u, L.foot_y, 24 * u,
#ifdef SDL_PLATFORM_ANDROID
                "{Circle}: choose   {Cross}: back",
#else
                "Enter or {Circle}: accept   Esc or {Cross}: back",
#endif
                GREY, 0, 0, 0.5f * u);
    draw_button(L.ok, u, P.mode == JP_HOST ? "HOST" : P.mode == JP_JOIN ? "JOIN" : "OK", P.sel == JP_OK);
    draw_button(L.cancel, u, "CANCEL", P.sel == JP_CANCEL);
}

/* ---- the text keyboard's picture ---- */

#define EMOJI_KEY 0x0938c54b1a075d23ull   /* the sheet with the game's 70 emoticons, 12 pixel cells */
static GLuint g_em_tex;
static int g_em_src;                      /* 0 none yet, 1 the pack's (HD UI), 2 the game's own */
static uint32_t *volatile g_em_game;      /* the game's sheet as it was decoded, 256x512 */
static uint8_t *g_em_px;
static int g_em_w, g_em_h, g_em_ent = -1, g_em_try = -1;
static volatile int g_em_state;           /* 0 idle, 1 a thread decodes the picture, 2 decoded */

/* gl_ge.c: every 256x512 texture it decodes itself passes here; the emoticons are told by their colours */
void ui_sheet_seen(const uint32_t *px) {
    static const struct { short x, y; uint32_t c; } P[] = { { 3, 79, 0xFF7B73FC }, { 6, 84, 0xFF7B73FC }, { 15, 79, 0xFFFB7393 },
        { 27, 79, 0xFF52FCFC }, { 39, 79, 0xFF0199FF }, { 75, 79, 0xFF5FFE5C }, { 98, 96, 0xFF64AFFF } };
    if (g_em_game) return;
    for (size_t i = 0; i < sizeof P / sizeof P[0]; i++) if (px[P[i].y * 256 + P[i].x] != P[i].c) return;
    uint32_t *c = malloc(256 * 512 * 4);
    if (!c) return;
    memcpy(c, px, 256 * 512 * 4);
    __atomic_store_n(&g_em_game, c, __ATOMIC_RELEASE);
    fprintf(stderr, "keyboard: the game's emoticon sheet is known\n");
}
static int em_thread(void *arg) {
    (void)arg;
    g_em_px = texpack_load(g_em_try, &g_em_w, &g_em_h);
    __atomic_store_n(&g_em_state, 2, __ATOMIC_RELEASE);
    return 0;
}
static void em_upload(const void *px, int w, int h) {
    if (!g_em_tex) glGenTextures(1, &g_em_tex);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_em_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl_ge_state_reset();
}
/* Which sheet: the pack's while HD UI is on and has one, else the game's. Render thread, now and then. */
static void em_tick(void) {
    const int st = __atomic_load_n(&g_em_state, __ATOMIC_ACQUIRE);
    if (st == 1) return;
    const int ent = texpack_find_key(EMOJI_KEY);
    if (st == 2) {
        if (g_em_px && g_em_try == ent) { em_upload(g_em_px, g_em_w, g_em_h); g_em_src = 1; g_em_ent = ent; }
        if (g_em_px) texpack_free(g_em_px); else g_em_ent = ent;   /* unreadable: the game's own serves */
        g_em_px = NULL;
        g_em_state = 0;
    }
    if (ent >= 0 && ent != g_em_ent) {
        g_em_try = ent;
        g_em_state = 1;
        SDL_Thread *t = SDL_CreateThread(em_thread, "emoticons", NULL);
        if (t) SDL_DetachThread(t); else { g_em_state = 0; g_em_ent = ent; }
    } else if (g_em_src != 2 && (ent < 0 || g_em_src == 0)) {
        const uint32_t *g = __atomic_load_n(&g_em_game, __ATOMIC_ACQUIRE);
        if (g) { em_upload(g, 256, 512); g_em_src = 2; }
        else g_em_src = 0;
        if (ent < 0) g_em_ent = -1;
    }
    gkb_sheet_ready(g_em_src != 0);
}
static void emoji(float cx, float cy, float size, int cp) {
    /* where each code's picture is: 0..6 the short row at (170, 66), then three rows of 21 from (0, 78); as the game draws them in chat */
    static const uint8_t CELL[70] = { 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 69, 0, 1, 2, 3, 4, 5, 6 };
    if (cp < 0xEF20 || cp >= 0xEF20 + 70 || !g_em_src) return;
    const int i = CELL[cp - 0xEF20];
    const float x = i < 7 ? 170 + 12 * (float)i : 12 * (float)((i - 7) % 21), y = i < 7 ? 66 : 78 + 12 * (float)((i - 7) / 21), e = 0.12f;
    quad(cx - size / 2, cy - size / 2, size, size, 7, 0, 0, 0, (col){ 1, 1, 1, 1 }, (x + e) / 256, (y + e) / 512, (x + 12 - e) / 256, (y + 12 - e) / 512);
}

static const char *utf8_of(int c, char b[5]) {
    if (c < 0x80) { b[0] = (char)c; b[1] = 0; }
    else if (c < 0x800) { b[0] = (char)(0xC0 | c >> 6); b[1] = (char)(0x80 | (c & 63)); b[2] = 0; }
    else { b[0] = (char)(0xE0 | c >> 12); b[1] = (char)(0x80 | (c >> 6 & 63)); b[2] = (char)(0x80 | (c & 63)); b[3] = 0; }
    return b;
}
static int is_emoji(int c) { return c >= 0xEF20 && c < 0xEF20 + 70; }
/* one line of text centred on cy */
static float ctext(float x, float cy, float size, const char *s, col c, int align) { return text(x, cy - size * 0.6f, size, s, c, align, 0.03f, 0); }

static const col KB_INK = { 0.05f, 0.05f, 0.055f, 1 }, KB_RIM = { 0.38f, 0.385f, 0.415f, 1 };
/* a face button in its round, as the hints show it */
static void kb_symbol(float cx, float cy, float r, int button) {
    col c = { 0, 0, 0, 1 };
    float rgb[3];
    btn_colour(button, rgb);
    c.r = rgb[0]; c.g = rgb[1]; c.b = rgb[2];
    rect((box){ cx - r, cy - r, 2 * r, 2 * r }, r, KB_INK);
    ring((box){ cx - r, cy - r, 2 * r, 2 * r }, r, r * 0.09f, KB_RIM);
    btn_mark(button, cx, cy, r * 0.5f, r * 0.17f, c);
}
static float kb_cap(float x, float cy, float v, const char *s) {
    const float w = text_w(s, 18 * v, 0) + 22 * v;
    rect((box){ x, cy - 15 * v, w, 30 * v }, 8 * v, KB_INK);
    ring((box){ x, cy - 15 * v, w, 30 * v }, 8 * v, 1.5f * v, KB_RIM);
    ctext(x + w / 2, cy, 18 * v, s, WHITE, 1);
    return w;
}

/* a colour of the game's text, as a round with a rim so that black shows too */
static col kb_rgb(int rgb) { return (col){ (float)(rgb >> 16 & 255) / 255, (float)(rgb >> 8 & 255) / 255, (float)(rgb & 255) / 255, 1 }; }
static void kb_ink_dot(float cx, float cy, float r, int rgb) {
    const col c = kb_rgb(rgb);
    rect((box){ cx - r, cy - r, 2 * r, 2 * r }, r, c);
    ring((box){ cx - r, cy - r, 2 * r, 2 * r }, r, r * 0.14f, GREY);
}

/* a key's word with the button that presses it in front */
static void kb_cap_label(float cx, float cy, float v, const char *cap, const char *s, col c) {
    const float cw = text_w(cap, 18 * v, 0) + 22 * v, w = cw + 10 * v + text_w(s, 26 * v, 0);
    kb_cap(cx - w / 2, cy, v, cap);
    ctext(cx - w / 2 + cw + 10 * v, cy, 26 * v, s, c, 0);
}

/* the chosen speech bubble, as the game draws the three over the character */
static void kb_bubble(float x, float cy, float v, int kind) {
    const box b = { x, cy - 22 * v, 58 * v, 36 * v };
    if (kind == 1) {   /* shouting: points all round */
        rect((box){ b.x + 5 * v, b.y + 5 * v, b.w - 10 * v, b.h - 10 * v }, 2 * v, WHITE);
        for (int i = 0; i < 4; i++) { arrow(b.x + (11 + 12 * (float)i) * v, b.y + 4 * v, 9 * v, 0, 0, WHITE); arrow(b.x + (11 + 12 * (float)i) * v, b.y + b.h - 4 * v, 9 * v, 2, 0, WHITE); }
        for (int i = 0; i < 2; i++) { arrow(b.x + 4 * v, b.y + (12 + 12 * (float)i) * v, 9 * v, 3, 0, WHITE); arrow(b.x + b.w - 4 * v, b.y + (12 + 12 * (float)i) * v, 9 * v, 1, 0, WHITE); }
        return;
    }
    rect(b, kind == 2 ? 18 * v : 10 * v, WHITE);
    if (kind == 2) {   /* thinking: two small rounds below */
        rect((box){ b.x + 12 * v, b.y + b.h - 1 * v, 10 * v, 10 * v }, 5 * v, WHITE);
        rect((box){ b.x + 5 * v, b.y + b.h + 8 * v, 6 * v, 6 * v }, 3 * v, WHITE);
    } else arrow(b.x + 18 * v, b.y + b.h + 3 * v, 12 * v, 2, 0, WHITE);
}

/* Dark letters stand on a light ground, here as on the keys. */
static int kb_ink_dark(int rgb) { return (rgb >> 16 & 255) * 3 + (rgb >> 8 & 255) * 6 + (rgb & 255) < 980; }
static const col KB_LIGHT = { 0.80f, 0.83f, 0.88f, 1 };

static void kb_text_bar(const gkb_view *k, const kb_lay *L) {
    const float v = L->v, cy = L->y0 + 484 * v, S = 38 * v, E = 46 * v;
    const box b = kb_bar_box(L);
    rect(b, 14 * v, alpha(TH->sheet, 0.95f));
    ring(b, 14 * v, 2 * v, TH->edge);
    char n[32], c8[5];
    float x0 = b.x + 28 * v;
    if (k->chat) { kb_bubble(b.x + 20 * v, cy, v, k->bubble); x0 = b.x + 102 * v; }
    kb_ink_dot(x0 + 15 * v, cy, 15 * v, k->ink);   /* the colour the next letter gets */
    x0 += 48 * v;
    const int full = k->left <= 0;
    if (full) snprintf(n, sizeof n, "Full");
    else snprintf(n, sizeof n, "%d left", k->left);
    ctext(b.x + b.w - 24 * v, cy, 25 * v, n, full ? TH->warn : GREY, 2);
    const float room = b.x + b.w - 160 * v - x0;
    float at[129];
    at[0] = 0;
    for (int i = 0; i < k->len; i++) at[i + 1] = at[i] + (k->tint[i] >= 0 ? 22 * v : is_emoji(k->text[i]) ? E + 2 * v : text_w(utf8_of(k->text[i], c8), S, 0));
    static float off;   /* a long line slides only as far as the cursor needs, so it stands still under a finger */
    if (off > at[k->len] - room) off = at[k->len] - room;
    if (off < at[k->cursor] - room) off = at[k->cursor] - room;
    if (off > at[k->cursor]) off = at[k->cursor];
    if (off < 0) off = 0;
    SDL_LockSpinlock(&g_kb_txt_lock);
    g_kb_txt.n = k->len;
    for (int i = 0; i <= k->len; i++) g_kb_txt.x[i] = x0 + at[i] - off;
    g_kb_txt.lo = x0 - 20 * v; g_kb_txt.hi = x0 + room + 20 * v;   /* at an edge: one character further */
    SDL_UnlockSpinlock(&g_kb_txt_lock);
    col ink = WHITE;
    int dark = 0;
    for (int i = 0; i < k->len; i++) {
        const float x = x0 + at[i] - off;
        const int ic = k->tint[i] >= 0;
        if (ic) { ink = kb_rgb(k->tint[i]); dark = kb_ink_dark(k->tint[i]); }   /* also when it has slid out of sight */
        if (at[i] - off < -0.5f || at[i + 1] - off > room + 60 * v) continue;
        if (dark && !ic && !is_emoji(k->text[i])) rect((box){ x - v, cy - 20 * v, at[i + 1] - at[i] + 2 * v, 40 * v }, 0, KB_LIGHT);
        if (ic) kb_ink_dot(x + 11 * v, cy + 20 * v, 6 * v, k->tint[i]);   /* small and low: it can be seen and deleted, it is no letter */
        else if (is_emoji(k->text[i])) emoji(x + E / 2 + v, cy, E, k->text[i]);
        else ctext(x, cy, S, utf8_of(k->text[i], c8), ink, 0);
    }
    if (now_ns() / 500000000ull % 3 != 2 || g_kb_cur) rect((box){ x0 + at[k->cursor] - off, cy - 22 * v, 3 * v, 44 * v }, 0, RED);
}

/* left to right from one colour to another */
static void blend(box b, float rad, int rgb0, int rgb1) {
    rect(b, rad, kb_rgb(rgb0));
    const col c = kb_rgb(rgb1);
    for (int i = g_nv - 6; i < g_nv; i++) if (g_v[i].lx > 0) { g_v[i].r = c.r; g_v[i].g = c.g; g_v[i].b = c.b; }
}
static void kb_slider(const gkb_view *k, const gkb_key *q, const kb_lay *L) {
    static const char *const NAME[4] = { "Hue", "Saturation", "Brightness", "Fade starts" };
    const box b = kb_slide_box(L, q);
    const float v = L->v, cy = b.y + b.h / 2, r = b.h / 2;
    const int which = q->cp, h = k->hsv[0], s = k->hsv[1], l = k->hsv[2];
    ctext(b.x - 180 * v, cy, 26 * v, NAME[which], WHITE, 0);
    if (which == 0) {   /* the rainbow: between two of its six corners the colours run evenly */
        rect((box){ b.x - r, b.y, b.h, b.h }, r, kb_rgb(0xFF0000));
        rect((box){ b.x + b.w - r, b.y, b.h, b.h }, r, kb_rgb(0xFF0000));
        for (int i = 0; i < 6; i++) blend((box){ b.x + b.w * (float)i / 6, b.y, b.w / 6, b.h }, 0, gkb_hsv(60 * i, 100, 100), gkb_hsv(60 * i + 60, 100, 100));
    } else if (which == 3) blend((box){ b.x - r, b.y, b.w + 2 * r, b.h }, r, tint_shown(TINT_HAIR), gkb_hsv(h, s, l));   /* the hair itself, from the crown to the tips */
    else blend((box){ b.x - r, b.y, b.w + 2 * r, b.h }, r, which == 1 ? gkb_hsv(h, 0, l) : 0, which == 1 ? gkb_hsv(h, 100, l) : gkb_hsv(h, s, 100));
    const float x = b.x + b.w * (float)k->hsv[which] / (which == 3 ? 7 : which ? 100 : 360), R = 27 * v;
    rect((box){ x - R - 2 * v, cy - R - 2 * v, 2 * R + 4 * v, 2 * R + 4 * v }, R + 2 * v, (col){ 0, 0, 0, 0.45f });
    rect((box){ x - R, cy - R, 2 * R, 2 * R }, R, (col){ 1, 1, 1, 1 });
    rect((box){ x - R + 5 * v, cy - R + 5 * v, 2 * R - 10 * v, 2 * R - 10 * v }, R - 5 * v, kb_rgb(which ? gkb_hsv(h, s, l) : gkb_hsv(h, 100, 100)));
}

static void draw_keyboard(void) {
    static gkb_view k;
    gkb_get(&k);
    if (!k.open) return;
    const kb_lay L = kb_layout(k.floating);
    const float v = L.v, top = L.y0 + 560 * v;
    char c8[5];
    if (k.page == GKB_HEX && strlen(k.hex) == 6) k.ink = (int)strtol(k.hex, NULL, 16);   /* the circles show it before Use */
    if (k.open != 2 && k.open != 4) kb_text_bar(&k, &L);
    if (k.floating) {
        char h[8] = "#______";
        for (int i = 0; k.hex[i]; i++) h[i + 1] = k.hex[i];
        fw_head(fw_box(1), k.done, h, strlen(k.hex) == 6 ? (int)strtol(k.hex, NULL, 16) : -1, 0);
        fw_foot(fw_box(1), "{L1} {R1}: left or right side   {Triangle}: whole page   {Circle}: choose", "Drag this window to move it");
    } else {
        rect((box){ -4, top, (float)g_cw + 8, (float)g_ch - top + 8 }, 0, alpha(TH->sheet, 1));
        rect((box){ 0, top, (float)g_cw, 3 * v }, 0, RED);
    }

    static const char *const TAB_N[GKB_PAGES] = { "ABC", "\uFF21\uFF22\uFF23 wide", "? # 1", "\u221E \u2606", "\u304B\u306A", "\u30AB\u30CA", "Emoji", "Color" };
    int page[GKB_PAGES];
    const int nt = kb_tabs(&k, page);
    if (k.floating) {}
    else if (k.open == 4) {
        ctext((float)g_cw / 2, L.y0 + 604 * v, 34 * v, k.done, WHITE, 1);
        const box b = kb_float_box(&L);
        rect(b, 10 * v, TH->chip);
        kb_symbol(b.x + 32 * v, b.y + b.h / 2, 16 * v, BTN_TRIANGLE);
        fw_icon(b.x + 82 * v, b.y + b.h / 2, v, 0, WHITE);
        ctext(b.x + 116 * v, b.y + b.h / 2, 26 * v, "Window", WHITE, 0);
    }
    else {
        kb_cap(L.m, L.y0 + 604 * v, v, "{L1}");
        kb_cap((float)g_cw - L.m - text_w("{R1}", 18 * v, 0) - 22 * v, L.y0 + 604 * v, v, "{R1}");
    }
    for (int i = 0; i < nt; i++) {
        const box b = kb_tab_box(&L, i, nt);
        const int on = page[i] == k.page || (page[i] == GKB_COLOR && k.page == GKB_HEX);
        rect(b, 8 * v, on ? TH->row_focus : TH->row);
        if (on) rect((box){ b.x + 12 * v, b.y + b.h - 4 * v, b.w - 24 * v, 4 * v }, 2 * v, RED);
        const int ic = page[i] == GKB_COLOR;   /* the colour in use, before the word */
        const float cx = b.x + b.w / 2 + (page[i] == GKB_EMOJI ? 24 * v : ic ? 19 * v : 0);
        if (ic) kb_ink_dot(cx - text_w("Color", 26 * v, 0) / 2 - 24 * v, b.y + b.h / 2, 14 * v, k.ink);
        if (page[i] == GKB_EMOJI) emoji(b.x + b.w / 2 - 32 * v, b.y + b.h / 2, 40 * v, 0xEF3C);
        ctext(cx, b.y + b.h / 2, 26 * v, TAB_N[page[i]], on ? WHITE : GREY, 1);
    }

    for (int i = 0; i < k.nkeys; i++) {
        const gkb_key *q = &k.key[i];
        const box b = kb_key_box(&L, q);
        const float cx = b.x + b.w / 2, cy = b.y + b.h / 2;
        const int on = i == k.sel, send = q->fn == GKF_SEND || q->fn == GKF_USE, plain = q->fn == GKF_CHAR;
        const int dark = plain && !is_emoji(q->cp) && kb_ink_dark(k.ink);
        rect(b, 10 * v, send ? RED : dark ? KB_LIGHT : on ? TH->row_focus : plain ? TH->chip : TH->row);
        if (on) ring(b, 10 * v, (send ? 4 : 3) * v, send ? WHITE : RED);
        switch (q->fn) {
        case GKF_CHAR:
            if (is_emoji(q->cp)) emoji(cx, cy, 54 * v, q->cp);
            else ctext(cx, cy, 38 * v, utf8_of(q->cp, c8), kb_rgb(k.ink), 1);   /* in the colour it will have */
            break;
        case GKF_SHIFT: {   /* outline: small letters; filled: one capital; filled with a bar: all capitals */
            const float cw = text_w("{L2}", 18 * v, 0) + 22 * v, w = cw + 14 * v + 36 * v, ix = cx + w / 2 - 18 * v;
            kb_cap(cx - w / 2, cy, v, "{L2}");
            icon(IC_SHIFT, ix, cy - (k.shift == 2 ? 4 : 0) * v, 18 * v, k.shift ? 0 : 3 * v, k.shift ? RED : WHITE);
            if (k.shift == 2) rect((box){ ix - 9 * v, cy + 15 * v, 18 * v, 4 * v }, 2 * v, RED);
            break;
        }
        case GKF_DEL: {
            const float w = (42 + 14 + 34) * v, ix = cx - w / 2 + 21 * v;
            kb_symbol(cx + w / 2 - 17 * v, cy, 17 * v, BTN_SQUARE);
            icon(IC_BACKSPACE, ix, cy, 20 * v, 3 * v, WHITE);
            cross_line(ix + 5 * v, cy, 5.5f * v, 3 * v, WHITE);
            break;
        }
        case GKF_COLOR: {
            if (k.chat) {   /* Triangle is the speech bubble there, so only the round */
                kb_ink_dot(cx, cy, 20 * v, k.ink);
                break;
            }
            const float w = text_w("Color", 26 * v, 0) + 46 * v;
            kb_symbol(cx - w / 2 + 17 * v, cy, 17 * v, BTN_TRIANGLE);
            ctext(cx - w / 2 + 46 * v, cy, 26 * v, "Color", k.page == GKB_COLOR ? RED : WHITE, 0);
            break;
        }
        case GKF_INK: {
            const gkb_ink *const ic = gkb_ink_of(q->cp);
            if (!ic) break;
            const float w = 50 * v + text_w(ic->name, 32 * v, 0);
            if (q->rgb == k.ink) ring((box){ b.x + 3 * v, b.y + 3 * v, b.w - 6 * v, b.h - 6 * v }, 8 * v, 3 * v, WHITE);   /* the one in use */
            kb_ink_dot(cx - w / 2 + 18 * v, cy, 18 * v, q->rgb);
            ctext(cx - w / 2 + 50 * v, cy, 32 * v, ic->name, WHITE, 0);
            break;
        }
        case GKF_RGB: {   /* one of the player's own, by its number */
            char h[8];
            snprintf(h, sizeof h, "#%06X", q->rgb);
            const float w = 50 * v + text_w(h, 32 * v, 0);
            if (q->rgb == k.ink) ring((box){ b.x + 3 * v, b.y + 3 * v, b.w - 6 * v, b.h - 6 * v }, 8 * v, 3 * v, WHITE);
            kb_ink_dot(cx - w / 2 + 18 * v, cy, 18 * v, q->rgb);
            ctext(cx - w / 2 + 50 * v, cy, 32 * v, h, WHITE, 0);
            break;
        }
        case GKF_OWN: {   /* a round of several colours */
            const float w = 50 * v + text_w("Custom", 32 * v, 0), x = cx - w / 2;
            static const int C4[4] = { 0xFD3030, 0xFFD700, 0x3FBFFF, 0x40E060 };
            for (int j = 0; j < 4; j++) rect((box){ x + (float)(j & 1) * 18 * v, cy + (float)(j / 2 - 1) * 18 * v, 17 * v, 17 * v }, 5 * v, kb_rgb(C4[j]));
            ctext(x + 50 * v, cy, 32 * v, "Custom", WHITE, 0);
            break;
        }
        case GKF_SLIDE: kb_slider(&k, q, &L); break;
        case GKF_DIGIT: ctext(cx, cy, 36 * v, utf8_of(q->cp, c8), WHITE, 1); break;
        case GKF_BACK:
            if (k.floating) kb_symbol(cx - 62 * v, cy, 17 * v, BTN_CROSS);
            ctext(cx, cy, 30 * v, "Back", WHITE, 1);
            break;
        case GKF_USE: ctext(cx, cy, 30 * v, "Use", strlen(k.hex) == 6 ? (col){ 1, 1, 1, 1 } : (col){ 1, 1, 1, 0.4f }, 1); break;
        case GKF_BUBBLE: {
            const float w = text_w("Bubble", 26 * v, 0) + 46 * v;
            kb_symbol(cx - w / 2 + 17 * v, cy, 17 * v, BTN_TRIANGLE);
            ctext(cx - w / 2 + 46 * v, cy, 26 * v, "Bubble", WHITE, 0);
            break;
        }
        case GKF_SPACE: {   /* the sign itself stands in the middle, the button before it */
            const float w = 34 * v, t = 3.5f * v;
            kb_cap(cx - w - 20 * v - text_w("{R2}", 18 * v, 0) - 22 * v, cy, v, "{R2}");
            rect((box){ cx - w, cy + 7 * v, 2 * w, t }, t / 2, WHITE);
            rect((box){ cx - w, cy - 5 * v, t, 12 * v + t }, t / 2, WHITE);
            rect((box){ cx + w - t, cy - 5 * v, t, 12 * v + t }, t / 2, WHITE);
            break;
        }
        case GKF_LEFT: arrow(cx, cy, 15 * v, 3, 2 * v, WHITE); break;
        case GKF_RIGHT: arrow(cx, cy, 15 * v, 1, 2 * v, WHITE); break;
        case GKF_NEXT: kb_cap_label(cx, cy, v, "{R2}", "Next field", WHITE); break;
        case GKF_SEND: {
            const char *s = k.done ? k.done : "OK";
            const col w1 = { 1, 1, 1, 1 };
            ctext(cx, cy, 30 * v, s, w1, 1);
            break;
        }
        default: break;
        }
    }

    if (k.floating) { g_kb_nhint = 0; return; }
    if (k.page == GKB_HEX) {   /* the colour so far, under the sliders: how it looks and its number */
        const gkb_key at = { 0, 0, k.tips ? 4 : 3, k.tips ? 3200 : 0, k.tips ? 3100 : 6300, 0 };
        const box b = kb_key_box(&L, &at);
        char h[8] = "#______";
        const int whole = strlen(k.hex) == 6, rgb = (int)strtol(k.hex, NULL, 16);
        for (int i = 0; k.hex[i]; i++) h[i + 1] = k.hex[i];
        rect(b, 10 * v, whole ? kb_rgb(rgb) : TH->chip);
        ring(b, 10 * v, 2 * v, GREY);
        const int light = whole && (rgb >> 16 & 255) * 3 + (rgb >> 8 & 255) * 6 + (rgb & 255) > 1300;
        ctext(b.x + b.w / 2, b.y + b.h / 2, 36 * v, h, light ? KB_INK : WHITE, 1);
    }

    /* only what no key above says itself */
    const struct { int sym; const char *cap, *s; int fn; } H[] = {
        { BTN_CIRCLE, NULL, "Choose", -1 }, { BTN_CROSS, NULL, k.page == GKB_HEX ? "Back" : "Close", GKF_CLOSE },
        { -1, "{START}", k.page == GKB_HEX ? "Use" : k.done ? k.done : "OK", GKF_SEND } };
    float x = 40 * v;
    const float cy = L.y0 + 1056 * v;
    int nh = 0;
    for (size_t i = 0; i < sizeof H / sizeof H[0]; i++) {
        const float x0 = x;
        if (H[i].sym >= 0) { kb_symbol(x + 16 * v, cy, 16 * v, H[i].sym); x += 42 * v; }
        else x += kb_cap(x, cy, v, H[i].cap) + 10 * v;
        x += ctext(x, cy, 23 * v, H[i].s, TH->label, 0);
        if (H[i].fn >= 0) { g_kb_hint[nh].b = (box){ x0 - 8 * v, cy - 22 * v, x - x0 + 16 * v, 44 * v }; g_kb_hint[nh].fn = H[i].fn; g_kb_hint[nh].arg = 0; nh++; }
        x += 34 * v;
    }
    {   /* put the keyboard away: under Space, or under Next field */
        float mx = (float)g_cw / 2;
        for (int i = 0; i < k.nkeys; i++) if (k.key[i].fn == GKF_SPACE || k.key[i].fn == GKF_NEXT) { const box b = kb_key_box(&L, &k.key[i]); mx = b.x + b.w / 2; }
        const box b = { mx - 75 * v, cy - 20 * v, 150 * v, 40 * v };
        icon(IC_DOWN, mx, cy - 1.5f * v, 15 * v, 0, WHITE);
        g_kb_hint[nh].b = (box){ b.x - 30 * v, cy - 28 * v, b.w + 60 * v, 60 * v }; g_kb_hint[nh].fn = GKF_CLOSE; g_kb_hint[nh].arg = 0; nh++;
    }
    g_kb_nhint = nh;
}

static SDL_SpinLock g_toast_lock;
static struct { char text[300]; int ms; uint64_t t0; } g_toast;

void ui_toast(const char *text, int ms) {
    SDL_LockSpinlock(&g_toast_lock);
    snprintf(g_toast.text, sizeof g_toast.text, "%s", text);
    g_toast.ms = ms;
    g_toast.t0 = 0;
    SDL_UnlockSpinlock(&g_toast_lock);
    fprintf(stderr, "toast: %s\n", text);
}

static int toast_on(void) {
    SDL_LockSpinlock(&g_toast_lock);
    const int on = g_toast.ms > 0;
    SDL_UnlockSpinlock(&g_toast_lock);
    return on;
}

static void draw_toast(float u) {
    char t[300];
    const uint64_t now = now_ns();
    SDL_LockSpinlock(&g_toast_lock);
    const int ms = g_toast.ms;
    if (ms > 0 && !g_toast.t0) g_toast.t0 = now;
    const float at = (float)((double)(now - g_toast.t0) / 1e6);
    if (at >= (float)ms) g_toast.ms = 0;
    memcpy(t, g_toast.text, sizeof t);
    SDL_UnlockSpinlock(&g_toast_lock);
    if (ms <= 0 || at >= (float)ms) return;
    const float in = ease(at / 220.0f), a = in * clampf(((float)ms - at) / 500.0f, 0, 1);
    char *second = strchr(t, '\n');
    if (second) *second++ = 0;
    const float s1 = 42 * u, s2 = 34 * u, pad = 34 * u, most = (float)g_cw - 80 * u - 2 * pad;
    float w = text_w(t, s1, 0.5f * u);
    if (second) { const float w2 = text_w(second, s2, 0.5f * u); if (w2 > w) w = w2; }
    if (w > most) w = most;
    const float h = second ? 144 * u : 90 * u;
    const box b = { ((float)g_cw - w) / 2 - pad, 40 * u - (1 - in) * 40 * u, w + 2 * pad, h };
    rect(b, 14 * u, alpha(TH->sheet, a));
    ring(b, 14 * u, 2 * u, alpha(TH->edge, a));
    rect((box){ b.x, b.y + 16 * u, 6 * u, b.h - 32 * u }, 3 * u, alpha(RED, a));
    text_fit(b.x + pad, b.y + 18 * u, s1, t, alpha(WHITE, a), 0, 0.05f, 0.5f * u, w + u);
    if (second) text_fit(b.x + pad, b.y + 82 * u, s2, second, alpha(TH->label, a), 0, 0.01f, 0.5f * u, w + u);
}

static void ui_flush(int cw, int ch) {
    if (!g_nv) return;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, WIN_PX(cw), WIN_PX(ch));
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glColorMask(1, 1, 1, 1);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA_, GL_ONE_MINUS_SRC_ALPHA_, 1 /* ONE */, GL_ONE_MINUS_SRC_ALPHA_);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    glUseProgram(g_prog);
    glUniform2f(u_view, (float)cw, (float)ch);
    if (g_em_tex) { glActiveTexture(GL_TEXTURE0 + 1); glBindTexture(GL_TEXTURE_2D, g_em_tex); glBindSampler(1, 0); }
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

static void kb_tick(void) {
    static int n;
    if (n++ % 20 && !gkb_open()) return;
    jp_tick();
    em_tick();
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
    kb_tick();
    draw_pad(u);
    draw_osd(u);
    draw_cog(u);
    draw_kbb();
    if (gkb_open() == 1 || gkb_open() == 3 || gkb_open() == 4) draw_keyboard();
    if (slide > 0.001f) draw_panel(slide);
    if (multi_prompt_open()) { draw_prompt(); if (gkb_open() == 2) draw_keyboard(); }
    draw_toast(u);
    ui_flush(cw, ch);
}

void ui_draw_toast(int cw, int ch) {
    if (!toast_on()) return;
    g_cw = cw > 0 ? cw : 1; g_ch = ch > 0 ? ch : 1;
    if (!gl_setup()) return;
    g_nv = 0;
    draw_toast((float)(g_cw < g_ch ? g_cw : g_ch) / 1080.0f);
    ui_flush(cw, ch);
}

/* The desktop builds: Multi Mode's window alone, in this panel's style. */
void ui_draw_prompt(int cw, int ch) {
    g_cw = cw > 0 ? cw : 1; g_ch = ch > 0 ? ch : 1;
    if ((!multi_prompt_open() && !gkb_has_ui()) || !gl_setup()) return;
    g_nv = 0;
    if (gkb_has_ui()) { kb_tick(); draw_kbb(); }   /* only in a test here */
    if (multi_prompt_open()) draw_prompt();
    if (gkb_open()) draw_keyboard();
    ui_flush(cw, ch);
}
/* Testing on a desktop: the whole panel at one page, for a picture (sdl_main.c's test_shot) */
void ui_test_panel(menu_state *m, int cw, int ch, int tab) {
    g_cw = cw > 0 ? cw : 1; g_ch = ch > 0 ? ch : 1;
    if (!M) M = m;
    if (!gl_setup()) return;
    g_tab = clampi(tab, 0, T_N - 1);
    g_nv = 0;
    draw_panel(1);
    ui_flush(cw, ch);
}
int ui_has_font(void) { return gl_setup() && g_font_ok; }
