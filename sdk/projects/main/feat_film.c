/*
 * main: the film look on the HUD. A tag (e.g. "P400") in the left column under the depth of field
 * block while a look is on and option "Film tag" is on, and for 2 s after any Film change the
 * look's full name ("Portra 400 +2" with warmth) centred in the live view, so that a look stepped
 * with Fn can be read without the menu.
 *
 * Positions (main_layout.h) follow the left column's rhythm and the live view's middle; they are
 * not checked against a camera OSD dump yet.
 */
#include "main.h"
#include "main_film.h"
#include "main_panel.h"

#define FEAT_FILM_TOAST_TICKS (2000u / (MAIN_SLOW * MAIN_TICK_MS))
#define FEAT_FILM_NONE 0xFFu
#define FEAT_FILM_TOAST_MAX 20u		/* label (14) + " +5" / " -5" + NUL, with room */

struct feat_film_state {
	struct fenykl_hud_elem tag, toast;
	bool tag_added, toast_added;
	uint8_t tag_shown;		/* look id on screen, FEAT_FILM_NONE while hidden */
	uint32_t seq;			/* main_film_seq at the last tick */
	unsigned int toast_left;	/* ticks the toast stays */
	uint32_t toasts, refused;
};

static struct feat_film_state feat_film_st = {
	.tag = {
		.x = MAIN_LAYOUT_FILM_X,
		.y = MAIN_LAYOUT_FILM_Y,
		.w = MAIN_LAYOUT_FILM_W,
		.h = FENYKL_HUD_LV_LINE_H,
		.bg = MAIN_LAYOUT_BG,
		.align = MAIN_LAYOUT_ALIGN,
		.style = MAIN_LAYOUT_STYLE,
		.ink = FENYKL_HUD_YELLOW,
	},
	.toast = {
		.x = MAIN_LAYOUT_FILM_TOAST_X,
		.y = MAIN_LAYOUT_FILM_TOAST_Y,
		.w = MAIN_LAYOUT_FILM_TOAST_W,
		.h = FENYKL_HUD_LV_LINE_H,
		.bg = MAIN_LAYOUT_BG,
		.align = FENYKL_HUD_CENTER,
		.style = MAIN_LAYOUT_STYLE,
		.ink = FENYKL_HUD_WHITE,
		.lazy = true,	/* two 16 KiB pool blocks for a 2 s toast: only while shown */
	},
	.tag_shown = FEAT_FILM_NONE,
};

static FENYKL_LOG_MODULE(feat_film_log, "filmhud", FENYKL_LOG_INFO);

/* Each look's tag must fit the column; one that does not is logged and shown cut by the library. */
static void feat_film_check_widths(void)
{
	struct feat_film_state *st = &feat_film_st;

	for (unsigned int i = 1; i < main_film_count(); i++) {
		int w = fenykl_hud_text_width(MAIN_LAYOUT_STYLE, main_film_tag(i));
		int tw = fenykl_hud_text_width(MAIN_LAYOUT_STYLE, main_film_label(i));

		if (w + FENYKL_HUD_LV_MARGIN > st->tag.w)
			fenykl_log_warn(&feat_film_log, "tag %s: %d px > %d", main_film_tag(i), w,
					st->tag.w);
		if (tw + 2 * FENYKL_HUD_LV_MARGIN > st->toast.w)
			fenykl_log_warn(&feat_film_log, "label %s: %d px > %d", main_film_label(i), tw,
					st->toast.w);
	}
}

static int feat_film_start(void)
{
	struct feat_film_state *st = &feat_film_st;
	int r = fenykl_hud_add(&st->tag);

	if (r)
		fenykl_log_err(&feat_film_log, "tag add %d", r);
	else
		st->tag_added = true;
	r = fenykl_hud_add(&st->toast);
	if (r)
		fenykl_log_err(&feat_film_log, "toast add %d", r);
	else
		st->toast_added = true;
	st->seq = main_film_seq();
	feat_film_check_widths();
	fenykl_log_info(&feat_film_log, "tag %dx%d at (%d,%d)", st->tag.w, st->tag.h, st->tag.x,
			st->tag.y);
	return st->tag_added || st->toast_added ? 0 : r;
}

static void feat_film_tag_hide(void)
{
	struct feat_film_state *st = &feat_film_st;

	if (st->tag_shown == FEAT_FILM_NONE)
		return;
	fenykl_hud_hide(&st->tag);
	st->tag_shown = FEAT_FILM_NONE;
}

static void feat_film_toast_text(char *s, unsigned int id, int32_t warm)
{
	const char *l = main_film_label(id);
	unsigned int n = 0;

	while (*l && n < FEAT_FILM_TOAST_MAX - 4)
		s[n++] = *l++;
	if (warm) {
		s[n++] = ' ';
		s[n++] = warm > 0 ? '+' : '-';
		s[n++] = (char)('0' + (warm > 0 ? warm : -warm));
	}
	s[n] = 0;
}

static void feat_film_tick(void)
{
	struct feat_film_state *st = &feat_film_st;
	unsigned int id = main_film_cur();
	uint32_t seq = main_film_seq();
	char text[FEAT_FILM_TOAST_MAX];

	if (main_panel_is_open()) {
		/* the panel shows the change: no toast over it */
		if (st->toast_left) {
			fenykl_hud_hide(&st->toast);
			st->toast_left = 0;
		}
	} else if (st->toast_added && seq != st->seq) {
		feat_film_toast_text(text, id, main_film_warmth());
		if (fenykl_hud_text(&st->toast, text) == 0) {
			st->toast_left = FEAT_FILM_TOAST_TICKS;
			st->toasts++;
		} else if (st->refused++ == 0) {
			fenykl_log_warn(&feat_film_log, "toast %s not drawn", main_film_label(id));
		}
	} else if (st->toast_left && --st->toast_left == 0) {
		fenykl_hud_hide(&st->toast);
	}
	st->seq = seq;

	if (!st->tag_added)
		return;
	if (!id || !main_film_tag_shown()) {
		feat_film_tag_hide();
		return;
	}
	if (id == st->tag_shown)
		return;
	if (fenykl_hud_text(&st->tag, main_film_tag(id)) == 0)
		st->tag_shown = (uint8_t)id;
	else if (st->refused++ == 0)
		fenykl_log_warn(&feat_film_log, "tag %s not drawn", main_film_tag(id));
}

static void feat_film_stop(void)
{
	struct feat_film_state *st = &feat_film_st;

	feat_film_tag_hide();
	if (st->toast_left) {
		fenykl_hud_hide(&st->toast);
		st->toast_left = 0;
	}
}

static void feat_film_status(void)
{
	const struct feat_film_state *st = &feat_film_st;

	fenykl_log_info(&feat_film_log, "look %s tag %u toasts %u refused %u", main_film_name(),
			st->tag_shown, st->toasts, st->refused);
}

const struct main_feat feat_film = {
	.name = "film",
	.log = &feat_film_log,
	.period = MAIN_SLOW,
	.start = feat_film_start,
	.tick = feat_film_tick,
	.stop = feat_film_stop,
	.status = feat_film_status,
};
