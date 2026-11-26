/*
 * iswatch: a watch of the link between the main CPU and the image stabilizer MCU
 * (sdk/docs/ibis.md). Two hooks on bc_scpu's chunk starters copy every frame into a ring
 * (iswatch_cap.c) and call the original; this task logs the frames, the shutter button's state
 * changes and a status line to C:\FOVEA.LOG. By itself it sends nothing and changes nothing; with
 * C:\ISSHIFT.TXT on the card it also runs the stage shift experiment (iswatch_shift.c).
 *
 * Both hooks run where the BC driver runs: CPU0 tasks and the deferred-call software interrupt.
 * They only copy at most 16 bytes with interrupts masked. A call on CPU1 is passed through
 * untouched and counted (the scope is unproven, firmware.toml).
 */
#include <fovea.h>
#include <log.h>
#include "iswatch_cap.h"
#include "iswatch_shift.h"

#define ISW_POLL_MS 10
#define ISW_RX_AGE_US 20000u	/* an RX chunk (16 bytes at 100 kbit/s: 1.3 ms) is done by then */
#define ISW_STATUS_US 30000000u

static struct isw_cap isw_cap;
FOVEA_SHARED uint32_t isw_cpu1;	/* hook calls on CPU1 (counted uncached) */

static FOVEA_LOG_MODULE(isw_log, "iswatch", FOVEA_LOG_INFO);

/* The chunk's data, if all 16 bytes it may touch are in DRAM; else NULL (nothing is copied). */
static const volatile uint8_t *isw_data(void)
{
	uint32_t a = fovea_rd32(FW_BC_SIO_PTR);

	if (!fovea_dram_ptr(a, 1) || !fovea_dram_ptr(a + ISW_BYTES - 1u, 1))
		return 0;
	return (const volatile uint8_t *)a;
}

static unsigned isw_on_tx(void *xfer)
{
	uint32_t psw;

	if (FOVEA_CORE_ID() != 0) {
		(*FOVEA_SHARED_PTR(isw_cpu1))++;
		return FOVEA_ORIG(bc_sio_tx)(xfer);
	}
	psw = fovea_irq_save();
	isw_tx(&isw_cap, FOVEA_TIMER_NOW(), isw_data(), fovea_rd32(FW_BC_SIO_LEFT));
	fovea_irq_restore(psw);
	return FOVEA_ORIG(bc_sio_tx)(xfer);
}
FOVEA_HOOK(bc_sio_tx, isw_on_tx);

static unsigned isw_on_rx(void *xfer)
{
	uint32_t psw;

	if (FOVEA_CORE_ID() != 0) {
		(*FOVEA_SHARED_PTR(isw_cpu1))++;
		return FOVEA_ORIG(bc_sio_rx)(xfer);
	}
	psw = fovea_irq_save();
	isw_rx(&isw_cap, FOVEA_TIMER_NOW(), isw_data(), fovea_rd32(FW_BC_SIO_LEFT));
	fovea_irq_restore(psw);
	return FOVEA_ORIG(bc_sio_rx)(xfer);
}
FOVEA_HOOK(bc_sio_rx, isw_on_rx);

/* Closes an RX chunk the driver finished but no later chunk closed, then logs every frame. */
static void isw_drain(uint32_t *last_t, bool *have_last)
{
	struct isw_frame f;
	uint32_t psw, t, dt;
	bool got;

	psw = fovea_irq_save();
	if (isw_rx_open(&isw_cap, &t) &&
	    FOVEA_TIMER_ELAPSED(t, FOVEA_TIMER_NOW()) >= ISW_RX_AGE_US)
		isw_rx_close(&isw_cap);
	fovea_irq_restore(psw);

	for (;;) {
		psw = fovea_irq_save();
		got = isw_pop(&isw_cap, &f);
		fovea_irq_restore(psw);
		if (!got)
			break;
		dt = *have_last ? FOVEA_TIMER_ELAPSED(*last_t, f.t) : 0;
		*last_t = f.t;
		*have_last = true;
		isw_shift_frame(&f);
		if (isw_shift_quiet())
			continue;	/* retail mode: no line per frame */
		if (f.bad) {
			fovea_log_warn(&isw_log, "%s +%u n=%u: data not in DRAM",
					f.kind == ISW_TX ? "tx" : "rx", dt, f.n);
			continue;
		}
		fovea_log_info(&isw_log, "%s +%u %08x %08x", f.kind == ISW_TX ? "tx" : "rx", dt,
				isw_word(&f, 0), isw_word(&f, 1));
		if (f.n > 8u)
			fovea_log_info(&isw_log, "          %08x %08x", isw_word(&f, 2),
					isw_word(&f, 3));
	}
}

static void isw_status(const char *when)
{
	uint32_t psw = fovea_irq_save();
	uint32_t tx = isw_cap.tx, rx = isw_cap.rx, lost = isw_cap.lost;

	fovea_irq_restore(psw);
	fovea_log_info(&isw_log, "%s: tx %u rx %u, frames lost %u", when, tx, rx, lost);
	if (*FOVEA_SHARED_PTR(isw_cpu1))
		fovea_log_warn(&isw_log, "hook calls on CPU1: %u (passed through)",
				*FOVEA_SHARED_PTR(isw_cpu1));
}

void plugin_main(uint32_t load_base, uint32_t image_size)
{
	int log_init = fovea_log_init(NULL), log_task = fovea_log_task_start();
	uint32_t last_t = 0, status_t, trg;
	bool have_last = false, shift;
	int tx, rx;

	(void)load_base;
	(void)image_size;
	isw_init(&isw_cap);
	tx = fovea_hook_install(&fovea_hook_bc_sio_tx);
	rx = fovea_hook_install(&fovea_hook_bc_sio_rx);
	fovea_log_info(&isw_log, "iswatch: passive IS link watch; log %d/%d, hooks tx %d rx %d",
			log_init, log_task, tx, rx);
	if (tx || rx) {
		fovea_hook_remove(&fovea_hook_bc_sio_tx);
		fovea_hook_remove(&fovea_hook_bc_sio_rx);
		fovea_log_err(&isw_log, "hook install failed, nothing is watched");
		fovea_log_flush();
		return;
	}
	trg = fovea_rd8(FW_TRG_SNAPSHOT);
	fovea_log_info(&isw_log, "trigger %02x", trg);
	status_t = FOVEA_TIMER_NOW();
	shift = isw_shift_start(status_t);
	for (;;) {
		uint32_t now, quiet;

		fovea_task_sleep(ISW_POLL_MS);
		isw_drain(&last_t, &have_last);
		now = fovea_rd8(FW_TRG_SNAPSHOT);
		if (now != trg) {
			trg = now;
			fovea_log_info(&isw_log, "trigger %02x", trg);
		}
		now = FOVEA_TIMER_NOW();
		if (FOVEA_TIMER_ELAPSED(status_t, now) >= ISW_STATUS_US) {
			status_t = now;
			isw_status("status");
		}
		if (shift) {
			isw_shift_poll();
			/* the link is busy while an RX chunk is open: its frame is not in last_t yet */
			uint32_t psw = fovea_irq_save(), t;
			bool open = isw_rx_open(&isw_cap, &t);

			fovea_irq_restore(psw);
			quiet = open ? 0 : have_last ? FOVEA_TIMER_ELAPSED(last_t, now) : FOVEA_TIMER_MASK;
			isw_shift_tick(now, quiet, trg);
		}
	}
}
