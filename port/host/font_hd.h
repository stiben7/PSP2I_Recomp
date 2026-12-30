/* HD text: the game's sceFont glyphs drawn again at FONT_HD_SCALE x from a real font. */
#ifndef PSP2I_FONT_HD_H
#define PSP2I_FONT_HD_H
#include <stdint.h>

#define FONT_HD_SCALE 4

void font_hd_init(void);       /* hooks the game's font library */
void font_hd_set(int on);      /* the renderer must look textures up again after a change */
void font_hd_set_font(const char *path);   /* a TTF/OTF to draw text with, tried before the system fonts */
int  font_hd_on(void);
/* If the texture at addr (paletted, psm 4 or 5, linear) holds glyphs the game drew, returns a
   FONT_HD_SCALE x version of px (tw x th RGBA8, as decoded) with them sharp; the caller frees it.
   NULL otherwise. */
/* the HD copy of a text sheet, or NULL. The buffer stays font_hd's (do not free). rect: the part
   (HD pixels x, y, w, h) that changed since version base_ser; ser: this version. A caller whose copy
   is not base_ser uploads the whole sheet. */
uint32_t *font_hd_compose(uint32_t addr, int tw, int th, int bufw, int psm, int swz, const uint32_t *px, int *texty_out,
                          int rect[4], uint32_t *base_ser, uint32_t *ser);
/* changes whenever new glyphs are learned: a text texture composed before then is composed again
   (its text may have been drawn before the glyphs it holds were seen) */
uint32_t font_hd_gen(void);
void font_hd_report(void *file);
/* the letter a text sprite shows, from the last compose of the sheet at addr (uv in texels):
   its pen position in texels and its advance in PSP pixels; 0 if not one of the host font's */
int font_hd_sprite_letter(uint32_t addr, float u0, float v0, float u1, float v1, float *pen_u, float *adv);
float font_hd_cap_px(void);   /* capital height of the host font in PSP pixels, 0 if none */
#endif
