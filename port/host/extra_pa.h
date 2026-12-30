#ifndef PSP2I_EXTRA_PA_H
#define PSP2I_EXTRA_PA_H
#include <stdint.h>
void extra_pa_init(const char *base);
/* on while an enabled mod has extra_photon_arts=on in its mod.ini (port/host/mods.c) */
void extra_pa_set_mod(int on);
int extra_pa_hud_look(int game_r);
int extra_pa_all_slots(uint32_t slot);
int extra_pa_on(void);
void extra_pa_play(int on);   /* the Additional PA mod is switched on */
/* each frame, before the buttons go to the game: picks which shoulder is the game's R and swaps the
 * second Photon Art in while R1 is held; returns the buttons to hand the game */
uint32_t extra_pa_frame(uint32_t game, int r1, int r2, int touch_r, int menu_open);
#endif
