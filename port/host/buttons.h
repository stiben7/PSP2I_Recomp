/* Every button sign the player sees goes through here: our own screens name a button, and its look and words come from
   the chosen type. A further type is one more row in buttons.c and one more set of pictures (tools: buttons_art). */
#ifndef PSP2I_BUTTONS_H
#define PSP2I_BUTTONS_H
#include <stdint.h>
enum { BTN_CROSS, BTN_CIRCLE, BTN_SQUARE, BTN_TRIANGLE, BTN_L, BTN_R, BTN_L1, BTN_R1, BTN_L2, BTN_R2, BTN_L3, BTN_R3, BTN_SELECT, BTN_START, BTN_N };
enum { BTYPE_PS, BTYPE_XBOX, BTYPE_PS_COLOUR, BTYPE_XBOX_COLOUR, BTYPE_N };
void btn_set_type(int type);
int  btn_type(void);
/* Circle and Cross change places. The button names here are the game's: with the swap on, what the game calls
   Circle is pressed with Cross, so it is shown as Cross (∞+1 by rolandhazoto lets the prompts follow the swap too).
   The game's Circle confirms and its Cross goes back, in our own windows as well. */
void btn_set_swap(int on);
int  btn_active(void);                     /* 1: the game's pictures need other signs than their own */
int  btn_shown(int button);                /* the button that is pressed for it: Circle -> Cross with the swap on */
const char *btn_type_name(int type);
const char *btn_cap(int button);          /* what stands on the button: "L2", "START" */
int  btn_letter(int button);              /* face buttons: the letter on it, 0 = the shape */
void btn_colour(int button, float rgb[3]);
/* "{Cross}: change" -> "Cross: change" or "A: change"; words in braces are the PS names, {SELECT} in capitals is the cap.
   Text without a known word in braces comes back as it is. The result lasts for the next seven calls. */
const char *btn_text(const char *s);
/* The game's own pictures: puts the chosen type's signs into a sheet that was just loaded (RGBA8, any size of it).
   data_hash: the texture's data hash; r_is_l: the palette's R tab stands for L (extra_pa.c). Returns the number of signs changed. */
int  btn_patch_sheet(uint32_t data_hash, uint8_t *px, int w, int h, int r_is_l);
void btn_text_tick(void);                  /* the button names in the game's sentences; each frame, game thread */
int  btn_sheets(uint32_t *hash, int max);   /* the data hashes of those sheets */
int  btn_sheet_size(int w, int h);         /* 1: the game has a sheet with signs of this size */
void btn_pack_changed(void);               /* the texture pack was read again: its copy of the signs may differ */
#endif
