/*
 * main: grain on the raw (Bayer) image before the still is developed (main_grain_raw.c), free of
 * firmware calls so the simulator test (tests/sim/main/test_main_grain_raw.c) runs it as built.
 *
 * Camera trace 2026-11-09: the full-size pass (ucMode 01, retried as 00) reads the raw image at
 * IMG_CTRL +0x00 and encodes the JPEG in the same hardware pass, so the developed image is never in
 * memory; grain has to go into the raw image before that pass. Camera raw dump 2026-11-09: the
 * E-PL3's raw image is L12X16 (10 pixels in each 16-byte block: five L12 pairs and a zero byte),
 * 4080 pixels (6528 bytes) a row, no padding, black about 64. The E-M10 II's is L12X16 too, 4640
 * pixels (7424 bytes) a row, black about 254 (probe on the camera, 2026-11-24). The probe still
 * checks every still.
 */
#ifndef _MAIN_GRAIN_RAW_H
#define _MAIN_GRAIN_RAW_H

#include <stdbool.h>
#include <stdint.h>

enum main_grain_pack {
	MAIN_GRAIN_PACK_NONE,
	MAIN_GRAIN_PACK_L12,	/* 2 px in 3 bytes: p0 = b0 | (b1 & 15) << 8, p1 = b1 >> 4 | b2 << 4 */
	MAIN_GRAIN_PACK_B12,	/* 2 px in 3 bytes: p0 = b0 << 4 | b1 >> 4, p1 = (b1 & 15) << 8 | b2 */
	MAIN_GRAIN_PACK_L16,	/* u16 little endian, top 4 bits 0 */
	MAIN_GRAIN_PACK_L12X16,	/* 10 px in 16 bytes: five L12 pairs, then a zero byte */
	MAIN_GRAIN_PACK_N,
};

#define MAIN_GRAIN_RAW_MAX 4095
#define MAIN_GRAIN_RAW_INLINE static inline __attribute__((always_inline))

/* Byte offset of pixel pair j in a row. */
static inline uint32_t main_grain_raw_pair_at(unsigned int pack, uint32_t j)
{
	return pack == MAIN_GRAIN_PACK_L16	? 4u * j
	       : pack == MAIN_GRAIN_PACK_L12X16 ? j / 5u * 16u + j % 5u * 3u
						: 3u * j;
}

/* The pixel pair at b (also main_halation_raw.c). */
MAIN_GRAIN_RAW_INLINE void main_grain_raw_get2b(const uint8_t *b, unsigned int pack, uint32_t *p0,
					uint32_t *p1)
{
	if (pack == MAIN_GRAIN_PACK_L16) {
		*p0 = b[0] | (uint32_t)b[1] << 8;
		*p1 = b[2] | (uint32_t)b[3] << 8;
	} else {
		if (pack != MAIN_GRAIN_PACK_B12) {
			*p0 = b[0] | (uint32_t)(b[1] & 15u) << 8;
			*p1 = (uint32_t)b[1] >> 4 | (uint32_t)b[2] << 4;
		} else {
			*p0 = (uint32_t)b[0] << 4 | (uint32_t)b[1] >> 4;
			*p1 = (uint32_t)(b[1] & 15u) << 8 | b[2];
		}
	}
}

MAIN_GRAIN_RAW_INLINE void main_grain_raw_put2b(uint8_t *b, unsigned int pack, uint32_t p0, uint32_t p1)
{
	if (pack == MAIN_GRAIN_PACK_L16) {
		b[0] = (uint8_t)p0;
		b[1] = (uint8_t)(p0 >> 8);
		b[2] = (uint8_t)p1;
		b[3] = (uint8_t)(p1 >> 8);
	} else {
		if (pack != MAIN_GRAIN_PACK_B12) {
			b[0] = (uint8_t)p0;
			b[1] = (uint8_t)((p0 >> 8) | (p1 & 15u) << 4);
			b[2] = (uint8_t)(p1 >> 4);
		} else {
			b[0] = (uint8_t)(p0 >> 4);
			b[1] = (uint8_t)((p0 & 15u) << 4 | p1 >> 8);
			b[2] = (uint8_t)p1;
		}
	}
}

