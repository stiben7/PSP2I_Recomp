/* Character name (Mods tab): the character being played is renamed with our keyboard, colours included. The name
   goes into the character's record, which the game saves, and into the character standing in the room, so it shows
   at once. Written once, on OK. */
#ifndef PSP2I_NAME_MOD_H
#define PSP2I_NAME_MOD_H
#include <stdint.h>
#define NAME_MAX_LEN 31                                /* the record has room for these and the end */
int  name_can(void);                                   /* a character is loaded */
int  name_get(uint16_t out[NAME_MAX_LEN + 1]);         /* its length, 0 with no character */
int  name_width(uint16_t c);                           /* as the game measures a letter in chat and names; codes: 0 */
int  name_set(const uint16_t *s, int n);               /* 1 = done */
#endif
