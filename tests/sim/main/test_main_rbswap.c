/* The main plugin's R/B swap hook (sdk/projects/main/main_rbswap_hook.c, bound here as main_img_hook.c
   binds it in the plugin) in the GDB simulator, with
   img_exec.S (img_exec at its real address with its real entry bytes), ../hooks/sim_start.S and
   ../hooks/support.S. plugin_main sets sim_exit_code to the failure bit mask (0 = pass):
     1   install failed, or a pass changed the result or a callee-saved register / SP
     2   option off: the pass sees the camera matrix M, nothing counted as swapped
     4   on, live view (ucMode 7, engine 2): the pass sees P x M (rows 0 and 2 of M exchanged), M is
         restored afterwards
     8   on, classes 2 (ucMode 0x15) and 3 (ucMode 6, 0x40): not swapped
     16  on, an identity class 0 pass: not swapped, identity counted
     32  on, still (ucMode 9, engine 1): P x M, its ucMode and input matrix recorded
     64  on, the matrix changes during the pass: the hook keeps the new matrix (kept counted)
     128 on, no IMG_PARAM: the original runs, no_param counted
     256 off again: passes through
     512 the per-class and engine-1 counters
     1024 a film look (TealOrange, Q12) on a still: L x M with exact row sums, input and output
          recorded; the look in look[1] is taken once sel flips to it
     2048 a mono look (MonoRed): identical rows, so the pass is grey; restored afterwards
     4096 a tinted look (Portra 400, row sums != 1.0): the rows' sums follow it (warm white)
     8192 the IMG_PARAM snapshot: an engine-1 WB pass with the look off is snapshotted (matrix
          bytes at +0x18, ucMode) and passes unchanged; live view (engine 2) and identity passes
          are not
     16384 a white-balance shift: gains R x1.1, B x0.85 during the pass (R's ucMode 3 copy at
          +0x44 with R, an unrelated +0x44 untouched), restored after; gains stored by the firmware
          during the pass are kept (g_kept); recorded in g_in / g_out
     32768 the look's tone: sharpness, contrast and noise filter set during a still and a live-view
          pass and restored after, a KEEP field and an out-of-range field untouched, a value the
          firmware stores during the pass kept (t_kept); identity passes and the look off not
          toned; recorded in t_in / t_out
     65536 the fixed white balance: the pass's 5300 K gains (+0x32, +0x34) x the factors in place
          of the camera's gains (R's ucMode 3 copy with R), restored after; the shift on top; half
          strength halfway between; 5300 K gains that are no gains keep the camera's (wb_skip);
          recorded in g_in / g_out / g_day
     131072 the body's white balance (fovea_img_wb): its table's 3000 K and 5300 K points (on
          Daylight's 0x106 / 0xBD the factors give the logged Tungsten gains 0x9A / 0x13D),
          3800 K mired-linear between 3600 and 3900 K, clamped outside 3000..7500 K
     262144 ucMode 1B, engine 1 (class 0, IMG_CTRL +0x60 never set by an ORF's save): nothing read
          or written through +0x60, look off (no snapshot) or on (not swapped); no_param counted
   The test sets the look the task (main_rbswap.c) would: L = P for the R/B swap alone.
   The exit status keeps 8 bits: it is the mask's low 7 bits, plus 128 when a check of 128 or
   above failed; the whole mask goes to stdout ("fail mask ..."). */
#include <fovea.h>

#include "../../../sdk/projects/main/main_rbswap.h"

unsigned call_fw_exec_caller(void *ctrl);
void sim_write(const void *buf, unsigned int len);

volatile uint32_t mock_args[12]; /* the irq/cache mocks record here */
uint32_t sim_exit_code = 99;
volatile int16_t seen_mat[9]; /* written by the img_exec mock */
volatile uint32_t store_new;
volatile uint16_t seen_gains[3]; /* written by the img_exec mock: +0x2A, +0x30, +0x44 */
volatile uint32_t store_gain;	/* the mock then stores 0x111 into +0x2A */
volatile int8_t seen_tone[4];	/* written by the img_exec mock: +0x4C, +0x4D, +0x50, +0x51 */
volatile uint32_t store_tone;	/* the mock then stores 1 into +0x4D */

