#ifndef PSP2I_DLC_TEXT_H
#define PSP2I_DLC_TEXT_H

#include <stdint.h>

/* English descriptions and names for DLC items, swapped in as the game reads each item file. */
/* on when psp2i.ini in base has dlc_english=on */
void dlc_text_init(const char *base);

/* Full-length DLC names: called by the game's 08CBD76C (after it fills a table entry) and
   08CBEC60 (to turn the entry's name address into the full name's). */
void dlc_name_store(uint32_t dst, uint32_t src);
uint32_t dlc_name_ptr(uint32_t p);

#endif
