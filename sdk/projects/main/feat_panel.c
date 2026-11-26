/*
 * main: the film quick panel. With option "Fn button" on "Film panel", a short Fn press in live
 * view opens a card in the middle of the screen:
 *
 *        Look  < Portra 400 >        the selected row carries the arrows
 *    Strength      100%
 *      Warmth       +1
 *       Grain     Medium
 *  Grain size      Fine
 *
 * UP / DOWN pick a row (wrapping), LEFT / RIGHT change its option through fenykl_cfg_set, so a
 * change is saved like one made in the menu, and the look shows in live view at once. OK, MENU,
 * INFO, Fn or a half press close it (a half press still focuses: it is not claimed), and so do
 * leaving live view, a screen without the HUD, and MAIN_PANEL_IDLE_MS without a key.
 *
 * Keys: a key handler of the key layer (sdk/docs/key.md) claims the arrows, OK, MENU and INFO only
 * while the panel is open in live view, and queues them for the plugin task; the task applies them,
 * because fenykl_cfg_set and the HUD calls are task-only. Fn is the Fn override's (main_fn.c), whose
 * film action toggles the panel. Not checked on the camera: the stock hold behaviour of the arrows
 * in live view (key.md 3.1); a held arrow is taken as one step.
 *
 * Drawing: four HUD elements side by side make one translucent card (labels right-aligned, the
 * left arrow, the values centred in yellow, the right arrow), each a five-line LV-style text. They
 * are lazy (hud.h): the labels and values take two 16 KiB firmware pool blocks each, of 40 for the
 * whole camera, and held for good they leave the firmware fewer for playback and live view's
 * restart (the suspected cause of a crash on the way back from playback, camera 2026-11-17), so
 * the card has bitmaps only while open.
 */
#include "main.h"
#include "main_film.h"
#include "main_layout.h"
#include "main_panel.h"
#include <key.h>

#if MAIN_PANEL

#define MAIN_PANEL_IDLE_MS 10000u	/* closes after this long without a key */
#define FEAT_PANEL_ROWS 5u
#define FEAT_PANEL_IDLE_TICKS (MAIN_PANEL_IDLE_MS / MAIN_TICK_MS)
#define FEAT_PANEL_Q 8u			/* keys queued by the hook, a power of two */
#define FEAT_PANEL_VALUE_MAX 16u	/* one value's text */
#define FEAT_PANEL_TEXT_MAX (FEAT_PANEL_ROWS * (FEAT_PANEL_VALUE_MAX + 1u))

extern const struct fenykl_cfg_opt fenykl_cfg_main_film_id, fenykl_cfg_main_film_pct,
	fenykl_cfg_main_film_warm, fenykl_cfg_main_grain_level, fenykl_cfg_main_grain_size;

struct feat_panel_row {
	const char *label;
	const struct fenykl_cfg_opt *opt;
	const char *unit;	/* INT: after the number */
	bool sign;		/* INT: "+" before positive values */
};

static const struct feat_panel_row feat_panel_rows[FEAT_PANEL_ROWS] = {
	{ "Look", &fenykl_cfg_main_film_id, NULL, false },
	{ "Strength", &fenykl_cfg_main_film_pct, "%", false },
	{ "Warmth", &fenykl_cfg_main_film_warm, NULL, true },
	{ "Grain", &fenykl_cfg_main_grain_level, NULL, false },
	{ "Grain size", &fenykl_cfg_main_grain_size, NULL, false },
};

enum { FEAT_PANEL_LABELS, FEAT_PANEL_LARROW, FEAT_PANEL_VALUES, FEAT_PANEL_RARROW, FEAT_PANEL_N };

#define FEAT_PANEL_ELEM(ex, ew, al, ik)						\
	{									\
		.x = (ex), .y = MAIN_LAYOUT_PANEL_Y, .w = (ew), .h = MAIN_LAYOUT_PANEL_H,	\
		.bg = FENYKL_HUD_TRANSLUCENT, .align = (al), .style = FENYKL_HUD_LV,	\
		.ink = ik, .lazy = true,					\
	}

struct feat_panel_state {
	struct fenykl_hud_elem e[FEAT_PANEL_N];
	bool added;
	volatile bool open;		/* read by the key hook */
	unsigned int sel;		/* selected row, kept between openings */
	unsigned int idle;		/* ticks since the last key */
	bool redraw;
	int32_t shown[FEAT_PANEL_ROWS];	/* values on screen */
	unsigned int shown_sel;
	/* keys from the hook: written at head by the hook, taken at tail by the task */
	volatile uint8_t q[FEAT_PANEL_Q];
	volatile uint32_t head;
	uint32_t tail;
	uint32_t opens, keys, sets, set_fail, dropped, draw_fail;
};

