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
//	The actual span/column drawing functions.
//	Here find the main potential for optimization,
//	 e.g. inline assembly, different algorithms.
//




#include "doomdef.h"
#include "deh_main.h"

#include "i_system.h"
#include "z_zone.h"
#include "w_wad.h"

#include "r_local.h"
#include "pager_opts.h"  // PAGER: function attributes for hot code

// Needs access to LFB (guess what).
#include "v_video.h"
#include "i_video.h"
#include "pager_blit.h"

// State.
#include "doomstat.h"


// ?
#define MAXWIDTH			1120
#define MAXHEIGHT			832

// status bar height at bottom of screen
#define SBARHEIGHT		32

//
// All drawing to the view buffer is accomplished in this file.
// The other refresh files only know about ccordinates,
//  not the architecture of the frame buffer.
// Conveniently, the frame buffer is a linear one,
//  and we need only the base address,
//  and the total size == width*height*depth/8.,
//


byte*		viewimage; 
int		viewwidth;
int		scaledviewwidth;
int		viewheight;
int		viewwindowx;
int		viewwindowy; 

// The view window in ORIG (320x200) coordinates. The border art around a
// reduced view is positioned with these; everything above is in buffer
// pixels.
int		origviewwindowx;
int		origviewwindowy;
int		origviewwidth;
int		origviewheight;
byte*		ylookup[MAXHEIGHT]; 
int		columnofs[MAXWIDTH]; 

// Color tables for different players,
//  translate a limited part to another
//  (color ramps used for  suit colors).
//
byte		translations[3][256];	
 
// Backing buffer containing the bezel drawn around the screen and 
// surrounding background.

static byte *background_buffer = NULL;


//
// R_DrawColumn
// Source is the top of the column to scale.
//
lighttable_t*		dc_colormap; 
int			dc_x; 
int			dc_yl; 
int			dc_yh; 
fixed_t			dc_iscale; 
fixed_t			dc_texturemid;

// first pixel in a column (possibly virtual) 
byte*			dc_source;		

// just for profiling 
int			dccount;

//
// A column is a vertical slice/span from a wall texture that,
//  given the DOOM style restrictions on the view orientation,
//  will always have constant z depth.
// Thus a special case loop for very fast rendering can
//  be used. It has also been used with Wolfenstein 3D.
// 
//
// PAGER OPTIMIZATION: Column prefetch
// Prefetch texture data ahead in the inner loop to hide memory latency.
// The texture is accessed via dc_source with frac as index.
// Compile with: -DCOLUMN_PREFETCH_ENABLED
//
HOT_FUNC void R_DrawColumn (void) 
{ 
    int			count; 
    byte*		dest; 
    fixed_t		frac;
    fixed_t		fracstep;	 
    const byte*		source;
    const lighttable_t*	colormap;
 
    count = dc_yh - dc_yl; 

    // Zero length, column does not exceed a pixel.
    if (UNLIKELY(count < 0)) 
	return; 
				 
#ifdef RANGECHECK 
    if ((unsigned)dc_x >= SCREENWIDTH
	|| dc_yl < 0
	|| dc_yh >= SCREENHEIGHT) 
	I_Error ("R_DrawColumn: %i to %i at %i", dc_yl, dc_yh, dc_x); 
#endif 

    // Framebuffer destination address.
    // Use ylookup LUT to avoid multiply with ScreenWidth.
    // Use columnofs LUT for subwindows? 
    dest = ylookup[dc_yl] + columnofs[dc_x];  

    // Determine scaling,
    //  which is the only mapping to be done.
    fracstep = dc_iscale; 
    frac = dc_texturemid + (dc_yl-centery)*fracstep; 

    // The tables are read through locals. A pixel is written through a
    // byte pointer, which may point at anything as far as the language
    // goes, dc_source and dc_colormap themselves included: unless the
    // compiler can prove otherwise it fetches both again for every pixel,
    // and whether it can has changed with code that has nothing to do
    // with drawing (see the notes, 20.8).
    source = dc_source;
    colormap = dc_colormap;

#ifdef COLUMN_PREFETCH_ENABLED
    // Prefetch first texture access
    __builtin_prefetch(&source[(frac>>FRACBITS)&127], 0, 1);
#endif

    // Inner loop that does the actual texture mapping,
    //  e.g. a DDA-lile scaling.
    // This is as fast as it gets.
    do 
    {
#ifdef COLUMN_PREFETCH_ENABLED
	// Prefetch 8 pixels ahead in texture
	if (count > 8)
	    __builtin_prefetch(&source[((frac + (fracstep << 3))>>FRACBITS)&127], 0, 1);
#endif
	// Re-map color indices from wall texture column
	//  using a lighting/special effects LUT.
	*dest = colormap[source[(frac>>FRACBITS)&127]];
	
	dest += SCREENWIDTH; 
	frac += fracstep;
	
    } while (count--); 
} 



// UNUSED.
// Loop unrolled.
#if 0
void R_DrawColumn (void) 
{ 
    int			count; 
    byte*		source;
    byte*		dest;
    byte*		colormap;
    
    unsigned		frac;
    unsigned		fracstep;
    unsigned		fracstep2;
    unsigned		fracstep3;
    unsigned		fracstep4;	 
 
    count = dc_yh - dc_yl + 1; 

    source = dc_source;
    colormap = dc_colormap;		 
    dest = ylookup[dc_yl] + columnofs[dc_x];  
	 
    fracstep = dc_iscale<<9; 
    frac = (dc_texturemid + (dc_yl-centery)*dc_iscale)<<9; 
 
    fracstep2 = fracstep+fracstep;
    fracstep3 = fracstep2+fracstep;
    fracstep4 = fracstep3+fracstep;
	
    while (count >= 8) 
    { 
	dest[0] = colormap[source[frac>>25]]; 
	dest[SCREENWIDTH] = colormap[source[(frac+fracstep)>>25]]; 
	dest[SCREENWIDTH*2] = colormap[source[(frac+fracstep2)>>25]]; 
	dest[SCREENWIDTH*3] = colormap[source[(frac+fracstep3)>>25]];
	
	frac += fracstep4; 

	dest[SCREENWIDTH*4] = colormap[source[frac>>25]]; 
	dest[SCREENWIDTH*5] = colormap[source[(frac+fracstep)>>25]]; 
	dest[SCREENWIDTH*6] = colormap[source[(frac+fracstep2)>>25]]; 
	dest[SCREENWIDTH*7] = colormap[source[(frac+fracstep3)>>25]]; 

	frac += fracstep4; 
	dest += SCREENWIDTH*8; 
	count -= 8;
    } 
	
    while (count > 0)
    { 
	*dest = colormap[source[frac>>25]]; 
	dest += SCREENWIDTH; 
	frac += fracstep; 
	count--;
    } 
}
#endif


