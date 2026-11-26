/*
 * main: the grain's pixel work (main_grain_px.c), free of firmware calls so the simulator test
 * (tests/sim/main/test_main_grain_px.c) runs it as built.
 */
#ifndef _MAIN_GRAIN_PX_H
#define _MAIN_GRAIN_PX_H

#include <stdint.h>

#define MAIN_GRAIN_W_MAX 4096u		/* widest row: the coarse grain's line buffer */

/* Grain amplitude per input Y: the noise (-255..255) times amp / 256 (main_grain_lut). */
struct main_grain_lut {
	uint8_t amp[256];
};

/* The LUT for peak amplitude a (Y levels, about 1 sigma at mid grey): strongest in the
   midtones, a third of it at black and white, as film grain shows. */
void main_grain_lut(struct main_grain_lut *lut, unsigned int a);

/*
 * Adds luminance grain in place to w x h samples of Y at y, y_step bytes apart (1: a Y plane,
 * 2: YUYV, whose Cb/Cr bytes are left alone), rows pitch bytes apart. coarse: noise box-filtered
 * over 2x2 (grain about 2 px, no blocks), using line (w entries). *seed (xorshift32, non-zero)
 * advances, so strips continue the noise.
 */
void main_grain_apply(uint8_t *y, unsigned int y_step, unsigned int w, unsigned int h,
		      unsigned int pitch, const struct main_grain_lut *lut, unsigned int coarse,
		      int16_t *line, uint32_t *seed);

/* What main_grain_probe found in a buffer. */
enum main_grain_fmt {
	MAIN_GRAIN_FMT_UNKNOWN,	/* no clear answer: leave the image alone */
	MAIN_GRAIN_FMT_YUYV,	/* Y Cb Y Cr: Y at even bytes */
	MAIN_GRAIN_FMT_UYVY,	/* Cb Y Cr Y: Y at odd bytes */
	MAIN_GRAIN_FMT_PLANE,	/* smooth bytes: looks like a Y plane, not interleaved */
};

struct main_grain_probe {
	uint32_t n;		/* bytes compared per sum */
	uint32_t d1, d4;	/* sum |b[i] - b[i+1]|, sum |b[i] - b[i+4]| */
	int32_t s[2];		/* per byte parity: sum |b[i] - b[i+2]| - |b[i] - b[i+4]| */
	uint8_t fmt;		/* enum main_grain_fmt */
};

#define MAIN_GRAIN_PROBE_MIN_W 160u

/*
 * Guesses the layout of a w x h buffer of 2 bytes per pixel (pitch 2 w) from the centres of a few
 * rows in its first three quarters of bytes (inside the first plane if it is two planes):
 *  - interleaved Y/C: neighbouring bytes differ much more than bytes 4 apart (the same channel);
 *  - which parity is Y: Y0, Y1 are neighbouring pixels (|b[i] - b[i+2]| under the 2-pixel step),
 *    Cb, Cr are different channels (at or over it);
 *  - smooth everywhere: one plane of Y.
 * Anything unclear (flat, neutral, Y close to C) is UNKNOWN. w >= MAIN_GRAIN_PROBE_MIN_W, h >= 8.
 */
unsigned int main_grain_probe(const uint8_t *buf, unsigned int w, unsigned int h,
			      struct main_grain_probe *pr);

#endif
