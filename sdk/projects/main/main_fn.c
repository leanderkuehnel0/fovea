/*
 * main: option "Fn override". A short Fn press runs the chosen action (main_fn_acts[]) in
 * the plugin task; a press held FOVEA_KEY_LONG_US is replayed to the firmware while still held
 * (long_stock, decided by fovea_key_tick), so the stock Fn function runs, that much late.
 * With "none" nothing is claimed, and the key layer (sdk/docs/key.md) is installed only once an
 * action is chosen; the handler claims only after the install is on the card. Presses while an
 * action is busy are ignored and logged.
 */
#include "main.h"
#include <event.h>
#include <key.h>

#define MAIN_FN_FLUSH_TRIES 20		/* fovea_log_flush busy: MAIN_TICK_MS apart */

/* The actions of the target's capabilities (plugin.toml). */
enum main_fn_action {
	MAIN_FN_NONE,
#if FOVEA_HAS_SHOT
	MAIN_FN_SHOT,
#endif
#if FOVEA_HAS_IMG_EXEC
	MAIN_FN_FILM,
#endif
	MAIN_FN_ACTIONS,
};

static const char *const main_fn_names[] = {
	[MAIN_FN_NONE] = "none",
#if FOVEA_HAS_SHOT
	[MAIN_FN_SHOT] = "screenshot",
#endif
#if FOVEA_HAS_IMG_EXEC
	[MAIN_FN_FILM] = "filmlook",
#endif
};

static const struct main_fn_act *const main_fn_acts[] = {
	[MAIN_FN_NONE] = NULL,
#if FOVEA_HAS_SHOT
	[MAIN_FN_SHOT] = &act_shot,
#endif
#if FOVEA_HAS_IMG_EXEC
	[MAIN_FN_FILM] = &act_film,
#endif
};

_Static_assert(sizeof(main_fn_names) / sizeof(main_fn_names[0]) == MAIN_FN_ACTIONS, "names");
_Static_assert(sizeof(main_fn_acts) / sizeof(main_fn_acts[0]) == MAIN_FN_ACTIONS, "actions");

struct main_fn_state {
	volatile uint32_t req;		/* short presses, written by the key handler */
	volatile uint32_t press_us;
	uint32_t done;			/* presses the task has taken */
	uint32_t ignored;		/* presses while busy */
	const struct main_fn_act *busy;
	bool installed, failed;
};

static struct main_fn_state main_fn_st;

static FOVEA_LOG_MODULE(main_fn_log, "fn", FOVEA_LOG_INFO);

/* "filmlook" keeps its file name: it now opens the film quick panel (act_film.c). */
static const char *const main_fn_texts[] = {
	[MAIN_FN_NONE] = "Off",
#if FOVEA_HAS_SHOT
	[MAIN_FN_SHOT] = "Screenshot",
#endif
#if FOVEA_HAS_IMG_EXEC
	[MAIN_FN_FILM] = "Film panel",
#endif
};

#if FOVEA_HAS_IMG_EXEC
#define MAIN_FN_DEFAULT MAIN_FN_FILM
#else
#define MAIN_FN_DEFAULT MAIN_FN_NONE
#endif

static FOVEA_CFG_GROUP(main_grp_keys, "Buttons", 2);
FOVEA_CFG_ENUM(main_fn_action, "main.fn.action", "Fn button", &main_grp_keys, MAIN_FN_DEFAULT,
		main_fn_names, .texts = main_fn_texts);

static const struct main_fn_act *main_fn_cur(void)
{
	int32_t a = main_fn_action;

	return a > MAIN_FN_NONE && a < MAIN_FN_ACTIONS ? main_fn_acts[a] : NULL;
}

/* key task */
static bool main_fn_claim(enum fovea_key key, uint16_t gui, void *arg)
{
	const struct main_fn_act *act = main_fn_cur();

	(void)key;
	(void)gui;
	(void)arg;
	return act && act->claim();
}

static void main_fn_on_key(const struct fovea_key_event *ev, void *arg)
{
	(void)arg;
	if (ev->kind != FOVEA_KEY_SHORT)
		return;
	main_fn_st.press_us = ev->now_us;
	main_fn_st.req++;
}

