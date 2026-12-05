/*
 * main: the polished daily-use plugin. Starts logging, configuration and the HUD library (E-PL3:
 * with the hook of main_hooks.c), installs the settings (sdk/lib/ui_core_*.c: E-PL3 a page, E-M10 II
 * a native tab, before the first MENU) and runs every feature's tick, the Fn action (E-PL3: the Fn
 * override, main_fn.c; E-M10 II: the Button Function entry, main_fnfunc.c), the colour look's task
 * side (main_rbswap*.c) and the E-M10 II's image-processing hooks (main_imgpro.c) from one task
 * loop; peaking (main_peak.c) has a task of its own. Log: C:\FOVEA.LOG; options:
 * C:\FOVEA.CF0/CF1. A target without the hud capability gets no HUD (MAIN_HUD), one without the
 * key or fnfunc capability no Fn action.
 */
#include "main.h"
#include "main_curve.h"
#include "main_exif.h"
#include "main_fdump.h"
#include "main_film.h"
#include "main_grain.h"
#include "main_halation.h"
#include "main_imgpro.h"
#include "main_trace.h"
#include "main_panel.h"
#include "main_peak.h"
#include "main_rbswap.h"
#include "main_rgb.h"
#if FOVEA_HAS_AFC
#include <afc.h>
#endif
#include <body.h>
#include <ui.h>
#ifdef FOVEA_HAS_DEVMON
#include <devmon.h>
#endif

#define MAIN_GUI_WAIT_TICKS (60000u / MAIN_TICK_MS)	/* for the GUI and its language font */
#define MAIN_HUD_SEEN 8u			/* E-M10 II: values main_log_hud watches */
#define MAIN_UI_STOCK_TRIES 5u			/* ui install retries after a stock mismatch */
#define MAIN_UI_STOCK_TICKS (1000u / MAIN_TICK_MS)
/* E-M10 II: the settings tab must be in before the first MENU, so it comes before the HUD. */
#if FOVEA_TARGET_EM10II
#define MAIN_UI_FIRST 1
#else
#define MAIN_UI_FIRST 0
#endif
#define MAIN_STATUS_FIRST (3000u / MAIN_TICK_MS)
#define MAIN_STATUS_TICKS (30000u / MAIN_TICK_MS)

/* Each feature in order, those of the target's capabilities (plugin.toml); NULL-terminated, as a
   target may have none. */
static const struct main_feat *const main_feats[] = {
#if FOVEA_HAS_LENS
	&feat_focus,
	&feat_dof,
#endif
#if FOVEA_HAS_AFC
	&feat_fmeter,
#endif
#if FOVEA_HAS_BATT
	&feat_batt,
#endif
#if FOVEA_HAS_PRECAP
	&feat_precap,
#endif
#if (FOVEA_HAS_IMG_EXEC && FOVEA_TARGET_EPL3) || (FOVEA_HAS_IMGPRO && MAIN_HUD)
	&feat_film,
#endif
#if MAIN_PANEL
	&feat_panel,
#endif
	NULL,
};


struct main_state {
	uint32_t ticks;
	uint32_t pool_peak;		/* firmware 16 KiB pool peak last seen */
	uint16_t gui;			/* super << 8 | state last logged */
	int32_t hud_seen[MAIN_HUD_SEEN];	/* E-M10 II: main_log_hud's values last logged */
	bool drawing;			/* HUD up; E-PL3: hook installed, no CPU1 call seen */
	bool started[sizeof(main_feats) / sizeof(main_feats[0])];
};

static struct main_state main_st = { .gui = 0xFFFF };

static FOVEA_LOG_MODULE(main_log, "main", FOVEA_LOG_INFO);

static const char *const main_log_names[] = { "err", "warn", "info", "debug" };
static const char *const main_log_texts[] = { "Errors", "Warnings", "Info", "Debug" };

static void main_log_apply(const struct fovea_cfg_opt *o, int32_t old);

