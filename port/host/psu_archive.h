#ifndef PSU_ARCHIVE_H
#define PSU_ARCHIVE_H
/* PSU's effects file: an AFS container of small archives (NMLL), one bank of sounds in each. */
#include <stdint.h>
#include <stdio.h>

typedef struct psu_archive psu_archive;
psu_archive *psu_archive_open(const char *path);          /* NULL: not such a file */
/* The file inside archive `name`; free() it. NULL when it is missing or damaged. */
uint8_t *psu_archive_read(psu_archive *a, const char *name, uint32_t *size);
void psu_archive_close(psu_archive *a);
#endif
