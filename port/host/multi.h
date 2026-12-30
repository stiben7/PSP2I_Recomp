#ifndef PSP2I_MULTI_H
#define PSP2I_MULTI_H

#include <stdint.h>
#include <stdio.h>

#include "join_prompt.h"

/* Multi Mode (the PSP's ad hoc play) for the SDL builds: Android, macOS and Linux. It joins the
   direct link (adhoc_link.c) to the game: the prompt for the address, port and password, the saved
   settings, players who join late, and the missions PSN mode has. The Windows build has the same
   in main.c, and both speak the same protocol. */

int  multi_ini_line(const char *line);   /* 1 = one of ours, read */
int  multi_ini_owns(const char *line);
void multi_ini_write(FILE *f);

void multi_init(void (*save)(void));      /* after psp_hle_init and psp_recomp_register */

/* Once a vblank on the game's thread. pad = the PSP buttons held, ax/ay = the stick; inputs =
   the same as MI_ bits. 1 = the prompt has the controls, so the game and the menu get nothing. */
int  multi_frame(uint32_t pad, uint32_t inputs);
int  multi_prompt_open(void);
void multi_test_prompt(int kind);          /* tests on a computer only */
int  multi_key(int ch);                   /* a typed character, '\r', 27, '\b', '\t', 3 up, 4 down, 5/6 left/right; 1 = taken */

/* Touch: a row of the prompt (JP_ADDR ...), or a key of its on-screen keyboard. */
void multi_tap_row(int row);
enum { MULTI_TAP_DELETE = 1, MULTI_TAP_SHIFT, MULTI_TAP_DONE };
void multi_tap_key(int ch);

const join_prompt *multi_prompt(void);
const char *multi_my_address(void);       /* this device's own addresses, for the host to pass on */

/* The settings' Multiplayer page. Any thread. */
typedef struct {
    char local[64];    /* the address on this network ("" = no network) */
    char vpn[48];      /* Tailscale, ZeroTier or another VPN ("" = none) */
    char host[64];     /* the address last joined ("" = none) */
    int  port;
    int  room;         /* 0 = not in a room, 1 = joined, 2 = hosting */
    int  players;      /* in the room, this one included */
} multi_info;
void multi_get_info(multi_info *out);

int  multi_psn_missions(void);
void multi_set_psn_missions(int on);

#endif
