/*
 * main: options "Film grain" (Off / Weak / Medium / Strong / Look: the film look's recipe grain,
 * and its size where the recipe names one, main_film_looks.h) and "Grain size" (Fine / Coarse).
 *
 * Camera trace 2026-11-09 (main_trace.c): a still is developed and JPEG-encoded in one hardware
 * pass: ucMode 01 (still flag 04000000) reads the raw image at IMG_CTRL +0x00 and writes the JPEG
 * bitstream (+0x30, size +0x4C); when the JPEG comes out over the size limit (+0x50) it returns
 * 0x2D70 and the firmware runs it again as ucMode 00 at a lower quality. The developed image is
 * never in memory (the 4032x3024 buffer at +0x14 only feeds the preview), so grain goes into the
 * raw image, before the first of those passes: main_grain_before, in the img_exec hook ahead of
 * the original. The retry (00 after 01 on the same raw image) is not grained twice.
 *
 * The raw layout (packing, width) is read by main_grain_raw_probe; rows come from IMG_CTRL +0x6E
 * (3040 on the E-PL3). Grain goes in only for a clear answer, and every still is logged (layout,
 * probe sums, mean, time). The D-cache is purged before (no stale lines over the sensor data) and
 * after (the grain reaches DRAM before the IPU reads it). CPU0, the REC_IMAGE task: the still's
 * save waits for the grain.
 *
 * Two cores (camera 2026-11-10: 8.5 to 9.2 s a still on CPU0 alone): while the option is on, a
 * CPU1 worker (main_grain_cpu1.c) runs, started and stopped by the task main_grain_ctl (priority
 * 12, as fenykl_cpu1_start asks). The hook hands it the lower rows and grains the upper ones
 * itself; the protocol and the cache rules are in main_grain_cpu1.h. Without the worker, or when
 * it does not take the request by the time CPU0 is through its own rows, CPU0 grains everything.
 * CPU1's share of the rows follows the two cores' measured speeds from still to still.
 */
#include "main.h"
#include "main_grain.h"
#include "main_grain_cpu1.h"
#include "main_grain_raw.h"
#include "main_grain_tex.h"
#include "main_film.h"

#if !FENYKL_HAS_SHOT
#error "main_grain needs the shot group (fenykl_dram, fenykl_cached)"
#endif

#define MAIN_GRAIN_DIAG_N 8u
#define MAIN_GRAIN_STILL_FLAG 0x04000000u
#define MAIN_GRAIN_ROWS_AT 0x6Eu	/* u16 raw rows in the still pass's IMG_CTRL (3040) */
#define MAIN_GRAIN_BLACK 64u		/* raw dump 2026-11-09: a black bag reads 65..72 */
#define MAIN_GRAIN_CPU1_SHARE 450u	/* CPU1's first share of the rows, 1/1000: it sleeps a tick a slice */
#define MAIN_GRAIN_CPU1_SHARE_MIN 200u
#define MAIN_GRAIN_CPU1_SHARE_MAX 600u
#define MAIN_GRAIN_CPU1_WAIT_US 30000000u	/* for a request CPU1 took; a whole still is 9 s */
#define MAIN_GRAIN_CTL_BOOT_MS 3000	/* no CPU1 task start while the firmware boots */
#define MAIN_GRAIN_CTL_MS 100
#define MAIN_GRAIN_CTL_STACK 0x1000u
/*
 * Raw dump (diagnostic): after the first still of a boot the plugin task writes MAIN_GRAIN_DUMP_HEAD
 * bytes from the raw image's start and MAIN_GRAIN_DUMP_MID from its middle row to C:\FENYKL.RAW,
 * after a 64-byte text header, so the layout can be read off the camera. Same size every time:
 * "w" does not truncate, but overwrites the old dump exactly.
 */
