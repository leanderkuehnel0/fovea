/*
 * main: the "Film" options (main_film.c), the film look F of the colour look the img_exec hook
 * applies (main_rbswap.h); feat_film.c (HUD) and act_film.c (Fn) use it. Plugin task only.
 */
#ifndef _MAIN_FILM_H
#define _MAIN_FILM_H

#include <stdbool.h>
#include <stdint.h>

/* The look's colour matrix at the chosen strength into f (9 entries, Q12, rows 4096); false while
   it is the identity. */
bool main_film_look(int32_t *f);
/* The look's tint and the warmth as R and B white-balance gain factors into g[2] (Q12); false
   while both are 1.0. */
bool main_film_gains(int32_t *g);
/* The chosen look's settings-file name, for the log. */
const char *main_film_name(void);

/* The chosen look (0 = Off) and how many there are. */
unsigned int main_film_cur(void);
unsigned int main_film_count(void);
/* A look's menu label (<= 14 characters) and HUD tag (<= 4, "" for Off). */
const char *main_film_label(unsigned int id);
const char *main_film_tag(unsigned int id);
/* Option "Film warmth", -5..5. */
int32_t main_film_warmth(void);
/* Option "Film tag". */
bool main_film_tag_shown(void);
/* +1 per change of a Film option. */
uint32_t main_film_seq(void);
/* Chooses look id (mod the count) through the option, so it is saved: fenykl_cfg_set's result. */
int main_film_select(unsigned int id);

#endif
