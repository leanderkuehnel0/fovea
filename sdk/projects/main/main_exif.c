/*
 * main: options "Lens focal" and "Lens aperture" (page "Lens") and the film look in a still's EXIF
 * (sdk/docs/exif.md).
 *
 * A lens without contacts leaves the EXIF lens fields at 0. exif_serialize writes a still's TIFF
 * structure from its EXIF record (body.h, FENYKL_EXIF_*), JPEG and ORF alike; the hook fills the
 * record, calls the original and puts the firmware's bytes back:
 *  - with "Lens focal" set, where the camera has no lens values (FocalLength and FNumber 0):
 *    FocalLength, FNumber (the camera cannot read the aperture ring: the option's value) and
 *    MaxApertureValue, and in the Olympus maker note LensModel ("Manual 50mm F1.8"), the minimum
 *    and maximum focal length and the apertures at them;
 *  - with a film look on (main_film.c), ImageDescription: its name and strength
 *    ("Reggie Portra 70%") in place of "OLYMPUS DIGITAL CAMERA".
 * A lens that reports its values keeps them. The task builds the values into the set the hook
 * does not read and flips sel, as main_rbswap.c does. [static; camera test pending]
 */
#include "main.h"
#include "main_exif.h"
#include "main_exif_px.h"
#if FENYKL_HAS_IMG_EXEC
#include "main_film.h"
#endif

#if FENYKL_HAS_EXIF

#define MAIN_EXIF_FOCAL_DEN 10u		/* the camera's denominators: 0/10 */
#define MAIN_EXIF_FNUMBER_DEN 100u
#define MAIN_EXIF_APEX_DEN 256u

struct main_exif_set {
	bool lens, look;
	uint32_t focal10, f100, apex;
	char lens_name[FENYKL_EXIF_TEXT_N];
	char look_name[FENYKL_EXIF_TEXT_N];
};

/* The record's bytes the hook writes, saved to be put back after the original. */
struct main_exif_saved {
	uint8_t desc[FENYKL_EXIF_TEXT_N], model[FENYKL_EXIF_TEXT_N];
	uint8_t maxap[8], focal[8], fnumber[8];
	uint8_t eq_maxap_min[2], eq_maxap_max[2], eq_focal_min[2], eq_focal_max[2], eq_maxap[2];
};

struct main_exif_state {
	volatile uint32_t sel;		/* the set the hook reads */
	bool installed;
	/* hook side, CPU0 */
	uint32_t calls, lens, kept, look, bad, other_core;
	volatile uint32_t last_focal10, last_f100, last_look;
	/* task side */
	uint32_t logged_lens, logged_kept, logged_look;
};

static struct main_exif_state main_exif_st;
static struct main_exif_set main_exif_sets[2];

static FENYKL_LOG_MODULE(main_exif_log, "exif", FENYKL_LOG_INFO);

static void main_exif_apply(const struct fenykl_cfg_opt *o, int32_t old);

