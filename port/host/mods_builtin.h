#pragma once
/* The mods every build carries (port/host/mods_builtin.c, made by embed_mods.py from mods/). */
typedef struct { const char *dir, *file; int len; const char *data; } builtin_file;
extern const builtin_file BUILTIN_MODS[];
