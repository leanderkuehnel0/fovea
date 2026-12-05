/*
 * The settings library's internals. Two cameras, two models: the E-PL3's own page from the Custom
 * menu's Eye-Fi row (ui_core_epl3.c, ui_epl3.c: rows, keys and pages drawn and handled by the
 * library) and the E-M10 II's native Custom tab (ui_core_em10ii.c, ui_em10ii.c: rows and option
 * lists the camera's menu handles).
 */
#ifndef _FOVEA_UI_INT_H
#define _FOVEA_UI_INT_H

#if FOVEA_TARGET_EM10II
#include "ui_int_em10ii.h"
#else
#include "ui_int_epl3.h"
#endif

#endif
