/*
 * main: the look's tone curve on stills (main_curve.c), through a hook on img_finish_build.
 */
#ifndef _MAIN_CURVE_H
#define _MAIN_CURVE_H

#include <body.h>

#if FENYKL_HAS_IMG_EXEC && FENYKL_TARGET_EPL3
/* plugin task: installs the hook */
void main_curve_start(void);
/* CPU0 task (option callbacks): takes the look's curve from main_film_curve */
void main_curve_update(void);
void main_curve_tick(void);
void main_curve_status(void);
#else
static inline void main_curve_start(void)
{
}

static inline void main_curve_update(void)
{
}

static inline void main_curve_tick(void)
{
}

static inline void main_curve_status(void)
{
}
#endif

#endif
