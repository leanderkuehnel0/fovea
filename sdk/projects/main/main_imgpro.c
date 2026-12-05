/*
 * main: the image-processing hooks (body.h imgpro) on the pass builder (imgpro_p_build) and the
 * Y-curve pick (imgpro_curve), for three users:
 *  - the film look (main_film.c) on each develop pass of a normal picture mode, stills (CPU0) and
 *    live view (CPU2) alike: its tone (sharpness, contrast, saturation, noise filter: the s8 menu
 *    values in P; contrast selects the camera's curve), its tint (factors on the R and B
 *    white-balance gains, both sets of P: order R, B, G, G [camera 2026-11-24: under the Tungsten
 *    preset gain 1 is 0x19D, gain 0 0x98]) and its Highlight and Shadow on whatever curve the
 *    camera picked (main_curve_px.c);
 *  - option "Img trace": logs the passes as the firmware built them. CPU0 logs dumps itself: the
 *    first pass and each one whose picture mode, pass code, tone bytes or curve differ from the
 *    last one logged, and a sample every MAIN_IMGPRO_SAMPLE calls, at most MAIN_IMGPRO_BUDGET per
 *    hook and boot. Another core's log records are dropped (no ring 1 slots without cpu1_sources:
 *    camera 2026-11-24), so CPU2 publishes what it applied in a shared snapshot that the plugin
 *    task logs. The task also logs the live-view WB gains when they change;
 *  - option "Img test": an obvious change to prove a stage, instead of the look: "WBRx2" doubles R
 *    (strong red cast [camera 2026-11-24]), "Tone" sets sharpness, contrast and saturation to -2
 *    (saturated colours visibly weaker [camera]), "InvCurve" inverts the curve of stills [camera].
 *
 * Camera results 2026-11-24: live view runs the builder on CPU2 about 20 times a second and the
 * curve pick about 5 times; a still runs both on CPU0 for its three formats; P's tone bytes are
 * the menu values (contrast -2..+2, gradation 1 = High Key; the picks were the tables of the static
 * analysis); writes into P after the builder and a returned curve reach the JPEG.
 *
 * The hooks are written while no pass runs on any core (their 5 patched bytes are not written
 * atomically, and CPU2 runs live view): at boot in a short live-view pause
 * (main_imgpro_install_paused), or, when that is refused, after MAIN_IMGPRO_SETTLE of playback; as
 * soon as one of the users wants them, and they stay for the boot; without a user they pass every call through. The
 * film's parameters are a set the task builds into the copy the hooks do not read and then
 * publishes by flipping sel. Hook code reads and writes only FOVEA_SHARED data, through its
 * uncached alias; the curves it returns are written that way too and given to the firmware by
 * their cached address, as the stock tables'. Each core alternates two curve buffers, so the one
 * the image processor may still read is never rewritten by the next change.
 */
#include "main.h"
#include "main_curve_px.h"
#include "main_imgpro.h"
#include "main_grain.h"
#if FOVEA_HAS_WB_BASE
#include "main_film.h"
#endif

#if FOVEA_HAS_IMGPRO
#define MAIN_IMGPRO_FILM FOVEA_HAS_WB_BASE	/* the film options live with the colour look */
#define MAIN_IMGPRO_CORES 3u
#define MAIN_IMGPRO_BUDGET 96u		/* CPU0 dumps per hook and boot */
#define MAIN_IMGPRO_SAMPLE 512u		/* calls on one core between two sampled dumps */
#define MAIN_IMGPRO_SETTLE (500u / MAIN_TICK_MS)
#define MAIN_IMGPRO_BOOT_DELAY (2000u / MAIN_TICK_MS)	/* plugin start to the boot pause */
#define MAIN_IMGPRO_LV_SETTLE (1000u / MAIN_TICK_MS)	/* live view this long before it */
#define MAIN_IMGPRO_STILL_US 150000u	/* displayed frame unchanged this long: no frame is made */
#define MAIN_IMGPRO_QUIET_MAX_US 600000u	/* give up waiting for that after this */
#define MAIN_IMGPRO_POLL_MS 10
#define MAIN_IMGPRO_PAUSED_CHECK_MS 20	/* hooks in place, still paused: CPU2 must not call */
#define MAIN_IMGPRO_PAUSE_TRIES 20u	/* boot pause attempts while the live view is not idle */
#define MAIN_IMGPRO_PAUSE_EVERY (1000u / MAIN_TICK_MS)
#define MAIN_IMGPRO_LOG_TICKS (2000u / MAIN_TICK_MS)
#define MAIN_IMGPRO_TONE_TEST (-2)
#define MAIN_IMGPRO_TONE_N 4u
#define MAIN_IMGPRO_KEEP 0x7F

enum { MAIN_IMGPRO_PB, MAIN_IMGPRO_CV, MAIN_IMGPRO_HOOKS };
enum { MAIN_IMGTEST_OFF, MAIN_IMGTEST_WB, MAIN_IMGTEST_TONE, MAIN_IMGTEST_CURVE, MAIN_IMGTEST_N };

