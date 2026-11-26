/*
 * iswatch: the stage plans (iswatch_shift.c, sdk/docs/ibis.md 7). Off unless a plan file is on the
 * card; the plugin task feeds it every frame and a tick per poll.
 */
#ifndef ISWATCH_SHIFT_H
#define ISWATCH_SHIFT_H

#include <stdbool.h>
#include <stdint.h>
#include "iswatch_cap.h"

/* plugin_main: checks the card file and starts the worker; true if the experiment is on. */
bool isw_shift_start(uint32_t now);

/* Every frame the drain logs. */
void isw_shift_frame(const struct isw_frame *f);

/* Every poll: now, how long the link has been quiet, the trigger snapshot. */
void isw_shift_tick(uint32_t now, uint32_t quiet_us, uint32_t trg);

/* Every poll, before the tick: the key layer's tick in retail mode. */
void isw_shift_poll(void);

/* true in retail mode: the watch does not log every frame. */
bool isw_shift_quiet(void);

#endif
