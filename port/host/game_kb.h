#ifndef PSP2I_GAME_KB_H
#define PSP2I_GAME_KB_H

#include <stdint.h>

/* Our own full-width keyboard for the game's text entry (chat, names, searches) and for Multi Mode's window.
   In the game only the picture and the choosing of characters are ours: every character goes in through the
   game's own typing function, one of the characters its own keyboard has, and its OK and cancel are called as its
   own keys call them. The game's keyboard stays open underneath, undrawn and without buttons. */

enum { GKB_ABC, GKB_WIDE, GKB_SYM, GKB_SYM2, GKB_KANA, GKB_KATA, GKB_EMOJI, GKB_COLOR, GKB_PAGES };   /* GKB_COLOR: names only, last */
enum { GKF_CHAR, GKF_SHIFT, GKF_DEL, GKF_BUBBLE, GKF_SPACE, GKF_LEFT, GKF_RIGHT, GKF_SEND, GKF_NEXT, GKF_PAGE, GKF_CLOSE, GKF_COLOR, GKF_INK };

/* a key's place in the key area: x and w in tenths of the width times 1000 (0..10000), row 0..4 */
typedef struct { uint16_t cp; uint8_t fn, row; uint16_t x, w; } gkb_key;
#define GKB_MAX_KEYS 96

typedef struct {   /* one picture's worth */
    int open;                /* 0 no, 1 the game's text entry, 2 Multi Mode's window */
    int page, npages, shift; /* shift: 0 off, 1 the next letter, 2 locked */
    int sel;
    int chat, bubble;        /* the game's chat: SEND and the speech bubble (0..2); else OK */
    int last_field;          /* Multi Mode: the only field there is */
    const char *done;        /* the red key's word */
    uint16_t text[128];
    int len, cursor, limit;
    int nkeys;
    gkb_key key[GKB_MAX_KEYS];
} gkb_view;

/* The game's own colour codes: one character of no width that colours the text after it; the last is back to normal. */
typedef struct { uint16_t code; uint8_t r, g, b; const char *name; } gkb_ink;
#define GKB_INKS 12
#define GKB_INK_NORMAL 0xF811
extern const gkb_ink GKB_INK[GKB_INKS];
const gkb_ink *gkb_ink_of(int code);   /* NULL: not one of them */

void gkb_init(void);             /* after psp_recomp_register */
void gkb_set_ui(int yes);        /* this build draws our keyboard (Android); without it nothing here acts */
int  gkb_has_ui(void);
void gkb_set_on(int on);         /* the setting: 0 = the game draws its own keyboard */
int  gkb_open(void);             /* any thread */
void gkb_get(gkb_view *v);       /* any thread */

/* Once a vblank on the game's thread. pad = the buttons held as they sit on the pad (Circle/Cross not swapped),
   l2/r2 = the triggers. free: another window of ours is over it, so it gets nothing.
   1 = the keyboard has the buttons, so the game gets none (the stick still moves the character). */
int  gkb_frame(uint32_t pad, int l2, int r2, int covered);
void gkb_tap(int key);                   /* touch: a key of the view */
void gkb_fn(int fn, int value);          /* touch: GKF_PAGE with a page, GKF_CLOSE */
/* A real keyboard's key: a character, '\r', 27, '\b', '\t', 3/4 page, 5/6 cursor; 1 = taken. */
int  gkb_type(int ch);

/* Opens the chat keyboard at once, without Quick Messages, where the game allows chat. */
void gkb_call(void);

/* gl_ge.c has seen the emoji sheet (needed only without the HD one). Until then the game may draw its own. */
void gkb_sheet_ready(int yes);
void gkb_hold(int on);           /* touch: a finger is on Delete */
void gkb_no_font(void);          /* nothing to write with: Multi Mode's window keeps its simple keyboard */

#endif
