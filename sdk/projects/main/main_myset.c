/*
 * main: MySet (capability myset, E-PL3; sdk/docs/myset.md).
 *
 * Profiles: fovea's settings follow the camera's Mysets. The myset library queues every
 * successful Myset save, reset and load; this module turns them into cfg profile n (cfg.h) for
 * Myset n + 1: store, clear, recall. A button set to Myset n loads it while held (SHORTCUT) and
 * goes back at the release (RESTORE): the press keeps a RAM copy of the profiled options that the
 * release sets back.
 *
 * Remap: a mode dial position P/A/S/M can stand for a Myset. Turning the dial shows the mode
 * display (GUI 02:1D) until about 1 s after the dial stops; the camera refuses a Myset load once
 * that display has gone (shutter ready), but not while it shows. So when the dial has rested
 * MYSET_SETTLE_US on a mapped position, the plugin task loads the Myset, then sets its mode option
 * if it has one. The position is the physical dial's (fovea_mode_dial_physical), which neither
 * moves; the camera's own dial value follows them, and once the dial has held still MYSET_SYNC_US
 * the camera's dial snapshot is set back to the physical position, so that turning the dial to
 * the mode a Myset set is seen by the camera too (it shows the display: the next load works).
 * Without the physical reading (the dial reader not found) there is no remap. The profile follows
 * through the load's queued event.
 */
#include "main.h"
#include "main_myset.h"
#include <body.h>
#include <myset.h>

#define MYSET_SETTLE_US 500000u	/* the mode display goes ~1 s after the last step */
#define MYSET_SYNC_US 1000000u		/* the dial held still this long: resync the camera's */

struct myset_state {
	bool stash_ok;
	int32_t stash[FOVEA_CFG_PROFILE_OPTS];
	bool dial_known;
	uint8_t pending;		/* the Myset (1..4) the resting dial stands for, 0 none */
	uint16_t dial;
	uint32_t dial_at;
	uint32_t loads, load_fail;
};

static struct myset_state ms;

static FOVEA_LOG_MODULE(myset_log, "myset", FOVEA_LOG_INFO);

static const char *const myset_names[] = { "off", "myset1", "myset2", "myset3", "myset4" };
static const char *const myset_texts[] = { "Normal", "MySet1", "MySet2", "MySet3", "MySet4" };
static const char *const myset_mode_names[] = { "saved", "p", "a", "s", "m" };
static const char *const myset_mode_texts[] = { "Saved", "P", "A", "S", "M" };
static const char *const myset_kinds[] = { "save", "clear", "load" };

/* Its own page; global: a profile recall must not change what the positions recall. */
static FOVEA_CFG_GROUP(main_grp_myset, "MySet", 7, .page = true, .global = true);
FOVEA_CFG_BOOL(main_myset_follow, "main.myset.follow", "Follow MySet", &main_grp_myset, 1);
FOVEA_CFG_ENUM(main_myset_p, "main.myset.p", "Mode P", &main_grp_myset, 0, myset_names,
		.texts = myset_texts);
FOVEA_CFG_ENUM(main_myset_a, "main.myset.a", "Mode A", &main_grp_myset, 0, myset_names,
		.texts = myset_texts);
FOVEA_CFG_ENUM(main_myset_s, "main.myset.s", "Mode S", &main_grp_myset, 0, myset_names,
		.texts = myset_texts);
FOVEA_CFG_ENUM(main_myset_m, "main.myset.m", "Mode M", &main_grp_myset, 0, myset_names,
		.texts = myset_texts);
/* The mode a Myset loaded from a position shoots in; Saved: the mode it was saved in. Values
   1..4 are FOVEA_DIAL_P..FOVEA_DIAL_M. */
FOVEA_CFG_ENUM(main_myset_mode1, "main.myset.mode1", "MySet1 mode", &main_grp_myset, 0,
		myset_mode_names, .texts = myset_mode_texts);
FOVEA_CFG_ENUM(main_myset_mode2, "main.myset.mode2", "MySet2 mode", &main_grp_myset, 0,
		myset_mode_names, .texts = myset_mode_texts);
FOVEA_CFG_ENUM(main_myset_mode3, "main.myset.mode3", "MySet3 mode", &main_grp_myset, 0,
		myset_mode_names, .texts = myset_mode_texts);
FOVEA_CFG_ENUM(main_myset_mode4, "main.myset.mode4", "MySet4 mode", &main_grp_myset, 0,
		myset_mode_names, .texts = myset_mode_texts);

/* FOVEA_DIAL_P..FOVEA_DIAL_M are 1..4 */
static int32_t *const myset_pos[4] = { &main_myset_p, &main_myset_a, &main_myset_s,
				       &main_myset_m };
static int32_t *const myset_mode[4] = { &main_myset_mode1, &main_myset_mode2,
					&main_myset_mode3, &main_myset_mode4 };

/* --- profiles --- */

/* A Myset button pressed: the profiled options as they are, for its release. */
static void myset_stash(void)
{
	const struct fovea_cfg_opt *o;
	unsigned int i = 0;

	fovea_cfg_for_each(o)
		if (fovea_cfg_profiled(o))
			ms.stash[i++] = *o->value;
	ms.stash_ok = true;
}

