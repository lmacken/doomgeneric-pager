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
//	Rendering main loop and setup functions,
//	 utility functions (BSP, geometry, trigonometry).
//	See tables.c, too.
//





#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>


#include "doomdef.h"
#include "d_loop.h"

#include "m_bbox.h"
#include "m_menu.h"

#include "r_local.h"
#include "r_sky.h"
#include "pager_opts.h"  // PAGER: function attributes
#include "i_system.h"
#include "i_timer.h"
#include "m_argv.h"
#include "doomstat.h"
#include "v_video.h"
#include "w_wad.h"
#include "z_zone.h"
#include "deh_main.h"

// PAGER: frame interpolation. The display shows ~26 frames/s but the game
// ticks at 35 Hz, so drawing whole tics makes motion advance 1 or 2 tics per
// frame at random (judder). Instead draw the moment between the previous and
// current tic that matches the time of the frame.
//   -nointerp disables it.
//   -nosectorinterp keeps it for the view, things and weapon but draws
//    doors, lifts and scrolling walls at whole tics, as vanilla does.
boolean r_interpolate = true;
boolean r_interpolate_sectors = true;
fixed_t fractionaltic = FRACUNIT;   // how far we are into the current tic
int     oldleveltime;               // leveltime before the last G_Ticker

void R_InitInterpolation (void)
{
    if (M_CheckParm("-nointerp") || M_CheckParm("-timedemo"))
        r_interpolate = false;

    if (M_CheckParm("-nosectorinterp"))
        r_interpolate_sectors = false;
}

static void R_UpdateFractionalTic (void)
{
    if (netgame)
    {
        // The game state trails the clock by the network delay; go by the
        // clock's phase within the tic.
        fractionaltic = (fixed_t) ((int64_t) I_GetTimeMS() * TICRATE % 1000
                                   * FRACUNIT / 1000);
    }
    else
    {
        // Measured from the tic the game state actually stands at.
        fractionaltic = D_FractionalTic();
    }
}





// Fineangles in the view window's width: the horizontal field of view.
// 2048 is DOOM's 90 degrees. Set with -fov <degrees>.
//
// DOOM's art assumes a frame whose pixels are 1.2 times taller than wide
// (320x200 on a 4:3 monitor). Stretching 320x200 over the Pager's 480x222
// instead makes everything about 1.6 times too wide. A buffer that IS the
// panel can be drawn in the right proportions: keep the vertical field of
// view and widen the horizontal one until the two scales are 1.2 apart
// (R_AspectFOV). On the Pager that is about 117 degrees - the same thing
// widescreen source ports do. The stretched 320x200 build keeps 90.
#define FOV_DEFAULT		2048
#define FOV_MIN_DEGREES		60
#define FOV_MAX_DEGREES		125	// viewangletox clips beyond atan(2)

int			fieldofview = FOV_DEFAULT;



int			viewangleoffset;

// increment every time a check is made
int			validcount = 1;		


lighttable_t*		fixedcolormap;
extern lighttable_t**	walllights;

int			centerx;
int			centery;

fixed_t			centerxfrac;
fixed_t			centeryfrac;

// PAGER: the two axes of the view are scaled independently.
//
// projection is the VERTICAL scale (view rows per map unit at distance 1,
// before detailshift): wall, sprite and plane heights, and every "scale"
// the renderer sorts or lights by. projectionx is the HORIZONTAL one (view
// columns): where things land across the screen. Vanilla has a single
// value because its 320x200 frame is stretched to shape by the display;
// here the buffer is the panel, so the shape has to be drawn in.
//
// The vertical scale is always what a 320x200 frame stretched to the full
// buffer height would give, so the vertical field of view is DOOM's. The
// horizontal one follows fieldofview.
fixed_t			projection;
fixed_t			projectionx;

// just for profiling purposes
int			framecount;	

int			sscount;
int			linecount;
int			loopcount;

fixed_t			viewx;
fixed_t			viewy;
fixed_t			viewz;

angle_t			viewangle;

fixed_t			viewcos;
fixed_t			viewsin;

player_t*		viewplayer;

// 0 = high, 1 = low
int			detailshift;	

//
// precalculated math tables
//
angle_t			clipangle;

// The viewangletox[viewangle + FINEANGLES/4] lookup
// maps the visible view angles to screen X coordinates,
// flattening the arc to a flat projection plane.
// There will be many angles mapped to the same X. 
int			viewangletox[FINEANGLES/2];

