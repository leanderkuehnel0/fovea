/*
 * main: still-capture trace, a diagnostic (camera test 2026-11-09: grain added to the full-size
 * pass's output reached only the JPEG's embedded 1920x1440 preview, not its 4032x3024 image).
 *
 * Records, on CPU0:
 *  - every engine-1 pass through img_exec that is not live view (ucMode 07/14/1E below
 *    MAIN_TRACE_MIN_W without the still flag), with its result and whole IMG_CTRL, read after the
 *    pass;
 *  - img_hw_start calls on an IMG_CTRL that is not inside img_exec (the REC_IMAGE strip loop
 *    0x6E741575 runs the engine this way): a burst on one IMG_CTRL is one entry with a call count
 *    and the IMG_CTRL of its first call;
 *  - after the full-size pass (ucMode 00, still flag, OK), a scan of DRAM below the firmware image
 *    for other copies of a 32-byte run of its output (interleaved) and of the run's 16 Y bytes
 *    (a Y plane), skipping the output itself: where else the image lives.
 * The plugin task logs the entries (main_trace_tick).
 */
#include "main.h"
#include "main_grain_px.h"
#include "main_trace.h"

#if !FENYKL_HAS_SHOT
#error "main_trace needs the shot group (fenykl_dram, fenykl_cached)"
#endif

#define MAIN_TRACE_N 8u
#define MAIN_TRACE_CTRL_W 51u		/* 0xC8 bytes of IMG_CTRL, padded to whole log lines */
#define MAIN_TRACE_HITS 6u
#define MAIN_TRACE_MIN_W 1600u
#define MAIN_TRACE_STILL_FLAG 0x04000000u
#define MAIN_TRACE_BURST_US 1000000u
#define MAIN_TRACE_PAT 32u
#define MAIN_TRACE_INSIDE 4u
/*
 * 0: no DRAM scan. Camera test 2026-11-09: the scan over all 230 MB held the camera at "saving"
 * for 30 s and more (the CPU reads far slower than estimated); a scan has to be narrowed first.
 */
#define MAIN_TRACE_SCAN 0

enum { MAIN_TRACE_EXEC, MAIN_TRACE_HW };

struct main_trace_ent {
	uint32_t kind, t_ms, mode, flag, r, calls, ctrl, last_us;
	uint32_t c[MAIN_TRACE_CTRL_W];
	bool scanned;
	uint32_t scan_us, src, n_raw, n_luma, pat0;
	uint32_t raw[MAIN_TRACE_HITS], luma[MAIN_TRACE_HITS];
};

struct main_trace_state {
	volatile uint32_t w;		/* entries written */
	uint32_t r;			/* entries logged */
	struct main_trace_ent ring[MAIN_TRACE_N];
	struct main_trace_ent burst;	/* the open img_hw_start burst */
	volatile bool burst_open;
	void *volatile inside[MAIN_TRACE_INSIDE];	/* IMG_CTRLs now in img_exec */
	uint32_t lost;
};

static struct main_trace_state main_trace_st;
static uint8_t main_trace_pat[MAIN_TRACE_PAT], main_trace_lpat[MAIN_TRACE_PAT / 2];

static FENYKL_LOG_MODULE(main_trace_log, "trace", FENYKL_LOG_INFO);

static void main_trace_ctrl(struct main_trace_ent *e, void *ctrl)
{
	uint32_t c = (uint32_t)ctrl;

	e->ctrl = c;
	e->mode = fenykl_rd8(c + FENYKL_IMG_CTRL_MODE);
	e->flag = fenykl_rd32(c + FENYKL_IMG_CTRL_FLAG);
	for (unsigned int i = 0; i < MAIN_TRACE_CTRL_W; i++)
		e->c[i] = i * 4u < FENYKL_PEAK_CTRL_SIZE ? fenykl_rd32(c + i * 4u) : 0;
}

/* Into the ring; any task, interrupts masked. */
static void main_trace_push(const struct main_trace_ent *e)
{
	struct main_trace_state *st = &main_trace_st;
	uint32_t psw = fenykl_irq_save();

	if (st->w - st->r >= MAIN_TRACE_N)
		st->lost++;
	else
		st->ring[st->w++ % MAIN_TRACE_N] = *e;
	fenykl_irq_restore(psw);
}

