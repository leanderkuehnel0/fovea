/*
 * main: the R, G and B curves of stills (main_rgb.c), written from main_curve.c's img_finish_build
 * hook: the look's Color Chrome Effect and, built with MAIN_RGBTEST, the RGB test.
 */
#ifndef _MAIN_RGB_H
#define _MAIN_RGB_H

#include <body.h>

/* 1: option "RGB test" (System) inverts one channel of stills (diagnostic: the 2026-11-18 test) */
#define MAIN_RGBTEST 0

#if FENYKL_HAS_IMG_EXEC && FENYKL_TARGET_EPL3
/*
 * Hook, CPU0, a still build after the original (fenykl_img_still_build): the camera's curves of
 * state through adj (main_rgb_px.h: the Color Chrome lift and the toning; NULL: none) into blk;
 * gen changes with adj's contents. true if the block now holds our curves; without adj, a block
 * that held ours gets the camera's back.
 */
struct main_rgb_adj;
bool main_rgb_apply(void *blk, uint32_t state, const struct main_rgb_adj *adj, uint32_t gen);
void main_rgb_tick(void);
void main_rgb_status(void);
#else
static inline void main_rgb_tick(void)
{
}

static inline void main_rgb_status(void)
{
}
#endif

#endif
