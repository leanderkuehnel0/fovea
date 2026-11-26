/*
 * Scales the core's frame (gb.h) into an 8-bit indexed surface: 2.5 x horizontally and 3 x
 * vertically, which is close to square on a display whose pixels are 1.19 times as wide as high
 * (720 x 480 shown at 16:9). Portable, no firmware calls.
 */
#ifndef GB_BLIT_H
#define GB_BLIT_H

#include "gb.h"

#define GB_BLIT_W (GB_W * 5 / 2)	/* 400 */
#define GB_BLIT_H (GB_H * 3)		/* 432 */

struct gb_blit {
	uint8_t color[4];			/* surface value of each shade */
	bool valid;				/* last[] holds the frame drawn before */
	uint8_t last_xoff[GB_H];
	uint32_t last[GB_H * GB_ROW / 4];	/* the frame rows as drawn, to skip unchanged ones */
	uint32_t line[GB_BLIT_W / 4];
};

/* Shades 0 (white) .. 3 (black) are drawn as color[0..3]. */
void gb_blit_init(struct gb_blit *b, const uint8_t color[4]);
/*
 * Draws gb's frame into dst (word aligned, GB_BLIT_W x GB_BLIT_H, `pitch` bytes a row, a multiple
 * of 4), written in whole words. With `full` every row is drawn, else only the rows that differ
 * from the last call's frame (for the same dst). Returns the frame rows drawn.
 */
unsigned int gb_blit_frame(struct gb_blit *b, const struct gb *gb, uint32_t *dst, unsigned int pitch,
			   bool full);

/*
 * Draws rows from..from + n - 1 of the frame (wrapping at GB_H) into dst whatever was there: a
 * few rows a frame repair what somebody else painted over the picture.
 */
void gb_blit_rows(struct gb_blit *b, const struct gb *gb, uint32_t *dst, unsigned int pitch,
		  unsigned int from, unsigned int n);

#endif