HOT_FUNC void R_DrawColumnLow (void) 
{ 
    const byte*		source;
    const lighttable_t*	colormap;
    int			count; 
    byte*		dest; 
    byte*		dest2;
    fixed_t		frac;
    fixed_t		fracstep;	 
    int                 x;
 
    count = dc_yh - dc_yl; 

    // Zero length.
    if (count < 0) 
	return; 
				 
#ifdef RANGECHECK 
    if ((unsigned)dc_x >= SCREENWIDTH
	|| dc_yl < 0
	|| dc_yh >= SCREENHEIGHT)
    {
	
	I_Error ("R_DrawColumn: %i to %i at %i", dc_yl, dc_yh, dc_x);
    }
    //	dccount++; 
#endif 
    // Blocky mode, need to multiply by 2.
    x = dc_x << 1;
    
    dest = ylookup[dc_yl] + columnofs[x];
    dest2 = ylookup[dc_yl] + columnofs[x+1];
    
    fracstep = dc_iscale; 
    frac = dc_texturemid + (dc_yl-centery)*fracstep;
    
    // (through locals: see R_DrawColumn)
    source = dc_source;
    colormap = dc_colormap;

    do 
    {
	// Hack. Does not work corretly.
	*dest2 = *dest = colormap[source[(frac>>FRACBITS)&127]];
	dest += SCREENWIDTH;
	dest2 += SCREENWIDTH;
	frac += fracstep; 

    } while (count--);
}


//
// Spectre/Invisibility.
//
#define FUZZTABLE		50 
#define FUZZOFF	(SCREENWIDTH)


int	fuzzoffset[FUZZTABLE] =
{
    FUZZOFF,-FUZZOFF,FUZZOFF,-FUZZOFF,FUZZOFF,FUZZOFF,-FUZZOFF,
    FUZZOFF,FUZZOFF,-FUZZOFF,FUZZOFF,FUZZOFF,FUZZOFF,-FUZZOFF,
    FUZZOFF,FUZZOFF,FUZZOFF,-FUZZOFF,-FUZZOFF,-FUZZOFF,-FUZZOFF,
    FUZZOFF,-FUZZOFF,-FUZZOFF,FUZZOFF,FUZZOFF,FUZZOFF,FUZZOFF,-FUZZOFF,
    FUZZOFF,-FUZZOFF,FUZZOFF,FUZZOFF,-FUZZOFF,-FUZZOFF,FUZZOFF,
    FUZZOFF,-FUZZOFF,-FUZZOFF,-FUZZOFF,-FUZZOFF,FUZZOFF,FUZZOFF,
    FUZZOFF,FUZZOFF,-FUZZOFF,FUZZOFF,FUZZOFF,-FUZZOFF,FUZZOFF 
}; 

int	fuzzpos = 0; 


//
// Framebuffer postprocessing.
// Creates a fuzzy image by copying pixels
//  from adjacent ones to left and right.
// Used with an all black colormap, this
//  could create the SHADOW effect,
//  i.e. spectres and invisible players.
//
void R_DrawFuzzColumn (void) 
{ 
    int			count; 
    byte*		dest; 
    fixed_t		frac;
    fixed_t		fracstep;	 

    // Adjust borders. Low... 
    if (!dc_yl) 
	dc_yl = 1;

    // .. and high.
    if (dc_yh == viewheight-1) 
	dc_yh = viewheight - 2; 
		 
    count = dc_yh - dc_yl; 

    // Zero length.
    if (count < 0) 
	return; 

#ifdef RANGECHECK 
    if ((unsigned)dc_x >= SCREENWIDTH
	|| dc_yl < 0 || dc_yh >= SCREENHEIGHT)
    {
	I_Error ("R_DrawFuzzColumn: %i to %i at %i",
		 dc_yl, dc_yh, dc_x);
    }
#endif
    
    dest = ylookup[dc_yl] + columnofs[dc_x];

    // Looks familiar.
    fracstep = dc_iscale; 
    frac = dc_texturemid + (dc_yl-centery)*fracstep; 

    // Looks like an attempt at dithering,
    //  using the colormap #6 (of 0-31, a bit
    //  brighter than average).
    do 
    {
	// Lookup framebuffer, and retrieve
	//  a pixel that is either one column
	//  left or right of the current one.
	// Add index from colormap to index.
	*dest = colormaps[6*256+dest[fuzzoffset[fuzzpos]]]; 

	// Clamp table lookup index.
	if (++fuzzpos == FUZZTABLE) 
	    fuzzpos = 0;
	
	dest += SCREENWIDTH;

	frac += fracstep; 
    } while (count--); 
} 

// low detail mode version
 
void R_DrawFuzzColumnLow (void) 
{ 
    int			count; 
    byte*		dest; 
    byte*		dest2; 
    fixed_t		frac;
    fixed_t		fracstep;	 
    int x;

    // Adjust borders. Low... 
    if (!dc_yl) 
	dc_yl = 1;

    // .. and high.
    if (dc_yh == viewheight-1) 
	dc_yh = viewheight - 2; 
		 
    count = dc_yh - dc_yl; 

    // Zero length.
    if (count < 0) 
	return; 

    // low detail mode, need to multiply by 2
    
    x = dc_x << 1;
    
#ifdef RANGECHECK 
    if ((unsigned)x >= SCREENWIDTH
	|| dc_yl < 0 || dc_yh >= SCREENHEIGHT)
    {
	I_Error ("R_DrawFuzzColumn: %i to %i at %i",
		 dc_yl, dc_yh, dc_x);
    }
#endif
    
    dest = ylookup[dc_yl] + columnofs[x];
    dest2 = ylookup[dc_yl] + columnofs[x+1];

    // Looks familiar.
    fracstep = dc_iscale; 
    frac = dc_texturemid + (dc_yl-centery)*fracstep; 

    // Looks like an attempt at dithering,
    //  using the colormap #6 (of 0-31, a bit
    //  brighter than average).
    do 
    {
	// Lookup framebuffer, and retrieve
	//  a pixel that is either one column
	//  left or right of the current one.
	// Add index from colormap to index.
	*dest = colormaps[6*256+dest[fuzzoffset[fuzzpos]]]; 
	*dest2 = colormaps[6*256+dest2[fuzzoffset[fuzzpos]]]; 

	// Clamp table lookup index.
	if (++fuzzpos == FUZZTABLE) 
	    fuzzpos = 0;
	
	dest += SCREENWIDTH;
	dest2 += SCREENWIDTH;

	frac += fracstep; 
    } while (count--); 
} 
 
  
  
 

