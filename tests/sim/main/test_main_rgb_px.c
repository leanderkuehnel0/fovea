/* The main plugin's RGB curves (sdk/projects/main/main_rgb_px.c) in the GDB simulator, with the
   brightness curve's input map (main_curve_px.c) and ../hooks/sim_start.S. plugin_main sets
   sim_exit_code to the failure bit mask (0 = pass):
     1   no adjustment: entry i = t2[i] << 20 | t1[i] << 10 | t0[i], as the firmware packs it
         (0x6E7659A2), bits 30-31 clear
     2   bit k of invert inverts field k alone (0x3FF - v), the other fields unchanged
     4   all three fields inverted at once
     8   values above 10 bits are masked as the firmware masks them (0x7FFF -> 0x3FF, 0x400 -> 0),
         also before an inversion
     16  Color Chrome lift: k 0 is the identity, k < 0 too; k 0.5: 0 and full scale stay, never
         decreasing, never below v, +k x (1-x)^2 at 1/3 (+76), slope near 1 at white; k above
         the maximum clamps to it
     32  pack through a lift: every field is lift[v]; equal channels stay equal
     64  end to end with a straight brightness curve read through main_curve_in: greys come out
         within 2 of their value, a saturated red and a deep blue at least 5 % / 3 % darker,
         and darker than without the lift
     128 toning: 0, 0 is the identity; black and white stay; +20 per mille in the shadows adds 20
         at 1/3, -20 in the highlights takes 20 at 2/3; beyond +-100 clamps; never decreasing at
         +-100; pack tones each channel on its own, after the lift */
#include <stdint.h>
#include "../../../sdk/projects/main/main_curve_px.h"
#include "../../../sdk/projects/main/main_rgb_px.h"

uint32_t sim_exit_code = 99;

static uint16_t t_c[MAIN_RGB_FIELDS][MAIN_RGB_N];
static uint32_t t_out[MAIN_RGB_N];
static uint16_t t_lift[MAIN_RGB_ADJ_N], t_lift2[MAIN_RGB_ADJ_N], t_lift3[MAIN_RGB_ADJ_N];
static uint16_t t_ident[MAIN_RGB_ADJ_N];
static uint16_t t_in[MAIN_CURVE_N], t_y[MAIN_CURVE_N], t_stock[MAIN_CURVE_N];

static uint32_t t_field(uint32_t w, unsigned int k)
{
	return w >> (10u * k) & MAIN_RGB_MAX;
}

static void t_pack(const uint16_t *lift, uint32_t invert)
{
	struct main_rgb_adj a = { .lift = lift };

	main_rgb_pack(t_out, t_c[0], t_c[1], t_c[2], lift ? &a : 0, invert);
}

/* every entry: field k is t_c[k][i] masked, inverted where bit k of invert is set */
static int t_check(uint32_t invert)
{
	for (unsigned int i = 0; i < MAIN_RGB_N; i++) {
		if (t_out[i] >> 30)
			return 0;
		for (unsigned int k = 0; k < MAIN_RGB_FIELDS; k++) {
			uint32_t v = t_c[k][i] & MAIN_RGB_MAX;

			if (t_field(t_out[i], k) != (invert >> k & 1u ? MAIN_RGB_MAX - v : v))
				return 0;
		}
	}
	return 1;
}

static int t_near(int32_t a, int32_t b, int32_t tol)
{
	return a - b <= tol && b - a <= tol;
}

/* the brightness curve's output for a 10-bit luminance y: t_y read between entries */
static int32_t t_bright(int32_t y)
{
	int32_t p = y * (int32_t)(MAIN_CURVE_N - 1u) * 64 / (int32_t)MAIN_RGB_MAX;
	int32_t s = p >> 6, f = p & 63;

	if (s >= (int32_t)MAIN_CURVE_N - 1)
		return t_y[MAIN_CURVE_N - 1];
	return t_y[s] + ((t_y[s + 1] - t_y[s]) * f + 32) / 64;
}

