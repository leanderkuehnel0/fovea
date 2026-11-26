/*
 * main: diagnostic dump of the parameter blocks a pass builds (main_fdump.c), to find where the
 * still and live-view passes take their tone curves from (sdk/docs/imgparam.md, Open).
 */
#ifndef _MAIN_FDUMP_H
#define _MAIN_FDUMP_H

#include <body.h>

#define MAIN_FDUMP 0	/* 1: built in (diagnostic: the 2026-11-17 dumps) */

#if FENYKL_HAS_IMG_EXEC && FENYKL_TARGET_EPL3 && MAIN_FDUMP
/* main_img_hook.c, after the original ran the pass; CPU0 only acts. */
void main_fdump_after(void *ctrl);
/* plugin task: writes a taken snapshot to the card */
void main_fdump_tick(void);
#else
static inline void main_fdump_after(void *ctrl)
{
	(void)ctrl;
}

static inline void main_fdump_tick(void)
{
}
#endif

#endif
