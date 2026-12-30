/* Log files written by a thread of their own (bglog.c), so that a slow SD card never holds up the game. */
#ifndef PSP2I_BGLOG_H
#define PSP2I_BGLOG_H
#include <stdio.h>
/* From now on what is printed to f goes through a pipe, and a thread writes it to the file f had open. */
void bglog_attach(FILE *f);
/* a crash (abort, bad memory access) waits a moment until everything printed before it is in the file */
void bglog_crash_flush(void);
#endif
