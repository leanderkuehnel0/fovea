/*
 * main: the tone curve of a look, pure arithmetic (main_curve_px.h). Integer only: Q15 for y, the
 * products stay within 32 bits.
 */
#include "main_curve_px.h"

#define MAIN_CURVE_Q 32768
#define MAIN_CURVE_K_PER_MILLE 30	/* K: 3 % of the full scale per step */

/* 27/4 y (1-y)^2 and 27/4 y^2 (1-y) in Q15 for y = v / full scale */
static void main_curve_bumps(uint32_t v, int32_t *lo, int32_t *hi)
{
	uint32_t y = (v * MAIN_CURVE_Q + MAIN_CURVE_MAX / 2u) / MAIN_CURVE_MAX;	/* <= 2^15 */
	uint32_t n = MAIN_CURVE_Q - y;
	uint32_t yn = y * n >> 15;					/* y (1-y) <= 2^13 */

	*lo = (int32_t)((yn * n >> 15) * 27u / 4u);
	*hi = (int32_t)((yn * y >> 15) * 27u / 4u);
}

void main_curve_adj(uint16_t *adj, int32_t h10, int32_t s10)
{
	int32_t prev = 0;

	for (uint32_t v = 0; v < MAIN_CURVE_ADJ_N; v++) {
		int32_t lo, hi, num, d, y;

		main_curve_bumps(v, &lo, &hi);
		num = h10 * hi - s10 * lo;			/* |num| <= 80 * 2^15 */
		/* num / 2^15 tenths of a step, K per mille of the full scale per step */
		d = num / 32 * (MAIN_CURVE_K_PER_MILLE * (int32_t)MAIN_CURVE_MAX / 10);
		d = d >= 0 ? (d + 512000) / 1024000 : -((-d + 512000) / 1024000);
		y = (int32_t)v + d;
		y = y < 0 ? 0 : y > (int32_t)MAIN_CURVE_MAX ? (int32_t)MAIN_CURVE_MAX : y;
		if (y < prev)
			y = prev;				/* non-decreasing */
		adj[v] = (uint16_t)y;
		prev = y;
	}
}

/*
 * Index i stands for the value i * MAX / 255 (8-bit index of a 10-bit value). Its target y in Q8,
 * the lift's position x where lift(x) = y (linear between entries, past plateaus), and x as a Q6
 * position in the curve: x * 255 / MAX.
 */
void main_curve_in(uint16_t *in, const uint16_t *lift)
{
	uint32_t j = 0;

	for (uint32_t i = 0; i < MAIN_CURVE_N; i++) {
		uint32_t y = (i * MAIN_CURVE_MAX * 256u + (MAIN_CURVE_N - 1u) / 2u) / (MAIN_CURVE_N - 1u);
		uint32_t x;

		while (j < MAIN_CURVE_MAX && lift[j + 1u] * 256u <= y)
			j++;
		if (j >= MAIN_CURVE_MAX || lift[j] * 256u >= y)
			x = j * 256u;
		else
			x = j * 256u + (y - lift[j] * 256u) / (lift[j + 1u] - lift[j]);
		/* x <= 261888: x * 255 < 2^27 */
		in[i] = (uint16_t)((x * (MAIN_CURVE_N - 1u) + MAIN_CURVE_MAX * 2u) /
				   (MAIN_CURVE_MAX * 4u));
	}
}

static int32_t main_curve_at(const uint16_t *stock, uint32_t s)
{
	return stock[s] > MAIN_CURVE_MAX ? (int32_t)MAIN_CURVE_MAX : stock[s];
}

void main_curve_compose(uint16_t *out, const uint16_t *stock, const uint16_t *adj,
			const uint16_t *in)
{
	for (unsigned int i = 0; i < MAIN_CURVE_N; i++) {
		uint32_t p = in ? in[i] : i << MAIN_CURVE_IN_Q;
		uint32_t s = p >> MAIN_CURVE_IN_Q, f = p & ((1u << MAIN_CURVE_IN_Q) - 1u);
		int32_t v;

		if (s >= MAIN_CURVE_N - 1u) {
			s = MAIN_CURVE_N - 1u;
			f = 0;
		}
		v = main_curve_at(stock, s);
		if (f) {
			int32_t d = main_curve_at(stock, s + 1u) - v;

			v += (d * (int32_t)f + (d >= 0 ? 32 : -32)) / 64;
		}
		v = v < 0 ? 0 : v > (int32_t)MAIN_CURVE_MAX ? (int32_t)MAIN_CURVE_MAX : v;
		out[i] = adj[v];
	}
}