static const int16_t camera[9] = { 0xB5, -0x1C, -0x19, -0x1C, 0xC0, -0x24, 0x01, -0x44, 0xC3 };
static const int16_t pxm[9] = { 0x01, -0x44, 0xC3, -0x1C, 0xC0, -0x24, 0xB5, -0x1C, -0x19 };
static const int16_t identity[9] = { 0x80, 0, 0, 0, 0x80, 0, 0, 0, 0x80 };
/* Q12 looks and L x camera, rounded independently (sdk/projects/main/tools/film_expect.py) */
static const int32_t look_p[9] = { 0, 0, 4096, 0, 4096, 0, 4096, 0, 0 };
static const int32_t look_teal[9] = { 4561, 681, -1146, -25, 3785, 336, -1119, 1069, 4146 };
static const int16_t teal_cam[9] = { 196, 20, -88, -27, 172, -17, -56, -11, 195 };
static const int32_t look_monored[9] = { 2457, 1516, 123, 2457, 1516, 123, 2457, 1516, 123 };
static const int16_t monored_cam[9] = { 98, 52, -22, 98, 52, -22, 98, 52, -22 };
static const int32_t look_portra[9] = { 4159, 306, -217, 89, 3916, 80, -579, 738, 3599 };
static const int16_t portra_cam[9] = { 181, -10, -38, -23, 182, -31, -30, -21, 168 };

static uint32_t ctrl_mem[0xC8 / 4], param_mem[0x60 / 4];
static uint8_t *const ctrl = (uint8_t *)ctrl_mem;
static uint8_t *const param = (uint8_t *)param_mem;

static int16_t *mat(void)
{
	return (int16_t *)(param + FOVEA_IMG_PARAM_MAT);
}

static int same(const volatile int16_t *a, const int16_t *b)
{
	for (int i = 0; i < 9; i++)
		if (a[i] != b[i])
			return 0;
	return 1;
}

/* One pass with ucMode `mode`, engine 2 if `eng2`, ashMat = `m`; returns the img_exec result. */
static unsigned pass(unsigned mode, int eng2, const int16_t *m)
{
	ctrl[FOVEA_IMG_CTRL_MODE] = (uint8_t)mode;
	*(uint32_t *)(ctrl + FOVEA_IMG_CTRL_FLAG) = eng2 ? FOVEA_IMG_FLAG_ENGINE2 : 0;
	*(uint8_t **)(ctrl + FOVEA_IMG_CTRL_PARAM) = param;
	memcpy(mat(), m, sizeof(camera));
	for (int i = 0; i < 9; i++)
		seen_mat[i] = 0x7777;
	return call_fw_exec_caller(ctrl);
}

/* The pass saw `in` and left `out` in ashMat. */
static int saw(const int16_t *in, const int16_t *out)
{
	return same(seen_mat, in) && same(mat(), out);
}

static void set_look(volatile struct main_rbswap_hook_state *s, unsigned int sel, const int32_t *l)
{
	for (int i = 0; i < 9; i++)
		s->look[sel][i] = l[i];
	s->gain[sel][0] = 4096;	/* no white-balance shift */
	s->gain[sel][1] = 4096;
	s->wb[sel][0] = 4096;	/* no fixed white balance */
	s->wb[sel][1] = 4096;
	s->wb_mix[sel] = 0;
	for (int i = 0; i < MAIN_RBSWAP_TONE_N; i++)
		s->tone[sel][i] = MAIN_RBSWAP_TONE_KEEP;
}

/* The pass saw tone a, and IMG_PARAM holds b afterwards (sharp, contrast, saturation, nf). */
static int tone_is(const int8_t *a, const int8_t *b)
{
	static const uint8_t at[4] = { 0x4C, 0x4D, 0x50, 0x51 };

	for (int i = 0; i < 4; i++)
		if (seen_tone[i] != a[i] || (int8_t)param[at[i]] != b[i])
			return 0;
	return 1;
}

static void set_tone(int8_t sharp, int8_t contrast, int8_t sat, int8_t nf)
{
	param[0x4C] = (uint8_t)sharp;
	param[0x4D] = (uint8_t)contrast;
	param[0x50] = (uint8_t)sat;
	param[0x51] = (uint8_t)nf;
}

