/*
 * main: the film look's arithmetic (main_film_px.h). Products are rounded half up in Q12
 * ((x + 2048) >> 12, an arithmetic shift on this target), so a factor of exactly 1.0 or a
 * permutation passes values through unchanged.
 */
#include "main_film_px.h"

static int32_t main_film_px_abs(int32_t v)
{
	return v < 0 ? -v : v;
}

static int32_t main_film_px_q12(int64_t acc)
{
	return (int32_t)((acc + MAIN_FILM_ONE / 2) >> 12);
}

int32_t main_film_px_pct_of(int32_t a, int32_t pct)
{
	int32_t p = a * pct;

	return p >= 0 ? (p + 50) / 100 : -((-p + 50) / 100);
}

/* The first entry of the row with the largest magnitude. */
static unsigned int main_film_px_big(const int32_t *row)
{
	unsigned int big = 0;

	for (unsigned int c = 1; c < 3; c++)
		if (main_film_px_abs(row[c]) > main_film_px_abs(row[big]))
			big = c;
	return big;
}

void main_film_px_blend(int32_t *f, const int16_t *l, int32_t pct)
{
	pct = pct < 0 ? 0 : pct > 100 ? 100 : pct;
	for (unsigned int r = 0; r < 3; r++) {
		int32_t sum = 0, want = 0;

		for (unsigned int c = 0; c < 3; c++) {
			int32_t eye = r == c ? MAIN_FILM_ONE : 0;

			f[3 * r + c] = eye + main_film_px_pct_of(l[3 * r + c] - eye, pct);
			sum += f[3 * r + c];
			want += l[3 * r + c];
		}
		f[3 * r + main_film_px_big(f + 3 * r)] += want - sum;
	}
}

int32_t main_film_px_gain(int32_t t10, int32_t step_q12)
{
	int32_t p = step_q12 * t10;

	return MAIN_FILM_ONE + (p >= 0 ? (p + 5) / 10 : -((-p + 5) / 10));
}

void main_film_px_look(int32_t *out, const int32_t *f, const int32_t *g, bool swap)
{
	const int32_t d[3] = { g[0], MAIN_FILM_ONE, g[1] };

	for (unsigned int r = 0; r < 3; r++) {
		unsigned int from = swap && r != 1 ? 2 - r : r;

		for (unsigned int c = 0; c < 3; c++)
			out[3 * r + c] = main_film_px_q12((int64_t)f[3 * from + c] * d[c]);
	}
}

bool main_film_px_identity(const int32_t *l)
{
	for (unsigned int i = 0; i < MAIN_FILM_MAT_N; i++)
		if (l[i] != (i % 4 == 0 ? MAIN_FILM_ONE : 0))
			return false;
	return true;
}

static int16_t main_film_px_s16(int32_t v)
{
	return (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v);
}

void main_film_px_apply(int16_t *out, const int32_t *l, const int16_t *b)
{
	int32_t bsum[3], row[3];

	for (unsigned int k = 0; k < 3; k++)
		bsum[k] = b[3 * k] + b[3 * k + 1] + b[3 * k + 2];
	for (unsigned int r = 0; r < 3; r++) {
		int64_t want = 0;
		int32_t got = 0;

		for (unsigned int k = 0; k < 3; k++)
			want += (int64_t)l[3 * r + k] * bsum[k];
		for (unsigned int c = 0; c < 3; c++) {
			int64_t acc = 0;

			for (unsigned int k = 0; k < 3; k++)
				acc += (int64_t)l[3 * r + k] * b[3 * k + c];
			row[c] = main_film_px_q12(acc);
			got += row[c];
		}
		row[main_film_px_big(row)] += main_film_px_q12(want) - got;
		for (unsigned int c = 0; c < 3; c++)
			out[3 * r + c] = main_film_px_s16(row[c]);
	}
}
