/* HD movie replacement: plays an upscaled MP4 in place of a game movie, frame for frame. */
#ifndef PSP2I_MOVIE_HD_H
#define PSP2I_MOVIE_HD_H
#include <stdint.h>

/* Reads <dir>/movies.ini ("<movie id> = file.mp4"); the MP4s live in the same folder. */
void movie_hd_init(const char *dir);
void movie_hd_set(int on);   /* the "HD movies" setting, from the next movie on */

/* From the game's H.264 decoder: a movie starts, an access unit arrives, the movie ends. */
void movie_hd_open(void);
void movie_hd_au(const uint8_t *au, int size);
void movie_hd_close(void);

/* From sceMpegAvcCsc: the game turned its next picture into pixels at dest. */
void movie_hd_csc(uint32_t dest, uint32_t stride, int bytes_per_pixel, int w, int h);

/* For the renderer: if a texture at addr is the playing movie's picture and an HD version is
   playing, returns 1 and the picture size the game uses (w x h within the texture). When a newer
   HD frame is ready, *px points at it (RGBA, *fw x *fh) until movie_hd_release(). */
int  movie_hd_frame(uint32_t addr, int *w, int *h, const uint8_t **px, int *fw, int *fh);
void movie_hd_release(void);
#endif
