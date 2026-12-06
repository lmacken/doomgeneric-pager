/*
 * i_pagersound.h - hooks into the Pager sound module for tools
 *
 * The game only needs pager_sound_module and pager_music_module (i_sound.h).
 * These let a test program run the same mixer without the buzzer: set
 * pager_sound_offline before the module's Init, then pull the output one
 * period at a time. See tools/sndlab.c in the payload repository.
 *
 * License: GPLv2
 */

#ifndef I_PAGERSOUND_H
#define I_PAGERSOUND_H

#include <stdint.h>
#include "doomtype.h"

#define PAGER_SND_PERIOD 128        /* frames per period, at any rate */

/* No device, no mixer thread: the caller renders. */
extern boolean pager_sound_offline;

unsigned int I_PagerSound_Rate(void);

/* Mix and shape the next PAGER_SND_PERIOD frames. */
void I_PagerSound_Render(int16_t *out);

#endif
