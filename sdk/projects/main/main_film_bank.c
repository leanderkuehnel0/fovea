/*
 * main: the film look bank (main_film_bank.h), as sdk/projects/main/tools/film_looks.py generates
 * it into main_film_looks.h.
 */
#include <cfg.h>
#include "main_film_bank.h"

extern const struct fovea_cfg_opt fovea_cfg_main_film_id;

#define MAIN_FILM_BANK_DEFINE
#include "main_film_looks.h"
