/* The main plugin's grain pixel work (sdk/projects/main/main_grain_px.c) in the GDB simulator,
   with ../hooks/sim_start.S. plugin_main sets sim_exit_code to the failure bit mask (0 = pass):
     1   amplitude 0 changes nothing (Y plane and YUYV)
     2   YUYV: the Cb/Cr bytes are never touched
     4   fine grain on mid grey (sigma 5): mean shift under 0.5, sigma 3.5..6.5, neighbours
         uncorrelated (|r| < 0.15)
     8   coarse grain on mid grey: sigma 3.5..6.5 and horizontal neighbours correlated (r > 0.3)
     16  the LUT: weakest at black and white (about a third of mid grey), strongest at mid grey;
         black and white samples move less than mid grey ones
     32  the same seed gives the same image; the seed advances, so strips continue the noise
     64  bytes past w in each row (pitch padding) are never touched
     128 main_grain_probe: coloured YUYV, neutral YUYV, UYVY, a smooth Y plane and a flat buffer
         come out as YUYV, YUYV, UYVY, PLANE, UNKNOWN */
#include <stdbool.h>
#include <stdint.h>
#include "../../../sdk/projects/main/main_grain_px.h"

#define T_W 256u
#define T_H 16u
#define T_PITCH (T_W + 8u)		/* padding past each row */
#define T_PAD 0x5Au

uint32_t sim_exit_code = 99;

static uint8_t t_img[T_PITCH * 2u * T_H];	/* YUYV fits too */
static uint8_t t_ref[T_PITCH * 2u * T_H];
static int16_t t_line[MAIN_GRAIN_W_MAX];
static struct main_grain_lut t_lut;

static void t_fill(uint8_t *b, unsigned int bytes, uint8_t v)
{
	for (unsigned int i = 0; i < bytes; i++)
		b[i] = v;
}

static void t_copy(uint8_t *d, const uint8_t *s, unsigned int bytes)
{
	for (unsigned int i = 0; i < bytes; i++)
		d[i] = s[i];
}

static bool t_same(const uint8_t *a, const uint8_t *b, unsigned int bytes)
{
	for (unsigned int i = 0; i < bytes; i++)
		if (a[i] != b[i])
			return false;
	return true;
}

/* A Y plane of T_W x T_H at value v, padding T_PAD past each row. */
static void t_plane(uint8_t v)
{
	t_fill(t_img, sizeof(t_img), T_PAD);
	for (unsigned int r = 0; r < T_H; r++)
		t_fill(t_img + r * T_PITCH, T_W, v);
}

struct t_stats {
	int32_t sum, sq, adj;		/* sum of d, of d^2, of d(x) d(x + 1) within rows */
	uint32_t n, nadj;
};

/* Statistics of the deviation from base over the plane's T_W x T_H samples. */
static void t_stats(struct t_stats *s, int32_t base)
{
	*s = (struct t_stats){ 0 };
	for (unsigned int r = 0; r < T_H; r++) {
		const uint8_t *p = t_img + r * T_PITCH;

		for (unsigned int x = 0; x < T_W; x++) {
			int32_t d = (int32_t)p[x] - base;

			s->sum += d;
			s->sq += d * d;
			s->n++;
			if (x + 1 < T_W) {
				s->adj += d * ((int32_t)p[x + 1] - base);
				s->nadj++;
			}
		}
	}
}

/* sigma^2 within (lo^2, hi^2), in hundredths to stay in integers */
static bool t_sigma_in(const struct t_stats *s, int32_t lo100, int32_t hi100)
{
	int32_t var100 = s->sq * 100 / (int32_t)s->n;	/* mean ~0, so E[d^2] = variance */

	return var100 * 100 > lo100 * lo100 && var100 * 100 < hi100 * hi100;
}

/* correlation of neighbours x 100 */
static int32_t t_corr100(const struct t_stats *s)
{
	int32_t var = s->sq / (int32_t)s->n, cov = s->adj / (int32_t)s->nadj;

	return var ? cov * 100 / var : 0;
}

/* a triangle wave, slope 5 a pixel, 60..200 */
static uint8_t t_luma(unsigned int x, unsigned int row)
{
	unsigned int t = (x * 5u + row * 3u) % 280u;

	return (uint8_t)(60u + (t < 140u ? t : 280u - t));
}

/* w x h pixels at 2 bytes each; luma first (YUYV) or second (UYVY) in each pair */
static void t_yuyv(unsigned int w, unsigned int h, uint8_t cb, uint8_t cr, bool uyvy)
{
	for (unsigned int r = 0; r < h; r++)
		for (unsigned int x = 0; x < w; x++) {
			uint8_t *p = t_img + r * 2u * w + 2u * x;

			p[uyvy] = t_luma(x, r);
			p[!uyvy] = x & 1 ? cr : cb;
		}
}

static unsigned int t_probe(void)
{
	struct main_grain_probe pr;

	return main_grain_probe(t_img, T_W, T_H, &pr);
}