/* The textured 32-byte run of out (pitch 2 w) to look for, at a row centre; 0 if none. */
static uint32_t main_trace_pick(const uint8_t *b, uint32_t w, uint32_t h)
{
	uint32_t best = 0, best_tex = 0;

	for (unsigned int k = 2; k <= 6; k++) {
		uint32_t off = (h * k / 8u) * 2u * w + (w & ~15u), tex = 0;

		for (unsigned int i = 0; i + 4 < MAIN_TRACE_PAT; i++)
			tex += b[off + i] > b[off + i + 4] ? b[off + i] - b[off + i + 4]
							   : b[off + i + 4] - b[off + i];
		if (tex > best_tex) {
			best_tex = tex;
			best = off;
		}
	}
	return best_tex > MAIN_TRACE_PAT ? best : 0;
}

static void main_trace_scan(struct main_trace_ent *e, uint32_t out, uint32_t w, uint32_t h)
{
	const uint8_t *b = (const uint8_t *)fenykl_cached(out);
	uint32_t t0 = FENYKL_TIMER_NOW(), bytes = 2u * w * h, off, p0, l0;
	uint32_t lo = fenykl_cached(out), hi = lo + bytes;
	struct main_grain_probe pr;
	unsigned int par;

	e->scanned = true;
	e->src = out;
	fenykl_dcache_flush();
	par = main_grain_probe(b, w, h, &pr) == MAIN_GRAIN_FMT_UYVY;
	off = main_trace_pick(b, w, h);
	if (!off)
		return;
	for (unsigned int i = 0; i < MAIN_TRACE_PAT; i++)
		main_trace_pat[i] = b[off + i];
	for (unsigned int i = 0; i < MAIN_TRACE_PAT / 2; i++)
		main_trace_lpat[i] = b[off + par + 2 * i];
	__builtin_memcpy(&p0, main_trace_pat, 4);
	__builtin_memcpy(&l0, main_trace_lpat, 4);
	e->pat0 = p0;
	for (uint32_t a = fenykl_dram_start(); a + MAIN_TRACE_PAT <= fenykl_dram_image_start();
	     a += 4) {
		uint32_t v = *(const volatile uint32_t *)a;

		if (v != p0 && v != l0)
			continue;
		if (a >= lo && a < hi)
			continue;
		if (v == p0 && !__builtin_memcmp((const void *)a, main_trace_pat, MAIN_TRACE_PAT)) {
			if (e->n_raw < MAIN_TRACE_HITS)
				e->raw[e->n_raw] = a;
			e->n_raw++;
		}
		if (v == l0 && !__builtin_memcmp((const void *)a, main_trace_lpat, MAIN_TRACE_PAT / 2)) {
			if (e->n_luma < MAIN_TRACE_HITS)
				e->luma[e->n_luma] = a;
			e->n_luma++;
		}
	}
	e->scan_us = FENYKL_TIMER_ELAPSED(t0, FENYKL_TIMER_NOW());
}

void main_trace_exec_leave(void *ctrl, unsigned int r)
{
	/* static: still passes come one at a time (REC_IMAGE); no firmware stack used */
	static struct main_trace_ent e;
	uint32_t w, h, out2, flag, mode;

	if (FENYKL_CORE_ID() != 0 || !ctrl)
		return;
	flag = fenykl_rd32((uint32_t)ctrl + FENYKL_IMG_CTRL_FLAG);
	mode = fenykl_rd8((uint32_t)ctrl + FENYKL_IMG_CTRL_MODE);
	w = fenykl_rd16((uint32_t)ctrl + 0x8Eu);
	h = fenykl_rd16((uint32_t)ctrl + 0x90u);
	if (flag & FENYKL_IMG_FLAG_ENGINE2)
		return;
	if ((mode == 0x07 || mode == 0x14 || mode == 0x1E) && w < MAIN_TRACE_MIN_W &&
	    !(flag & MAIN_TRACE_STILL_FLAG))
		return;			/* live view and playback */
	__builtin_memset(&e, 0, sizeof(e));
	main_trace_ctrl(&e, ctrl);
	e.kind = MAIN_TRACE_EXEC;
	e.r = r;
	e.t_ms = FENYKL_TIMER_NOW() / 1000u;
	out2 = fenykl_img_out2_addr(ctrl);
	if (MAIN_TRACE_SCAN && mode == 0x00 && !r && (flag & MAIN_TRACE_STILL_FLAG) &&
	    w >= MAIN_TRACE_MIN_W &&
	    w <= 8192 && h && h <= 8192 && fenykl_dram(out2, 2u * w * h))
		main_trace_scan(&e, out2, w, h);
	main_trace_push(&e);
}

