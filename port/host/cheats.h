/* Cheats in the PPSSPP / CWCheat text format (NPJH50332.ini), and the same codes inside mods. */
#ifndef PSP2I_CHEATS_H
#define PSP2I_CHEATS_H
#include <stdint.h>
#include <stdio.h>

/* After the game's program is in memory. base: the game folder. Reads the cheat file. */
void cheats_init(const char *base);
/* Once a vblank on the game's thread. buttons: what the game sees. */
void cheats_tick(uint32_t buttons);

/* The list for the menu: headings and cheats; a cheat has 1 choice (on/off) or several variants. */
enum { CR_HEAD, CR_CHEAT };
int  cheats_rows(void);
int  cheats_row_kind(int row);
const char *cheats_row_label(int row);
const char *cheats_row_hint(int row);      /* NULL if none */
int  cheats_row_choices(int row);          /* 1 or more, "Off" not counted */
int  cheats_row_value(int row);            /* 0 off, 1.. the choice */
const char *cheats_row_choice(int row, int choice);   /* the name of choice 1.. */
void cheats_row_set(int row, int value);
int  cheats_row_ok(int row);               /* 0: this build cannot run it */
int  cheats_on(void);                      /* the main switch */
void cheats_set_on(int on);
int  cheats_active(void);                  /* how many are switched on */
void cheats_all_off(void);
const char *cheats_file(void);             /* where the list came from, "" if none */

int  cheats_ini_line(const char *line);
int  cheats_ini_owns(const char *line);
void cheats_ini_write(FILE *f);

/* Codes that belong to a mod. Returns a handle or -1. */
int  cheats_pack_load(const char *path);
void cheats_pack_enable(int pack, int on);

/* Called by the translated functions listed in port/android/cheat_funcs.txt while one is changed. */
void psp_cheat_run(uint32_t entry);
#endif