// The xtoviewangleangle[] table maps a screen pixel
// to the lowest viewangle that maps back to x ranges
// from clipangle to -clipangle.
angle_t			xtoviewangle[SCREENWIDTH+1];

// The angle of each column for a sky drawn at one scale (r_sky.h)
angle_t			linearskyangle[SCREENWIDTH+1];
r_skymode_t		r_skymode = SKY_LINEAR;

// (r_main.h: [0] DOOM's light tables, [1] the fine ones)
static lighttable_t*	scalelights[2][LIGHTLEVELS][MAXLIGHTSCALE];
static lighttable_t*	zlights[2][LIGHTLEVELS][MAXLIGHTZ];
static lighttable_t*	finebase;
static boolean		finelight;

lighttable_t*		(*scalelight)[MAXLIGHTSCALE] = scalelights[0];
lighttable_t*		scalelightfixed[MAXLIGHTSCALE];
lighttable_t*		(*zlight)[MAXLIGHTZ] = zlights[0];
lighttable_t*		lightbase;

// bumped light from gun blasts
int			extralight;			



void (*colfunc) (void);
void (*basecolfunc) (void);
void (*fuzzcolfunc) (void);
void (*transcolfunc) (void);
void (*spanfunc) (void);



//
// R_AddPointToBox
// Expand a given bbox
// so that it encloses a given point.
//
void
R_AddPointToBox
( int		x,
  int		y,
  fixed_t*	box )
{
    if (x< box[BOXLEFT])
	box[BOXLEFT] = x;
    if (x> box[BOXRIGHT])
	box[BOXRIGHT] = x;
    if (y< box[BOXBOTTOM])
	box[BOXBOTTOM] = y;
    if (y> box[BOXTOP])
	box[BOXTOP] = y;
}


//
// R_PointOnSide
// Traverse BSP (sub) tree,
//  check point against partition plane.
// Returns side 0 (front) or 1 (back).
//
int
R_PointOnSide
( fixed_t	x,
  fixed_t	y,
  node_t*	node )
{
    fixed_t	dx;
    fixed_t	dy;
    fixed_t	left;
    fixed_t	right;
	
    if (!node->dx)
    {
	if (x <= node->x)
	    return node->dy > 0;
	
	return node->dy < 0;
    }
    if (!node->dy)
    {
	if (y <= node->y)
	    return node->dx < 0;
	
	return node->dx > 0;
    }
	
    dx = (x - node->x);
    dy = (y - node->y);
	
    // Try to quickly decide by looking at sign bits.
    if ( (node->dy ^ node->dx ^ dx ^ dy)&0x80000000 )
    {
	if  ( (node->dy ^ dx) & 0x80000000 )
	{
	    // (left is negative)
	    return 1;
	}
	return 0;
    }

    left = FixedMul ( node->dy>>FRACBITS , dx );
    right = FixedMul ( dy , node->dx>>FRACBITS );
	
    if (right < left)
    {
	// front side
	return 0;
    }
    // back side
    return 1;			
}


int
R_PointOnSegSide
( fixed_t	x,
  fixed_t	y,
  seg_t*	line )
{
    fixed_t	lx;
    fixed_t	ly;
    fixed_t	ldx;
    fixed_t	ldy;
    fixed_t	dx;
    fixed_t	dy;
    fixed_t	left;
    fixed_t	right;
	
    lx = line->v1->x;
    ly = line->v1->y;
	
    ldx = line->v2->x - lx;
    ldy = line->v2->y - ly;
	
    if (!ldx)
    {
	if (x <= lx)
	    return ldy > 0;
	
	return ldy < 0;
    }
    if (!ldy)
    {
	if (y <= ly)
	    return ldx < 0;
	
	return ldx > 0;
    }
	
    dx = (x - lx);
    dy = (y - ly);
	
    // Try to quickly decide by looking at sign bits.
    if ( (ldy ^ ldx ^ dx ^ dy)&0x80000000 )
    {
	if  ( (ldy ^ dx) & 0x80000000 )
	{
	    // (left is negative)
	    return 1;
	}
	return 0;
    }

    left = FixedMul ( ldy>>FRACBITS , dx );
    right = FixedMul ( dy , ldx>>FRACBITS );
	
    if (right < left)
    {
	// front side
	return 0;
    }
    // back side
    return 1;			
}


//
// R_PointToAngle
// To get a global angle from cartesian coordinates,
//  the coordinates are flipped until they are in
//  the first octant of the coordinate system, then
//  the y (<=x) is scaled and divided by x to get a
//  tangent (slope) value which is looked up in the
//  tantoangle[] table.

