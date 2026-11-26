/*
 * main: the hook adapter. FOVEA_HOOK_* and the originals are generated from plugin.toml, so
 * the hooks are bound here and only call library entry points. Exceptions: img_exec is bound in
 * main_img_hook.c (the R/B swap and peaking), img_hw_start in main_peak.c.
 */
#include "main.h"
#if FOVEA_HAS_PRECAP
#include <precap.h>
#endif

struct main_hooks_state {
	volatile bool draw_off;		/* set after a CPU1 call */
#if FOVEA_HAS_PRECAP
	volatile uint32_t precap_calls;	/* calls while a pre-capture burst runs */
#endif
};

static struct main_hooks_state main_hooks;

/* GUI task: copies the HUD elements into the buffer about to be shown. */
static void main_hooks_update(int show_front)
{
#if FOVEA_HAS_PRECAP
	enum fovea_precap_state pc = fovea_precap_state();

	if (pc == FOVEA_PRECAP_RING || pc == FOVEA_PRECAP_SAVE)
		main_hooks.precap_calls++;
#endif
	if (!main_hooks.draw_off)
		fovea_hud_frame(show_front);
	FOVEA_ORIG(cw_updateDisplay)(show_front);
}
FOVEA_HOOK(cw_updateDisplay, main_hooks_update);

int main_hooks_install(void)
{
	return fovea_hook_install(&fovea_hook_cw_updateDisplay);
}

/* The hook keeps calling the original but no longer draws. */
void main_hooks_draw_off(void)
{
	main_hooks.draw_off = true;
}

#if FOVEA_HAS_PRECAP
uint32_t main_hooks_precap_calls(void)
{
	return main_hooks.precap_calls;
}
#endif
