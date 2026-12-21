/* video_fast.h - what video_fast.c adds to s32/video.h */
#ifndef OUTRUNNERS_VIDEO_FAST_H
#define OUTRUNNERS_VIDEO_FAST_H

#include <stdbool.h>
#include <stdint.h>

/* The pixels it writes: 1, 2 or 4 bytes each, from a table of the 32768 RGB555 colours */
void video_fast_format(int pixel_bytes, const uint32_t *pixels);

/* Where the sprites' graphics are: the words from 'place' on that lie together, and how many (NULL: none
   there, the chips read all ones). Without it they are read one by one through s32_graphics */
extern const uint32_t *(*video_fast_sprite_words)(uint32_t place, uint32_t *count);

/* Which of the two screens are drawn (bit 0 left, bit 1 right) */
void video_fast_screens(unsigned mask);

/* Whether the sprite lists that come next are drawn. A frame whose list was not drawn cannot be shown:
   video_fast_ready() says so */
void video_fast_skip_sprites(bool skip);
bool video_fast_ready(void);

/* The last frame of a screen: S32_VIDEO_MAX_WIDTH pixels a row */
const void *video_fast_frame(int screen, int *width);

#endif
