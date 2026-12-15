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


#ifndef __R_DRAW__
#define __R_DRAW__




extern lighttable_t*	dc_colormap;
extern int		dc_x;
extern int		dc_yl;
extern int		dc_yh;
extern fixed_t		dc_iscale;
extern fixed_t		dc_texturemid;

// first pixel in a column
extern byte*		dc_source;		


// The span blitting interface.
// Hook in assembler or system specific BLT
//  here.
void 	R_DrawColumn (void);

// The view drawn straight into the panel's image (-direct).
//
// A frame is drawn into an 8-bit buffer, the game's screen, and then
// copied into the image the panel is sent: every pixel through the
// palette, to 16 bits, and a quarter turn round, since the panel is
// mounted that way. That pass is a quarter of what a frame costs. With
// -direct, a frame of a level whose view fills the screen is drawn into
// the panel's image to begin with: direct_frame is that image while such
// a frame is drawn, and NULL otherwise. The walls, floors and things come
// through the drawers below and light maps that hold the panel's colours
// (lightmaps16); what is drawn over the view (v_video.c) goes there as
// well. Everything else is drawn as ever: title and intermission, the
// automap, the wipe, a view smaller than the screen, low detail.
//
// The panel shows column x, row y of the game's screen at
// image[x * DIRECT_PITCH + (DIRECT_PITCH-1 - y)]: down a column of the
// screen is backwards along a row of the image.
#include <stdint.h>

#define DIRECT_PITCH	SCREENHEIGHT
#define DIRECT_AT(x,y)	(direct_frame + (x)*DIRECT_PITCH + (DIRECT_PITCH-1 - (y)))

extern boolean		r_direct;	// -direct
extern boolean		r_truelight;	// -truelight (below)
extern int		r_lightlevels;	// with it: 32, or 64 (r_main.h)
extern boolean		r_lightdither;	// with it: every other pixel rounded the other way
extern uint16_t*	direct_frame;
extern byte		direct_index[65536];	// a panel colour's palette entry

// The light maps in the panel's colours: map m of the frame's light tables
// (r_main.h: lightbase) at lightmaps16 + m*256. They are kept for every
// palette of PLAYPAL (the red of pain, the flash of a pickup, the green
// of the suit: fourteen in DOOM), made once, so that a change of palette
// is a change of pointer. I_SetPalette tells which palette is on.
//
// What is in them, for the maps that are light levels:
//
//   - as DOOM has it: the palette entry COLORMAP gives, in the panel's
//     colour. COLORMAP holds, for a colour at a light level, the nearest
//     of the palette's 256, and the nearest is often not near: a wall
//     that darkens with distance changes hue on the way, in steps.
//   - -truelight: the colour itself at that light level, by the rule
//     COLORMAP was made with (a share less of red, green and blue a
//     level), without the detour through the palette, and for 64 levels
//     where COLORMAP has 32 (-lightlevels). The panel has 32 levels of
//     red and blue and 64 of green: every map is there a second time,
//     rounded the other way (lightdither entries further on), and the
//     drawers take the two in a chequerboard (-nolightdither: not). It is
//     not the picture DOOM draws; the spectre, which darkens what is
//     behind it through a light map, then darkens the colour by the same
//     amount (13/16) instead.
//
// The other maps (the invulnerability's white world) are DOOM's either
// way.
extern uint16_t*	lightmaps16;
extern int		lightdither;

void	R_DirectPalette (const byte *palette);

void 	R_DrawColumn16D (void);
void 	R_DrawSpan16D (void);

// -translucent, with -direct: fireballs, plasma, puffs of smoke, the fog of
// a teleport and what a missile leaves when it hits are drawn see-through,
// the things Crispy Doom draws so and by its rule: a frame that is at full
// brightness is added to what is behind it, so that it glows; any other
// covers five eighths of it. (A picture of palette entries cannot be
// mixed; one of colours can, for the few pixels these things have.)
extern boolean		r_translucent;
enum { BLEND_NONE, BLEND_OVER, BLEND_ADD };
void 	R_DrawOverColumn16 (void);
void 	R_DrawAddColumn16 (void);

// -brightmaps, with -direct: in the wall textures that have something lit
// in them (a computer panel's lamps, an exit sign, the eyes of a switch:
// r_bmaps.c), the lit colours are drawn at full brightness whatever the
// light of the room. dc_brightmap says which colours, for the column
// R_DrawBrightColumn16 draws; it costs a look-up a pixel more, on those
// textures only.
extern boolean		r_brightmaps;
extern const byte*	dc_brightmap;
void 	R_DrawBrightColumn16 (void);
void 	R_DrawColumn16 (void);
void 	R_DrawFuzzColumn16 (void);
void 	R_DrawTranslatedColumn16 (void);
void 	R_DrawSpan16 (void);
void 	R_DrawColumnLow (void);

// The Spectre/Invisibility effect.
void 	R_DrawFuzzColumn (void);
void 	R_DrawFuzzColumnLow (void);

// Draw with color translation tables,
//  for player sprite rendering,
//  Green/Red/Blue/Indigo shirts.
void	R_DrawTranslatedColumn (void);
void	R_DrawTranslatedColumnLow (void);

void
R_VideoErase
( unsigned	ofs,
  int		count );

extern int		ds_y;
extern int		ds_x1;
extern int		ds_x2;

extern lighttable_t*	ds_colormap;

extern fixed_t		ds_xfrac;
extern fixed_t		ds_yfrac;
extern fixed_t		ds_xstep;
extern fixed_t		ds_ystep;

// start of a 64*64 tile image
extern byte*		ds_source;		

extern byte*		translationtables;
extern byte*		dc_translation;


// Span blitting for rows, floor/ceiling.
// No Sepctre effect needed.
void 	R_DrawSpan (void);

// Low resolution mode, 160x200?
void 	R_DrawSpanLow (void);


void
R_InitBuffer
( int		width,
  int		height );


// Initialize color translation tables,
//  for player rendering etc.
void	R_InitTranslationTables (void);



// Rendering function.
void R_FillBackScreen (void);

// If the view size is not full screen, draws a border around it.
void R_DrawViewBorder (void);



#endif