//




angle_t
R_PointToAngle
( fixed_t	x,
  fixed_t	y )
{	
    x -= viewx;
    y -= viewy;
    
    if ( (!x) && (!y) )
	return 0;

    if (x>= 0)
    {
	// x >=0
	if (y>= 0)
	{
	    // y>= 0

	    if (x>y)
	    {
		// octant 0
		return tantoangle[ SlopeDiv(y,x)];
	    }
	    else
	    {
		// octant 1
		return ANG90-1-tantoangle[ SlopeDiv(x,y)];
	    }
	}
	else
	{
	    // y<0
	    y = -y;

	    if (x>y)
	    {
		// octant 8
		return -tantoangle[SlopeDiv(y,x)];
	    }
	    else
	    {
		// octant 7
		return ANG270+tantoangle[ SlopeDiv(x,y)];
	    }
	}
    }
    else
    {
	// x<0
	x = -x;

	if (y>= 0)
	{
	    // y>= 0
	    if (x>y)
	    {
		// octant 3
		return ANG180-1-tantoangle[ SlopeDiv(y,x)];
	    }
	    else
	    {
		// octant 2
		return ANG90+ tantoangle[ SlopeDiv(x,y)];
	    }
	}
	else
	{
	    // y<0
	    y = -y;

	    if (x>y)
	    {
		// octant 4
		return ANG180+tantoangle[ SlopeDiv(y,x)];
	    }
	    else
	    {
		 // octant 5
		return ANG270-1-tantoangle[ SlopeDiv(x,y)];
	    }
	}
    }
    return 0;
}


angle_t
R_PointToAngle2
( fixed_t	x1,
  fixed_t	y1,
  fixed_t	x2,
  fixed_t	y2 )
{	
    viewx = x1;
    viewy = y1;
    
    return R_PointToAngle (x2, y2);
}


fixed_t
R_PointToDist
( fixed_t	x,
  fixed_t	y )
{
    int		angle;
    fixed_t	dx;
    fixed_t	dy;
    fixed_t	temp;
    fixed_t	dist;
    fixed_t     frac;
	
    dx = abs(x - viewx);
    dy = abs(y - viewy);
	
    if (dy>dx)
    {
	temp = dx;
	dx = dy;
	dy = temp;
    }

    // Fix crashes in udm1.wad

    if (dx != 0)
    {
        frac = FixedDiv(dy, dx);
    }
    else
    {
	frac = 0;
    }
	
    angle = (tantoangle[frac>>DBITS]+ANG90) >> ANGLETOFINESHIFT;

    // use as cosine
    dist = FixedDiv (dx, finesine[angle] );	
	
    return dist;
}




//
// R_InitPointToAngle
//
void R_InitPointToAngle (void)
{
    // UNUSED - now getting from tables.c
#if 0
    int	i;
    long	t;
    float	f;
//
// slope (tangent) to angle lookup
//
    for (i=0 ; i<=SLOPERANGE ; i++)
    {
	f = atan( (float)i/SLOPERANGE )/(3.141592657*2);
	t = 0xffffffff*f;
	tantoangle[i] = t;
    }
#endif
}


//
// R_ScaleFromGlobalAngle
// Returns the texture mapping scale
//  for the current line (horizontal span)
//  at the given angle.
// rw_distance must be calculated first.
//
fixed_t R_ScaleFromGlobalAngle (angle_t visangle)
{
    fixed_t		scale;
    angle_t		anglea;
    angle_t		angleb;
    int			sinea;
    int			sineb;
    fixed_t		num;
    int			den;

    // UNUSED
#if 0
{
    fixed_t		dist;
    fixed_t		z;
    fixed_t		sinv;
    fixed_t		cosv;
	
    sinv = finesine[(visangle-rw_normalangle)>>ANGLETOFINESHIFT];	
    dist = FixedDiv (rw_distance, sinv);
    cosv = finecosine[(viewangle-visangle)>>ANGLETOFINESHIFT];
    z = abs(FixedMul (dist, cosv));
    scale = FixedDiv(projection, z);
    return scale;
}
#endif

    anglea = ANG90 + (visangle-viewangle);
    angleb = ANG90 + (visangle-rw_normalangle);

    // both sines are allways positive
    sinea = finesine[anglea>>ANGLETOFINESHIFT];	
    sineb = finesine[angleb>>ANGLETOFINESHIFT];
    num = FixedMul(projection,sineb)<<detailshift;
    den = FixedMul(rw_distance,sinea);

    if (den > num>>16)
    {
	scale = FixedDiv (num, den);

	if (scale > 64*FRACUNIT)
	    scale = 64*FRACUNIT;
	else if (scale < 256)
	    scale = 256;
    }
    else
	scale = 64*FRACUNIT;
	
    return scale;
}



