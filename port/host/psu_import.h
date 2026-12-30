#ifndef PSU_IMPORT_H
#define PSU_IMPORT_H
/* One step for the player: they show us their own Phantasy Star Universe (PC) folder. The music files the game can
   use are copied from it into <data>/psu_music, and <data>/psu_sounds.bin is made from its effects file. Nothing in
   their folder is changed. */

enum { PSU_MUSIC = 1, PSU_EFFECTS = 2 };

/* src: the PSU folder, its DATA folder, or a folder with one of them inside. data: the game's data folder. Makes what
   is missing there, checks all of it, then has psu_music and psu_sfx use it. Returns what the player has now (PSU_
   bits), 0 for nothing; msg says what happened, for the player, in either case. Takes a while: use a thread. */
int  psu_import(const char *src, const char *data, char *msg, int size);
int  psu_import_progress(void);   /* -1 while none is running, else 0..100 */
void psu_import_stop(void);       /* the running one ends soon; whole files stay, a half one is removed */
#endif
