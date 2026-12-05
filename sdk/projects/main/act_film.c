/*
 * main: the film Fn action. E-PL3 ("Film panel", the Fn override): a short Fn press in live view
 * opens the film quick panel (feat_panel.c), or closes it; a long press keeps the stock Fn
 * function. E-M10 II ("Film look", the Button Function entry with option "Fn entry" FilmLook), and
 * the E-PL3 without the panel (no HUD): a press in live view steps to the next film look (after the
 * last, back to Off) through the option, so the choice is saved like a menu change, and the HUD tag
 * follows.
 */
#include "main.h"
#include "main_film.h"
#include "main_panel.h"
#include <body.h>

#if MAIN_FN && MAIN_FILM
static FOVEA_LOG_MODULE(act_film_log, "actfilm", FOVEA_LOG_INFO);

static uint32_t act_film_steps, act_film_fails;

static bool act_film_claim(void)
{
	return fovea_gui_live_view();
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
	if (r) {
		act_film_fails++;
		fovea_log_err(&act_film_log, "select %u: %d", next, r);
	} else {
		act_film_steps++;
		fovea_log_info(&act_film_log, "Fn: %s", main_film_name());
	}
	return -1;	/* done at once: nothing for step() */
}

static bool act_film_step(void)
{
	return false;
}

static void act_film_status(void)
{
	if (!MAIN_PANEL)
		fovea_log_info(&act_film_log, "film steps %u fails %u", act_film_steps,
				act_film_fails);
}

const struct main_fn_act act_film = {
	.name = "Film look",
	.help = "(Fovea) Next film look",
	.log = &act_film_log,
	.claim = act_film_claim,
	.start = act_film_start,
	.step = act_film_step,
	.status = act_film_status,
};
#endif