//
// R_InitTables
//
void R_InitTables (void)
{
    // UNUSED: now getting from tables.c
#if 0
    int		i;
    float	a;
    float	fv;
    int		t;
    
    // viewangle tangent table
    for (i=0 ; i<FINEANGLES/2 ; i++)
    {
	a = (i-FINEANGLES/4+0.5)*PI*2/FINEANGLES;
	fv = FRACUNIT*tan (a);
	t = fv;
	finetangent[i] = t;
    }
    
    // finesine table
    for (i=0 ; i<5*FINEANGLES/4 ; i++)
    {
	// OPTIMIZE: mirror...
	a = (i+0.5)*PI*2/FINEANGLES;
	t = FRACUNIT*sin (a);
	finesine[i] = t;
    }
#endif

}



//
// R_InitTextureMapping
//
void R_InitTextureMapping (void)
{
    int			i;
    int			x;
    int			t;
    fixed_t		focallength;
    
    // Use tangent table to generate viewangletox:
    //  viewangletox will give the next greatest x
    //  after the view angle.
    //
    // Calc focallength
    //  so fieldofview angles covers the view width.
    focallength = FixedDiv (centerxfrac,
			    finetangent[FINEANGLES/4+fieldofview/2] );

    // Sprites and flats use a focal length a hair longer than the wall
    // columns do: vanilla has centerxfrac for them and, for walls,
    // focallength, which the tangent table's half-step offset makes 0.08%
    // shorter. Keep exactly that relationship at any field of view. At
    // DOOM's 90 degrees this is centerxfrac itself.
    projectionx = (fixed_t) ((int64_t) centerxfrac
                             * finetangent[FINEANGLES/4+FOV_DEFAULT/2]
                             / finetangent[FINEANGLES/4+fieldofview/2]);
	
    for (i=0 ; i<FINEANGLES/2 ; i++)
    {
	if (finetangent[i] > FRACUNIT*2)
	    t = -1;
	else if (finetangent[i] < -FRACUNIT*2)
	    t = viewwidth+1;
	else
	{
	    t = FixedMul (finetangent[i], focallength);
	    t = (centerxfrac - t+FRACUNIT-1)>>FRACBITS;

	    if (t < -1)
		t = -1;
	    else if (t>viewwidth+1)
		t = viewwidth+1;
	}
	viewangletox[i] = t;
    }
    
    // Scan viewangletox[] to generate xtoviewangle[]:
    //  xtoviewangle will give the smallest view angle
    //  that maps to x.	
    for (x=0;x<=viewwidth;x++)
    {
	i = 0;
	while (viewangletox[i]>x)
	    i++;
	xtoviewangle[x] = (i<<ANGLETOFINESHIFT)-ANG90;

	// For a sky at one scale: 90 degrees of it across the width that
	// DOOM's own 90 degree view takes up here, so tan(fov/2) * 90
	// degrees across the whole view (the scale the other ports use).
	linearskyangle[x] = (angle_t) (int) ((int64_t) (viewwidth - 2*x)
	    * finetangent[FINEANGLES/4+fieldofview/2] * (ANG90 >> FRACBITS)
	    / (2 * viewwidth));
    }
    
    // Take out the fencepost cases from viewangletox.
    for (i=0 ; i<FINEANGLES/2 ; i++)
    {
	t = FixedMul (finetangent[i], focallength);
	t = centerx - t;
	
	if (viewangletox[i] == -1)
	    viewangletox[i] = 0;
	else if (viewangletox[i] == viewwidth+1)
	    viewangletox[i]  = viewwidth;
    }
	
    clipangle = xtoviewangle[0];
}



//
// R_InitLightTables
// Only inits the zlight table,
//  because the scalelight table changes with view size.
//
#define DISTMAP		2