static struct fovea_key_handler main_fn_key = {
	.name = "fn", .keys = FOVEA_KEY_BIT(FOVEA_KEY_FN), .claim = main_fn_claim,
	.on = main_fn_on_key, .long_stock = true,
};

/* Puts the queued log on the card; the flusher task may be in a flush. */
static int main_fn_flush(void)
{
	int r = fovea_log_flush();

	for (unsigned int i = 1; r == FOVEA_LOG_EBUSY && i < MAIN_FN_FLUSH_TRIES; i++) {
		fovea_task_sleep(MAIN_TICK_MS);
		r = fovea_log_flush();
	}
	return r;
}

static void main_fn_install(void)
{
	struct main_fn_state *st = &main_fn_st;
	int r = fovea_key_add(&main_fn_key);

	if (!r)
		r = fovea_key_install();
	if (r) {
		st->failed = true;
		fovea_log_err(&main_fn_log, "key install %d: Fn stays stock", r);
		return;
	}
	st->installed = true;
	st->done = st->req;
	fovea_log_info(&main_fn_log, "key layer installed for %s", main_fn_names[main_fn_action]);
	r = main_fn_flush();
	if (r)
		fovea_log_warn(&main_fn_log, "log flush %d before the first claim", r);
	main_fn_key.enabled = true;
}

void main_fn_tick(void)
{
	struct main_fn_state *st = &main_fn_st;
	const struct main_fn_act *act;
	uint32_t req = st->req;

	if (!st->installed) {
		if (st->failed || !main_fn_cur())
			return;
		main_fn_install();
		return;
	}
	fovea_key_tick();
	if (st->busy) {
		if (req != st->done) {
			st->ignored += req - st->done;
			fovea_log_info(&main_fn_log, "%u Fn presses while %s is busy: ignored",
					req - st->done, st->busy->name);
			st->done = req;
		}
		if (!st->busy->step())
			st->busy = NULL;
		return;
	}
	if (req == st->done)
		return;
	if (req - st->done > 1)
		fovea_log_info(&main_fn_log, "%u Fn presses at once: one taken", req - st->done);
	st->done = req;
	act = main_fn_cur();
	if (!act) {
		fovea_log_info(&main_fn_log, "Fn press after the option went to none: ignored");
		return;
	}
	if (!act->start(st->press_us))
		st->busy = act;
}

void main_fn_set_level(unsigned int level)
{
	fovea_log_set_level(&main_fn_log, level);
	fovea_log_set_level(&fovea_key_log, level);
	for (unsigned int i = 0; i < MAIN_FN_ACTIONS; i++)
		if (main_fn_acts[i])
			fovea_log_set_level(main_fn_acts[i]->log, level);
}

void main_fn_status(void)
{
	struct main_fn_state *st = &main_fn_st;
	struct fovea_event_stats es;
	struct fovea_key_stats ks;

	if (!st->installed)
		return;
	fovea_log_info(&main_fn_log, "fn %s: presses %u ignored %u, replays %u",
			main_fn_names[main_fn_action], st->done, st->ignored,
			main_fn_key.private.replays);
	fovea_log_dbg(&main_fn_log, "  shorts %u longs %u busy %u", main_fn_key.private.shorts,
		       main_fn_key.private.longs, main_fn_key.private.busy);
	fovea_key_get_stats(&ks);
	fovea_log_dbg(&main_fn_log, "  key presses %u releases %u values %u claimed %u",
		       ks.presses, ks.releases, ks.values, ks.claimed);
	fovea_log_dbg(&main_fn_log, "  key unknown %u last %08x ticks_long %u", ks.unknown,
		       ks.last_unknown, ks.ticks_long);
	fovea_event_get_stats(&es);
	fovea_log_dbg(&main_fn_log, "  events %u consumed %u injected %u nested %u", es.events,
		       es.consumed, es.injected, es.nested);
	fovea_log_dbg(&main_fn_log, "  events bypassed %u cpu1 %u", es.bypassed, es.cpu1);
	for (unsigned int i = 0; i < MAIN_FN_ACTIONS; i++)
		if (main_fn_acts[i])
			main_fn_acts[i]->status();
}