/*
 * Settings page order (groups by order, each group's rows in link order): Film 1 (main_film.c),
 * Buttons 2 (main_fn.c), Image 3 (main_rbswap.c), HUD 4, Shooting 5 (feat_precap.c), System 9:
 * the everyday rows first, diagnostics last.
 */
FOVEA_CFG_GROUP(main_grp_hud, "HUD", 4);
FOVEA_CFG_GROUP(main_grp_sys, "System", 9);
FOVEA_CFG_ENUM(main_log_level, "main.log.level", "Log level", &main_grp_sys, 2, main_log_names,
		.texts = main_log_texts, .on_change = main_log_apply);

static void main_log_apply(const struct fovea_cfg_opt *o, int32_t old)
{
	unsigned int level = FOVEA_LOG_ERROR + (unsigned int)main_log_level;

	fovea_log_set_level(&main_log, level);
	fovea_log_set_level(&fovea_ui_log, level);
#if FOVEA_HAS_AFC
	fovea_log_set_level(&fovea_afc_log, level);
#endif
	for (unsigned int i = 0; main_feats[i]; i++)
		fovea_log_set_level(main_feats[i]->log, level);
	main_fn_set_level(level);
	main_rbswap_set_level(level);
#if MAIN_FILM
	main_film_set_level(level);
#endif
#if !MAIN_GRAIN_EM10II
	main_grain_set_level(level);	/* E-M10 II: through main_imgpro_set_level */
#endif
	main_halation_set_level(level);
	main_peak_set_level(level);
	main_imgpro_set_level(level);
	if (o)
		fovea_log_info(&main_log, "log level %s (was %s)", main_log_names[main_log_level],
				main_log_names[old]);
}

static void main_sleep(void)
{
	fovea_task_sleep(MAIN_TICK_MS);
	main_st.ticks++;
}

static void main_start_cfg(void)
{
	struct fovea_cfg_stats st;
	int r = fovea_cfg_init();

	fovea_cfg_get_stats(&st);
	fovea_log_info(&main_log, "cfg init %d: slot %d seq %u, import %u", r, st.slot, st.seq,
			st.imported);
	if (st.invalid || st.unknown)
		fovea_log_warn(&main_log, "cfg carried: invalid %u, unknown %u", st.invalid,
				st.unknown);
	main_log_apply(NULL, 0);
	fovea_log_info(&main_log, "log level %s, saver task %d", main_log_names[main_log_level],
			fovea_cfg_task_start());
#ifdef FOVEA_HAS_DEVMON
	/* a build with the dev monitor (`fovea plugin build --with devmon`) */
	fovea_log_info(&main_log, "dev monitor task %d", fovea_devmon_start());
#endif
}

#if MAIN_HUD
/* Waits for live view or playback with a loaded language font. */
static bool main_wait_gui(void)
{
	for (unsigned int i = 0; i < MAIN_GUI_WAIT_TICKS; i++) {
		if ((fovea_gui_live_view() || fovea_gui_playback()) && fovea_hud_font())
			return true;
		main_sleep();
	}
	return false;
}

#if FOVEA_HAS_HUD_OVERLAY
/* Layer-1 buffers and the hook. */
static bool main_start_overlay(void)
{
	struct fovea_hud_buf buf[2] = { 0 };
	int r = fovea_hud_init(MAIN_LAYOUT_STATES, buf);

	for (unsigned int b = 0; b < 2; b++)
		fovea_log_info(&main_log, "L1b%u handle %08x plane %x pData %08x", b, buf[b].handle,
				buf[b].plane, buf[b].pdata);
	if (r) {
		fovea_log_err(&main_log, "hud init %d: no HUD", r);
		return false;
	}
	r = main_hooks_install();
	fovea_log_info(&main_log, "hook cw_updateDisplay install %d", r);
	if (r) {
		fovea_log_err(&main_log, "no hook: no HUD (nothing patched)");
		return false;
	}
	return true;
}
#endif

