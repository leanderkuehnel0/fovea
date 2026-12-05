/*
 * main: the film look's arithmetic (main_film.c, main_rbswap*.c), free of options, logging and the
 * body, so that the simulator test (tests/sim/main/test_main_film_px.c) runs it alone. A look is a
 * 3 x 3 matrix, row major, in Q12 (MAIN_FILM_ONE = 1.0).
 */
#ifndef _MAIN_FILM_PX_H
#define _MAIN_FILM_PX_H

#include <stdbool.h>
#include <stdint.h>

#define MAIN_FILM_ONE 4096
#define MAIN_FILM_MAT_N 9u

/* a * pct / 100, rounded half away from zero */
int32_t main_film_px_pct_of(int32_t a, int32_t pct);

/*
 * f = I + pct (l - I) / 100 (pct 0..100): the look l at a strength. Each row keeps its sum in l
 * (the generated looks: 1.0), the blend's rounding going into the row's largest entry.
 */
void main_film_px_blend(int32_t *f, const int16_t *l, int32_t pct);

/* Q12 gain of a tint of t10 tenths of a step, step_q12 per step, rounded half away from zero. */
int32_t main_film_px_gain(int32_t t10, int32_t step_q12);

/*
 * out = P x F x D, Q12: F the film matrix, D = diag(g[0], 1, g[1]) the tint on the camera's colour
 * before the look, P rows 0 and 2 exchanged when swap (the R/B swap). Rounded per product; P alone
 * (F = D = I) is exact.
 */
void main_film_px_look(int32_t *out, const int32_t *f, const int32_t *g, bool swap);

/* True for the identity matrix (no change to any base). */
bool main_film_px_identity(const int32_t *l);

/*
 * out = L x b: the Q12 look on a matrix of any fixed-point scale (the colour-matrix bases: Q8),
 * rounded, clamped to s16. Each row's sum is round(L x the row sums of b), the rounding error going
 * into the row's largest entry, so a look whose rows sum to 1.0 keeps white where b had it, and
 * identical rows of L (mono looks) give identical rows. A permutation L gives b's rows exactly.
 */
void main_film_px_apply(int16_t *out, const int32_t *l, const int16_t *b);

#endif
