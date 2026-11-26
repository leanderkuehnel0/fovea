/*
 * iswatch: the stage plans and the frames they watch for (iswatch_plan.h).
 */
#include "iswatch_plan.h"

/* [N][25][address, little-endian][length][data]: 0x0000 to 0xFF3F2088, sent after every shot;
   0x0002 at its full press */
static const uint8_t isw_shot_end_frame[] = { 0x08, 0x25, 0x88, 0x20, 0x3F, 0xFF, 0x02, 0x00, 0x00 };
static const uint8_t isw_shot_start_frame[] = { 0x08, 0x25, 0x88, 0x20, 0x3F, 0xFF, 0x02, 0x00, 0x02 };

static bool isw_is_frame(const struct isw_frame *f, const uint8_t *b, unsigned int n)
{
	if (f->kind != ISW_TX || f->bad || f->n != n)
		return false;
	for (unsigned int i = 0; i < n; i++)
		if (f->b[i] != b[i])
			return false;
	return true;
}

static const struct isw_step isw_steps_shift[] = {
	{ ISW_TAG_CENTRE1, ISW_SHIFT }, { ISW_TAG_CENTRE1, 0 }, { ISW_TAG_CENTRE1, -ISW_SHIFT },
	{ ISW_TAG_CENTRE1, 0 },		{ ISW_TAG_CENTRE2, ISW_SHIFT }, { ISW_TAG_CENTRE2, 0 },
	{ ISW_TAG_CENTRE2, -ISW_SHIFT }, { ISW_TAG_CENTRE2, 0 },
};

const struct isw_plan isw_plan_shift = {
	.moves = sizeof isw_steps_shift / sizeof isw_steps_shift[0], .shots = 9, .step = isw_steps_shift
};

static const struct isw_step isw_steps_pixel[] = {
	{ ISW_TAG_CENTRE1, ISW_PIXEL1 },
	{ ISW_TAG_CENTRE2, ISW_PIXEL2 },
	{ ISW_TAG_CENTRE1, 0 },
	{ ISW_TAG_CENTRE2, 0 },
};

const struct isw_plan isw_plan_pixel = {
	.moves = sizeof isw_steps_pixel / sizeof isw_steps_pixel[0], .shots = 4, .fire = true,
	.step = isw_steps_pixel
};

#define G1(k) { ISW_TAG_CENTRE1, (k) * ISW_GRID1 }
#define G2(k) { ISW_TAG_CENTRE2, (k) * ISW_GRID2 }
static const struct isw_step isw_steps_pixel16[] = {
	G1(1),	G1(2), G1(-1), G2(1),	/* shots 1..4 at axis 2 = 0, axis 1 = 0, 5, 10, -5 */
	G1(0),	G1(1), G1(2),  G2(2),	/* 5..8 at 3: -5, 0, 5, 10 */
	G1(1),	G1(0), G1(-1), G2(3),	/* 9..12 at 6: 10, 5, 0, -5 */
	G1(2),	G1(1), G1(0),  G2(0),	/* 13..16 at 9: -5, 10, 5, 0; then axis 2 back */
};
#undef G1
#undef G2

const struct isw_plan isw_plan_pixel16 = {
	.moves = sizeof isw_steps_pixel16 / sizeof isw_steps_pixel16[0], .shots = 16, .fire = true,
	.step = isw_steps_pixel16
};

const struct isw_plan isw_plan_burst16 = {
	.moves = sizeof isw_steps_pixel16 / sizeof isw_steps_pixel16[0], .shots = 16, .fire = true,
	.burst = true, .step = isw_steps_pixel16
};

/* rows alternate (0, ISW_GRID2, 0, ...); each row has every column once */
static const struct isw_pair isw_pos_burst8[] = {
	{ 0, 0 },	   { ISW_GRID1, ISW_GRID2 }, { 2 * ISW_GRID1, 0 }, { -ISW_GRID1, ISW_GRID2 },
	{ ISW_GRID1, 0 }, { 0, ISW_GRID2 },	     { -ISW_GRID1, 0 },	   { 2 * ISW_GRID1, ISW_GRID2 },
};

const struct isw_plan isw_plan_burst8 = {
	.moves = sizeof isw_pos_burst8 / sizeof isw_pos_burst8[0],
	.shots = sizeof isw_pos_burst8 / sizeof isw_pos_burst8[0], .fire = true, .burst = true,
	.pos = isw_pos_burst8
};

bool isw_plan_centres(const struct isw_plan *p, unsigned int i, int16_t c1, int16_t c2, int16_t *v1,
		      int16_t *v2)
{
	if (i >= p->moves)
		return false;
	if (p->pos) {
		if (i + 1u < p->shots) {
			*v1 = (int16_t)(c1 + p->pos[i + 1u].o1);
			*v2 = (int16_t)(c2 + p->pos[i + 1u].o2);
		} else {
			*v1 = c1;
			*v2 = c2;
		}
		return true;
	}
	*v1 = c1;
	*v2 = c2;
	for (unsigned int k = 0; k <= i; k++) {
		const struct isw_step *s = &p->step[k];

		if (s->tag == ISW_TAG_CENTRE1)
			*v1 = (int16_t)(c1 + s->offset);
		else
			*v2 = (int16_t)(c2 + s->offset);
	}
	return true;
}

int isw_burst_next(const struct isw_plan *p, unsigned int done, unsigned int cmd)
{
	if (!p->burst || cmd != ISW_CMD_CENTRE || done >= p->moves)
		return -1;
	return (int)done;
}

bool isw_plan_move(const struct isw_plan *p, unsigned int i, int16_t c1, int16_t c2,
		   struct isw_move *m)
{
	const struct isw_step *s;

	if (i >= p->moves || !p->step)
		return false;
	s = &p->step[i];
	m->tag = s->tag;
	m->value = (int16_t)((s->tag == ISW_TAG_CENTRE1 ? c1 : c2) + s->offset);
	return true;
}

bool isw_is_shot_end(const struct isw_frame *f)
{
	return isw_is_frame(f, isw_shot_end_frame, sizeof isw_shot_end_frame);
}

bool isw_is_shot_start(const struct isw_frame *f)
{
	return isw_is_frame(f, isw_shot_start_frame, sizeof isw_shot_start_frame);
}

bool isw_is_cmd(const struct isw_frame *f, unsigned int cmd)
{
	return f->kind == ISW_TX && !f->bad && f->n >= 2u && f->b[1] == cmd;
}