/* P's tone bytes in the film table's order, and the menu range of each. */
static const uint16_t main_imgpro_tone_at[MAIN_IMGPRO_TONE_N] = {
	FOVEA_IMGP_SHARP, FOVEA_IMGP_CONTRAST, FOVEA_IMGP_SATURATION, FOVEA_IMGP_NF,
};
/* noise filter: -2 Off, -1 Low, 0 Standard, 1 High (its readers compare with -2, -1, 1 only:
   0x604B55D5) */
static const int8_t main_imgpro_tone_max[MAIN_IMGPRO_TONE_N] = { 2, 2, 2, 1 };

/* The film's parameters for the hooks, built by the task. */
struct main_imgpro_set {
	uint32_t gen;			/* +1 per build, never 0 */
	uint32_t curve;			/* adj applies */
	int32_t gain[2];		/* Q12 factors on R and B */
	int8_t tone[MAIN_IMGPRO_TONE_N];	/* MAIN_IMGPRO_KEEP: the camera's */
	uint16_t adj[MAIN_CURVE_ADJ_N];	/* Highlight and Shadow on the 10-bit output */
};

/* Both cores' view: written by the task (options, sel) and by the hooks (counters, snapshot). */
struct main_imgpro_shared {
	uint32_t sel;			/* the set the hooks read */
	uint32_t trace, test;
	uint32_t calls[MAIN_IMGPRO_HOOKS][MAIN_IMGPRO_CORES];
	uint32_t sig[MAIN_IMGPRO_HOOKS];	/* CPU0's last dump, odd; 0 none */
	uint32_t dumps[MAIN_IMGPRO_HOOKS];
	uint32_t tested[MAIN_IMGPRO_HOOKS][MAIN_IMGPRO_CORES];
	uint32_t toned[MAIN_IMGPRO_CORES], tinted[MAIN_IMGPRO_CORES], curved[MAIN_IMGPRO_CORES];
	uint32_t other;			/* builder passes of another type than develop */
	/* each core's curve buffers: the one last returned, and what each was built from */
	uint32_t cur[MAIN_IMGPRO_CORES];
	uint32_t from[MAIN_IMGPRO_CORES][2], gen_of[MAIN_IMGPRO_CORES][2];
	/* another core's last develop pass after the hook, for the task's log */
	uint32_t snap_seq, snap_core, snap_mode, snap_curve;
	int8_t snap_tone[MAIN_IMGPRO_TONE_N];
	uint16_t snap_gain[4];
};

static FOVEA_SHARED struct main_imgpro_shared main_imgpro_sh;
static FOVEA_SHARED struct main_imgpro_set main_imgpro_sets[2];
static FOVEA_SHARED uint16_t main_imgpro_curves[MAIN_IMGPRO_CORES][2][MAIN_CURVE_N];
/* InvCurve: the stock identity curve (0x605D8144: 0x3FF i / 255) upside down */
static FOVEA_SHARED uint16_t main_imgpro_inv[MAIN_CURVE_N];

struct main_imgpro_state {
	bool inited, installed, failed, waiting, pending, pause_tried;
	uint32_t ticks, play_ticks, lv_ticks, log_at;
	uint32_t pause_tries, pause_next;	/* boot pause attempts made, tick of the next */
	struct fovea_lv_idle refused;	/* the last refusal logged */
	uint32_t film_seq, gen;
	bool film_wants, grain_wants;
	uint16_t gains[FOVEA_IMGP_LV_GAINS_N];
	bool gains_logged;
	uint32_t snap_logged;
	int r_pb, r_cv;
};

static struct main_imgpro_state main_imgpro_st;
static uint16_t main_imgpro_adj[MAIN_CURVE_ADJ_N];	/* the task's build of a set's adj */

static FOVEA_LOG_MODULE(main_imgpro_log, "imgpro", FOVEA_LOG_INFO);

static const char *const main_imgtest_names[MAIN_IMGTEST_N] = {
	"Off", "WBRx2", "Tone", "InvCurve",
};

static void main_imgpro_apply(const struct fovea_cfg_opt *o, int32_t old);

static FOVEA_CFG_GROUP(main_grp_debug, "Debug", 8);
FOVEA_CFG_BOOL(main_imgtrace_on, "main.img.trace", "Img trace", &main_grp_debug, 0,
		.on_change = main_imgpro_apply);
FOVEA_CFG_ENUM(main_imgtest, "main.img.test", "Img test", &main_grp_debug, 0, main_imgtest_names,
		.on_change = main_imgpro_apply);

/* Any task: the hooks follow from the plugin task (main_imgpro_tick). */
static void main_imgpro_apply(const struct fovea_cfg_opt *o, int32_t old)
{
	(void)o;
	(void)old;
	fovea_log_info(&main_imgpro_log, "img trace %s, test %s", main_imgtrace_on ? "on" : "off",
			main_imgtest_names[main_imgtest]);
}

