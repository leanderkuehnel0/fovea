/* The main plugin's fitted-look maps (sdk/projects/main/main_rgb_px.c: main_rgb_map and the map
   step of main_rgb_pack) in the GDB simulator, with ../hooks/sim_start.S. plugin_main sets
   sim_exit_code to the failure bit mask (0 = pass):
     1   the identity map (point i = 16 i, the last 1023) gives every 10-bit value back
     2   exact at the points, linear between them (rounded): a map 2x + 10 hits 2v + 10 at
         v = 16 i and the midpoints
     4   a rising map gives a rising result; the result stays within 0..1023 for values over
         10 bits and maps at the full scale; v over 10 bits reads as 1023
     8   pack with maps: each field is its channel's map of the camera's value, after the lift
         and the toning; channels with a NULL map pass unchanged
     16  a lifted-black map (point 0 at 120) gives 120 for black: black is lifted, not kept, and
         full scale reaches the last point exactly */
#include <stdint.h>
#include "../../../sdk/projects/main/main_rgb_px.h"

uint32_t sim_exit_code = 99;

static uint16_t t_id[MAIN_RGB_MAP_N], t_lin[MAIN_RGB_MAP_N], t_lift[MAIN_RGB_MAP_N];
static uint16_t t_sq[MAIN_RGB_MAP_N], t_top[MAIN_RGB_MAP_N];
static uint16_t t_c[MAIN_RGB_FIELDS][MAIN_RGB_N];
static uint16_t t_chrome[MAIN_RGB_ADJ_N];
static uint32_t t_out[MAIN_RGB_N];

static uint32_t t_field(uint32_t w, unsigned int k)
{
	return w >> (10u * k) & MAIN_RGB_MAX;
}

void plugin_main(uint32_t load_base, uint32_t image_size)
{
	int fail = 0;

	(void)load_base;
	(void)image_size;
	for (uint32_t i = 0; i < MAIN_RGB_MAP_N; i++) {
		uint32_t x = 16u * i > MAIN_RGB_MAX ? MAIN_RGB_MAX : 16u * i;

		t_id[i] = (uint16_t)x;
		t_lin[i] = (uint16_t)(2u * 16u * i + 10u);	/* above 10 bits past the middle */
		t_lift[i] = (uint16_t)(120u + x * (MAIN_RGB_MAX - 120u) / MAIN_RGB_MAX);
		t_sq[i] = (uint16_t)(x * x / MAIN_RGB_MAX);
		t_top[i] = MAIN_RGB_MAX;
	}

	for (uint32_t v = 0; v <= MAIN_RGB_MAX; v++)
		if (main_rgb_map(t_id, v) != v)
			fail |= 1;

	for (uint32_t i = 0; i < 31u; i++) {
		uint32_t v = 16u * i;

		if (main_rgb_map(t_lin, v) != 2u * v + 10u || main_rgb_map(t_lin, v + 8u) != 2u * v + 26u)
			fail |= 2;
	}

	{
		uint32_t prev = 0;

		for (uint32_t v = 0; v <= MAIN_RGB_MAX; v++) {
			uint32_t y = main_rgb_map(t_sq, v);

			if (y < prev || y > MAIN_RGB_MAX)
				fail |= 4;
			prev = y;
			if (main_rgb_map(t_lin, v) > MAIN_RGB_MAX || main_rgb_map(t_top, v) != MAIN_RGB_MAX)
				fail |= 4;
		}
		if (main_rgb_map(t_sq, 0x7FFF) != main_rgb_map(t_sq, MAIN_RGB_MAX))
			fail |= 4;
	}

	{
		struct main_rgb_adj a = { .lift = t_chrome, .shadow = { 20, 0, 0 },
					  .map = { t_sq, 0, t_lift } };

		main_rgb_chrome(t_chrome, 2048);
		for (unsigned int i = 0; i < MAIN_RGB_N; i++) {
			t_c[0][i] = (uint16_t)(i * 4u);
			t_c[1][i] = (uint16_t)(MAIN_RGB_MAX - i * 4u);
			t_c[2][i] = (uint16_t)(i < 128 ? 8u * i : MAIN_RGB_MAX);
		}
		main_rgb_pack(t_out, t_c[0], t_c[1], t_c[2], &a, 0);
		for (unsigned int i = 0; i < MAIN_RGB_N; i++)
			if (t_field(t_out[i], 0) != main_rgb_map(t_sq, main_rgb_toned(t_chrome[t_c[0][i]], 20, 0)) ||
			    t_field(t_out[i], 1) != t_chrome[t_c[1][i]] ||
			    t_field(t_out[i], 2) != main_rgb_map(t_lift, t_chrome[t_c[2][i]]) || t_out[i] >> 30)
				fail |= 8;
	}

	if (main_rgb_map(t_lift, 0) != 120u || main_rgb_map(t_lift, MAIN_RGB_MAX) != MAIN_RGB_MAX)
		fail |= 16;

	sim_exit_code = (uint32_t)fail;
}
