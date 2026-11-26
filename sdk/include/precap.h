/*
 * Pre-capture (sdk/docs/precap.md), E-M10 II only: it holds frames of the stock silent sequential H
 * burst, which needs the fully electronic shutter, and the E-PL3 has none.
 * A half press held 300 ms past AF ready starts the burst with an injected full press; the last 6
 * frames are held unrecorded, the oldest dropped. A real full press saves the held frames and every
 * later one of the burst; a half release cancels it without a file. Outside its settings gate the
 * camera is stock. Targets with the precap capability.
 */
#ifndef _FOVEA_PRECAP_H
#define _FOVEA_PRECAP_H

#include <stdbool.h>
#include <fovea.h>
#include "log.h"

enum fovea_precap_state {
	FOVEA_PRECAP_OFF,	/* option off, settings outside the gate or not installed */
	FOVEA_PRECAP_ARMED,	/* a half press will start a pre-capture burst */
	FOVEA_PRECAP_RING,	/* a pre-capture burst holds frames */
	FOVEA_PRECAP_SAVE,	/* the burst was committed: frames are recorded */
	FOVEA_PRECAP_FAILED,	/* a fail-safe tripped: off until disabled and enabled again */
};

/* Module "precap": one line per burst at INFO, refusals and fail-safes at WARN and ERR, the key
   control at DEBUG. */
extern struct fovea_log_module fovea_precap_log;

/* Starts the pre-capture task (CPU0, below the stock HFW and REC tasks); 0 or < 0. Disabled until
   fovea_precap_enable(true). */
int fovea_precap_start(void) FOVEA_CPU0_ONLY("fovea_precap_start");
/* Turns pre-capture on or off; any task. Turning it off clears a tripped fail-safe. */
void fovea_precap_enable(bool on);
/* What the camera does on the next half press, or the burst running; any task. */
enum fovea_precap_state fovea_precap_state(void);
/* Logs the counters. */
void fovea_precap_status(void);

#endif
