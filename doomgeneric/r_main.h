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
//	System specific interface stuff.
//


#ifndef __R_MAIN__
#define __R_MAIN__

#include "d_player.h"
#include "r_data.h"




//
// POV related.
//
extern fixed_t		viewcos;
extern fixed_t		viewsin;

extern int		viewwindowx;
extern int		viewwindowy;



extern int		centerx;
extern int		centery;

extern fixed_t		centerxfrac;
extern fixed_t		centeryfrac;
extern fixed_t		projection;	// vertical; see r_main.c
extern fixed_t		projectionx;	// horizontal
extern int		fieldofview;

extern int		validcount;

extern int		linecount;
extern int		loopcount;


//
// Lighting LUT.
// Used for z-depth cuing per column/row,
//  and other lighting effects (sector ambient, flash).
//

// Lighting constants.
// Now why not 32 levels here?
#define LIGHTLEVELS	        16
#define LIGHTSEGSHIFT	         4

// 48 steps at DOOM's 200 rows; scales grow with the buffer height, so the
// table has to as well to reach the same brightness up close.
#define MAXLIGHTSCALE		((48*SCREENHEIGHT + ORIGHEIGHT-1) / ORIGHEIGHT)
#define LIGHTSCALESHIFT		12

// A row of a floor takes its light from its distance, out of a table with
// an entry for every step of distance. DOOM's steps are 16 map units (128
// entries). The table here has an entry for every 2 units (1024), and
// there are two of them (below): DOOM's, each of its entries eight times
// over, which draws what DOOM draws; and a fine one.
#define MAXLIGHTZ	      1024
#define LIGHTZSHIFT		17
#define LIGHTZ_DOOM	       128
#define LIGHTZSHIFT_DOOM	20

// Two sets of light tables. DOOM's: 32 light levels, the maps of COLORMAP.
// Fine (r_draw.h, -truelight): 64 levels, which exist only as colours of
// the panel, for a frame that is drawn into the panel's image: a wall
// then changes by a level for every step of its scale where DOOM changes
// by one for every two, and a floor follows its distance two units at a
// time. R_RenderPlayerView picks the set for the frame; lightbase is
// what the entries of that set point into (COLORMAP, or a stand-in with
// 64 levels that nothing draws from).
extern lighttable_t*	(*scalelight)[MAXLIGHTSCALE];
extern lighttable_t*	scalelightfixed[MAXLIGHTSCALE];
extern lighttable_t*	(*zlight)[MAXLIGHTZ];
extern lighttable_t*	lightbase;

#define FINELEVELS		64

// Light map n of COLORMAP (0-31 the light levels, 32 the invulnerability's)
// in the set that is in use
lighttable_t*	R_LightMap (int n);

extern int		extralight;
extern lighttable_t*	fixedcolormap;


// Number of diminishing brightness levels.
// There a 0-31, i.e. 32 LUT in the COLORMAP lump.
#define NUMCOLORMAPS		32


// Blocky/low detail mode.
//B remove this?
//  0 = high, 1 = low
extern	int		detailshift;	


//
// Function pointers to switch refresh/drawing functions.
// Used to select shadow mode etc.
//
extern void		(*colfunc) (void);
extern void		(*transcolfunc) (void);
extern void		(*basecolfunc) (void);
extern void		(*fuzzcolfunc) (void);
// No shadow effects on floors.
extern void		(*spanfunc) (void);


//
// Utility functions.
int
R_PointOnSide
( fixed_t	x,
  fixed_t	y,
  node_t*	node );

int
R_PointOnSegSide
( fixed_t	x,
  fixed_t	y,
  seg_t*	line );

angle_t
R_PointToAngle
( fixed_t	x,
  fixed_t	y );

angle_t
R_PointToAngle2
( fixed_t	x1,
  fixed_t	y1,
  fixed_t	x2,
  fixed_t	y2 );

fixed_t
R_PointToDist
( fixed_t	x,
  fixed_t	y );


fixed_t R_ScaleFromGlobalAngle (angle_t visangle);

subsector_t*
R_PointInSubsector
( fixed_t	x,
  fixed_t	y );

void
R_AddPointToBox
( int		x,
  int		y,
  fixed_t*	box );



//
// REFRESH - the actual rendering functions.
//

// Called by G_Drawer.
void R_RenderPlayerView (player_t *player);

// Called by startup code.
void R_Init (void);

// Called by M_Responder.
void R_SetViewSize (int blocks, int detail);

// PAGER: frame interpolation (see r_main.c)
extern boolean r_interpolate;
extern boolean r_interpolate_sectors;	// doors, lifts, scrolling walls too

void R_MaybeInterpolateSector (sector_t* sector);
void R_InterpolateTextureOffsets (void);
extern fixed_t fractionaltic;
extern int     oldleveltime;
void R_InitInterpolation (void);

static inline fixed_t R_LerpFixed (fixed_t oldv, fixed_t newv)
{
    return oldv + (fixed_t) (((int64_t) (newv - oldv) * fractionaltic) >> FRACBITS);
}

// Shortest way round: the difference is taken as a signed 32-bit angle.
static inline angle_t R_LerpAngle (angle_t oldv, angle_t newv)
{
    return oldv + (angle_t) (((int64_t) (int32_t) (newv - oldv) * fractionaltic) >> FRACBITS);
}

#endif
