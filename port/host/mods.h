/* Mods: folders in <game folder>/mods, each switched on or off in the menu. A folder may hold
     mod.ini              name=, author=, version=, description= (all optional)
     textures.ini + PNGs  a texture pack in the PPSSPP format (also in a textures folder)
     files/PSP_GAME/...   files that replace the disc's own
     cheats.ini           codes in the CWCheat format, all on while the mod is on
     boost.txt            effect colours (port/host/texpack.c); photon_arts=element in mod.ini: Photon Art colours */
#ifndef PSP2I_MODS_H
#define PSP2I_MODS_H
#include <stdio.h>

void mods_init(const char *base);     /* before texpack_open and the first disc file */
void mods_load_codes(void);           /* after cheats_init */
void mods_changed(void);              /* the mods folder has new ones (any thread) */
void mods_frame(void);                /* once a frame, on the thread of the menu */
int  mods_count(void);
const char *mods_label(int i);
const char *mods_hint(int i);
int  mods_enabled(int i);
int  mods_restart(int i);             /* the change needs a restart (it replaces disc files) */
void mods_set(int i, int on);
int  mods_ini_line(const char *line);
int  mods_ini_owns(const char *line);
void mods_ini_write(FILE *f);
#endif
