#ifndef PSU_SFX_H
#define PSU_SFX_H
/* The game's sound effects from PSU's clearer recordings, read from psu_sounds.bin in the data folder. */
int  psu_sfx_open(const char *path);   /* how many effects the file has, 0: no file */
int  psu_sfx_count(void);
void psu_sfx_enable(int on);
int  psu_sfx_enabled(void);
#endif
