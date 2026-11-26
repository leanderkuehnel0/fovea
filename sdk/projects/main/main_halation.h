/*
 * main: option "Halation" (main_halation.c): film halation added to a still's raw image in the
 * img_exec hook (main_img_hook.c), before the grain and the pass that develops and encodes it.
 */
#ifndef _MAIN_HALATION_H
#define _MAIN_HALATION_H

#include <body.h>

#if FENYKL_HAS_IMG_EXEC
/* main_img_hook.c, before the grain and the original; any task, CPU0 only acts. */
void main_halation_before(void *ctrl);
/* plugin task */
void main_halation_start(void);
/* Recomputes the level from the option and, on "Look", the film look (main_film.c's option
   callback); any CPU0 task. */
void main_halation_update(void);
void main_halation_tick(void);
void main_halation_set_level(unsigned int level);
void main_halation_status(void);
#else
static inline void main_halation_start(void)
{
}

static inline void main_halation_update(void)
{
}

static inline void main_halation_tick(void)
{
}

static inline void main_halation_set_level(unsigned int level)
{
	(void)level;
}

static inline void main_halation_status(void)
{
}
#endif

#endif
