/*
 * main: the R, G and B curves of stills (sdk/docs/imgparam.md, "The RGB gamma").
 *
 * A still pass applies a curve to each of R, G and B before its brightness curve, from a table
 * packed into its block (body.h, fenykl_img_rgb_*) [camera 2026-11-18: one inverted channel
 * changed only that channel]. main_curve.c's img_finish_build hook calls main_rgb_apply after the
 * original for still builds: while the look has a Color Chrome Effect or a toning, the camera's
 * three curves go through its lift and each channel's toning (main_rgb_px.c) into the block, and
 * the pass is made to load them. The packed table is recomposed only when the camera's curves or
 * the adjustment change; the block gets a copy at every build, as the setup may have rebuilt it.
 *
 * Without an adjustment, a block that held ours is packed again from the camera's curves at its next
 * build: the setup may have skipped that build and kept ours. The table is written by the CPU into
 * the block the handler then copies (no write-back needed). Built with MAIN_RGBTEST, option "RGB
 * test" inverts one channel on top.
 */
#include "main.h"
#include "main_rgb.h"
#include "main_rgb_px.h"

#if FENYKL_HAS_IMG_EXEC && FENYKL_TARGET_EPL3

struct main_rgb_state {
	/* hook side, CPU0 */
	uint32_t written_blk;		/* the block holding our table, 0 = none */
	const uint16_t *built_t[MAIN_RGB_FIELDS];	/* main_rgb_table's camera curves */
	uint32_t built_gen, built_invert;
	bool built;
	uint32_t applied, restored, unit_off, bad_curves;
	volatile uint32_t last_t[MAIN_RGB_FIELDS];	/* the camera's curves of the last still */
	/* task side */
	uint32_t logged_t[MAIN_RGB_FIELDS];
#if MAIN_RGBTEST
	volatile uint32_t test;		/* 0 off, 1..3: channel test - 1 inverted */
#endif
};

static struct main_rgb_state main_rgb_st;
static uint32_t main_rgb_table[MAIN_RGB_N];

static FENYKL_LOG_MODULE(main_rgb_log, "rgb", FENYKL_LOG_INFO);

#if MAIN_RGBTEST
static void main_rgb_test_apply(const struct fenykl_cfg_opt *o, int32_t old);

static const char *const main_rgb_test_names[] = { "off", "r", "g", "b" };
static const char *const main_rgb_test_texts[] = { "Off", "R inverted", "G inverted",
						   "B inverted" };

FENYKL_CFG_ENUM(main_rgb_test_opt, "main.rgbtest", "RGB test", &main_grp_sys, 0,
		main_rgb_test_names, .texts = main_rgb_test_texts,
		.on_change = main_rgb_test_apply);

static void main_rgb_test_apply(const struct fenykl_cfg_opt *o, int32_t old)
{
	(void)o;
	(void)old;
	main_rgb_st.test = main_rgb_test_opt >= 0 && main_rgb_test_opt <= 3 ?
			   (uint32_t)main_rgb_test_opt : 0;
	fenykl_log_info(&main_rgb_log, "RGB test %s", main_rgb_test_texts[main_rgb_st.test]);
}

static uint32_t main_rgb_invert(void)
{
	return main_rgb_st.test ? 1u << (main_rgb_st.test - 1u) : 0;
}
#else
static uint32_t main_rgb_invert(void)
{
	return 0;
}
#endif

/* main_rgb_table for the camera's curves t, recomposed if they or the adjustment changed */
static void main_rgb_compose(const uint16_t *const *t, const struct main_rgb_adj *adj,
			     uint32_t gen, uint32_t invert)
{
	struct main_rgb_state *st = &main_rgb_st;
	bool same = st->built && st->built_gen == gen && st->built_invert == invert;

	for (unsigned int k = 0; k < MAIN_RGB_FIELDS; k++)
		same &= st->built_t[k] == t[k];
	if (same)
		return;
	main_rgb_pack(main_rgb_table, t[0], t[1], t[2], adj, invert);
	for (unsigned int k = 0; k < MAIN_RGB_FIELDS; k++)
		st->built_t[k] = t[k];
	st->built_gen = gen;
	st->built_invert = invert;
	st->built = true;
}

bool main_rgb_apply(void *blk, uint32_t state, const struct main_rgb_adj *adj, uint32_t gen)
{
	struct main_rgb_state *st = &main_rgb_st;
	const uint16_t *t[MAIN_RGB_FIELDS];
	uint32_t invert = main_rgb_invert();
	bool ok = fenykl_img_rgb_curves(state, t);

	if (ok)
		for (unsigned int k = 0; k < MAIN_RGB_FIELDS; k++)
			st->last_t[k] = (uint32_t)t[k];
	if (adj || invert) {
		if (!fenykl_img_rgb_on(blk)) {
			st->unit_off++;
		} else if (!ok) {
			st->bad_curves++;
		} else {
			uint32_t *dst = fenykl_img_rgb_table(blk);

			main_rgb_compose(t, adj, gen, invert);
			for (unsigned int i = 0; i < MAIN_RGB_N; i++)
				dst[i] = main_rgb_table[i];
			fenykl_img_rgb_reload();
			st->written_blk = (uint32_t)blk;
			st->applied++;
			return true;
		}
	}
	if (st->written_blk == (uint32_t)blk) {
		if (ok) {
			main_rgb_pack(fenykl_img_rgb_table(blk), t[0], t[1], t[2], 0, 0);
			fenykl_img_rgb_reload();
			st->written_blk = 0;
			st->restored++;
		} else {
			st->bad_curves++;	/* kept: packed again at a later build */
		}
	}
	return false;
}

/* Logs the camera's R, G and B curves when they change (an art filter picks its own). */
void main_rgb_tick(void)
{
	struct main_rgb_state *st = &main_rgb_st;
	uint32_t t[MAIN_RGB_FIELDS];
	bool changed = false;

	for (unsigned int k = 0; k < MAIN_RGB_FIELDS; k++) {
		t[k] = st->last_t[k];
		changed |= t[k] != st->logged_t[k];
	}
	if (!changed)
		return;
	for (unsigned int k = 0; k < MAIN_RGB_FIELDS; k++)
		st->logged_t[k] = t[k];
	fenykl_log_info(&main_rgb_log, "still: camera R G B curves %08x %08x %08x", t[0], t[1], t[2]);
}

void main_rgb_status(void)
{
	const struct main_rgb_state *st = &main_rgb_st;

	fenykl_log_info(&main_rgb_log, "rgb: applied %u restored %u unit off %u bad curves %u",
			st->applied, st->restored, st->unit_off, st->bad_curves);
}

#endif
