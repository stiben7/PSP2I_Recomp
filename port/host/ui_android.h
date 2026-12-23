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
int ui_font_original(void);   /* the saved "Game font" choice: 1 = the PSP font */
int ui_hd_ui(void);
int ui_hd_movies(void);        /* the saved "HD movies" choice */          /* the saved "HD UI" choice */
int ui_texture_dump(void);   /* the saved "Dump new textures" choice */
int ui_gpu_vertex(void);   /* the saved vertex-processing choice; read before the renderer starts */                       /* pushes the saved settings to the renderer and the game */

/* Game thread, once a vblank. pad = PSP buttons from pads, keys and touch; npads = gamepads
   connected; toggle = a request to open or close (back key, guide button). Adds menu effects to
   *fx and returns the buttons the game should see. */
uint32_t ui_frame(uint32_t pad, int npads, int toggle, int *fx);
int  ui_is_open(void);
int  ui_touch_controls_visible(int npads);

/* Touch, in window pixels. kind: 0 down, 1 move, 2 up. 1 = the UI took this finger. */
int  ui_touch(int kind, int64_t id, float x, float y);

void ui_draw(int cw, int ch);                  /* render thread, after the game picture */

#endif
