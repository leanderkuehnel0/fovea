/*
 * E-M10 II settings tab, option core (sdk/docs/ui.md): the option list and its limits, the values,
 * the cfg calls and the install's start, stock words and saved state. ui_em10ii.c builds the menu
 * tab from the list and edits the values with the stock pickers. The E-PL3 has its own page instead
 * (ui_core_epl3.c).
 */
#include "ui_int.h"

struct fui_state fui;

FOVEA_LOG_MODULE(fovea_ui_log, "ui", FOVEA_LOG_INFO);

/* --- option list --- */

static bool fui_text_ok(const char *s)
{
	unsigned int n = 0;

	while (s[n] && n <= FUI_TEXT_MAX)
		n++;
	return n <= FUI_TEXT_MAX;
}

unsigned int fui_nvalues(const struct fovea_cfg_opt *o)
{
	return o->type == FOVEA_CFG_BOOL ? 2u : (unsigned int)o->max + 1u;
}

unsigned int fui_value(const struct fovea_cfg_opt *o)
{
	int32_t v = *o->value;

	return v >= 0 && (uint32_t)v < fui_nvalues(o) ? (unsigned int)v : 0u;
}

/* An option the tab can show: BOOL, or ENUM with few enough names; labels short enough. */
static bool fui_opt_ok(const struct fovea_cfg_opt *o)
{
	const char *why = NULL;

	if (o->type != FOVEA_CFG_BOOL && o->type != FOVEA_CFG_ENUM)
		why = "not BOOL or ENUM";
	else if (fui_nvalues(o) > FOVEA_UI_VALUES_MAX)
		why = "too many values";
	else if (!fui_text_ok(o->label) || !fui_text_ok(o->group->label))
		why = "label or group name too long";
	for (unsigned int i = 0; !why && o->type == FOVEA_CFG_ENUM && i < fui_nvalues(o); i++)
		if (!fui_text_ok((o->texts ? o->texts : o->names)[i]))
			why = "value name too long";
	if (why)
		fovea_log_err(&fovea_ui_log, "option %s: %s", o->name, why);
	return !why;
}

int fui_collect(const struct fovea_cfg_opt *begin, const struct fovea_cfg_opt *end)
{
	const struct fovea_cfg_group *groups[FOVEA_UI_OPTS_MAX];
	const struct fovea_cfg_opt *o;
	unsigned int n = 0, ng = 0, cells = 0, i;
	bool ok = true;

	for (o = begin; o < end; o++) {
		if (!o->group)
			continue;
		n++;
		cells += fui_nvalues(o);
		ok = fui_opt_ok(o) && ok;
	}
	if (!n || n > FOVEA_UI_OPTS_MAX) {
		fovea_log_err(&fovea_ui_log, "%u options with a group, 1..%u shown", n,
			       FOVEA_UI_OPTS_MAX);
		return FOVEA_UI_EOPTS;
	}
	if (cells > FOVEA_UI_CELLS_MAX) {
		fovea_log_err(&fovea_ui_log, "%u values in all, at most %u", cells,
			       FOVEA_UI_CELLS_MAX);
		return FOVEA_UI_EOPTS;
	}
	if (!ok)
		return FOVEA_UI_EOPTS;
	for (o = begin; o < end; o++) {
		const struct fovea_cfg_group *g = o->group;

		if (!g)
			continue;
		for (i = 0; i < ng && groups[i] != g; i++)
			;
		if (i < ng)
			continue;
		/* sorted by order; equal orders keep link order */
		for (i = ng; i > 0 && groups[i - 1]->order > g->order; i--)
			groups[i] = groups[i - 1];
		groups[i] = g;
		ng++;
	}
	fui.nopts = 0;
	for (i = 0; i < ng; i++)
		for (o = begin; o < end; o++)
			if (o->group == groups[i])
				fui.opts[fui.nopts++] = o;
	return 0;
}

/* An option of the caller's table (fovea_ui_install_opts): stored, never saved. */
static int fui_set_ram(const struct fovea_cfg_opt *o, int32_t v)
{
	int32_t old = *o->value;

	if (v < o->min || v > o->max)
		return FOVEA_CFG_EINVAL;
	*o->value = v;
	if (old != v && o->on_change)
		o->on_change(o, old);
	return 0;
}

void fui_set(const struct fovea_cfg_opt *o, int32_t v)
{
	bool cfg = o >= fovea_cfg_start && o < fovea_cfg_end;
	int r = cfg ? fovea_cfg_set(o, v) : fui_set_ram(o, v);

	if (r) {
		fui.st.set_fail++;
		fovea_log_warn(&fovea_ui_log, "set %s = %d failed: %d", o->name, v, r);
		return;
	}
	fui.st.sets++;
	fovea_log_info(&fovea_ui_log, "set %s = %d", o->name, v);
}

/* --- lifecycle, called by the camera's part --- */

bool fui_count_core(void)
{
	if (FOVEA_CORE_ID() == 0)
		return false;
	fui.st.cpu1_actions++;
	return true;
}

void fui_list_open(void)
{
	struct fovea_cfg_stats cs;

	fovea_cfg_get_stats(&cs);
	fui.fails_at_open = cs.save_fail;
	fui.unsaved = false;
	fui.st.opens++;
}

int fui_prepare(const struct fovea_cfg_opt *begin, const struct fovea_cfg_opt *end)
{
	if (fui.installed)
		return FOVEA_UI_EBUSY;
	return fui_collect(begin, end);
}

int fovea_ui_install(void)
{
	return fovea_ui_install_opts(fovea_cfg_start, fovea_cfg_end);
}

bool fui_check_words(const struct fui_expect *tab, unsigned int n)
{
	bool ok = true;

	for (unsigned int i = 0; i < n; i++) {
		const struct fui_expect *e = &tab[i];
		uint32_t v = e->size == 1 ? fovea_rd8(e->addr) :
			     e->size == 2 ? fovea_rd16(e->addr) : fovea_rd32(e->addr);

		if (v == e->value)
			continue;
		ok = false;
		fovea_log_err(&fovea_ui_log, "stock MISMATCH %s %08x = %x, expected %x", e->what,
			       e->addr, v, e->value);
	}
	return ok;
}

void fui_tick_unsaved(void)
{
	struct fovea_cfg_stats st;
	bool dirty = fovea_cfg_dirty(), unsaved;

	fovea_cfg_get_stats(&st);
	unsaved = dirty && (!fovea_card_io_allowed() || st.save_fail != fui.fails_at_open);
	if (unsaved && !fui.unsaved)
		fovea_log_warn(&fovea_ui_log, "settings not saved: card io %d, save fails %u",
				fovea_card_io_allowed(), st.save_fail);
	fui.unsaved = unsaved;
}

void fovea_ui_get_stats(struct fovea_ui_stats *st)
{
	*st = fui.st;
}