//
// R_DrawTranslatedColumn
// Used to draw player sprites
//  with the green colorramp mapped to others.
// Could be used with different translation
//  tables, e.g. the lighter colored version
//  of the BaronOfHell, the HellKnight, uses
//  identical sprites, kinda brightened up.
//
byte*	dc_translation;
byte*	translationtables;

void R_DrawTranslatedColumn (void) 
{ 
    const byte*		source;
    const lighttable_t*	colormap;
    const byte*		translation;
    int			count; 
    byte*		dest; 
    fixed_t		frac;
    fixed_t		fracstep;	 
 
    count = dc_yh - dc_yl; 
    if (count < 0) 
	return; 
				 
#ifdef RANGECHECK 
    if ((unsigned)dc_x >= SCREENWIDTH
	|| dc_yl < 0
	|| dc_yh >= SCREENHEIGHT)
    {
	I_Error ( "R_DrawColumn: %i to %i at %i",
		  dc_yl, dc_yh, dc_x);
    }
    
#endif 


    dest = ylookup[dc_yl] + columnofs[dc_x]; 

    // Looks familiar.
    fracstep = dc_iscale; 
    frac = dc_texturemid + (dc_yl-centery)*fracstep; 

    // Here we do an additional index re-mapping.
    // (through locals: see R_DrawColumn)
    source = dc_source;
    colormap = dc_colormap;
    translation = dc_translation;

    do 
    {
	// Translation tables are used
	//  to map certain colorramps to other ones,
	//  used with PLAY sprites.
	// Thus the "green" ramp of the player 0 sprite
	//  is mapped to gray, red, black/indigo. 
	*dest = colormap[translation[source[frac>>FRACBITS]]];
	dest += SCREENWIDTH;
	
	frac += fracstep; 
    } while (count--); 
} 

void R_DrawTranslatedColumnLow (void) 
{ 
    const byte*		source;
    const lighttable_t*	colormap;
    const byte*		translation;
    int			count; 
    byte*		dest; 
    byte*		dest2; 
    fixed_t		frac;
    fixed_t		fracstep;	 
    int                 x;
 
    count = dc_yh - dc_yl; 
    if (count < 0) 
	return; 

    // low detail, need to scale by 2
    x = dc_x << 1;
				 
#ifdef RANGECHECK 
    if ((unsigned)x >= SCREENWIDTH
	|| dc_yl < 0
	|| dc_yh >= SCREENHEIGHT)
    {
	I_Error ( "R_DrawColumn: %i to %i at %i",
		  dc_yl, dc_yh, x);
    }
    
#endif 


    dest = ylookup[dc_yl] + columnofs[x]; 
    dest2 = ylookup[dc_yl] + columnofs[x+1]; 

    // Looks familiar.
    fracstep = dc_iscale; 
    frac = dc_texturemid + (dc_yl-centery)*fracstep; 

    // Here we do an additional index re-mapping.
    // (through locals: see R_DrawColumn)
    source = dc_source;
    colormap = dc_colormap;
    translation = dc_translation;

    do 
    {
	// Translation tables are used
	//  to map certain colorramps to other ones,
	//  used with PLAY sprites.
	// Thus the "green" ramp of the player 0 sprite
	//  is mapped to gray, red, black/indigo. 
	*dest = colormap[translation[source[frac>>FRACBITS]]];
	*dest2 = colormap[translation[source[frac>>FRACBITS]]];
	dest += SCREENWIDTH;
	dest2 += SCREENWIDTH;
	
	frac += fracstep; 
    } while (count--); 
} 




//
// R_InitTranslationTables
// Creates the translation tables to map
//  the green color ramp to gray, brown, red.
// Assumes a given structure of the PLAYPAL.
// Could be read from a lump instead.
//
void R_InitTranslationTables (void)
{
    int		i;
	
    translationtables = Z_Malloc (256*3, PU_STATIC, 0);
    
    // translate just the 16 green colors
    for (i=0 ; i<256 ; i++)
    {
	if (i >= 0x70 && i<= 0x7f)
	{
	    // map green ramp to gray, brown, red
	    translationtables[i] = 0x60 + (i&0xf);
	    translationtables [i+256] = 0x40 + (i&0xf);
	    translationtables [i+512] = 0x20 + (i&0xf);
	}
	else
	{
	    // Keep all other colors as is.
	    translationtables[i] = translationtables[i+256] 
		= translationtables[i+512] = i;
	}
    }
}




// The index into a 64x64 flat from a span's packed position (see
// R_DrawSpan): x from the top six bits into the low six, y from bits 10 to
// 15 into the six above. Written as a bit-field insertion where the
// processor has an instruction for one (MIPS32 release 2: ins), which makes
// it three instructions a pixel where two shifts, a mask and an or are
// four.
#if defined(__mips_isa_rev) && __mips_isa_rev >= 2 && defined(__MIPSEL__)
static inline unsigned SpanSpot(unsigned position)
{
    union
    {
        unsigned v;
        struct { unsigned x : 6, y : 6; } f;
    } s;

    s.v = position >> 26;
    s.f.y = position >> 10;

    return s.v;
}
#else
#define SpanSpot(position) (((position) >> 26) | (((position) >> 4) & 0x0fc0))
#endif

//
// The view drawn straight into the panel's image (r_draw.h)
//
boolean		r_direct;
boolean		r_truelight;
int		r_lightlevels = NUMCOLORMAPS;
boolean		r_lightdither;
boolean		r_translucent;
boolean		r_brightmaps;
const byte*	dc_brightmap;
uint16_t*	direct_frame;
uint16_t*	lightmaps16;
int		lightdither;
byte		direct_index[65536];

// A set of light maps for each palette of PLAYPAL, and one more for a
// palette that is none of them
static uint16_t*	lightsets;
static int		setsize;	// entries in a set
static int		setlevels;	// of its maps, the light levels come first: 32 or 64
static int		setspecial;	// ... then COLORMAP's maps beyond its 32
static int		numsets;	// palettes in PLAYPAL
static int		setgamma = -1;	// the gamma they were made with
static int		playpal;	// the lump