/* luminance of a colour (BT.601) after its channels went through lift, then the curve */
static int32_t t_lum(const uint16_t *lift, int32_t r, int32_t g, int32_t b)
{
	return t_bright((299 * lift[r] + 587 * lift[g] + 114 * lift[b] + 500) / 1000);
}

void plugin_main(uint32_t load_base, uint32_t image_size)
{
	int fail = 0;

	(void)load_base;
	(void)image_size;

	/* three different rising curves, as an art filter's */
	for (unsigned int i = 0; i < MAIN_RGB_N; i++) {
		t_c[0][i] = (uint16_t)(i * MAIN_RGB_MAX / (MAIN_RGB_N - 1u));
		t_c[1][i] = (uint16_t)(i * i * MAIN_RGB_MAX / ((MAIN_RGB_N - 1u) * (MAIN_RGB_N - 1u)));
		t_c[2][i] = (uint16_t)(i < 128 ? 3u * i : MAIN_RGB_MAX);
	}

	t_pack(0, 0);
	if (!t_check(0) || t_out[0] != 0 ||
	    t_out[MAIN_RGB_N - 1] != (MAIN_RGB_MAX << 20 | MAIN_RGB_MAX << 10 | MAIN_RGB_MAX) ||
	    t_out[100] != ((uint32_t)t_c[2][100] << 20 | (uint32_t)t_c[1][100] << 10 | t_c[0][100]))
		fail |= 1;

	for (unsigned int k = 0; k < MAIN_RGB_FIELDS; k++) {
		t_pack(0, 1u << k);
		if (!t_check(1u << k) || t_field(t_out[0], k) != MAIN_RGB_MAX ||
		    t_field(t_out[MAIN_RGB_N - 1], k) != 0)
			fail |= 2;
	}

	t_pack(0, 7);
	if (!t_check(7) || t_out[0] != (MAIN_RGB_MAX << 20 | MAIN_RGB_MAX << 10 | MAIN_RGB_MAX))
		fail |= 4;

	t_c[0][5] = 0x7FFF;
	t_c[1][6] = 0x400;
	t_c[2][7] = 0xFFFF;
	t_pack(0, 0);
	if (!t_check(0) || t_field(t_out[5], 0) != MAIN_RGB_MAX || t_field(t_out[6], 1) != 0 ||
	    t_field(t_out[7], 2) != MAIN_RGB_MAX)
		fail |= 8;
	t_pack(0, 2);
	if (!t_check(2) || t_field(t_out[6], 1) != MAIN_RGB_MAX)
		fail |= 8;
	t_c[0][5] = t_c[0][4];
	t_c[1][6] = t_c[1][5];
	t_c[2][7] = t_c[2][6];

	for (unsigned int v = 0; v < MAIN_RGB_ADJ_N; v++)
		t_ident[v] = (uint16_t)v;
	main_rgb_chrome(t_lift, 0);
	main_rgb_chrome(t_lift2, -100);
	for (unsigned int v = 0; v < MAIN_RGB_ADJ_N; v++)
		if (t_lift[v] != v || t_lift2[v] != v)
			fail |= 16;
	main_rgb_chrome(t_lift, 2048);
	if (t_lift[0] != 0 || t_lift[MAIN_RGB_MAX] != MAIN_RGB_MAX || !t_near(t_lift[341], 341 + 76, 1) ||
	    t_lift[MAIN_RGB_MAX - 10] - (MAIN_RGB_MAX - 10) > 1)
		fail |= 16;
	for (unsigned int v = 1; v < MAIN_RGB_ADJ_N; v++)
		if (t_lift[v] < t_lift[v - 1] || t_lift[v] < v)
			fail |= 16;
	main_rgb_chrome(t_lift2, 9000);
	main_rgb_chrome(t_lift3, MAIN_RGB_K_MAX);
	for (unsigned int v = 0; v < MAIN_RGB_ADJ_N; v++)
		if (t_lift2[v] != t_lift3[v])
			fail |= 16;

	t_pack(t_lift, 0);
	for (unsigned int i = 0; i < MAIN_RGB_N; i++)
		for (unsigned int k = 0; k < MAIN_RGB_FIELDS; k++)
			if (t_field(t_out[i], k) != t_lift[t_c[k][i] & MAIN_RGB_MAX])
				fail |= 32;
	for (unsigned int k = 1; k < MAIN_RGB_FIELDS; k++)
		for (unsigned int i = 0; i < MAIN_RGB_N; i++)
			t_c[k][i] = t_c[0][i];
	t_pack(t_lift, 0);
	for (unsigned int i = 0; i < MAIN_RGB_N; i++)
		if (t_field(t_out[i], 1) != t_field(t_out[i], 0) ||
		    t_field(t_out[i], 2) != t_field(t_out[i], 0))
			fail |= 32;

	/* a straight camera curve read through the lift's inverse; without: the straight one */
	for (unsigned int i = 0; i < MAIN_CURVE_N; i++)
		t_stock[i] = (uint16_t)((i * MAIN_RGB_MAX + 127u) / (MAIN_CURVE_N - 1u));
	main_curve_in(t_in, t_lift);
	main_curve_compose(t_y, t_stock, t_ident, t_in);
	for (int32_t v = 0; v <= (int32_t)MAIN_RGB_MAX; v += 31)
		if (!t_near(t_lum(t_lift, v, v, v), v, 2))
			fail |= 64;
	{
		int32_t red = t_lum(t_lift, 870, 150, 120), blue = t_lum(t_lift, 100, 150, 610);
		int32_t red0, blue0;

		main_curve_compose(t_y, t_stock, t_ident, 0);
		red0 = t_lum(t_ident, 870, 150, 120);
		blue0 = t_lum(t_ident, 100, 150, 610);
		if (red * 100 > red0 * 95 || blue * 100 > blue0 * 97)
			fail |= 64;
	}

	for (uint32_t v = 0; v < MAIN_RGB_ADJ_N; v++)
		if (main_rgb_toned(v, 0, 0) != v)
			fail |= 128;
	if (main_rgb_toned(0, 100, -100) || main_rgb_toned(MAIN_RGB_MAX, -100, 100) != MAIN_RGB_MAX ||
	    main_rgb_toned(341, 20, 0) != 361 || main_rgb_toned(682, 0, -20) != 662 ||
	    main_rgb_toned(341, 500, 0) != main_rgb_toned(341, 100, 0) ||
	    main_rgb_toned(682, 0, -500) != main_rgb_toned(682, 0, -100))
		fail |= 128;
	for (int32_t s = -100; s <= 100; s += 200)
		for (int32_t h = -100; h <= 100; h += 200)
			for (uint32_t v = 1; v < MAIN_RGB_ADJ_N; v++)
				if (main_rgb_toned(v, s, h) < main_rgb_toned(v - 1, s, h))
					fail |= 128;
	{
		/* three different camera curves again; R +20 in the shadows, B -20 in the highlights */
		struct main_rgb_adj a = { .lift = t_lift, .shadow = { 20, 0, 0 }, .high = { 0, 0, -20 } };

		for (unsigned int i = 0; i < MAIN_RGB_N; i++) {
			t_c[1][i] = (uint16_t)(i * i * MAIN_RGB_MAX / ((MAIN_RGB_N - 1u) * (MAIN_RGB_N - 1u)));
			t_c[2][i] = (uint16_t)(i < 128 ? 3u * i : MAIN_RGB_MAX);
		}
		main_rgb_pack(t_out, t_c[0], t_c[1], t_c[2], &a, 0);
		for (unsigned int i = 0; i < MAIN_RGB_N; i++)
			if (t_field(t_out[i], 0) != main_rgb_toned(t_lift[t_c[0][i]], 20, 0) ||
			    t_field(t_out[i], 1) != t_lift[t_c[1][i]] ||
			    t_field(t_out[i], 2) != main_rgb_toned(t_lift[t_c[2][i]], 0, -20))
				fail |= 128;
	}

	sim_exit_code = (uint32_t)fail;
}
