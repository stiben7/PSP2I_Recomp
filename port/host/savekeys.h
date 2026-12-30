#ifndef PSP2I_SAVEKEYS_H
#define PSP2I_SAVEKEYS_H

#include <stddef.h>
#include <stdint.h>

/* Says in one short line why the game cannot use a psp_keys.txt. 0 = it can (why is ""), 1 = it cannot.
   Reads the file as psp_chnnlsv_load_key_file does. Never repeats a key. */
int savekeys_problem(const uint8_t *file, size_t n, char *why, size_t cap);
int savekeys_problem_file(const char *path, char *why, size_t cap);

/* 1 = this PARAM.SFO belongs to an encrypted save */
int savekeys_sfo_encrypted(const uint8_t *sfo, size_t n);

#ifdef PSP2I_BUILTIN_KEYS
void savekeys_use_builtin(void);   /* savekeys_builtin.c, when the build has it */
#endif

#endif
