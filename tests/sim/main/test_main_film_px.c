/*
 * The film look's arithmetic (sdk/projects/main/main_film_px.c) with the generated looks
 * (main_film_looks.h) and the E-M10 II's stock colour-matrix bases (Q8, read from the v1.4 image:
 * descriptors 0x600A64DC (0xAA4A, same values as 0xAA6A) and 0x600A650C (0xAA5A)): the strength
 * blend (rows keep their sum at every strength, exact at 100 %, the identity at 0 %, mono looks
 * grey at 100 %), the tint gains and their rounding, L = P x F x D (a permutation exact, the tint
 * on the right columns, the swap on the right rows), the identity test, and L x B on the stock bases
 * (row sums, mono rows identical, a permutation exact, the identity exact, hand-computed entries).
 * plugin_main sets sim_exit_code to 0 or the number of the first failed check.
 */
#include <fovea.h>

#include "../../../sdk/projects/main/main_film_px.h"
#include "../../../sdk/projects/main/main_film_looks.h"

#define CHECK(n, cond)					\
	do {						\
		if (!(cond) && !sim_fail)		\
			sim_fail = (n);			\
	} while (0)

uint32_t sim_exit_code = 99;
static uint32_t sim_fail;

static const int16_t sim_base_srgb[9] = { 262, 27, -32, -6, 245, 17, 1, 1, 254 };
static const int16_t sim_base_adobe[9] = { 254, 24, -22, -6, 244, 18, 3, -9, 262 };
static const int32_t sim_eye[9] = { 4096, 0, 0, 0, 4096, 0, 0, 0, 4096 };
static const int32_t sim_swap[9] = { 0, 0, 4096, 0, 4096, 0, 4096, 0, 0 };
static const int32_t sim_one[2] = { 4096, 4096 };

static int32_t sim_q12(int64_t v)
{
	return (int32_t)((v + 2048) >> 12);
}

/* Index of the look with settings-file name id; 0 (Off) if there is none. */
static unsigned int sim_look_id(const char *id)
{
	for (unsigned int i = 0; i < MAIN_FILM_N; i++) {
		const char *a = main_film_ids[i], *b = id;

		while (*a && *a == *b) {
			a++;
			b++;
		}
		if (*a == *b)
			return i;
	}
	return 0;
}

static bool sim_rows_same(const int32_t *m)
{
	for (unsigned int c = 0; c < 3; c++)
		if (m[c] != m[3 + c] || m[c] != m[6 + c])
			return false;
	return true;
}

static void sim_pct(void)
{
	CHECK(1, main_film_px_pct_of(5, 50) == 3 && main_film_px_pct_of(-5, 50) == -3);
	CHECK(2, main_film_px_pct_of(7, 0) == 0 && main_film_px_pct_of(-813, 100) == -813);
	CHECK(3, main_film_px_gain(0, 82) == 4096 && main_film_px_gain(10, 82) == 4178);
	CHECK(4, main_film_px_gain(-40, 82) == 3768 && main_film_px_gain(5, 82) == 4137);
	CHECK(5, main_film_px_gain(-5, 82) == 4055);
}

/* Every look at every strength step: row sums, the ends of the blend. */
static void sim_blend(void)
{
	int32_t f[9];

	for (unsigned int id = 0; id < MAIN_FILM_N; id++) {
		const int16_t *l = main_film_mat[id];

		for (int32_t pct = 0; pct <= 100; pct += 10) {
			main_film_px_blend(f, l, pct);
			for (unsigned int r = 0; r < 3; r++)
				CHECK(10, f[3 * r] + f[3 * r + 1] + f[3 * r + 2] ==
					  l[3 * r] + l[3 * r + 1] + l[3 * r + 2]);
			if (pct == 0)
				CHECK(11, main_film_px_identity(f));
		}
		main_film_px_blend(f, l, 100);
		for (unsigned int i = 0; i < 9; i++)
			CHECK(12, f[i] == l[i]);
		CHECK(13, main_film_px_identity(f) == (id == 0));
	}
	/* Tri-X 400 at full strength: grey rows (found by its id: the table grows) */
	main_film_px_blend(f, main_film_mat[sim_look_id("TriX")], 100);
	CHECK(14, sim_rows_same(f));
	/* Portra 400 at 50 %: row 0 {3543, 1366, -813} -> 3819 + 1, 683, -407 */
	main_film_px_blend(f, main_film_mat[1], 50);
	CHECK(15, f[0] == 3820 && f[1] == 683 && f[2] == -407);
	/* out of range strengths clamp */
	main_film_px_blend(f, main_film_mat[1], 150);
	CHECK(16, f[0] == 3543);
	main_film_px_blend(f, main_film_mat[1], -5);
	CHECK(17, main_film_px_identity(f));
}

