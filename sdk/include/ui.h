/*
 * Settings page (sdk/docs/ui.md): a Custom menu row becomes "Fovea" (E-PL3: the last row of tab J,
 * E-M10 II: the Eye-Fi row of tab K) and opens a page that edits the cfg options (cfg.h) in one
 * scrolling list, drawn by the camera's own menu list view. Linked into every plugin. The plugin
 * calls fovea_ui_install and fovea_ui_tick from its task; the page itself runs in the GUI task
 * (CPU0) and calls fovea_cfg_set there.
 */
#ifndef _FOVEA_UI_H
#define _FOVEA_UI_H

#include <stdbool.h>
#include <fovea.h>
#include "log.h"

#define FOVEA_UI_OPTS_MAX 20u		/* rows of the stock list's data slot */

#define FOVEA_UI_EAGAIN (-1)		/* GUI not in live view or playback, or no language yet */
#define FOVEA_UI_EOPTS (-2)		/* no option has a group, a list (the main list or a group's
					   page) has more than FOVEA_UI_OPTS_MAX rows, or more than 2
					   groups have a page */
#define FOVEA_UI_ESTOCK (-4)		/* a stock GUI word differs (logged): nothing patched */
#define FOVEA_UI_EBUSY (-5)		/* already installed */

/* Counters; the E-M10 II meaning differs where noted (sdk/docs/ui.md 7). */
struct fovea_ui_stats {
	uint32_t wrap_in;	/* OK/RIGHT on the Fovea row: page opened */
	uint32_t wrap_pass;	/* OK/RIGHT elsewhere in the menu: stock action (E-M10 II: RIGHT on the row) */
	uint32_t refused;	/* OK/RIGHT on the Fovea row, but the view or language is not as expected */
	uint32_t entries, exits, keys, backs;
	uint32_t sys;		/* system events run through the Custom list's stock action (E-M10 II:
				   events passed to the menu app's default handler) */
	uint32_t ignored;	/* events mapped but not used (E-M10 II: key releases) */
	uint32_t sets, set_fail;	/* fovea_cfg_set from the page */
	uint32_t pages;			/* pages opened from their row */
	uint32_t publishes, publish_fail;	/* gui_data_set of the list slot; fail = returned 0
					   (E-M10 II: not 1) */
	/* E-PL3 only */
	uint32_t lends, returns, lang_stray;	/* lang ids lent / given back; stray = by the tick */
	uint32_t lang_reapply, lang_unstable, flag_missing;
	uint32_t cpu1_actions;	/* must stay 0 */
};

/* Module "ui": INFO logs entry, exit, sets and install; DEBUG adds every key. */
extern struct fovea_log_module fovea_ui_log;

/*
 * Checks the GUI (E-PL3), the options and every stock word, then installs the row and the page
 * (E-PL3: super state 0x0D and the language overrides). All or nothing. CPU0 task, after
 * fovea_cfg_init; retry every ~100 ms while it returns FOVEA_UI_EAGAIN. 0 or FOVEA_UI_E*.
 */
int fovea_ui_install(void) FOVEA_CPU0_ONLY("fovea_ui_install");
/* Every ~100 ms from the task: updates the saved state (E-PL3: re-applies the language overrides). */
void fovea_ui_tick(void) FOVEA_CPU0_ONLY("fovea_ui_tick");
void fovea_ui_get_stats(struct fovea_ui_stats *st);

#endif
