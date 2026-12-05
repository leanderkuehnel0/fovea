/*
 * main: the look's tone on stills, its brightness curve and its Color Chrome Effect
 * (sdk/docs/imgparam.md, "Tone curves" and "The RGB gamma").
 *
 * img_finish_build 0x6E75BEFB builds the block a still pass loads its curves from (body.h,
 * fovea_img_*): the brightness curve, a pointer to one of the camera's tables [camera
 * 2026-11-17: an inverted table inverted a still's brightness, hues kept], and the R, G and B
 * curves applied before it (main_rgb.c) [camera 2026-11-18]. The hook calls the original, then
 * for still builds while the look has a tone (option "Film tone" on "Look"):
 *  - brightness: the camera's curve read through the Color Chrome lift's inverse, so that greys
 *    keep their value, and reshaped by Highlight and Shadow (main_curve_px.c), in main_curve_out;
 *  - R, G and B: the camera's curves through the lift, then each channel's toning (main_rgb.c).
 * A look fitted to a Lightroom preset has maps instead (main_film_maps): each of R, G and B through
 * its own map after the camera's curve, and the brightness curve's output through a fourth.
 * The camera's own curves stay the base: contrast, gradation and art filters keep their part.
 *
 * The task builds the look's tables into the set the hook does not read and flips sel, as
 * main_rbswap.c does; the hook reads sel once per build, so both curves come from one set. It
 * recomposes the brightness curve only when the camera's curve or the set changed, and writes it
 * back to DRAM before the pass can load it.
 *
 * The setup can skip a build and keep the block as it was, ours included, and the image processor
 * keeps loaded curves until a pass has them loaded again. So a block still pointing at our curve
 * takes the camera's curve it replaced as the base, or gets it back once the look has none, and
 * the first build after a still with our curves that does not get them has its pass load its own.
 * Live view does not use these curves [camera 2026-11-18].
 */
#include "main.h"
#include "main_curve.h"
#include "main_curve_px.h"
#include "main_film.h"
#include "main_rgb.h"
#include "main_rgb_px.h"

#if FOVEA_HAS_IMG_EXEC && FOVEA_TARGET_EPL3

#define MAIN_CURVE_DEVELOP_MODE 0x01u	/* one build per still: the one logged */

/* The look's tables, written by the task into the set the hook does not read. */
struct main_curve_set {
	uint32_t gen;
	bool y_on, rgb_on;
	int32_t h10, s10, cce;			/* for the log */
	uint16_t y_adj[MAIN_CURVE_ADJ_N];	/* Highlight and Shadow, on the output */
	uint16_t y_in[MAIN_CURVE_N];		/* the lift's inverse, on the input */
	uint16_t lift[MAIN_RGB_ADJ_N];		/* Color Chrome on R, G and B */
	uint16_t maps[4][MAIN_RGB_MAP_N];	/* a fitted look's R, G, B and brightness maps */
	struct main_rgb_adj rgb;		/* the lift (or none) and the toning */
};

struct main_curve_state {
	volatile uint32_t sel;		/* the set the hook reads */
	uint32_t next_gen;
	bool installed;
	/* hook side, CPU0 */
	uint32_t built_from, built_gen;	/* main_curve_out's camera curve and set */
	uint32_t ours_blk, ours_stock;	/* the block pointing at main_curve_out, its camera curve */
	bool window;			/* the last still build's pass loaded our curves */
	uint32_t calls, applied, restored, skipped, reloads, other_core;
	volatile uint32_t stills, last_stock;
	volatile int32_t last_h10, last_s10, last_cce;
	/* task side */
	uint32_t logged;
};

static struct main_curve_state main_curve_st;
static struct main_curve_set main_curve_sets[2];
static uint16_t main_curve_out[MAIN_CURVE_N] __attribute__((aligned(64)));

static FOVEA_LOG_MODULE(main_curve_log, "curve", FOVEA_LOG_INFO);

_Static_assert(MAIN_RGB_MAP_N == MAIN_FILM_MAP_POINTS, "map points");

/* The brightness curve of a still build; true if the block now points at ours. */
static bool main_curve_y(void *blk, const struct main_curve_set *set)
{
	struct main_curve_state *st = &main_curve_st;
	uint32_t b = (uint32_t)blk, p = fovea_img_ycurve(blk);
	bool ours = p == (uint32_t)main_curve_out;

	if (ours) {
		if (b != st->ours_blk) {
			st->skipped++;
			return false;
		}
		p = st->ours_stock;	/* the setup skipped: the camera's curve we replaced */
	}
	if (!set->y_on) {
		if (ours) {
			fovea_img_set_ycurve(blk, (const uint16_t *)p);
			st->restored++;
		}
		st->ours_blk = 0;
		return false;
	}
	if (!fovea_img_ycurve_stock(p)) {
		st->skipped++;
		return false;
	}
	if (p != st->built_from || set->gen != st->built_gen) {
		main_curve_compose(main_curve_out, (const uint16_t *)p, set->y_adj, set->y_in);
		fovea_dcache_flush();	/* the curve reaches DRAM before the pass loads it */
		st->built_from = p;
		st->built_gen = set->gen;
	}
	fovea_img_set_ycurve(blk, main_curve_out);
	st->ours_blk = b;
	st->ours_stock = p;
	st->applied++;
	return true;
}

