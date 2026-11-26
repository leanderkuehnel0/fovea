/*
 * main: the grain's second core (main_grain_cpu1.c): a CPU1 worker that grains the lower rows of a
 * still's raw image while CPU0 (main_grain.c, the img_exec hook) grains the upper ones.
 *
 * The request lives in .shared, used through FENYKL_SHARED_PTR only (uncached: each core sees the
 * other's writes at once). One request at a time:
 *   CPU0  writes the arguments, cancel = 0, then req = a new sequence number;
 *   CPU1  (polling once a tick) writes taken = req, then reads cancel: equal to req, it leaves
 *         the image alone (result ABANDONED), else it grains rows y0..y1 (result DONE); done = req;
 *   CPU0  after its own rows: taken != req -> writes cancel = req and reads taken once more. Still
 *         not taken: CPU1 will abandon the request whenever it sees it (it reads cancel after
 *         writing taken), and CPU0 does the rows itself. Taken: it waits for done and reads result.
 * So each row is grained exactly once whichever core is late.
 *
 * Caches (no coherency between the cores): CPU0 writes its D-cache back before the request (the
 * taper table of main_grain_raw_prepare reaches DRAM, and CPU0 holds no line of the image), then
 * touches rows 0..y0 only; the first of CPU1's rows starts on a 64-byte line boundary. CPU1 purges
 * its D-cache before (no stale lines) and after (its rows reach DRAM) the work.
 */
#ifndef _MAIN_GRAIN_CPU1_H
#define _MAIN_GRAIN_CPU1_H

#include <stdint.h>

enum main_grain_job_result { MAIN_GRAIN_JOB_NONE, MAIN_GRAIN_JOB_DONE, MAIN_GRAIN_JOB_ABANDONED };

struct main_grain_job {
	/* CPU0 writes */
	uint32_t req, cancel;
	uint32_t buf;			/* the whole image, cached alias */
	uint32_t y0, y1;		/* CPU1's rows, y0 even */
	uint32_t pack, w, pitch;	/* struct main_grain_raw_fmt */
	uint32_t black, k, tex, side, seed;
	/* CPU1 writes */
	uint32_t ready;			/* the worker's loop runs */
	uint32_t core;			/* FENYKL_CORE_ID() as the worker read it (1) */
	uint32_t beats;			/* + 1 per poll */
	uint32_t taken, done, result;
	uint32_t us, sleeps;		/* of the last DONE request: wall time, ticks slept */
};

extern struct main_grain_job main_grain_job;	/* FENYKL_SHARED, main_grain.c */

void main_grain_worker_cpu1(void);	/* FENYKL_CPU1_WORKER(main_grain_worker) */

#endif