/* --- hook side: any core, shared data only --- */

static unsigned int main_imgpro_core(void)
{
	uint32_t c = FOVEA_CORE_ID();

	return c < MAIN_IMGPRO_CORES ? c : MAIN_IMGPRO_CORES - 1;
}

static uint32_t main_imgpro_rd16(const uint8_t *b, unsigned int at)
{
	return *(const volatile uint16_t *)(b + at);
}

static uint32_t main_imgpro_rd32(const uint8_t *b, unsigned int at)
{
	return *(const volatile uint32_t *)(b + at);
}

/* 4 bytes in memory order, for logs */
static uint32_t main_imgpro_bytes(const uint8_t *b, unsigned int at)
{
	return (uint32_t)b[at] << 24 | (uint32_t)b[at + 1] << 16 | (uint32_t)b[at + 2] << 8 |
	       b[at + 3];
}

/* The picker's packing of the picture mode: group << 24 | type << 16 | mode. */
static uint32_t main_imgpro_mode(const uint8_t *b)
{
	return (uint32_t)b[FOVEA_IMGP_MODE] << 24 | (uint32_t)b[FOVEA_IMGP_MODE + 1] << 16 |
	       main_imgpro_rd16(b, FOVEA_IMGP_MODE + 2);
}

/* A normal picture mode (group 0: Natural, Vivid, ...), not an art filter or scene. */
static bool main_imgpro_normal(const uint8_t *b)
{
	return b[FOVEA_IMGP_MODE] == 0;
}

static uint32_t main_imgpro_mix(uint32_t h, uint32_t v)
{
	return (h ^ v) * 0x01000193u;
}

/* CPU0: true when this call is to be dumped (a changed signature or a sample, within budget). */
static bool main_imgpro_due(volatile struct main_imgpro_shared *s, unsigned int h, uint32_t sig,
			    uint32_t n)
{
	sig |= 1u;
	if (s->sig[h] == sig && n % MAIN_IMGPRO_SAMPLE)
		return false;
	if (s->dumps[h] >= MAIN_IMGPRO_BUDGET)
		return false;
	s->dumps[h]++;
	s->sig[h] = sig;
	if (s->dumps[h] == MAIN_IMGPRO_BUDGET)
		fovea_log_warn(&main_imgpro_log, "hook %u: dump budget %u spent", h,
				MAIN_IMGPRO_BUDGET);
	return true;
}

static uint32_t main_imgpro_pb_sig(const uint8_t *b)
{
	uint32_t h = main_imgpro_mix(0x811C9DC5u, main_imgpro_mode(b));

	h = main_imgpro_mix(h, main_imgpro_rd16(b, FOVEA_IMGP_CODE) << 16 |
			    main_imgpro_rd16(b, FOVEA_IMGP_FMT));
	for (unsigned int at = FOVEA_IMGP_SHARP; at < FOVEA_IMGP_EXTRA + 8u; at++)
		h = main_imgpro_mix(h, b[at]);
	h = main_imgpro_mix(h, main_imgpro_rd16(b, FOVEA_IMGP_CURVE_OFF));
	return main_imgpro_mix(h, main_imgpro_rd32(b, FOVEA_IMGP_IFINISH) != 0);
}

static void main_imgpro_log_gains(const char *what, const uint8_t *b, unsigned int at)
{
	fovea_log_info(&main_imgpro_log, what, main_imgpro_rd16(b, at), main_imgpro_rd16(b, at + 2),
			main_imgpro_rd16(b, at + 4), main_imgpro_rd16(b, at + 6));
}

static void main_imgpro_log_tone(const char *what, const uint8_t *b)
{
	fovea_log_info(&main_imgpro_log, what, (int8_t)b[FOVEA_IMGP_SHARP],
			(int8_t)b[FOVEA_IMGP_CONTRAST], (int8_t)b[FOVEA_IMGP_SATURATION],
			(int8_t)b[FOVEA_IMGP_NF]);
}

