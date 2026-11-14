/*
 * Key layer (sdk/docs/key.md): one event handler (event.h, prio FOVEA_KEY_EVENT_PRIO) that turns
 * the key-class APPEVENTs into named keys for key handlers. A handler claims a press (held back,
 * completed as SHORT or LONG, or replayed to the firmware) or observes it. Linked into every plugin;
 * zero bytes unless fovea_key_add/install is called.
 */
#ifndef _FOVEA_KEY_H
#define _FOVEA_KEY_H

#include <stdbool.h>
#include <fovea.h>
#include "body.h"
#include "event.h"
#include "log.h"

/* Named keys; the camera's key map (lib/key_<camera>.c) gives their firmware key codes, 0 for a
   key the body lacks (fovea_key_add and fovea_key_inject refuse it). Dials stay out: the E-PL3's
   rear dial posts no APPEVENT, the E-M10 II's dials post class 0x0203, passed as unknown (key.md 5).
   Numbers are not stable: log them, do not store them. */
enum fovea_key {
	FOVEA_KEY_NONE,
	FOVEA_KEY_OK,
	FOVEA_KEY_UP,
	FOVEA_KEY_DOWN,
	FOVEA_KEY_LEFT,
	FOVEA_KEY_RIGHT,
	FOVEA_KEY_INFO,
	FOVEA_KEY_MENU,
	FOVEA_KEY_PLAY,
	FOVEA_KEY_DEL,
	FOVEA_KEY_FN,		/* Fn (E-M10 II: Fn1) */
	FOVEA_KEY_REC,		/* R (movie) */
	FOVEA_KEY_HALF,	/* shutter half press (Trg1) */
	FOVEA_KEY_FULL,	/* shutter full press (Trg2) */
	FOVEA_KEY_POWER,	/* E-PL3 only, not exercised on the camera */
	FOVEA_KEY_FN2,		/* E-M10 II only */
	FOVEA_KEY_FN3,		/* E-M10 II only */
	FOVEA_KEY_LFN,		/* E-M10 II only: the lens's L-Fn button */
	FOVEA_KEY_MODE_DIAL,	/* VALUE only; every key before it is a button */
	FOVEA_KEY_COUNT,
};
#define FOVEA_KEY_BIT(k) (1u << (k))

enum fovea_key_kind {
	FOVEA_KEY_PRESS,	/* unclaimed press, passed to the firmware */
	FOVEA_KEY_RELEASE,	/* release of an unclaimed (or replayed) press, passed; after a LONG */
	FOVEA_KEY_SHORT,	/* claimed press released before long_us */
	FOVEA_KEY_LONG,	/* claimed press held long_us (not with long_stock) */
	FOVEA_KEY_VALUE,	/* mode dial moved */
};

struct fovea_key_event {
	enum fovea_key key;
	enum fovea_key_kind kind;
	uint32_t held_us;	/* RELEASE/SHORT/LONG: time since the press */
	uint32_t now_us;	/* FOVEA_TIMER_NOW() */
	uint16_t gui;		/* fovea_gui_state(), at the press for SHORT/LONG/RELEASE */
	bool from_tick;		/* delivered by fovea_key_tick (plugin task), not the hook */
};

struct fovea_key_handler {
	const char *name;	/* for the log */
	uint32_t keys;		/* FOVEA_KEY_BIT mask it wants */
	/* At a press (or mode dial value) of a key in `keys`: true = claim it. Hook context, cheap (a
	   GUI state test). NULL = never claim. A claim consumes the events only: stock hold behaviour
	   (playback scroll, menu repeat) follows the physical key and still runs (key.md 3.1). */
	bool (*claim)(enum fovea_key key, uint16_t gui, void *arg);
	void (*on)(const struct fovea_key_event *ev, void *arg);	/* handler rules (key.md 4) */
	void *arg;
	uint32_t long_us;	/* 0 = FOVEA_KEY_LONG_US; < FOVEA_KEY_LONG_MAX */
	/* A long hold replays the press to the firmware instead of LONG: with fovea_key_tick at
	   long_us while the key is held (the firmware sees a held key, long_us late), else at the
	   release, back to back with it (one late press: a hold or long-press stock function of the
	   key cannot run). Wrong for arrows in menus and playback (key.md 3.1). */
	bool long_stock;
	volatile bool enabled;	/* false: no new claims or deliveries; a held key still completes */
	struct {
		struct fovea_key_handler *next;
		volatile uint8_t state;		/* key.c */
		enum fovea_key held;
		uint32_t press_us, param, flag;	/* the held press */
		uint16_t gui;
		uint32_t rel_param, rel_flag, rel_us;	/* a release handed to the tick */
		uint32_t shorts, longs, replays;
		uint32_t busy;	/* presses of another key while one was held */
	} private;		/* SDK-owned */
};

#define FOVEA_KEY_LONG_US 800000u
#define FOVEA_KEY_LONG_MAX (1u << 29)
#define FOVEA_KEY_EVENT_PRIO 128u
#define FOVEA_KEY_EBUSY (-1)	/* handler already registered */
#define FOVEA_KEY_EARG (-2)	/* no on, keys empty or not on this body, long_us too large, bad key */

struct fovea_key_stats {
	uint32_t presses, releases, values;	/* key-class events in the table (values: mode dial) */
	uint32_t claimed;			/* presses and mode dial values a handler claimed */
	uint32_t unknown;			/* key-class events not in the table, passed */
	uint32_t last_unknown;			/* that event word */
	uint32_t ticks_long;			/* LONGs and replays decided by fovea_key_tick */
};

/* Module "key": errors at ERR; claim, short, long, replay and busy at DEBUG (fovea_log_dbg). */
extern struct fovea_log_module fovea_key_log;

/* Appends h (registration order decides between claims). Any CPU0 context, before or after install;
   h is static storage and stays registered for the boot. 0 or FOVEA_KEY_E*. */
int fovea_key_add(struct fovea_key_handler *h) FOVEA_CPU0_ONLY("fovea_key_add");
/* Registers the key layer's event handler and installs the event layer. CPU0 task, not a handler;
   idempotent. 0 or FOVEA_EVENT_E*. */
int fovea_key_install(void) FOVEA_CPU0_ONLY("fovea_key_install");
/* Optional, plugin task, every ~50 ms: LONG (or the long_stock replay) at long_us while held. */
void fovea_key_tick(void) FOVEA_CPU0_ONLY("fovea_key_tick");
void fovea_key_get_stats(struct fovea_key_stats *st);

/* Press+release of k through the stock entry: the firmware acts, ui_key_get_state does not see it.
   CPU0 task or handler. 0 or FOVEA_KEY_EARG (NONE, the mode dial, a key the body lacks). */
int fovea_key_inject(enum fovea_key k) FOVEA_CPU0_ONLY("fovea_key_inject");

#endif
