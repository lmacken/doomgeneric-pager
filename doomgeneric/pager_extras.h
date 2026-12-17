//
// pager_extras.h - conveniences for playing on the Pager, each of which the
// player can switch in the Options menu ("Pager extras") or on the command
// line. See pager_extras.c.
//
// Copyright(C) 2026 Luke Macken
//
// This program is free software; you can redistribute it and/or
// modify it under the terms of the GNU General Public License
// as published by the Free Software Foundation; either version 2
// of the License, or (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//

#ifndef __PAGER_EXTRAS__
#define __PAGER_EXTRAS__

#include "doomtype.h"

typedef enum
{
    PGX_ALWAYSRUN,
    PGX_AUTOUSE,
    PGX_AUTOSAVE,
    PGX_SECRETS,
    PGX_CROSSHAIR,
    PGX_STATUSBAR,
    PGX_VIBRATE,
    PGX_LEDS,
    PGX_MUSIC,
    PGX_COUNT
} pgx_id_t;

typedef struct
{
    const char *name;           // -<name> <value>, and the key in the file
    const char *label;          // in the menu
    const char *help;           // one line under the menu
    int value;
    int max;                    // values are 0..max
    const char *const *states;  // what the menu calls each value
} pgx_t;

extern pgx_t pgx[PGX_COUNT];

#define pgx_alwaysrun   (pgx[PGX_ALWAYSRUN].value)
#define pgx_autouse     (pgx[PGX_AUTOUSE].value)
#define pgx_autosave    (pgx[PGX_AUTOSAVE].value)
#define pgx_secrets     (pgx[PGX_SECRETS].value)
#define pgx_crosshair   (pgx[PGX_CROSSHAIR].value)   // 1 on, 2 shows a target
#define pgx_vibrate     (pgx[PGX_VIBRATE].value)     // 1 hits, 2 guns and pickups too
#define pgx_statusbar   (pgx[PGX_STATUSBAR].value)   // 0 the HUD, 1 the bar over the width, 2 the bar at its own size
#define pgx_leds        (pgx[PGX_LEDS].value)
#define pgx_music       (pgx[PGX_MUSIC].value)       // 0 none, or a setup of i_pagersound.c

// Defaults, then the command line, then the -features file.
void PGX_Init (void);

// The menu: step a setting up (dir 1) or down (dir 0), wrapping; remembers
// it in the -features file if there is one.
void PGX_Change (pgx_id_t id, int dir);

// Things that happened to the player at the console. Each does nothing
// when its setting is off, or while a demo plays.
void PGX_Damage (int damage);
void PGX_Fire (int ms);         // a weapon went off; ms is how hard
void PGX_Pickup (void);

// The motor off and the lights as found, at once, for when the game is
// killed: safe in a signal handler.
void PGX_Reset (void);

// Draw the crosshair over the view just rendered.
void PGX_DrawCrosshair (void);

#endif
