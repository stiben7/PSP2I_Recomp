
#ifndef PSP2I_ATRAC_AT3_H
#define PSP2I_ATRAC_AT3_H

int atrac_at3_init(const char *exedir);
void atrac_at3_set_gain(float gain);
void atrac_at3_set_duck(float gain);
float atrac_at3_level(void);   /* what music is to be multiplied by now: the slider and the ducking */

#endif