#define MAIN_GRAIN_DUMP 0	/* done: the layout is known (main_grain_raw.h) */
#define MAIN_GRAIN_DUMP_HEAD 0x10000u
#define MAIN_GRAIN_DUMP_MID 0x40000u
#define MAIN_GRAIN_DUMP_CHUNK 0x4000u

enum main_grain_level {
	MAIN_GRAIN_OFF, MAIN_GRAIN_WEAK, MAIN_GRAIN_MEDIUM, MAIN_GRAIN_STRONG,
	MAIN_GRAIN_LOOK,	/* option only: the film look's recipe grain (main_film_grain_level) */
};

static const char *const main_grain_names[] = { "Off", "Weak", "Medium", "Strong", "Look" };
/*
 * k per level: a pixel moves by (v - black) x texel x k / 65536, the texture's sigma
 * MAIN_GRAIN_TEX_SIGMA (32), so the relative sigma is k x 32 / 65536 = k / 2048: 4 %, 7 % and
 * 10 % in linear raw. The scan's own grain is 7 % of its mean (main_grain_tex.h), so Medium is
 * the film as scanned. The noise-based first version was 6/9/15 %, found too strong and too
 * digital-looking on the camera.
 */
static const uint8_t main_grain_k[] = { 0, 82, 143, 205 };
static const char *const main_grain_size_names[] = { "Fine", "Coarse" };
static const uint16_t main_grain_widths[] = { 4032, 4048, 4064, 4080, 4096 };

enum main_grain_what {
	MAIN_GRAIN_DONE,	/* grain added */
	MAIN_GRAIN_SKIP_OFF,	/* option off */
	MAIN_GRAIN_SKIP_RETRY,	/* the retry of a pass already grained */
	MAIN_GRAIN_SKIP_ROWS,	/* rows not plausible */
	MAIN_GRAIN_SKIP_ADDR,	/* raw image not wholly in DRAM below the firmware image */
	MAIN_GRAIN_SKIP_FMT,	/* the probe found no clear layout */
};

static const char *const main_grain_what_names[] = {
	"grain", "off", "retry", "rows", "addr", "format",
};

static const char *const main_grain_pack_names[MAIN_GRAIN_PACK_N] = {
	"none", "L12", "B12", "L16", "L12X16",
};

/* What the second core did for a still. */
enum main_grain_cpu1 {
	MAIN_GRAIN_CPU1_NONE,		/* no worker: CPU0 alone */
	MAIN_GRAIN_CPU1_ALIGN,		/* the split is not on a cache line: CPU0 alone */
	MAIN_GRAIN_CPU1_DONE,		/* CPU1 grained its rows */
	MAIN_GRAIN_CPU1_LATE,		/* not taken in time: cancelled, CPU0 grained them */
	MAIN_GRAIN_CPU1_TIMEOUT,	/* taken and never done: rows y0.. are in an unknown state */
};

static const char *const main_grain_cpu1_names[] = { "none", "align", "done", "late", "timeout" };

struct main_grain_diag {
	uint32_t mode, raw, rows, us, t_ms;
	uint32_t split, us0, us1, sleeps, wait_us;	/* CPU0's rows and time, CPU1's, CPU0's wait */
	struct main_grain_raw_fmt fmt;
	uint8_t what, level, coarse, cpu1;
};

struct main_grain_state {
	volatile uint32_t level;	/* the option, written by the task */
	volatile uint32_t coarse;
	uint32_t seed;
	uint32_t grained_raw;		/* raw image grained at ucMode 01: its retry is skipped */
	volatile uint32_t diag_w;
	uint32_t diag_r;
	struct main_grain_diag diag[MAIN_GRAIN_DIAG_N];
	uint32_t done, skipped, us_total;
	volatile uint32_t dump_raw, dump_rows;	/* a still to dump, set by the hook */
	bool dumped;
	bool installed;
	/* the second core */
	volatile bool cpu1_on;		/* the worker was started: the hook may post (main_grain_ctl) */
	volatile bool cpu1_fail;	/* a start failed or a request timed out: CPU0 alone from now */
	volatile bool busy;		/* the hook is in a still: no worker stop */
	volatile int32_t ctl_r;		/* the last fenykl_cpu1_start/stop result */
	volatile uint32_t ctl_starts, ctl_stops;
	uint32_t ctl_logged;
	uint32_t seq;			/* the last request */
	uint32_t share;			/* CPU1's share of the rows, 1/1000 */
	uint32_t two, late;		/* stills grained by both cores; requests cancelled */
};

