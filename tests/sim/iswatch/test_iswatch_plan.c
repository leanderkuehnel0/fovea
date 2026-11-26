/* The stage plans' and frame tests (sdk/projects/iswatch/iswatch_plan.c) in the GDB simulator,
   with ../hooks/sim_start.S. plugin_main sets sim_exit_code to the failure bit mask (0 = pass):
     1  the step experiment for centres 51/58: axis 1 +10, back, -10, back, then axis 2 the same;
        none past 8; 9 shots
     2  both plans: every move stays within ISW_SHIFT of the stock centre, and after the last one
        both axes are back at the stock centres
     4  the end-of-shot frame (0x0000 to 0xFF3F2088) and its start-of-shot twin (0x0002) are told
        apart; an RX copy, a bad or a shorter frame are neither
     8  isw_is_cmd: a TX frame's command byte (0x16, the camera's IS power frame 0x1C); not RX, bad
        or a frame without a command
    16  the capture for centres 51/58: shots at (51,58), (57,58), (57,65), (51,65), then axis 2 back;
        4 moves, 4 shots, each move changes one axis; the plugin fires the capture's shots, the
        user the step experiment's
    32  the 16-shot capture for centres 51/58: 16 moves and shots, fired; the shots sit at every
        offset pair of axis 1 {-5, 0, 5, 10} and axis 2 {0, 3, 6, 9} exactly once; each move
        changes one axis
    64  the burst plan: the 16-shot capture's moves, fired, burst; isw_burst_next gives move k only
        for the camera's re-centre (0x05) while moves remain, never for other commands, after the
        last move or for a plan without burst
   128  isw_plan_centres: for the 16-shot grid the same positions as replaying its moves; the retail
        burst's 8 frames sit at every axis 1 {-5, 0, 5, 10} x axis 2 {0, 3} pair once, alternating
        the rows, within ISW_SHIFT, and end at the stock centres; no moves for it from
        isw_plan_move; nothing past the end */
#include <stdint.h>
#include "../../../sdk/projects/iswatch/iswatch_plan.h"

uint32_t sim_exit_code = 99;

/* Runs plan p from the stock centres c1/c2; 0 if every move stays within ISW_SHIFT and both axes
   end at the stock centres. */
static int t_plan_bounds(const struct isw_plan *p, int16_t c1, int16_t c2)
{
	int16_t a1 = c1, a2 = c2;
	struct isw_move m;

	for (unsigned int i = 0; i < p->moves; i++) {
		int16_t c;

		if (!isw_plan_move(p, i, c1, c2, &m))
			return 1;
		c = m.tag == ISW_TAG_CENTRE1 ? c1 : c2;
		if (m.value - c > ISW_SHIFT || c - m.value > ISW_SHIFT)
			return 1;
		if (m.tag == ISW_TAG_CENTRE1)
			a1 = m.value;
		else if (m.tag == ISW_TAG_CENTRE2)
			a2 = m.value;
		else
			return 1;
	}
	return a1 != c1 || a2 != c2;
}

static void t_frame(struct isw_frame *f, unsigned int kind, const uint8_t *b, unsigned int n)
{
	f->t = 0;
	f->kind = (uint8_t)kind;
	f->n = (uint8_t)n;
	f->bad = 0;
	f->rsv = 0;
	for (unsigned int i = 0; i < ISW_BYTES; i++)
		f->b[i] = i < n ? b[i] : 0;
}

