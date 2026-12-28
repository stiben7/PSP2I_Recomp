#pragma once
#include <stdint.h>
/* L target lock: Hold (the game's way) or Toggle (press to lock, press again to unlock). */
void target_lock_set_toggle(int on);
/* From the game's lock-on code (08A32130): can = the character may lock on now; in = its input (chr+2184). */
uint32_t target_lock_can(uint32_t can, uint32_t in);
uint32_t target_lock_held(uint32_t held, uint32_t in);
/* Once per frame, the buttons going to the game: in Toggle, L is held from one press to the next. */
uint32_t target_lock_buttons(uint32_t buttons);
void target_lock_set_dpad(int on);
uint32_t target_lock_palette_filter(uint32_t buttons);
uint32_t target_lock_dpad(uint32_t buttons, int in_play);
void target_lock_set_strafe(int on);
uint32_t target_lock_strafe(uint32_t strafe, uint32_t chr);
void target_lock_first_person(void);
uint32_t target_lock_fp_buttons(uint32_t buttons);
int target_lock_fp_on(void);
/* the chat window is open (lobby or mission): L1/R1 are its L and R */
int chat_open_now(void);
void target_lock_reset(void);
int target_lock_in_play(void);
