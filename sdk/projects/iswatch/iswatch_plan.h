/*
 * iswatch: the stage plans (the step-size experiment, the 4-shot pixel-shift capture) and the
 * frames they watch for (iswatch_plan.c). Pure code, simulator-tested
 * (tests/sim/iswatch/test_iswatch_plan.c).
 */
#ifndef ISWATCH_PLAN_H
#define ISWATCH_PLAN_H

#include <stdbool.h>
#include <stdint.h>
#include "iswatch_cap.h"

#define ISW_SHIFT 10		/* the step experiment's offset, and the largest of any plan: inside
				   the -18..+20 the camera's own correction used */
#define ISW_SETTLE 10		/* the start goes this far below both centres first, then up to them */
#define ISW_PIXEL1 6		/* capture offsets: one step is about 0.91 px on axis 1 and 0.93 px */
#define ISW_PIXEL2 7		/* on axis 2 (ibis.md 7.3), so 5.5 and 6.5 px: half a pixel each */
#define ISW_GRID1 5		/* the 16-shot grid: axis 1 at -5, 0, 5, 10 steps; at 0.92..0.95 px per
				   step phases about 0.3, 0, 0.7, 0.35 (3 steps kept landing near whole
				   pixels, ibis.md 7.8) */
#define ISW_GRID2 3		/* axis 2 at 0, 3, 6, 9 steps: about 2.35 px per 3 steps (7.8) */
#define ISW_TAG_CENTRE1 0x07u	/* centre of axis 1 in steps from home */
#define ISW_TAG_CENTRE2 0x08u
#define ISW_CMD_CENTRE 0x05u	/* move both axes to their centres (one-sided approach) */
#define ISW_CMD_CORRECT 0x16u	/* start correction: IS is on */
#define ISW_CMD_POWER 0x1Cu	/* IS power bit [2][1C][on]: 01 when IS is turned on, 00 off */

/* One move of a plan: centre tag = the stock centre + offset. */
struct isw_step {
	uint8_t tag;
	int8_t offset;
};

/* One frame's position as offsets from the stock centres (plans given by positions). */
struct isw_pair {
	int8_t o1, o2;
};

/* moves: one after each shot, the last puts the stock centres back. shots: the shots to take
   (moves + 1 when the last shot only checks the restore). fire: the plugin takes the shots itself
   (shutter key injection), else the user does. burst: one held press with IS on; move k is set
   just before the camera's own re-centre after frame k + 1 (isw_burst_next), so the camera moves
   the stage between the frames itself. */
struct isw_plan {
	unsigned int moves;
	unsigned int shots;
	bool fire;
	bool burst;
	const struct isw_step *step;	/* one axis per move, or NULL with pos */
	const struct isw_pair *pos;	/* the shots' positions (frame 1 at 0, 0): any move */
};

/* The step experiment: axis 1 +ISW_SHIFT, back, -ISW_SHIFT, back, then axis 2 the same; 9 shots
   by the user, the last optional. */
extern const struct isw_plan isw_plan_shift;

/* The 4-shot capture: offsets (0,0), (+ISW_PIXEL1,0), (+ISW_PIXEL1,+ISW_PIXEL2), (0,+ISW_PIXEL2),
   one axis per move, then axis 2 back: 4 shots, fired by the plugin. */
extern const struct isw_plan isw_plan_pixel;

/* The 16-shot capture: every pair of axis 1 at -1, 0, 1, 2 x ISW_GRID1 and axis 2 at 0, 1, 2, 3 x
   ISW_GRID2, one axis per move, starting and ending at axis 1 = 0 (row by row: axis 1 0, 5, 10, -5
   at axis 2 = 0; -5, 0, 5, 10 at 3; 10, 5, 0, -5 at 6; -5, 10, 5, 0 at 9), then axis 2 back: 16
   shots, fired by the plugin. */
extern const struct isw_plan isw_plan_pixel16;

/* The same 16 offsets in one burst (IS on, sequential drive). */
extern const struct isw_plan isw_plan_burst16;

/* The retail burst: 8 frames (the camera's RAW buffer), axis 1 at 0, 5, 10, -5 steps on two rows
   of axis 2 (0 and ISW_GRID2) taken alternately, so both rows get early and late frames. */
extern const struct isw_plan isw_plan_burst8;

/* A move: set the centre tag to value, then ISW_CMD_CENTRE. */
struct isw_move {
	uint8_t tag;
	int16_t value;
};

/* Move i of step plan p for the stock centres c1, c2; false past the end or for a plan given by
   positions. */
bool isw_plan_move(const struct isw_plan *p, unsigned int i, int16_t c1, int16_t c2,
		   struct isw_move *m);

/* Both centres after move i of plan p (step or position plan): v1, v2 in steps from home; after
   the last move the stock centres. false past the end. */
bool isw_plan_centres(const struct isw_plan *p, unsigned int i, int16_t c1, int16_t c2, int16_t *v1,
		      int16_t *v2);

/* During a burst of plan p with done moves applied: the move to set before a bc_command of cmd, or
   -1. Only the camera's re-centre (ISW_CMD_CENTRE) gets one, and only while moves remain. */
int isw_burst_next(const struct isw_plan *p, unsigned int done, unsigned int cmd);

/* true for the camera's end-of-shot frame: the memory write (0x25) of 0x0000 to 0xFF3F2088. */
bool isw_is_shot_end(const struct isw_frame *f);

/* true for its start-of-shot twin, sent at the full press: 0x0002 to 0xFF3F2088. */
bool isw_is_shot_start(const struct isw_frame *f);

/* true for a frame to the MCU with command cmd. */
bool isw_is_cmd(const struct isw_frame *f, unsigned int cmd);

#endif
