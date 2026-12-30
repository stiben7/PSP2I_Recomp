
#ifndef PSP2I_GL_GE_H
#define PSP2I_GL_GE_H

#include <stdint.h>
#include <stdio.h>

int  gl_ge_init(void);

int  gl_ge_present(uint32_t addr, uint32_t stride, int fmt, uint32_t *out, int w, int h);

int  gl_ge_present_direct(uint32_t addr, uint32_t stride, int fmt, int w, int h,
                          int x, int y, int vw, int vh, int cw, int ch);

void gl_ge_set_render_rows(int rows);
void gl_ge_set_tex_filter(int mode);   /* 0 game, 1 smooth, 2 sharp */
void gl_ge_set_aniso(int n);           /* 1 off, 2..16 */
void gl_ge_set_fxaa(int on);
void gl_ge_set_shadows(int mode);      /* 0 the game's round ones, 1 low, 2 medium, 3 high */
void gl_ge_set_char_light(int mode);   /* 0 off, 1 soft, 2 full, 3 full in the PSU style */
void gl_ge_set_reflections(int mode);  /* 0 off, 1 low, 2 medium, 3 high; needs character lighting */
void gl_ge_capture_scene(const char *path);
void gl_ge_set_glow(int percent);
void gl_ge_set_face_shading(int percent);   /* deeper painted shading + baked shape shading on face sheets, 0 off */
void gl_ge_set_hair_shine(int percent);   /* band of light on hair (PSU style character lighting), 0 off */
void gl_ge_set_color_filter(int mode);   /* 0 off, 1 Natural, 2 Enhanced, 3 PSU less, 4 PSU accurate: contrast, saturation and gamma of the final picture */
void gl_ge_set_turn(float v, int ok);   /* right stick x: turns the character on menu screens */   /* 0 off */
void gl_ge_set_shadow_light(int src);
void gl_ge_set_rounding_tune(float most, float px, float alpha);
void gl_ge_set_line_glow(float k);   /* strength of the armor lines in the Glow effect; 1 = default, 0 = off */
void gl_ge_set_rounding(int on);     /* lit models cut finer and rounded on the GPU */
void gl_ge_debug_band(int m);        /* diagnostic: 1 logs the band layer, 2 leaves it out */
void gl_ge_debug_tall(int on);
void gl_ge_debug_rows(int rows);
void gl_ge_debug_lean(int on);
void gl_ge_set_aspect(float ratio);   /* width / height of the picture; 0 the game's own */
extern float gl_win_k;   /* the window's own picture is this much of the window's size (sdl_main.c, screen_scale) */
#define WIN_PX(v) ((int)((float)(v) * gl_win_k + 0.5f))
int gl_ge_render_rows(void);
void gl_ge_debug_cover(int on);
void gl_ge_debug_skip(int n);
void gl_ge_debug_solid(int on);
void gl_ge_debug_keepdepth(int on);
void gl_ge_debug_fog(int off);       /* diagnostic: 1 leaves the game's fog out */
void gl_ge_debug_sun(int on, float heading_deg, float up_deg);   /* tuning: where the sun stands on the map's axes; off = the fixed light */
void gl_ge_debug_leaf(float size, float open);                   /* tuning: leaf-card shade, patches per map unit and how much is open */
void gl_ge_debug_block(const char *v); /* tuning: "length,thick" of the search for map between a shadow and its caster; 0 = off */
void gl_ge_debug_level(const char *v); /* tuning: "lo,hi" how far below its caster's level a shadow fades and is gone; 0 = off */
void gl_ge_debug_photon(const char *v);
void gl_ge_set_photon_light(int on);  /* photon blades, crystals and edges of weapons light the ground in their colour; needs Real shadows or Ambient occlusion */ /* weapon photon light: "strength,reach" in percent (100,100 built in; 0 off) */
void gl_ge_debug_merge(const char *v); /* "0": room lights and glow each with a trip of their own, as before; "1": together */
void gl_ge_debug_glow(const char *v);  /* tuning: "scene,from,spread" in percent (100,80,72 built in) */
void gl_ge_sun_load(const char *path); /* the sun of each area (sun_areas.txt); NULL reads the same file again */
void gl_ge_debug_water(const char *v); /* tuning: "level,fade" the water's height on the map, or "off" */
void gl_ge_debug_tint(const char *v);  /* tuning: warm sunlight, cool shade: percent, or percent and two tones */
void gl_ge_debug_sunlit(int pct);     /* tuning: sides facing the sun brighter, percent, 0 off */
void gl_ge_debug_lift(int pct);       /* tuning: strength in percent, 0 = the option decides */
void gl_ge_set_curtain(int off);      /* 1 leaves out the dark camera-near band some areas draw when looking up */
void gl_ge_set_dark_lift(int m);      /* 0 off, 1 gentle, 2 strong */
void gl_ge_set_room_lights(int m);    /* 0 off, 1 gentle (x2), 2 strong (x3) */
void gl_ge_set_cloud_shadows(int m);   /* 0 off, 1 gentle, 2 strong */
void gl_ge_set_sun_shading(int m);   /* 0 off, 1 gentle, 2 strong */  /* 0 one fixed heading, 1 the game's own light */
void gl_ge_set_shadow_extras(int objects, int contact, int ao);   /* ao: 0 off, 1 low, 2 high */
int  gl_ge_aniso_max(void);
void gl_ge_set_ui_scale(float s);

