/*
 * main: the RGB curves of a still pass, pure arithmetic (main_rgb_px.h). Integer only: the
 * products stay within 32 bits.
 */
#include "main_rgb_px.h"

static int32_t main_rgb_clamp_tone(int32_t v)
{
	return v < -MAIN_RGB_TONE_MAX ? -MAIN_RGB_TONE_MAX : v > MAIN_RGB_TONE_MAX ? MAIN_RGB_TONE_MAX
										     : v;
}

uint32_t main_rgb_toned(uint32_t v, int32_t s, int32_t h)
{
	uint32_t n = MAIN_RGB_MAX - v;
	/* 27/4 x (1-x)^2 and 27/4 x^2 (1-x) in full-scale units (peak MAX): v n n / MAX <= 155040 */
	int32_t lo = (int32_t)(v * n * n / MAIN_RGB_MAX * 27u / (4u * MAIN_RGB_MAX));
	int32_t hi = (int32_t)(v * v * n / MAIN_RGB_MAX * 27u / (4u * MAIN_RGB_MAX));
	int32_t d = main_rgb_clamp_tone(s) * lo + main_rgb_clamp_tone(h) * hi;	/* |d| <= 204600 */
	int32_t y = (int32_t)v + (d >= 0 ? (d + 500) / 1000 : -((-d + 500) / 1000));

	return y < 0 ? 0 : y > (int32_t)MAIN_RGB_MAX ? MAIN_RGB_MAX : (uint32_t)y;
}

uint32_t main_rgb_map(const uint16_t *m, uint32_t v)
{
	uint32_t i, f;
	int32_t a, y;

	if (v > MAIN_RGB_MAX)
		v = MAIN_RGB_MAX;
	i = v >> 4;		/* <= 63: the point after it exists */
	f = v & 15u;
	a = m[i];
	if (i < MAIN_RGB_MAP_N - 2u)
		y = a + (((int32_t)m[i + 1u] - a) * (int32_t)f + 8) / 16;
	else			/* the last point is at 1023, 15 after the one before */
		y = a + (((int32_t)m[i + 1u] - a) * (int32_t)f + 7) / 15;
	return y < 0 ? 0 : y > (int32_t)MAIN_RGB_MAX ? MAIN_RGB_MAX : (uint32_t)y;
}

static uint32_t main_rgb_field(uint16_t v, const struct main_rgb_adj *adj, unsigned int k,
			       uint32_t inv)
{
	uint32_t f = v & MAIN_RGB_MAX;

	if (adj) {
		if (adj->lift)
			f = adj->lift[f] & MAIN_RGB_MAX;
		if (adj->shadow[k] || adj->high[k])
			f = main_rgb_toned(f, adj->shadow[k], adj->high[k]);
		if (adj->map[k])
			f = main_rgb_map(adj->map[k], f);
	}
	return inv ? MAIN_RGB_MAX - f : f;
}

void main_rgb_pack(uint32_t *out, const uint16_t *t0, const uint16_t *t1, const uint16_t *t2,
		   const struct main_rgb_adj *adj, uint32_t invert)
{
	for (unsigned int i = 0; i < MAIN_RGB_N; i++)
		out[i] = main_rgb_field(t2[i], adj, 2, invert & 4u) << 20 |
			 main_rgb_field(t1[i], adj, 1, invert & 2u) << 10 |
			 main_rgb_field(t0[i], adj, 0, invert & 1u);
}

void main_rgb_chrome(uint16_t *adj, int32_t k_q12)
{
	uint32_t k = k_q12 < 0 ? 0 : k_q12 > MAIN_RGB_K_MAX ? MAIN_RGB_K_MAX : (uint32_t)k_q12;
	uint32_t prev = 0;

	for (uint32_t v = 0; v < MAIN_RGB_ADJ_N; v++) {
		uint32_t n = MAIN_RGB_MAX - v;
		/* 1023 v (1-x)^2: v n^2 <= 158.6e6, b <= 155040, b k < 2^30 */
		uint32_t b = v * n * n / MAIN_RGB_MAX;
		uint32_t y = v + (b * k + MAIN_RGB_MAX * 2048u) / (MAIN_RGB_MAX * 4096u);

		if (y > MAIN_RGB_MAX)
			y = MAIN_RGB_MAX;
		if (y < prev)
			y = prev;	/* never decreasing */
		adj[v] = (uint16_t)y;
		prev = y;
	}
}
