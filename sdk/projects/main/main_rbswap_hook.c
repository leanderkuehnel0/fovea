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
 * The same passes get the look's white balance: its fixed one in place of the camera's R and B
 * gains (the pass's own 5300 K gains times the body's factors, mixed in by the strength), then its
 * shift; a pass whose 5300 K gains are no gains keeps the camera's (wb_skip).
 * And its picture-mode tone (sharpness, contrast, saturation, noise filter:
 * IMG_PARAM bytes the pass reads into its setup, fovea_body.h), restored after the pass like the
 * matrix and the gains; a field holding a value outside the menu's range is left alone.
 * Runs on the caller's task and stack (MOV, REC_IMAGE, ...).
 */
#include "main_rbswap.h"

FOVEA_SHARED struct main_rbswap_hook_state main_rbswap_hk;

_Static_assert(FOVEA_IMG_PARAM_GAIN_B_D == FOVEA_IMG_PARAM_GAIN_R_D + 2, "5300 K gains R, B");

static const uint8_t main_rbswap_tone_at[MAIN_RBSWAP_TONE_N] = {
	[MAIN_RBSWAP_SHARP] = FOVEA_IMG_PARAM_SHARP,
	[MAIN_RBSWAP_CONTRAST] = FOVEA_IMG_PARAM_CONTRAST,
	[MAIN_RBSWAP_SATURATION] = FOVEA_IMG_PARAM_SATURATION,
	[MAIN_RBSWAP_NF] = FOVEA_IMG_PARAM_NF,
};

static bool main_rbswap_tone_ok(int32_t v)
{
	return v >= FOVEA_IMG_TONE_MIN && v <= FOVEA_IMG_TONE_MAX;
}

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
		FOVEA_IMG_CTRL_PARAM);

	if (!param || main_rbswap_identity((const volatile int16_t *)(param + FOVEA_IMG_PARAM_MAT)))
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

/* Whether a 5300 K gain is one the factors can work on: 0.5..8 (0x80 = 1.0) */
static bool main_rbswap_day_ok(uint16_t g)
{
	return g >= 0x40 && g <= 0x400;
}

