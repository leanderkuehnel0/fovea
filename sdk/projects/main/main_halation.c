/*
 * main: option "Halation" (Off / Weak / Medium / Strong / Look: the film look's, main_film_looks.h;
 * CineStill 800T is Weak): the red glow of film without an anti-halation layer around lights and
 * bright edges (main_halation_raw.h), on stills only.
 *
 * Where: like the grain (main_grain.c), in the still's raw image before the one hardware pass that
 * develops and encodes it (ucMode 01, its retry 00 on the same raw image left alone), in the
 * img_exec hook ahead of the grain, so the halo is grained like the rest of the picture. The
 * layout comes from main_grain_raw_probe; nothing is done without a clear answer. The D-cache is
 * purged before (no stale lines over the sensor data) and after (the halo reaches DRAM before the
 * grain or the IPU reads it). CPU0, the REC_IMAGE task: the still's save waits for it.
 *
 * Bayer order (MAIN_HALATION_RED): the raw dump of 2026-11-09 (olympus/rawdump, 39 rows from the
 * middle of P1016324) has its two equal sites, the greens (means 188 and 190 over black), at even
 * row/odd column and odd row/even column; of the others, even row/even column (171) is R and odd
 * row/odd column (55) B: with the still's white-balance gains (R 1.52, B 2.09) that gives
 * R > G > B, as the JPEG has those rows (83, 59, 32). So rows of R G over rows of G B (RGGB).
 * [camera 2026-11-18] the first build took G B over R G (the dump's row parity misread): the
 * halo went to one G and a fifth of it to R and B, and came out white to bluish.
 *
 * Strength (kr, raw units of R per 1.0 of halo; G gets MAIN_HALATION_KG / 256 of it): a first
 * estimate from a prototype on linear sRGB (a 0.25 of white red halo per 1.0 at Strong, with an R
 * white-balance gain of about 1.6), to be tuned on the camera. Time: one read of the whole raw
 * image (most quads passed over on two bits) and the halo's cells; logged per still.
 */
#include "main.h"
#include "main_film.h"
#include "main_grain_raw.h"
#include "main_halation.h"
#include "main_halation_raw.h"

#if !FENYKL_HAS_SHOT
#error "main_halation needs the shot group (fenykl_dram, fenykl_cached)"
#endif

#define MAIN_HALATION_DIAG_N 8u
#define MAIN_HALATION_STILL_FLAG 0x04000000u	/* as main_grain.c */
#define MAIN_HALATION_ROWS_AT 0x6Eu		/* u16 raw rows in the still pass's IMG_CTRL (3040) */
#define MAIN_HALATION_RED 0u			/* R's place in a quad: row 0, column 0 */
#define MAIN_HALATION_KG 51u			/* G's part of the halo, of 256: orange in the core */

enum main_halation_level {
	MAIN_HALATION_OFF, MAIN_HALATION_WEAK, MAIN_HALATION_MEDIUM, MAIN_HALATION_STRONG,
	MAIN_HALATION_LOOK,	/* option only: the film look's (main_film_halation_level) */
};

static const char *const main_halation_names[] = { "Off", "Weak", "Medium", "Strong", "Look" };
static const uint16_t main_halation_kr[] = { 0, 200, 380, 600 };
static const uint16_t main_halation_widths[] = { 4032, 4048, 4064, 4080, 4096 };

enum main_halation_what {
	MAIN_HALATION_DONE,		/* halo added (or none to add: stat.quads 0) */
	MAIN_HALATION_SKIP_OFF,		/* option off */
	MAIN_HALATION_SKIP_RETRY,	/* the retry of a pass already done */
	MAIN_HALATION_SKIP_ROWS,	/* rows not plausible */
	MAIN_HALATION_SKIP_ADDR,	/* raw image not wholly in DRAM below the firmware image */
	MAIN_HALATION_SKIP_FMT,		/* the probe found no clear layout */
};

static const char *const main_halation_what_names[] = {
	"halation", "off", "retry", "rows", "addr", "format",
};

struct main_halation_diag {
	uint32_t mode, raw, rows, us;
	struct main_halation_raw_stat stat;
	uint8_t what, level, pack;
};

struct main_halation_state {
	volatile uint32_t level;	/* the option, written by the task */
	uint32_t done_raw;		/* raw image done at ucMode 01: its retry is skipped */
	volatile uint32_t diag_w;
	uint32_t diag_r;
	struct main_halation_diag diag[MAIN_HALATION_DIAG_N];
	uint32_t done, skipped, us_total;
	bool installed;
};

static struct main_halation_state main_halation_st;
static struct main_halation_diag main_halation_cur;	/* REC_IMAGE only: one still at a time */

static FENYKL_LOG_MODULE(main_halation_log, "halation", FENYKL_LOG_INFO);

static void main_halation_apply_opt(const struct fenykl_cfg_opt *o, int32_t old);

FENYKL_CFG_ENUM(main_halation_level, "main.halation", "Halation", &main_grp_film, MAIN_HALATION_OFF,
		main_halation_names, .on_change = main_halation_apply_opt);

static void main_halation_apply_opt(const struct fenykl_cfg_opt *o, int32_t old)
{
	(void)o;
	(void)old;
	main_halation_update();
}

void main_halation_update(void)
{
	struct main_halation_state *st = &main_halation_st;
	bool look = main_halation_level == MAIN_HALATION_LOOK;
	unsigned int lv = look ? main_film_halation_level()
			  : main_halation_level >= 0 && main_halation_level <= MAIN_HALATION_STRONG
			  ? (unsigned int)main_halation_level : MAIN_HALATION_OFF;

	if (lv > MAIN_HALATION_STRONG)
		lv = MAIN_HALATION_OFF;
	st->level = lv;
	fenykl_log_info(&main_halation_log, "halation %s%s", main_halation_names[lv],
			look ? " (look)" : "");
}

