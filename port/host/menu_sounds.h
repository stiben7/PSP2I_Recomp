#pragma once
/* Saves the game's own cursor, confirm and back sounds as wav files in dir, for the Android launcher (MenuSounds.java).
   Call now and then while the game runs; returns 1 once there is nothing left to do. */
int menu_sounds_save(const char *dir);
