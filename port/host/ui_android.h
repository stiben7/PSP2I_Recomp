#ifndef UI_ANDROID_H
#define UI_ANDROID_H

#include <stdint.h>
#include <stdio.h>

#include "menu.h"

/* The Android in-game UI: settings panel, floating settings button, performance overlay.
   Drawn at the screen's full resolution with the system font, in the game's palette. */

void ui_init(menu_state *m);                 /* after read_ini and menu_init */
int  ui_ini_line(const char *line);           /* 1 = a UI setting, consumed */
int  ui_ini_owns(const char *line);           /* 1 = written by ui_ini_write */
void ui_ini_write(FILE *f);
void ui_apply_all(void);
int ui_hd_ui(void);
int ui_hd_movies(void);        /* the saved "HD movies" choice */          /* the saved "HD UI" choice */
int ui_texture_dump(void);   /* the saved "Dump new textures" choice */
int ui_gpu_vertex(void);   /* the saved vertex-processing choice; read before the renderer starts */                       /* pushes the saved settings to the renderer and the game */

/* Game thread, once a vblank. pad = PSP buttons from pads, keys and touch; npads = gamepads
   connected; toggle = a request to open or close (back key, guide button). Adds menu effects to
   *fx and returns the buttons the game should see. */
uint32_t ui_frame(uint32_t pad, int npads, int toggle, int *fx);
int  ui_is_open(void);
int  ui_small(void);   /* only the small window of a colour, the eyepatch or the race: the character can be turned */
float ui_aspect(float window);   /* width / height the picture should have in a window of that shape; 0 the game's own */
int  ui_touch_controls_visible(int npads);
int  ui_touch_full(void);   /* on-screen buttons: 1 = full layout */

/* Touch, in window pixels. kind: 0 down, 1 move, 2 up. 1 = the UI took this finger. */
int  ui_touch(int kind, int64_t id, float x, float y);

/* A short message over the game that fades by itself; "\n" starts its second, smaller line. Any thread.
   A new one replaces the old. The time counts from the first picture it is in. */
void ui_toast(const char *text, int ms);
void ui_psu_on(int what);                      /* after an import (PSU_ bits of psu_import.h); any thread */
void ui_draw_toast(int cw, int ch);           /* desktop: only the toast (ui_draw has it on Android) */
void ui_draw_prompt(int cw, int ch);          /* desktop: only Multi Mode's host/join window */
void ui_test_panel(menu_state *m, int cw, int ch, int tab);
int  ui_has_font(void);                        /* render thread: 0 = no system font was found */
void ui_draw(int cw, int ch);                  /* render thread, after the game picture */

/* gl_ge.c shows this every 256x512 texture it decodes: the text keyboard looks for the emoticons */
void ui_sheet_seen(const uint32_t *px);
void ui_set_in_play(int yes);                  /* once a vblank: the chat button shows only in play */
#endif