void R_InitLightTables (void)
{
    int		i;
    int		j;
    int		level;
    int		startmap; 	
    int		scale;
    const int	maps = W_LumpLength (W_GetNumForName (DEH_String("COLORMAP"))) / 256;
    const int	special = maps > NUMCOLORMAPS ? maps - NUMCOLORMAPS : 0;

    // What the fine tables point into: 64 light levels' worth of maps and
    // COLORMAP's maps beyond the 32. A frame that uses them is drawn in
    // the panel's colours, from tables of its own with this layout
    // (r_draw.c), and never from these bytes; they hold each of DOOM's
    // maps twice all the same.
    if (finebase == NULL)
    {
	finebase = Z_Malloc ((FINELEVELS + special) * 256, PU_STATIC, NULL);

	for (i=0 ; i<FINELEVELS ; i++)
	    memcpy (finebase + i*256,
		    colormaps + (i * NUMCOLORMAPS / FINELEVELS) * 256, 256);

	if (special)
	    memcpy (finebase + FINELEVELS*256, colormaps + NUMCOLORMAPS*256,
		    special * 256);

	lightbase = colormaps;
    }
    
    // Calculate the light levels to use
    //  for each level / distance combination.
    // (A distance at a time: what it takes off is the same in every row.
    // DOOM's table has a step for every 16 units: each eight times here.)
    for (j=0 ; j<MAXLIGHTZ ; j++)
    {
	const int	doom = j >> (LIGHTZSHIFT_DOOM - LIGHTZSHIFT);
	int		fine;

	scale = FixedDiv ((ORIGWIDTH/2*FRACUNIT), (doom+1)<<LIGHTZSHIFT_DOOM);
	scale >>= LIGHTSCALESHIFT;

	// the same fall, in half levels and for this entry's own distance
	fine = (FixedDiv ((ORIGWIDTH/2*FRACUNIT), (j+1)<<LIGHTZSHIFT)
	        + (1 << (LIGHTSCALESHIFT-1))) >> LIGHTSCALESHIFT;

	for (i=0 ; i< LIGHTLEVELS ; i++)
	{
	    startmap = ((LIGHTLEVELS-1-i)*2)*NUMCOLORMAPS/LIGHTLEVELS;
	    level = startmap - scale/DISTMAP;
	    
	    if (level < 0)
		level = 0;

	    if (level >= NUMCOLORMAPS)
		level = NUMCOLORMAPS-1;

	    zlights[0][i][j] = colormaps + level*256;

	    level = startmap*(FINELEVELS/NUMCOLORMAPS) - fine;

	    if (level < 0)
		level = 0;

	    if (level >= FINELEVELS)
		level = FINELEVELS-1;

	    zlights[1][i][j] = finebase + level*256;
	}
    }
}

lighttable_t* R_LightMap (int n)
{
    if (!finelight)
	return colormaps + n*256;

    return n < NUMCOLORMAPS ? finebase + n*(FINELEVELS/NUMCOLORMAPS)*256
			    : finebase + (FINELEVELS + n - NUMCOLORMAPS)*256;
}



//
// R_SetViewSize
// Do not really change anything here,
//  because it might be in the middle of a refresh.
// The change will take effect next refresh.
//
boolean		setsizeneeded;
int		setblocks;
int		setdetail;


void
R_SetViewSize
( int		blocks,
  int		detail )
{
    setsizeneeded = true;
    setblocks = blocks;
    setdetail = detail;
}


// What draws the columns and the spans of this frame: into the panel's
// image when the frame is drawn there (r_draw.h), otherwise into the
// game's screen, in high or low detail.
static void R_SetDrawers (void)
{
    // light levels that exist only as colours: for a frame drawn in them
    finelight = direct_frame != NULL && r_truelight && r_lightlevels > NUMCOLORMAPS;
    scalelight = scalelights[finelight];
    zlight = zlights[finelight];
    lightbase = finelight ? finebase : colormaps;

    if (direct_frame != NULL)
    {
	const boolean	dither = r_truelight && r_lightdither;

	colfunc = basecolfunc = dither ? R_DrawColumn16D : R_DrawColumn16;
	fuzzcolfunc = R_DrawFuzzColumn16;
	transcolfunc = R_DrawTranslatedColumn16;
	spanfunc = dither ? R_DrawSpan16D : R_DrawSpan16;
    }
    else if (!detailshift)
    {
	colfunc = basecolfunc = R_DrawColumn;
	fuzzcolfunc = R_DrawFuzzColumn;
	transcolfunc = R_DrawTranslatedColumn;
	spanfunc = R_DrawSpan;
    }
    else
    {
	colfunc = basecolfunc = R_DrawColumnLow;
	fuzzcolfunc = R_DrawFuzzColumnLow;
	transcolfunc = R_DrawTranslatedColumnLow;
	spanfunc = R_DrawSpanLow;
    }
}

