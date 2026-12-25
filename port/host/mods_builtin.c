/* Written by port/host/embed_mods.py from mods/: change the files there, then run it. */
#include "mods_builtin.h"

const builtin_file BUILTIN_MODS[] = {
  { "Additional PA for melee and range", "mod.ini", 173,
    "name=Additional PA for melee and range\n"
    "author=stiben7\n"
    "version=1.0\n"
    "description=R+Triangle and R+Square Photon Arts for melee weapons and guns; R2 guards\n"
    "extra_photon_arts=on\n"
    "" },
  { "Boost-Photon-Colors", "boost.txt", 761,
    "# BOOST PHOTON COLORS (a modification, not a restoration): brighter element colours on weapon effects.\n"
    "# Lines: <data hash> <gain> [RRGGBB]: the tint is raised by up to <gain>, same hue, never past full strength;\n"
    "# with RRGGBB the texture is drawn as added light in that colour. <hash> tint RRGGBB RRGGBB swaps one tint.\n"
    "# weapon slash arcs: every element (fire 148,0,35 -> 255,0,60)\n"
    "c599f450 2.0\n"
    "4b4b73e5 2.0\n"
    "# weapon swing trail (one texture for every element): light's dark grey 50,50,50 -> near white\n"
    "29a9a995 5.0\n"
    "# light element sparkle: the game subtracts blue (looks black): drawn as added beige light instead\n"
    "7af6307c 1 F5E6CC\n"
    "# ice swing trail: the game tints it deep blue 9,47,212 (navy on dark floors) -> lighter ice blue\n"
    "29a9a995 tint 092FD4 5AA8FF\n"
    "" },
  { "Boost-Photon-Colors", "mod.ini", 181,
    "name=Boost Photon Colors\n"
    "author=stiben7\n"
    "version=1.0\n"
    "description=Brighter element colours on weapon swings, and Photon Arts in the colour of the weapon's element\n"
    "photon_arts=element\n"
    "" },
  { 0, 0, 0, 0 }
};