// What a spectre does to the pixel above or below, in the image: the
// neighbour down a column of the screen is the one before in the image.
static int	fuzzoffset16[FUZZTABLE];

// A colour on the panel. Rounding 0, as pager_blit.c has it: what the
// panel has no bits for is dropped. Rounding 1 and 2, the two of a
// dither: a colour's place between two of the panel's levels (31 steps of
// red and blue to 255, 63 of green) is rounded up from a quarter of the
// way in one and from three quarters in the other, so that the two side
// by side come out at the colour, where dropping bits is darker by half a
// step on average, which in a dark picture is some 8 %.
static inline uint16_t R_Colour565 (int r, int g, int b, int rounding)
{
    if (rounding)
    {
	const int	up = rounding == 1 ? 191 : 63;

	r = (r*31 + up) / 255;
	g = (g*63 + up) / 255;
	b = (b*31 + up) / 255;

	return (r << 11) | (g << 5) | b;
    }

    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}

// ... of a colour as the game has it: DOOM's gamma, then the tuning for
// the panel, if any (i_video.c), as the palette's colours get them.
static uint16_t R_PanelColour (int r, int g, int b, int rounding)
{
    const byte*	gamma = gammatable[usegamma];

    r = gamma[r];
    g = gamma[g];
    b = gamma[b];
    I_TuneColour (&r, &g, &b);

    return R_Colour565 (r, g, b, rounding);
}

// The light maps for one palette (768 bytes as PLAYPAL holds them).
static void R_MakeLightSet (uint16_t *set, const byte *palette)
{
    const int	maps = setlevels + setspecial;
    const int	variants = lightdither ? 2 : 1;
    uint16_t	pal[256];
    int		i;
    int		m;
    int		v;

    for (i=0 ; i<256 ; i++)
	pal[i] = R_PanelColour (palette[3*i], palette[3*i+1], palette[3*i+2], 0);

    if (!r_truelight)
    {
	// DOOM's: whatever COLORMAP says, in the panel's colours
	for (i=0 ; i<maps*256 ; i++)
	    set[i] = pal[colormaps[i]];

	return;
    }

    for (v=0 ; v<variants ; v++)
    {
	uint16_t*	out = set + v*maps*256;
	const int	rounding = variants == 1 ? 0 : v + 1;

	// The light levels worked out: a share less a level, rounded as
	// the tool that made COLORMAP rounded, and then the gamma that
	// the palette's own colours get.
	for (m=0 ; m<setlevels ; m++)
	{
	    const int	light = setlevels - m;
	    const int	half = setlevels / 2;

	    for (i=0 ; i<256 ; i++)
	    {
		const int	r = (palette[3*i] * light + half) / setlevels;
		const int	g = (palette[3*i+1] * light + half) / setlevels;
		const int	b = (palette[3*i+2] * light + half) / setlevels;

		out[m*256 + i] = R_PanelColour (r, g, b, rounding);
	    }
	}

	// the rest as COLORMAP has them
	for (i=0 ; i<setspecial*256 ; i++)
	    out[setlevels*256 + i] = pal[colormaps[NUMCOLORMAPS*256 + i]];
    }
}

// The palette that is on from now (I_SetPalette): its set of light maps,
// and the way back from a colour to an entry of the palette, for the
// spectre as DOOM draws it. (Every pixel of a frame is then a colour of
// the palette, drawn through these maps or through the palette itself.
// Where two entries are one colour on the panel, the lower is taken.)
void R_DirectPalette (const byte *palette)
{
    const byte*		base;
    int			i;
    int			n;

    if (!r_direct || colormaps == NULL)
	return;

    if (lightsets == NULL)
    {
	const int	maps = W_LumpLength (W_GetNumForName (DEH_String("COLORMAP"))) / 256;

	playpal = W_GetNumForName (DEH_String("PLAYPAL"));
	numsets = W_LumpLength (playpal) / 768;

	// the layout: DOOM's, or the light levels there are with -truelight
	setlevels = r_truelight ? r_lightlevels : NUMCOLORMAPS;
	setspecial = maps > NUMCOLORMAPS ? maps - NUMCOLORMAPS : 0;
	setsize = (setlevels + setspecial) * 256;
	lightdither = r_truelight && r_lightdither ? setsize : 0;
	if (lightdither)
	    setsize *= 2;

	// (not from the zone: a megabyte with everything on)
	lightsets = malloc ((numsets + 1) * setsize * sizeof(*lightsets));
	if (lightsets == NULL)
	    I_Error ("R_DirectPalette: no memory for %d sets of light maps", numsets + 1);

	for (i=0 ; i<FUZZTABLE ; i++)
	    fuzzoffset16[i] = fuzzoffset[i] > 0 ? -1 : 1;
    }

    base = W_CacheLumpNum (playpal, PU_CACHE);

    if (setgamma != usegamma)
    {
	setgamma = usegamma;

	for (n=0 ; n<numsets ; n++)
	    R_MakeLightSet (lightsets + n*setsize, base + n*768);
    }

    if (palette == NULL)
	palette = base;

    if (palette >= base && palette < base + numsets*768
	&& (palette - base) % 768 == 0)
    {
	n = (palette - base) / 768;
    }
    else
    {
	// not one of PLAYPAL's: made for the occasion
	n = numsets;
	R_MakeLightSet (lightsets + n*setsize, palette);
    }

    lightmaps16 = lightsets + n*setsize;

    for (i=255 ; i>=0 ; i--)
	direct_index[R_PanelColour (palette[3*i], palette[3*i+1],
				    palette[3*i+2], 0)] = i;
}

// R_DrawColumn, into the image. Down the column is backwards along a row
// of the image, so the pixels of a column lie next to each other here
// (in the 8-bit buffer they are a screen's width apart).
HOT_FUNC void R_DrawColumn16 (void) 
{ 
    int			count; 
    uint16_t*		dest; 
    fixed_t		frac;
    fixed_t		fracstep;	 
    const byte*		source;
    const uint16_t*	map;
 
    count = dc_yh - dc_yl; 

    if (UNLIKELY(count < 0)) 
	return; 
				 
#ifdef RANGECHECK 
    if ((unsigned)dc_x >= SCREENWIDTH
	|| dc_yl < 0
	|| dc_yh >= SCREENHEIGHT) 
	I_Error ("R_DrawColumn16: %i to %i at %i", dc_yl, dc_yh, dc_x); 
#endif 

    dest = DIRECT_AT(dc_x, dc_yl);

    fracstep = dc_iscale; 
    frac = dc_texturemid + (dc_yl-centery)*fracstep; 

    // (through locals: see R_DrawColumn)
    source = dc_source;
    map = lightmaps16 + (dc_colormap - lightbase);

    do 
    {
	*dest-- = PAL16(map, source[(frac>>FRACBITS)&127]);
	frac += fracstep;
	
    } while (count--); 
} 

