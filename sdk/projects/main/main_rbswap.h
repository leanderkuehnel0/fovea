/*
 * main: the colour look of the img_exec hook (main_rbswap_hook.c). Every pass that applies the WB
 * matrix M gets L x M instead, so live view and JPEG stills change alike in every WB setting.
 * L = P x F: P exchanges rows 0 and 2 while option "R/B swap" is on (red and blue swap), F is the
 * film look (main_film.c, identity while "Film look" is Off). The camera keeps the matrix's rows
 * at 1.0 whatever we send, so a white-balance shift (the look's tint, "Film warmth") scales the
 * pass's R and B white-balance gains instead (gain[sel]). A look's fixed white balance (wb[sel])
 * replaces those gains first: the pass's own 5300 K gains times the body's factors at the look's
 * colour temperature (fovea_img_wb), mixed into the camera's by wb_mix[sel].
 */
#ifndef _MAIN_RBSWAP_H
#define _MAIN_RBSWAP_H

#include <stdbool.h>
#include <body.h>

/* Built for targets with img_exec only (plugin.toml); elsewhere the task side does nothing. */
#if FOVEA_HAS_IMG_EXEC
/* IMG_PARAM bytes the hook snapshots per engine-1 WB pass, whatever the options (diagnostic: where
   the white-balance gains live). */
#define MAIN_RBSWAP_SNAP_BYTES 0x60u
/* The look's picture-mode tone, in this order: sharpness, contrast, saturation, noise filter (s8,
   FOVEA_IMG_PARAM_SHARP...); MAIN_RBSWAP_TONE_KEEP leaves the camera's value. */
enum { MAIN_RBSWAP_SHARP, MAIN_RBSWAP_CONTRAST, MAIN_RBSWAP_SATURATION, MAIN_RBSWAP_NF,
       MAIN_RBSWAP_TONE_N };
#define MAIN_RBSWAP_TONE_KEEP 0x7F

/* Written by the hook, read by the plugin task; FOVEA_SHARED_PTR(main_rbswap_hk) only. */
struct main_rbswap_hook_state {
	uint32_t enable;	/* written by the task: apply look[sel] while non-zero */
	uint32_t sel;		/* written by the task after look[sel]: the look the hook reads */
	int32_t look[2][FOVEA_IMG_MAT_N];	/* L, Q12 (4096 = 1.0), row sums 4096 */
	int32_t gain[2][2];	/* with look[sel]: R and B white-balance gain factors, Q12 */
	int32_t wb[2][2];	/* with look[sel]: the fixed white balance, R and B factors on the
				   pass's 5300 K gains, Q12 */
	int32_t wb_mix[2];	/* with look[sel]: its share against the camera's gains, Q12 */
	int8_t tone[2][MAIN_RBSWAP_TONE_N];	/* with look[sel]: the tone it sets, or _TONE_KEEP */
	uint32_t cls[4];	/* CPU0 passes by fovea_img_mode_class 0..3 */
	uint32_t eng1;		/* CPU0 engine-1 passes (stills, review, playback) */
	uint32_t cpu1;		/* passes on CPU1, never swapped */
	uint32_t swaps[2];	/* swapped passes: [0] engine 1, [1] engine 2 */
	uint32_t identity;	/* class 0/1 passes skipped: ashMat has no off-diagonal */
	uint32_t no_param;	/* class 0/1 passes without IMG_PARAM */
	uint32_t kept;		/* ashMat changed during a swapped pass, so it was not restored */
	uint32_t g_kept;	/* the gains changed during a pass, so they were not restored */
	uint32_t toned;		/* passes whose tone the look set */
	uint32_t t_kept;	/* a tone field changed during a pass, so it was not restored */
	uint32_t wb_skip;	/* passes whose 5300 K gains were no gains: the camera's kept */
	uint32_t m_seq;		/* +1 per swapped engine-1 pass; m_mode, m and out hold it */
	uint32_t m_mode;
	int16_t m[FOVEA_IMG_MAT_N];	/* its input M */
	int16_t out[FOVEA_IMG_MAT_N];	/* its L x M */
	uint16_t g_in[2], g_out[2];	/* its R and B gains, before and after the factors */
	uint16_t g_day[2];	/* its R and B gains at 5300 K (FOVEA_IMG_PARAM_GAIN_R_D, _B_D) */
	int8_t t_in[MAIN_RBSWAP_TONE_N], t_out[MAIN_RBSWAP_TONE_N];	/* its tone, before and after */
	uint32_t p_seq;		/* +1 per snapshot: an engine-1 class 0/1 pass with a non-identity
				   matrix, any options; p_mode and p hold the last */
	uint32_t p_mode;
	uint8_t p[MAIN_RBSWAP_SNAP_BYTES];
};

extern struct main_rbswap_hook_state main_rbswap_hk;

/* main_rbswap_hook.c: img_exec with the swap (main_img_hook.c); any task, any core */
unsigned int main_rbswap_exec(void *ctrl);

/* L x M into out, Q7 (0x80 = 1.0) like M; each row sum is L's row applied to M's row sums
   (0x80 when M's are), carried by the row's largest entry (main_rbswap_hook.c) */
void main_rbswap_compose(int16_t *out, const volatile int32_t *l, const int16_t *m);

/* main_rbswap.c, plugin task */
void main_rbswap_start(void);
/* Recomputes L from the options and hands it to the hook; CPU0 task (option callbacks). */
void main_rbswap_update(void);
void main_rbswap_tick(void);
void main_rbswap_set_level(unsigned int level);
void main_rbswap_status(void);
#else
static inline void main_rbswap_start(void)
{
}

static inline void main_rbswap_update(void)
{
}

static inline void main_rbswap_tick(void)
{
}

static inline void main_rbswap_set_level(unsigned int level)
{
	(void)level;
}

static inline void main_rbswap_status(void)
{
}
#endif

#endif
