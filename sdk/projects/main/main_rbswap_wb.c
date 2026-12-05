/*
 * main: the colour look on the E-M10 II, plugin task side (body.h wb_base). No hook: while the look
 * L (main_rbswap.c: R/B swap, film look, tint) is not the identity, each colour-matrix base's
 * registry word points at a copy L x B, so every live-view and still matrix the firmware computes
 * from it gets the look; the identity puts the stock words back. All registry work is done here in
 * the tick (main_rbswap_base.c), which re-asserts the copies against a rebuilt or moved registry
 * and rebuilds them when L changes. Logs the WB setting, L on each change, each base's registry
 * word and stock coefficients (on the card before its first store), and the live-view matrix with
 * its row sums after each change and every 10 s while on.
 */
#include "main.h"
#include "main_film.h"
#include "main_film_px.h"
#include "main_rbswap.h"

#define MAIN_RBSWAP_WB_CMX_FIRST (1000u / MAIN_TICK_MS)
#define MAIN_RBSWAP_WB_CMX_EVERY (10000u / MAIN_TICK_MS)
#define MAIN_RBSWAP_WB_FLUSH_TRIES 20u	/* ticks a busy flusher may delay a first store */
#define MAIN_RBSWAP_WB_MODE_NONE (-2)	/* below fovea_wb_mode's range: log the first read */

struct main_rbswap_wb_state {
	bool started;
	bool on;		/* copies applied */
	bool want;		/* L is not the identity */
	bool flush_due;		/* a stock was logged and is not on the card yet */
	bool refused;		/* a refused or waiting base was logged since the enable */
	bool logged[FOVEA_WB_BASE_N];	/* the base's stock was logged since the enable */
	unsigned int flush_tries;
	int mode;		/* WB setting last logged */
	uint32_t seq;		/* main_rbswap_seq of the look in use */
	int32_t look[MAIN_FILM_MAT_N];
	uint32_t ticks;
	uint32_t cmx_at;	/* tick of the next live-view matrix log, 0 = none */
	uint32_t stores, foreign, moves, lost, looks;
};

static struct main_rbswap_wb_state main_rbswap_wb_st = { .mode = MAIN_RBSWAP_WB_MODE_NONE };

static void main_rbswap_wb_log_mat(const volatile int16_t *m)
{
	for (unsigned int r = 0; r < 3; r++)
		fovea_log_info(&main_rbswap_log, "  r%u %d %d %d", r, m[3 * r], m[3 * r + 1],
				m[3 * r + 2]);
}

static void main_rbswap_wb_log_mode(void)
{
	int mode = fovea_wb_mode();

	if (mode == main_rbswap_wb_st.mode)
		return;
	main_rbswap_wb_st.mode = mode;
	fovea_log_info(&main_rbswap_log, "WB mode %d", mode);
}

/* The live-view matrix (Q7) and its row sums: a tint shows as sums other than 128 only if the
   firmware keeps them. */
static void main_rbswap_wb_log_cmx(void)
{
	struct main_rbswap_wb_state *st = &main_rbswap_wb_st;
	int16_t m[FOVEA_WB_MAT_N];

	fovea_wb_lv_matrix(m);
	fovea_log_info(&main_rbswap_log, "live-view matrix (look %s)", st->on ? "on" : "off");
	main_rbswap_wb_log_mat(m);
	fovea_log_info(&main_rbswap_log, "  sums %d %d %d", m[0] + m[1] + m[2], m[3] + m[4] + m[5],
			m[6] + m[7] + m[8]);
	st->cmx_at = st->on ? st->ticks + MAIN_RBSWAP_WB_CMX_EVERY : 0;
}

static void main_rbswap_wb_log_look(void)
{
	const struct main_rbswap_wb_state *st = &main_rbswap_wb_st;
	const int32_t *l = st->look;

	fovea_log_info(&main_rbswap_log, "look: film %s %u%%, warmth %d", main_film_name(),
			main_film_percent(), main_film_warmth());
	fovea_log_info(&main_rbswap_log, "  R/B swap %s, L (Q12):", main_rbswap_on ? "on" : "off");
	for (unsigned int r = 0; r < 3; r++)
		fovea_log_info(&main_rbswap_log, "  L%u %d %d %d", r, l[3 * r], l[3 * r + 1],
				l[3 * r + 2]);
}

/* Base i's registry word and stock coefficients, once per enable; false while it has none. */
static bool main_rbswap_wb_log_stock(unsigned int i)
{
	struct main_rbswap_wb_state *st = &main_rbswap_wb_st;
	uint32_t slot = fovea_wb_base_slot(i), obj = fovea_rd32(slot);

	if (st->logged[i])
		return true;
	if (!fovea_dram_ptr(obj, 2)) {
		if (!st->refused)
			fovea_log_err(&main_rbswap_log, "base %u slot %08x obj %08x: waiting", i,
				       slot, obj);
		st->refused = true;
		return false;
	}
	fovea_log_info(&main_rbswap_log, "base %u slot %08x head %08x stock %08x", i, slot,
			fovea_wb_base_head(slot), obj);
	main_rbswap_wb_log_mat(FOVEA_UNCACHED(obj));
	st->logged[i] = true;
	st->flush_due = true;
	return true;
}

static void main_rbswap_wb_log_refused(unsigned int i, int r, uint32_t slot, uint32_t v)
{
	struct main_rbswap_wb_state *st = &main_rbswap_wb_st;

	if (r == MAIN_RBSWAP_CHANGED) {
		fovea_log_warn(&main_rbswap_log, "base %u slot %08x changed during the store", i, slot);
		return;
	}
	if (st->refused)
		return;
	st->refused = true;
	if (r == MAIN_RBSWAP_ENTRY)
		fovea_log_err(&main_rbswap_log, "base %u slot %08x entry %08x not the base's", i, slot,
			       fovea_wb_base_head(slot));
	else
		fovea_log_err(&main_rbswap_log, "base %u slot %08x obj %08x invalid", i, slot, v);
}