//
// R_ExecuteSetViewSize
//
void R_ExecuteSetViewSize (void)
{
    fixed_t	cosadj;
    fixed_t	dy;
    fixed_t	fyreal;
    int		i;
    int		j;
    int		level;
    int		startmap; 	
    int		origw;
    int		origh;

    setsizeneeded = false;

    // The view window as the screen-size setting defines it, in 320x200
    // units. R_InitBuffer turns it into buffer pixels: viewwindowx/y,
    // scaledviewwidth and viewheight.
    // (With -sbar hud the size that normally leaves room for the status
    // bar is full height too; ST_DrawHud draws over it.)
    if (setblocks == 11 || (setblocks == 10 && v_barmode == V_BAR_HUD))
    {
	origw = ORIGWIDTH;
	origh = ORIGHEIGHT;
    }
    else
    {
	origw = setblocks*32;
	origh = (setblocks*168/10)&~7;
    }
    
    detailshift = setdetail;

    R_InitBuffer (origw, origh);

    viewwidth = scaledviewwidth>>detailshift;
	
    centery = viewheight/2;
    centerx = viewwidth/2;
    centerxfrac = centerx<<FRACBITS;
    centeryfrac = centery<<FRACBITS;

    // Vanilla: projection = centerxfrac, i.e. half the view width in
    // 320-wide units, and the 200 rows are then stretched to fill the
    // screen. Fold that stretch in. (Exactly centerxfrac at 320x200.)
    projection = (fixed_t) ((int64_t) centerxfrac * (ORIGWIDTH * SCREENHEIGHT)
                            / (SCREENWIDTH * ORIGHEIGHT));
    fyreal = projection<<detailshift;

    R_SetDrawers ();

    // sets projectionx
    R_InitTextureMapping ();
    
    // psprite scales. The weapon is art drawn for a 320-wide view whose
    // half-width is the projection distance: horizontally it follows the
    // horizontal projection, vertically the vertical one, so it keeps the
    // world's proportions.
    pspritescale = FixedDiv (projectionx, (ORIGWIDTH/2)<<FRACBITS);
    pspriteiscale = FixedDiv ((ORIGWIDTH/2)<<FRACBITS, projectionx);
    pspriteyscale = FixedDiv (fyreal, (ORIGWIDTH/2)<<FRACBITS);
    pspriteyiscale = FixedDiv ((ORIGWIDTH/2)<<FRACBITS, fyreal);
    
    // thing clipping
    for (i=0 ; i<viewwidth ; i++)
	screenheightarray[i] = viewheight;
    
    // planes
    for (i=0 ; i<viewheight ; i++)
    {
	dy = ((i-viewheight/2)<<FRACBITS)+FRACUNIT/2;
	dy = abs(dy);
	yslope[i] = FixedDiv (fyreal, dy);
    }
	
    for (i=0 ; i<viewwidth ; i++)
    {
	cosadj = abs(finecosine[xtoviewangle[i]>>ANGLETOFINESHIFT]);
	distscale[i] = FixedDiv (FRACUNIT,cosadj);
    }
    
    // Calculate the light levels to use
    //  for each level / scale combination.
    // Scales are in view rows; light falls off as it would at the scale
    // a full-size 320-wide view (projection 160) gives the same distance.
    for (i=0 ; i< LIGHTLEVELS ; i++)
    {
	startmap = ((LIGHTLEVELS-1-i)*2)*NUMCOLORMAPS/LIGHTLEVELS;
	for (j=0 ; j<MAXLIGHTSCALE ; j++)
	{
#if SCREENHEIGHT == ORIGHEIGHT
	    // vanilla
	    level = startmap - j*SCREENWIDTH/(viewwidth<<detailshift)/DISTMAP;
#else
	    // (rounded: j is already a truncated scale, and truncating
	    // twice would shade the whole view slightly dark)
	    level = startmap
	        - (int) (((int64_t) j * ((ORIGWIDTH/2)<<FRACBITS) + fyreal/2)
	                 / fyreal)/DISTMAP;
#endif
	    
	    if (level < 0)
		level = 0;

	    if (level >= NUMCOLORMAPS)
		level = NUMCOLORMAPS-1;

	    scalelights[0][i][j] = colormaps + level*256;

	    // The fine table: DOOM takes a level off for every two steps
	    // of the scale; a level here is half of one of DOOM's, one for
	    // every step.
#if SCREENHEIGHT == ORIGHEIGHT
	    level = startmap*(FINELEVELS/NUMCOLORMAPS)
		    - j*SCREENWIDTH/(viewwidth<<detailshift);
#else
	    level = startmap*(FINELEVELS/NUMCOLORMAPS)
	        - (int) (((int64_t) j * ((ORIGWIDTH/2)<<FRACBITS) + fyreal/2)
	                 / fyreal);
#endif

	    if (level < 0)
		level = 0;

	    if (level >= FINELEVELS)
		level = FINELEVELS-1;

	    scalelights[1][i][j] = finebase + level*256;
	}
    }
}



