/*
 * Plugin configuration (sdk/docs/config.md). Modules declare options at file scope; the library
 * loads them from C:\FOVEA.CF0/CF1 at init and its saver task writes them back 2 s after the last
 * change. Linked into every plugin. CPU0 task context only, except
 * reading a value, which is a plain load from any context.
 */
#ifndef _FOVEA_CFG_H
#define _FOVEA_CFG_H

#include <stdbool.h>
#include <fovea.h>

enum fovea_cfg_type {
	FOVEA_CFG_BOOL,
	FOVEA_CFG_INT,
	FOVEA_CFG_ENUM,
};

/* A group of rows on the settings page. label: ASCII, at most 15 characters. */
struct fovea_cfg_group {
	const char *label;
	uint8_t order;
	bool page;			/* shown as one row that opens a page of its own (ui.md) */
	bool global;			/* its options are in no profile (profiles below) */
};

struct fovea_cfg_opt;
/* Called after the store, with the previous value. CPU0 task context (the caller of set, or the
   saver task when the file is loaded late). */
typedef void (*fovea_cfg_change_fn)(const struct fovea_cfg_opt *o, int32_t old);

struct fovea_cfg_opt {
	const char *name;		/* "main.dof.show": the identity in the file, never renamed */
	const char *label;		/* ASCII, camera font, at most 15 characters */
	const struct fovea_cfg_group *group;
	int32_t *value;			/* the live value, a plain global of the module */
	int32_t def, min, max, step;	/* BOOL: 0..1; ENUM: 0..count-1 */
	const char *const *names;	/* ENUM: one name per value, stored by name */
	const char *const *texts;	/* ENUM, optional: what the settings page shows per value
					   (spaces allowed, at most 14 characters); else names */
	fovea_cfg_change_fn on_change;	/* optional */
	uint8_t type;			/* enum fovea_cfg_type */
};

#define FOVEA_CFG_NAME_MAX 23u
#define FOVEA_CFG_LABEL_MAX 15u
#define FOVEA_CFG_OPTS_MAX 128u
#define FOVEA_CFG_BUF 4096u		/* file text, the largest file read or written */
#define FOVEA_CFG_RAW 1024u		/* lines carried verbatim (unknown names, invalid values) */
#define FOVEA_CFG_SAVE_MS 2000u	/* the saver writes this long after the last change */

#define FOVEA_CFG_PROFILES 4u		/* profile n is written as lines "p<n+1>:name=value" */
#define FOVEA_CFG_PROFILE_OPTS 20u	/* profiled options; later ones stay global (logged) */

#define FOVEA_CFG_SLOT0 "C:\\FOVEA.CF0"
#define FOVEA_CFG_SLOT1 "C:\\FOVEA.CF1"
#define FOVEA_CFG_IMPORT "C:\\FOVEA.CFG"

#define __FOVEA_CFG_SECTION __attribute__((section(".fovea_cfg"), used, aligned(4), no_reorder))
#define __FOVEA_CFG_COUNT(a) (sizeof(a) / sizeof((a)[0]))

/*
 * Declarations, file scope. `sym` becomes `int32_t sym` (the value) and `fovea_cfg_<sym>` (the
 * descriptor, in .fovea_cfg). Trailing arguments are extra designated initializers, e.g.
 * `.on_change = fn`, or `.page = true` for a group.
 */
#define FOVEA_CFG_GROUP(sym, lbl, ord, ...)						\
	const struct fovea_cfg_group sym = { .label = (lbl), .order = (ord) __VA_OPT__(, )	\
					     __VA_ARGS__ }

#define __FOVEA_CFG_OPT(sym, nm, lbl, grp, typ, d, lo, hi, st, ...)			\
	int32_t sym = (d);								\
	const struct fovea_cfg_opt fovea_cfg_##sym __FOVEA_CFG_SECTION = {		\
		.name = (nm), .label = (lbl), .group = (grp), .value = &sym, .def = (d),	\
		.min = (lo), .max = (hi), .step = (st), .type = (typ) __VA_OPT__(, )	\
		__VA_ARGS__ }

#define FOVEA_CFG_BOOL(sym, name, label, group, def, ...) \
	__FOVEA_CFG_OPT(sym, name, label, group, FOVEA_CFG_BOOL, def, 0, 1, 1, __VA_ARGS__)
#define FOVEA_CFG_INT(sym, name, label, group, def, min, max, step, ...) \
	__FOVEA_CFG_OPT(sym, name, label, group, FOVEA_CFG_INT, def, min, max, step, __VA_ARGS__)
/* names: a `static const char *const x[]` array, one name per value (no spaces, no '='). Add
   `.texts = y` (same count) to show other words on the settings page. */
#define FOVEA_CFG_ENUM(sym, name, label, group, def, nms, ...)				\
	__FOVEA_CFG_OPT(sym, name, label, group, FOVEA_CFG_ENUM, def, 0,		\
			 (int32_t)__FOVEA_CFG_COUNT(nms) - 1, 1, .names = (nms) __VA_OPT__(, ) \
			 __VA_ARGS__)
/* The same with the first n names of nms (an array or a pointer): for a table whose size is not
   its count, such as one a built image is patched with (main_film_bank.h). */
#define FOVEA_CFG_ENUM_N(sym, name, label, group, def, nms, n, ...)			\
	__FOVEA_CFG_OPT(sym, name, label, group, FOVEA_CFG_ENUM, def, 0, (int32_t)(n) - 1, 1,	\
			 .names = (nms) __VA_OPT__(, ) __VA_ARGS__)

