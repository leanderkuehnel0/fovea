/*
 * main: the "Film" options (main_film.c), the film look F of the colour look (main_rbswap.h: E-PL3
 * the img_exec hook, E-M10 II the colour-matrix bases); feat_film*.c (HUD) and act_film.c (Fn) use
 * it. Built where one of the two exists (MAIN_FILM). Plugin task, except where noted.
 */
#ifndef _MAIN_FILM_H
#define _MAIN_FILM_H

#include <stdbool.h>
#include <stdint.h>
#include <body.h>

#define MAIN_FILM (FOVEA_HAS_IMG_EXEC || FOVEA_HAS_WB_BASE)

/* The picture-mode tone of a look, in this order: sharpness, contrast, saturation, noise filter
   (s8 menu values); MAIN_FILM_TONE_KEEP leaves the camera's value. */
#define MAIN_FILM_TONE_N 4u
#define MAIN_FILM_TONE_KEEP 0x7F

/* The look's colour matrix at the chosen strength into f (9 entries, Q12, rows 4096); false while
   it is the identity. */
bool main_film_look(int32_t *f);
/* The look's tint and the warmth as R and B white-balance gain factors into g[2] (Q12); false
   while both are 1.0. */
bool main_film_gains(int32_t *g);
/* Option "Film strength", 10..100 %. */
uint32_t main_film_percent(void);
/* The chosen look's settings-file name, for the log. */
const char *main_film_name(void);

/* The chosen look (0 = Off) and how many there are. */
unsigned int main_film_cur(void);
unsigned int main_film_count(void);
/* A look's menu label (<= 14 characters) and HUD tag (<= 4, "" for Off). */
const char *main_film_label(unsigned int id);
const char *main_film_tag(unsigned int id);
/* The look's picture-mode tone into t (MAIN_FILM_TONE_N, MAIN_FILM_TONE_KEEP where it sets none,
   and everywhere while option "Film tone" is "Camera"); false while it sets nothing. */
bool main_film_tone(int8_t *t);
/* The look's stills curve (main_curve.c): Highlight and Shadow in tenths of a step at the chosen
   strength into *h10, *s10; false while it has none or option "Film tone" is "Camera". */
bool main_film_curve(int32_t *h10, int32_t *s10);
/* The look's Color Chrome Effect on stills (main_rgb.c) as the lift's k in Q12 at the chosen
   strength into *k_q12; false while it has none or option "Film tone" is "Camera". */
bool main_film_chrome(int32_t *k_q12);
/* The look's toning on stills (main_rgb_px.h) at the chosen strength: per mille offsets of R, G
   and B in the shadows into sh[3] and the highlights into hi[3]; false while it has none or
   option "Film tone" is "Camera". */
bool main_film_toning(int32_t *sh, int32_t *hi);
/* Points of a fitted map (main_rgb_px.h MAIN_RGB_MAP_N): x = 16 i of the 10-bit full scale. */
#define MAIN_FILM_MAP_POINTS 65
/* The look's fitted maps on stills (main_curve.c) at the chosen strength into m: the R, G and B
   curves' outputs, then the brightness curve's; false while it has none or option "Film tone" is
   "Camera". */
bool main_film_maps(uint16_t m[4][MAIN_FILM_MAP_POINTS]);
/* The chosen look's recipe grain level, 0 Off .. 3 Strong (option "Film grain" on "Look"). */
unsigned int main_film_grain_level(void);
/* Its recipe grain size, 0 Fine or 1 Coarse; -1 when the look leaves it to "Grain size". */
int main_film_grain_size(void);
/* The chosen look's halation, 0 Off .. 3 Strong (option "Halation" on "Look"). */
unsigned int main_film_halation_level(void);
/* Option "Film warmth", -5..5. */
int32_t main_film_warmth(void);
/* Option "Film tag". */
bool main_film_tag_shown(void);
/* +1 per change of a Film option. */
uint32_t main_film_seq(void);
/* Chooses look id (mod the count) through the option, so it is saved: fovea_cfg_set's result. */
int main_film_select(unsigned int id);
/* Log level of module "film" (main.c's "Log level"). */
void main_film_set_level(unsigned int level);

#endif
