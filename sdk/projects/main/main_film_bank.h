/*
 * main: the film look bank, every look's data in one block of FOVEA.BIN (main_film_bank.c), filled
 * by sdk/projects/main/tools/film_looks.py. Its layout is fixed so that a built FOVEA.BIN can get
 * other looks without the toolchain: py/fovea/looks.py finds the block by its magic, rewrites the
 * looks, the count and the "Film look" option's max (cfg_max), and fixes the header's word sum.
 * Change the layout only together with py/fovea/looks.py (and the magic's version).
 *
 * Look 0 is "Off" (identity matrix, nothing else). n looks are in use, at most MAIN_FILM_CAP.
 * Maps of fitted looks are their MAIN_FILM_KNOTS knots, 10-bit, at x = 64 k of the full scale
 * (the fit's knots, lr_fit.py and lut_fit.py); main_film_maps interpolates the 65 points between
 * them and clamps them to 0..1023. Knots may lie outside that range: a curve that reaches black
 * or white between two knots.
 *
 * A look's wb (MAIN_FILM_WB_MIN..MAX K, 0 none) replaces the camera's white balance with the
 * body's at that colour temperature (main_film_wb, fovea_img_wb); its tint shifts that one.
 */
#ifndef MAIN_FILM_BANK_H
#define MAIN_FILM_BANK_H

#include <stdint.h>

#define MAIN_FILM_BANK_MAGIC "FOVLOOK2"	/* 8 characters, no terminator; 2: wb */
#define MAIN_FILM_CAP 30
#define MAIN_FILM_MAP_CAP 10
#define MAIN_FILM_KNOTS 17
#define MAIN_FILM_ID_MAX 14		/* the settings file's name: no spaces, no '=' */
#define MAIN_FILM_LABEL_MAX 14		/* the menu */
#define MAIN_FILM_TAG_MAX 4		/* the HUD */
#define MAIN_FILM_NO_MAP (-1)
#define MAIN_FILM_WB_MIN 2000		/* the camera's custom white balance range, K */
#define MAIN_FILM_WB_MAX 14000

struct main_film_look {
	char id[MAIN_FILM_ID_MAX + 1];
	char label[MAIN_FILM_LABEL_MAX + 1];
	char tag[MAIN_FILM_TAG_MAX + 1];
	int8_t tint[2];			/* white-balance shift in recipe steps: R, B */
	uint8_t grain;			/* recipe grain: 0 Off .. 3 Strong */
	uint8_t grain_size;		/* 0 Fine, 1 Coarse, 0xFF the "Grain size" option's */
	uint8_t halation;		/* 0 Off .. 3 Strong */
	uint8_t cce;			/* Color Chrome Effect: 0 Off, 1 Weak, 2 Strong */
	int8_t tones[4];		/* sharpness, contrast, saturation, noise filter; 0x7F keep */
	int8_t curves[2];		/* highlight, shadow in tenths of a Fuji step; 0x7F none */
	int8_t toning_pm[6];		/* R, G, B per mille in the shadows, then the highlights */
	int8_t map;			/* index into maps, MAIN_FILM_NO_MAP for none */
	uint16_t wb;			/* fixed white balance in K, 0 the camera's */
	int16_t mat[9];			/* Q12, row major, rows sum to 4096 */
};

struct main_film_bank {
	char magic[8] __attribute__((nonstring));
	uint16_t n;			/* looks in use, 1..cap */
	uint16_t cap;			/* MAIN_FILM_CAP */
	uint16_t map_cap;		/* MAIN_FILM_MAP_CAP */
	uint16_t knots;			/* MAIN_FILM_KNOTS */
	uint16_t look_size;		/* sizeof(struct main_film_look) */
	uint16_t reserved;
	const int32_t *cfg_max;		/* the "Film look" option's max: n - 1 */
	const char *ids[MAIN_FILM_CAP];	/* the option's names and texts: the looks' own strings */
	const char *labels[MAIN_FILM_CAP];
	struct main_film_look looks[MAIN_FILM_CAP];
	int16_t maps[MAIN_FILM_MAP_CAP][4][MAIN_FILM_KNOTS];	/* R, G, B, then brightness */
};

_Static_assert(sizeof(struct main_film_look) == 74, "look layout (py/fovea/looks.py)");
_Static_assert(__builtin_offsetof(struct main_film_look, wb) == 54, "look layout");
_Static_assert(__builtin_offsetof(struct main_film_look, mat) == 56, "look layout");
_Static_assert(__builtin_offsetof(struct main_film_bank, ids) == 24, "bank layout");
_Static_assert(__builtin_offsetof(struct main_film_bank, looks) == 24 + 8 * MAIN_FILM_CAP,
	       "bank layout");
_Static_assert(__builtin_offsetof(struct main_film_bank, maps) == 24 + 82 * MAIN_FILM_CAP,
	       "bank layout");

/* In its own file (main_film_bank.c), so that no reader can fold the build's values in: the bank
   is rewritten in the image. */
extern const struct main_film_bank main_film_bank;

#endif