/* GUI, HUD library (E-PL3: and hook): true if the features may draw. E-M10 II: the elements get
   their widgets at the next build of the info panel, which follows this at boot. */
static bool main_start_hud(void)
{
	if (!main_wait_gui()) {
		fovea_log_err(&main_log, "no GUI after %u ticks (gui %04x, font %u): no HUD",
			       main_st.ticks, fovea_gui_state(), fovea_hud_font());
		return false;
	}
	fovea_log_info(&main_log, "GUI after %u ticks, font id %u", main_st.ticks,
			fovea_hud_font());
#if FOVEA_HAS_HUD_OVERLAY
	return main_start_overlay();
#else
	int r = fovea_hud_init(MAIN_LAYOUT_STATES);

	if (r) {
		fovea_log_err(&main_log, "hud init %d: no HUD (no slot replaced)", r);
		return false;
	}
	fovea_log_info(&main_log, "hud init 0 (widget slots)");
	return true;
#endif
}
#endif

#if FOVEA_HAS_IMG_EXEC
/* The img_exec hook carries the R/B swap and peaking. */
static void main_start_img(void)
{
	int r = main_img_hook_install();

	if (r) {
		fovea_log_err(&main_log, "hook img_exec install %d: no R/B swap, no peaking", r);
		return;
	}
	fovea_log_info(&main_log, "hook img_exec installed");
	main_rbswap_start();
	main_grain_start();
	main_halation_start();
	main_peak_start();
	main_curve_start();
}
#endif

/* Settings page from a Custom menu row (sdk/docs/ui.md); does not need the HUD. */
static void main_start_ui(void)
{
	unsigned int i, tries = 0, stock = 0;
	int r;

	for (i = 0; i < MAIN_GUI_WAIT_TICKS; i++) {
		r = fovea_ui_install();
		tries++;
		if (r == FOVEA_UI_ESTOCK && stock < MAIN_UI_STOCK_TRIES) {
			stock++;
			for (unsigned int k = 0; k < MAIN_UI_STOCK_TICKS; k++)
				main_sleep();
			continue;
		}
		if (r != FOVEA_UI_EAGAIN)
			break;
		main_sleep();
	}
	if (r)
		fovea_log_err(&main_log, "ui install %d after %u tries: no settings", r, tries);
	else
		fovea_log_info(&main_log, "ui install 0 after %u tries", tries);
}

#if MAIN_HUD
static void main_start_feats(void)
{
	for (unsigned int i = 0; main_feats[i]; i++) {
		int r = main_feats[i]->start();

		main_st.started[i] = r == 0;
		fovea_log_info(&main_log, "feature %s start %d", main_feats[i]->name, r);
	}
}

#if FOVEA_HAS_HUD_OVERLAY
/* A hook call on CPU1 stops all drawing for this boot. */
static void main_check_cpu1(const struct fovea_hud_stats *hs)
{
	if (!main_st.drawing || hs->cpu1 == 0)
		return;
	main_st.drawing = false;
	main_hooks_draw_off();
	for (unsigned int i = 0; main_feats[i]; i++)
		if (main_st.started[i])
			main_feats[i]->stop();
	fovea_log_err(&main_log, "cw_updateDisplay ran on CPU1 (%u calls): drawing stopped",
		       hs->cpu1);
	fovea_log_flush();
}
#endif
#endif

#if MAIN_HUD && FOVEA_TARGET_EM10II
/* The movie live view picks its INFO screen from prop 0x8B01, not 0x8321: the firmware's INFO
   selector 0x60913732 takes setting 0x34C (prop 0x8B01) when 0x609136A9 sees setting 0x2C (prop
   0x8551) or 0x3B6A at 1 through the settings layer, whose value mapping is not known. Logged on
   every change, so that a run shows the values in still and movie live view. With them the GUI's
   panel: the id on screen, the id the live-view info viewer shows, the panel object and its
   vtable (0x60C9801C: the live-view info panel class), so a run shows whether the movie dial
   replaces it. */
