/*
 * main: film grain on stills, options "Film grain" (Off / Weak / Medium / Strong / Look: the film
 * look's recipe grain, and its size where the recipe names one) and "Grain size" (Fine / Coarse).
 * Ported from the E-PL3 build: the grain goes into the raw (Bayer) image before the still is
 * developed (main_grain_raw.c: a film scan's grain texture, one texel per 2x2 quad, so it is neutral
 * and then gets the camera's and the look's colour, tone and curve like real grain).
 *
 * E-M10 II: the imgpro_p_build hook (main_imgpro.c) calls main_grain_raw_before on CPU0, the ISEQ_MAIN
 * task, after the builder of each still pass and before the pass runs. The pass's source is its
 * record's astImage (body.h fovea_imgpro_raw): the still's raw image, 12-bit Bayer, in the take
 * handle's PRIM block. Grain goes in once a still, at the first pass that names a full-size 12-bit
 * source the plugin has not grained yet: the buffer's address and a fingerprint of the grained data
 * (read through the uncached alias) tell a later pass of the same still from a new still in the
 * same block. Passes on a smaller source (the thumbnail raw) are left alone. Not in playback
 * (RAW editing there runs the same passes).
 *
 * The layout (packing, width among the descriptor's widths) is still probed on every still, and
 * grain goes in only for a clear answer; black is the record's optical black. The D-cache is written
 * back and invalidated before (no stale lines over the sensor's data) and after (the grain reaches
 * DRAM before the image processor reads it). The work runs on the firmware's task and on cores 1
 * and 2 (main_grain_rows below): every MAIN_GRAIN_YIELD_US each sleeps a tick, so tasks below it
 * (the watchdog task PER_WDT at 55) keep running. The still waits for its grain (seconds; timed in
 * the log per core). Every still is logged: layout, black, strength, time.
 *
 * A RAW+JPEG still's ORF is probably written from the same buffer, so it may carry the grain too
 * (static analysis: rec_ImgPro_Orf_Result reads the same source; order not traced).
 */
#include "main.h"
#include "main_film.h"
#include "main_grain.h"
#include "main_grain_raw.h"
#include "main_grain_tex_em10ii.h"

#if MAIN_GRAIN_EM10II
#define MAIN_GRAIN_MIN_W 2048u		/* a still's main raw; the thumbnail raw is smaller */
#define MAIN_GRAIN_MIN_H 1024u
#define MAIN_GRAIN_BLACK_MIN 16u
#define MAIN_GRAIN_BLACK_MAX 1024u
#define MAIN_GRAIN_BLACK_DEF 256u
#define MAIN_GRAIN_CHUNK 32u		/* rows between two looks at the clock (even) */
#define MAIN_GRAIN_YIELD_US 250000u	/* work between two one-tick sleeps (camera: 0.1 s a still) */
#define MAIN_GRAIN_FP_N 32u		/* words of the fingerprint */

enum main_grain_level {
	MAIN_GRAIN_OFF, MAIN_GRAIN_WEAK, MAIN_GRAIN_MEDIUM, MAIN_GRAIN_STRONG,
	MAIN_GRAIN_LOOK,	/* option only: the film look's recipe grain */
	MAIN_GRAIN_LEVELS,
};

static const char *const main_grain_names[MAIN_GRAIN_LEVELS] = {
	"Off", "Weak", "Medium", "Strong", "Look",
};
/*
 * k per level (the E-PL3's, camera-tuned there): a pixel moves by (v - black) x texel x k / 65536,
 * the texture's sigma 32, so 4 %, 7 % and 10 % of the signal in linear raw.
 */
static const uint8_t main_grain_k[MAIN_GRAIN_LOOK] = { 0, 82, 143, 205 };
static const char *const main_grain_size_names[MAIN_GRAIN_TEX_N] = { "Fine", "Coarse" };

