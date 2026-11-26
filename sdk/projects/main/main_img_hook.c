/*
 * main: the img_exec hook, shared by the colour look (main_rbswap_hook.c), which changes the pass,
 * the halation (main_halation.c) and the grain (main_grain.c), which change a still's raw image
 * before its pass, in that order, and peaking (main_peak.c), which follows a live-view pass with a
 * pass of its own.
 */
#include "main.h"
#include "main_fdump.h"
#include "main_grain.h"
#include "main_halation.h"
#include "main_peak.h"
#include "main_rbswap.h"
#include "main_trace.h"

static unsigned int main_img_exec(void *ctrl)
{
	uint32_t t_start = FENYKL_TIMER_NOW();
	unsigned int r;

	main_halation_before(ctrl);	/* first: the halo is grained like the rest */
	main_grain_before(ctrl);
	main_trace_inside(ctrl, true);
	r = main_rbswap_exec(ctrl);
	main_trace_inside(ctrl, false);
	main_trace_exec_leave(ctrl, r);
	main_fdump_after(ctrl);
	return main_peak_after(ctrl, r, t_start);
}
FENYKL_HOOK(img_exec, main_img_exec);

int main_img_hook_install(void)
{
	return fenykl_hook_install(&fenykl_hook_img_exec);
}