// R_DrawColumn16 with every light map in its two roundings (r_draw.h),
// taken in a chequerboard: this pixel one, the next one down the other,
// and the other way round in the next column. Two pixels a turn, each
// through its own map: a pixel costs what it costs in R_DrawColumn16.
HOT_FUNC void R_DrawColumn16D (void) 
{ 
    int			count; 
    uint16_t*		dest; 
    fixed_t		frac;
    fixed_t		fracstep;	 
    const byte*		source;
    const uint16_t*	map0;
    const uint16_t*	map1;
    int			odd;
 
    count = dc_yh - dc_yl; 

    if (UNLIKELY(count < 0)) 
	return; 
				 
#ifdef RANGECHECK 
    if ((unsigned)dc_x >= SCREENWIDTH
	|| dc_yl < 0
	|| dc_yh >= SCREENHEIGHT) 
	I_Error ("R_DrawColumn16D: %i to %i at %i", dc_yl, dc_yh, dc_x); 
#endif 

    dest = DIRECT_AT(dc_x, dc_yl);

    fracstep = dc_iscale; 
    frac = dc_texturemid + (dc_yl-centery)*fracstep; 

    source = dc_source;
    map0 = lightmaps16 + (dc_colormap - lightbase);
    map1 = map0 + lightdither;

    if ((dc_x + dc_yl) & 1)
    {
	const uint16_t*	swap = map0;

	map0 = map1;
	map1 = swap;
    }

    // pairs of pixels, and one more if their number is odd
    count++;
    odd = count & 1;

    for (count >>= 1 ; count ; count--)
    {
	dest[0] = PAL16(map0, source[(frac>>FRACBITS)&127]);
	frac += fracstep;
	dest[-1] = PAL16(map1, source[(frac>>FRACBITS)&127]);
	frac += fracstep;

	dest -= 2;
    }

    if (odd)
	dest[0] = PAL16(map0, source[(frac>>FRACBITS)&127]);
} 

// A column of a wall texture in which some colours are lit by themselves
// (r_draw.h: -brightmaps): those through the map of full brightness, the
// rest through the light map of the column. With the dither, each of the
// two in its two roundings, in the chequerboard of R_DrawColumn16D
// (without it lightdither is 0 and the two are one).
HOT_FUNC void R_DrawBrightColumn16 (void) 
{ 
    int			count; 
    uint16_t*		dest; 
    fixed_t		frac;
    fixed_t		fracstep;	 
    const byte*		source;
    const byte*		bright;
    const uint16_t*	map0;
    const uint16_t*	map1;
    const uint16_t*	full0;
    const uint16_t*	full1;
    int			odd;
    unsigned		c;
 
    count = dc_yh - dc_yl; 

    if (UNLIKELY(count < 0)) 
	return; 

    dest = DIRECT_AT(dc_x, dc_yl);

    fracstep = dc_iscale; 
    frac = dc_texturemid + (dc_yl-centery)*fracstep; 

    source = dc_source;
    bright = dc_brightmap;
    map0 = lightmaps16 + (dc_colormap - lightbase);
    map1 = map0 + lightdither;
    full0 = lightmaps16;
    full1 = full0 + lightdither;

    if ((dc_x + dc_yl) & 1)
    {
	const uint16_t*	swap = map0;

	map0 = map1;
	map1 = swap;
	swap = full0;
	full0 = full1;
	full1 = swap;
    }

    count++;
    odd = count & 1;

    for (count >>= 1 ; count ; count--)
    {
	c = source[(frac>>FRACBITS)&127];
	dest[0] = PAL16(bright[c] ? full0 : map0, c);
	frac += fracstep;
	c = source[(frac>>FRACBITS)&127];
	dest[-1] = PAL16(bright[c] ? full1 : map1, c);
	frac += fracstep;

	dest -= 2;
    }

    if (odd)
    {
	c = source[(frac>>FRACBITS)&127];
	dest[0] = PAL16(bright[c] ? full0 : map0, c);
    }
} 

// The average of two of the panel's colours, red, green and blue each,
// without taking them apart
#define AVG565(a, b)	(((((a) ^ (b)) & 0xF7DE) >> 1) + ((a) & (b)))

// A column of a thing that covers five eighths of what is behind it
// (r_draw.h: -translucent).
void R_DrawOverColumn16 (void) 
{ 
    int			count; 
    uint16_t*		dest; 
    fixed_t		frac;
    fixed_t		fracstep;	 
    const byte*		source;
    const uint16_t*	map;
 
    count = dc_yh - dc_yl; 

    if (count < 0) 
	return; 

    dest = DIRECT_AT(dc_x, dc_yl);

    fracstep = dc_iscale; 
    frac = dc_texturemid + (dc_yl-centery)*fracstep; 

    source = dc_source;
    map = lightmaps16 + (dc_colormap - lightbase);

    do 
    {
	const unsigned	fg = PAL16(map, source[(frac>>FRACBITS)&127]) & 0xFFFF;
	const unsigned	bg = *dest;
	const unsigned	half = AVG565(fg, bg);
	const unsigned	most = AVG565(fg, half);	// three quarters

	*dest-- = AVG565(most, half);
	frac += fracstep;
	
    } while (count--); 
} 

// A column of a thing that glows: its colour added to what is behind it,
// red, green and blue each up to the panel's most. (Red and blue in one
// word and green in another, so that what runs over shows as a bit above
// each and does not run into the next.)
void R_DrawAddColumn16 (void) 
{ 
    int			count; 
    uint16_t*		dest; 
    fixed_t		frac;
    fixed_t		fracstep;	 
    const byte*		source;
    const uint16_t*	map;
 
    count = dc_yh - dc_yl; 

    if (count < 0) 
	return; 

    dest = DIRECT_AT(dc_x, dc_yl);

    fracstep = dc_iscale; 
    frac = dc_texturemid + (dc_yl-centery)*fracstep; 

    source = dc_source;
    map = lightmaps16 + (dc_colormap - lightbase);

    do 
    {
	const unsigned	fg = PAL16(map, source[(frac>>FRACBITS)&127]) & 0xFFFF;
	const unsigned	bg = *dest;
	unsigned	rb = (fg & 0xF81F) + (bg & 0xF81F);
	unsigned	g = (fg & 0x07E0) + (bg & 0x07E0);
	unsigned	over;

	over = rb & 0x10020;
	rb |= over - (over >> 5);
	over = g & 0x0800;
	g |= over - (over >> 6);

	*dest-- = (rb & 0xF81F) | (g & 0x07E0);
	frac += fracstep;
	
    } while (count--); 
} 