/* focal lengths in tenths of a mm, 0 = off; f-numbers in hundredths */
static const uint16_t main_exif_focals[] = {
	0, 75, 80, 90, 100, 120, 140, 150, 160, 170, 180, 190, 200, 210, 230, 240, 250, 280, 300,
	320, 350, 370, 400, 425, 450, 500, 550, 560, 580, 600, 650, 750, 850, 900, 1000, 1050,
	1200, 1350, 1500, 1800, 2000, 2500, 3000, 4000, 5000,
};
static const char *const main_exif_focal_names[] = {
	"off", "7.5", "8", "9", "10", "12", "14", "15", "16", "17", "18", "19", "20", "21", "23",
	"24", "25", "28", "30", "32", "35", "37", "40", "42.5", "45", "50", "55", "56", "58", "60",
	"65", "75", "85", "90", "100", "105", "120", "135", "150", "180", "200", "250", "300", "400",
	"500",
};
static const char *const main_exif_focal_texts[] = {
	"Off", "7.5 mm", "8 mm", "9 mm", "10 mm", "12 mm", "14 mm", "15 mm", "16 mm", "17 mm",
	"18 mm", "19 mm", "20 mm", "21 mm", "23 mm", "24 mm", "25 mm", "28 mm", "30 mm", "32 mm",
	"35 mm", "37 mm", "40 mm", "42.5 mm", "45 mm", "50 mm", "55 mm", "56 mm", "58 mm", "60 mm",
	"65 mm", "75 mm", "85 mm", "90 mm", "100 mm", "105 mm", "120 mm", "135 mm", "150 mm",
	"180 mm", "200 mm", "250 mm", "300 mm", "400 mm", "500 mm",
};
static const uint16_t main_exif_fnumbers[] = {
	95, 100, 110, 120, 140, 150, 170, 180, 190, 200, 220, 250, 280, 320, 350, 400, 450, 500,
	560, 630, 710, 800, 900, 1000, 1100, 1300, 1600, 2200,
};
static const char *const main_exif_fnumber_names[] = {
	"f0.95", "f1", "f1.1", "f1.2", "f1.4", "f1.5", "f1.7", "f1.8", "f1.9", "f2", "f2.2", "f2.5",
	"f2.8", "f3.2", "f3.5", "f4", "f4.5", "f5", "f5.6", "f6.3", "f7.1", "f8", "f9", "f10",
	"f11", "f13", "f16", "f22",
};
static const char *const main_exif_fnumber_texts[] = {
	"f/0.95", "f/1.0", "f/1.1", "f/1.2", "f/1.4", "f/1.5", "f/1.7", "f/1.8", "f/1.9", "f/2.0",
	"f/2.2", "f/2.5", "f/2.8", "f/3.2", "f/3.5", "f/4.0", "f/4.5", "f/5.0", "f/5.6", "f/6.3",
	"f/7.1", "f/8.0", "f/9.0", "f/10", "f/11", "f/13", "f/16", "f/22",
};

#define MAIN_EXIF_N(a) (sizeof(a) / sizeof((a)[0]))
_Static_assert(MAIN_EXIF_N(main_exif_focals) == MAIN_EXIF_N(main_exif_focal_names) &&
	       MAIN_EXIF_N(main_exif_focals) == MAIN_EXIF_N(main_exif_focal_texts), "focals");
_Static_assert(MAIN_EXIF_N(main_exif_fnumbers) == MAIN_EXIF_N(main_exif_fnumber_names) &&
	       MAIN_EXIF_N(main_exif_fnumbers) == MAIN_EXIF_N(main_exif_fnumber_texts), "f-numbers");

/* Order 6: after Shooting, before System. */
static FENYKL_CFG_GROUP(main_grp_lens, "Lens", 6);
FENYKL_CFG_ENUM(main_exif_focal, "main.lens.focal", "Lens focal", &main_grp_lens, 0,
		main_exif_focal_names, .texts = main_exif_focal_texts,
		.on_change = main_exif_apply);
FENYKL_CFG_ENUM(main_exif_fnumber, "main.lens.f", "Lens aperture", &main_grp_lens, 7,
		main_exif_fnumber_names, .texts = main_exif_fnumber_texts,
		.on_change = main_exif_apply);

static void main_exif_apply(const struct fenykl_cfg_opt *o, int32_t old)
{
	(void)o;
	(void)old;
	main_exif_update();
	fenykl_log_info(&main_exif_log, "lens %s, %s", main_exif_focal_texts[main_exif_focal],
			main_exif_fnumber_texts[main_exif_fnumber]);
}

static uint32_t main_exif_pick(int32_t i, const uint16_t *v, uint32_t n)
{
	return i >= 0 && (uint32_t)i < n ? v[i] : 0;
}