/* The pass as the firmware built it. */
static void main_imgpro_pb_dump(const void *ctx, const uint8_t *b, uint32_t n, unsigned int index)
{
	struct fovea_imgpro_raw r;

	fovea_log_info(&main_imgpro_log, "pb c0 n%u i%u mode %08x code %04x", n, index,
			main_imgpro_mode(b), main_imgpro_rd16(b, FOVEA_IMGP_CODE));
	fovea_log_info(&main_imgpro_log, "  fmt %04x path %04x fl %02x off %04x",
			main_imgpro_rd16(b, FOVEA_IMGP_FMT), main_imgpro_rd16(b, FOVEA_IMGP_PATH),
			b[FOVEA_IMGP_FLAGS], main_imgpro_rd16(b, FOVEA_IMGP_CURVE_OFF));
	fovea_log_info(&main_imgpro_log, "  ifin %08x lg %08x sv %d gr %d",
			main_imgpro_rd32(b, FOVEA_IMGP_IFINISH),
			main_imgpro_rd32(b, FOVEA_IMGP_LIVEGUIDE),
			(int16_t)main_imgpro_rd16(b, FOVEA_IMGP_SV), (int8_t)b[FOVEA_IMGP_GRADATION]);
	main_imgpro_log_gains("  gain %04x %04x %04x %04x", b, FOVEA_IMGP_GAIN);
	main_imgpro_log_gains("  gain2 %04x %04x %04x %04x", b, FOVEA_IMGP_GAIN2);
	main_imgpro_log_tone("  sh %d ct %d sat %d nf %d", b);
	fovea_log_info(&main_imgpro_log, "  sp %u x %08x %08x", b[FOVEA_IMGP_SPACE],
			main_imgpro_bytes(b, FOVEA_IMGP_EXTRA),
			main_imgpro_bytes(b, FOVEA_IMGP_EXTRA + 4));
	if (!fovea_imgpro_raw(ctx, index, &r))
		return;
	fovea_log_info(&main_imgpro_log, "  src %08x fmt %04x mem %u bayer %02x", r.addr, r.fmt,
			r.mem_w, r.bayer);
	fovea_log_info(&main_imgpro_log, "  use %ux%u ob %u %u", r.use_w, r.use_h, r.ob[0], r.ob[1]);
}

static uint16_t main_imgpro_scale(uint32_t v, int32_t f)
{
	int32_t r = ((int32_t)v * f + 2048) >> 12;

	return (uint16_t)(r < 1 ? 1 : r > 0xFFFF ? 0xFFFF : r);
}

/* The test of option "Img test" on a develop pass P just built; true if it took the pass. */
static bool main_imgpro_test_p(volatile struct main_imgpro_shared *s, uint8_t *b,
			       unsigned int core)
{
	volatile uint16_t *g = (volatile uint16_t *)(b + FOVEA_IMGP_GAIN);
	volatile uint16_t *t = (volatile uint16_t *)(b + FOVEA_IMGP_GAIN2);

	switch (s->test) {
	case MAIN_IMGTEST_WB:
		g[0] = main_imgpro_scale(g[0], 2 * 4096);
		t[0] = main_imgpro_scale(t[0], 2 * 4096);
		break;
	case MAIN_IMGTEST_TONE:
		b[FOVEA_IMGP_SHARP] = (uint8_t)MAIN_IMGPRO_TONE_TEST;
		b[FOVEA_IMGP_CONTRAST] = (uint8_t)MAIN_IMGPRO_TONE_TEST;
		b[FOVEA_IMGP_SATURATION] = (uint8_t)MAIN_IMGPRO_TONE_TEST;
		break;
	case MAIN_IMGTEST_CURVE:
		return true;	/* the curve hook's: no film on the pass either */
	default:
		return false;
	}
	s->tested[MAIN_IMGPRO_PB][core]++;
	return true;
}

/* The film's tone and tint on a develop pass P just built. A tone byte holding a value outside the
   menu's range (an unknown use) is left alone. */
static void main_imgpro_film_p(volatile struct main_imgpro_shared *s,
			       const volatile struct main_imgpro_set *set, uint8_t *b,
			       unsigned int core)
{
	volatile uint16_t *g = (volatile uint16_t *)(b + FOVEA_IMGP_GAIN);
	volatile uint16_t *t = (volatile uint16_t *)(b + FOVEA_IMGP_GAIN2);
	int32_t fr = set->gain[0], fb = set->gain[1];
	bool toned = false;

	if (!set->gen)
		return;		/* not built yet: zero gains and tones would be applied */
	if (fr != 4096 || fb != 4096) {
		g[0] = main_imgpro_scale(g[0], fr);
		g[1] = main_imgpro_scale(g[1], fb);
		t[0] = main_imgpro_scale(t[0], fr);
		t[1] = main_imgpro_scale(t[1], fb);
		s->tinted[core]++;
	}
	if (!main_imgpro_normal(b))
		return;
	for (unsigned int i = 0; i < MAIN_IMGPRO_TONE_N; i++) {
		int8_t want = set->tone[i], cur = (int8_t)b[main_imgpro_tone_at[i]];
		int8_t max = main_imgpro_tone_max[i];

		if (want == MAIN_IMGPRO_KEEP || want < -2 || want > max || cur < -2 || cur > max)
			continue;
		b[main_imgpro_tone_at[i]] = (uint8_t)want;
		toned = true;
	}
	s->toned[core] += toned;
}

/* Another core's pass as it leaves the hook, for the task's log. */
static void main_imgpro_snap(volatile struct main_imgpro_shared *s, const uint8_t *b,
			     unsigned int core)
{
	s->snap_core = core;
	s->snap_mode = main_imgpro_mode(b);
	for (unsigned int i = 0; i < MAIN_IMGPRO_TONE_N; i++)
		s->snap_tone[i] = (int8_t)b[main_imgpro_tone_at[i]];
	for (unsigned int i = 0; i < 4; i++)
		s->snap_gain[i] = (uint16_t)main_imgpro_rd16(b, FOVEA_IMGP_GAIN + 2 * i);
	s->snap_seq++;
}