void R_DrawFuzzColumn16 (void) 
{ 
    int			count; 
    uint16_t*		dest; 
    const uint16_t*	map;

    // Adjust borders. Low... 
    if (!dc_yl) 
	dc_yl = 1;

    // .. and high.
    if (dc_yh == viewheight-1) 
	dc_yh = viewheight - 2; 
		 
    count = dc_yh - dc_yl; 

    // Zero length.
    if (count < 0) 
	return; 

#ifdef RANGECHECK 
    if ((unsigned)dc_x >= SCREENWIDTH
	|| dc_yl < 0 || dc_yh >= SCREENHEIGHT)
    {
	I_Error ("R_DrawFuzzColumn16: %i to %i at %i",
		 dc_yl, dc_yh, dc_x);
    }
#endif
    
    dest = DIRECT_AT(dc_x, dc_yl);
    map = lightmaps16 + 6*256;

    if (r_truelight)
    {
	// The picture is not made of the palette's colours: the
	// neighbour's colour itself, at light map 6's 26/32, which is an
	// eighth and a sixteenth less of red, green and blue.
	do 
	{
	    const unsigned	c = dest[fuzzoffset16[fuzzpos]];

	    *dest = c - ((c >> 3) & 0x18E3) - ((c >> 4) & 0x0861);

	    if (++fuzzpos == FUZZTABLE) 
		fuzzpos = 0;
	
	    dest--;
	} while (count--); 

	return;
    }

    do 
    {
	// the neighbour's colour, back to its palette entry, through
	// light map 6 as ever
	*dest = PAL16(map, direct_index[dest[fuzzoffset16[fuzzpos]]]);

	// Clamp table lookup index.
	if (++fuzzpos == FUZZTABLE) 
	    fuzzpos = 0;
	
	dest--;
    } while (count--); 
} 

void R_DrawTranslatedColumn16 (void) 
{ 
    const byte*		source;
    const uint16_t*	map;
    const byte*		translation;
    int			count; 
    uint16_t*		dest; 
    fixed_t		frac;
    fixed_t		fracstep;	 
 
    count = dc_yh - dc_yl; 
    if (count < 0) 
	return; 
				 
#ifdef RANGECHECK 
    if ((unsigned)dc_x >= SCREENWIDTH
	|| dc_yl < 0
	|| dc_yh >= SCREENHEIGHT)
    {
	I_Error ( "R_DrawTranslatedColumn16: %i to %i at %i",
		  dc_yl, dc_yh, dc_x);
    }
#endif 

    dest = DIRECT_AT(dc_x, dc_yl);

    fracstep = dc_iscale; 
    frac = dc_texturemid + (dc_yl-centery)*fracstep; 

    source = dc_source;
    map = lightmaps16 + (dc_colormap - lightbase);
    translation = dc_translation;

    do 
    {
	*dest-- = PAL16(map, translation[source[frac>>FRACBITS]]);
	frac += fracstep; 
    } while (count--); 
} 


//
// R_DrawSpan 
// With DOOM style restrictions on view orientation,
//  the floors and ceilings consist of horizontal slices
//  or spans with constant z depth.
// However, rotation around the world z axis is possible,
//  thus this mapping, while simpler and faster than
//  perspective correct texture mapping, has to traverse
//  the texture at an angle in all but a few cases.
// In consequence, flats are not stored by column (like walls),
//  and the inner loop has to step in texture space u and v.
//
int			ds_y; 
int			ds_x1; 
int			ds_x2;

lighttable_t*		ds_colormap; 

fixed_t			ds_xfrac; 
fixed_t			ds_yfrac; 
fixed_t			ds_xstep; 
fixed_t			ds_ystep;

// start of a 64*64 tile image 
byte*			ds_source;	

// just for profiling
int			dscount;


//
// Draws the actual span.
HOT_FUNC void R_DrawSpan (void) 
{ 
    const byte *source;
    const lighttable_t *colormap;
    unsigned int position, step;
    byte *dest;
    int count;
    int spot;

#ifdef RANGECHECK
    if (ds_x2 < ds_x1
	|| ds_x1<0
	|| ds_x2>=SCREENWIDTH
	|| (unsigned)ds_y>SCREENHEIGHT)
    {
	I_Error( "R_DrawSpan: %i to %i at %i",
		 ds_x1,ds_x2,ds_y);
    }
//	dscount++;
#endif

    // Pack position and step variables into a single 32-bit integer,
    // with x in the top 16 bits and y in the bottom 16 bits.  For
    // each 16-bit part, the top 6 bits are the integer part and the
    // bottom 10 bits are the fractional part of the pixel position.

    position = ((ds_xfrac << 10) & 0xffff0000)
             | ((ds_yfrac >> 6)  & 0x0000ffff);
    step = ((ds_xstep << 10) & 0xffff0000)
         | ((ds_ystep >> 6)  & 0x0000ffff);

    dest = ylookup[ds_y] + columnofs[ds_x1];

    // We do not check for zero spans here?
    count = ds_x2 - ds_x1;

    // (through locals: see R_DrawColumn)
    source = ds_source;
    colormap = ds_colormap;

    do
    {
	// Calculate current texture index in u,v.
        spot = SpanSpot(position);

	// Lookup pixel from flat texture tile,
	//  re-index using light/colormap.
	*dest++ = colormap[source[spot]];

        position += step;

    } while (count--);
}