void main_exif_update(void)
{
	struct main_exif_state *st = &main_exif_st;
	uint32_t next = (st->sel & 1u) ^ 1u;
	struct main_exif_set *s = &main_exif_sets[next];

	s->focal10 = main_exif_pick(main_exif_focal, main_exif_focals, MAIN_EXIF_N(main_exif_focals));
	s->f100 = main_exif_pick(main_exif_fnumber, main_exif_fnumbers,
				 MAIN_EXIF_N(main_exif_fnumbers));
	s->apex = main_exif_apex256(s->f100);
	s->lens = s->focal10 != 0;
	main_exif_lens_name(s->lens_name, sizeof(s->lens_name), s->focal10, s->f100);
	s->look = false;
#if FENYKL_HAS_IMG_EXEC
	if (main_film_cur()) {
		main_exif_look_name(s->look_name, sizeof(s->look_name),
				    main_film_label(main_film_cur()), main_film_percent());
		s->look = true;
	}
#endif
	__asm__ volatile("" ::: "memory");	/* the hook sees the set before sel */
	st->sel = next;
}

static void main_exif_copy(uint8_t *dst, const uint8_t *src, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++)
		dst[i] = src[i];
}

static uint32_t main_exif_le32(const uint8_t *p)
{
	return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* The lens fields: saved into sv, then the set's values written. */
static void main_exif_lens(uint8_t *r, const struct main_exif_set *s, struct main_exif_saved *sv)
{
	main_exif_copy(sv->model, r + FENYKL_EXIF_LENS_MODEL, FENYKL_EXIF_TEXT_N);
	main_exif_copy(sv->maxap, r + FENYKL_EXIF_MAXAP, 8);
	main_exif_copy(sv->focal, r + FENYKL_EXIF_FOCAL, 8);
	main_exif_copy(sv->fnumber, r + FENYKL_EXIF_FNUMBER, 8);
	main_exif_copy(sv->eq_maxap_min, r + FENYKL_EXIF_MAXAP_MIN, 2);
	main_exif_copy(sv->eq_maxap_max, r + FENYKL_EXIF_MAXAP_MAX, 2);
	main_exif_copy(sv->eq_focal_min, r + FENYKL_EXIF_FOCAL_MIN, 2);
	main_exif_copy(sv->eq_focal_max, r + FENYKL_EXIF_FOCAL_MAX, 2);
	main_exif_copy(sv->eq_maxap, r + FENYKL_EXIF_MAXAP_LENS, 2);

	main_exif_text(r + FENYKL_EXIF_LENS_MODEL, FENYKL_EXIF_TEXT_N, s->lens_name, 0);
	main_exif_rational(r + FENYKL_EXIF_FOCAL, s->focal10, MAIN_EXIF_FOCAL_DEN);
	main_exif_rational(r + FENYKL_EXIF_FNUMBER, s->f100, MAIN_EXIF_FNUMBER_DEN);
	main_exif_rational(r + FENYKL_EXIF_MAXAP, s->apex, MAIN_EXIF_APEX_DEN);
	main_exif_u16(r + FENYKL_EXIF_MAXAP_MIN, s->apex);
	main_exif_u16(r + FENYKL_EXIF_MAXAP_MAX, s->apex);
	main_exif_u16(r + FENYKL_EXIF_MAXAP_LENS, s->apex);
	main_exif_u16(r + FENYKL_EXIF_FOCAL_MIN, (s->focal10 + 5u) / 10u);
	main_exif_u16(r + FENYKL_EXIF_FOCAL_MAX, (s->focal10 + 5u) / 10u);
}

static void main_exif_lens_back(uint8_t *r, const struct main_exif_saved *sv)
{
	main_exif_copy(r + FENYKL_EXIF_LENS_MODEL, sv->model, FENYKL_EXIF_TEXT_N);
	main_exif_copy(r + FENYKL_EXIF_MAXAP, sv->maxap, 8);
	main_exif_copy(r + FENYKL_EXIF_FOCAL, sv->focal, 8);
	main_exif_copy(r + FENYKL_EXIF_FNUMBER, sv->fnumber, 8);
	main_exif_copy(r + FENYKL_EXIF_MAXAP_MIN, sv->eq_maxap_min, 2);
	main_exif_copy(r + FENYKL_EXIF_MAXAP_MAX, sv->eq_maxap_max, 2);
	main_exif_copy(r + FENYKL_EXIF_FOCAL_MIN, sv->eq_focal_min, 2);
	main_exif_copy(r + FENYKL_EXIF_FOCAL_MAX, sv->eq_focal_max, 2);
	main_exif_copy(r + FENYKL_EXIF_MAXAP_LENS, sv->eq_maxap, 2);
}

static void main_exif_hook(void *rec, void *out)
{
	struct main_exif_state *st = &main_exif_st;
	uint8_t *r = rec;
	const struct main_exif_set *s;
	struct main_exif_saved sv;
	bool lens = false, look = false;

	if (FENYKL_CORE_ID() != 0) {
		st->other_core++;
		FENYKL_ORIG(exif_serialize)(rec, out);
		return;
	}
	st->calls++;
	s = &main_exif_sets[st->sel & 1u];
	if (!fenykl_exif_rec(rec)) {
		st->bad++;
		FENYKL_ORIG(exif_serialize)(rec, out);
		return;
	}
	if (s->lens) {
		/* a lens with contacts filled these: keep its values */
		if (main_exif_le32(r + FENYKL_EXIF_FOCAL) || main_exif_le32(r + FENYKL_EXIF_FNUMBER)) {
			st->kept++;
		} else {
			main_exif_lens(r, s, &sv);
			lens = true;
			st->lens++;
			st->last_focal10 = s->focal10;
			st->last_f100 = s->f100;
		}
	}
	if (s->look) {
		main_exif_copy(sv.desc, r + FENYKL_EXIF_DESC, FENYKL_EXIF_TEXT_N);
		main_exif_text(r + FENYKL_EXIF_DESC, FENYKL_EXIF_TEXT_N, s->look_name, ' ');
		look = true;
		st->look++;
	}
	st->last_look = look;

	FENYKL_ORIG(exif_serialize)(rec, out);

	if (lens)
		main_exif_lens_back(r, &sv);
	if (look)
		main_exif_copy(r + FENYKL_EXIF_DESC, sv.desc, FENYKL_EXIF_TEXT_N);
}
FENYKL_HOOK(exif_serialize, main_exif_hook);

void main_exif_start(void)
{
	struct main_exif_state *st = &main_exif_st;
	int r;

	main_exif_update();
	r = fenykl_hook_install(&fenykl_hook_exif_serialize);
	st->installed = r == 0;
	fenykl_log_info(&main_exif_log, "hook exif_serialize install %d", r);
}

/* Logs each file whose EXIF got our values (the newest when several came within a tick). */
void main_exif_tick(void)
{
	struct main_exif_state *st = &main_exif_st;
	uint32_t lens = st->lens, kept = st->kept, look = st->look;

	if (!st->installed)
		return;
	if (lens != st->logged_lens || look != st->logged_look) {
		fenykl_log_info(&main_exif_log, "file: lens %u/10 mm f %u/100, look %s",
				lens != st->logged_lens ? st->last_focal10 : 0,
				lens != st->logged_lens ? st->last_f100 : 0,
				st->last_look ? "named" : "none");
		st->logged_lens = lens;
		st->logged_look = look;
	}
	if (kept != st->logged_kept) {
		st->logged_kept = kept;
		fenykl_log_info(&main_exif_log, "file: the lens reported its values, kept");
	}
}

void main_exif_status(void)
{
	const struct main_exif_state *st = &main_exif_st;

	if (!st->installed)
		return;
	fenykl_log_info(&main_exif_log, "exif: calls %u lens %u kept %u look %u", st->calls,
			st->lens, st->kept, st->look);
	fenykl_log_info(&main_exif_log, "  bad %u cpu1 %u", st->bad, st->other_core);
}

#endif
