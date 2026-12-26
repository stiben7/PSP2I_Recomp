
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
void gl_ge_set_color_filter(int mode);   /* 0 off, 1 Natural, 2 Enhanced, 3 PSU less, 4 PSU accurate: contrast, saturation and gamma of the final picture */
void gl_ge_set_turn(float v, int ok);   /* right stick x: turns the character on menu screens */   /* 0 off */
void gl_ge_set_shadow_light(int src);
void gl_ge_set_rounding_tune(float most, float px, float alpha);
void gl_ge_set_line_glow(float k);   /* strength of the armor lines in the Glow effect; 1 = default, 0 = off */
void gl_ge_set_rounding(int on);     /* lit models cut finer and rounded on the GPU */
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

#endif
