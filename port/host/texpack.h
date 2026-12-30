/* PPSSPP-format HD texture packs (textures.ini + PNG files). */
#ifndef PSP2I_TEXPACK_H
#define PSP2I_TEXPACK_H
#include <stddef.h>
#include <stdint.h>

/* Loads <dir>/textures.ini; returns the number of entries, 0 if there is none. */
int texpack_open(const char *dir);
/* Re-reads the ini files of the same pack folder; returns the key count. Call on the GL thread. */
int texpack_reload(void);
/* Mods' own packs, folders with a textures.ini, over the main one; the last wins. Used by the next open or reload. */
void texpack_set_mods(const char *const *dirs, int n);
int texpack_loaded(void);
uint32_t texpack_hash_current(void);
/* The pack entry for the texture the GE is about to use, or -1. Cheap enough to call on every
   texture (re)decode. */
int texpack_find_current(void);
/* Decodes the entry's image to RGBA8 (caller frees with texpack_free); NULL if it will not load. */
uint8_t *texpack_load(int entry, int *w, int *h);
void texpack_free(uint8_t *px);
/* Entries whose file ends in ".idx.png": palette indexes (one byte a pixel), painted with the live palette. */
extern int texpack_last_repal;   /* the last lookup found a CLUT8 picture made with another palette */
int texpack_is_index(int entry);
int texpack_is_ramp(int entry);   /* a ".ramp.png" index map: grey = index * 16 + sixteenths towards the next index */
/* The colour boost for draws using the texture with this data hash (hdui/boost.txt), 0 if none. */
float texpack_boost(uint32_t data_hash);
/* 0x1RRGGBB: draw that texture as added light in this colour (hdui/boost.txt); 0 if none. */
uint32_t texpack_recolour(uint32_t data_hash);
/* boost.txt files of the mods that are on, read after <pack>/hdui/boost.txt (port/host/mods.c); paths are kept */
void texpack_set_boost_files(const char *const *files, int n);
/* tint swaps for that texture: m = {from0|0x1000000, to0, from1|0x1000000, to1}; returns how many (hdui/boost.txt) */
int texpack_tintmap(uint32_t data_hash, uint32_t m[4]);
uint8_t *texpack_load_index(int entry, int *w, int *h);
uint8_t *texpack_load_grey(const char *rel, int *w, int *h);   /* <pack>/rel as one channel, or NULL */
const char *texpack_path(int entry);
const char *texpack_dir(void);   /* the pack's folder, "" with none open */
const char *texpack_dump_dir(void);   /* where Texture dump saves, or NULL while it is off */
int texpack_find_key(uint64_t key);
uint32_t texpack_hash_data(const void *p, size_t n);
int texpack_count(void);
void texpack_report(void *file);
/* The optional HD UI layer (<pack>/hdui/textures.ini): used while on. The renderer must look
   textures up again after a change (gl_ge_textures_changed). */
void texpack_set_hdui(int on);
int  texpack_hdui(void);
void texpack_set_textures(int q);   /* Textures: 0 Very Low, 1 Low, 2 Medium, 3 High; takes effect at the next texpack_open/reload */
int  texpack_textures(void);
/* Texture dump: while on, every texture the pack does not have is saved once as
   <dir>/new/<key>.png, and a line for it is added to <dir>/new/textures_new.ini.
   dir is taken the first time one is given. */
void texpack_set_dump(int on, const char *dir);
int  texpack_dumping(void);
/* After texpack_find_current() returned -1: saves the decoded texture (RGBA8, w x h). */
void texpack_dump_current(const uint32_t *rgba, int w, int h);
#endif