static void main_imgpro_pb(void *ctx, void *p, unsigned int index)
{
	volatile struct main_imgpro_shared *s = FOVEA_SHARED_PTR(main_imgpro_sh);
	const volatile struct main_imgpro_set *set;
	unsigned int core = main_imgpro_core();
	uint8_t *b = p;
	uint32_t n;
	bool dump;

	FOVEA_ORIG(imgpro_p_build)(ctx, p, index);
	n = ++s->calls[MAIN_IMGPRO_PB][core];
	if (!b)
		return;
	if (b[FOVEA_IMGP_TYPE] != FOVEA_IMGP_TYPE_DEVELOP) {
		s->other++;
		return;
	}
	if (core == 0)
		main_grain_raw_before(ctx, index);	/* the raw, before the pass reads it */
	set = &FOVEA_SHARED_PTR(main_imgpro_sets)[0][s->sel & 1u];
	dump = core == 0 && s->trace &&
	       main_imgpro_due(s, MAIN_IMGPRO_PB, main_imgpro_pb_sig(b), n);
	if (dump)
		main_imgpro_pb_dump(ctx, b, n, index);
	if (!main_imgpro_test_p(s, b, core))
		main_imgpro_film_p(s, set, b, core);
	if (dump) {
		main_imgpro_log_tone("  -> sh %d ct %d sat %d nf %d", b);
		main_imgpro_log_gains("  -> gain %04x %04x %04x %04x", b, FOVEA_IMGP_GAIN);
	} else if (core != 0 && s->trace) {
		main_imgpro_snap(s, b, core);
	}
}
FOVEA_HOOK(imgpro_p_build, main_imgpro_pb);

/* The look's Highlight and Shadow on the curve c the camera picked, in this core's other buffer,
   unless that buffer already holds it (c not the caller's composed buffer, the set unchanged). */
static const void *main_imgpro_film_curve(volatile struct main_imgpro_shared *s,
					  const volatile struct main_imgpro_set *set,
					  const void *c, const void *buf, unsigned int core)
{
	unsigned int k = s->cur[core];
	uint32_t gen = set->gen;

	if (s->from[core][k] == (uint32_t)c && s->gen_of[core][k] == gen && c != buf)
		return main_imgpro_curves[core][k];
	k ^= 1u;
	main_curve_compose((uint16_t *)FOVEA_UNCACHED(main_imgpro_curves[core][k]), c,
			   (const uint16_t *)set->adj, NULL);
	s->from[core][k] = (uint32_t)c;
	s->gen_of[core][k] = gen;
	s->cur[core] = k;
	s->curved[core]++;
	return main_imgpro_curves[core][k];
}

static const void *main_imgpro_cv(const void *p, unsigned int flag, void *buf)
{
	volatile struct main_imgpro_shared *s = FOVEA_SHARED_PTR(main_imgpro_sh);
	const volatile struct main_imgpro_set *set;
	const void *c = FOVEA_ORIG(imgpro_curve)(p, flag, buf), *out = c;
	unsigned int core = main_imgpro_core();
	const uint8_t *b = p;
	uint32_t n = ++s->calls[MAIN_IMGPRO_CV][core], sig;
	unsigned int f;

	if (!b || !c || b[FOVEA_IMGP_TYPE] != FOVEA_IMGP_TYPE_DEVELOP)
		return c;
	set = &FOVEA_SHARED_PTR(main_imgpro_sets)[0][s->sel & 1u];
	if (s->test == MAIN_IMGTEST_CURVE) {
		if (core == 0) {
			s->tested[MAIN_IMGPRO_CV][core]++;
			out = main_imgpro_inv;
		}
	} else if (s->test == MAIN_IMGTEST_OFF && set->gen && set->curve && main_imgpro_normal(b) &&
		   !main_imgpro_rd32(b, FOVEA_IMGP_IFINISH)) {
		out = main_imgpro_film_curve(s, set, c, buf, core);
	}
	if (core != 0) {
		if (s->trace)
			s->snap_curve = (uint32_t)out;
		return out;
	}
	if (!s->trace)
		return out;
	f = fovea_dram_ptr(flag, 1) ? *(const volatile uint8_t *)flag : 0xFFu;
	sig = main_imgpro_mix(main_imgpro_mode(b), (uint32_t)c);
	sig = main_imgpro_mix(sig, b[FOVEA_IMGP_CONTRAST] | b[FOVEA_IMGP_GRADATION] << 8 | f << 16);
	sig = main_imgpro_mix(sig, (uint32_t)out);
	if (main_imgpro_due(s, MAIN_IMGPRO_CV, sig, n)) {
		fovea_log_info(&main_imgpro_log, "cv c0 n%u mode %08x ct %d gr %d", n,
				main_imgpro_mode(b), (int8_t)b[FOVEA_IMGP_CONTRAST],
				(int8_t)b[FOVEA_IMGP_GRADATION]);
		fovea_log_info(&main_imgpro_log, "  flag %u pick %08x -> %08x", f, (uint32_t)c,
				(uint32_t)out);
	}
	return out;
}
FOVEA_HOOK(imgpro_curve, main_imgpro_cv);