int  gl_ge_show_scaled(uint32_t addr, uint32_t stride, int fmt, const uint32_t *layer, int w, int h,
                       int x, int y, int vw, int vh, int cw, int ch);

void gl_ge_set_interp(int n);
int  gl_ge_interp(void);
void gl_ge_show_twin(int k);
void gl_ge_interp_stats(char *out, size_t cap);
int  gl_draw_overlay(const uint32_t *px, int w, int h, int x, int y, int vw, int vh, int cw, int ch);
int  gl_blit_frame(const uint32_t *px, int w, int h, int x, int y, int vw, int vh, int cw, int ch);
void gl_ge_report(FILE *out);
void gl_ge_frame_mark(void);
void gl_ge_set_texture_source(const unsigned char *(*fn)(unsigned addr, int *w, int *h), unsigned (*gen)(void));
void gl_ge_state_counts(uint64_t *made, uint64_t *skipped);
void gl_ge_state_reset(void);
void gl_ge_set_gpu_vertex(int on);
void gl_ge_textures_changed(void);   /* HD UI / HD text switched: look every texture up again */
int  gl_ge_present_movie(unsigned addr, int x, int y, int vw, int vh, int cw, int ch);
void gl_ge_set_movie_source(int (*frame)(unsigned addr, int *w, int *h, const unsigned char **px, int *fw, int *fh), void (*release)(void));   /* any time; applies from the next draw */
void gl_ge_vram_waits(uint64_t *n, uint64_t *us, char *top, size_t cap);

int  gl_platform_init(void);
int  gl_platform_attach(void *window);
void gl_platform_swap(void);
void gl_platform_shot(const char *prefix, int frames);
void gl_platform_release(void);
int  gl_platform_bind(void);

void gl_ge_counts(uint64_t *draws, uint64_t *uploads);

/* hitch log (hitch.c): running totals of what can stall a frame */
typedef struct {
    uint64_t hd_loads, hd_ns, hd_pre, hd_pre_ns, decodes, new_tex, new_fbo, readbacks, gpu_waits, gpu_wait_ns, copies, draws;
    uint64_t hl_seq, draw_max_ns;
    uint32_t draw_max_tex;
} gl_hitch_counts;
void gl_ge_hitch_counts(gl_hitch_counts *c);
void gl_ge_hitch_names(uint64_t since, char *out, size_t cap);
extern void (*gl_ge_on_sheet)(const uint32_t *px);   /* gets every 256x512 texture decoded from the game (ui_sheet_seen) */
#endif
