/*
 * main: MySet (main_myset.c, E-PL3): fovea's settings follow the camera's Mysets, and the mode
 * positions P/A/S/M can recall a Myset. Plugin task only.
 */
#ifndef _MAIN_MYSET_H
#define _MAIN_MYSET_H

#if FOVEA_HAS_MYSET
/* Replaces the SettingController's save/clear/load words (all or none, logged). */
void main_myset_start(void);
/* Every tick: the queued Myset events, then the mode remap. */
void main_myset_tick(void);
void main_myset_set_level(unsigned int level);
void main_myset_status(void);
#else
static inline void main_myset_start(void)
{
}

static inline void main_myset_tick(void)
{
}

static inline void main_myset_set_level(unsigned int level)
{
	(void)level;
}

static inline void main_myset_status(void)
{
}
#endif

#endif