struct main_grain_state {
	/* the task's choice, read by the hook (both CPU0) */
	volatile uint32_t k, size;
	uint32_t k_logged, size_logged;
	/* hook side */
	uint32_t last_buf, last_fp;
	uint32_t calls, grained, skip_raw, skip_size, skip_done, skip_probe, skip_play, yields;
	uint32_t last_ms, max_ms;
};

static struct main_grain_state main_grain_st = { .k_logged = 0xFFFFFFFFu };
static int16_t main_grain_nk[MAIN_GRAIN_RAW_LINE];

static FOVEA_LOG_MODULE(main_grain_log, "grain", FOVEA_LOG_INFO);

static void main_grain_apply(const struct fovea_cfg_opt *o, int32_t old);

FOVEA_CFG_ENUM(main_grain_opt, "main.grain.level", "Film grain", &main_grp_film, 0,
		main_grain_names, .on_change = main_grain_apply);
FOVEA_CFG_ENUM(main_grain_size_opt, "main.grain.size", "Grain size", &main_grp_film, 0,
		main_grain_size_names, .on_change = main_grain_apply);

static void main_grain_apply(const struct fovea_cfg_opt *o, int32_t old)
{
	(void)o;
	(void)old;
	fovea_log_info(&main_grain_log, "film grain %s, size %s",
			main_grain_names[main_grain_opt], main_grain_size_names[main_grain_size_opt]);
}

bool main_grain_poll(void)
{
	struct main_grain_state *st = &main_grain_st;
	int32_t opt = *(volatile int32_t *)&main_grain_opt;
	int32_t size = *(volatile int32_t *)&main_grain_size_opt;
	unsigned int level = opt == MAIN_GRAIN_LOOK ? main_film_grain_level() : (unsigned int)opt;
	uint32_t k = level < MAIN_GRAIN_LOOK ? main_grain_k[level] : 0;

	if (opt == MAIN_GRAIN_LOOK && main_film_grain_size() >= 0)
		size = main_film_grain_size();
	if (size < 0 || size >= (int32_t)MAIN_GRAIN_TEX_N)
		size = 0;
	st->size = (uint32_t)size;
	st->k = k;
	if (k != st->k_logged || (uint32_t)size != st->size_logged) {
		st->k_logged = k;
		st->size_logged = (uint32_t)size;
		fovea_log_info(&main_grain_log, "grain k %u (%u %%), %s", k, k * 100u / 2048u,
				main_grain_size_names[size]);
	}
	return k != 0;
}

/* Words of the image read through the uncached alias: no cache line of ours involved. */
static uint32_t main_grain_fp(uint32_t uncached, uint32_t bytes)
{
	uint32_t h = 0x811C9DC5u;

	for (uint32_t i = 0; i < MAIN_GRAIN_FP_N; i++) {
		uint32_t at = (bytes / MAIN_GRAIN_FP_N * i + bytes / (2u * MAIN_GRAIN_FP_N)) & ~3u;

		h = (h ^ *(const volatile uint32_t *)(uncached + at)) * 0x01000193u;
	}
	return h;
}

/*
 * The black level the grain moves pixels away from: the record's optical black in the raw's own
 * 12-bit scale (the record holds it x4: a black of 1016 left a raw of mean ~330 without grain,
 * camera 2026-11-24).
 */
static uint32_t main_grain_black(const struct fovea_imgpro_raw *r)
{
	uint32_t sum = 0;

	for (unsigned int i = 0; i < 4; i++) {
		uint32_t b = (uint32_t)r->ob[i] >> FOVEA_IMGP_OB_SHIFT;

		if (b < MAIN_GRAIN_BLACK_MIN || b > MAIN_GRAIN_BLACK_MAX)
			return MAIN_GRAIN_BLACK_DEF;
		sum += b;
	}
	return (sum + 2u) / 4u;
}

/* The descriptor's widths, deduplicated, for the probe. */
static unsigned int main_grain_widths(const struct fovea_imgpro_raw *r, uint16_t *w)
{
	const uint16_t cand[3] = { r->mem_w, r->use_w, r->area_w };
	unsigned int n = 0;

	for (unsigned int i = 0; i < 3; i++) {
		bool seen = false;

		for (unsigned int j = 0; j < n; j++)
			seen |= w[j] == cand[i];
		if (!seen && cand[i])
			w[n++] = cand[i];
	}
	return n;
}

