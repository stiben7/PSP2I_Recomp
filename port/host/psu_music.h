/* Music from the player's own copy of Phantasy Star Universe (PC) in place of the same tracks here. */
#ifndef PSU_MUSIC_H
#define PSU_MUSIC_H
#include <stdint.h>

typedef struct psu_music psu_music;

/* The folder with PSU's files, under their own names; "" or NULL for none. Returns how many of the known tracks are in it. */
int  psu_music_set_dir(const char *dir);
const char *psu_music_file(int i);   /* the name of known file i, NULL after the last */
int  psu_music_count(void);   /* how many of them were found */
void psu_music_enable(int on);
int  psu_music_enabled(void);

/* The replacement for the track whose ATRAC frame number `index` is this one, or NULL. It starts at that frame's time. */
psu_music *psu_music_match(const uint8_t *frame, int size, int index);
/* Is this the frame it was matched on? The game has gone back to the start of the track then. */
int  psu_music_is_start(const psu_music *m, const uint8_t *frame, int size);
void psu_music_restart(psu_music *m);
/* n samples at 44.1 kHz, -1..1 */
void psu_music_render(psu_music *m, float *l, float *r, int n);
void psu_music_close(psu_music *m);

/* The same for a song the game plays from notes: `midi` is its MIDI file. */
psu_music *psu_music_match_song(const uint8_t *midi, int size);

/* a file by itself, for tests; gain 1 */
psu_music *psu_music_open_file(const char *path);
double psu_music_seconds(const psu_music *m);
int psu_music_bad_blocks(const psu_music *m);
#endif
