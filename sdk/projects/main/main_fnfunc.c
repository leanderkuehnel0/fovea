/*
 * main: the Button Function entry (sdk/docs/fnfunc.md). Its action, chosen by option "Fn entry"
 * when the entry is installed at power-on (the pickers show the name it was installed with), is
 * act_shot ("Screenshot") or, with the film looks, act_film ("Film look"); it appears with its help
 * "(Fovea) ..." in the stock function pickers of Fn1, Fn2, Fn3, REC and L-Fn; a press of a button
 * holding it runs the action in the plugin task. The press still reaches the firmware, which treats
 * the entry like Off. Presses while the action is busy are ignored and logged.
 */
#include "main.h"
#include <event.h>
#include <fnfunc.h>

#define MAIN_FN_STOCK_TRIES 5u
#define MAIN_FN_STOCK_TICKS (1000u / MAIN_TICK_MS)	/* between two tries after ESTOCK */

/* The entry's action; a body without it gets no entry (MAIN_FN). */
#if MAIN_FN
static const struct main_fn_act *main_fn_act = &act_shot;

static const char *const main_fn_entries[] = {
	"Screenshot",
#if FOVEA_HAS_WB_BASE
	"FilmLook",
#endif
};

static void main_fn_entry_apply(const struct fovea_cfg_opt *o, int32_t old);

FOVEA_CFG_ENUM(main_fn_entry, "main.fn.entry", "Fn entry", &main_grp_sys, 0, main_fn_entries,
		.on_change = main_fn_entry_apply);

struct main_fn_state {
	volatile uint32_t req;		/* presses, written by the press callback */
	volatile uint32_t press_us;
	volatile uint32_t refused;	/* presses outside the action's GUI states */
	volatile uint8_t button;	/* of the last press */
	uint32_t done;			/* presses the task has taken */
	uint32_t ignored;		/* presses while busy */
	unsigned int stock_tries;	/* installs refused with ESTOCK */
	unsigned int wait;		/* ticks until the next try */
	bool busy, installed, failed;
};

static struct main_fn_state main_fn_st;

static FOVEA_LOG_MODULE(main_fn_log, "fn", FOVEA_LOG_INFO);

static const char *const main_fn_buttons[FOVEA_FNFUNC_BUTTONS] = {
	[FOVEA_FNFUNC_FN1] = "Fn1", [FOVEA_FNFUNC_FN2] = "Fn2", [FOVEA_FNFUNC_FN3] = "Fn3",
	[FOVEA_FNFUNC_REC] = "REC", [FOVEA_FNFUNC_LFN] = "L-Fn",
};

/* event hook context */
static void main_fn_press(enum fovea_fnfunc_button b, void *arg)
{
	struct main_fn_state *st = &main_fn_st;

	(void)arg;
	if (!main_fn_act->claim()) {
		st->refused++;
		return;
	}
	st->press_us = FOVEA_TIMER_NOW();
	st->button = (uint8_t)b;
	st->req++;
}

static struct fovea_fnfunc main_fn_func = { .press = main_fn_press };

/* Any task: the entry keeps the action it was installed with until the next power-on. */
static void main_fn_entry_apply(const struct fovea_cfg_opt *o, int32_t old)
{
	(void)o;
	fovea_log_info(&main_fn_log, "Fn entry %s (was %s): at the next power-on",
			main_fn_entries[main_fn_entry], main_fn_entries[old]);
}

/* The action option "Fn entry" names, before the install. */
static void main_fn_choose(void)
{
#if FOVEA_HAS_WB_BASE
	if (main_fn_entry == 1)
		main_fn_act = &act_film;
#endif
}

static void main_fn_install(void)
{
	struct main_fn_state *st = &main_fn_st;
	int r;

	if (!main_fn_func.name)
		main_fn_choose();
	main_fn_func.name = main_fn_act->name;
	main_fn_func.help = main_fn_act->help;
	if (st->wait) {
		st->wait--;
		return;
	}
	r = fovea_fnfunc_install(&main_fn_func);
	if (r == FOVEA_FNFUNC_EAGAIN)
		return;
	/* the boot may still be building what the check reads */
	if (r == FOVEA_FNFUNC_ESTOCK && ++st->stock_tries < MAIN_FN_STOCK_TRIES) {
		fovea_log_warn(&main_fn_log, "button function install refused, try %u of %u",
				st->stock_tries, MAIN_FN_STOCK_TRIES);
		st->wait = MAIN_FN_STOCK_TICKS;
		return;
	}
	if (r) {
		st->failed = true;
		fovea_log_err(&main_fn_log, "button function install %d: not in the pickers", r);
		return;
	}
	st->installed = true;
}

void main_fn_tick(void)
{
	struct main_fn_state *st = &main_fn_st;
	uint32_t req = st->req;

	if (!st->installed) {
		if (!st->failed)
			main_fn_install();
		return;
	}
	fovea_fnfunc_tick();
	if (st->busy) {
		if (req != st->done) {
			st->ignored += req - st->done;
			fovea_log_info(&main_fn_log, "%u presses while %s is busy: ignored",
					req - st->done, main_fn_act->name);
			st->done = req;
		}
		st->busy = main_fn_act->step();
		return;
	}
	if (req == st->done)
		return;
	if (req - st->done > 1)
		fovea_log_info(&main_fn_log, "%u presses at once: one taken", req - st->done);
	st->done = req;
	fovea_log_info(&main_fn_log, "%s press", main_fn_buttons[st->button]);
	st->busy = !main_fn_act->start(st->press_us);
}

void main_fn_set_level(unsigned int level)
{
	fovea_log_set_level(&main_fn_log, level);
	fovea_log_set_level(&fovea_fnfunc_log, level);
	fovea_log_set_level(main_fn_act->log, level);
}

void main_fn_status(void)
{
	struct main_fn_state *st = &main_fn_st;
	struct fovea_event_stats es;

	if (!st->installed)
		return;
	fovea_log_info(&main_fn_log, "%s: presses %u ignored %u refused %u", main_fn_act->name,
			st->done, st->ignored, st->refused);
	fovea_event_get_stats(&es);
	fovea_log_dbg(&main_fn_log, "  events %u consumed %u injected %u nested %u", es.events,
		       es.consumed, es.injected, es.nested);
	fovea_log_dbg(&main_fn_log, "  events bypassed %u cpu1 %u", es.bypassed, es.cpu1);
	main_fn_act->status();
}
#endif