/* --- plugin task --- */

static void main_imgpro_init(void)
{
	volatile uint16_t *inv = FOVEA_SHARED_PTR(main_imgpro_inv)[0];

	for (unsigned int i = 0; i < MAIN_CURVE_N; i++)
		inv[i] = (uint16_t)(MAIN_CURVE_MAX -
				    (MAIN_CURVE_MAX * i + (MAIN_CURVE_N - 1) / 2) / (MAIN_CURVE_N - 1));
	main_imgpro_st.inited = true;
}

#if MAIN_IMGPRO_FILM
/* The film's set from the options into the copy the hooks do not read, then published. */
static void main_imgpro_build_set(void)
{
	struct main_imgpro_state *st = &main_imgpro_st;
	volatile struct main_imgpro_shared *s = FOVEA_SHARED_PTR(main_imgpro_sh);
	unsigned int next = (s->sel & 1u) ^ 1u;
	volatile struct main_imgpro_set *set = &FOVEA_SHARED_PTR(main_imgpro_sets)[0][next];
	int8_t tone[MAIN_FILM_TONE_N];
	int32_t g[2], h10, s10;
	bool tint = main_film_gains(g), toned = main_film_tone(tone);
	bool curve = main_film_curve(&h10, &s10);

	_Static_assert(MAIN_FILM_TONE_N == MAIN_IMGPRO_TONE_N, "tone fields");
	_Static_assert(MAIN_FILM_TONE_KEEP == MAIN_IMGPRO_KEEP, "keep");
	set->gain[0] = g[0];
	set->gain[1] = g[1];
	for (unsigned int i = 0; i < MAIN_IMGPRO_TONE_N; i++)
		set->tone[i] = tone[i];
	if (curve) {
		main_curve_adj(main_imgpro_adj, h10, s10);
		for (unsigned int i = 0; i < MAIN_CURVE_ADJ_N; i++)
			set->adj[i] = main_imgpro_adj[i];
	}
	set->curve = curve;
	set->gen = ++st->gen;
	__asm__ volatile("" ::: "memory");
	s->sel = next;
	st->film_wants = tint || toned || curve;
	fovea_log_info(&main_imgpro_log, "film %s: tone %d %d %d", main_film_name(), tone[0],
			tone[1], tone[2]);
	fovea_log_info(&main_imgpro_log, "  nf %d, R x%d B x%d (Q12)", tone[3], g[0], g[1]);
	fovea_log_info(&main_imgpro_log, "  curve %s: highlight %d shadow %d (tenths)",
			curve ? "on" : "off", h10, s10);
}

static void main_imgpro_follow(void)
{
	struct main_imgpro_state *st = &main_imgpro_st;
	uint32_t seq = main_film_seq();

	if (st->gen && seq == st->film_seq)
		return;
	st->film_seq = seq;	/* first: a change during the build is seen next tick */
	main_imgpro_build_set();
}
#else
static void main_imgpro_follow(void)
{
}
#endif

static void main_imgpro_install(const char *when)
{
	struct main_imgpro_state *st = &main_imgpro_st;

	st->r_pb = fovea_hook_install(&fovea_hook_imgpro_p_build);
	st->r_cv = st->r_pb ? 1 : fovea_hook_install(&fovea_hook_imgpro_curve);
	if (st->r_pb || st->r_cv) {
		/* all or nothing; no second try this boot */
		fovea_hook_remove(&fovea_hook_imgpro_p_build);
		st->failed = true;
		fovea_log_err(&main_imgpro_log, "hooks refused: builder %d curve %d", st->r_pb,
			       st->r_cv);
		return;
	}
	st->installed = true;
	fovea_log_info(&main_imgpro_log, "hooks installed %s", when);
}

/* The live-view WB gains and another core's last pass, when they changed, at most every
   MAIN_IMGPRO_LOG_TICKS. */
