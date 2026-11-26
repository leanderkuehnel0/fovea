/*
 * main: the grain's CPU1 worker (plugin.toml cpu1_sources, built with FENYKL_CPU1), the borrowed
 * task 0x1002 at priority 15. Protocol and cache rules: main_grain_cpu1.h. It blocks a tick per
 * poll and after every MAIN_GRAIN_CPU1_SLICE_US of work (sdk/README.md, CPU1: CPU1's idle loop
 * runs only while the worker blocks); a quad row of a 4080-pixel image is about 6 ms, so that is a
 * tick after each one.
 */
#include <fenykl.h>
#include "main_grain_cpu1.h"
#include "main_grain_raw.h"

#define MAIN_GRAIN_CPU1_SLICE_US 5000u

/* CPU1-private: whole 64-byte lines, so no CPU0 data shares a line with it. */
static int16_t main_grain_cpu1_nk[MAIN_GRAIN_RAW_LINE] __attribute__((aligned(64)));
_Static_assert(sizeof(main_grain_cpu1_nk) % 64u == 0, "whole cache lines");

static void main_grain_cpu1_work(volatile struct main_grain_job *j)
{
	struct main_grain_raw_fmt f = { .pack = (uint8_t)j->pack, .w = j->w, .pitch = j->pitch };
	uint8_t *buf = (uint8_t *)j->buf;
	const int8_t *tex = (const int8_t *)j->tex;
	uint32_t y1 = j->y1, black = j->black, k = j->k, side = j->side, seed = j->seed;
	uint32_t t0 = FENYKL_TIMER_NOW(), slice = t0, sleeps = 0;

	fenykl_dcache_flush();	/* no stale lines of the image or the table */
	for (uint32_t y = j->y0; y + 1u < y1; y += 2u) {
		main_grain_raw_rows(buf, &f, y, y + 2u, black, k, tex, side, seed,
				    main_grain_cpu1_nk);
		if (FENYKL_TIMER_ELAPSED(slice, FENYKL_TIMER_NOW()) >= MAIN_GRAIN_CPU1_SLICE_US) {
			fenykl_task_sleep(1);
			sleeps++;
			slice = FENYKL_TIMER_NOW();
		}
	}
	fenykl_dcache_flush();	/* the rows reach DRAM before done is written */
	j->sleeps = sleeps;
	j->us = FENYKL_TIMER_ELAPSED(t0, FENYKL_TIMER_NOW());
}

FENYKL_CPU1_WORKER(main_grain_worker);
void main_grain_worker(void *arg)
{
	volatile struct main_grain_job *j = FENYKL_SHARED_PTR(main_grain_job);
	uint32_t last = j->req;		/* a request older than the worker is CPU0's to cancel */

	(void)arg;
	j->core = FENYKL_CORE_ID();
	j->ready = 1;
	while (!fenykl_cpu1_stop_requested()) {
		uint32_t seq = j->req;

		j->beats++;
		if (seq != last) {
			last = seq;
			j->taken = seq;
			if (j->cancel == seq) {
				j->result = MAIN_GRAIN_JOB_ABANDONED;
			} else {
				main_grain_cpu1_work(j);
				j->result = MAIN_GRAIN_JOB_DONE;
			}
			j->done = seq;
		}
		fenykl_task_sleep(1);
	}
	j->ready = 0;
}
