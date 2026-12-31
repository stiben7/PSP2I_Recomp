
#ifndef PSP2I_FRAMERATE_H
#define PSP2I_FRAMERATE_H

void framerate_init(int fps);

void framerate_set(int fps);
void framerate_reapply(void);
int  framerate_target(void);

int  framerate_game_fps(void);

unsigned long long framerate_late_frames(void);

unsigned long long framerate_served_at_check(void);

unsigned long long framerate_dlc_files_quick(void);

void framerate_set_log(void (*fn)(const char *fmt, ...));

int  framerate_normalize(int fps);

void framerate_set_tests(int ticks, int logic);

unsigned framerate_frames(void);   /* game frames so far */
void framerate_set_menu(int on);   /* a menu, not play: its windows step 60 times a second whatever the frame rate */
void framerate_set_fps_fixes(int on);
void framerate_set_fixed_step(int on);
void framerate_debug_hold(const char *v);   /* "0": at 60 a late frame waits for the next display tick, as before; "1": the tick waits for it */
int  framerate_fps_fixes(void);
#endif
