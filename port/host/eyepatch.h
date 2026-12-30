#ifndef PSP2I_EYEPATCH_H
#define PSP2I_EYEPATCH_H
#include <stdint.h>
#include <psprecomp/render.h>
/* Eyepatch (Graphics setting, 0 off, 1-16 the style): the Deuman eyepatch drawn over a character's own ears.
   The style belongs to the character being played and is kept in <base>/eyepatch/characters.txt, so every saved
   character has its own and it shows wherever that character is drawn (the save select screen too). */
/* The eyepatch a character wears is a byte in its own record. In the salon a style can be tried on (shown only
   here) and then saved into the record; outside the salon nothing can be changed. */
int eyepatch_own(void);               /* the loaded character's own ear part is an eyepatch (the salon's list) */
int eyepatch_can_pick(void);          /* a non-Deuman character is loaded and the game is in the salon */
int eyepatch_pick(void);              /* what is tried on: 0 nothing, 1-16 a style, 17 take the saved one off */
void eyepatch_set_pick(int p);
int eyepatch_saved_style(void);       /* what the character's record says, 0 none */
int eyepatch_save(void);              /* writes the pick into the record and clears the pick; 1 = done */
void eyepatch_frame(void);   /* once a frame */
/* from the generated code, when the game is about to load a character part (08A0C8E4) */
void eyepatch_part_load(uint32_t id, uint32_t obj);
/* The renderer asks after each lit model draw: 1 when that draw was the player's ears and the eyepatch has not been
   drawn for them this frame; st2 and tl2 are then the eyepatch's draw (same matrices and lights, its own picture). */
int eyepatch_overlay(const psp_gpu_state *st, const psp_gpu_tl *tl, psp_gpu_state *st2, psp_gpu_tl *tl2);
#define EYEPATCH_TEX_KEY 0xE7E9A7C400000000ull   /* tex_key of the eyepatch's draw, low byte = sex * 16 + style */
/* the picture for that key: RGBA, *w x *h (64x64, or larger with HD art), the art where the ear slot is on a head sheet */
const uint8_t *eyepatch_art(uint64_t key, int *w, int *h);
#endif
