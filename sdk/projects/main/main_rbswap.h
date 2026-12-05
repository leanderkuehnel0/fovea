/*
 * main: the colour look. On the E-PL3 the img_exec hook (main_rbswap_hook.c) gives every pass that
 * applies the WB matrix M L x M instead, so live view and JPEG stills change alike in every WB
 * setting. L = P x F: P exchanges rows 0 and 2 while option "R/B swap" is on (red and blue swap), F
 * is the film look (main_film.c, identity while "Film look" is Off). The camera keeps the matrix's
 * rows at 1.0 whatever we send, so a white-balance shift (the look's tint, "Film warmth") scales the
 * pass's R and B white-balance gains instead (gain[sel]). On the E-M10 II, where every live-view and
 * still colour matrix is B x M, B one of the colour-matrix bases (body.h wb_base), each base's
 * registry word points at a copy L x B while L is not the identity (main_rbswap_base.c), so every
 * matrix becomes L x B x M; the plugin task does all registry work (main_rbswap_wb.c) and the
 * look's tint goes on the WB gains of each pass (main_imgpro.c).
 */
#ifndef _MAIN_RBSWAP_H
#define _MAIN_RBSWAP_H

#include <stdbool.h>
#include <body.h>

/* Built for targets with one of the two (plugin.toml); elsewhere the task side does nothing. */
#define MAIN_RBSWAP (FOVEA_HAS_IMG_EXEC || FOVEA_HAS_WB_BASE)
#if FOVEA_HAS_IMG_EXEC && FOVEA_HAS_WB_BASE
#error "main_rbswap: img_exec and wb_base each implement the R/B swap"
#endif

/* P x M: rows 0 and 2 of m exchanged, R' = M row 2, B' = M row 0; row sums are kept. */
static inline void main_rbswap_pxm(int16_t *out, const int16_t *m)
{
	for (unsigned int i = 0; i < 3; i++) {
		out[i] = m[6 + i];
		out[3 + i] = m[3 + i];
		out[6 + i] = m[i];
	}
}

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
	uint32_t m_seq;		/* +1 per swapped engine-1 pass; m_mode, m and out hold it */
	uint32_t m_mode;
	int16_t m[FOVEA_IMG_MAT_N];	/* its input M */
	int16_t out[FOVEA_IMG_MAT_N];	/* its L x M */
	uint16_t g_in[2], g_out[2];	/* its R and B gains, before and after the factors */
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

#endif

#if FOVEA_HAS_WB_BASE
/* One base's registry state: the word our copy was stored in and the object it held before. */
struct main_rbswap_base {
	uint32_t slot;		/* 0 = no copy stored */
	uint32_t stock;
};

/* main_rbswap_base.c results of main_rbswap_base_assert */
#define MAIN_RBSWAP_KEPT	0	/* the slot holds the copy of an unchanged stock and look */
#define MAIN_RBSWAP_STORED	1	/* copy built and stored over the stock object (also after a
					   changed look or stock: the stock word went back first) */
#define MAIN_RBSWAP_FOREIGN	2	/* as STORED, but the slot held neither stock nor copy */
#define MAIN_RBSWAP_MOVED	3	/* the lookup moved to another slot: the old one restored, the
					   new one stored, or adopted if it already held the copy */
#define MAIN_RBSWAP_INVALID	(-1)	/* the slot's object is no valid base: nothing stored */
#define MAIN_RBSWAP_ENTRY	(-2)	/* the slot's entry is not the base's: nothing stored */
#define MAIN_RBSWAP_CHANGED	(-3)	/* the slot changed before the store: nothing stored */

/*
 * main_rbswap_base.c, plugin task. The look copies are built with (Q12, 9 entries, copied); a
 * changed look rebuilds each stored copy at its next main_rbswap_base_assert. Initially the
 * identity.
 */
void main_rbswap_base_set_look(const int32_t *l);
/*
 * Makes the registry word the firmware reads base i from now point at the base's uncached copy,
 * L x the stock base (main_film_px_apply), after putting back the previous stock object (a moved
 * slot, a changed stock or look).
 */
int main_rbswap_base_assert(unsigned int i);
/* Puts the stock object back into the recorded slot and into the slot the lookup gives now, where
   either holds the copy; false if one holds neither the copy nor the stock. */
bool main_rbswap_base_restore(unsigned int i);
const struct main_rbswap_base *main_rbswap_base_get(unsigned int i);
/* The copy of base i, uncached. */
const volatile int16_t *main_rbswap_base_copy(unsigned int i);
#endif

#if MAIN_RBSWAP
extern int32_t main_rbswap_on;
extern struct fovea_log_module main_rbswap_log;

/* main_rbswap.c (E-PL3) or main_rbswap_wb.c (E-M10 II), plugin task */
void main_rbswap_start(void);
void main_rbswap_tick(void);
void main_rbswap_status(void);
/* main_rbswap.c */
void main_rbswap_set_level(unsigned int level);
#else
static inline void main_rbswap_start(void)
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

#if FOVEA_HAS_IMG_EXEC
/* main_rbswap.c: recomputes L from the options and hands it to the hook; CPU0 task (option
   callbacks). */
void main_rbswap_update(void);
#else
static inline void main_rbswap_update(void)
{
}
#endif

#if FOVEA_HAS_WB_BASE
/* main_rbswap.c, E-M10 II: +1 per change of an option the look depends on (any task: on_change);
   main_rbswap_wb.c's tick follows it. */
void main_rbswap_changed(void);
uint32_t main_rbswap_seq(void);
/* L = P x F from the options now into l (9 entries, Q12); false while it is the identity. Plugin
   task. */
bool main_rbswap_look(int32_t *l);
#else
static inline void main_rbswap_changed(void)
{
}
#endif

#endif