static struct feat_panel_state feat_panel_st = {
	.e = {
		[FEAT_PANEL_LABELS] = FEAT_PANEL_ELEM(MAIN_LAYOUT_PANEL_X, MAIN_LAYOUT_PANEL_LABEL_W,
						      FENYKL_HUD_RIGHT, FENYKL_HUD_WHITE),
		[FEAT_PANEL_LARROW] = FEAT_PANEL_ELEM(MAIN_LAYOUT_PANEL_X + MAIN_LAYOUT_PANEL_LABEL_W,
						      MAIN_LAYOUT_PANEL_ARROW_W, FENYKL_HUD_CENTER,
						      FENYKL_HUD_WHITE),
		[FEAT_PANEL_VALUES] = FEAT_PANEL_ELEM(MAIN_LAYOUT_PANEL_X + MAIN_LAYOUT_PANEL_LABEL_W +
							      MAIN_LAYOUT_PANEL_ARROW_W,
						      MAIN_LAYOUT_PANEL_VALUE_W, FENYKL_HUD_CENTER,
						      FENYKL_HUD_YELLOW),
		[FEAT_PANEL_RARROW] = FEAT_PANEL_ELEM(MAIN_LAYOUT_PANEL_X + MAIN_LAYOUT_PANEL_LABEL_W +
							      MAIN_LAYOUT_PANEL_ARROW_W +
							      MAIN_LAYOUT_PANEL_VALUE_W,
						      MAIN_LAYOUT_PANEL_ARROW_W, FENYKL_HUD_CENTER,
						      FENYKL_HUD_WHITE),
	},
};

static FENYKL_LOG_MODULE(feat_panel_log, "panel", FENYKL_LOG_INFO);

bool main_panel_is_open(void)
{
	return feat_panel_st.open;
}

/* --- key hook (ui_key_task): cheap, no task-only calls --- */

static bool feat_panel_live(uint16_t gui)
{
	return FENYKL_GUI_SUPER(gui) == FENYKL_GUI_SS_REC;
}

static bool feat_panel_claim(enum fenykl_key key, uint16_t gui, void *arg)
{
	(void)arg;
	return feat_panel_st.open && key != FENYKL_KEY_HALF && feat_panel_live(gui);
}

static void feat_panel_push(enum fenykl_key key)
{
	struct feat_panel_state *st = &feat_panel_st;
	uint32_t h = st->head;

	if (h - st->tail >= FEAT_PANEL_Q) {
		st->dropped++;
		return;
	}
	st->q[h & (FEAT_PANEL_Q - 1u)] = (uint8_t)key;
	st->head = h + 1u;		/* one word store: the task sees the key, then the head */
}

static void feat_panel_on_key(const struct fenykl_key_event *ev, void *arg)
{
	(void)arg;
	if (ev->kind == FENYKL_KEY_SHORT || ev->kind == FENYKL_KEY_LONG)
		feat_panel_push(ev->key);
	else if (ev->kind == FENYKL_KEY_PRESS && ev->key == FENYKL_KEY_HALF && feat_panel_st.open)
		feat_panel_push(FENYKL_KEY_HALF);
}

static struct fenykl_key_handler feat_panel_key = {
	.name = "panel",
	.keys = FENYKL_KEY_BIT(FENYKL_KEY_UP) | FENYKL_KEY_BIT(FENYKL_KEY_DOWN) |
		FENYKL_KEY_BIT(FENYKL_KEY_LEFT) | FENYKL_KEY_BIT(FENYKL_KEY_RIGHT) |
		FENYKL_KEY_BIT(FENYKL_KEY_OK) | FENYKL_KEY_BIT(FENYKL_KEY_MENU) |
		FENYKL_KEY_BIT(FENYKL_KEY_INFO) | FENYKL_KEY_BIT(FENYKL_KEY_HALF),
	.claim = feat_panel_claim,
	.on = feat_panel_on_key,
	.enabled = true,
};

/* --- plugin task --- */

static void feat_panel_append(char *s, unsigned int *n, unsigned int max, const char *t)
{
	while (*t && *n + 1 < max)
		s[(*n)++] = *t++;
	s[*n] = 0;
}

static void feat_panel_value_text(const struct feat_panel_row *r, int32_t v, char *s)
{
	const struct fenykl_cfg_opt *o = r->opt;
	unsigned int n = 0;
	char num[12];

	s[0] = 0;
	switch (o->type) {
	case FENYKL_CFG_BOOL:
		feat_panel_append(s, &n, FEAT_PANEL_VALUE_MAX, v ? "On" : "Off");
		break;
	case FENYKL_CFG_ENUM:
		feat_panel_append(s, &n, FEAT_PANEL_VALUE_MAX,
				  o->texts ? o->texts[v] : o->names[v]);
		break;
	default:
		fenykl_sprintf(num, r->sign && v > 0 ? "+%d" : "%d", v);
		feat_panel_append(s, &n, FEAT_PANEL_VALUE_MAX, num);
		if (r->unit)
			feat_panel_append(s, &n, FEAT_PANEL_VALUE_MAX, r->unit);
		break;
	}
}