static void main_imgpro_log_lv(void)
{
	struct main_imgpro_state *st = &main_imgpro_st;
	const volatile struct main_imgpro_shared *s = FOVEA_SHARED_PTR(main_imgpro_sh);
	uint16_t g[FOVEA_IMGP_LV_GAINS_N];
	bool same = st->gains_logged;
	uint32_t seq = s->snap_seq;
	bool snap = seq != st->snap_logged;

	if (st->ticks < st->log_at)
		return;
	fovea_imgpro_lv_gains(g);
	for (unsigned int i = 0; i < FOVEA_IMGP_LV_GAINS_N; i++) {
		same = same && g[i] == st->gains[i];
		st->gains[i] = g[i];
	}
	if (!same) {
		st->gains_logged = true;
		fovea_log_info(&main_imgpro_log, "lv gains %04x %04x %04x %04x", g[0], g[1], g[2],
				g[3]);
		fovea_log_info(&main_imgpro_log, "  %04x %04x %04x %04x", g[4], g[5], g[6], g[7]);
	}
	if (snap) {
		st->snap_logged = seq;
		fovea_log_info(&main_imgpro_log, "pb c%u mode %08x curve %08x", s->snap_core,
				s->snap_mode, s->snap_curve);
		fovea_log_info(&main_imgpro_log, "  -> sh %d ct %d sat %d nf %d", s->snap_tone[0],
				s->snap_tone[1], s->snap_tone[2], s->snap_tone[3]);
		fovea_log_info(&main_imgpro_log, "  -> gain %04x %04x %04x %04x", s->snap_gain[0],
				s->snap_gain[1], s->snap_gain[2], s->snap_gain[3]);
	}
	if (!same || snap)
		st->log_at = st->ticks + MAIN_IMGPRO_LOG_TICKS;
}

/*
 * At boot, with the live view running: the live view paused for a moment (TAKE_FUNC's through
 * pause, body.h), the hooks written once the displayed frame has stood still for
 * MAIN_IMGPRO_STILL_US (no frame is made, so no pass runs on CPU2; that the pause stops CPU2's passes
 * is inferred, so this is the plugin's own check), then the live view restarted. With the hooks in
 * place and still paused, CPU2's calls are counted for MAIN_IMGPRO_PAUSED_CHECK_MS: any call means
 * the pause did not stop CPU2 (logged as an error). While the live view is not idle (camera
 * 2026-11-25: refused once 4 s after power-on) it is tried again every second, up to
 * MAIN_IMGPRO_PAUSE_TRIES times, logging the state it read; after a pause, or on any other refusal,
 * the hooks wait for playback as before. A restart is sent only for a pause this made.
 */
static void main_imgpro_install_paused(void)
{
	struct main_imgpro_state *st = &main_imgpro_st;
	volatile struct main_imgpro_shared *s = FOVEA_SHARED_PTR(main_imgpro_sh);
	uint32_t t0, t1, t2, t3, frame, still, changes = 0, c0 = 0, c1 = 0;
	int busy0, busy1, rp, rr = -99;
	bool quiet = false;

	if (!fovea_lv_running_idle()) {
		struct fovea_lv_idle v;

		fovea_lv_idle_state(&v);
		st->pause_tries++;
		st->pause_next = st->ticks + MAIN_IMGPRO_PAUSE_EVERY;
		st->pause_tried = st->pause_tries >= MAIN_IMGPRO_PAUSE_TRIES;
		if (st->pause_tries == 1 || st->pause_tried || v.through != st->refused.through ||
		    v.take != st->refused.take || v.inflight != st->refused.inflight ||
		    v.shooting != st->refused.shooting || v.pause_flag != st->refused.pause_flag) {
			fovea_log_info(&main_imgpro_log, "boot pause %u: not idle, through %08x flag %u",
					st->pause_tries, v.through, v.pause_flag);
			fovea_log_info(&main_imgpro_log, "  take %u inflight %u shooting %u", v.take,
					v.inflight, v.shooting);
		}
		st->refused = v;
		if (st->pause_tried)
			fovea_log_warn(&main_imgpro_log, "boot pause given up: hooks wait for playback");
		return;
	}
	st->pause_tried = true;
	busy0 = fovea_imgpro_busy(2);
	t0 = FOVEA_TIMER_NOW();
	rp = fovea_lv_pause();
	t1 = FOVEA_TIMER_NOW();
	if (!fovea_lv_paused()) {
		fovea_log_warn(&main_imgpro_log, "boot pause %d: not paused, hooks wait for playback",
				rp);
		return;
	}
	frame = fovea_lv_frame();
	still = t1;
	while (FOVEA_TIMER_ELAPSED(t1, FOVEA_TIMER_NOW()) < MAIN_IMGPRO_QUIET_MAX_US) {
		uint32_t f;

		fovea_task_sleep(MAIN_IMGPRO_POLL_MS);
		f = fovea_lv_frame();
		if (f != frame) {
			frame = f;
			still = FOVEA_TIMER_NOW();
			changes++;
		} else if (FOVEA_TIMER_ELAPSED(still, FOVEA_TIMER_NOW()) >= MAIN_IMGPRO_STILL_US) {
			quiet = true;
			break;
		}
	}
	t2 = FOVEA_TIMER_NOW();
	busy1 = fovea_imgpro_busy(2);
	if (quiet) {
		main_imgpro_install("in a live-view pause");
		if (st->installed) {
			c0 = s->calls[MAIN_IMGPRO_PB][2] + s->calls[MAIN_IMGPRO_CV][2];
			fovea_task_sleep(MAIN_IMGPRO_PAUSED_CHECK_MS);
			c1 = s->calls[MAIN_IMGPRO_PB][2] + s->calls[MAIN_IMGPRO_CV][2];
		}
	}
	rr = fovea_lv_restart();
	t3 = FOVEA_TIMER_NOW();
	fovea_log_info(&main_imgpro_log, "boot pause %d in %u ms, frame still after %u ms",
			rp, FOVEA_TIMER_ELAPSED(t0, t1) / 1000u, FOVEA_TIMER_ELAPSED(t1, t2) / 1000u);
	fovea_log_info(&main_imgpro_log, "  frame changes %u, cpu2 slots busy %d then %d", changes,
			busy0, busy1);
	fovea_log_info(&main_imgpro_log, "  restart %d in %u ms, running %d, paused %d", rr,
			FOVEA_TIMER_ELAPSED(t2, t3) / 1000u, fovea_lv_running_idle(),
			fovea_lv_paused());
	if (!quiet)
		fovea_log_warn(&main_imgpro_log, "  frame did not stand still: no hooks, wait for playback");
	else if (c1 != c0)
		fovea_log_err(&main_imgpro_log, "  cpu2 called %u times while paused", c1 - c0);
	else if (st->installed)
		fovea_log_info(&main_imgpro_log, "  no cpu2 call while paused (%u ms)",
				MAIN_IMGPRO_PAUSED_CHECK_MS);
	fovea_log_flush();
}

