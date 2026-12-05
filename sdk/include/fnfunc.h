/*
 * Button functions (sdk/docs/fnfunc.md): one plugin function as a native entry of the camera's
 * Button Function pickers (Fn1, Fn2, Fn3, REC, L-Fn), with a press callback. Built for bodies with
 * the fnfunc capability; zero bytes unless fovea_fnfunc_install is called.
 */
#ifndef _FOVEA_FNFUNC_H
#define _FOVEA_FNFUNC_H

#include <stdbool.h>
#include <fovea.h>
#include "log.h"

#define FOVEA_FNFUNC_TEXT_MAX 32u	/* characters of a name or help text */

enum fovea_fnfunc_button {
	FOVEA_FNFUNC_FN1,
	FOVEA_FNFUNC_FN2,
	FOVEA_FNFUNC_FN3,
	FOVEA_FNFUNC_REC,
	FOVEA_FNFUNC_LFN,	/* the lens's L-Fn button */
	FOVEA_FNFUNC_BUTTONS,
};

struct fovea_fnfunc {
	const char *name;	/* picker entry and row value cell; ASCII, <= FOVEA_FNFUNC_TEXT_MAX */
	const char *help;	/* the picker's help line; ASCII, <= FOVEA_FNFUNC_TEXT_MAX */
	/* A press of a button that holds the function. Event hook context (event.md 4): cheap, no
	   blocking calls; hand the work to the plugin task. The press reaches the firmware too, which
	   treats the function like Off. */
	void (*press)(enum fovea_fnfunc_button b, void *arg);
	void *arg;
};

#define FOVEA_FNFUNC_EAGAIN (-1)	/* sections not loaded or not in live view: call again later */
#define FOVEA_FNFUNC_ESTOCK (-2)	/* a stock word differs from v1.4: nothing (left) written */
#define FOVEA_FNFUNC_EARG (-3)		/* no press, a text missing or too long */
#define FOVEA_FNFUNC_EBUSY (-4)	/* already installed */

/* Module "fnfunc": errors, install and the listener install. */
extern struct fovea_log_module fovea_fnfunc_log;

/* Adds f to the five pickers for the boot (f is static storage). Plugin task; retry on EAGAIN, and
   on ESTOCK for a few seconds after the boot (the record hash is built by the boot). 0 or
   FOVEA_FNFUNC_E*. */
int fovea_fnfunc_install(const struct fovea_fnfunc *f) FOVEA_CPU0_ONLY("fovea_fnfunc_install");
/* Plugin task, every ~100 ms: once installed and a button holds the function, installs the event
   layer, and so the press callback. 0, or the event layer's error (logged; not tried again). */
int fovea_fnfunc_tick(void) FOVEA_CPU0_ONLY("fovea_fnfunc_tick");

#endif
