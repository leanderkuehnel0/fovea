/*
 * main: pre-capture (sdk/docs/precap.md), one option on the "Shooting" page. The library's task does
 * the work; this feature starts it, follows the option and shows "PRE" while a half press starts a
 * pre-capture burst, "PRE!" after a fail-safe. The HUD draws only on the INFO screens, so nothing is
 * shown during the burst itself.
 */
#include "main.h"
#include <precap.h>

#define FEAT_PRECAP_WIDEST "PRE!"

enum feat_precap_tag { FEAT_PRECAP_NONE, FEAT_PRECAP_ARMED, FEAT_PRECAP_FAILED };

struct feat_precap_state {
	struct fovea_hud_elem elem;
	enum feat_precap_tag shown;
	uint32_t changes;	/* tags drawn or hidden */
	uint32_t refused;	/* renders refused by the library */
};

static struct feat_precap_state feat_precap_st = {
	.elem = {
		.x = MAIN_LAYOUT_PRECAP_X,
		.y = MAIN_LAYOUT_PRECAP_Y,
		.w = MAIN_LAYOUT_PRECAP_W,
		.h = FOVEA_HUD_LV_LINE_H,
		.bg = MAIN_LAYOUT_BG,
		.align = MAIN_LAYOUT_ALIGN,
		.style = MAIN_LAYOUT_STYLE,
		.ink = FOVEA_HUD_WHITE,
	},
};

static const uint8_t feat_precap_inks[][3] = { FOVEA_HUD_WHITE, FOVEA_HUD_YELLOW };
static const char *const feat_precap_texts[] = { "PRE", "PRE!" };

static void feat_precap_apply(const struct fovea_cfg_opt *o, int32_t old);

static FOVEA_CFG_GROUP(feat_precap_grp, "Shooting", 5);
FOVEA_CFG_BOOL(feat_precap_on, "main.precap.on", "Pre-capture", &feat_precap_grp, 0,
		.on_change = feat_precap_apply);

static void feat_precap_apply(const struct fovea_cfg_opt *o, int32_t old)
{
	(void)o;
	(void)old;
	fovea_precap_enable(feat_precap_on);
}

static int feat_precap_start(void)
{
	struct feat_precap_state *st = &feat_precap_st;
	int w = fovea_hud_text_width(MAIN_LAYOUT_STYLE, FEAT_PRECAP_WIDEST);
	int r = fovea_precap_start();

	if (r)
		return r;
	fovea_precap_enable(feat_precap_on);
	if (w < 0) {
		fovea_log_err(&fovea_precap_log, "text width %d: no usable font", w);
		return w;
	}
	if (w + FOVEA_HUD_LV_MARGIN > st->elem.w) {
		fovea_log_err(&fovea_precap_log, "%d px tag does not fit the %d px element", w,
			       st->elem.w);
		return FOVEA_HUD_EGLYPH;
	}
	r = fovea_hud_add(&st->elem);
	if (r)
		fovea_log_err(&fovea_precap_log, "hud add %d", r);
	return r;
}

static enum feat_precap_tag feat_precap_tag(void)
{
	switch (fovea_precap_state()) {
	case FOVEA_PRECAP_ARMED:
	case FOVEA_PRECAP_RING:
	case FOVEA_PRECAP_SAVE:
		return FEAT_PRECAP_ARMED;
	case FOVEA_PRECAP_FAILED:
		return FEAT_PRECAP_FAILED;
	default:
		return FEAT_PRECAP_NONE;
	}
}

static void feat_precap_tick(void)
{
	struct feat_precap_state *st = &feat_precap_st;
	enum feat_precap_tag tag = feat_precap_tag();
	int r;

	if (tag == st->shown)
		return;
	if (tag == FEAT_PRECAP_NONE) {
		fovea_hud_hide(&st->elem);
		st->shown = tag;
		st->changes++;
		return;
	}
	for (unsigned int i = 0; i < 3; i++)
		st->elem.ink[i] = feat_precap_inks[tag - 1][i];
	r = fovea_hud_text(&st->elem, feat_precap_texts[tag - 1]);
	if (r) {
		/* retried every tick: log the first only */
		if (st->refused++ == 0)
			fovea_log_warn(&fovea_precap_log, "tag not drawn: %d", r);
		return;
	}
	st->shown = tag;
	st->changes++;
}

static void feat_precap_stop(void)
{
	struct feat_precap_state *st = &feat_precap_st;

	if (st->shown != FEAT_PRECAP_NONE)
		fovea_hud_hide(&st->elem);
	st->shown = FEAT_PRECAP_NONE;
}

static void feat_precap_status(void)
{
	const struct feat_precap_state *st = &feat_precap_st;

	fovea_precap_status();
	fovea_log_info(&fovea_precap_log, "  tag %u changes %u, HUD hook calls in bursts %u",
			st->shown, st->changes, main_hooks_precap_calls());
	if (st->refused)
		fovea_log_warn(&fovea_precap_log, "  tag refused %u", st->refused);
}

const struct main_feat feat_precap = {
	.name = "precap",
	.log = &fovea_precap_log,
	.period = MAIN_SLOW,
	.start = feat_precap_start,
	.tick = feat_precap_tick,
	.stop = feat_precap_stop,
	.status = feat_precap_status,
};
