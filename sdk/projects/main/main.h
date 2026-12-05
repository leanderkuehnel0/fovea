/*
 * main: the plugin's shared declarations.
 */
#ifndef _MAIN_H
#define _MAIN_H

#include <stdbool.h>
#include <cfg.h>
#include <hud.h>
#include <log.h>
#include "main_layout.h"

/* A feature: one module with its own state struct, options and log module. */
struct main_feat {
	const char *name;
	struct fovea_log_module *log;	/* level follows main.log.level */
	unsigned int period;		/* ticks between tick calls */
	int (*start)(void);		/* after the HUD is up: adds its elements; 0 ok */
	void (*tick)(void);		/* plugin task, every period * MAIN_TICK_MS */
	void (*stop)(void);		/* hides its elements for good */
	void (*status)(void);		/* logs its counters */
};

#define MAIN_TICK_MS 50
#define MAIN_SLOW 2u			/* ticks: the 100 ms period of the libraries and text blocks */

extern const struct fovea_cfg_group main_grp_hud, main_grp_film, main_grp_sys;
extern const struct main_feat feat_focus;
extern const struct main_feat feat_dof;
extern const struct main_feat feat_fmeter;
extern const struct main_feat feat_batt;
extern const struct main_feat feat_precap;
extern const struct main_feat feat_film;
extern const struct main_feat feat_panel;

/* feat_focus.c, for feat_dof.c */
uint32_t feat_focus_read(void);
int feat_focus_add(struct fovea_hud_elem *e, const char *label,
		   const struct fovea_log_module *log);

/*
 * An Fn action. E-PL3: of the Fn override (main_fn.c, key layer): claim() in the key task decides
 * per GUI state; start() runs in the plugin task at the release of a short press. E-M10 II: of the
 * Button Function entry (main_fnfunc.c): claim() at the press, in the posting task; start() runs in
 * the plugin task. start() returns 0 = busy until step() returns false; step() runs once per tick
 * while busy.
 */
struct main_fn_act {
	const char *name;		/* E-M10 II: the entry's name and help in the stock pickers */
	const char *help;
	struct fovea_log_module *log;	/* level follows main.log.level */
	bool (*claim)(void);
	int (*start)(uint32_t press_us);
	bool (*step)(void);
	void (*status)(void);
};

extern const struct main_fn_act act_shot;
extern const struct main_fn_act act_film;

/* main_fn.c (E-PL3: the Fn override, key capability) or main_fnfunc.c (E-M10 II: the Button
   Function entry, fnfunc and shot capabilities), plugin task */
#define MAIN_FN (FOVEA_HAS_KEY || (FOVEA_HAS_FNFUNC && FOVEA_HAS_SHOT))
#if MAIN_FN
void main_fn_tick(void);
void main_fn_set_level(unsigned int level);
void main_fn_status(void);
#else
static inline void main_fn_tick(void)
{
}

static inline void main_fn_set_level(unsigned int level)
{
	(void)level;
}

static inline void main_fn_status(void)
{
}
#endif

/* main_img_hook.c: the img_exec hook of the R/B swap and peaking; 0 = installed. */
#if FOVEA_HAS_IMG_EXEC
int main_img_hook_install(void);
#endif
/* The "Image" page of the R/B swap and peaking options (main_rbswap.c). */
#if FOVEA_HAS_IMG_EXEC || FOVEA_HAS_WB_BASE
extern const struct fovea_cfg_group main_grp_image;
#endif

/* main_hooks.c: the E-PL3 HUD's cw_updateDisplay hook */
#if FOVEA_HAS_HUD_OVERLAY
int main_hooks_install(void);
void main_hooks_draw_off(void);
#endif

#endif