void main_imgpro_tick(void)
{
	struct main_imgpro_state *st = &main_imgpro_st;
	volatile struct main_imgpro_shared *s = FOVEA_SHARED_PTR(main_imgpro_sh);
	bool trace = *(volatile int32_t *)&main_imgtrace_on != 0;
	int32_t test = *(volatile int32_t *)&main_imgtest;
	bool want;

	st->ticks++;
	if (!st->inited)
		main_imgpro_init();
	main_imgpro_follow();
	st->grain_wants = main_grain_poll();
	if (test < 0 || test >= MAIN_IMGTEST_N)
		test = MAIN_IMGTEST_OFF;
	s->trace = trace;
	s->test = (uint32_t)test;
	want = (trace || test != MAIN_IMGTEST_OFF || st->film_wants || st->grain_wants) &&
	       !st->failed;
	st->pending = want && !st->installed;
	st->play_ticks = fovea_gui_playback() ? st->play_ticks + 1 : 0;
	st->lv_ticks = fovea_gui_live_view() ? st->lv_ticks + 1 : 0;
	if (st->pending) {
		if (st->play_ticks >= MAIN_IMGPRO_SETTLE) {
			st->waiting = false;
			main_imgpro_install("in playback");
		} else if (!st->pause_tried && st->ticks >= MAIN_IMGPRO_BOOT_DELAY &&
			   st->ticks >= st->pause_next && st->lv_ticks >= MAIN_IMGPRO_LV_SETTLE) {
			main_imgpro_install_paused();
		} else if (!st->waiting && st->pause_tried) {
			fovea_log_info(&main_imgpro_log, "hooks wait for playback");
			st->waiting = true;
		}
		st->pending = !st->installed && !st->failed;
	}
	if (trace && st->installed)
		main_imgpro_log_lv();
}

bool main_imgpro_pending(void)
{
	return main_imgpro_st.pending && (main_imgpro_st.film_wants || main_imgpro_st.grain_wants);
}

void main_imgpro_status(void)
{
	const volatile struct main_imgpro_shared *s = FOVEA_SHARED_PTR(main_imgpro_sh);
	const struct main_imgpro_state *st = &main_imgpro_st;
	const unsigned int pb = MAIN_IMGPRO_PB, cv = MAIN_IMGPRO_CV;

	main_grain_status();
	if (!st->installed && !st->failed)
		return;
	fovea_log_info(&main_imgpro_log, "imgpro %s, test %s, other types %u",
			st->installed ? "installed" : "failed",
			main_imgtest_names[s->test < MAIN_IMGTEST_N ? s->test : 0], s->other);
	fovea_log_info(&main_imgpro_log, "  builder calls %u %u %u dumps %u", s->calls[pb][0],
			s->calls[pb][1], s->calls[pb][2], s->dumps[pb]);
	fovea_log_info(&main_imgpro_log, "  curve calls %u %u %u dumps %u", s->calls[cv][0],
			s->calls[cv][1], s->calls[cv][2], s->dumps[cv]);
	fovea_log_info(&main_imgpro_log, "  toned %u %u tinted %u %u", s->toned[0], s->toned[2],
			s->tinted[0], s->tinted[2]);
	fovea_log_info(&main_imgpro_log, "  curved %u %u tested %u %u", s->curved[0], s->curved[2],
			s->tested[pb][0] + s->tested[cv][0], s->tested[pb][2]);
}

void main_imgpro_set_level(unsigned int level)
{
	fovea_log_set_level(&main_imgpro_log, level);
	main_grain_set_level(level);
}
#endif