static struct main_grain_state main_grain_st = {
	.seed = 0x2545F491u, .share = MAIN_GRAIN_CPU1_SHARE,
};
static int16_t main_grain_nk[MAIN_GRAIN_RAW_LINE];	/* CPU0's line buffer */
FENYKL_SHARED struct main_grain_job main_grain_job;
static struct main_grain_diag main_grain_cur;	/* REC_IMAGE only: one still at a time */

static FENYKL_LOG_MODULE(main_grain_log, "grain", FENYKL_LOG_INFO);

static void main_grain_apply_opt(const struct fenykl_cfg_opt *o, int32_t old);

FENYKL_CFG_ENUM(main_grain_level, "main.grain.level", "Film grain", &main_grp_film,
		MAIN_GRAIN_OFF, main_grain_names, .on_change = main_grain_apply_opt);
FENYKL_CFG_ENUM(main_grain_size, "main.grain.size", "Grain size", &main_grp_film, 0,
		main_grain_size_names, .on_change = main_grain_apply_opt);

static void main_grain_apply_opt(const struct fenykl_cfg_opt *o, int32_t old)
{
	(void)o;
	(void)old;
	main_grain_update();
}

void main_grain_update(void)
{
	struct main_grain_state *st = &main_grain_st;
	bool look = main_grain_level == MAIN_GRAIN_LOOK;
	unsigned int lv = look ? main_film_grain_level()
			  : main_grain_level >= 0 && main_grain_level <= MAIN_GRAIN_STRONG
			  ? (unsigned int)main_grain_level : MAIN_GRAIN_OFF;

	int size = look ? main_film_grain_size() : -1;

	if (lv > MAIN_GRAIN_STRONG)
		lv = MAIN_GRAIN_OFF;
	st->coarse = size >= 0 ? size == 1 : main_grain_size == 1;
	st->level = lv;
	fenykl_log_info(&main_grain_log, "film grain %s%s, %s", main_grain_names[lv],
			look ? " (look)" : "", main_grain_size_names[st->coarse]);
}

static void main_grain_push(const struct main_grain_diag *d)
{
	struct main_grain_state *st = &main_grain_st;
	uint32_t psw = fenykl_irq_save();

	st->diag[st->diag_w % MAIN_GRAIN_DIAG_N] = *d;
	st->diag_w++;
	fenykl_irq_restore(psw);
}

/*
 * Hands rows split.. to the worker: the split (rows for CPU0), or rows when CPU0 has to do
 * everything. The table of main_grain_raw_prepare is built.
 */
static uint32_t main_grain_post(struct main_grain_state *st, struct main_grain_diag *d, uint8_t *buf,
				uint32_t rows, uint32_t k, const int8_t *tex)
{
	volatile struct main_grain_job *j = FENYKL_SHARED_PTR(main_grain_job);
	uint32_t split = (rows * (1000u - st->share) / 1000u) & ~1u;

	if (!st->cpu1_on || st->cpu1_fail || !j->ready || split < 2u || split + 2u > rows)
		return rows;
	if (((uint32_t)buf + split * d->fmt.pitch) & 63u) {
		d->cpu1 = MAIN_GRAIN_CPU1_ALIGN;
		return rows;
	}
	fenykl_dcache_flush();	/* the table reaches DRAM; no line of CPU1's rows stays here */
	j->buf = (uint32_t)buf;
	j->y0 = split;
	j->y1 = rows;
	j->pack = d->fmt.pack;
	j->w = d->fmt.w;
	j->pitch = d->fmt.pitch;
	j->black = MAIN_GRAIN_BLACK;
	j->k = k;
	j->tex = (uint32_t)tex;
	j->side = MAIN_GRAIN_TEX;
	j->seed = st->seed;
	j->cancel = 0;
	if (!++st->seq)
		st->seq = 1;
	j->req = st->seq;
	return split;
}