/*
 * Three cores (camera 2026-11-25: 14.6 s a still on CPU0 alone, 0.8 us a pixel; a row buffer made
 * it slower and sleeping took 0.1 s, so the work is compute). During a still the live view is off,
 * so CPU1 (Wi-Fi) and CPU2 (live view) are free: CPU0 grains the upper rows and posts a job for the
 * middle rows to core 1 and one for the lower rows to core 2 (fovea_core_post), as the E-PL3 build
 * did with its CPU1. Per job, in .shared and used only through FOVEA_SHARED_PTR (uncached):
 *   CPU0    writes req = 0, the arguments, cancel = 0, then req = a new sequence number (never
 *           0), and posts;
 *   worker  leaves a job with req 0 or taken == req alone (a post that runs late, or twice);
 *           writes taken = req, then reads cancel and req again: cancel equal to req or req
 *           changed, it leaves the image alone (ABANDONED), else it reads the arguments and
 *           grains its rows (DONE); done = req last;
 *   CPU0    after its own rows: taken != req -> writes cancel = req and reads taken once more.
 *           Still not taken: the worker will abandon the job whenever it runs, and CPU0 grains
 *           those rows itself. Taken: CPU0 waits for done (sleeping a tick at a time).
 * So each row is grained exactly once whichever core is late or never runs (a full post queue
 * loses the post silently).
 * Caches (none coherent between the cores): CPU0 writes its D-cache back before posting (the taper
 * table of main_grain_raw_prepare reaches DRAM; CPU0 holds no dirty line of the image) and touches
 * only its own rows and any rows it takes over; rows start on 64-byte lines (pitch and buffer
 * checked, else CPU0 does all). A worker writes its D-cache back and invalidates it before (no stale
 * lines over the image or the table) and after (its rows reach DRAM); its line buffer is a set of
 * whole cache lines of its own. Workers log nothing (another core's records are dropped): CPU0 logs
 * their times from the job.
 */
#define MAIN_GRAIN_WORKERS 2u		/* cores 1 and 2 */
#define MAIN_GRAIN_WAIT_US 60000000u	/* for a job a worker took */

enum main_grain_job_result { MAIN_GRAIN_JOB_NONE, MAIN_GRAIN_JOB_DONE, MAIN_GRAIN_JOB_ABANDONED };

struct main_grain_job {
	/* CPU0 writes */
	uint32_t req, cancel;
	uint32_t idx;			/* the worker's line buffer */
	uint32_t buf;			/* the whole image, cached alias */
	uint32_t y0, y1;		/* the worker's rows, y0 even */
	uint32_t pack, w, pitch;	/* struct main_grain_raw_fmt */
	uint32_t black, k, tex, seed;
	/* the worker writes */
	uint32_t taken, done, result, core, us, sleeps;
};

static FOVEA_SHARED struct main_grain_job main_grain_jobs[MAIN_GRAIN_WORKERS];
static uint32_t main_grain_req;
/* each worker's line buffer: whole cache lines that only its core touches */
static int16_t main_grain_nk_w[MAIN_GRAIN_WORKERS][MAIN_GRAIN_RAW_LINE]
	__attribute__((aligned(64)));
_Static_assert(sizeof(main_grain_nk_w[0]) % 64u == 0, "line buffers in whole lines");

/* Rows y0..y1 in chunks with a one-tick sleep every MAIN_GRAIN_YIELD_US; returns the sleeps. Any
   core (CPU1-safe firmware only: OlyTaskSleep). */