static void main_log_hud(uint16_t gui)
{
	struct fovea_hud_panel p;

	fovea_hud_panel(&p);
	int32_t v[MAIN_HUD_SEEN] = { fovea_hud_info_screen(), fovea_hud_prop(0x8B01),
				     fovea_hud_prop(0x8551), fovea_hud_visible(), p.id, p.lv_id,
				     (int32_t)p.obj, (int32_t)p.vtable };
	bool same = gui == main_st.gui;

	for (unsigned int i = 0; i < MAIN_HUD_SEEN; i++) {
		same = same && v[i] == main_st.hud_seen[i];
		main_st.hud_seen[i] = v[i];
	}
	if (same)
		return;
	main_st.gui = gui;
	fovea_log_info(&main_log, "gui %02x:%02x info %d %s", gui >> 8, gui & 0xFF, v[0],
			v[3] ? "visible" : "hidden");
	fovea_log_info(&main_log, "  movie info %d, prop 8551 %d", v[1], v[2]);
	fovea_log_info(&main_log, "  panel %d lv %d obj %08x vt %08x", v[4], v[5], v[6], v[7]);
}
#endif

static void main_log_gui(void)
{
	uint16_t gui = fovea_gui_state();

#if MAIN_HUD && FOVEA_TARGET_EM10II
	main_log_hud(gui);
#else
	if (gui == main_st.gui)
		return;
	main_st.gui = gui;
#if MAIN_HUD
	fovea_log_info(&main_log, "gui %02x:%02x %s", gui >> 8, gui & 0xFF,
			fovea_hud_visible() ? "visible" : "hidden");
#else
	fovea_log_info(&main_log, "gui %02x:%02x", gui >> 8, gui & 0xFF);
#endif
#endif
}

/*
 * The firmware's largest malloc pool (body.h fovea_mem_pool; E-PL3: 40 blocks of 16 KiB), shared
 * with HUD bitmaps and plugin task stacks; when it runs dry the firmware's malloc returns NULL to
 * callers that may not expect it. A new peak within MAIN_POOL_WARN of the size is logged and
 * flushed at once, so that a crash right after it still leaves it on the card.
 */
#define MAIN_POOL_WARN 8u

static void main_check_pool(bool always)
{
	uint32_t used, peak, size = fovea_mem_pool(&used, &peak);

	if (!size || (!always && peak <= main_st.pool_peak))
		return;
	main_st.pool_peak = peak;
	if (always || peak + MAIN_POOL_WARN < size) {
		fovea_log_info(&main_log, "pool: %u in use, peak %u of %u", used, peak, size);
		return;
	}
	fovea_log_warn(&main_log, "pool: peak %u of %u, %u in use, gui %04x", peak, size, used,
			fovea_gui_state());
	fovea_log_flush();
}

