/*
 * main: still-capture trace (main_trace.c), a diagnostic for finding where the full-size JPEG's
 * pixels come from. Logs every engine-1 pass that is not live view, with its whole IMG_CTRL; the
 * img_hw_start calls that do not come through img_exec (the REC_IMAGE strip loop); and, after the
 * full-size pass, the DRAM addresses holding another copy of its image.
 */
#ifndef _MAIN_TRACE_H
#define _MAIN_TRACE_H

#include <body.h>

/* 1: built in (diagnostic: the 2026-11-09 still-capture trace; off since 2026-12-21 to make room
   for the looks' fixed white balance, about 5 KB of the payload region) */
#define MAIN_TRACE 0

#if FOVEA_HAS_IMG_EXEC && MAIN_TRACE
/* main_img_hook.c: ctrl enters (in) and leaves img_exec; after the pass, its trace */
void main_trace_inside(void *ctrl, bool in);
void main_trace_exec_leave(void *ctrl, unsigned int r);
/* main_peak.c's img_hw_start hook, before the original */
void main_trace_hw_start(void *ctrl);
/* plugin task */
void main_trace_tick(void);
#else
static inline void main_trace_inside(void *ctrl, bool in)
{
	(void)ctrl;
	(void)in;
}

static inline void main_trace_exec_leave(void *ctrl, unsigned int r)
{
	(void)ctrl;
	(void)r;
}

static inline void main_trace_hw_start(void *ctrl)
{
	(void)ctrl;
}

static inline void main_trace_tick(void)
{
}
#endif

#endif