static int myset_unstash(void)
{
	const struct fovea_cfg_opt *o;
	unsigned int i = 0;

	if (!ms.stash_ok)
		return FOVEA_CFG_ENOENT;
	fovea_cfg_for_each(o)
		if (fovea_cfg_profiled(o))
			fovea_cfg_set(o, ms.stash[i++]);
	ms.stash_ok = false;
	return 0;
}

static void myset_apply(const struct fovea_myset_event *e)
{
	unsigned int n = e->bank;
	int r;

	if (!main_myset_follow) {
		fovea_log_info(&myset_log, "%s MySet%u cmd %u: not followed", myset_kinds[e->kind],
				n + 1, e->cmd);
		return;
	}
	if (e->kind == FOVEA_MYSET_SAVE) {
		r = fovea_cfg_profile_store(n);
	} else if (e->kind == FOVEA_MYSET_CLEAR) {
		r = fovea_cfg_profile_clear(n);
	} else if (e->cmd == FOVEA_MYSET_RESTORE) {
		r = myset_unstash();
	} else {
		if (e->cmd == FOVEA_MYSET_SHORTCUT)
			myset_stash();
		r = fovea_cfg_profile_recall(n);
	}
	fovea_log_info(&myset_log, "%s MySet%u cmd %u: %d", myset_kinds[e->kind], n + 1, e->cmd,
			r);
}

/* --- remap --- */

/* The Myset (1..4) the dial's position stands for, 0 none. */
static unsigned int myset_mapped(unsigned int d)
{
	return d >= FOVEA_DIAL_P && d <= FOVEA_DIAL_M ? (unsigned int)*myset_pos[d - 1] : 0;
}

/* The dial rested on Myset m's position: load it, then its mode. */
static void myset_load(unsigned int m)
{
	unsigned int mode = (unsigned int)*myset_mode[m - 1], d = ms.dial;
	uint16_t gui = fovea_gui_state();
	int r = fovea_myset_load(m - 1), rm = 0;
	unsigned int cam = fovea_mode_dial();

	if (!r && mode && cam != mode)
		rm = fovea_mode_dial_set(mode);
	if (r)
		ms.load_fail++;
	else
		ms.loads++;
	fovea_log_info(&myset_log, "dial %u: MySet%u load %d, gui %04x", d, m, r, gui);
	fovea_log_info(&myset_log, "  mode %u %d, camera dial %u", mode, rm, cam);
}

static void myset_dial_tick(void)
{
	uint32_t now = FOVEA_TIMER_NOW();
	uint16_t d = (uint16_t)fovea_mode_dial_physical();

	if (!d)
		return;		/* no dial reader, or between positions */
	if (!ms.dial_known || d != ms.dial) {
		if (ms.dial_known)
			fovea_log_info(&myset_log, "dial %u -> %u (camera %u), gui %04x", ms.dial, d,
					fovea_mode_dial(), fovea_gui_state());
		ms.pending = ms.dial_known ? (uint8_t)myset_mapped(d) : 0;
		ms.dial_known = true;
		ms.dial = d;
		ms.dial_at = now;
	}
	if (ms.pending && FOVEA_TIMER_ELAPSED(ms.dial_at, now) >= MYSET_SETTLE_US) {
		unsigned int m = ms.pending;

		ms.pending = 0;
		myset_load(m);
	} else if (!ms.pending && FOVEA_TIMER_ELAPSED(ms.dial_at, now) >= MYSET_SYNC_US &&
		   fovea_mode_dial_resync() == 1) {
		fovea_log_info(&myset_log, "dial %u: resync (camera %u)", d, fovea_mode_dial());
	}
}

/* --- plugin interface --- */

void main_myset_start(void)
{
	int r = fovea_myset_install();
	unsigned int phys = fovea_mode_dial_physical();

	if (r)
		fovea_log_err(&myset_log, "install %d: MySets NOT followed", r);
	fovea_log_info(&myset_log, "dial %u (0: no remap), camera %u", phys, fovea_mode_dial());
}

void main_myset_tick(void)
{
	struct fovea_myset_event e;

	while (fovea_myset_poll(&e))
		myset_apply(&e);
	myset_dial_tick();
}

void main_myset_set_level(unsigned int level)
{
	fovea_log_set_level(&myset_log, level);
}

void main_myset_status(void)
{
	struct fovea_myset_stats s;
	struct fovea_cfg_stats c;

	fovea_myset_get_stats(&s);
	fovea_cfg_get_stats(&c);
	fovea_log_info(&myset_log, "installed %d: save %u clear %u load %u", s.installed,
			s.calls[FOVEA_MYSET_SAVE], s.calls[FOVEA_MYSET_CLEAR],
			s.calls[FOVEA_MYSET_LOAD]);
	fovea_log_info(&myset_log, "  failed %u (last %08x) lost %u cpu1 %u", s.failed,
			s.last_fail, s.lost, s.cpu1);
	fovea_log_info(&myset_log, "  profiles %x, dial %u, remap loads %u fail %u", c.profiles,
			ms.dial, ms.loads, ms.load_fail);
}