/* hs: the HUD's counters, NULL without the HUD */
static void main_status(const struct fovea_hud_stats *hs)
{
	struct fovea_ui_stats us;

	fovea_ui_get_stats(&us);
#if MAIN_HUD && FOVEA_HAS_HUD_OVERLAY
	fovea_log_info(&main_log, "status t %u drawing %d updates %u shows %u", main_st.ticks,
			main_st.drawing, hs->updates, hs->shows);
	fovea_log_info(&main_log, "  drawn %u hidden %u erased %u cpu1 %u", hs->drawn, hs->hidden,
			hs->erased, hs->cpu1);
	fovea_log_info(&main_log, "  stale %u override %u nofont %u miss %u", hs->stale,
			hs->overrides, hs->nofont, hs->glyph_miss);
	fovea_log_info(&main_log, "  wiped %u covered %u", hs->wiped, hs->covered);
#elif MAIN_HUD
	fovea_log_info(&main_log, "status t %u drawing %d", main_st.ticks, main_st.drawing);
	fovea_log_info(&main_log, "  hud creates %u top-ups %u made %u", hs->creates, hs->top_ups,
			hs->made);
	fovea_log_info(&main_log, "  fail %u destroys %u heap free %u posts %u", hs->failed,
			hs->destroys, hs->heap_free, hs->posts);
	fovea_log_info(&main_log, "  post_fail %u unstuck %u msgs %u swaps %u", hs->post_fail,
			hs->unstuck, hs->messages, hs->swaps);
	fovea_log_info(&main_log, "  cpu1 %u nofont %u miss %u", hs->cpu1, hs->nofont,
			hs->glyph_miss);
#else
	(void)hs;
	fovea_log_info(&main_log, "status t %u", main_st.ticks);
#endif
#if FOVEA_TARGET_EM10II
	fovea_log_info(&main_log, "  ui opens %u set %u fail %u refresh %u", us.opens, us.sets,
			us.set_fail, us.refreshes);
	fovea_log_info(&main_log, "  ui refused %u late %u cpu1 %u", us.refused, us.late,
			us.cpu1_actions);
#else
	fovea_log_info(&main_log, "  ui entry %u exit %u set %u fail %u", us.entries, us.exits,
			us.sets, us.set_fail);
	fovea_log_info(&main_log, "  ui refused %u stray %u cpu1 %u", us.refused, us.lang_stray,
			us.cpu1_actions);
#endif
	main_check_pool(true);
	for (unsigned int i = 0; main_feats[i]; i++)
		if (main_st.started[i])
			main_feats[i]->status();
	main_fn_status();
	main_rbswap_status();
#if !MAIN_GRAIN_EM10II
	main_grain_status();	/* E-M10 II: through main_imgpro_status */
#endif
	main_imgpro_status();
	main_halation_status();
	main_peak_status();
	main_curve_status();
	main_rgb_status();
	main_exif_status();
}

void plugin_main(uint32_t load_base, uint32_t image_size)
{
	struct fovea_log_config lcfg = { 0 };
	int r = fovea_log_init(&lcfg);

	fovea_log_task_start();
	fovea_log_info(&main_log, "main, load %08x size %x, log init %d", load_base,
			image_size, r);
	main_start_cfg();
#if FOVEA_HAS_IMG_EXEC
	main_start_img();
#endif
	main_exif_start();
#if FOVEA_HAS_WB_BASE
	main_rbswap_start();
#endif
	if (MAIN_UI_FIRST)
		main_start_ui();
#if MAIN_HUD
	main_st.drawing = main_start_hud();
	if (main_st.drawing)
		main_start_feats();
#endif
	if (!MAIN_UI_FIRST)
		main_start_ui();

	for (;;) {
#if MAIN_HUD
		struct fovea_hud_stats hs;
#endif

		bool slow;

		main_sleep();
		slow = main_st.ticks % MAIN_SLOW == 0;
#if MAIN_HUD
		fovea_hud_get_stats(&hs);
#if FOVEA_HAS_HUD_OVERLAY
		main_check_cpu1(&hs);
#endif
#endif
		main_log_gui();
		main_check_pool(false);
		main_fn_tick();
		main_rbswap_tick();
		main_grain_tick();
		main_halation_tick();
		main_trace_tick();
		main_fdump_tick();
		main_curve_tick();
		main_rgb_tick();
		main_exif_tick();
		main_imgpro_tick();
		if (slow)
			fovea_ui_tick();
		for (unsigned int i = 0; main_st.drawing && main_feats[i]; i++)
			if (main_st.started[i] && main_st.ticks % main_feats[i]->period == 0)
				main_feats[i]->tick();
#if MAIN_HUD
		if (slow)
			fovea_hud_tick();
		if (main_st.ticks % MAIN_STATUS_TICKS == MAIN_STATUS_FIRST)
			main_status(&hs);
#else
		if (main_st.ticks % MAIN_STATUS_TICKS == MAIN_STATUS_FIRST)
			main_status(NULL);
#endif
	}
}
