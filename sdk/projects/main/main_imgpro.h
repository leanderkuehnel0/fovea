/*
 * main: the image-processing hooks (main_imgpro.c, body.h imgpro): the film look's tone, tint and
 * curve on each pass, and the "Img trace" / "Img test" diagnostics. Plugin task.
 */
#ifndef _MAIN_IMGPRO_H
#define _MAIN_IMGPRO_H

#include <stdbool.h>
#include <body.h>

#if FOVEA_HAS_IMGPRO
void main_imgpro_tick(void);
void main_imgpro_status(void);
void main_imgpro_set_level(unsigned int level);
/* The film look wants tint, tone or a curve, but the hooks wait for playback to be installed. */
bool main_imgpro_pending(void);
#else
static inline void main_imgpro_tick(void)
{
}

static inline void main_imgpro_status(void)
{
}

static inline void main_imgpro_set_level(unsigned int level)
{
	(void)level;
}

static inline bool main_imgpro_pending(void)
{
	return false;
}
#endif

#endif
