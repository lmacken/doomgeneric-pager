/*
 * i_pagersound.h - what the Pager sound module has beside the two modules
 * the game drives it through (pager_sound_module and pager_music_module,
 * i_sound.h)
 *
 * For the game: the music setup, which the player can change while a song
 * plays ("Pager extras", pager_extras.c).
 *
 * For tools: a test program can run the same mixer without the buzzer.
 * Set pager_sound_offline before the module's Init, then pull the output
 * one period at a time. See tools/sndlab.c in the payload repository.
 *
 * Copyright(C) 2026 Luke Macken
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 */

#ifndef I_PAGERSOUND_H
#define I_PAGERSOUND_H

#include <stdint.h>
#include "doomtype.h"

#define PAGER_SND_PERIOD 128        /* frames per period, at any rate */

/* No device, no mixer thread: the caller renders. */
extern boolean pager_sound_offline;

unsigned int I_PagerSound_Rate(void);

/* Mix and shape the next PAGER_SND_PERIOD frames. True if anything was
   audible in them: false is when the mixer thread, on the device, lets the
   stream close and sleeps. */
boolean I_PagerSound_Render(int16_t *out);

/* The music setups: 0 is no music, 1 to PAGER_MUSIC_MODES - 1 are the
   ones in i_pagersound.c (mus_setups), the first of them the one a first
   start plays. The song that is on starts again
   in the new setup, or stops. Before the module's Init, or where there is
   no music to be had, the choice is kept and nothing more happens.

   Where this is never called, as in the tools, music plays as the options
   say (-mussynth and the others). */
#define PAGER_MUSIC_MODES 4

void I_PagerSound_SetMusic(int mode);

/* From the OPL player, for a note on the percussion channel (its key, its
   velocity, the channel's volume). Nonzero when the mixer plays that drum
   itself, from one of its kits (-opldrums), and the chip is to play none. */
int I_PagerSound_OplDrum(int key, int vel, int chan_vol);

#endif
