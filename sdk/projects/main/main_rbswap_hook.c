/*
 * main: the colour look's part of the img_exec hook (main_img_hook.c), free of other firmware calls
 * so that the simulator test (tests/sim/main/) runs it on img_exec's real entry bytes. It writes
 * L x M: the task's look L (main_rbswap.c: the R/B swap and the film look) times the camera's
 * matrix. IMG_CTRL's layout and the pass classes are the target's (body.h, img_exec).
 *
 * img_exec is synchronous: the pass packs ashMat into the IPU shadow and has finished before it
 * returns [verified], so the restore cannot undo the look. Only ucMode classes 0/1
 * read ashMat; the others use a ROM matrix. Class 0/1 passes with an identity ashMat are skipped:
 * stills follow the WB pass with identity passes, and changing those would apply L twice.
 * Runs on the caller's task and stack (MOV, REC_IMAGE, ...).
 */
#include "main_rbswap.h"

FENYKL_SHARED struct main_rbswap_hook_state main_rbswap_hk;

static bool main_rbswap_identity(const volatile int16_t *m)
{
	return !(m[1] || m[2] || m[3] || m[5] || m[6] || m[7]);
}

/* Rounds a Q12 x Q7 product sum to Q7 (arithmetic shift: GCC on this target). */
static int32_t main_rbswap_q12(int32_t acc)
{
	return (acc + 2048) >> 12;
}

/*
 * L x M. Row sums matter: the firmware's matrices keep them at 0x80 (white stays white) and the
 * row-sum packer reproduces only such rows exactly, so each row's rounding error goes into its
 * largest entry. Identical rows of L (mono looks) give identical rows out, so they stay grey. A
 * permutation L (the R/B swap alone) gives M's rows exactly.
 */
void main_rbswap_compose(int16_t *out, const volatile int32_t *l, const int16_t *m)
{
	int32_t msum[3];

	for (unsigned int k = 0; k < 3; k++)
		msum[k] = m[3 * k] + m[3 * k + 1] + m[3 * k + 2];
	for (unsigned int r = 0; r < 3; r++) {
		int32_t want = 0, got = 0;
		unsigned int big = 0;

		for (unsigned int k = 0; k < 3; k++)
			want += l[3 * r + k] * msum[k];
		want = main_rbswap_q12(want);
		for (unsigned int c = 0; c < 3; c++) {
			int32_t acc = 0, v;

			for (unsigned int k = 0; k < 3; k++)
				acc += l[3 * r + k] * m[3 * k + c];
			v = main_rbswap_q12(acc);
			out[3 * r + c] = (int16_t)v;
			got += v;
			if ((v < 0 ? -v : v) > (out[3 * r + big] < 0 ? -out[3 * r + big] : out[3 * r + big]))
				big = c;
		}
		out[3 * r + big] = (int16_t)(out[3 * r + big] + want - got);
	}
}

/* Diagnostic: IMG_PARAM of a still's WB pass into the shared snapshot, nothing changed. */
static void main_rbswap_snap(volatile struct main_rbswap_hook_state *s, const volatile uint8_t *c,
			     unsigned int mode)
{
	const volatile uint8_t *param = *(const volatile uint8_t *const volatile *)(c +
		FENYKL_IMG_CTRL_PARAM);

	if (!param || main_rbswap_identity((const volatile int16_t *)(param + FENYKL_IMG_PARAM_MAT)))
		return;
	for (unsigned int i = 0; i < MAIN_RBSWAP_SNAP_BYTES; i++)
		s->p[i] = param[i];
	s->p_mode = mode;
	s->p_seq++;
}

/* gain x f / 4096, rounded, within 1..0x7FF */
static uint16_t main_rbswap_gain(uint16_t gain, int32_t f)
{
	int32_t v = ((int32_t)gain * f + 2048) >> 12;

	return (uint16_t)(v < 1 ? 1 : v > 0x7FF ? 0x7FF : v);
}

