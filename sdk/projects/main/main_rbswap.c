/*
 * main: option "R/B swap" and, on the E-PL3, the look L the img_exec hook applies, the plugin task's
 * side. The hook (main_img_hook.c) is installed at start whatever the options and passes through
 * while L is the identity; the options only set L and the hook's enable word. Each changed still
 * logs its input and output matrices, so the camera run can check the coefficient range. The
 * E-M10 II's task side is main_rbswap_wb.c, which follows the option from its tick.
 */
#include "main.h"
#include "main_film.h"
#if FOVEA_HAS_WB_BASE
#include "main_film_px.h"
#endif
#include "main_rbswap.h"

#if MAIN_RBSWAP
FOVEA_LOG_MODULE(main_rbswap_log, "rbswap", FOVEA_LOG_INFO);

static void main_rbswap_apply(const struct fovea_cfg_opt *o, int32_t old);

FOVEA_CFG_GROUP(main_grp_image, "Image", 3);
FOVEA_CFG_BOOL(main_rbswap_on, "main.rbswap.on", "R/B swap", &main_grp_sys, 0,
		.on_change = main_rbswap_apply);

/* Any task (the cfg task, the settings page): the E-M10 II's registry work waits for the tick. */
static void main_rbswap_apply(const struct fovea_cfg_opt *o, int32_t old)
{
	(void)o;
	(void)old;
	main_rbswap_update();
	main_rbswap_changed();
	fovea_log_info(&main_rbswap_log, "R/B swap %s", main_rbswap_on ? "on" : "off");
}

void main_rbswap_set_level(unsigned int level)
{
	fovea_log_set_level(&main_rbswap_log, level);
}
#endif

#if FOVEA_HAS_WB_BASE
static volatile uint32_t main_rbswap_changes;

void main_rbswap_changed(void)
{
	main_rbswap_changes++;
}

uint32_t main_rbswap_seq(void)
{
	return main_rbswap_changes;
}

/* L = P x F: the tint is not here but on the WB gains (main_imgpro.c), as the image processor
   keeps white neutral whatever row sums the matrix has [camera 2026-11-24]. */
bool main_rbswap_look(int32_t *l)
{
	static const int32_t one[2] = { MAIN_FILM_ONE, MAIN_FILM_ONE };
	int32_t f[MAIN_FILM_MAT_N];

	main_film_look(f);
	main_film_px_look(l, f, one, *(volatile int32_t *)&main_rbswap_on != 0);
	return !main_film_px_identity(l);
}

#endif

#if FOVEA_HAS_IMG_EXEC
struct main_rbswap_state {
	bool installed;
	uint32_t p_seq;		/* hook p_seq at the last logged snapshot */
	bool cpu1_seen;		/* the hook ran on CPU1 (logged once) */
	uint32_t m_seq;		/* hook m_seq at the last logged matrix */
};

static struct main_rbswap_state main_rbswap_st;

