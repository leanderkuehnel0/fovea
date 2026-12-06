/*
 * Myset events and the mode dial (sdk/docs/myset.md), for cameras with the myset capability
 * (E-PL3). fovea_myset_install replaces the camera's Myset save, reset and load methods: each runs
 * the stock method in its caller's task and, when it succeeds, queues an event that the plugin
 * task takes with fovea_myset_poll. CPU0 task context, except where noted.
 */
#ifndef _FOVEA_MYSET_H
#define _FOVEA_MYSET_H

#include <stdbool.h>
#include <fovea.h>

#define FOVEA_MYSET_BANKS 4u		/* Myset1..4 are banks 0..3 */

/* Mode dial positions (fovea_mode_dial) */
#define FOVEA_DIAL_P 1u
#define FOVEA_DIAL_A 2u
#define FOVEA_DIAL_S 3u
#define FOVEA_DIAL_M 4u

enum fovea_myset_kind {
	FOVEA_MYSET_SAVE,		/* Reset/Myset -> Myset n -> Set */
	FOVEA_MYSET_CLEAR,		/* ... -> Reset (also a full reset, per bank) */
	FOVEA_MYSET_LOAD,
};

/* What a load does (FOVEA_MYSET_LOAD's cmd) */
enum fovea_myset_cmd {
	FOVEA_MYSET_RECALL,		/* menu Reset -> Myset n, or fovea_myset_load */
	FOVEA_MYSET_SHORTCUT,		/* a button set to Myset n pressed: the camera keeps its state */
	FOVEA_MYSET_RESTORE,		/* ... released: back to that state */
};

struct fovea_myset_event {
	uint8_t kind;			/* enum fovea_myset_kind */
	uint8_t bank;			/* 0..FOVEA_MYSET_BANKS-1 */
	uint8_t cmd;			/* enum fovea_myset_cmd, loads only */
};

#define FOVEA_MYSET_ESLOT (-1)		/* a method word did not hold its stock value: none replaced */
#define FOVEA_MYSET_EBUSY (-2)		/* the camera refuses now: shutter ready or a picture is being
					   taken (a load), the key ring is busy (a dial set) */
#define FOVEA_MYSET_EEMPTY (-3)		/* the Myset holds no settings */
#define FOVEA_MYSET_ECTL (-4)		/* no settings controller of the expected class */
#define FOVEA_MYSET_EFAIL (-5)		/* the stock method returned another error */
#define FOVEA_MYSET_EINVAL (-6)		/* bank out of range */

struct fovea_myset_stats {
	uint32_t calls[3];		/* by enum fovea_myset_kind, every core */
	uint32_t failed, last_fail;	/* stock results other than 0, the last of them */
	uint32_t lost;			/* events dropped: the queue was full */
	uint32_t cpu1;			/* calls on CPU1: passed on, not queued */
	bool installed;
};

/* Replaces the three methods, all or none: 0, FOVEA_MYSET_ESLOT (logged). */
int fovea_myset_install(void) FOVEA_CPU0_ONLY("fovea_myset_install");
/* The oldest queued event; false if none. */
bool fovea_myset_poll(struct fovea_myset_event *e);
/* Loads Myset bank + 1 as the menu does; its event is queued as the menu's would be. 0,
   FOVEA_MYSET_EBUSY, _EEMPTY, _ECTL, _EFAIL or _EINVAL. */
int fovea_myset_load(unsigned int bank) FOVEA_CPU0_ONLY("fovea_myset_load");
/* Myset bank + 1 holds settings. */
bool fovea_myset_registered(unsigned int bank) FOVEA_CPU0_ONLY("fovea_myset_registered");
/* The active bank as the camera records it (0 none, n = Myset n); for logs. */
unsigned int fovea_myset_active(void) FOVEA_CPU0_ONLY("fovea_myset_active");
/* The mode dial position (FOVEA_DIAL_*, or another mode's value). A mode change on the E-PL3
   changes it at once, at every step. Read-only: any CPU0 context. */
unsigned int fovea_mode_dial(void) FOVEA_CPU0_ONLY("fovea_mode_dial");
/* Moves the mode dial to v as a mode step does: the camera's key task takes it over shortly after
   (fovea_mode_dial reads v from then on, not at once). CPU0 task: 0, FOVEA_MYSET_EBUSY (the key
   ring holds a record: try again later) or FOVEA_MYSET_EFAIL. */
int fovea_mode_dial_set(unsigned int v) FOVEA_CPU0_ONLY("fovea_mode_dial_set");
/* The physical dial's position (FOVEA_DIAL_*, or another mode's value), from the dial reader's own
   reading: it does not follow a load or fovea_mode_dial_set. 0 if the reader is not found or the
   dial is between positions. Read-only. */
unsigned int fovea_mode_dial_physical(void) FOVEA_CPU0_ONLY("fovea_mode_dial_physical");
/* A load or fovea_mode_dial_set leaves the camera's dial snapshot on the new mode while the dial
   stays where it is; turning the dial to that mode then posts nothing. This sets the snapshot
   back to the physical reading (the camera keeps its mode), so the next turn is seen. CPU0 task,
   only when the dial has held still: 1 written, 0 nothing to do, FOVEA_MYSET_EBUSY (key ring
   busy). */
int fovea_mode_dial_resync(void) FOVEA_CPU0_ONLY("fovea_mode_dial_resync");
void fovea_myset_get_stats(struct fovea_myset_stats *st);

#endif
