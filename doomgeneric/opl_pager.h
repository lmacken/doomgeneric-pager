/*
 * opl_pager.h - the Pager mixer's side of the OPL back end (opl_pager.c)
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

#ifndef OPL_PAGER_H
#define OPL_PAGER_H

#include <stdint.h>

void OPL_Pager_SetOversample(int n);

/* Add `frames` frames of music to acc, scaled by gain_q8 / 256, running the
   player's callbacks at the samples they are due. Returns the peak level. */
int32_t OPL_Pager_Render(int32_t *acc, int frames, int gain_q8);

int OPL_Pager_Busy(void);

/* For one of the player's callbacks while it runs: how many frames into
   the block being rendered it is due. 0 at any other time. */
int OPL_Pager_Offset(void);

#endif
