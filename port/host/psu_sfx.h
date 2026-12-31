#ifndef PSU_SFX_H
#define PSU_SFX_H
/* The game's sound effects from PSU's clearer recordings, read from psu_sounds.bin in the data folder. */
#include <stdint.h>
int  psu_sfx_open(const char *path);   /* 1: loading it; 0: no file, or one is in use already */
int  psu_sfx_count(void);
/* which sound the VAG data at addr is, by all of it up to its end mark; bytes: how long that is (may be NULL) */
uint64_t psu_sfx_hash(uint32_t addr, uint32_t size, uint32_t *bytes);
void psu_sfx_enable(int on);
int  psu_sfx_enabled(void);
#endif