/* After CPU0's rows: true when CPU1 did (or holds) its rows, false when CPU0 has to do them. */
static bool main_grain_join(struct main_grain_state *st, struct main_grain_diag *d)
{
	volatile struct main_grain_job *j = FENYKL_SHARED_PTR(main_grain_job);
	uint32_t seq = st->seq, t0 = FENYKL_TIMER_NOW();

	if (j->taken != seq) {
		j->cancel = seq;	/* written before taken is read again: main_grain_cpu1.h */
		if (j->taken != seq) {
			d->cpu1 = MAIN_GRAIN_CPU1_LATE;
			st->late++;
			return false;
		}
	}
	while (j->done != seq) {
		if (FENYKL_TIMER_ELAPSED(t0, FENYKL_TIMER_NOW()) > MAIN_GRAIN_CPU1_WAIT_US) {
			d->cpu1 = MAIN_GRAIN_CPU1_TIMEOUT;
			st->cpu1_fail = true;
			return true;	/* CPU1 may still write there: CPU0 keeps out */
		}
	}
	d->wait_us = FENYKL_TIMER_ELAPSED(t0, FENYKL_TIMER_NOW());
	if (j->result != MAIN_GRAIN_JOB_DONE) {
		d->cpu1 = MAIN_GRAIN_CPU1_LATE;
		st->late++;
		return false;
	}
	d->cpu1 = MAIN_GRAIN_CPU1_DONE;
	d->us1 = j->us;
	d->sleeps = j->sleeps;
	st->two++;
	return true;
}

/* CPU1's share for the next still: its speed's part of both, half way from the last share. */
static void main_grain_tune(struct main_grain_state *st, const struct main_grain_diag *d)
{
	uint32_t a = (d->rows - d->split) * (d->us0 >> 10), b = d->split * (d->us1 >> 10);
	uint32_t share;

	if (a + b < 1000u)
		return;
	share = (st->share + a / ((a + b) / 1000u)) / 2u;
	st->share = share < MAIN_GRAIN_CPU1_SHARE_MIN	? MAIN_GRAIN_CPU1_SHARE_MIN
		    : share > MAIN_GRAIN_CPU1_SHARE_MAX ? MAIN_GRAIN_CPU1_SHARE_MAX
							: share;
}

/* The grain of one still, on both cores when the worker runs. */
static void main_grain_run(struct main_grain_state *st, struct main_grain_diag *d, uint8_t *buf,
			   uint32_t rows, unsigned int level, unsigned int coarse)
{
	const int8_t *tex = main_grain_tex[coarse ? 1 : 0];
	uint32_t k = main_grain_k[level], t0;

	d->split = rows;
	if (!main_grain_raw_prepare(&d->fmt, MAIN_GRAIN_BLACK, &k, MAIN_GRAIN_TEX))
		return;
	st->busy = true;	/* before cpu1_on is read: main_grain_ctl */
	d->split = main_grain_post(st, d, buf, rows, k, tex);
	t0 = FENYKL_TIMER_NOW();
	main_grain_raw_rows(buf, &d->fmt, 0, d->split, MAIN_GRAIN_BLACK, k, tex, MAIN_GRAIN_TEX,
			    st->seed, main_grain_nk);
	d->us0 = FENYKL_TIMER_ELAPSED(t0, FENYKL_TIMER_NOW());
	if (d->split < rows) {
		if (!main_grain_join(st, d))
			main_grain_raw_rows(buf, &d->fmt, d->split, rows, MAIN_GRAIN_BLACK, k, tex,
					    MAIN_GRAIN_TEX, st->seed, main_grain_nk);
		else if (d->cpu1 == MAIN_GRAIN_CPU1_DONE)
			main_grain_tune(st, d);
	}
	st->busy = false;
}