struct main_grain_raw_fmt {
	uint8_t pack;			/* enum main_grain_pack, NONE: no clear answer */
	uint32_t w, pitch;		/* pixels a row (even), bytes a row */
	uint32_t s2[MAIN_GRAIN_PACK_N];	/* per layout: sum |p[x] - p[x + 2]| (same colour) */
	uint32_t v2_best, v2_next;	/* sum |p[y] - p[y + 2]| at the best and second pitch */
	uint32_t mean;			/* mean sampled value at the chosen layout */
};

/*
 * Reads the layout of an image of h rows: the packing (which unpacking makes same-colour
 * neighbours two pixels apart smooth) and then the width among widths[0..n) (which pitch makes
 * the row two rows down smooth). Samples 6 row pairs of 256 pixels; widths over MAIN_GRAIN_RAW_W_MAX or under
 * 512 pixels are not tried, nor widths that are not a whole number of blocks (L12X16: 10 px).
 * NONE when either answer is not clearly better than the next (flat images): leave the image
 * alone.
 */
unsigned int main_grain_raw_probe(const uint8_t *buf, uint32_t h, const uint16_t *widths,
				  unsigned int n, struct main_grain_raw_fmt *f);

#define MAIN_GRAIN_RAW_TILE 64u	/* quads a texture tile is wide and high (a power of two) */

/*
 * Multiplicative grain from a grain texture (a film scan's grain, main_grain_tex.h: side x side
 * int8, mean 0): one texel per 2x2 Bayer quad (each quad holds one R, two G and one B, so the
 * grain is neutral). The image is covered in MAIN_GRAIN_RAW_TILE-quad tiles, each taking the
 * texture window at an offset and flip of its own, from seed and the tile's place, so the texture
 * does not repeat visibly; the scan's grain is gone within 2 texels, so tile edges do not show.
 * Each pixel moves by (v - black) x texel x k / 65536, tapered off over the last 1/4 of the way to
 * white so clipped highlights stay clipped; clamped to 0..MAIN_GRAIN_RAW_MAX. Rows h (even), the
 * first w pixels of each. side >= MAIN_GRAIN_RAW_TILE, w <= MAIN_GRAIN_RAW_W_MAX (wider: nothing is done), k over
 * 255 counts as 255. Not reentrant (static work buffers): one image at a time.
 */
void main_grain_raw_apply(uint8_t *buf, const struct main_grain_raw_fmt *f, uint32_t h,
			  uint32_t black, uint32_t k, const int8_t *tex, uint32_t side,
			  uint32_t seed);

/* Widest raw row: the E-M10 II's sensor is about 4640 pixels wide; the E-PL3's 4080 keep its
   line buffers (and the build) at the 4096 they had. */
#if FOVEA_TARGET_EM10II
#define MAIN_GRAIN_RAW_W_MAX 6144u
#else
#define MAIN_GRAIN_RAW_W_MAX 4096u
#endif
#define MAIN_GRAIN_RAW_LINE (MAIN_GRAIN_RAW_W_MAX / 2u)	/* entries of a line buffer: a row's quads */

/*
 * main_grain_raw_apply in two steps, for an image shared between the cores. The first checks the
 * arguments (false: nothing to do), caps *k and builds the static table the pixel loop reads; the
 * second grains rows y0 (even) up to y1 of the whole image at buf, with nk
 * (MAIN_GRAIN_RAW_LINE entries) as its work buffer. Rows of one image may be done in any order
 * and on both cores at once, each with its own nk: the result is main_grain_raw_apply's. No
 * firmware calls. The table is plain memory written by prepare: another core sees it once the
 * writer's D-cache is written back.
 */
bool main_grain_raw_prepare(const struct main_grain_raw_fmt *f, uint32_t black, uint32_t *k,
			    uint32_t side);
void main_grain_raw_rows(uint8_t *buf, const struct main_grain_raw_fmt *f, uint32_t y0,
			 uint32_t y1, uint32_t black, uint32_t k, const int8_t *tex, uint32_t side,
			 uint32_t seed, int16_t *nk);


#endif
