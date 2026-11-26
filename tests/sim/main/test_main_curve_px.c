/* The main plugin's look tone curve (sdk/projects/main/main_curve_px.c) in the GDB simulator, with
   ../hooks/sim_start.S. plugin_main sets sim_exit_code to the failure bit mask (0 = pass):
     1   Highlight 0 and Shadow 0 give the identity
     2   Shadow +1 lowers y = 1/3 of the full scale by 3 % (31 of 1023), Highlight +1 raises 2/3 by
         as much; Shadow -1 and Highlight -1 the other way; the far bump moves little
     4   0 and full scale stay put, the result never decreases, at the extremes (-40, +40) too
     8   compose: out[i] = adj[stock[i]], a value above full scale clamps
     16  tenths: Highlight +0.5 moves 2/3 by half of +1
     32  input map: the identity lift gives in[i] = i << 6, and composing through it equals
         composing without one
     64  input map of a lift: composing a straight curve through it gives the lift's inverse,
         lift[out[i]] within 2 of index i's value; 0 and full scale stay */
#include <stdint.h>
#include "../../../sdk/projects/main/main_curve_px.h"

uint32_t sim_exit_code = 99;

static uint16_t t_adj[MAIN_CURVE_ADJ_N];
static uint16_t t_stock[MAIN_CURVE_N], t_out[MAIN_CURVE_N], t_out2[MAIN_CURVE_N];
static uint16_t t_lift[MAIN_CURVE_ADJ_N], t_ident[MAIN_CURVE_ADJ_N], t_in[MAIN_CURVE_N];

static int t_near(int32_t a, int32_t b, int32_t tol)
{
	return a - b <= tol && b - a <= tol;
}

static int t_sane(void)
{
	if (t_adj[0] != 0 || t_adj[MAIN_CURVE_MAX] != MAIN_CURVE_MAX)
		return 0;
	for (unsigned int v = 1; v < MAIN_CURVE_ADJ_N; v++)
		if (t_adj[v] < t_adj[v - 1] || t_adj[v] > MAIN_CURVE_MAX)
			return 0;
	return 1;
}

void plugin_main(uint32_t load_base, uint32_t image_size)
{
	int fail = 0;

	(void)load_base;
	(void)image_size;

	main_curve_adj(t_adj, 0, 0);
	for (unsigned int v = 0; v < MAIN_CURVE_ADJ_N; v++)
		if (t_adj[v] != v)
			fail |= 1;

	main_curve_adj(t_adj, 0, 10);
	if (!t_near(t_adj[341], 341 - 31, 1) || !t_near(t_adj[682], 682, 16))
		fail |= 2;
	main_curve_adj(t_adj, 0, -10);
	if (!t_near(t_adj[341], 341 + 31, 1))
		fail |= 2;
	main_curve_adj(t_adj, 10, 0);
	if (!t_near(t_adj[682], 682 + 31, 1) || !t_near(t_adj[341], 341, 16))
		fail |= 2;
	main_curve_adj(t_adj, -10, 0);
	if (!t_near(t_adj[682], 682 - 31, 1))
		fail |= 2;

	for (int h = -40; h <= 40; h += 20)
		for (int s = -40; s <= 40; s += 20) {
			main_curve_adj(t_adj, h, s);
			if (!t_sane())
				fail |= 4;
		}

	main_curve_adj(t_adj, -10, 10);
	for (unsigned int i = 0; i < MAIN_CURVE_N; i++)
		t_stock[i] = (uint16_t)(i * MAIN_CURVE_MAX / (MAIN_CURVE_N - 1u));
	t_stock[7] = 0x7FFF;
	main_curve_compose(t_out, t_stock, t_adj, 0);
	for (unsigned int i = 0; i < MAIN_CURVE_N; i++) {
		uint16_t want = i == 7 ? t_adj[MAIN_CURVE_MAX] : t_adj[t_stock[i]];

		if (t_out[i] != want)
			fail |= 8;
	}

	main_curve_adj(t_adj, 5, 0);
	if (!t_near(t_adj[682], 682 + 15, 1))
		fail |= 16;

	for (unsigned int v = 0; v < MAIN_CURVE_ADJ_N; v++)
		t_ident[v] = (uint16_t)v;
	main_curve_in(t_in, t_ident);
	for (unsigned int i = 0; i < MAIN_CURVE_N; i++)
		if (t_in[i] != i << MAIN_CURVE_IN_Q)
			fail |= 32;
	t_stock[7] = 0x7FFF;
	main_curve_compose(t_out, t_stock, t_adj, 0);
	main_curve_compose(t_out2, t_stock, t_adj, t_in);
	for (unsigned int i = 0; i < MAIN_CURVE_N; i++)
		if (t_out[i] != t_out2[i])
			fail |= 32;

	/* a lift of up to +128 in the middle, slope 1.5 at black and 0.5 at white */
	for (unsigned int v = 0; v < MAIN_CURVE_ADJ_N; v++)
		t_lift[v] = (uint16_t)(v + v * (MAIN_CURVE_MAX - v) / (2u * MAIN_CURVE_MAX));
	for (unsigned int i = 0; i < MAIN_CURVE_N; i++)
		t_stock[i] = (uint16_t)((i * MAIN_CURVE_MAX + 127u) / (MAIN_CURVE_N - 1u));
	main_curve_in(t_in, t_lift);
	main_curve_compose(t_out, t_stock, t_ident, t_in);
	for (unsigned int i = 0; i < MAIN_CURVE_N; i++)
		if (!t_near(t_lift[t_out[i]], (int32_t)t_stock[i], 2))
			fail |= 64;
	if (t_out[0] != 0 || t_out[MAIN_CURVE_N - 1] != MAIN_CURVE_MAX)
		fail |= 64;

	sim_exit_code = (uint32_t)fail;
}
