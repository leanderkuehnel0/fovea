/*
 * main: the film quick panel (feat_panel.c): Fn in live view opens a card of the film settings,
 * edited with the arrow keys without the menu.
 */
#ifndef _MAIN_PANEL_H
#define _MAIN_PANEL_H

#include <stdbool.h>

#if FENYKL_HAS_IMG_EXEC && FENYKL_HAS_KEY && FENYKL_TARGET_EPL3
#define MAIN_PANEL 1
/* plugin task: open the panel, or close it if open (act_film.c, the Fn action) */
void main_panel_toggle(void);
/* any context: the panel is on screen (feat_film.c holds its toast back meanwhile) */
bool main_panel_is_open(void);
#else
#define MAIN_PANEL 0
static inline void main_panel_toggle(void)
{
}

static inline bool main_panel_is_open(void)
{
	return false;
}
#endif

#endif
