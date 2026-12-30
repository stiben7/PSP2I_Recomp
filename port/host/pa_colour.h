#pragma once
#include <stdint.h>
/* Photon Art colour by weapon element (optional modification, psp2i.ini pa_element_colours=on). */
void pa_colour_init(const char *base);
/* on while a mod with photon_arts=element is on (port/host/mods.c) */
void pa_colour_set_mod(int on);
/* the colour the game picked (a PSP address of 3 RGB bytes) and the character using the art: the colour to use */
uint32_t pa_colour(uint32_t col, uint32_t chr);
