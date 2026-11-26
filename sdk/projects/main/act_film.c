/*
 * main: the "Film panel" Fn action: a short Fn press in live view opens the film quick panel
 * (feat_panel.c), or closes it. Without the panel (no HUD), it steps to the next film look (after
 * the last, back to Off) through the option, so the choice is saved like a menu change. A long
 * press keeps the stock Fn function.
 */
#include "main.h"
#include "main_film.h"
#include "main_panel.h"
#include <body.h>

static FENYKL_LOG_MODULE(act_film_log, "actfilm", FENYKL_LOG_INFO);

static bool act_film_claim(void)
{
	return FENYKL_GUI_SUPER(fenykl_gui_state()) == FENYKL_GUI_SS_REC;
}

static int act_film_start(uint32_t press_us)
{
	unsigned int next = (main_film_cur() + 1) % main_film_count();
	int r;

	(void)press_us;
	if (MAIN_PANEL) {
		main_panel_toggle();
		return -1;
	}
	r = main_film_select(next);
	if (r)
		fenykl_log_err(&act_film_log, "select %u: %d", next, r);
	else
		fenykl_log_info(&act_film_log, "Fn: %s", main_film_name());
	return -1;	/* done at once: nothing for step() */
}

static bool act_film_step(void)
{
	return false;
}

static void act_film_status(void)
{
}

const struct main_fn_act act_film = {
	.name = "film look",
	.log = &act_film_log,
	.claim = act_film_claim,
	.start = act_film_start,
	.step = act_film_step,
	.status = act_film_status,
};
