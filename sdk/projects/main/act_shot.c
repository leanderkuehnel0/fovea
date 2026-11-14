/*
 * main: the "screenshot" Fn action, the shot library (sdk/docs/shot.md) in live view and the menu,
 * where the live view keeps running behind it. The release of a short Fn takes the snapshot; each
 * later tick writes a strip.
 */
#include "main.h"
#include <shot.h>

static bool act_shot_claim(void)
{
	return fovea_gui_live_view() || fovea_gui_menu();
}

static int act_shot_start(uint32_t press_us)
{
	(void)press_us;
	return fovea_shot_start() ? 0 : -1;
}

const struct main_fn_act act_shot = {
	.name = "screenshot",
	.log = &fovea_shot_log,
	.claim = act_shot_claim,
	.start = act_shot_start,
	.step = fovea_shot_step,
	.status = fovea_shot_status,
};
