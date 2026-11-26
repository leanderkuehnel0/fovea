/*
 * Screenshot (sdk/docs/shot.md): what the panel shows, the live view and the GUI's OSD layers, to
 * C:\SHOTnnnn.PPM (FOVEA_DISP_SQUARE_W x FOVEA_DISP_H, 16:9). fovea_shot_start takes the
 * snapshot into a lent RECFILE block run; each fovea_shot_step composes and writes a strip of 24
 * rows, so the calling task keeps working during the ~3 s write. Bodies with the shot capability
 * (body.h).
 */
#ifndef _FOVEA_SHOT_H
#define _FOVEA_SHOT_H

#include <stdbool.h>
#include <fovea.h>
#include "body.h"
#include "log.h"

/* Module "shot": the written file at INFO, refusals at WARN, errors at ERR, copy details at
   DEBUG. */
extern struct fovea_log_module fovea_shot_log;

/* CPU0 task, in live view: snapshot, file open and header (up to ~0.3 s). true = busy: call
   fovea_shot_step until it returns false; false = no screenshot (logged). */
bool fovea_shot_start(void) FOVEA_CPU0_ONLY("fovea_shot_start");
/* The same task, every ~50 ms while busy: one strip; false once the file is done or failed. */
bool fovea_shot_step(void) FOVEA_CPU0_ONLY("fovea_shot_step");
/* Logs the counters: shots, failed, torn copies, shots without live view. */
void fovea_shot_status(void);

#endif