#define FOVEA_CFG_ENOFILE	(-1)	/* no valid file: defaults (not an error) */
#define FOVEA_CFG_ENOCARD	(-2)	/* card gate closed: nothing touched, retried later */
#define FOVEA_CFG_EINVAL	(-3)	/* value out of range, or a bad option */
#define FOVEA_CFG_EIO		(-4)	/* remove, open, write or close failed (logged) */
#define FOVEA_CFG_ENOSPC	(-5)	/* the text or the carried lines do not fit: nothing written */
#define FOVEA_CFG_EDECL	(-6)	/* bad declarations (logged): nothing is loaded or saved */
#define FOVEA_CFG_ECONTEXT	(-7)	/* called on CPU1 */
#define FOVEA_CFG_EBUSY	(-8)	/* another save runs, or init was already done */
#define FOVEA_CFG_ETASK	(-9)	/* the saver task could not be created */
#define FOVEA_CFG_ENOENT	(-10)	/* the profile holds no value */

/*
 * Checks the declarations, loads the newer valid slot and applies it, then applies and schedules
 * the deletion of C:\FOVEA.CFG. Values that change call on_change. CPU0 task, once, before hooks
 * that read options are installed. 0, FOVEA_CFG_ENOFILE, FOVEA_CFG_ENOCARD (defaults now, the
 * saver task loads at the first open gate; options set before that keep their value), or <0.
 */
int fovea_cfg_init(void);
/* Creates the saver task "FYKCFG" (priority FOVEA_LIB_TASK_PRIO: E-PL3 12, E-M10 II 55; 4 KiB stack). */
int fovea_cfg_task_start(void);
/*
 * Validates (range, enum index), stores, marks dirty and calls on_change if the value changed.
 * 0, FOVEA_CFG_EINVAL or FOVEA_CFG_ECONTEXT. CPU0 task context only: never from CPU1 (refused
 * and logged) nor from a hook (not detectable: hooks run in other tasks or interrupts).
 */
int fovea_cfg_set(const struct fovea_cfg_opt *o, int32_t v);
/* Writes now if dirty: 0 or <0 (FOVEA_CFG_ENOCARD, _EIO, _ENOSPC, _EBUSY, _EDECL). */
int fovea_cfg_save(void);
bool fovea_cfg_dirty(void);

/*
 * Profiles (config.md 3): FOVEA_CFG_PROFILES saved copies of the profiled options, the options
 * in a group that is not global (the first FOVEA_CFG_PROFILE_OPTS of them). Stored in the same
 * file. CPU0 task context only, as fovea_cfg_set (FOVEA_CFG_ECONTEXT on CPU1).
 */
bool fovea_cfg_profiled(const struct fovea_cfg_opt *o);
/* Copies the profiled options' values into profile n (0-based) and marks the config dirty:
   0, FOVEA_CFG_EINVAL (n) or FOVEA_CFG_ECONTEXT. */
int fovea_cfg_profile_store(unsigned int n);
/* Sets each option profile n holds with fovea_cfg_set (on_change runs here): the number of
   values it holds, FOVEA_CFG_ENOENT if none, FOVEA_CFG_EINVAL (n) or FOVEA_CFG_ECONTEXT. */
int fovea_cfg_profile_recall(unsigned int n);
/* Empties profile n and marks the config dirty: 0, FOVEA_CFG_EINVAL or FOVEA_CFG_ECONTEXT. */
int fovea_cfg_profile_clear(unsigned int n);
/* Profile n holds at least one value. */
bool fovea_cfg_profile_has(unsigned int n);

/* Iteration in link order. */
extern const struct fovea_cfg_opt fovea_cfg_start[], fovea_cfg_end[];
#define fovea_cfg_for_each(o) for ((o) = fovea_cfg_start; (o) < fovea_cfg_end; (o)++)

enum fovea_cfg_slot_state {
	FOVEA_CFG_SLOT_MISSING,	/* no file */
	FOVEA_CFG_SLOT_VALID,
	FOVEA_CFG_SLOT_TOO_LONG,	/* FOVEA_CFG_BUF bytes or more */
	FOVEA_CFG_SLOT_BAD_HEADER,
	FOVEA_CFG_SLOT_BAD_CRC,	/* no CRC line at the end, or a wrong CRC: torn or edited */
	FOVEA_CFG_SLOT_UNREADABLE,	/* opened, but rpc_fread failed */
};

struct fovea_cfg_stats {
	int32_t slot;			/* slot of the current file, -1 if none */
	uint32_t seq;			/* its sequence number */
	uint8_t slot_state[2];		/* enum fovea_cfg_slot_state, at the last load */
	uint32_t slot_seq[2];
	uint32_t applied;		/* lines applied at the last load (slot and import), profile
					   lines included */
	uint32_t invalid;		/* known names with a bad value: default used, line carried */
	uint32_t unknown;		/* unknown names: carried */
	uint32_t duplicates;		/* names seen again in the same file: the last wins */
	uint32_t malformed;		/* lines without '=' or with an empty name: dropped */
	uint32_t raw_bytes;		/* carried text */
	bool raw_overflow;		/* carried lines did not fit FOVEA_CFG_RAW: saving refused */
	bool imported;			/* C:\FOVEA.CFG was applied */
	bool import_pending;		/* ... and is not deleted yet */
	uint32_t saves;			/* completed saves */
	uint32_t save_fail;
	int32_t last_remove;		/* rpc_fremove result of the last save */
	uint32_t last_bytes;		/* bytes of the last completed save */
	uint32_t gate_holds;		/* saves or loads held by a closed card gate */
	uint8_t profiles;		/* bit n: profile n holds values */
};

void fovea_cfg_get_stats(struct fovea_cfg_stats *out);

#endif /* _FOVEA_CFG_H */