/* The binder of img_finish_build (one per entry): the look's curves on still builds. */
static unsigned int main_curve_build(void *blk, void *ctrl, unsigned int work, unsigned int state,
				     unsigned int finish, unsigned int state2)
{
	struct main_curve_state *st = &main_curve_st;
	unsigned int r = FOVEA_ORIG(img_finish_build)(blk, ctrl, work, state, finish, state2);
	const struct main_curve_set *set;
	bool y = false, rgb = false;

	if (FOVEA_CORE_ID() != 0) {
		st->other_core++;
		return r;
	}
	st->calls++;
	set = &main_curve_sets[st->sel & 1u];
	if (fovea_img_still_build(ctrl, blk)) {
		y = main_curve_y(blk, set);
		/* the lift only with its compensation (alone it would brighten the still); a toning
		   needs none */
		rgb = main_rgb_apply(blk, state, set->rgb_on && (y || !set->cce) ? &set->rgb : 0,
				     set->gen);
		if ((y || rgb) &&
		    fovea_rd8((uint32_t)ctrl + FOVEA_IMG_CTRL_MODE) == MAIN_CURVE_DEVELOP_MODE) {
			st->last_stock = y ? st->ours_stock : fovea_img_ycurve(blk);
			st->last_h10 = y ? set->h10 : 0;
			st->last_s10 = y ? set->s10 : 0;
			st->last_cce = rgb ? set->cce : 0;
			st->stills++;
		}
	}
	if (!y && !rgb && st->window) {
		fovea_img_reload();
		st->reloads++;
	}
	st->window = y || rgb;
	return r;
}
FOVEA_HOOK(img_finish_build, main_curve_build);

void main_curve_update(void)
{
	struct main_curve_state *st = &main_curve_st;
	uint32_t next = (st->sel & 1u) ^ 1u;
	struct main_curve_set *set = &main_curve_sets[next];
	int32_t h10, s10, k, sh[MAIN_RGB_FIELDS], hi[MAIN_RGB_FIELDS];
	bool curve = main_film_curve(&h10, &s10), cce = main_film_chrome(&k);
	bool tone = main_film_toning(sh, hi), maps = main_film_maps(set->maps);

	main_curve_adj(set->y_adj, h10, s10);
	if (maps)
		for (uint32_t v = 0; v < MAIN_CURVE_ADJ_N; v++)
			set->y_adj[v] = (uint16_t)main_rgb_map(set->maps[3], set->y_adj[v]);
	main_rgb_chrome(set->lift, k);
	main_curve_in(set->y_in, set->lift);
	set->h10 = h10;
	set->s10 = s10;
	set->cce = k;
	set->rgb.lift = cce ? set->lift : 0;
	for (unsigned int c = 0; c < MAIN_RGB_FIELDS; c++) {
		set->rgb.shadow[c] = (int16_t)sh[c];
		set->rgb.high[c] = (int16_t)hi[c];
		set->rgb.map[c] = maps ? set->maps[c] : 0;
	}
	set->y_on = curve || cce || maps;
	set->rgb_on = cce || tone || maps;
	set->gen = ++st->next_gen;
	__asm__ volatile("" ::: "memory");	/* the hook sees the set before sel */
	st->sel = next;
}

void main_curve_start(void)
{
	struct main_curve_state *st = &main_curve_st;
	int r;

	main_curve_update();
	r = fovea_hook_install(&fovea_hook_img_finish_build);
	st->installed = r == 0;
	fovea_log_info(&main_curve_log, "hook img_finish_build install %d", r);
}

/* Logs each still the look's tone went on (the newest when several came within a tick). */
void main_curve_tick(void)
{
	struct main_curve_state *st = &main_curve_st;
	uint32_t stills = st->stills;

	if (!st->installed || stills == st->logged)
		return;
	st->logged = stills;
	fovea_log_info(&main_curve_log,
			"still: camera curve %08x, highlight %d/10 shadow %d/10, chrome %d/4096",
			st->last_stock, st->last_h10, st->last_s10, st->last_cce);
}

void main_curve_status(void)
{
	const struct main_curve_state *st = &main_curve_st;

	if (!st->installed)
		return;
	fovea_log_info(&main_curve_log, "curve: calls %u stills %u applied %u restored %u",
			st->calls, st->stills, st->applied, st->restored);
	fovea_log_info(&main_curve_log, "  skipped %u reloads %u cpu1 %u", st->skipped,
			st->reloads, st->other_core);
}

#endif
