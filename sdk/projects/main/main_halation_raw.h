/*
 * main: halation on the raw (Bayer) image before the still is developed (main_halation_raw.c),
 * free of firmware calls so the simulator test (tests/sim/main/test_main_halation_raw.c) runs it
 * as built. The raw layout is the grain's (main_grain_raw.h, main_grain_raw_probe).
 *
 * Film without an anti-halation backing (CineStill 800T: Kodak Vision3 500T with its remjet layer
 * taken off) lets bright light through the emulsion; the back of the base reflects it, and it
 * exposes the bottom, red-sensitive layer again around the source: a red to orange glow around
 * lights and along bright edges. Done here the way it happens on film, on linear light before the
 * white balance, the colour matrix and the tone curve:
 *  - source: each 2x2 Bayer quad's brightest pixel v from MAIN_HALATION_RAW_T up counts
 *    0.5 x^2 (x = (v - T) / (MAX - T)), plus a ramp to 8.0 in all between
 *    MAIN_HALATION_RAW_CLIP0 and _CLIP1: a clipped light is far brighter than it reads;
 *  - its mean over each cell of MAIN_HALATION_RAW_CELL x _CELL quads, blurred by two Gaussians
 *    in cells, separable: the rim (sigma 1 cell, 0.4 of the halo) and the glow (sigma 3.5 cells,
 *    0.6), each with a smooth window to 0 at its reach (MAIN_HALATION_RAW_R1, _R2 cells);
 *  - the halo D per cell in raw units (kr per 1.0), bilinear between the cells' centres, is added
 *    to each quad's R pixel and kg / 256 of it to its two G pixels; B is left alone. A pixel
 *    below MAX is clamped to MAX, one at or over MAX stays as it is.
 * E-PL3, 4080 x 3040: cells of 16 x 16 pixels, the rim's sigma 16 and the glow's 56 pixels, a
 * reach of 160 pixels.
 *
 * Integer stages (exact: the test computes the same with whole-image arrays):
 *   s = main_halation_raw_src(v), Q11 (2048 = 1.0, at most 16384), in steps of 16 of v
 *   per cell: e = isqrt(4 x (sum of s >> 6)), at most 255; it is stored as u8 and read as e^2
 *     (Q13, 8192 = 1.0): a quad's s counts 1/64 whether or not the cell lies wholly inside the
 *     image, so cells cut by the right or bottom edge hold less
 *   vertical: a = (sum over d of K[|d|] x e^2[row + d]) >> 15 (rows outside the image: 0)
 *   horizontal: b = (sum over d of K[|d|] x a[col + d]) >> 15 (likewise)
 *   H = (MAIN_HALATION_RAW_A1 x b1 + MAIN_HALATION_RAW_A2 x b2) >> 8, Q13
 *   D = H x kr >> 13 (raw units)
 *   per quad row: L = (D[j0] x (15 - 2i) + D[j1] x (2i + 1)) >> 4, j0 = (qy - 4) / 8, j1 = j0 + 1,
 *     i = (qy - 4) % 8; j0 = j1 = 0 above the first cells' centres (qy < 4), and the last row of
 *     cells below the last centres
 *   per quad: d = (L[c0] x (15 - 2i) + L[c1] x (2i + 1)) >> 4, likewise along the row
 *   R += d, each G += d x kg >> 8
 * The image is done top to bottom in one pass that reads the sources MAIN_HALATION_RAW_R2 + 1 rows
 * of cells ahead of the rows it changes, so they are read before anything is added to them, and
 * keeps only MAIN_HALATION_RAW_RING rows of cells (about 10 KiB of static buffers in all).
 */
#ifndef _MAIN_HALATION_RAW_H
#define _MAIN_HALATION_RAW_H

#include <stdbool.h>
#include <stdint.h>
#include "main_grain_raw.h"

#define MAIN_HALATION_RAW_T 2560u	/* source threshold, raw (black 64: 62 % of the way to white) */
#define MAIN_HALATION_RAW_CLIP0 3584u	/* the clip ramp: 0 here ... */
#define MAIN_HALATION_RAW_CLIP1 3840u	/* ... 7.5 from here on */
#define MAIN_HALATION_RAW_SRC_N ((MAIN_GRAIN_RAW_MAX + 1u - MAIN_HALATION_RAW_T) / 16u)
#define MAIN_HALATION_RAW_CELL 8u	/* quads a cell is wide and high */
#define MAIN_HALATION_RAW_COLS 256u	/* cells a row at most: 4096 pixels */
#define MAIN_HALATION_RAW_R1 3u		/* the rim's reach, cells */
#define MAIN_HALATION_RAW_R2 10u	/* the glow's reach, cells */
#define MAIN_HALATION_RAW_RING (2u * MAIN_HALATION_RAW_R2 + 1u)
#define MAIN_HALATION_RAW_A1 102u	/* the rim's and the glow's parts of the halo, of 256 */
#define MAIN_HALATION_RAW_A2 154u
#define MAIN_HALATION_RAW_KR_MAX 1023u
#define MAIN_HALATION_RAW_KG_MAX 256u

/* The blur kernels, Q15, centre first; each sums to 32768 over -R..R. */
extern const uint16_t main_halation_raw_k1[MAIN_HALATION_RAW_R1 + 1u];
extern const uint16_t main_halation_raw_k2[MAIN_HALATION_RAW_R2 + 1u];

/* A quad's source s (Q11) for its brightest pixel v, the same over each step of 16 (the table
   reads the pixels' top 8 bits); 0 below MAIN_HALATION_RAW_T. */
uint32_t main_halation_raw_src(uint32_t v);

struct main_halation_raw_stat {
	uint32_t src_cells;	/* cells with a source */
	uint32_t max_d;		/* the largest halo, raw units */
	uint32_t quads;		/* quads changed */
};

/*
 * Halation on h rows (even) of the image at buf, the first f->w pixels of each: kr raw units on R
 * per 1.0 of halo (over MAIN_HALATION_RAW_KR_MAX counts as that), kg/256 of it on G (over 256
 * counts as 256). red is the place of a quad's R pixel: bit 0 its column, bit 1 its row (the
 * E-PL3: R G over G B, so 0); B is diagonal to it, the Gs on the other diagonal. false, with
 * nothing done, for kr 0, no packing, no rows or w over 4096; *st says what was done. Not
 * reentrant (static buffers): one image at a time.
 */
bool main_halation_raw_apply(uint8_t *buf, const struct main_grain_raw_fmt *f, uint32_t h,
			     uint32_t kr, uint32_t kg, unsigned int red,
			     struct main_halation_raw_stat *st);

#endif
