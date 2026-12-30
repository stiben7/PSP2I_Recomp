/* HD texture prefetch: texture-pack images decoded on worker threads before they are drawn (texfetch.c). */
#ifndef PSP2I_TEXFETCH_H
#define PSP2I_TEXFETCH_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* Starts the workers and reads the learned lists from <cache_dir>/texfetch_learned.txt. */
void texfetch_init(const char *cache_dir);
/* A disc read at this place of the disc image (any thread). */
void texfetch_disc_read(int64_t at, size_t len);
/* Drawing thread, an image is needed now: 1 and the decoded pixels (free with texpack_free) if a worker
   prepared it; 0 if the caller has to decode it (it is then remembered for the next time). */
int texfetch_take(int ent, uint8_t **px, int *w, int *h);
/* 1 = this image is decoded and waits for the drawing thread (texfetch_take gives it at once). */
int texfetch_ready(int ent);
/* Drawing thread, an image is needed but nobody prepared it: 1 = a worker does it next (it comes out of
   texfetch_next); 0 = it cannot, load it on the spot. */
int texfetch_want(int ent);
/* Drawing thread, once a frame: the next prepared image that nothing asked for yet, to upload ahead. */
int texfetch_next(int *ent, uint8_t **px, int *w, int *h);
/* Drawing thread, about once a second: the frame number and, per pack entry, the frame it was last drawn in
   (0 = never). Lists whose batch started two minutes of play ago are checked against it. */
void texfetch_frame(uint64_t frame, const uint64_t *drawn, int n);
/* The image's GL texture was dropped (memory budget): it may be prepared again. */
void texfetch_forget(int ent);
/* Before the pack is read again: drops everything prepared and waits for the workers. Then texfetch_resume. */
void texfetch_reset(void);
void texfetch_resume(void);
void texfetch_save(void);
void texfetch_report(FILE *out);
#endif
