#ifndef PSP2I_PAREC_H
#define PSP2I_PAREC_H
#include <stdint.h>
void parec_init(const char *base);
void parec_frame(uint32_t buttons, int r1, int r2);
void parec_note_chr(uint32_t chr);
#endif