void main_grain_before(void *ctrl)
{
	struct main_grain_state *st = &main_grain_st;
	struct main_grain_diag *d = &main_grain_cur;
	uint32_t flag, mode, raw, rows, t0;
	unsigned int level, coarse;

	if (FENYKL_CORE_ID() != 0 || !ctrl)
		return;
	flag = fenykl_rd32((uint32_t)ctrl + FENYKL_IMG_CTRL_FLAG);
	mode = fenykl_rd8((uint32_t)ctrl + FENYKL_IMG_CTRL_MODE);
	if ((flag & FENYKL_IMG_FLAG_ENGINE2) || !(flag & MAIN_GRAIN_STILL_FLAG) ||
	    (mode != 0x01 && mode != 0x00))
		return;
	raw = fenykl_rd32((uint32_t)ctrl);
	rows = fenykl_rd16((uint32_t)ctrl + MAIN_GRAIN_ROWS_AT) & ~1u;
	level = st->level;
	coarse = st->coarse;
	t0 = FENYKL_TIMER_NOW();
	*d = (struct main_grain_diag){ .mode = mode, .raw = raw, .rows = rows, .t_ms = t0 / 1000u,
				       .level = (uint8_t)level, .coarse = (uint8_t)coarse };

	if (mode == 0x00 && raw == st->grained_raw) {
		d->what = MAIN_GRAIN_SKIP_RETRY;
	} else if (!level || level > MAIN_GRAIN_STRONG) {
		d->what = MAIN_GRAIN_SKIP_OFF;
	} else if (rows < 1000u || rows > 4096u) {
		d->what = MAIN_GRAIN_SKIP_ROWS;
	} else if (!raw || !fenykl_dram(raw, rows * 6144u)) {
		d->what = MAIN_GRAIN_SKIP_ADDR;
	} else {
		uint8_t *buf = (uint8_t *)fenykl_cached(raw);

		fenykl_dcache_flush();		/* no stale lines over what the sensor wrote */
		if (main_grain_raw_probe(buf, rows, main_grain_widths,
					 sizeof(main_grain_widths) / sizeof(main_grain_widths[0]),
					 &d->fmt) == MAIN_GRAIN_PACK_NONE ||
		    !fenykl_dram(raw, rows * d->fmt.pitch)) {
			d->what = MAIN_GRAIN_SKIP_FMT;
		} else {
			/* a new texture placement each still */
			st->seed = st->seed * 1664525u + 1013904223u + t0;
			main_grain_run(st, d, buf, rows, level, coarse);
			fenykl_dcache_flush();	/* the grain reaches DRAM before the IPU reads */
			d->what = MAIN_GRAIN_DONE;
		}
	}
	/* the retry skip holds for the pass right after 01 only */
	st->grained_raw = mode == 0x01 && d->what == MAIN_GRAIN_DONE ? raw : 0;
	d->us = FENYKL_TIMER_ELAPSED(t0, FENYKL_TIMER_NOW());
	if (d->what == MAIN_GRAIN_DONE) {
		st->done++;
		st->us_total += d->us;
	} else if (d->what != MAIN_GRAIN_SKIP_RETRY && d->what != MAIN_GRAIN_SKIP_OFF) {
		st->skipped++;
	}
	if (MAIN_GRAIN_DUMP && !st->dumped && !st->dump_raw && raw && d->what != MAIN_GRAIN_SKIP_RETRY &&
	    rows >= 1000u && rows <= 4096u && fenykl_dram(raw, rows * 6144u)) {
		st->dump_rows = rows;
		st->dump_raw = raw;
	}
	main_grain_push(d);
}