/* r: main_rbswap_base_assert's result for base i, whose slot held v before. */
static void main_rbswap_wb_log_assert(unsigned int i, int r, uint32_t slot, uint32_t v)
{
	struct main_rbswap_wb_state *st = &main_rbswap_wb_st;
	const struct main_rbswap_base *b = main_rbswap_base_get(i);

	if (r < 0) {
		main_rbswap_wb_log_refused(i, r, slot, v);
		return;
	}
	st->stores++;
	if (r == MAIN_RBSWAP_FOREIGN) {
		st->foreign++;
		fovea_log_warn(&main_rbswap_log, "base %u slot %08x held %08x: copy rebuilt", i, slot,
				v);
	} else if (r == MAIN_RBSWAP_MOVED) {
		st->moves++;
		fovea_log_warn(&main_rbswap_log, "base %u moved to slot %08x (held %08x)", i, slot, v);
	}
	fovea_log_info(&main_rbswap_log, "base %u stored: slot %08x stock %08x copy %08x", i,
			b->slot, b->stock, (uint32_t)main_rbswap_base_copy(i));
	main_rbswap_wb_log_mat(main_rbswap_base_copy(i));
}

/* Each base whose stock is logged and on the card; the others wait for a later tick. */
static void main_rbswap_wb_assert(void)
{
	struct main_rbswap_wb_state *st = &main_rbswap_wb_st;
	bool ready[FOVEA_WB_BASE_N];
	unsigned int i;
	int r;

	for (i = 0; i < FOVEA_WB_BASE_N; i++)
		ready[i] = main_rbswap_wb_log_stock(i);
	if (st->flush_due) {
		r = fovea_log_flush();
		if (r == FOVEA_LOG_EBUSY && ++st->flush_tries < MAIN_RBSWAP_WB_FLUSH_TRIES)
			return;
		st->flush_due = false;
		st->flush_tries = 0;
		if (r)
			fovea_log_warn(&main_rbswap_log, "log flush %d before the store", r);
	}
	for (i = 0; i < FOVEA_WB_BASE_N; i++) {
		uint32_t slot = fovea_wb_base_slot(i), v = fovea_rd32(slot);

		if (!ready[i])
			continue;
		r = main_rbswap_base_assert(i);
		if (r != MAIN_RBSWAP_KEPT)
			main_rbswap_wb_log_assert(i, r, slot, v);
	}
}

static void main_rbswap_wb_enable(void)
{
	struct main_rbswap_wb_state *st = &main_rbswap_wb_st;

	for (unsigned int i = 0; i < FOVEA_WB_BASE_N; i++)
		st->logged[i] = false;
	st->on = true;
	st->refused = false;
	st->flush_due = false;
	st->flush_tries = 0;
}

static void main_rbswap_wb_disable(void)
{
	struct main_rbswap_wb_state *st = &main_rbswap_wb_st;
	unsigned int restored = 0, left = 0;

	for (unsigned int i = 0; i < FOVEA_WB_BASE_N; i++) {
		uint32_t slot = main_rbswap_base_get(i)->slot;
		uint32_t now = fovea_wb_base_slot(i);

		if (main_rbswap_base_restore(i)) {
			restored += slot != 0;
			continue;
		}
		left++;
		fovea_log_warn(&main_rbswap_log, "base %u slot %08x, lookup %08x holds %08x: left", i,
				slot, now, fovea_rd32(now));
	}
	st->lost += left;
	st->on = false;
	fovea_log_info(&main_rbswap_log, "look off: %u bases restored, %u left", restored, left);
}

/* The look from the options, when one changed (or at the first tick). */
static void main_rbswap_wb_follow(void)
{
	struct main_rbswap_wb_state *st = &main_rbswap_wb_st;
	uint32_t seq = main_rbswap_seq();

	if (st->looks && seq == st->seq)
		return;
	st->seq = seq;	/* read first: a change during the composition is seen next tick */
	st->want = main_rbswap_look(st->look);
	main_rbswap_base_set_look(st->look);
	st->looks++;
	st->cmx_at = st->ticks + MAIN_RBSWAP_WB_CMX_FIRST;
	main_rbswap_wb_log_look();
}

void main_rbswap_start(void)
{
	main_rbswap_wb_st.started = true;
	main_rbswap_wb_log_mode();
}

/* Look the identity and never anything else: no registry write. */
void main_rbswap_tick(void)
{
	struct main_rbswap_wb_state *st = &main_rbswap_wb_st;

	if (!st->started)
		return;
	st->ticks++;
	main_rbswap_wb_log_mode();
	main_rbswap_wb_follow();
	if (st->want && !st->on)
		main_rbswap_wb_enable();
	else if (!st->want && st->on)
		main_rbswap_wb_disable();
	if (st->on)
		main_rbswap_wb_assert();
	if (st->cmx_at && st->ticks >= st->cmx_at)
		main_rbswap_wb_log_cmx();
}

void main_rbswap_status(void)
{
	const struct main_rbswap_wb_state *st = &main_rbswap_wb_st;

	fovea_log_info(&main_rbswap_log, "look %s (%s): stores %u moves %u", st->on ? "on" : "off",
			main_film_name(), st->stores, st->moves);
	fovea_log_info(&main_rbswap_log, "  foreign %u lost %u looks %u", st->foreign, st->lost,
			st->looks);
}