static uint16_t *gain_at(unsigned int off)
{
	return (uint16_t *)(param + off);
}

FOVEA_HOOK(img_exec, main_rbswap_exec);

void plugin_main(uint32_t load_base, uint32_t image_size)
{
	volatile struct main_rbswap_hook_state *s = FOVEA_SHARED_PTR(main_rbswap_hk);
	volatile uint32_t *words = (volatile uint32_t *)s;
	int16_t updated[9];
	int fail = 0;

	(void)load_base;
	(void)image_size;
	for (unsigned i = 0; i < sizeof(struct main_rbswap_hook_state) / 4; i++)
		words[i] = 0;

	if (fovea_hook_install(&fovea_hook_img_exec) != 0)
		fail |= 1;

	if (pass(7, 1, camera) != 0x2d00)
		fail |= 1;
	if (!saw(camera, camera) || s->swaps[1] != 0)
		fail |= 2;

	set_look(s, 0, look_p);
	s->sel = 0;
	s->enable = 1;
	if (pass(7, 1, camera) != 0x2d00)
		fail |= 1;
	if (!saw(pxm, camera) || s->swaps[1] != 1 || s->swaps[0] != 0 || s->m_seq != 0)
		fail |= 4;

	pass(0x15, 1, camera);
	if (!saw(camera, camera))
		fail |= 8;
	pass(6, 0, camera);
	if (!saw(camera, camera))
		fail |= 8;
	pass(0x40, 0, camera);
	if (!saw(camera, camera) || s->swaps[0] != 0)
		fail |= 8;

	pass(0, 0, identity);
	if (!saw(identity, identity) || s->identity != 1 || s->swaps[0] != 0)
		fail |= 16;

	pass(9, 0, camera);
	if (!saw(pxm, camera) || s->swaps[0] != 1 || s->m_seq != 1 || s->m_mode != 9 ||
	    !same(s->m, camera) || !same(s->out, pxm))
		fail |= 32;

	store_new = 1;
	pass(7, 1, camera);
	store_new = 0;
	memcpy(updated, pxm, sizeof(updated));
	updated[1] = 0x40;
	if (!saw(pxm, updated) || s->kept != 1)
		fail |= 64;

	*(uint8_t **)(ctrl + FOVEA_IMG_CTRL_PARAM) = 0;
	if (call_fw_exec_caller(ctrl) != 0x2d00 || s->no_param != 1)
		fail |= 128;

	s->enable = 0;
	pass(9, 0, camera);
	if (!saw(camera, camera) || s->swaps[0] != 1 || s->m_seq != 1)
		fail |= 256;

	/* passes: 7, 7, 0x15, 6, 0x40, 0, 9, 7, 7 (no IMG_PARAM), 9; engine 1: 6, 0x40, 0, 9, 9 */
	if (s->cls[0] != 5 || s->cls[1] != 2 || s->cls[2] != 1 || s->cls[3] != 2 || s->eng1 != 5 ||
	    s->cpu1 != 0 || s->swaps[1] != 2)
		fail |= 512;

	set_look(s, 1, look_teal);
	s->enable = 1;
	pass(9, 0, camera);	/* sel still 0: the swap */
	if (!saw(pxm, camera))
		fail |= 1024;
	s->sel = 1;
	pass(9, 0, camera);
	if (!saw(teal_cam, camera) || s->m_seq != 3 || !same(s->out, teal_cam) ||
	    !same(s->m, camera))
		fail |= 1024;

	set_look(s, 0, look_monored);
	s->sel = 0;
	pass(7, 1, camera);
	if (!saw(monored_cam, camera))
		fail |= 2048;

	{
		uint32_t before = s->p_seq;

		s->enable = 0;
		pass(7, 1, camera);		/* live view: no snapshot */
		pass(0, 0, identity);		/* identity: no snapshot */
		if (s->p_seq != before)
			fail |= 8192;
		param[0x10] = 0xA5;
		pass(9, 0, camera);
		if (!saw(camera, camera) || s->p_seq != before + 1 || s->p_mode != 9 ||
		    s->p[0x10] != 0xA5 || memcmp((const void *)(s->p + FOVEA_IMG_PARAM_MAT), camera,
						 sizeof(camera)))
			fail |= 8192;
		s->enable = 1;
	}

	/* 16384: the white-balance shift on the gains */
	{
		volatile uint16_t *seen = (volatile uint16_t *)seen_gains;

		set_look(s, 0, look_p);
		s->gain[0][0] = 4506;	/* x1.1 */
		s->gain[0][1] = 3482;	/* x0.85 */
		s->sel = 0;
		s->enable = 1;
		*gain_at(0x2A) = 0x106;
		*gain_at(0x30) = 0xBD;
		*gain_at(0x44) = 0x106;	/* ucMode 3's copy of R */
		pass(3, 0, camera);
		/* 0x106 * 1.1 = 288.2 -> 0x120; 0xBD * 0.85 = 160.7 -> 0xA1 */
		if (seen[0] != 0x120 || seen[1] != 0xA1 || seen[2] != 0x120 ||
		    *gain_at(0x2A) != 0x106 || *gain_at(0x30) != 0xBD || *gain_at(0x44) != 0x106 ||
		    s->g_in[0] != 0x106 || s->g_out[0] != 0x120 || s->g_in[1] != 0xBD ||
		    s->g_out[1] != 0xA1)
			fail |= 16384;
		*gain_at(0x44) = 0;	/* ucModes 0/1: +0x44 is not R */
		pass(1, 0, camera);
		if (seen[2] != 0 || *gain_at(0x44) != 0)
			fail |= 16384;
		store_gain = 1;		/* the firmware stores a new R gain during the pass */
		pass(1, 0, camera);
		store_gain = 0;
		if (*gain_at(0x2A) != 0x111 || s->g_kept != 1)
			fail |= 16384;
		*gain_at(0x2A) = 0x106;
	}

	/* 32768: the look's tone */
	{
		static const int8_t cam[4] = { 0, 2, 1, 5 };	/* nf 5: outside -2..2 */
		static const int8_t look[4] = { -2, -1, 1, 5 };	/* saturation KEEP, nf left */
		static const int8_t kept[4] = { 0, 1, 1, 5 };	/* contrast stored by the firmware */
		uint32_t toned;

		set_look(s, 0, look_p);
		s->tone[0][MAIN_RBSWAP_SHARP] = -2;
		s->tone[0][MAIN_RBSWAP_CONTRAST] = -1;
		s->tone[0][MAIN_RBSWAP_NF] = -2;
		s->sel = 0;
		s->enable = 1;
		toned = s->toned;
		set_tone(0, 2, 1, 5);
		pass(1, 0, camera);
		if (!tone_is(look, cam) || s->toned != toned + 1 || s->t_in[0] != 0 ||
		    s->t_in[1] != 2 || s->t_out[0] != -2 || s->t_out[1] != -1 || s->t_out[2] != 1 ||
		    s->t_out[3] != 5)
			fail |= 32768;
		store_tone = 1;
		pass(1, 0, camera);
		store_tone = 0;
		if (!tone_is(look, kept) || s->t_kept != 1)
			fail |= 32768;
		set_tone(0, 2, 1, 5);
		pass(7, 1, camera);	/* live view */
		if (!tone_is(look, cam) || s->toned != toned + 3)
			fail |= 32768;
		pass(0, 0, identity);
		if (!tone_is(cam, cam) || s->toned != toned + 3)
			fail |= 32768;
		s->enable = 0;
		pass(1, 0, camera);
		if (!tone_is(cam, cam) || s->toned != toned + 3)
			fail |= 32768;
		s->enable = 1;
		set_tone(0, 0, 0, 0);
	}

	/* 65536: the fixed white balance */
	{
		volatile uint16_t *seen = (volatile uint16_t *)seen_gains;

		set_look(s, 0, look_p);
		s->wb[0][0] = 3255;	/* 3800 K on the E-PL3 (fovea_img_wb) */
		s->wb[0][1] = 5001;
		s->wb_mix[0] = 4096;
		s->sel = 0;
		s->enable = 1;
		*gain_at(0x2A) = 0x12E;	/* the camera's (auto) */
		*gain_at(0x30) = 0xBA;
		*gain_at(0x44) = 0x12E;	/* ucMode 3's copy of R */
		*gain_at(0x32) = 0x106;	/* 5300 K */
		*gain_at(0x34) = 0xBD;
		pass(3, 0, camera);
		/* 0x106 x 3255 / 4096 = 208.2 -> 0xD0; 0xBD x 5001 / 4096 = 230.8 -> 0xE7 */
		if (seen[0] != 0xD0 || seen[1] != 0xE7 || seen[2] != 0xD0 ||
		    *gain_at(0x2A) != 0x12E || *gain_at(0x30) != 0xBA || *gain_at(0x44) != 0x12E ||
		    *gain_at(0x32) != 0x106 || *gain_at(0x34) != 0xBD || s->g_in[0] != 0x12E ||
		    s->g_in[1] != 0xBA || s->g_out[0] != 0xD0 || s->g_out[1] != 0xE7 ||
		    s->g_day[0] != 0x106 || s->g_day[1] != 0xBD || s->wb_skip != 0)
			fail |= 65536;
		s->gain[0][0] = 4506;	/* the shift on top: 0xD0 x 1.1 = 228.8 -> 0xE5 */
		pass(1, 0, camera);
		if (seen[0] != 0xE5 || seen[1] != 0xE7 || *gain_at(0x2A) != 0x12E)
			fail |= 65536;
		s->gain[0][0] = 4096;
		s->wb_mix[0] = 2048;	/* half strength: 0x12E -> 0xFF, 0xBA -> 0xD1 (208.5) */
		pass(1, 0, camera);
		if (seen[0] != 0xFF || seen[1] != 0xD1)
			fail |= 65536;
		s->wb_mix[0] = 4096;
		*gain_at(0x32) = 0;	/* no 5300 K gain: the camera's kept */
		pass(1, 0, camera);
		if (seen[0] != 0x12E || seen[1] != 0xBA || s->wb_skip != 1 ||
		    *gain_at(0x2A) != 0x12E || *gain_at(0x30) != 0xBA)
			fail |= 65536;
		set_look(s, 0, look_p);
		*gain_at(0x2A) = 0x106;
		*gain_at(0x30) = 0xBD;
		*gain_at(0x44) = 0;
		*gain_at(0x34) = 0;
	}

	/* 131072: the body's white balance */
	{
		static const struct {
			unsigned int k;
			int32_t r, b;
		} want[] = {
			{ 3000, 2408, 6870 }, { 5300, 4096, 4096 }, { 3800, 3255, 5001 },
			{ 2000, 2408, 6870 }, { 7500, 4878, 3272 }, { 14000, 4878, 3272 },
		};

		for (unsigned int i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
			int32_t r, b;

			fovea_img_wb(want[i].k, &r, &b);
			if (r != want[i].r || b != want[i].b)
				fail |= 131072;
		}
		if (((0x106 * 2408 + 2048) >> 12) != 0x9A || ((0xBD * 6870 + 2048) >> 12) != 0x13D)
			fail |= 131072;
	}

	/* 262144: ucMode 1B has no IMG_PARAM; a readable one here shows any use of +0x60 */
	{
		uint32_t snaps = s->p_seq, swaps = s->swaps[0], none = s->no_param;

		set_look(s, 0, look_p);
		s->sel = 0;
		s->enable = 0;
		if (pass(0x1B, 0, camera) != 0x2d00 || !saw(camera, camera))
			fail |= 262144;
		s->enable = 1;
		if (pass(0x1B, 0, camera) != 0x2d00 || !saw(camera, camera))
			fail |= 262144;
		if (s->p_seq != snaps || s->swaps[0] != swaps || s->no_param != none + 2)
			fail |= 262144;
	}

	set_look(s, 1, look_portra);
	s->sel = 1;
	pass(9, 0, camera);
	if (!saw(portra_cam, camera) || !same(s->out, portra_cam))
		fail |= 4096;
	s->enable = 0;

	fovea_hook_remove(&fovea_hook_img_exec);
	{
		char line[] = "fail mask 00000000\n";

		for (int i = 0; i < 8; i++)
			line[10 + i] = "0123456789abcdef"[(unsigned int)fail >> (28 - 4 * i) & 15u];
		sim_write(line, sizeof(line) - 1);
	}
	sim_exit_code = (fail & 0x7F) | (fail & ~0x7F ? 0x80 : 0);
}