/* Plugin task: the raw dump of the first still (MAIN_GRAIN_DUMP). */
static void main_grain_dump(struct main_grain_state *st)
{
	uint32_t raw = st->dump_raw, rows = st->dump_rows, mid, t0 = FENYKL_TIMER_NOW();
	const uint8_t *buf = (const uint8_t *)fenykl_cached(raw);
	char head[64];
	void *fp;
	int ok = 1;

	st->dumped = true;
	mid = (rows / 2u * 6144u) & ~0xFFFu;
	for (unsigned int i = 0; i < sizeof(head); i++)
		head[i] = ' ';
	fenykl_sprintf(head, "FENYKL RAW %08x rows %u head %x mid %x len %x", raw, rows,
		       MAIN_GRAIN_DUMP_HEAD, mid, MAIN_GRAIN_DUMP_MID);
	head[63] = '\n';
	fenykl_dcache_flush();
	fp = fenykl_fopen("C:\\FENYKL.RAW", "w");
	if (!fp) {
		fenykl_log_info(&main_grain_log, "raw dump: open failed");
		return;
	}
	ok &= fenykl_fwrite(head, 1, sizeof(head), fp) == (int)sizeof(head);
	for (uint32_t o = 0; o < MAIN_GRAIN_DUMP_HEAD && ok; o += MAIN_GRAIN_DUMP_CHUNK)
		ok &= fenykl_fwrite(buf + o, 1, MAIN_GRAIN_DUMP_CHUNK, fp) ==
		      (int)MAIN_GRAIN_DUMP_CHUNK;
	for (uint32_t o = 0; o < MAIN_GRAIN_DUMP_MID && ok; o += MAIN_GRAIN_DUMP_CHUNK)
		ok &= fenykl_fwrite(buf + mid + o, 1, MAIN_GRAIN_DUMP_CHUNK, fp) ==
		      (int)MAIN_GRAIN_DUMP_CHUNK;
	fenykl_fclose(fp);
	fenykl_log_info(&main_grain_log, "raw dump of %08x (mid %x): %s, %u ms", raw, mid,
			ok ? "written" : "short write",
			FENYKL_TIMER_ELAPSED(t0, FENYKL_TIMER_NOW()) / 1000u);
}

/*
 * The worker's keeper, priority 12 (fenykl_cpu1_start and _stop spin on CPU0, never above the
 * watchdog task's 11): the worker runs while the option is on. It is not stopped under a still:
 * cpu1_on goes first, then the hook's busy is waited out.
 */
FENYKL_TASK(main_grain_ctl);
void main_grain_ctl(void)
{
	struct main_grain_state *st = &main_grain_st;

	fenykl_task_sleep(MAIN_GRAIN_CTL_BOOT_MS);
	for (;; fenykl_task_sleep(MAIN_GRAIN_CTL_MS)) {
		bool want = st->level != MAIN_GRAIN_OFF && !st->cpu1_fail;

		if (want && !st->cpu1_on) {
			st->ctl_r = fenykl_cpu1_start(main_grain_worker_cpu1, 0);
			st->ctl_starts++;
			if (st->ctl_r)
				st->cpu1_fail = true;	/* the TCB is not ours to take: CPU0 alone */
			else
				st->cpu1_on = true;
		} else if (!want && st->cpu1_on) {
			st->cpu1_on = false;
			while (st->busy)
				fenykl_task_sleep(MAIN_GRAIN_CTL_MS);
			st->ctl_r = fenykl_cpu1_stop(1000);
			st->ctl_stops++;
		}
	}
}

void main_grain_start(void)
{
	int r;

	main_grain_update();
	main_grain_st.installed = true;
	r = fenykl_task_create("FGRAIN", main_grain_ctl_task, 12, MAIN_GRAIN_CTL_STACK);
	fenykl_log_info(&main_grain_log, "task FGRAIN pri 12: %d", r);
	if (r < 0)
		main_grain_st.cpu1_fail = true;
}