static uint32_t main_grain_part(uint8_t *buf, const struct main_grain_raw_fmt *f, uint32_t y0,
				uint32_t y1, uint32_t black, uint32_t k, const int8_t *tex,
				uint32_t seed, int16_t *nk)
{
	uint32_t last = FOVEA_TIMER_NOW(), sleeps = 0;

	for (uint32_t y = y0; y < y1; y += MAIN_GRAIN_CHUNK) {
		uint32_t e = y + MAIN_GRAIN_CHUNK < y1 ? y + MAIN_GRAIN_CHUNK : y1;

		main_grain_raw_rows(buf, f, y, e, black, k, tex, MAIN_GRAIN_TEX, seed, nk);
		if (FOVEA_TIMER_ELAPSED(last, FOVEA_TIMER_NOW()) >= MAIN_GRAIN_YIELD_US) {
			fovea_task_sleep(1);
			sleeps++;
			last = FOVEA_TIMER_NOW();
		}
	}
	return sleeps;
}

static void main_grain_barrier(void)
{
	__asm__ volatile("" ::: "memory");
}

/* Core 1 or 2, its CPUCALL task: one job (see above). */
static void main_grain_worker(void *arg)
{
	volatile struct main_grain_job *j = arg;
	uint32_t req = j->req, t0, sleeps;
	struct main_grain_raw_fmt f;

	/* no job (being rewritten), or this job already ran: a post may run late */
	if (!req || j->taken == req)
		return;
	j->core = FOVEA_CORE_ID();
	j->taken = req;
	main_grain_barrier();
	/* cancelled, or rewritten for the next still since req was read: leave it */
	if (j->cancel == req || j->req != req || j->idx >= MAIN_GRAIN_WORKERS) {
		j->result = MAIN_GRAIN_JOB_ABANDONED;
		main_grain_barrier();
		j->done = req;
		return;
	}
	f = (struct main_grain_raw_fmt){ .pack = (uint8_t)j->pack, .w = j->w, .pitch = j->pitch };
	fovea_dcache_flush();	/* no stale line of this core over the image or the taper table */
	t0 = FOVEA_TIMER_NOW();
	sleeps = main_grain_part((uint8_t *)j->buf, &f, j->y0, j->y1, j->black, j->k,
				 (const int8_t *)j->tex, j->seed, main_grain_nk_w[j->idx]);
	fovea_dcache_flush();	/* the rows in DRAM */
	j->us = FOVEA_TIMER_ELAPSED(t0, FOVEA_TIMER_NOW());
	j->sleeps = sleeps;
	j->result = MAIN_GRAIN_JOB_DONE;
	main_grain_barrier();
	j->done = req;
}
FOVEA_CALLBACK(cpucall_fn, main_grain_worker);

/* What each core did with a still, for the log. */
struct main_grain_split {
	uint32_t rows[1 + MAIN_GRAIN_WORKERS], us[1 + MAIN_GRAIN_WORKERS], took_over, sleeps;
	int posted[MAIN_GRAIN_WORKERS];
	uint8_t result[MAIN_GRAIN_WORKERS];
};

/* Waits for a taken job, sleeping a tick at a time; false on the time-out. */
static bool main_grain_wait(volatile struct main_grain_job *j, uint32_t req)
{
	uint32_t t0 = FOVEA_TIMER_NOW();

	while (j->done != req) {
		if (FOVEA_TIMER_ELAPSED(t0, FOVEA_TIMER_NOW()) >= MAIN_GRAIN_WAIT_US)
			return false;
		fovea_task_sleep(1);
	}
	return true;
}

/*
 * The image split three ways when it can be (rows on whole cache lines), else on CPU0 alone. A
 * worker that times out after taking its job leaves its rows in an unknown state: logged.
 */
static void main_grain_rows(uint8_t *buf, const struct main_grain_raw_fmt *f, uint32_t h,
			    uint32_t black, uint32_t k, const int8_t *tex, uint32_t seed,
			    struct main_grain_split *sp)
{
	volatile struct main_grain_job *jobs = FOVEA_SHARED_PTR(main_grain_jobs)[0];
	bool split = !((uint32_t)buf & 63u) && !(f->pitch & 63u) && h >= 64u;
	uint32_t edge[2 + MAIN_GRAIN_WORKERS], req[MAIN_GRAIN_WORKERS], t0;