//
// R_Init
//



//
// R_AspectFOV
// The field of view at which a full-size view has DOOM's proportions on
// square buffer pixels: horizontal scale = vertical scale / 1.2.
//
// tan(fov/2) = (SCREENWIDTH/2) / (vertical scale / 1.2), with the vertical
// scale (ORIGWIDTH/2) * SCREENHEIGHT / ORIGHEIGHT as in R_ExecuteSetViewSize.
//
int R_AspectFOV (void)
{
    fixed_t	t;
    int		i;

    t = (fixed_t) ((int64_t) FRACUNIT * SCREENWIDTH * 6 * ORIGHEIGHT
                   / (5 * ORIGWIDTH * SCREENHEIGHT));

    for (i = 0 ; i < FINEANGLES/4 - 1 ; i++)
	if (finetangent[FINEANGLES/4 + i] >= t)
	    break;

    i *= 2;

    if (i > FOV_MAX_DEGREES * FINEANGLES / 360)
	i = FOV_MAX_DEGREES * FINEANGLES / 360;

    return i & ~1;
}

void R_Init (void)
{
    int		p;

    R_InitInterpolation ();

#ifdef PAGER_HIRES
    fieldofview = R_AspectFOV ();
#endif

    //!
    // @arg <degrees>
    //
    // Horizontal field of view. 90 is DOOM's; wider shows more to the
    // sides and makes everything proportionally narrower.
    //
    p = M_CheckParmWithArgs ("-fov", 1);

    if (p)
    {
	int deg = atoi (myargv[p+1]);

	if (deg < FOV_MIN_DEGREES)
	    deg = FOV_MIN_DEGREES;
	if (deg > FOV_MAX_DEGREES)
	    deg = FOV_MAX_DEGREES;

	// fine angles, kept even so half of it is exact
	fieldofview = (deg * FINEANGLES / 360) & ~1;
    }

    printf ("R_Init: field of view %d degrees\n",
            (fieldofview * 360 + FINEANGLES/2) / FINEANGLES);

    //!
    // @arg <mode>
    //
    // How the sky is projected: linear (default: one scale all the way
    // across), vanilla (through the walls' perspective, which stretches
    // it sideways towards the edges of the view) or cyl (the inside of a
    // distant cylinder). See r_sky.h.
    //
    p = M_CheckParmWithArgs ("-sky", 1);

    if (p)
    {
	if (!strcasecmp (myargv[p+1], "linear"))
	    r_skymode = SKY_LINEAR;
	else if (!strcasecmp (myargv[p+1], "cyl")
	         || !strcasecmp (myargv[p+1], "cylinder"))
	    r_skymode = SKY_CYLINDER;
	else if (!strcasecmp (myargv[p+1], "vanilla"))
	    r_skymode = SKY_VANILLA;
	else
	    I_Error ("-sky: unknown mode '%s' (vanilla, linear, cyl)",
	             myargv[p+1]);
    }

    R_InitData ();
    printf (".");

    //!
    // Draw the view of a level straight into the panel's image, 16 bits a
    // pixel, instead of into the game's 8-bit screen and from there (see
    // r_draw.h). An experiment: off unless asked for.
    //
    r_direct = M_CheckParm ("-direct") > 0;

    //!
    // With -direct: light levels worked out in the panel's colours instead
    // of taken from COLORMAP, which holds the nearest of the palette's 256
    // (r_draw.h). Not the picture DOOM draws.
    //
    r_truelight = r_direct && M_CheckParm ("-truelight") > 0;

    //!
    // @arg <32|64>
    //
    // With -truelight: how many light levels there are. 64 (the default)
    // is twice DOOM's: about what the panel can show, with 32 levels of
    // red and blue and 64 of green. With them a floor's light follows its
    // distance in steps of 2 map units instead of DOOM's 16.
    //
    r_lightlevels = FINELEVELS;
    p = M_CheckParmWithArgs ("-lightlevels", 1);
    if (p && atoi (myargv[p+1]) <= NUMCOLORMAPS)
	r_lightlevels = NUMCOLORMAPS;

    //!
    // With -truelight: no dither. The panel has fewer levels of a colour
    // than a picture needs to fade evenly; unless this is given, every
    // other pixel is rounded the other way, in a chequerboard.
    //
    r_lightdither = r_truelight && !M_CheckParm ("-nolightdither");

    //!
    // With -direct: fireballs, plasma, smoke, teleport fog and explosions
    // are drawn see-through (r_draw.h).
    //
    r_translucent = r_direct && M_CheckParm ("-translucent") > 0;

    //!
    // With -direct: what is lit by itself in a wall texture stays bright
    // in a dark room (r_draw.h, r_bmaps.c).
    //
    r_brightmaps = r_direct && M_CheckParm ("-brightmaps") > 0;

    R_DirectPalette (NULL);

    R_InitPointToAngle ();
    printf (".");
    R_InitTables ();
    // viewwidth / viewheight / detailLevel are set by the defaults
    printf (".");

    R_SetViewSize (screenblocks, detailLevel);
    R_InitPlanes ();
    printf (".");
    R_InitLightTables ();
    printf (".");
    R_InitSkyMap ();
    R_InitTranslationTables ();
    printf (".");
	
    framecount = 0;
}


