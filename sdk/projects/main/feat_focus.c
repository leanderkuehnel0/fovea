/*
 * main: focus distance element. Reads the focus distance twice per tick, filters
 * (feat_focus_filter.c), formats (main_fmt.c) and renders on change only, under an "FD" label
 * like the DoF element's.
 */
#include "main.h"
#include "main_fmt.h"
#include "feat_focus_filter.h"
#include <body.h>

#define FEAT_FOCUS_PAIR_MS 2		/* between the two reads */
#define FEAT_FOCUS_LABEL "FD\n"
#define FEAT_FOCUS_TEXT_SIZE (sizeof(FEAT_FOCUS_LABEL) - 1 + MAIN_FMT_DIST_SIZE)

struct feat_focus_state {
	struct fovea_hud_elem elem;
	struct feat_focus_filter filter;
	char text[FEAT_FOCUS_TEXT_SIZE];
	uint32_t changes;	/* values drawn */
	uint32_t refused;	/* renders refused by the library (font or glyph) */
	uint32_t read;		/* first read of the tick last logged */
};

static struct feat_focus_state feat_focus_st = {
	.elem = {
		.x = MAIN_LAYOUT_X,
		.y = MAIN_LAYOUT_FOCUS_Y,
		.w = MAIN_LAYOUT_W,
		.h = MAIN_LAYOUT_FOCUS_H,
		.bg = MAIN_LAYOUT_BG,
		.align = MAIN_LAYOUT_ALIGN,
		.style = MAIN_LAYOUT_STYLE,
		.ink = FOVEA_HUD_WHITE,
		.lazy = true,	/* two 16 KiB pool blocks: none while hidden (manual lens, option off) */
	},
	.text = FEAT_FOCUS_LABEL,
};

static FOVEA_LOG_MODULE(feat_focus_log, "focus", FOVEA_LOG_INFO);

FOVEA_CFG_BOOL(feat_focus_show, "main.focus.show", "Focus distance", &main_grp_hud, 1);

/* Focus distance in mm, FEAT_FOCUS_HIDDEN without a lens */
uint32_t feat_focus_read(void)
{
	if (!fovea_lens_attached())
		return FEAT_FOCUS_HIDDEN;
	return fovea_lens_focus_mm();
}

/* Width of the widest line of any main_fmt_dist text in the layout style, or FOVEA_HUD_E*.
   Digits are drawn with the widest digit. */
static int feat_focus_widest(void)
{
	static const char *const forms[] = {
		"##\nmm", "##.#\ncm", "#.##\nm", "##.#\nm", "###\nm",
		"#.##\nkm", "##.#\nkm", "####\nkm", "inf",
	};
	char digit = '0';
	int digit_w = 0, widest = 0;

	for (char c = '0'; c <= '9'; c++) {
		const char s[2] = { c, 0 };
		int w = fovea_hud_text_width(MAIN_LAYOUT_STYLE, s);

		if (w < 0)
			return w;
		if (w > digit_w)
			digit = c, digit_w = w;
	}
	for (unsigned int f = 0; f < sizeof(forms) / sizeof(forms[0]); f++) {
		char s[FOVEA_HUD_TEXT_MAX + 1];
		unsigned int i;
		int w;

		for (i = 0; forms[f][i]; i++)
			s[i] = forms[f][i] == '#' ? digit : forms[f][i];
		s[i] = 0;
		w = fovea_hud_text_width(MAIN_LAYOUT_STYLE, s);
		if (w < 0)
			return w;
		if (w > widest)
			widest = w;
	}
	return widest;
}

/* Adds e for a label line over any main_fmt_dist text, after checking that both fit */
int feat_focus_add(struct fovea_hud_elem *e, const char *label,
		   const struct fovea_log_module *log)
{
	int w = feat_focus_widest(), lw = fovea_hud_text_width(MAIN_LAYOUT_STYLE, label);
	int r;

	if (w < 0 || lw < 0) {
		fovea_log_err(log, "text width %d/%d: no usable font", w, lw);
		return w < 0 ? w : lw;
	}
	if (lw > w)
		w = lw;
	if (w + FOVEA_HUD_LV_MARGIN > e->w) {
		fovea_log_err(log, "widest text %d px does not fit the %d px element", w, e->w);
		return FOVEA_HUD_EGLYPH;
	}
	r = fovea_hud_add(e);
	fovea_log_info(log, "element %dx%d at (%d,%d)", e->w, e->h, e->x, e->y);
	if (r)
		fovea_log_err(log, "hud add %d", r);
	return r;
}

/* The lens readings once, raw, for the log: they check the body's lens group. */
static int feat_focus_start(void)
{
	fovea_log_info(&feat_focus_log, "lens attached %u focal %u av %u iris %x",
			fovea_lens_attached(), fovea_lens_focal_mm(), fovea_lens_av(),
			fovea_lens_iris_av());
	fovea_log_info(&feat_focus_log, "lens obj_dst %u", fovea_lens_focus_mm());
	return feat_focus_add(&feat_focus_st.elem, FEAT_FOCUS_LABEL, &feat_focus_log);
}

static void feat_focus_tick(void)
{
	struct feat_focus_state *st = &feat_focus_st;
	uint32_t a, b, v;
	int r;

	a = feat_focus_read();
	fovea_task_sleep(FEAT_FOCUS_PAIR_MS);
	b = feat_focus_read();
	if (a != st->read) {
		st->read = a;
		fovea_log_dbg(&feat_focus_log, "read %u, %u", a, b);
	}
	if (!feat_focus_filter(&st->filter, a, b, feat_focus_show, &v))
		return;
	if (v == FEAT_FOCUS_HIDDEN) {
		fovea_hud_hide(&st->elem);
		st->filter.shown = v;
		fovea_log_dbg(&feat_focus_log, "hidden (lens %u, show %d)",
			       fovea_lens_attached(), feat_focus_show);
		return;
	}
	main_fmt_dist(st->text + sizeof(FEAT_FOCUS_LABEL) - 1, v);
	r = fovea_hud_text(&st->elem, st->text);
	if (r) {
		/* retried every tick: log the first only */
		if (st->refused++ == 0)
			fovea_log_warn(&feat_focus_log, "%u mm not drawn: %d", v, r);
		return;
	}
	st->filter.shown = v;
	st->changes++;
	fovea_log_dbg(&feat_focus_log, "%u mm", v);
}

static void feat_focus_stop(void)
{
	fovea_hud_hide(&feat_focus_st.elem);
	feat_focus_st.filter.shown = FEAT_FOCUS_HIDDEN;
}

static void feat_focus_status(void)
{
	const struct feat_focus_state *st = &feat_focus_st;

	fovea_log_info(&feat_focus_log, "shown %u changes %u unstable %u held %u", st->filter.shown,
			st->changes, st->filter.unstable, st->filter.held);
	if (st->refused)
		fovea_log_warn(&feat_focus_log, "refused %u", st->refused);
}

const struct main_feat feat_focus = {
	.name = "focus",
	.log = &feat_focus_log,
	.period = MAIN_SLOW,
	.start = feat_focus_start,
	.tick = feat_focus_tick,
	.stop = feat_focus_stop,
	.status = feat_focus_status,
};