	*sp = (struct main_grain_split){ 0 };
	edge[0] = 0;
	edge[1 + MAIN_GRAIN_WORKERS] = h;
	for (unsigned int i = 1; i <= MAIN_GRAIN_WORKERS; i++)
		edge[i] = split ? (h * i / (1u + MAIN_GRAIN_WORKERS)) & ~1u : h;
	fovea_dcache_flush();	/* the taper table in DRAM, no dirty line of ours over the image */
	for (unsigned int i = 0; split && i < MAIN_GRAIN_WORKERS; i++) {
		volatile struct main_grain_job *j = &jobs[i];

		req[i] = ++main_grain_req;
		j->req = 0;	/* invalid while rewritten (a late post leaves it alone) */
		main_grain_barrier();
		j->idx = i;
		j->buf = (uint32_t)buf;
		j->y0 = edge[1 + i];
		j->y1 = edge[2 + i];
		j->pack = f->pack;
		j->w = f->w;
		j->pitch = f->pitch;
		j->black = black;
		j->k = k;
		j->tex = (uint32_t)tex;
		j->seed = seed;
		j->cancel = 0;
		main_grain_barrier();
		j->req = req[i];
		sp->posted[i] = fovea_core_post(FOVEA_CB(cpucall_fn, main_grain_worker),
						 (void *)j, 1u + i);
	}
	t0 = FOVEA_TIMER_NOW();
	sp->sleeps = main_grain_part(buf, f, 0, edge[1], black, k, tex, seed, main_grain_nk);
	sp->rows[0] = edge[1];
	for (unsigned int i = 0; split && i < MAIN_GRAIN_WORKERS; i++) {
		volatile struct main_grain_job *j = &jobs[i];

		if (j->taken != req[i]) {
			j->cancel = req[i];
			main_grain_barrier();
		}
		if (j->taken != req[i]) {
			/* never taken: the worker will abandon it, the rows are CPU0's */
			sp->sleeps += main_grain_part(buf, f, edge[1 + i], edge[2 + i], black, k, tex,
						      seed, main_grain_nk);
			sp->rows[0] += edge[2 + i] - edge[1 + i];
			sp->took_over++;
			continue;
		}
		if (!main_grain_wait(j, req[i])) {
			sp->result[i] = 0xFF;
			continue;
		}
		sp->result[i] = (uint8_t)j->result;
		sp->rows[1 + i] = edge[2 + i] - edge[1 + i];
		sp->us[1 + i] = j->us;
	}
	sp->us[0] = FOVEA_TIMER_ELAPSED(t0, FOVEA_TIMER_NOW());
}