//
// R_PointInSubsector
//
subsector_t*
R_PointInSubsector
( fixed_t	x,
  fixed_t	y )
{
    node_t*	node;
    int		side;
    int		nodenum;

    // single subsector is a special case
    if (!numnodes)				
	return subsectors;
		
    nodenum = numnodes-1;

    while (! (nodenum & NF_SUBSECTOR) )
    {
	node = &nodes[nodenum];
	side = R_PointOnSide (x, y, node);
	nodenum = node->children[side];
    }
	
    return &subsectors[nodenum & ~NF_SUBSECTOR];
}



//
// R_SetupFrame
//
void R_SetupFrame (player_t* player)
{		
    int		i;
    
    viewplayer = player;
    extralight = player->extralight;

    if (r_interpolate)
    {
        R_UpdateFractionalTic();
        R_InterpolateTextureOffsets();
    }

    if (r_interpolate
        // the player teleported, or appeared, this tic
        && player->mo->interp == true
        // no tic ran (paused, menu): nothing to interpolate
        && leveltime > oldleveltime)
    {
        viewx = R_LerpFixed(player->mo->oldx, player->mo->x);
        viewy = R_LerpFixed(player->mo->oldy, player->mo->y);

        // (oldviewz is P_PlayerThink's: a player who has left a net game
        // no longer thinks, and their view height stays where it was)
        viewz = playeringame[player - players]
              ? R_LerpFixed(player->oldviewz, player->viewz) : player->viewz;
        viewangle = R_LerpAngle(player->mo->oldangle, player->mo->angle)
                  + viewangleoffset;
    }
    else
    {
        viewx = player->mo->x;
        viewy = player->mo->y;
        viewz = player->viewz;
        viewangle = player->mo->angle + viewangleoffset;
    }
    
    viewsin = finesine[viewangle>>ANGLETOFINESHIFT];
    viewcos = finecosine[viewangle>>ANGLETOFINESHIFT];
	
    sscount = 0;
	
    if (player->fixedcolormap)
    {
	fixedcolormap = R_LightMap (player->fixedcolormap);
	
	walllights = scalelightfixed;

	for (i=0 ; i<MAXLIGHTSCALE ; i++)
	    scalelightfixed[i] = fixedcolormap;
    }
    else
	fixedcolormap = 0;
		
    framecount++;
    validcount++;
}



//
// R_RenderView
//
HOT_FUNC void R_RenderPlayerView (player_t* player)
{	
    R_SetDrawers ();
    R_SetupFrame (player);

    // Clear buffers.
    R_ClearClipSegs ();
    R_ClearDrawSegs ();
    R_ClearPlanes ();
    R_ClearSprites ();
    
    // check for new console commands.
    NetUpdate ();

    // The head node is the last node output.
    R_RenderBSPNode (numnodes-1);
    
    // Check for new console commands.
    NetUpdate ();
    
    R_DrawPlanes ();
    
    // Check for new console commands.
    NetUpdate ();
    
    R_DrawMasked ();

    // Check for new console commands.
    NetUpdate ();				
}
