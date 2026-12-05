/*
 * Settings (sdk/docs/ui.md): the cfg options (cfg.h) in the camera's own menu. Linked into every
 * plugin of a camera with the ui capability. The plugin calls fovea_ui_install and fovea_ui_tick
 * from its task; the menu code runs in the GUI task (CPU0) and calls fovea_cfg_set there.
 *   E-PL3: the last row of Custom menu tab J becomes "Fovea" and opens a page that edits the
 *   options in one scrolling list, drawn by the stock menu list view (lib/ui_core_epl3.c,
 *   ui_epl3.c).
 *   E-M10 II: a native Custom menu tab "L. Fovea" with one stock row per option and an info row,
 *   drawn and edited by the camera's menu code (lib/ui_core_em10ii.c, ui_em10ii.c).
 */
#ifndef _FOVEA_UI_H
#define _FOVEA_UI_H

#include <stdbool.h>
#include <fovea.h>
#include "cfg.h"
#include "log.h"

/* The E-M10 II's limits come first: tests/test_plugin_build.py reads the first definitions. */
#if FOVEA_TARGET_EM10II
#define FOVEA_UI_OPTS_MAX 40u		/* option rows: 41 rows, 6 pages (camera-tested) */
#define FOVEA_UI_VALUES_MAX 26u	/* names of one ENUM: the stock style-1 maximum */
#define FOVEA_UI_CELLS_MAX 128u	/* values of all options together (BOOL 2) */
#else
#define FOVEA_UI_OPTS_MAX 20u		/* rows of the stock list's data slot */
#endif

#define FOVEA_UI_EAGAIN (-1)		/* E-PL3: GUI not in live view or playback, or no language yet;
					   E-M10 II: the menu code is not loaded yet, or the menu is open */
#define FOVEA_UI_EOPTS (-2)		/* no option has a group, or too many (E-M10 II: or one is not
					   shown, logged) */
#define FOVEA_UI_ESTOCK (-4)		/* a stock GUI word differs (logged): nothing patched */
#define FOVEA_UI_EBUSY (-5)		/* already installed */
#define FOVEA_UI_ENOTINST (-6)	/* not installed (E-M10 II) */

/* Counters (sdk/docs/ui.md). */
#if FOVEA_TARGET_EM10II
struct fovea_ui_stats {
	uint32_t opens;		/* option lists opened from a row */
	uint32_t sets, set_fail;	/* fovea_cfg_set from an option list */
	uint32_t refused;	/* a picker left stock or not filled, an OK not on ours */
	uint32_t refreshes;	/* value cells rewritten by fovea_ui_tick */
	uint32_t late;		/* 1: installed after the first MENU (letter row L opens after a rebuild) */
	uint32_t reallocs;	/* picker arrays replaced for an ENUM above the donor's 5 entries */
	uint32_t cpu1_actions;	/* must stay 0 */
};
#else
struct fovea_ui_stats {
	uint32_t wrap_in;	/* OK/RIGHT on the Fovea row: page opened */
	uint32_t wrap_pass;	/* OK/RIGHT elsewhere in the menu: stock action */
	uint32_t refused;	/* OK/RIGHT on the Fovea row, but the view or language is not as expected */
	uint32_t entries, exits, keys, backs;
	uint32_t sys;		/* system events run through the Custom list's stock action */
	uint32_t ignored;	/* events mapped but not used */
	uint32_t sets, set_fail;	/* fovea_cfg_set from the page */
	uint32_t publishes, publish_fail;	/* gui_data_set of the list slot; fail = returned 0 */
	uint32_t lends, returns, lang_stray;	/* lang ids lent / given back; stray = by the tick */
	uint32_t lang_reapply, lang_unstable, flag_missing;
	uint32_t cpu1_actions;	/* must stay 0 */
};
#endif

/* Module "ui": INFO logs install, entry, exit (E-M10 II: option lists) and sets; DEBUG adds every
   key (E-M10 II: every picker event). */
extern struct fovea_log_module fovea_ui_log;

/*
 * Checks the GUI (E-PL3), the options and every stock word, then installs the row and the page
 * (E-PL3: super state 0x0D and the language overrides) or the tab (E-M10 II: before the first
 * MENU). All or nothing. CPU0 task, after fovea_cfg_init; retry every ~100 ms while it returns
 * FOVEA_UI_EAGAIN. 0 or FOVEA_UI_E*.
 */
int fovea_ui_install(void) FOVEA_CPU0_ONLY("fovea_ui_install");
#if FOVEA_TARGET_EM10II
/*
 * fovea_ui_install with the options in [begin, end) instead of the cfg library's: RAM only, a set
 * stores the value and calls on_change, nothing is saved (tests, experiments).
 */
int fovea_ui_install_opts(const struct fovea_cfg_opt *begin, const struct fovea_cfg_opt *end)
	FOVEA_CPU0_ONLY("fovea_ui_install_opts");
/*
 * Puts every stock word back, last installed first. CPU0 task, menu closed. The tables stay
 * resident: a page actuator built while installed still points at them. 0, FOVEA_UI_ENOTINST,
 * FOVEA_UI_EAGAIN (menu open) or FOVEA_UI_ESTOCK (a word no longer ours, left, logged).
 */
int fovea_ui_remove(void) FOVEA_CPU0_ONLY("fovea_ui_remove");
#endif
/* Every ~100 ms from the task: updates the saved state (E-PL3: re-applies the language overrides;
   E-M10 II: and the value column). */
void fovea_ui_tick(void) FOVEA_CPU0_ONLY("fovea_ui_tick");
void fovea_ui_get_stats(struct fovea_ui_stats *st);

#endif