static void main_halation_push(const struct main_halation_diag *d)
{
	struct main_halation_state *st = &main_halation_st;
	uint32_t psw = fenykl_irq_save();

	st->diag[st->diag_w % MAIN_HALATION_DIAG_N] = *d;
	st->diag_w++;
	fenykl_irq_restore(psw);
}

void main_halation_before(void *ctrl)
{
	struct main_halation_state *st = &main_halation_st;
	struct main_halation_diag *d = &main_halation_cur;
	uint32_t flag, mode, raw, rows, t0;
	unsigned int level;

	if (FENYKL_CORE_ID() != 0 || !ctrl)
		return;
	flag = fenykl_rd32((uint32_t)ctrl + FENYKL_IMG_CTRL_FLAG);
	mode = fenykl_rd8((uint32_t)ctrl + FENYKL_IMG_CTRL_MODE);
	if ((flag & FENYKL_IMG_FLAG_ENGINE2) || !(flag & MAIN_HALATION_STILL_FLAG) ||
	    (mode != 0x01 && mode != 0x00))
		return;
	raw = fenykl_rd32((uint32_t)ctrl);
	rows = fenykl_rd16((uint32_t)ctrl + MAIN_HALATION_ROWS_AT) & ~1u;
	level = st->level;
	t0 = FENYKL_TIMER_NOW();
	*d = (struct main_halation_diag){ .mode = mode, .raw = raw, .rows = rows,
					  .level = (uint8_t)level };

	if (mode == 0x00 && raw == st->done_raw) {
		d->what = MAIN_HALATION_SKIP_RETRY;
	} else if (!level || level > MAIN_HALATION_STRONG) {
		d->what = MAIN_HALATION_SKIP_OFF;
	} else if (rows < 1000u || rows > 4096u) {
		d->what = MAIN_HALATION_SKIP_ROWS;
	} else if (!raw || !fenykl_dram(raw, rows * 6144u)) {
		d->what = MAIN_HALATION_SKIP_ADDR;
	} else {
		uint8_t *buf = (uint8_t *)fenykl_cached(raw);
		struct main_grain_raw_fmt f;

		fenykl_dcache_flush();		/* no stale lines over what the sensor wrote */
		if (main_grain_raw_probe(buf, rows, main_halation_widths,
					 sizeof(main_halation_widths) / sizeof(main_halation_widths[0]),
					 &f) == MAIN_GRAIN_PACK_NONE ||
		    !fenykl_dram(raw, rows * f.pitch) ||
		    !main_halation_raw_apply(buf, &f, rows, main_halation_kr[level], MAIN_HALATION_KG,
					     MAIN_HALATION_RED, &d->stat)) {
			d->what = MAIN_HALATION_SKIP_FMT;
		} else {
			fenykl_dcache_flush();	/* the halo reaches DRAM before the grain and the IPU */
			d->what = MAIN_HALATION_DONE;
		}
		d->pack = f.pack;
	}
	/* the retry skip holds for the pass right after 01 only */
	st->done_raw = mode == 0x01 && d->what == MAIN_HALATION_DONE ? raw : 0;
	d->us = FENYKL_TIMER_ELAPSED(t0, FENYKL_TIMER_NOW());
	if (d->what == MAIN_HALATION_DONE) {
		st->done++;
		st->us_total += d->us;
	} else if (d->what != MAIN_HALATION_SKIP_RETRY && d->what != MAIN_HALATION_SKIP_OFF) {
		st->skipped++;
	}
	main_halation_push(d);
}

void main_halation_start(void)
{
	main_halation_update();
	main_halation_st.installed = true;
}

/* Logs the stills the hook saw since the last tick (the newest MAIN_HALATION_DIAG_N). */
void main_halation_tick(void)
{
	struct main_halation_state *st = &main_halation_st;
	uint32_t w = st->diag_w;

	if (!st->installed || w == st->diag_r)
		return;
	if (w - st->diag_r > MAIN_HALATION_DIAG_N) {
		fenykl_log_info(&main_halation_log, "%u stills not logged",
				w - st->diag_r - MAIN_HALATION_DIAG_N);
		st->diag_r = w - MAIN_HALATION_DIAG_N;
	}
	for (; st->diag_r != w; st->diag_r++) {
		const struct main_halation_diag *d = &st->diag[st->diag_r % MAIN_HALATION_DIAG_N];

		if (d->what == MAIN_HALATION_SKIP_OFF)
			continue;
		fenykl_log_info(&main_halation_log, "still ucMode %02x raw %08x rows %u: %s", d->mode,
				d->raw, d->rows, main_halation_what_names[d->what]);
		if (d->what != MAIN_HALATION_DONE && d->what != MAIN_HALATION_SKIP_FMT)
			continue;
		fenykl_log_info(&main_halation_log, "  %s, pack %u, %u us",
				main_halation_names[d->level], d->pack, d->us);
		fenykl_log_info(&main_halation_log, "  %u source cells, halo max %u, %u quads",
				d->stat.src_cells, d->stat.max_d, d->stat.quads);
	}
}

void main_halation_set_level(unsigned int level)
{
	fenykl_log_set_level(&main_halation_log, level);
}

void main_halation_status(void)
{
	const struct main_halation_state *st = &main_halation_st;

	if (!st->installed)
		return;
	fenykl_log_info(&main_halation_log, "halation %s: %u stills, %u skipped, %u us total",
			main_halation_names[st->level], st->done, st->skipped, st->us_total);
}
