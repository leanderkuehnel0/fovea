/*
 * main: options "Film grain" and "Grain size": grain added to a still's raw image before the pass
 * that develops and encodes it. E-PL3 (main_grain.c): in the img_exec hook (main_img_hook.c), with
 * a CPU1 worker. E-M10 II (main_grain_em10ii.c): in the imgpro_p_build hook (main_imgpro.c), spread
 * over the camera's three cores; built with the imgpro, wb_base and shot capabilities.
 */
#ifndef _MAIN_GRAIN_H
#define _MAIN_GRAIN_H

#include <stdbool.h>
#include <body.h>

#define MAIN_GRAIN_EM10II (FOVEA_HAS_IMGPRO && FOVEA_HAS_WB_BASE && FOVEA_HAS_SHOT)

#if FOVEA_HAS_IMG_EXEC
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
#elif MAIN_GRAIN_EM10II
/* main_imgpro.c's tick, plugin task: follows the options; true while grain is on (the imgpro
   hooks are wanted). */
bool main_grain_poll(void);
/* imgpro_p_build hook, CPU0 only, after the original: grains the still's raw image of record
   index of the module context ctx, once per still, before its first develop pass. */
void main_grain_raw_before(void *ctx, unsigned int index);
void main_grain_set_level(unsigned int level);
void main_grain_status(void);

/* The options are followed from main_grain_poll, which main_imgpro.c's tick calls, as it calls
   the status and the log level. */
static inline void main_grain_start(void)
{
}

static inline void main_grain_update(void)
{
}

static inline void main_grain_tick(void)
{
}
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