// R_DrawSpan, into the image: along a row of the screen is from one row
// of the image to the next.
HOT_FUNC void R_DrawSpan16 (void) 
{ 
    const byte *source;
    const uint16_t *map;
    unsigned int position, step;
    uint16_t *dest;
    int count;
    int spot;

#ifdef RANGECHECK
    if (ds_x2 < ds_x1
	|| ds_x1<0
	|| ds_x2>=SCREENWIDTH
	|| (unsigned)ds_y>SCREENHEIGHT)
    {
	I_Error( "R_DrawSpan16: %i to %i at %i",
		 ds_x1,ds_x2,ds_y);
    }
#endif

    position = ((ds_xfrac << 10) & 0xffff0000)
             | ((ds_yfrac >> 6)  & 0x0000ffff);
    step = ((ds_xstep << 10) & 0xffff0000)
         | ((ds_ystep >> 6)  & 0x0000ffff);

    dest = DIRECT_AT(ds_x1, ds_y);

    count = ds_x2 - ds_x1;

    // (through locals: see R_DrawColumn)
    source = ds_source;
    map = lightmaps16 + (ds_colormap - lightbase);

    do
    {
        spot = SpanSpot(position);

	*dest = PAL16(map, source[spot]);
	dest += DIRECT_PITCH;

        position += step;

    } while (count--);
}

// R_DrawSpan16 with the two roundings of the light map in a chequerboard
// (R_DrawColumn16D): this pixel one, the next along the row the other.
HOT_FUNC void R_DrawSpan16D (void) 
{ 
    const byte *source;
    const uint16_t *map0;
    const uint16_t *map1;
    unsigned int position, step;
    uint16_t *dest;
    int count;
    int odd;
    int spot;

#ifdef RANGECHECK
    if (ds_x2 < ds_x1
	|| ds_x1<0
	|| ds_x2>=SCREENWIDTH
	|| (unsigned)ds_y>SCREENHEIGHT)
    {
	I_Error( "R_DrawSpan16D: %i to %i at %i",
		 ds_x1,ds_x2,ds_y);
    }
#endif

    position = ((ds_xfrac << 10) & 0xffff0000)
             | ((ds_yfrac >> 6)  & 0x0000ffff);
    step = ((ds_xstep << 10) & 0xffff0000)
         | ((ds_ystep >> 6)  & 0x0000ffff);

    dest = DIRECT_AT(ds_x1, ds_y);

    source = ds_source;
    map0 = lightmaps16 + (ds_colormap - lightbase);
    map1 = map0 + lightdither;

    if ((ds_x1 + ds_y) & 1)
    {
	const uint16_t*	swap = map0;

	map0 = map1;
	map1 = swap;
    }

    count = ds_x2 - ds_x1 + 1;
    odd = count & 1;

    for (count >>= 1 ; count ; count--)
    {
        spot = SpanSpot(position);
	dest[0] = PAL16(map0, source[spot]);
        position += step;

        spot = SpanSpot(position);
	dest[DIRECT_PITCH] = PAL16(map1, source[spot]);
        position += step;

	dest += 2*DIRECT_PITCH;
    }

    if (odd)
    {
        spot = SpanSpot(position);
	dest[0] = PAL16(map0, source[spot]);
    }
}

// UNUSED.
// Loop unrolled by 4.
#if 0
void R_DrawSpan (void) 
{ 
    unsigned	position, step;

    byte*	source;
    byte*	colormap;
    byte*	dest;
    
    unsigned	count;
    usingned	spot; 
    unsigned	value;
    unsigned	temp;
    unsigned	xtemp;
    unsigned	ytemp;
		
    position = ((ds_xfrac<<10)&0xffff0000) | ((ds_yfrac>>6)&0xffff);
    step = ((ds_xstep<<10)&0xffff0000) | ((ds_ystep>>6)&0xffff);
		
    source = ds_source;
    colormap = ds_colormap;
    dest = ylookup[ds_y] + columnofs[ds_x1];	 
    count = ds_x2 - ds_x1 + 1; 
	
    while (count >= 4) 
    { 
	ytemp = position>>4;
	ytemp = ytemp & 4032;
	xtemp = position>>26;
	spot = xtemp | ytemp;
	position += step;
	dest[0] = colormap[source[spot]]; 

	ytemp = position>>4;
	ytemp = ytemp & 4032;
	xtemp = position>>26;
	spot = xtemp | ytemp;
	position += step;
	dest[1] = colormap[source[spot]];
	
	ytemp = position>>4;
	ytemp = ytemp & 4032;
	xtemp = position>>26;
	spot = xtemp | ytemp;
	position += step;
	dest[2] = colormap[source[spot]];
	
	ytemp = position>>4;
	ytemp = ytemp & 4032;
	xtemp = position>>26;
	spot = xtemp | ytemp;
	position += step;
	dest[3] = colormap[source[spot]]; 
		
	count -= 4;
	dest += 4;
    } 
    while (count > 0) 
    { 
	ytemp = position>>4;
	ytemp = ytemp & 4032;
	xtemp = position>>26;
	spot = xtemp | ytemp;
	position += step;
	*dest++ = colormap[source[spot]]; 
	count--;
    } 
} 
#endif


//
// Again..
//
HOT_FUNC void R_DrawSpanLow (void)
{
    const byte *source;
    const lighttable_t *colormap;
    unsigned int position, step;
    unsigned int xtemp, ytemp;
    byte *dest;
    int count;
    int spot;

#ifdef RANGECHECK
    if (ds_x2 < ds_x1
	|| ds_x1<0
	|| ds_x2>=SCREENWIDTH
	|| (unsigned)ds_y>SCREENHEIGHT)
    {
	I_Error( "R_DrawSpan: %i to %i at %i",
		 ds_x1,ds_x2,ds_y);
    }
//	dscount++; 
#endif

    position = ((ds_xfrac << 10) & 0xffff0000)
             | ((ds_yfrac >> 6)  & 0x0000ffff);
    step = ((ds_xstep << 10) & 0xffff0000)
         | ((ds_ystep >> 6)  & 0x0000ffff);

    count = (ds_x2 - ds_x1);

    // Blocky mode, need to multiply by 2.
    ds_x1 <<= 1;
    ds_x2 <<= 1;

    dest = ylookup[ds_y] + columnofs[ds_x1];

    // (through locals: see R_DrawColumn)
    source = ds_source;
    colormap = ds_colormap;

    do
    {
	// Calculate current texture index in u,v.
        ytemp = (position >> 4) & 0x0fc0;
        xtemp = (position >> 26);
        spot = xtemp | ytemp;

	// Lowres/blocky mode does it twice,
	//  while scale is adjusted appropriately.
	*dest++ = colormap[source[spot]];
	*dest++ = colormap[source[spot]];

	position += step;

    } while (count--);
}