void plugin_main(uint32_t load_base, uint32_t image_size)
{
	struct t_stats st;
	uint32_t seed, seed2;
	int fail = 0;

	(void)load_base;
	(void)image_size;

	/* 1: amplitude 0 */
	main_grain_lut(&t_lut, 0);
	t_plane(128);
	t_copy(t_ref, t_img, sizeof(t_img));
	seed = 1;
	main_grain_apply(t_img, 1, T_W, T_H, T_PITCH, &t_lut, 0, t_line, &seed);
	if (!t_same(t_img, t_ref, sizeof(t_img)))
		fail |= 1;
	for (unsigned int i = 0; i < T_PITCH * 2u * T_H; i++)
		t_img[i] = (uint8_t)(i * 37u);
	t_copy(t_ref, t_img, sizeof(t_img));
	main_grain_apply(t_img, 2, T_W, T_H, T_PITCH * 2u, &t_lut, 1, t_line, &seed);
	if (!t_same(t_img, t_ref, sizeof(t_img)))
		fail |= 1;

	/* 2: YUYV chroma untouched (sigma 8, coarse) */
	main_grain_lut(&t_lut, 8);
	for (unsigned int i = 0; i < T_PITCH * 2u * T_H; i++)
		t_img[i] = (uint8_t)(i * 37u);
	t_copy(t_ref, t_img, sizeof(t_img));
	seed = 7;
	main_grain_apply(t_img, 2, T_W, T_H, T_PITCH * 2u, &t_lut, 1, t_line, &seed);
	for (unsigned int r = 0; r < T_H; r++)
		for (unsigned int x = 0; x < T_W; x++) {
			unsigned int i = r * T_PITCH * 2u + 2u * x + 1u;

			if (t_img[i] != t_ref[i])
				fail |= 2;
		}

	/* 4: fine grain, sigma 5 */
	main_grain_lut(&t_lut, 5);
	t_plane(128);
	seed = 0x12345678u;
	main_grain_apply(t_img, 1, T_W, T_H, T_PITCH, &t_lut, 0, t_line, &seed);
	t_stats(&st, 128);
	if (st.sum * 2 > (int32_t)st.n || -st.sum * 2 > (int32_t)st.n || !t_sigma_in(&st, 350, 650) ||
	    t_corr100(&st) > 15 || t_corr100(&st) < -15)
		fail |= 4;

	/* 8: coarse grain, sigma 5 */
	t_plane(128);
	seed = 0x12345678u;
	main_grain_apply(t_img, 1, T_W, T_H, T_PITCH, &t_lut, 1, t_line, &seed);
	t_stats(&st, 128);
	if (!t_sigma_in(&st, 350, 650) || t_corr100(&st) < 30)
		fail |= 8;

	/* 16: the LUT's shape, and black/white moving less */
	if (!(t_lut.amp[0] < t_lut.amp[128] && t_lut.amp[255] < t_lut.amp[128] &&
	      t_lut.amp[0] * 2 < t_lut.amp[128] && t_lut.amp[0] * 4 > t_lut.amp[128]))
		fail |= 16;
	{
		struct t_stats mid, dark;

		t_plane(128);
		seed = 99;
		main_grain_apply(t_img, 1, T_W, T_H, T_PITCH, &t_lut, 0, t_line, &seed);
		t_stats(&mid, 128);
		t_plane(16);
		seed = 99;
		main_grain_apply(t_img, 1, T_W, T_H, T_PITCH, &t_lut, 0, t_line, &seed);
		t_stats(&dark, 16);
		if (dark.sq * 2 > mid.sq)
			fail |= 16;
	}

	/* 32: deterministic, and the seed advances */
	t_plane(100);
	seed = 4242;
	main_grain_apply(t_img, 1, T_W, T_H, T_PITCH, &t_lut, 1, t_line, &seed);
	t_copy(t_ref, t_img, sizeof(t_img));
	seed2 = seed;
	t_plane(100);
	seed = 4242;
	main_grain_apply(t_img, 1, T_W, T_H, T_PITCH, &t_lut, 1, t_line, &seed);
	if (!t_same(t_img, t_ref, sizeof(t_img)) || seed != seed2 || seed == 4242)
		fail |= 32;

	/* 64: padding untouched (plane and YUYV) */
	t_plane(128);
	seed = 5;
	main_grain_apply(t_img, 1, T_W, T_H, T_PITCH, &t_lut, 1, t_line, &seed);
	for (unsigned int r = 0; r < T_H; r++)
		for (unsigned int x = T_W; x < T_PITCH; x++)
			if (t_img[r * T_PITCH + x] != T_PAD)
				fail |= 64;
	t_fill(t_img, sizeof(t_img), T_PAD);
	main_grain_apply(t_img, 2, T_W / 2u, T_H, T_PITCH * 2u, &t_lut, 0, t_line, &seed);
	for (unsigned int r = 0; r < T_H; r++)
		for (unsigned int x = T_W; x < T_PITCH * 2u; x++)
			if (t_img[r * T_PITCH * 2u + x] != T_PAD)
				fail |= 64;

	/* 128: the probe */
	t_yuyv(T_W, T_H, 90, 170, false);
	if (t_probe() != MAIN_GRAIN_FMT_YUYV)
		fail |= 128;
	t_yuyv(T_W, T_H, 128, 128, false);
	if (t_probe() != MAIN_GRAIN_FMT_YUYV)
		fail |= 128;
	t_yuyv(T_W, T_H, 90, 170, true);
	if (t_probe() != MAIN_GRAIN_FMT_UYVY)
		fail |= 128;
	for (unsigned int i = 0; i < 2u * T_W * T_H; i++)
		t_img[i] = t_luma(i % T_W, i / T_W);
	if (t_probe() != MAIN_GRAIN_FMT_PLANE)
		fail |= 128;
	t_fill(t_img, sizeof(t_img), 128);
	if (t_probe() != MAIN_GRAIN_FMT_UNKNOWN)
		fail |= 128;

	sim_exit_code = fail;
}
