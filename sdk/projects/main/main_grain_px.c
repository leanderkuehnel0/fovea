/*
 * main: the grain's pixel work. Noise per sample is triangular (two random bytes summed: a
 * softer, more film-like distribution than uniform), -255..255; coarse grain is the 2x2 noise
 * values around a sample summed and halved. The sample moves by noise x amp[Y] / 256, rounded,
 * clamped to 0..255.
 */
#include "main_grain_px.h"

static uint32_t main_grain_rand(uint32_t *s)
{
	uint32_t x = *s;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	*s = x;
	return x;
}

void main_grain_lut(struct main_grain_lut *lut, unsigned int a)
{
	for (unsigned int v = 0; v < 256; v++) {
		/* 1/3 + 2/3 * 4 t (1 - t), t = v / 255: 1.0 at mid grey */
		uint32_t bell = 4u * v * (255u - v);			/* 0 .. 65025 */
		uint32_t f = 21675u + (bell * 2u) / 3u;		/* 65025 / 3 .. 65025 */
		/* the triangular noise's sigma is about 104.5: amp = a * 256 / 104.5 at f = 1 */
		uint32_t amp = (a * (f / 255u) * 2560u / 255u + 522u) / 1045u;	/* <= 8 * 255 * 2560 */

		lut->amp[v] = (uint8_t)(amp > 255u ? 255u : amp);
	}
}

void main_grain_apply(uint8_t *y, unsigned int y_step, unsigned int w, unsigned int h,
		      unsigned int pitch, const struct main_grain_lut *lut, unsigned int coarse,
		      int16_t *line, uint32_t *seed)
{
	if (coarse) {
		for (unsigned int x = 0; x < w; x++)
			line[x] = 0;
	}
	for (unsigned int row = 0; row < h; row++) {
		uint8_t *p = y + row * pitch;
		uint32_t bits = 0;
		int32_t left = 0, upleft = 0;

		for (unsigned int x = 0; x < w; x++, p += y_step) {
			int32_t n, v;

			if (!(x & 1))
				bits = main_grain_rand(seed);
			else
				bits >>= 16;
			/* -255..255, symmetric around 0: no shift here, so no rounding bias */
			n = (int32_t)(bits & 0xFF) + (int32_t)((bits >> 8) & 0xFF) - 255;
			if (coarse) {
				int32_t up = line[x];

				line[x] = (int16_t)n;
				n = (n + left + up + upleft) / 2;	/* sigma kept: 4 values / 2 */
				left = line[x];
				upleft = up;
			}
			v = *p;
			v += (n * lut->amp[v] + 128) >> 8;	/* rounded: mean shift ~0 */
			*p = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
		}
	}
}

#define MAIN_GRAIN_PROBE_ROWS 6u
#define MAIN_GRAIN_PROBE_BYTES 128u

static uint32_t main_grain_absd(uint32_t a, uint32_t b)
{
	return a > b ? a - b : b - a;
}

unsigned int main_grain_probe(const uint8_t *buf, unsigned int w, unsigned int h,
			      struct main_grain_probe *pr)
{
	uint32_t pitch = 2u * w, x[2] = { 0, 0 }, st[2] = { 0, 0 }, m;
	/* a 4-byte aligned run around the row centre, with room for b[i + 4] */
	uint32_t start = (w - MAIN_GRAIN_PROBE_BYTES / 2u) & ~3u;

	*pr = (struct main_grain_probe){ 0 };
	if (w < MAIN_GRAIN_PROBE_MIN_W || h < 8u)
		return MAIN_GRAIN_FMT_UNKNOWN;
	for (unsigned int k = 1; k <= MAIN_GRAIN_PROBE_ROWS; k++) {
		/* rows h k / 8: bytes up to 3/4 of w h x 2 */
		const uint8_t *b = buf + (h * k / 8u) * pitch + start;

		for (unsigned int i = 0; i < MAIN_GRAIN_PROBE_BYTES; i++) {
			uint32_t d4 = main_grain_absd(b[i], b[i + 4]);

			pr->d1 += main_grain_absd(b[i], b[i + 1]);
			pr->d4 += d4;
			x[i & 1] += main_grain_absd(b[i], b[i + 2]);
			st[i & 1] += d4;
		}
	}
	pr->n = MAIN_GRAIN_PROBE_ROWS * MAIN_GRAIN_PROBE_BYTES;
	pr->s[0] = (int32_t)x[0] - (int32_t)st[0];
	pr->s[1] = (int32_t)x[1] - (int32_t)st[1];
	m = pr->n * 3u;					/* 3 levels a byte on average */
	if (pr->d1 > 2u * pr->d4 + m) {
		/* interleaved; the Y parity sits clearly lower (1 level a byte apart) */
		if (pr->s[0] + (int32_t)pr->n < pr->s[1])
			pr->fmt = MAIN_GRAIN_FMT_YUYV;
		else if (pr->s[1] + (int32_t)pr->n < pr->s[0])
			pr->fmt = MAIN_GRAIN_FMT_UYVY;
	} else if (pr->d1 <= pr->d4 && pr->d4 > m) {
		pr->fmt = MAIN_GRAIN_FMT_PLANE;	/* textured and smooth byte to byte */
	}
	return pr->fmt;
}