//
// R_InitBuffer 
// Creats lookup tables that avoid
//  multiplies and other hazzles
//  for getting the framebuffer address
//  of a pixel to draw.
//
// width and height are the view window in ORIG (320x200) units, as the
// screen-size setting defines it; the window actually drawn is that
// rectangle mapped through the full-screen layout, so border art placed
// in ORIG coordinates lines up with it exactly.
//
void
R_InitBuffer
( int		width,
  int		height ) 
{ 
    int		i; 

    // Handle resize,
    //  e.g. smaller view windows
    //  with border and/or status bar.
    origviewwidth = width;
    origviewheight = height;
    origviewwindowx = (ORIGWIDTH-width) >> 1;

    if (width == ORIGWIDTH)
	origviewwindowy = 0;
    else
	origviewwindowy = (ORIGHEIGHT-SBARHEIGHT-height) >> 1;

    viewwindowx = STRETCH_X(origviewwindowx);
    viewwindowy = STRETCH_Y(origviewwindowy);
    scaledviewwidth = STRETCH_X(origviewwindowx + width) - viewwindowx;
    viewheight = STRETCH_Y(origviewwindowy + height) - viewwindowy;

    // Full width above the status bar: reach down to the bar exactly. The
    // bar is 35 rows when stretched, 32 at native size (-sbar 1x).
    if (width == ORIGWIDTH && height != ORIGHEIGHT)
	viewheight = V_BarTop();

    // Column offset. For windows.
    for (i=0 ; i<scaledviewwidth ; i++)
	columnofs[i] = viewwindowx + i;

    // Preclaculate all row offsets.
    for (i=0 ; i<viewheight ; i++)
	ylookup[i] = I_VideoBuffer + (i+viewwindowy)*SCREENWIDTH; 
} 
 
 


//
// R_FillBackScreen
// Fills the back screen with a pattern
//  for variable screen sizes
// Also draws a beveled edge.
//
void R_FillBackScreen (void) 
{ 
    byte*	src;
    int		x;
    int		y; 
    patch_t*	patch;

    // DOOM border patch.
    char       *name1 = DEH_String("FLOOR7_2");

    // DOOM II border patch.
    char *name2 = DEH_String("GRNROCK");

    char *name;

    // If we are running full screen, there is no need to do any of this,
    // and the background buffer can be freed if it was previously in use.

    if (scaledviewwidth == SCREENWIDTH)
    {
        if (background_buffer != NULL)
        {
            Z_Free(background_buffer);
            background_buffer = NULL;
        }

	return;
    }

    // Allocate the background buffer if necessary
	
    if (background_buffer == NULL)
    {
        background_buffer = Z_Malloc(SCREENWIDTH * SCREENHEIGHT,
                                     PU_STATIC, NULL);
    }

    if (gamemode == commercial)
	name = name2;
    else
	name = name1;
    
    src = W_CacheLumpName(name, PU_CACHE); 

    // (all rows: where the status bar starts depends on -sbar, and only
    // the part above it is ever copied to the screen)
    V_FillFlat(background_buffer, 0, ORIGHEIGHT, src);
     
    // Draw screen and bezel; this is done to a separate screen buffer.

    V_UseBuffer(background_buffer);

    patch = W_CacheLumpName(DEH_String("brdr_t"),PU_CACHE);

    for (x=0 ; x<origviewwidth ; x+=8)
	V_DrawPatch(origviewwindowx+x, origviewwindowy-8, patch);
    patch = W_CacheLumpName(DEH_String("brdr_b"),PU_CACHE);

    for (x=0 ; x<origviewwidth ; x+=8)
	V_DrawPatch(origviewwindowx+x, origviewwindowy+origviewheight, patch);
    patch = W_CacheLumpName(DEH_String("brdr_l"),PU_CACHE);

    for (y=0 ; y<origviewheight ; y+=8)
	V_DrawPatch(origviewwindowx-8, origviewwindowy+y, patch);
    patch = W_CacheLumpName(DEH_String("brdr_r"),PU_CACHE);

    for (y=0 ; y<origviewheight ; y+=8)
	V_DrawPatch(origviewwindowx+origviewwidth, origviewwindowy+y, patch);

    // Draw beveled edge. 
    V_DrawPatch(origviewwindowx-8,
                origviewwindowy-8,
                W_CacheLumpName(DEH_String("brdr_tl"),PU_CACHE));
    
    V_DrawPatch(origviewwindowx+origviewwidth,
                origviewwindowy-8,
                W_CacheLumpName(DEH_String("brdr_tr"),PU_CACHE));
    
    V_DrawPatch(origviewwindowx-8,
                origviewwindowy+origviewheight,
                W_CacheLumpName(DEH_String("brdr_bl"),PU_CACHE));
    
    V_DrawPatch(origviewwindowx+origviewwidth,
                origviewwindowy+origviewheight,
                W_CacheLumpName(DEH_String("brdr_br"),PU_CACHE));

    V_RestoreBuffer();
} 
 

//
// Copy a screen buffer.
//
void
R_VideoErase
( unsigned	ofs,
  int		count ) 
{ 
  // LFB copy.
  // This might not be a good idea if memcpy
  //  is not optiomal, e.g. byte by byte on
  //  a 32bit CPU, as GNU GCC/Linux libc did
  //  at one point.

    if (background_buffer != NULL)
    {
        memcpy(I_VideoBuffer + ofs, background_buffer + ofs, count); 
    }
} 


//
// R_DrawViewBorder
// Draws the border around the view
//  for different size windows?
//
void R_DrawViewBorder (void) 
{ 
    int		y;
    int		bottom;
    int		right;
    int		sbar;
 
    if (scaledviewwidth == SCREENWIDTH) 
	return; 
  
    bottom = viewwindowy + viewheight;
    right = viewwindowx + scaledviewwidth;
    sbar = V_BarTop();
 
    // above the view
    R_VideoErase (0, viewwindowy*SCREENWIDTH);
 
    // left and right of it
    for (y=viewwindowy ; y<bottom ; y++)
    { 
	R_VideoErase (y*SCREENWIDTH, viewwindowx);
	R_VideoErase (y*SCREENWIDTH+right, SCREENWIDTH-right);
    } 

    // below it, down to the status bar
    R_VideoErase (bottom*SCREENWIDTH, (sbar-bottom)*SCREENWIDTH);

    // ? 
    V_MarkRect (0,0,ORIGWIDTH, ORIGHEIGHT-SBARHEIGHT);
} 
 
 
