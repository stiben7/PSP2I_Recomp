#ifndef PSP2I_TINT_MOD_H
#define PSP2I_TINT_MOD_H
#include <stdint.h>
/* Skin color, Hair color and Eye color (Mods tab): any colour for the character's skin, hair and eyes, kept in the character's own
   record like the eyepatch. Tried on in the salon, then saved. */
enum { TINT_SKIN, TINT_HAIR, TINT_EYE, TINT_N };
#define TINT_NONE (-1)       /* nothing picked, nothing saved */
#define TINT_ORIGINAL (-2)   /* picked: back to the salon's own colour */
int  tint_can_pick(void);            /* a character is loaded, its record looks as expected, and this is the salon */
int  tint_pick(int k);               /* TINT_NONE, TINT_ORIGINAL or 0xRRGGBB */
void tint_set_pick(int k, int rgb);
int  tint_saved(int k);              /* what the character's record says: TINT_NONE or 0xRRGGBB */
int  tint_shown(int k);              /* what it looks like now: the pick, the saved one, or the game's own main tone */
int  tint_save(int k);               /* writes the pick into the record; 1 = done */
void tint_frame(void);               /* once a frame */

/* The last 8 bytes of a character's look (two entries the game itself leaves empty) hold these colours and the
   eyepatch's style. 1: they are empty or hold only what we write there. */
int  look_tail_ok(const uint8_t *tail);
int  look_tail_ok_at(uint32_t look);
/* the same character's look, whatever colours of ours either holds (the last 8 bytes are not compared) */
int  look_same(const uint8_t *a, const uint8_t *b);

/* from the generated code */
void tint_blend(uint32_t obj, uint32_t sheet, uint32_t off, uint32_t n, int k);   /* the game has just mixed a run of a character's palette */
void tint_copy(uint32_t sheet, uint32_t tex);                                      /* and copied the palette into the finished picture */
/* the colour one entry gets; ref: the main tone of the game's own ramp, most: the ratio of its brightest to it */
uint32_t tint_color(uint32_t abgr, const float ref[3], float most, int rgb, int k);
#endif
