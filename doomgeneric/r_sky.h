//
// Copyright(C) 1993-1996 Id Software, Inc.
// Copyright(C) 2005-2014 Simon Howard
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
// DESCRIPTION:
//	Sky rendering.
//


#ifndef __R_SKY__
#define __R_SKY__



// SKY, store the number for name.
#define			SKYFLATNAME  "F_SKY1"

// The sky map is 256*128*4 maps.
#define ANGLETOSKYSHIFT		22

extern  int		skytexture;
extern int		skytexturemid;

// How a screen column finds its sky column (-sky <mode>):
//   VANILLA   through the same perspective as the walls. Right where the
//             sky meets them, but only sideways: towards the edges of a
//             wide view the sky is pulled out to several times its width
//             at the same height (3.7 times at the Pager's 117 degrees, 2
//             at DOOM's 90).
//   LINEAR    one scale all the way across, as a backdrop that slides by.
//             Nothing stretches; the sky no longer turns at quite the rate
//             the walls do. The default: picked on the Pager, by eye,
//             over the other two.
//   CYLINDER  the vanilla columns, each scaled up vertically by what the
//             perspective does to a wall at that angle: the sky as the
//             inside of a distant cylinder. It grows towards the edges
//             the way the walls do, and less lopsidedly than VANILLA.
// LINEAR is in Woof, Doom Retro, International Doom and DSDA-Doom (after
// ZDoom's r_linearsky); CYLINDER in the first three.
typedef enum
{
    SKY_VANILLA,
    SKY_LINEAR,
    SKY_CYLINDER
} r_skymode_t;

extern r_skymode_t	r_skymode;

// Called whenever the view size changes.
void R_InitSkyMap (void);

#endif
