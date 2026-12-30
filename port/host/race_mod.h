/* Race change (Mods tab). The race is one byte at the start of the character's record. It was a cheat that wrote
   that byte all the time, for whichever character was loaded; here a race is picked in the salon and written once,
   on Save, into the character being played. Nothing else ever writes it. */
#ifndef PSP2I_RACE_MOD_H
#define PSP2I_RACE_MOD_H
int race_can_pick(void);          /* a character is loaded and the game is in the salon */
int race_current(void);           /* 0 Human, 1 Newman, 2 Cast, 3 Beast, 4 Deuman; -1 with no character */
int race_pick(void);              /* 0 nothing picked, else race + 1 */
void race_set_pick(int p);
int race_save(void);              /* writes the pick into the record and clears the pick; 1 = done */
const char *race_name(int race);
#endif