static uint32_t main_rbswap_le32(const uint8_t *b)
{
	return b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

static void main_rbswap_barrier(void)
{
	__asm__ volatile("" ::: "memory");
}

/*
 * L = P x F into the look the hook does not read, then flip sel. P x F is F with rows 0 and 2
 * exchanged, exact. A hook already inside a pass keeps the look it took.
 */
void main_rbswap_update(void)
{
	volatile struct main_rbswap_hook_state *s = FOVEA_SHARED_PTR(main_rbswap_hk);
	int32_t f[FOVEA_IMG_MAT_N], g[2];
	int8_t t[MAIN_RBSWAP_TONE_N];
	unsigned int next = (s->sel & 1) ^ 1;
	bool film = main_film_look(f);
	bool tint = main_film_gains(g);
	bool tone = main_film_tone(t);

	for (unsigned int r = 0; r < 3; r++) {
		unsigned int from = main_rbswap_on && r != 1 ? 2 - r : r;

		for (unsigned int c = 0; c < 3; c++)
			s->look[next][3 * r + c] = f[3 * from + c];
	}
	s->gain[next][0] = g[0];
	s->gain[next][1] = g[1];
	for (unsigned int i = 0; i < MAIN_RBSWAP_TONE_N; i++)
		s->tone[next][i] = t[i];
	main_rbswap_barrier();
	s->sel = next;
	main_rbswap_barrier();
	s->enable = main_rbswap_on || film || tint || tone;
}

/* After the img_exec hook is installed. */
void main_rbswap_start(void)
{
	volatile struct main_rbswap_hook_state *s = FOVEA_SHARED_PTR(main_rbswap_hk);

	main_rbswap_update();
	main_rbswap_st.installed = true;
	main_rbswap_st.m_seq = s->m_seq;
	fovea_log_info(&main_rbswap_log, "R/B swap %s, film look %s", main_rbswap_on ? "on" : "off",
			main_film_name());
}

/*
 * Logs the input matrix of the last swapped still pass (a copy torn by a new pass waits a tick; live
 * view's passes are not logged) and the first CPU1 pass (passed through unchanged).
 */
void main_rbswap_tick(void)
{
	volatile struct main_rbswap_hook_state *s = FOVEA_SHARED_PTR(main_rbswap_hk);
	struct main_rbswap_state *st = &main_rbswap_st;
	uint16_t m[FOVEA_IMG_MAT_N], out[FOVEA_IMG_MAT_N];
	uint32_t seq = s->m_seq, mode = s->m_mode;

	if (!st->installed)
		return;
	if (s->p_seq != st->p_seq) {
		uint8_t p[MAIN_RBSWAP_SNAP_BYTES];
		uint32_t pseq = s->p_seq, pmode = s->p_mode;

		for (unsigned int i = 0; i < MAIN_RBSWAP_SNAP_BYTES; i++)
			p[i] = s->p[i];
		if (s->p_seq == pseq) {	/* not torn by a newer pass */
			fovea_log_dbg(&main_rbswap_log, "IMG_PARAM ucMode %02x (%u passes)", pmode,
					pseq - st->p_seq);
			for (unsigned int o = 0; o < MAIN_RBSWAP_SNAP_BYTES; o += 12)
				fovea_log_dbg(&main_rbswap_log, "  P+%02x %08x %08x %08x", o,
						main_rbswap_le32(p + o), main_rbswap_le32(p + o + 4),
						main_rbswap_le32(p + o + 8));
			st->p_seq = pseq;
		}
	}
	if (s->cpu1 && !st->cpu1_seen) {
		st->cpu1_seen = true;
		fovea_log_err(&main_rbswap_log, "img_exec ran on CPU1 (%u passes, not swapped)",
			       s->cpu1);
	}
	if (seq == st->m_seq)
		return;
	if (mode == 0x07 || mode == 0x08) {	/* live view, every frame: stills only */
		st->m_seq = seq;
		return;
	}
	for (unsigned int i = 0; i < FOVEA_IMG_MAT_N; i++) {
		m[i] = (uint16_t)s->m[i];
		out[i] = (uint16_t)s->out[i];
	}
	if (s->m_seq != seq)
		return;
	fovea_log_info(&main_rbswap_log, "still ucMode %02x: %u changed passes, M -> L x M", mode,
			seq - st->m_seq);
	for (unsigned int r = 0; r < 3; r++) {
		fovea_log_info(&main_rbswap_log, "  M%u   %04x %04x %04x", r, m[3 * r], m[3 * r + 1],
				m[3 * r + 2]);
		fovea_log_info(&main_rbswap_log, "  LxM%u %04x %04x %04x", r, out[3 * r],
				out[3 * r + 1], out[3 * r + 2]);
	}
	fovea_log_info(&main_rbswap_log, "  gains R %03x -> %03x  B %03x -> %03x", s->g_in[0],
			s->g_out[0], s->g_in[1], s->g_out[1]);
	fovea_log_info(&main_rbswap_log, "  sharp %d -> %d  contrast %d -> %d",
			s->t_in[MAIN_RBSWAP_SHARP], s->t_out[MAIN_RBSWAP_SHARP],
			s->t_in[MAIN_RBSWAP_CONTRAST], s->t_out[MAIN_RBSWAP_CONTRAST]);
	fovea_log_info(&main_rbswap_log, "  sat %d -> %d  nf %d -> %d",
			s->t_in[MAIN_RBSWAP_SATURATION], s->t_out[MAIN_RBSWAP_SATURATION],
			s->t_in[MAIN_RBSWAP_NF], s->t_out[MAIN_RBSWAP_NF]);
	st->m_seq = seq;
}

void main_rbswap_status(void)
{
	const volatile struct main_rbswap_hook_state *s = FOVEA_SHARED_PTR(main_rbswap_hk);

	if (!main_rbswap_st.installed)
		return;
	fovea_log_info(&main_rbswap_log, "rbswap %s: cls %u/%u/%u", s->enable ? "on" : "off",
			s->cls[0], s->cls[1], s->cls[2]);
	fovea_log_info(&main_rbswap_log, "  cls3 %u e1 %u swapped e1 %u e2 %u", s->cls[3], s->eng1,
			s->swaps[0], s->swaps[1]);
	fovea_log_info(&main_rbswap_log, "  identity %u no_param %u kept %u cpu1 %u", s->identity,
			s->no_param, s->kept, s->cpu1);
	fovea_log_info(&main_rbswap_log, "  toned %u tone kept %u", s->toned, s->t_kept);
}
#endif
