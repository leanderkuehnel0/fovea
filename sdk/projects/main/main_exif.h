/*
 * main: a manual lens's focal length and aperture and the film look in a still's EXIF
 * (main_exif.c), through a hook on exif_serialize.
 */
#ifndef _MAIN_EXIF_H
#define _MAIN_EXIF_H

#include <body.h>

#if FENYKL_HAS_EXIF
/* plugin task: installs the hook */
void main_exif_start(void);
/* CPU0 task (option callbacks): takes the lens options and the film look */
void main_exif_update(void);
void main_exif_tick(void);
void main_exif_status(void);
#else
static inline void main_exif_start(void)
{
}

static inline void main_exif_update(void)
{
}

static inline void main_exif_tick(void)
{
}

static inline void main_exif_status(void)
{
}
#endif

#endif
