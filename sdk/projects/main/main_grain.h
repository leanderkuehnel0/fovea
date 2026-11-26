/*
 * main: options "Film grain" and "Grain size" (main_grain.c): grain added to a still's raw image
 * in the img_exec hook (main_img_hook.c), before the pass that develops and encodes it.
 */
#ifndef _MAIN_GRAIN_H
#define _MAIN_GRAIN_H

#include <body.h>

#if FENYKL_HAS_IMG_EXEC
/* main_img_hook.c, before the original runs the pass; any task, CPU0 only acts. */
void main_grain_before(void *ctrl);
/* plugin task */
void main_grain_start(void);
/* Recomputes the grain from the options and, on "Look", the film look (main_film.c's option
   callback); any CPU0 task. */
void main_grain_update(void);
void main_grain_tick(void);
void main_grain_set_level(unsigned int level);
void main_grain_status(void);
#else
static inline void main_grain_start(void)
{
}

static inline void main_grain_update(void)
{
}

static inline void main_grain_tick(void)
{
}

static inline void main_grain_set_level(unsigned int level)
{
	(void)level;
}

static inline void main_grain_status(void)
{
}
#endif

#endif