static void sim_look(void)
{
	const int32_t g[2] = { 4178, 3768 };
	int32_t l[9], f[9];

	main_film_px_look(l, sim_eye, sim_one, false);
	CHECK(20, main_film_px_identity(l));
	main_film_px_look(l, sim_eye, sim_one, true);
	for (unsigned int i = 0; i < 9; i++)
		CHECK(21, l[i] == sim_swap[i]);
	CHECK(22, !main_film_px_identity(l));
	/* D alone: the diagonal; with the swap its R gain lands in row 2, B's in row 0 */
	main_film_px_look(l, sim_eye, g, false);
	CHECK(23, l[0] == 4178 && l[4] == 4096 && l[8] == 3768 && l[1] == 0 && l[6] == 0);
	main_film_px_look(l, sim_eye, g, true);
	CHECK(24, l[2] == 3768 && l[4] == 4096 && l[6] == 4178 && l[0] == 0 && l[8] == 0);
	/* F x D: columns scaled. Portra 400 row 0 {3543, 1366, -813} -> 3614, 1366, -748 */
	main_film_px_blend(f, main_film_mat[1], 100);
	main_film_px_look(l, f, g, false);
	CHECK(25, l[0] == 3614 && l[1] == 1366 && l[2] == -748);
	for (unsigned int r = 0; r < 3; r++)
		for (unsigned int c = 0; c < 3; c++)
			CHECK(26, l[3 * r + c] == sim_q12((int64_t)f[3 * r + c] *
							   (c == 0 ? 4178 : c == 2 ? 3768 : 4096)));
	/* F with the swap and no tint: F's rows exchanged exactly */
	main_film_px_look(l, f, sim_one, true);
	for (unsigned int c = 0; c < 3; c++)
		CHECK(27, l[c] == f[6 + c] && l[3 + c] == f[3 + c] && l[6 + c] == f[c]);
}

static void sim_apply_base(const int16_t *b)
{
	int16_t out[9];
	int32_t f[9], bsum[3];

	for (unsigned int k = 0; k < 3; k++)
		bsum[k] = b[3 * k] + b[3 * k + 1] + b[3 * k + 2];
	main_film_px_apply(out, sim_eye, b);
	for (unsigned int i = 0; i < 9; i++)
		CHECK(30, out[i] == b[i]);
	main_film_px_apply(out, sim_swap, b);
	for (unsigned int c = 0; c < 3; c++)
		CHECK(31, out[c] == b[6 + c] && out[3 + c] == b[3 + c] && out[6 + c] == b[c]);
	for (unsigned int id = 0; id < MAIN_FILM_N; id++) {
		main_film_px_blend(f, main_film_mat[id], 100);
		main_film_px_apply(out, f, b);
		for (unsigned int r = 0; r < 3; r++) {
			int64_t want = 0;

			for (unsigned int k = 0; k < 3; k++)
				want += (int64_t)f[3 * r + k] * bsum[k];
			CHECK(32, out[3 * r] + out[3 * r + 1] + out[3 * r + 2] == sim_q12(want));
			for (unsigned int c = 0; c < 3; c++)
				CHECK(33, out[3 * r + c] > -1024 && out[3 * r + c] < 1024);
		}
		if (sim_rows_same(f))
			for (unsigned int c = 0; c < 3; c++)
				CHECK(34, out[c] == out[3 + c] && out[c] == out[6 + c]);
	}
}

static void sim_apply(void)
{
	int16_t out[9];
	int32_t f[9];

	sim_apply_base(sim_base_srgb);
	sim_apply_base(sim_base_adobe);
	/* Portra 400 row 0 {3543, 1366, -813} on the sRGB base's columns {262, -6, 1}, {27, 245, 1},
	   {-32, 17, 254}: 919257, 429518, -296656 / 4096 = 224.4, 104.9, -72.4 -> 224, 105, -72; sum
	   257 = round((3543 x 257 + 1366 x 256 - 813 x 256) / 4096 = 256.9): nothing to correct */
	main_film_px_blend(f, main_film_mat[1], 100);
	main_film_px_apply(out, f, sim_base_srgb);
	CHECK(40, out[0] == 224 && out[1] == 105 && out[2] == -72);
	CHECK(41, out[0] + out[1] + out[2] == 257);
	/* Tri-X 400 row {1475, 2211, 410}, column 0 {262, -6, 1}: 386450 - 13266 + 410 = 373594
	   -> 91.2 -> 91; the rows sum to round((1475 x 257 + 2211 x 256 + 410 x 256) / 4096) = 256 */
	main_film_px_blend(f, main_film_mat[sim_look_id("TriX")], 100);
	main_film_px_apply(out, f, sim_base_srgb);
	CHECK(42, out[0] == 91 && out[0] + out[1] + out[2] == 256);
}

void plugin_main(uint32_t load_base, uint32_t image_size)
{
	(void)load_base;
	(void)image_size;
	sim_pct();
	sim_blend();
	sim_look();
	sim_apply();
	sim_exit_code = sim_fail;
}