/* Logs the stills the hook saw since the last tick (the newest MAIN_GRAIN_DIAG_N). */
void main_grain_tick(void)
{
	struct main_grain_state *st = &main_grain_st;
	uint32_t w = st->diag_w;

	if (!st->installed)
		return;
	if (st->dump_raw && !st->dumped)
		main_grain_dump(st);
	if (st->ctl_logged != st->ctl_starts + st->ctl_stops) {
		st->ctl_logged = st->ctl_starts + st->ctl_stops;
		fenykl_log_info(&main_grain_log, "cpu1 worker %s: %d (starts %u stops %u)",
				st->cpu1_on ? "on" : "off", st->ctl_r, st->ctl_starts, st->ctl_stops);
	}
	if (w == st->diag_r)
		return;
	if (w - st->diag_r > MAIN_GRAIN_DIAG_N) {
		fenykl_log_info(&main_grain_log, "%u stills not logged",
				w - st->diag_r - MAIN_GRAIN_DIAG_N);
		st->diag_r = w - MAIN_GRAIN_DIAG_N;
	}
	for (; st->diag_r != w; st->diag_r++) {
		const struct main_grain_diag *d = &st->diag[st->diag_r % MAIN_GRAIN_DIAG_N];
		const struct main_grain_raw_fmt *f = &d->fmt;

		fenykl_log_info(&main_grain_log, "still ucMode %02x raw %08x rows %u: %s",
				d->mode, d->raw, d->rows, main_grain_what_names[d->what]);
		fenykl_log_info(&main_grain_log, "  %s %s, %u us", main_grain_names[d->level],
				main_grain_size_names[d->coarse], d->us);
		if (d->what == MAIN_GRAIN_DONE) {
			fenykl_log_info(&main_grain_log, "  cpu0 rows %u in %u us, cpu1 %s",
					d->split, d->us0, main_grain_cpu1_names[d->cpu1]);
			if (d->cpu1 == MAIN_GRAIN_CPU1_DONE)
				fenykl_log_info(&main_grain_log,
						"  cpu1 rows %u in %u us, %u sleeps, cpu0 waited %u us",
						d->rows - d->split, d->us1, d->sleeps, d->wait_us);
		}
		if (d->what != MAIN_GRAIN_DONE && d->what != MAIN_GRAIN_SKIP_FMT)
			continue;
		fenykl_log_info(&main_grain_log, "  layout %s w %u pitch %u mean %u",
				main_grain_pack_names[f->pack < MAIN_GRAIN_PACK_N ? f->pack : 0],
				f->w, f->pitch, f->mean);
		fenykl_log_info(&main_grain_log, "  s2 L12 %u B12 %u L16 %u", f->s2[1], f->s2[2],
				f->s2[3]);
		fenykl_log_info(&main_grain_log, "  v2 best %u next %u", f->v2_best, f->v2_next);
	}
}

void main_grain_set_level(unsigned int level)
{
	fenykl_log_set_level(&main_grain_log, level);
}

void main_grain_status(void)
{
	const struct main_grain_state *st = &main_grain_st;

	if (!st->installed)
		return;
	fenykl_log_info(&main_grain_log, "grain %s: %u stills, %u skipped, %u us total",
			main_grain_names[st->level], st->done, st->skipped, st->us_total);
	fenykl_log_info(&main_grain_log, "  cpu1 %s%s: %u stills on both, %u late",
			st->cpu1_on ? "on" : "off", st->cpu1_fail ? " (failed)" : "", st->two,
			st->late);
	fenykl_log_info(&main_grain_log, "  cpu1 share %u, beats %u", st->share,
			FENYKL_SHARED_PTR(main_grain_job)->beats);
}