static void feat_panel_hide(struct feat_panel_state *st)
{
	for (unsigned int i = 0; i < FEAT_PANEL_N; i++)
		fenykl_hud_hide(&st->e[i]);
}

static void feat_panel_close(struct feat_panel_state *st, const char *why)
{
	if (!st->open)
		return;
	st->open = false;
	feat_panel_hide(st);
	fenykl_log_info(&feat_panel_log, "closed (%s)", why);
}

static int feat_panel_draw(struct feat_panel_state *st)
{
	char labels[FEAT_PANEL_TEXT_MAX], values[FEAT_PANEL_TEXT_MAX], v[FEAT_PANEL_VALUE_MAX];
	char left[2 * FEAT_PANEL_ROWS], right[2 * FEAT_PANEL_ROWS];
	unsigned int nl = 0, nv = 0, na = 0;
	int r = 0;

	for (unsigned int i = 0; i < FEAT_PANEL_ROWS; i++) {
		const struct feat_panel_row *row = &feat_panel_rows[i];

		st->shown[i] = *row->opt->value;
		feat_panel_value_text(row, st->shown[i], v);
		if (i) {
			feat_panel_append(labels, &nl, sizeof(labels), "\n");
			feat_panel_append(values, &nv, sizeof(values), "\n");
			left[na] = right[na] = '\n';
			na++;
		} else {
			labels[0] = values[0] = 0;
		}
		feat_panel_append(labels, &nl, sizeof(labels), row->label);
		feat_panel_append(values, &nv, sizeof(values), v);
		if (i == st->sel) {
			left[na] = '<';
			right[na] = '>';
			na++;
		}
	}
	left[na] = right[na] = 0;
	st->shown_sel = st->sel;
	r |= fenykl_hud_text(&st->e[FEAT_PANEL_LABELS], labels);
	r |= fenykl_hud_text(&st->e[FEAT_PANEL_LARROW], left);
	r |= fenykl_hud_text(&st->e[FEAT_PANEL_VALUES], values);
	r |= fenykl_hud_text(&st->e[FEAT_PANEL_RARROW], right);
	if (r && st->draw_fail++ == 0)
		fenykl_log_warn(&feat_panel_log, "draw failed %d", r);
	return r;
}

void main_panel_toggle(void)
{
	struct feat_panel_state *st = &feat_panel_st;

	if (!st->added)
		return;
	if (st->open) {
		feat_panel_close(st, "Fn");
		return;
	}
	if (!feat_panel_live(fenykl_gui_state()) || !fenykl_hud_visible()) {
		fenykl_log_info(&feat_panel_log, "Fn: not opened (no HUD on this screen)");
		return;
	}
	st->tail = st->head;		/* keys from before the opening do not count */
	st->idle = 0;
	if (feat_panel_draw(st)) {
		feat_panel_hide(st);	/* columns drawn before the failure, and their bitmaps */
		return;
	}
	st->open = true;
	st->opens++;
	fenykl_log_info(&feat_panel_log, "opened on %s", feat_panel_rows[st->sel].label);
}

/* LEFT (-1) or RIGHT (+1) on the selected row. */
static void feat_panel_change(struct feat_panel_state *st, int dir)
{
	const struct fenykl_cfg_opt *o = feat_panel_rows[st->sel].opt;
	int32_t v = *o->value, nv;
	int r;

	if (o->type == FENYKL_CFG_BOOL) {
		nv = !v;
	} else if (o->type == FENYKL_CFG_ENUM) {
		int32_t n = o->max - o->min + 1;

		nv = o->min + ((v - o->min + dir) % n + n) % n;	/* wraps */
	} else {
		nv = v + dir * o->step;
		nv = nv < o->min ? o->min : nv > o->max ? o->max : nv;
	}
	if (nv == v)
		return;
	r = fenykl_cfg_set(o, nv);
	if (r) {
		st->set_fail++;
		fenykl_log_err(&feat_panel_log, "set %s = %d: %d", o->name, nv, r);
	} else {
		st->sets++;
	}
}