unsigned int main_rbswap_exec(void *ctrl)
{
	volatile struct main_rbswap_hook_state *s = FENYKL_SHARED_PTR(main_rbswap_hk);
	const volatile uint8_t *c = ctrl;
	volatile int16_t *m;
	int16_t saved[FENYKL_IMG_MAT_N], swapped[FENYKL_IMG_MAT_N];
	unsigned int sel;
	unsigned int mode, cls, eng2, r, i;
	uint8_t *param;
	volatile uint16_t *gr, *gb, *gr2;
	uint16_t g_saved[3] = { 0, 0, 0 }, g_new[3] = { 0, 0, 0 };
	bool tint;

	if (FENYKL_CORE_ID() != 0) {
		s->cpu1++;
		return FENYKL_ORIG(img_exec)(ctrl);
	}
	if (!ctrl)
		return FENYKL_ORIG(img_exec)(ctrl);
	mode = c[FENYKL_IMG_CTRL_MODE];
	cls = fenykl_img_mode_class(mode);
	eng2 = (*(const volatile uint32_t *)(c + FENYKL_IMG_CTRL_FLAG) &
		FENYKL_IMG_FLAG_ENGINE2) != 0;
	s->cls[cls]++;
	if (!eng2)
		s->eng1++;
	if (!eng2 && cls <= 1)
		main_rbswap_snap(s, c, mode);
	if (!s->enable || cls > 1)
		return FENYKL_ORIG(img_exec)(ctrl);

	param = *(uint8_t *const volatile *)(c + FENYKL_IMG_CTRL_PARAM);
	if (!param) {
		s->no_param++;
		return FENYKL_ORIG(img_exec)(ctrl);
	}
	m = (volatile int16_t *)(param + FENYKL_IMG_PARAM_MAT);
	if (main_rbswap_identity(m)) {
		s->identity++;
		return FENYKL_ORIG(img_exec)(ctrl);
	}

	for (i = 0; i < FENYKL_IMG_MAT_N; i++)
		saved[i] = m[i];
	sel = s->sel & 1;
	main_rbswap_compose(swapped, s->look[sel], saved);
	for (i = 0; i < FENYKL_IMG_MAT_N; i++)
		m[i] = swapped[i];

	/* the white-balance shift: R and B gains scaled; R's ucMode 3 copy follows R */
	gr = (volatile uint16_t *)(param + FENYKL_IMG_PARAM_GAIN_R);
	gb = (volatile uint16_t *)(param + FENYKL_IMG_PARAM_GAIN_B);
	gr2 = (volatile uint16_t *)(param + FENYKL_IMG_PARAM_GAIN_R2);
	tint = s->gain[sel][0] != 4096 || s->gain[sel][1] != 4096;
	if (tint) {
		g_saved[0] = *gr;
		g_saved[1] = *gb;
		g_saved[2] = *gr2;
		g_new[0] = main_rbswap_gain(g_saved[0], s->gain[sel][0]);
		g_new[1] = main_rbswap_gain(g_saved[1], s->gain[sel][1]);
		g_new[2] = g_saved[2] == g_saved[0] ? g_new[0] : g_saved[2];
		*gr = g_new[0];
		*gb = g_new[1];
		*gr2 = g_new[2];
	}

	s->swaps[eng2]++;
	if (!eng2) {
		s->m_mode = mode;
		for (i = 0; i < FENYKL_IMG_MAT_N; i++) {
			s->m[i] = saved[i];
			s->out[i] = swapped[i];
		}
		s->g_in[0] = tint ? g_saved[0] : *gr;
		s->g_in[1] = tint ? g_saved[1] : *gb;
		s->g_out[0] = tint ? g_new[0] : s->g_in[0];
		s->g_out[1] = tint ? g_new[1] : s->g_in[1];
		s->m_seq++;
	}

	r = FENYKL_ORIG(img_exec)(ctrl);

	if (tint) {
		/* a firmware task may have stored new gains meanwhile: keep those */
		if (*gr == g_new[0] && *gb == g_new[1] && *gr2 == g_new[2]) {
			*gr = g_saved[0];
			*gb = g_saved[1];
			*gr2 = g_saved[2];
		} else {
			s->g_kept++;
		}
	}

	/* A firmware task may have stored a new matrix meanwhile (LV WB update): keep that one. */
	for (i = 0; i < FENYKL_IMG_MAT_N; i++)
		if (m[i] != swapped[i]) {
			s->kept++;
			return r;
		}
	for (i = 0; i < FENYKL_IMG_MAT_N; i++)
		m[i] = saved[i];
	return r;
}
