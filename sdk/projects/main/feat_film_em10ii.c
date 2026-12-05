/*
 * main: the film look on the HUD: its tag ("P400"), with the warmth when it is not 0 ("P400+2",
 * "W+2" without a look), while option "Film tag" is on. Yellow while the whole look applies; white
 * while its tint, tone or curve waits for the image-processing hooks (main_imgpro.c: shortly
 * after power-on in a live-view pause, or at the first visit to playback). The state is in the
 * ink, not in an extra character: a glyph the UI font lacks would make the text refuse to render.
 * One LV line in the second column (main_layout.h); the HUD draws only on the INFO screens.
 */
#include "main.h"
#include "main_film.h"
#include "main_imgpro.h"

#if MAIN_HUD
#define FEAT_FILM_NONE 0xFFFFFFFFu
#define FEAT_FILM_TEXT_MAX 8u		/* tag (4) + sign + digit + NUL, with room */

struct feat_film_state {
	struct fovea_hud_elem elem;
	uint32_t shown;			/* pending << 16 | id << 8 | (warmth + 0x80) on screen,
					   FEAT_FILM_NONE hidden */
	uint32_t changes;		/* tags drawn or hidden */
	uint32_t refused;		/* renders refused by the library */
	uint32_t cut;			/* tags drawn without the warmth: the full text was refused */
	int last_err;			/* the last refusal's error */
};

static struct feat_film_state feat_film_st = {
	.elem = {
		.x = MAIN_LAYOUT_FILM_X,
		.y = MAIN_LAYOUT_FILM_Y,
		.w = MAIN_LAYOUT_FILM_W,
		.h = FOVEA_HUD_LV_LINE_H,
		.bg = MAIN_LAYOUT_BG,
		.align = MAIN_LAYOUT_ALIGN,
		.style = MAIN_LAYOUT_STYLE,
		.ink = FOVEA_HUD_YELLOW,
	},
	.shown = FEAT_FILM_NONE,
};

static FOVEA_LOG_MODULE(feat_film_log, "filmhud", FOVEA_LOG_INFO);
/* Log arguments are formatted at flush time: %s only with static strings (the tags), never the
   stack text (an 84-px warning logged an empty name, camera 2026-11-24). */

static const uint8_t feat_film_inks[2][3] = { FOVEA_HUD_YELLOW, FOVEA_HUD_WHITE };

/* The tag of look id with warmth w ("" when neither is set). */
static void feat_film_text(char *s, unsigned int id, int32_t w)
{
	const char *t = id ? main_film_tag(id) : "W";
	unsigned int n = 0;

	if (!id && !w) {
		s[0] = 0;
		return;
	}
	while (*t && n < FEAT_FILM_TEXT_MAX - 3)
		s[n++] = *t++;
	if (w) {
		s[n++] = w > 0 ? '+' : '-';
		s[n++] = (char)('0' + (w > 0 ? w : -w));
	}
	s[n] = 0;
}

/* Every tag with the widest warmth should fit the element; one that does not is drawn without its
   warmth. Logged only: a text the font cannot render is refused (and logged) when drawn. */
static void feat_film_check_widths(void)
{
	const struct feat_film_state *st = &feat_film_st;
	char s[FEAT_FILM_TEXT_MAX];
	unsigned int wide = 0, bad = 0;

	for (unsigned int i = 1; i < main_film_count(); i++) {
		int w;

		feat_film_text(s, i, -5);
		w = fovea_hud_text_width(MAIN_LAYOUT_STYLE, s);
		if (w < 0 && bad++ == 0)
			fovea_log_warn(&feat_film_log, "%s-5: width %d", main_film_tag(i), w);
		if (w >= 0 && w + FOVEA_HUD_LV_MARGIN > st->elem.w && wide++ == 0)
			fovea_log_warn(&feat_film_log, "%s-5: %d px > %d", main_film_tag(i), w, st->elem.w);
	}
	if (wide || bad)
		fovea_log_warn(&feat_film_log, "%u tags too wide with a warmth, %u not measured",
				wide, bad);
}

static int feat_film_start(void)
{
	struct feat_film_state *st = &feat_film_st;
	int r;

	feat_film_check_widths();
	r = fovea_hud_add(&st->elem);
	if (r)
		fovea_log_err(&feat_film_log, "hud add %d", r);
	else
		fovea_log_info(&feat_film_log, "tag %dx%d at (%d,%d)", st->elem.w, st->elem.h,
				st->elem.x, st->elem.y);
	return r;
}

static void feat_film_hide(void)
{
	struct feat_film_state *st = &feat_film_st;

	if (st->shown == FEAT_FILM_NONE)
		return;
	fovea_hud_hide(&st->elem);
	st->shown = FEAT_FILM_NONE;
	st->changes++;
}

static void feat_film_tick(void)
{
	struct feat_film_state *st = &feat_film_st;
	unsigned int id = main_film_cur();
	int32_t w = main_film_warmth();
	bool pending = main_imgpro_pending();
	uint32_t key = (uint32_t)pending << 16 | (uint32_t)id << 8 | (uint32_t)(w + 0x80);
	char s[FEAT_FILM_TEXT_MAX];
	int r;

	feat_film_text(s, id, w);
	if (!main_film_tag_shown() || !s[0]) {
		feat_film_hide();
		return;
	}
	if (key == st->shown)
		return;
	for (unsigned int i = 0; i < 3; i++)
		st->elem.ink[i] = feat_film_inks[pending][i];
	r = fovea_hud_text(&st->elem, s);
	if (r && id && w) {
		feat_film_text(s, id, 0);	/* the tag alone */
		r = fovea_hud_text(&st->elem, s);
		st->cut += r == 0;
	}
	if (r) {
		/* retried every tick: log the first and each new error */
		if (st->refused++ == 0 || r != st->last_err)
			fovea_log_warn(&feat_film_log, "tag %s warmth %d not drawn: %d",
					id ? main_film_tag(id) : "W", w, r);
		st->last_err = r;
		return;
	}
	if (st->shown == FEAT_FILM_NONE || (st->shown >> 8 & 0xFFu) != id)
		fovea_log_info(&feat_film_log, "tag %s warmth %d%s", id ? main_film_tag(id) : "W", w,
				pending ? " (tone waits)" : "");
	st->shown = key;
	st->changes++;
}

static void feat_film_stop(void)
{
	feat_film_hide();
}

static void feat_film_status(void)
{
	const struct feat_film_state *st = &feat_film_st;

	fovea_log_info(&feat_film_log, "film tag %s shown %08x changes %u", main_film_name(),
			st->shown, st->changes);
	if (st->refused || st->cut)
		fovea_log_warn(&feat_film_log, "  refused %u (last %d) cut %u", st->refused,
				st->last_err, st->cut);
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
#endif