static void feat_panel_key_task(struct feat_panel_state *st, enum fenykl_key key)
{
	st->keys++;
	st->idle = 0;
	switch (key) {
	case FENYKL_KEY_UP:
		st->sel = (st->sel + FEAT_PANEL_ROWS - 1u) % FEAT_PANEL_ROWS;
		break;
	case FENYKL_KEY_DOWN:
		st->sel = (st->sel + 1u) % FEAT_PANEL_ROWS;
		break;
	case FENYKL_KEY_LEFT:
		feat_panel_change(st, -1);
		break;
	case FENYKL_KEY_RIGHT:
		feat_panel_change(st, 1);
		break;
	case FENYKL_KEY_HALF:
		feat_panel_close(st, "half press");
		break;
	default:		/* OK, MENU, INFO */
		feat_panel_close(st, "key");
		break;
	}
}

static void feat_panel_tick(void)
{
	struct feat_panel_state *st = &feat_panel_st;
	bool changed = false;

	if (!st->added)
		return;
	while (st->tail != st->head) {
		enum fenykl_key key = (enum fenykl_key)st->q[st->tail & (FEAT_PANEL_Q - 1u)];

		st->tail++;
		if (st->open)
			feat_panel_key_task(st, key);
	}
	if (!st->open)
		return;
	if (!feat_panel_live(fenykl_gui_state()) || !fenykl_hud_visible()) {
		feat_panel_close(st, "left live view");
		return;
	}
	if (++st->idle >= FEAT_PANEL_IDLE_TICKS) {
		feat_panel_close(st, "idle");
		return;
	}
	for (unsigned int i = 0; i < FEAT_PANEL_ROWS; i++)
		changed |= st->shown[i] != *feat_panel_rows[i].opt->value;
	if (changed || st->shown_sel != st->sel)
		feat_panel_draw(st);
}

/* Every value of every row must fit its column; one that does not is logged (the library cuts it). */
static void feat_panel_check_widths(struct feat_panel_state *st)
{
	char v[FEAT_PANEL_VALUE_MAX];

	for (unsigned int i = 0; i < FEAT_PANEL_ROWS; i++) {
		const struct feat_panel_row *row = &feat_panel_rows[i];
		int lw = fenykl_hud_text_width(FENYKL_HUD_LV, row->label);

		if (lw + FENYKL_HUD_LV_MARGIN > st->e[FEAT_PANEL_LABELS].w)
			fenykl_log_warn(&feat_panel_log, "label %s: %d px", row->label, lw);
		for (int32_t x = row->opt->min; x <= row->opt->max; x += row->opt->step) {
			int w;

			feat_panel_value_text(row, x, v);
			w = fenykl_hud_text_width(FENYKL_HUD_LV, v);
			if (w + 2 * FENYKL_HUD_LV_MARGIN > st->e[FEAT_PANEL_VALUES].w)
				fenykl_log_warn(&feat_panel_log, "value %s: %d px > %d", v, w,
						st->e[FEAT_PANEL_VALUES].w);
		}
	}
}

static int feat_panel_start(void)
{
	struct feat_panel_state *st = &feat_panel_st;
	int r = 0;

	for (unsigned int i = 0; i < FEAT_PANEL_N && !r; i++)
		r = fenykl_hud_add(&st->e[i]);
	if (r) {
		fenykl_log_err(&feat_panel_log, "add %d: no panel", r);
		return r;
	}
	r = fenykl_key_add(&feat_panel_key);
	if (!r)
		r = fenykl_key_install();
	if (r) {
		fenykl_log_err(&feat_panel_log, "keys %d: no panel", r);
		return r;
	}
	st->added = true;
	feat_panel_check_widths(st);
	fenykl_log_info(&feat_panel_log, "panel %dx%d at (%d,%d)",
			MAIN_LAYOUT_PANEL_LABEL_W + 2 * MAIN_LAYOUT_PANEL_ARROW_W +
				MAIN_LAYOUT_PANEL_VALUE_W,
			MAIN_LAYOUT_PANEL_H, MAIN_LAYOUT_PANEL_X, MAIN_LAYOUT_PANEL_Y);
	return 0;
}

static void feat_panel_stop(void)
{
	feat_panel_close(&feat_panel_st, "stop");
}

static void feat_panel_status(void)
{
	const struct feat_panel_state *st = &feat_panel_st;

	fenykl_log_info(&feat_panel_log, "panel %s: opens %u keys %u sets %u", st->open ? "open" : "closed",
			st->opens, st->keys, st->sets);
	fenykl_log_info(&feat_panel_log, "  set_fail %u dropped %u draw_fail %u", st->set_fail,
			st->dropped, st->draw_fail);
}

const struct main_feat feat_panel = {
	.name = "panel",
	.log = &feat_panel_log,
	.period = 1,
	.start = feat_panel_start,
	.tick = feat_panel_tick,
	.stop = feat_panel_stop,
	.status = feat_panel_status,
};

#endif