/* Ours to track: img_exec's IMG_CTRL while it runs (main_img_hook.c). */
void main_trace_inside(void *ctrl, bool in)
{
	struct main_trace_state *st = &main_trace_st;
	uint32_t psw = fenykl_irq_save();

	for (unsigned int i = 0; i < MAIN_TRACE_INSIDE; i++) {
		if (in && !st->inside[i]) {
			st->inside[i] = ctrl;
			break;
		}
		if (!in && st->inside[i] == ctrl) {
			st->inside[i] = NULL;
			break;
		}
	}
	fenykl_irq_restore(psw);
}

void main_trace_hw_start(void *ctrl)
{
	struct main_trace_state *st = &main_trace_st;
	uint32_t now, psw;

	if (FENYKL_CORE_ID() != 0 || !ctrl)
		return;
	for (unsigned int i = 0; i < MAIN_TRACE_INSIDE; i++)
		if (st->inside[i] == ctrl)
			return;			/* an img_exec pass: traced there */
	now = FENYKL_TIMER_NOW();
	psw = fenykl_irq_save();
	if (st->burst_open && st->burst.ctrl == (uint32_t)ctrl &&
	    FENYKL_TIMER_ELAPSED(st->burst.last_us, now) < MAIN_TRACE_BURST_US) {
		st->burst.calls++;
		st->burst.last_us = now;
		fenykl_irq_restore(psw);
		return;
	}
	if (st->burst_open)
		main_trace_push(&st->burst);
	__builtin_memset(&st->burst, 0, sizeof(st->burst));
	main_trace_ctrl(&st->burst, ctrl);
	st->burst.kind = MAIN_TRACE_HW;
	st->burst.calls = 1;
	st->burst.last_us = now;
	st->burst.t_ms = now / 1000u;
	st->burst_open = true;
	fenykl_irq_restore(psw);
}

static void main_trace_print(const struct main_trace_ent *e)
{
	fenykl_log_info(&main_trace_log, "%s ucMode %02x flag %08x at %u ms",
			e->kind == MAIN_TRACE_HW ? "hw_start" : "img_exec", e->mode, e->flag, e->t_ms);
	fenykl_log_info(&main_trace_log, "  ctrl %08x r %x calls %u", e->ctrl, e->r, e->calls);
	for (unsigned int i = 0; i < MAIN_TRACE_CTRL_W; i += 3)
		fenykl_log_info(&main_trace_log, "  C+%02x %08x %08x %08x", i * 4u, e->c[i],
				e->c[i + 1], e->c[i + 2]);
	if (!e->scanned)
		return;
	fenykl_log_info(&main_trace_log, "  scan src %08x pat %08x: %u us", e->src, e->pat0,
			e->scan_us);
	fenykl_log_info(&main_trace_log, "  copies: %u interleaved, %u Y plane", e->n_raw,
			e->n_luma);
	for (unsigned int i = 0; i < e->n_raw && i < MAIN_TRACE_HITS; i++)
		fenykl_log_info(&main_trace_log, "  interleaved copy at %08x", e->raw[i]);
	for (unsigned int i = 0; i < e->n_luma && i < MAIN_TRACE_HITS; i++)
		fenykl_log_info(&main_trace_log, "  Y-plane copy at %08x", e->luma[i]);
}

void main_trace_tick(void)
{
	struct main_trace_state *st = &main_trace_st;
	uint32_t psw;

	psw = fenykl_irq_save();
	if (st->burst_open &&
	    FENYKL_TIMER_ELAPSED(st->burst.last_us, FENYKL_TIMER_NOW()) >= MAIN_TRACE_BURST_US) {
		st->burst_open = false;
		main_trace_push(&st->burst);
	}
	fenykl_irq_restore(psw);
	if (st->lost) {
		fenykl_log_info(&main_trace_log, "%u entries lost", st->lost);
		st->lost = 0;
	}
	while (st->r != st->w) {
		static struct main_trace_ent e;

		e = st->ring[st->r % MAIN_TRACE_N];
		st->r++;
		main_trace_print(&e);
	}
}