unsigned int main_rbswap_exec(void *ctrl)
{
	volatile struct main_rbswap_hook_state *s = FOVEA_SHARED_PTR(main_rbswap_hk);
	const volatile uint8_t *c = ctrl;
	volatile int16_t *m;
	int16_t saved[FOVEA_IMG_MAT_N], swapped[FOVEA_IMG_MAT_N];
	unsigned int sel;
	unsigned int mode, cls, eng2, r, i;
	uint8_t *param;
	volatile uint16_t *gr, *gb, *gr2;
	uint16_t g_saved[3] = { 0, 0, 0 }, g_new[3] = { 0, 0, 0 };
	int8_t t_saved[MAIN_RBSWAP_TONE_N], t_new[MAIN_RBSWAP_TONE_N];
	unsigned int t_set = 0;		/* bit i: tone field i set */
	int32_t mix;			/* the fixed white balance's share, Q12 */
	bool tint;

	if (FOVEA_CORE_ID() != 0) {
		s->cpu1++;
		return FOVEA_ORIG(img_exec)(ctrl);
	}
	if (!ctrl)
		return FOVEA_ORIG(img_exec)(ctrl);
	mode = c[FOVEA_IMG_CTRL_MODE];
	cls = fovea_img_mode_class(mode);
	eng2 = (*(const volatile uint32_t *)(c + FOVEA_IMG_CTRL_FLAG) &
		FOVEA_IMG_FLAG_ENGINE2) != 0;
	s->cls[cls]++;
	if (!eng2)
		s->eng1++;
	if (!fovea_img_has_param(mode)) {	/* an ORF's save: +0x60 is garbage, look on or off */
		s->no_param++;
		return FOVEA_ORIG(img_exec)(ctrl);
	}
	if (!eng2 && cls <= 1)
		main_rbswap_snap(s, c, mode);
	if (!s->enable || cls > 1)
		return FOVEA_ORIG(img_exec)(ctrl);

	param = *(uint8_t *const volatile *)(c + FOVEA_IMG_CTRL_PARAM);
	if (!param) {
		s->no_param++;
		return FOVEA_ORIG(img_exec)(ctrl);
	}
	m = (volatile int16_t *)(param + FOVEA_IMG_PARAM_MAT);
	if (main_rbswap_identity(m)) {
		s->identity++;
		return FOVEA_ORIG(img_exec)(ctrl);
	}

	for (i = 0; i < FOVEA_IMG_MAT_N; i++)
		saved[i] = m[i];
	sel = s->sel & 1;
	main_rbswap_compose(swapped, s->look[sel], saved);
	for (i = 0; i < FOVEA_IMG_MAT_N; i++)
		m[i] = swapped[i];

	/* the white balance: the fixed one in place of the camera's, then the shift scales R and B;
	   R's ucMode 3 copy follows R */
	gr = (volatile uint16_t *)(param + FOVEA_IMG_PARAM_GAIN_R);
	gb = (volatile uint16_t *)(param + FOVEA_IMG_PARAM_GAIN_B);
	gr2 = (volatile uint16_t *)(param + FOVEA_IMG_PARAM_GAIN_R2);
	mix = s->wb_mix[sel];
	tint = mix || s->gain[sel][0] != 4096 || s->gain[sel][1] != 4096;
	if (tint) {
		const volatile uint16_t *day = (const volatile uint16_t *)(param +
			FOVEA_IMG_PARAM_GAIN_R_D);	/* R, then B */

		g_saved[0] = *gr;
		g_saved[1] = *gb;
		g_saved[2] = *gr2;
		if (mix && !(main_rbswap_day_ok(day[0]) && main_rbswap_day_ok(day[1]))) {
			s->wb_skip++;
			mix = 0;
		}
		for (i = 0; i < 2; i++) {
			int32_t g = g_saved[i];

			if (mix) {	/* toward the fixed white balance's gain */
				int32_t want = main_rbswap_gain(day[i], s->wb[sel][i]);

				g += main_rbswap_q12((want - g) * mix);
			}
			g_new[i] = main_rbswap_gain((uint16_t)g, s->gain[sel][i]);
		}
		g_new[2] = g_saved[2] == g_saved[0] ? g_new[0] : g_saved[2];
		*gr = g_new[0];
		*gb = g_new[1];
		*gr2 = g_new[2];
	}

	/* the picture-mode tone: fields in the menu's range only, so an unknown use is left alone */
	for (i = 0; i < MAIN_RBSWAP_TONE_N; i++) {
		volatile int8_t *f = (volatile int8_t *)(param + main_rbswap_tone_at[i]);
		int8_t want = s->tone[sel][i], cur = *f;

		t_saved[i] = cur;
		t_new[i] = cur;
		if (!main_rbswap_tone_ok(want) || !main_rbswap_tone_ok(cur) || want == cur)
			continue;
		t_new[i] = want;
		*f = want;
		t_set |= 1u << i;
	}
	if (t_set)
		s->toned++;

	s->swaps[eng2]++;
	if (!eng2) {
		s->m_mode = mode;
		for (i = 0; i < FOVEA_IMG_MAT_N; i++) {
			s->m[i] = saved[i];
			s->out[i] = swapped[i];
		}
		s->g_in[0] = tint ? g_saved[0] : *gr;
		s->g_in[1] = tint ? g_saved[1] : *gb;
		s->g_out[0] = tint ? g_new[0] : s->g_in[0];
		s->g_out[1] = tint ? g_new[1] : s->g_in[1];
		s->g_day[0] = *(volatile uint16_t *)(param + FOVEA_IMG_PARAM_GAIN_R_D);
		s->g_day[1] = *(volatile uint16_t *)(param + FOVEA_IMG_PARAM_GAIN_B_D);
		for (i = 0; i < MAIN_RBSWAP_TONE_N; i++) {
			s->t_in[i] = t_saved[i];
			s->t_out[i] = t_new[i];
		}
		s->m_seq++;
	}

	r = FOVEA_ORIG(img_exec)(ctrl);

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

	for (i = 0; i < MAIN_RBSWAP_TONE_N; i++) {
		volatile int8_t *f = (volatile int8_t *)(param + main_rbswap_tone_at[i]);

		if (!(t_set & 1u << i))
			continue;
		if (*f == t_new[i])
			*f = t_saved[i];
		else
			s->t_kept++;	/* the firmware stored a new value meanwhile: keep it */
	}

	/* A firmware task may have stored a new matrix meanwhile (LV WB update): keep that one. */
	for (i = 0; i < FOVEA_IMG_MAT_N; i++)
		if (m[i] != swapped[i]) {
			s->kept++;
			return r;
		}
	for (i = 0; i < FOVEA_IMG_MAT_N; i++)
		m[i] = saved[i];
	return r;
}