void main_grain_raw_before(void *ctx, unsigned int index)
{
	struct main_grain_state *st = &main_grain_st;
	struct fovea_imgpro_raw r;
	struct main_grain_raw_fmt f;
	struct main_grain_split sp;
	uint16_t widths[3];
	uint32_t k = st->k, size = st->size, t0, t1, black, h, seed, bytes;
	uint8_t *buf;

	if (!k)
		return;
	st->calls++;
	if (fovea_gui_playback()) {
		st->skip_play++;
		return;
	}
	if (!fovea_imgpro_raw(ctx, index, &r) || r.fmt != FOVEA_IMGP_FMT_BAYER12) {
		st->skip_raw++;
		return;
	}
	if (r.use_w < MAIN_GRAIN_MIN_W || r.use_h < MAIN_GRAIN_MIN_H ||
	    r.mem_w > MAIN_GRAIN_RAW_W_MAX) {
		st->skip_size++;
		return;
	}
	h = r.use_h & ~1u;
	bytes = h * r.mem_w / 2u * 3u;	/* a range for the fingerprint only */
	if (fovea_cached(r.addr) == st->last_buf &&
	    main_grain_fp((uint32_t)FOVEA_UNCACHED(r.addr), bytes) == st->last_fp) {
		st->skip_done++;	/* a later pass of the still already grained */
		return;
	}
	t0 = FOVEA_TIMER_NOW();
	buf = (uint8_t *)fovea_cached(r.addr);
	fovea_dcache_flush();	/* no stale lines over the sensor's data */
	if (main_grain_raw_probe(buf, h, widths, main_grain_widths(&r, widths), &f) ==
	    MAIN_GRAIN_PACK_NONE) {
		st->skip_probe++;
		fovea_log_warn(&main_grain_log, "raw %08x %ux%u: layout unclear, no grain", r.addr,
				r.mem_w, h);
		fovea_log_warn(&main_grain_log, "  s2 %u %u v2 %u %u", f.s2[MAIN_GRAIN_PACK_L12],
				f.s2[MAIN_GRAIN_PACK_B12], f.v2_best, f.v2_next);
		return;
	}
	black = main_grain_black(&r);
	seed = t0 ^ st->grained * 0x9E3779B9u;
	if (!main_grain_raw_prepare(&f, black, &k, MAIN_GRAIN_TEX)) {
		st->skip_probe++;
		return;
	}
	t1 = FOVEA_TIMER_NOW();
	main_grain_rows(buf, &f, h, black, k, main_grain_tex[size], seed, &sp);
	fovea_dcache_flush();	/* CPU0's rows in DRAM before the pass reads them */
	st->last_buf = (uint32_t)buf;
	st->last_fp = main_grain_fp((uint32_t)FOVEA_UNCACHED(r.addr), bytes);
	st->grained++;
	st->yields += sp.sleeps;
	st->last_ms = FOVEA_TIMER_ELAPSED(t0, FOVEA_TIMER_NOW()) / 1000u;
	if (st->last_ms > st->max_ms)
		st->max_ms = st->last_ms;
	fovea_log_info(&main_grain_log, "still %u: raw %08x pack %u w %u", st->grained, r.addr,
			f.pack, f.w);
	fovea_log_info(&main_grain_log, "  h %u pitch %u bayer %02x mean %u", h, f.pitch, r.bayer,
			f.mean);
	fovea_log_info(&main_grain_log, "  black %u (ob %u %u) k %u", black, r.ob[0], r.ob[3], k);
	fovea_log_info(&main_grain_log, "  %s, %u ms (probe %u ms)", main_grain_size_names[size],
			st->last_ms, FOVEA_TIMER_ELAPSED(t0, t1) / 1000u);
	fovea_log_info(&main_grain_log, "  cpu0 %u rows %u ms, took over %u, sleeps %u", sp.rows[0],
			sp.us[0] / 1000u, sp.took_over, sp.sleeps);
	for (unsigned int i = 0; i < MAIN_GRAIN_WORKERS; i++)
		fovea_log_info(&main_grain_log, "  core %u: post %d result %u, %u rows", 1u + i,
				sp.posted[i], sp.result[i], sp.rows[1 + i]);
	fovea_log_info(&main_grain_log, "  core 1 %u ms, core 2 %u ms", sp.us[1] / 1000u,
			sp.us[2] / 1000u);
	for (unsigned int i = 0; i < MAIN_GRAIN_WORKERS; i++)
		if (sp.result[i] == 0xFF)
			fovea_log_err(&main_grain_log, "core %u took its rows and did not finish",
				       1u + i);
}

void main_grain_status(void)
{
	const struct main_grain_state *st = &main_grain_st;

	if (!st->calls)
		return;
	fovea_log_info(&main_grain_log, "grain calls %u grained %u, last %u ms max %u ms",
			st->calls, st->grained, st->last_ms, st->max_ms);
	fovea_log_info(&main_grain_log, "  skipped: raw %u size %u done %u", st->skip_raw,
			st->skip_size, st->skip_done);
	fovea_log_info(&main_grain_log, "  probe %u playback %u, yields %u", st->skip_probe,
			st->skip_play, st->yields);
}

void main_grain_set_level(unsigned int level)
{
	fovea_log_set_level(&main_grain_log, level);
}
#endif