void plugin_main(uint32_t load_base, uint32_t image_size)
{
	static const uint8_t want_tag[8] = { 7, 7, 7, 7, 8, 8, 8, 8 };
	static const int16_t want_val[8] = { 61, 51, 41, 51, 68, 58, 48, 58 };
	static const int16_t shot_pos[4][2] = { { 51, 58 }, { 57, 58 }, { 57, 65 }, { 51, 65 } };
	static const uint8_t end[] = { 0x08, 0x25, 0x88, 0x20, 0x3F, 0xFF, 0x02, 0x00, 0x00 };
	static const uint8_t start[] = { 0x08, 0x25, 0x88, 0x20, 0x3F, 0xFF, 0x02, 0x00, 0x02 };
	static const uint8_t correct[] = { 0x01, 0x16 };
	static const uint8_t power_off[] = { 0x02, 0x1C, 0x00 };
	struct isw_move m;
	struct isw_frame f;
	int fail = 0;

	(void)load_base;
	(void)image_size;

	/* 1 */
	if (isw_plan_shift.moves != 8 || isw_plan_shift.shots != 9)
		fail |= 1;
	for (unsigned int i = 0; i < 8; i++)
		if (!isw_plan_move(&isw_plan_shift, i, 51, 58, &m) || m.tag != want_tag[i] ||
		    m.value != want_val[i])
			fail |= 1;
	if (isw_plan_move(&isw_plan_shift, 8, 51, 58, &m) ||
	    isw_plan_move(&isw_plan_shift, 100, 51, 58, &m))
		fail |= 1;

	/* 2 */
	if (t_plan_bounds(&isw_plan_shift, 30, 90) || t_plan_bounds(&isw_plan_shift, 51, 58) ||
	    t_plan_bounds(&isw_plan_pixel, 30, 90) || t_plan_bounds(&isw_plan_pixel, 51, 58) ||
	    t_plan_bounds(&isw_plan_pixel16, 30, 90) || t_plan_bounds(&isw_plan_pixel16, 51, 58))
		fail |= 2;

	/* 32: replay the 16-shot capture; the position before shot k + 1 is the one after move k */
	if (isw_plan_pixel16.moves != 16 || isw_plan_pixel16.shots != 16 || !isw_plan_pixel16.fire)
		fail |= 32;
	{
		int16_t a[2] = { 51, 58 };
		unsigned int seen = 0;	/* bit ((o1 + 5) / 5) * 4 + o2 / 3 per offset pair */

		for (unsigned int k = 0; k < 16; k++) {
			int o1 = a[0] - 51, o2 = a[1] - 58;
			int16_t before[2] = { a[0], a[1] };

			if (o1 < -5 || o1 > 10 || o2 < 0 || o2 > 9 || (o1 + 5) % 5 || o2 % 3)
				fail |= 32;
			else
				seen |= 1u << (((o1 + 5) / 5) * 4 + o2 / 3);
			if (!isw_plan_move(&isw_plan_pixel16, k, 51, 58, &m))
				fail |= 32;
			a[m.tag == ISW_TAG_CENTRE1 ? 0 : 1] = m.value;
			if ((a[0] != before[0]) + (a[1] != before[1]) != 1)
				fail |= 32;
		}
		if (seen != 0xFFFFu || isw_plan_move(&isw_plan_pixel16, 16, 51, 58, &m))
			fail |= 32;
	}

	/* 16: replay the capture; the position before shot k + 1 is the one after move k */
	if (isw_plan_pixel.moves != 4 || isw_plan_pixel.shots != 4 || !isw_plan_pixel.fire ||
	    isw_plan_shift.fire)
		fail |= 16;
	{
		int16_t a[2] = { 51, 58 };

		for (unsigned int k = 0; k < 4; k++) {
			int16_t before[2] = { a[0], a[1] };

			if (a[0] != shot_pos[k][0] || a[1] != shot_pos[k][1])
				fail |= 16;
			if (!isw_plan_move(&isw_plan_pixel, k, 51, 58, &m))
				fail |= 16;
			a[m.tag == ISW_TAG_CENTRE1 ? 0 : 1] = m.value;
			if ((a[0] != before[0]) + (a[1] != before[1]) != 1)
				fail |= 16;
		}
		if (a[0] != 51 || a[1] != 58 || isw_plan_move(&isw_plan_pixel, 4, 51, 58, &m))
			fail |= 16;
	}

	/* 4 */
	t_frame(&f, ISW_TX, end, sizeof end);
	if (!isw_is_shot_end(&f))
		fail |= 4;
	t_frame(&f, ISW_TX, start, sizeof start);
	if (isw_is_shot_end(&f))
		fail |= 4;
	t_frame(&f, ISW_RX, end, sizeof end);
	if (isw_is_shot_end(&f))
		fail |= 4;
	t_frame(&f, ISW_TX, end, sizeof end - 1u);
	if (isw_is_shot_end(&f))
		fail |= 4;
	t_frame(&f, ISW_TX, end, sizeof end);
	f.bad = 1;
	if (isw_is_shot_end(&f))
		fail |= 4;
	t_frame(&f, ISW_TX, start, sizeof start);
	if (!isw_is_shot_start(&f))
		fail |= 4;
	t_frame(&f, ISW_TX, end, sizeof end);
	if (isw_is_shot_start(&f))
		fail |= 4;

	/* 8 */
	t_frame(&f, ISW_TX, correct, sizeof correct);
	if (!isw_is_cmd(&f, ISW_CMD_CORRECT) || isw_is_cmd(&f, ISW_CMD_CENTRE))
		fail |= 8;
	t_frame(&f, ISW_RX, correct, sizeof correct);
	if (isw_is_cmd(&f, ISW_CMD_CORRECT))
		fail |= 8;
	t_frame(&f, ISW_TX, correct, 1);
	if (isw_is_cmd(&f, 0))
		fail |= 8;
	t_frame(&f, ISW_TX, correct, sizeof correct);
	f.bad = 1;
	if (isw_is_cmd(&f, ISW_CMD_CORRECT))
		fail |= 8;
	t_frame(&f, ISW_TX, power_off, sizeof power_off);
	if (!isw_is_cmd(&f, ISW_CMD_POWER) || isw_is_cmd(&f, ISW_CMD_CORRECT) || f.b[2] != 0)
		fail |= 8;

	/* 64 */
	if (isw_plan_burst16.moves != 16 || isw_plan_burst16.shots != 16 || !isw_plan_burst16.fire ||
	    !isw_plan_burst16.burst || isw_plan_pixel16.burst || isw_plan_pixel.burst || isw_plan_shift.burst)
		fail |= 64;
	for (unsigned int k = 0; k < 16; k++) {
		struct isw_move a, b;

		if (!isw_plan_move(&isw_plan_burst16, k, 51, 58, &a) ||
		    !isw_plan_move(&isw_plan_pixel16, k, 51, 58, &b) || a.tag != b.tag || a.value != b.value)
			fail |= 64;
		if (isw_burst_next(&isw_plan_burst16, k, ISW_CMD_CENTRE) != (int)k ||
		    isw_burst_next(&isw_plan_burst16, k, 0x23) != -1 ||
		    isw_burst_next(&isw_plan_burst16, k, 0x24) != -1 ||
		    isw_burst_next(&isw_plan_pixel16, k, ISW_CMD_CENTRE) != -1)
			fail |= 64;
	}
	if (isw_burst_next(&isw_plan_burst16, 16, ISW_CMD_CENTRE) != -1 ||
	    isw_burst_next(&isw_plan_burst16, 100, ISW_CMD_CENTRE) != -1)
		fail |= 64;

	/* 128 */
	{
		int16_t a1 = 51, a2 = 58, v1, v2;
		unsigned int seen = 0;

		for (unsigned int k = 0; k < 16; k++) {
			if (!isw_plan_move(&isw_plan_pixel16, k, 51, 58, &m))
				fail |= 128;
			if (m.tag == ISW_TAG_CENTRE1)
				a1 = m.value;
			else
				a2 = m.value;
			if (!isw_plan_centres(&isw_plan_pixel16, k, 51, 58, &v1, &v2) || v1 != a1 || v2 != a2)
				fail |= 128;
		}
		if (isw_plan_burst8.moves != 8 || isw_plan_burst8.shots != 8 || !isw_plan_burst8.burst ||
		    !isw_plan_burst8.fire || isw_plan_move(&isw_plan_burst8, 0, 51, 58, &m))
			fail |= 128;
		/* frame 1 at the stock centres, frame k + 2 at the centres after move k */
		v1 = 51;
		v2 = 58;
		for (unsigned int k = 0; k <= 8; k++) {
			int o1 = v1 - 51, o2 = v2 - 58;

			if (k < 8) {
				if (o1 < -5 || o1 > 10 || (o1 + 5) % 5 || (o2 != 0 && o2 != ISW_GRID2) ||
				    o1 > ISW_SHIFT || -o1 > ISW_SHIFT || (o2 == ISW_GRID2) != (k % 2 == 1))
					fail |= 128;
				else
					seen |= 1u << (((o1 + 5) / 5) * 2 + (o2 != 0));
			}
			if (k < 8 && !isw_plan_centres(&isw_plan_burst8, k, 51, 58, &v1, &v2))
				fail |= 128;
		}
		if (seen != 0xFFu || v1 != 51 || v2 != 58 || isw_plan_centres(&isw_plan_burst8, 8, 51, 58, &v1, &v2))
			fail |= 128;
		if (isw_burst_next(&isw_plan_burst8, 7, ISW_CMD_CENTRE) != 7 ||
		    isw_burst_next(&isw_plan_burst8, 8, ISW_CMD_CENTRE) != -1)
			fail |= 128;
	}

	sim_exit_code = (uint32_t)fail;
}
