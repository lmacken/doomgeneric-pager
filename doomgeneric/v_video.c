//
// Copyright(C) 1993-1996 Id Software, Inc.
// Copyright(C) 1993-2008 Raven Software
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
//	Gamma correction LUT stuff.
//	Functions to draw patches (by post) directly to screen.
//	Functions to blit a block to the screen.
//

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <math.h>

#include "i_system.h"

#include "doomtype.h"

#include "deh_str.h"
#include "i_swap.h"
#include "i_video.h"
#include "m_argv.h"
#include "m_bbox.h"
#include "m_misc.h"
#include "v_video.h"
#include "w_wad.h"
#include "pager_blit.h"
#include "r_local.h"
#include "z_zone.h"

#include "config.h"
#ifdef HAVE_LIBPNG
#include <png.h>
#endif

// TODO: There are separate RANGECHECK defines for different games, but this
// is common code. Fix this. 
// Disabled for BFG Edition compatibility (560px wide title screens)
// #define RANGECHECK

// Blending table used for fuzzpatch, etc.
// Only used in Heretic/Hexen

byte *tinttable = NULL;

// villsa [STRIFE] Blending table used for Strife
byte *xlatab = NULL;

// The screen buffer that the v_video.c code draws to.

static byte *dest_screen = NULL;

int dirtybox[4]; 

// haleyjd 08/28/10: clipping callback function for patches.
// This is needed for Chocolate Strife, which clips patches to the screen.
static vpatchclipfunc_t patchclip_callback = NULL;

//
// 2D LAYOUT
//
// All 2D art is positioned in ORIGWIDTH x ORIGHEIGHT (320x200) coordinates.
// v_xmap[x] / v_ymap[y] give the first buffer column / row that ORIG column
// x / row y covers; entry [ORIGWIDTH] / [ORIGHEIGHT] is one past the end.
// ORIG column x therefore fills buffer columns v_xmap[x] .. v_xmap[x+1]-1,
// which is exactly what nearest-neighbour scaling of a finished 320x200
// frame would produce - so 2D screens look the same as they did when the
// whole frame was scaled at blit time, and adjacent patches never leave
// seams.
//
// When the buffer is 320x200 both tables are the identity.
//

static short base_xmap[ORIGWIDTH + 1];
static short base_ymap[ORIGHEIGHT + 1];

// A shift layout's two tables. The HUD asks for the same four shifts every
// frame, and building a pair is 500 entries, so the last few are kept.
#define SHIFT_MAPS 8

typedef struct
{
    boolean made;
    int xshift, yshift;
    short xmap[ORIGWIDTH + 1];
    short ymap[ORIGHEIGHT + 1];
} shift_map_t;

static shift_map_t shift_maps[SHIFT_MAPS];
static int shift_next;

short *v_xmap = base_xmap;
short *v_ymap = base_ymap;

// The layout in use is a shift: an ORIG pixel is one pixel of the buffer,
// or none where it is off the buffer.
static boolean v_unit = false;

static v_layout_t v_layout = (v_layout_t) -1;

// The HUD by default: on a panel 222 rows high the bar costs a sixth of
// the view. -sbar stretch or -sbar 1x bring the bar back.
v_barmode_t v_barmode = V_BAR_HUD;

static const byte *v_translation = NULL;

void V_SetTranslation(const byte *table)
{
    v_translation = table;
}

static void V_BuildMap(short *map, int n, int offset, int size)
{
    int i;

    for (i = 0; i <= n; i++)
        map[i] = offset + (i * size + n - 1) / n;
}

// Returns true if the layout changed (the caller then owns clearing
// whatever the old layout left in the buffer).

boolean V_SetLayout(v_layout_t layout)
{
    int w = SCREENWIDTH;

    if (layout == v_layout)
        return false;

    if (layout == V_LAYOUT_ASPECT)
    {
        // 320x200 art shown with square pixels at full height: on the
        // 480x222 buffer that is 355 columns, centred between black bars.
        w = SCREENHEIGHT * ORIGWIDTH / ORIGHEIGHT;

        if (w > SCREENWIDTH)
            w = SCREENWIDTH;
    }

    V_BuildMap(base_xmap, ORIGWIDTH, (SCREENWIDTH - w) / 2, w);
    V_BuildMap(base_ymap, ORIGHEIGHT, 0, SCREENHEIGHT);
    v_layout = layout;

    return true;
}

int V_BarTop(void)
{
    if (v_barmode == V_BAR_STRETCH)
        return STRETCH_Y(ORIGHEIGHT - V_SBARHEIGHT);

    return SCREENHEIGHT - V_SBARHEIGHT;
}

void V_UseShiftLayout(int xshift, int yshift)
{
    shift_map_t *m;
    int i, v;

    for (i = 0; i < SHIFT_MAPS; i++)
    {
        m = &shift_maps[i];

        if (m->made && m->xshift == xshift && m->yshift == yshift)
            break;
    }

    if (i == SHIFT_MAPS)
    {
        m = &shift_maps[shift_next];
        shift_next = (shift_next + 1) % SHIFT_MAPS;
        m->made = true;
        m->xshift = xshift;
        m->yshift = yshift;

        // Clamped: an ORIG column or row that lands outside the buffer gets
        // zero size, so the drawing code skips it.
        for (i = 0; i <= ORIGWIDTH; i++)
        {
            v = i + xshift;
            m->xmap[i] = v < 0 ? 0 : v > SCREENWIDTH ? SCREENWIDTH : v;
        }

        for (i = 0; i <= ORIGHEIGHT; i++)
        {
            v = i + yshift;
            m->ymap[i] = v < 0 ? 0 : v > SCREENHEIGHT ? SCREENHEIGHT : v;
        }
    }

    v_xmap = m->xmap;
    v_ymap = m->ymap;
    v_unit = true;
}

void V_UseBarLayout(void)
{
    V_UseShiftLayout((SCREENWIDTH - ORIGWIDTH) / 2, SCREENHEIGHT - ORIGHEIGHT);
}

void V_RestoreLayout(void)
{
    v_xmap = base_xmap;
    v_ymap = base_ymap;
    v_unit = false;
}

// V_DrawPost for a frame that the game draws into the panel's image
// (r_draw.h): the same pixels, in the panel's colours, down a column of
// the screen being backwards along a row of the image.

static void V_DrawPost16(int x, int y, const byte *source, int count)
{
    const short *ym = &v_ymap[y];
    const byte *trans = v_translation;
    const uint16_t *pal = pager_palette[0];
    int dx = v_xmap[x];
    int dx1 = v_xmap[x + 1];
    int i, n;
    uint16_t *dest;
    uint16_t c;

    if (v_unit && dx1 - dx == 1 && ym[count] - ym[0] == count)
    {
        dest = DIRECT_AT(dx, ym[0]);

        if (trans)
        {
            for (i = 0; i < count; i++)
                *dest-- = PAL16(pal, trans[source[i]]);
        }
        else
        {
            for (i = 0; i < count; i++)
                *dest-- = PAL16(pal, source[i]);
        }

        return;
    }

    for ( ; dx < dx1; dx++)
    {
        dest = DIRECT_AT(dx, ym[0]);

        for (i = 0; i < count; i++)
        {
            c = pal[trans ? trans[source[i]] : source[i]];

            for (n = ym[i + 1] - ym[i]; n > 0; n--)
                *dest-- = c;
        }
    }
}

// Draw one run of patch pixels. x, y are ORIG coordinates and must already
// be clipped to the ORIG screen.

static inline void V_DrawPost(int x, int y, const byte *source, int count)
{
    const short *ym = &v_ymap[y];
    const byte *trans = v_translation;
    int dx = v_xmap[x];
    int dx1 = v_xmap[x + 1];
    int i, n;
    byte *dest;
    byte c;

    if (direct_frame != NULL && dest_screen == I_VideoBuffer)
    {
        V_DrawPost16(x, y, source, count);
        return;
    }

    // A shift layout, and no pixel of this run off the buffer: one pixel
    // for each of the patch's, down one column.
    if (v_unit && dx1 - dx == 1 && ym[count] - ym[0] == count)
    {
        dest = dest_screen + ym[0] * SCREENWIDTH + dx;

        if (trans)
        {
            for (i = 0; i < count; i++, dest += SCREENWIDTH)
                *dest = trans[source[i]];
        }
        else
        {
            for (i = 0; i < count; i++, dest += SCREENWIDTH)
                *dest = source[i];
        }

        return;
    }

    for ( ; dx < dx1; dx++)
    {
        dest = dest_screen + ym[0] * SCREENWIDTH + dx;

        for (i = 0; i < count; i++)
        {
            c = source[i];

            if (trans)
                c = trans[c];

            for (n = ym[i + 1] - ym[i]; n > 0; n--)
            {
                *dest = c;
                dest += SCREENWIDTH;
            }
        }
    }
}

// Draw one column of a patch at ORIG column x (top of the patch at ORIG
// row y), clipped to the ORIG screen.

void V_DrawPatchColumn(int x, int y, patch_t *patch, int col)
{
    column_t *column;

    if (x < 0 || x >= ORIGWIDTH || col < 0 || col >= SHORT(patch->width))
        return;

    column = (column_t *)((byte *)patch + LONG(patch->columnofs[col]));

    // step through the posts in a column
    while (column->topdelta != 0xff)
    {
        int draw_y = y + column->topdelta;
        int draw_count = column->length;
        byte *source = (byte *)column + 3;

        // Clip top
        if (draw_y < 0)
        {
            source -= draw_y;
            draw_count += draw_y;
            draw_y = 0;
        }

        // Clip bottom
        if (draw_y + draw_count > ORIGHEIGHT)
        {
            draw_count = ORIGHEIGHT - draw_y;
        }

        if (draw_count > 0)
        {
            V_DrawPost(x, draw_y, source, draw_count);
        }

        column = (column_t *)((byte *)column + column->length + 4);
    }
}

// Tile a 64x64 flat over ORIG rows y0 .. y1-1 of a SCREENWIDTH-pitch
// buffer, as the 320-wide original would look once scaled by the layout.

void V_FillFlat(byte *buffer, int y0, int y1, const byte *flat)
{
    int x, y, dx;
    int left = v_xmap[0];
    int width = v_xmap[ORIGWIDTH] - left;
    byte *row;
    byte *dest;
    const byte *src;

    for (y = y0; y < y1; y++)
    {
        if (v_ymap[y + 1] == v_ymap[y])
            continue;

        row = buffer + v_ymap[y] * SCREENWIDTH + left;
        src = flat + ((y & 63) << 6);
        dest = row;

        for (x = 0; x < ORIGWIDTH; x++)
        {
            for (dx = v_xmap[x + 1] - v_xmap[x]; dx > 0; dx--)
                *dest++ = src[x & 63];
        }

        for (dx = v_ymap[y] + 1; dx < v_ymap[y + 1]; dx++)
            memcpy(buffer + dx * SCREENWIDTH + left, row, width);
    }
}

//
// V_MarkRect 
// 
void V_MarkRect(int x, int y, int width, int height) 
{ 
    // If we are temporarily using an alternate screen, do not 
    // affect the update box.

    if (dest_screen == I_VideoBuffer)
    {
        M_AddToBox (dirtybox, x, y); 
        M_AddToBox (dirtybox, x + width-1, y + height-1); 
    }
} 
 

//
// V_CopyRect 
// 
// Coordinates and size are in ORIG space; source is a SCREENWIDTH-pitch
// buffer drawn under the same layout.
//
void V_CopyRect(int srcx, int srcy, byte *source,
                int width, int height,
                int destx, int desty)
{ 
    byte *src;
    byte *dest; 
    int w, h;
 
    if (srcx < 0
     || srcx + width > ORIGWIDTH
     || srcy < 0
     || srcy + height > ORIGHEIGHT
     || destx < 0
     || destx + width > ORIGWIDTH
     || desty < 0
     || desty + height > ORIGHEIGHT)
    {
#ifdef RANGECHECK
        I_Error ("Bad V_CopyRect");
#else
        return;
#endif 
    }

    V_MarkRect(destx, desty, width, height); 
 
    w = v_xmap[srcx + width] - v_xmap[srcx];
    h = v_ymap[srcy + height] - v_ymap[srcy];

    // The destination rectangle can be a pixel smaller than the source
    // one when the two are not at the same place.
    if (v_xmap[destx + width] - v_xmap[destx] < w)
        w = v_xmap[destx + width] - v_xmap[destx];
    if (v_ymap[desty + height] - v_ymap[desty] < h)
        h = v_ymap[desty + height] - v_ymap[desty];

    src = source + SCREENWIDTH * v_ymap[srcy] + v_xmap[srcx];
    dest = dest_screen + SCREENWIDTH * v_ymap[desty] + v_xmap[destx];

    for ( ; h>0 ; h--)
    { 
        memcpy(dest, src, w);
        src += SCREENWIDTH; 
        dest += SCREENWIDTH; 
    } 
} 
 
//
// V_SetPatchClipCallback
//
// haleyjd 08/28/10: Added for Strife support.
// By calling this function, you can setup runtime error checking for patch 
// clipping. Strife never caused errors by drawing patches partway off-screen.
// Some versions of vanilla DOOM also behaved differently than the default
// implementation, so this could possibly be extended to those as well for
// accurate emulation.
//
void V_SetPatchClipCallback(vpatchclipfunc_t func)
{
    patchclip_callback = func;
}

//
// V_DrawPatch
// Masks a column based masked pic to the screen. 
//
// x, y are ORIG coordinates; the patch is scaled through the layout.
//

static void V_DrawPatchGeneral(int x, int y, patch_t *patch, boolean flipped)
{
    int col;
    int w;

    y -= SHORT(patch->topoffset);
    x -= SHORT(patch->leftoffset);

    // haleyjd 08/28/10: Strife needs silent error checking here.
    if(patchclip_callback)
    {
        if(!patchclip_callback(patch, x, y))
            return;
    }

    w = SHORT(patch->width);

    // BFG Edition support: Center oversized patches horizontally
    if (w > ORIGWIDTH) {
        x -= (w - ORIGWIDTH) / 2;
    }

    for (col = 0; col < w; col++, x++)
    {
        // Skip columns that are off-screen left
        if (x < 0)
            continue;
        // Stop if we've gone off-screen right
        if (x >= ORIGWIDTH)
            break;

        V_DrawPatchColumn(x, y, patch, flipped ? w - 1 - col : col);
    }
}

void V_DrawPatch(int x, int y, patch_t *patch)
{
    V_DrawPatchGeneral(x, y, patch, false);
}

//
// V_DrawPatchFlipped
// Masks a column based masked pic to the screen.
// Flips horizontally, e.g. to mirror face.
//

void V_DrawPatchFlipped(int x, int y, patch_t *patch)
{
    V_DrawPatchGeneral(x, y, patch, true);
}



//
// V_DrawPatchDirect
// Draws directly to the screen on the pc. 
//

void V_DrawPatchDirect(int x, int y, patch_t *patch)
{
    V_DrawPatch(x, y, patch); 
} 

//
// V_DrawTLPatch
//
// Masks a column based translucent masked pic to the screen.
//

void V_DrawTLPatch(int x, int y, patch_t * patch)
{
    int count, col;
    column_t *column;
    byte *desttop, *dest, *source;
    int w;

    y -= SHORT(patch->topoffset);
    x -= SHORT(patch->leftoffset);

    if (x < 0
     || x + SHORT(patch->width) > SCREENWIDTH 
     || y < 0
     || y + SHORT(patch->height) > SCREENHEIGHT)
    {
        I_Error("Bad V_DrawTLPatch");
    }

    col = 0;
    desttop = dest_screen + y * SCREENWIDTH + x;

    w = SHORT(patch->width);
    for (; col < w; x++, col++, desttop++)
    {
        column = (column_t *) ((byte *) patch + LONG(patch->columnofs[col]));

        // step through the posts in a column

        while (column->topdelta != 0xff)
        {
            source = (byte *) column + 3;
            dest = desttop + column->topdelta * SCREENWIDTH;
            count = column->length;

            while (count--)
            {
                *dest = tinttable[((*dest) << 8) + *source++];
                dest += SCREENWIDTH;
            }
            column = (column_t *) ((byte *) column + column->length + 4);
        }
    }
}

//
// V_DrawXlaPatch
//
// villsa [STRIFE] Masks a column based translucent masked pic to the screen.
//

void V_DrawXlaPatch(int x, int y, patch_t * patch)
{
    int count, col;
    column_t *column;
    byte *desttop, *dest, *source;
    int w;

    y -= SHORT(patch->topoffset);
    x -= SHORT(patch->leftoffset);

    if(patchclip_callback)
    {
        if(!patchclip_callback(patch, x, y))
            return;
    }

    col = 0;
    desttop = dest_screen + y * SCREENWIDTH + x;

    w = SHORT(patch->width);
    for(; col < w; x++, col++, desttop++)
    {
        column = (column_t *) ((byte *) patch + LONG(patch->columnofs[col]));

        // step through the posts in a column

        while(column->topdelta != 0xff)
        {
            source = (byte *) column + 3;
            dest = desttop + column->topdelta * SCREENWIDTH;
            count = column->length;

            while(count--)
            {
                *dest = xlatab[*dest + ((*source) << 8)];
                source++;
                dest += SCREENWIDTH;
            }
            column = (column_t *) ((byte *) column + column->length + 4);
        }
    }
}

//
// V_DrawAltTLPatch
//
// Masks a column based translucent masked pic to the screen.
//

void V_DrawAltTLPatch(int x, int y, patch_t * patch)
{
    int count, col;
    column_t *column;
    byte *desttop, *dest, *source;
    int w;

    y -= SHORT(patch->topoffset);
    x -= SHORT(patch->leftoffset);

    if (x < 0
     || x + SHORT(patch->width) > SCREENWIDTH
     || y < 0
     || y + SHORT(patch->height) > SCREENHEIGHT)
    {
        I_Error("Bad V_DrawAltTLPatch");
    }

    col = 0;
    desttop = dest_screen + y * SCREENWIDTH + x;

    w = SHORT(patch->width);
    for (; col < w; x++, col++, desttop++)
    {
        column = (column_t *) ((byte *) patch + LONG(patch->columnofs[col]));

        // step through the posts in a column

        while (column->topdelta != 0xff)
        {
            source = (byte *) column + 3;
            dest = desttop + column->topdelta * SCREENWIDTH;
            count = column->length;

            while (count--)
            {
                *dest = tinttable[((*dest) << 8) + *source++];
                dest += SCREENWIDTH;
            }
            column = (column_t *) ((byte *) column + column->length + 4);
        }
    }
}

//
// V_DrawShadowedPatch
//
// Masks a column based masked pic to the screen.
//

void V_DrawShadowedPatch(int x, int y, patch_t *patch)
{
    int count, col;
    column_t *column;
    byte *desttop, *dest, *source;
    byte *desttop2, *dest2;
    int w;

    y -= SHORT(patch->topoffset);
    x -= SHORT(patch->leftoffset);

    if (x < 0
     || x + SHORT(patch->width) > SCREENWIDTH
     || y < 0
     || y + SHORT(patch->height) > SCREENHEIGHT)
    {
        I_Error("Bad V_DrawShadowedPatch");
    }

    col = 0;
    desttop = dest_screen + y * SCREENWIDTH + x;
    desttop2 = dest_screen + (y + 2) * SCREENWIDTH + x + 2;

    w = SHORT(patch->width);
    for (; col < w; x++, col++, desttop++, desttop2++)
    {
        column = (column_t *) ((byte *) patch + LONG(patch->columnofs[col]));

        // step through the posts in a column

        while (column->topdelta != 0xff)
        {
            source = (byte *) column + 3;
            dest = desttop + column->topdelta * SCREENWIDTH;
            dest2 = desttop2 + column->topdelta * SCREENWIDTH;
            count = column->length;

            while (count--)
            {
                *dest2 = tinttable[((*dest2) << 8)];
                dest2 += SCREENWIDTH;
                *dest = *source++;
                dest += SCREENWIDTH;

            }
            column = (column_t *) ((byte *) column + column->length + 4);
        }
    }
}

//
// Load tint table from TINTTAB lump.
//

void V_LoadTintTable(void)
{
    tinttable = W_CacheLumpName("TINTTAB", PU_STATIC);
}

//
// V_LoadXlaTable
//
// villsa [STRIFE] Load xla table from XLATAB lump.
//

void V_LoadXlaTable(void)
{
    xlatab = W_CacheLumpName("XLATAB", PU_STATIC);
}

//
// V_DrawBlock
// Draw a linear block of pixels into the view buffer.
// Unlike the patch functions this takes buffer (not ORIG) coordinates.
//

void V_DrawBlock(int x, int y, int width, int height, byte *src) 
{ 
    byte *dest; 
 
#ifdef RANGECHECK 
    if (x < 0
     || x + width >SCREENWIDTH
     || y < 0
     || y + height > SCREENHEIGHT)
    {
	I_Error ("Bad V_DrawBlock");
    }
#endif 
 
    V_MarkRect (x, y, width, height); 
 
    dest = dest_screen + y * SCREENWIDTH + x; 

    while (height--) 
    { 
	memcpy (dest, src, width); 
	src += width; 
	dest += SCREENWIDTH; 
    } 
} 

void V_DrawFilledBox(int x, int y, int w, int h, int c)
{
    uint8_t *buf, *buf1;
    int x1, y1;

    if (direct_frame != NULL)
    {
        // into the panel's image (r_draw.h)
        const uint16_t c16 = pager_palette[0][c];

        for (x1 = 0; x1 < w; ++x1)
        {
            uint16_t *d = DIRECT_AT(x + x1, y);

            for (y1 = 0; y1 < h; ++y1)
                *d-- = c16;
        }

        return;
    }

    buf = I_VideoBuffer + SCREENWIDTH * y + x;

    for (y1 = 0; y1 < h; ++y1)
    {
        buf1 = buf;

        for (x1 = 0; x1 < w; ++x1)
        {
            *buf1++ = c;
        }

        buf += SCREENWIDTH;
    }
}

void V_DrawHorizLine(int x, int y, int w, int c)
{
    uint8_t *buf;
    int x1;

    buf = I_VideoBuffer + SCREENWIDTH * y + x;

    for (x1 = 0; x1 < w; ++x1)
    {
        *buf++ = c;
    }
}

void V_DrawVertLine(int x, int y, int h, int c)
{
    uint8_t *buf;
    int y1;

    buf = I_VideoBuffer + SCREENWIDTH * y + x;

    for (y1 = 0; y1 < h; ++y1)
    {
        *buf = c;
        buf += SCREENWIDTH;
    }
}

void V_DrawBox(int x, int y, int w, int h, int c)
{
    V_DrawHorizLine(x, y, w, c);
    V_DrawHorizLine(x, y+h-1, w, c);
    V_DrawVertLine(x, y, h, c);
    V_DrawVertLine(x+w-1, y, h, c);
}

//
// Draw a "raw" screen (lump containing raw data to blit directly
// to the screen)
//
 
void V_DrawRawScreen(byte *raw)
{
    memcpy(dest_screen, raw, SCREENWIDTH * SCREENHEIGHT);
}

//
// V_Init
// 
void V_Init (void) 
{ 
    // There used to be separate screens that could be drawn to; these are
    // now handled in the upper layers.

    int p;

    V_SetLayout(V_LAYOUT_STRETCH);

    //!
    // @arg <mode>
    //
    // Status bar style: hud (default: full-height view with an overlay),
    // stretch (the bar scaled to the full width) or 1x (the bar centred
    // at native pixel size).
    //
    p = M_CheckParmWithArgs("-sbar", 1);

    if (p > 0)
    {
        if (!strcasecmp(myargv[p + 1], "1x") || !strcasecmp(myargv[p + 1], "native"))
            v_barmode = V_BAR_NATIVE;
        else if (!strcasecmp(myargv[p + 1], "hud"))
            v_barmode = V_BAR_HUD;
        else if (!strcasecmp(myargv[p + 1], "stretch"))
            v_barmode = V_BAR_STRETCH;
        else
            I_Error("-sbar: unknown mode '%s' (stretch, 1x, hud)", myargv[p + 1]);
    }
}

// Set the buffer that the code draws to.

void V_UseBuffer(byte *buffer)
{
    dest_screen = buffer;
}

// Restore screen buffer to the i_video screen buffer.

void V_RestoreBuffer(void)
{
    dest_screen = I_VideoBuffer;
}

//
// SCREEN SHOTS
//

typedef struct
{
    char		manufacturer;
    char		version;
    char		encoding;
    char		bits_per_pixel;

    unsigned short	xmin;
    unsigned short	ymin;
    unsigned short	xmax;
    unsigned short	ymax;
    
    unsigned short	hres;
    unsigned short	vres;

    unsigned char	palette[48];
    
    char		reserved;
    char		color_planes;
    unsigned short	bytes_per_line;
    unsigned short	palette_type;
    
    char		filler[58];
    unsigned char	data;		// unbounded
} PACKEDATTR pcx_t;


//
// WritePCXfile
//

void WritePCXfile(char *filename, byte *data,
                  int width, int height,
                  byte *palette)
{
    int		i;
    int		length;
    pcx_t*	pcx;
    byte*	pack;
	
    pcx = Z_Malloc (width*height*2+1000, PU_STATIC, NULL);

    pcx->manufacturer = 0x0a;		// PCX id
    pcx->version = 5;			// 256 color
    pcx->encoding = 1;			// uncompressed
    pcx->bits_per_pixel = 8;		// 256 color
    pcx->xmin = 0;
    pcx->ymin = 0;
    pcx->xmax = SHORT(width-1);
    pcx->ymax = SHORT(height-1);
    pcx->hres = SHORT(width);
    pcx->vres = SHORT(height);
    memset (pcx->palette,0,sizeof(pcx->palette));
    pcx->color_planes = 1;		// chunky image
    pcx->bytes_per_line = SHORT(width);
    pcx->palette_type = SHORT(2);	// not a grey scale
    memset (pcx->filler,0,sizeof(pcx->filler));

    // pack the image
    pack = &pcx->data;
	
    for (i=0 ; i<width*height ; i++)
    {
	if ( (*data & 0xc0) != 0xc0)
	    *pack++ = *data++;
	else
	{
	    *pack++ = 0xc1;
	    *pack++ = *data++;
	}
    }
    
    // write the palette
    *pack++ = 0x0c;	// palette ID byte
    for (i=0 ; i<768 ; i++)
	*pack++ = *palette++;
    
    // write output file
    length = pack - (byte *)pcx;
    M_WriteFile (filename, pcx, length);

    Z_Free (pcx);
}

#ifdef HAVE_LIBPNG
//
// WritePNGfile
//

static void error_fn(png_structp p, png_const_charp s)
{
    printf("libpng error: %s\n", s);
}

static void warning_fn(png_structp p, png_const_charp s)
{
    printf("libpng warning: %s\n", s);
}

void WritePNGfile(char *filename, byte *data,
                  int width, int height,
                  byte *palette)
{
    png_structp ppng;
    png_infop pinfo;
    png_colorp pcolor;
    FILE *handle;
    int i;

    handle = fopen(filename, "wb");
    if (!handle)
    {
        return;
    }

    ppng = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL,
                                   error_fn, warning_fn);
    if (!ppng)
    {
        return;
    }

    pinfo = png_create_info_struct(ppng);
    if (!pinfo)
    {
        png_destroy_write_struct(&ppng, NULL);
        return;
    }

    png_init_io(ppng, handle);

    png_set_IHDR(ppng, pinfo, width, height,
                 8, PNG_COLOR_TYPE_PALETTE, PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);

    pcolor = malloc(sizeof(*pcolor) * 256);
    if (!pcolor)
    {
        png_destroy_write_struct(&ppng, &pinfo);
        return;
    }

    for (i = 0; i < 256; i++)
    {
        pcolor[i].red   = *(palette + 3 * i);
        pcolor[i].green = *(palette + 3 * i + 1);
        pcolor[i].blue  = *(palette + 3 * i + 2);
    }

    png_set_PLTE(ppng, pinfo, pcolor, 256);
    free(pcolor);

    png_write_info(ppng, pinfo);

    for (i = 0; i < SCREENHEIGHT; i++)
    {
        png_write_row(ppng, data + i*SCREENWIDTH);
    }

    png_write_end(ppng, pinfo);
    png_destroy_write_struct(&ppng, &pinfo);
    fclose(handle);
}
#endif

//
// V_ScreenShot
//

void V_ScreenShot(char *format)
{
    int i;
    char lbmname[16]; // haleyjd 20110213: BUG FIX - 12 is too small!
    char *ext;
    
    // find a file name to save it to

#ifdef HAVE_LIBPNG
    extern int png_screenshots;
    if (png_screenshots)
    {
        ext = "png";
    }
    else
#endif
    {
        ext = "pcx";
    }

    for (i=0; i<=99; i++)
    {
        M_snprintf(lbmname, sizeof(lbmname), format, i, ext);

        if (!M_FileExists(lbmname))
        {
            break;      // file doesn't exist
        }
    }

    if (i == 100)
    {
        I_Error ("V_ScreenShot: Couldn't create a PCX");
    }

#ifdef HAVE_LIBPNG
    if (png_screenshots)
    {
    WritePNGfile(lbmname, I_VideoBuffer,
                 SCREENWIDTH, SCREENHEIGHT,
                 W_CacheLumpName (DEH_String("PLAYPAL"), PU_CACHE));
    }
    else
#endif
    {
    // save the pcx file
    WritePCXfile(lbmname, I_VideoBuffer,
                 SCREENWIDTH, SCREENHEIGHT,
                 W_CacheLumpName (DEH_String("PLAYPAL"), PU_CACHE));
    }
}

#define MOUSE_SPEED_BOX_WIDTH  120
#define MOUSE_SPEED_BOX_HEIGHT 9

void V_DrawMouseSpeedBox(int speed)
{
    extern int usemouse;
    int bgcolor, bordercolor, red, black, white, yellow;
    int box_x, box_y;
    int original_speed;
    int redline_x;
    int linelen;

    // Get palette indices for colors for widget. These depend on the
    // palette of the game being played.

    bgcolor = I_GetPaletteIndex(0x77, 0x77, 0x77);
    bordercolor = I_GetPaletteIndex(0x55, 0x55, 0x55);
    red = I_GetPaletteIndex(0xff, 0x00, 0x00);
    black = I_GetPaletteIndex(0x00, 0x00, 0x00);
    yellow = I_GetPaletteIndex(0xff, 0xff, 0x00);
    white = I_GetPaletteIndex(0xff, 0xff, 0xff);

    // If the mouse is turned off or acceleration is turned off, don't
    // draw the box at all.

    if (!usemouse || fabs(mouse_acceleration - 1) < 0.01)
    {
        return;
    }

    // Calculate box position

    box_x = SCREENWIDTH - MOUSE_SPEED_BOX_WIDTH - 10;
    box_y = 15;

    V_DrawFilledBox(box_x, box_y,
                    MOUSE_SPEED_BOX_WIDTH, MOUSE_SPEED_BOX_HEIGHT, bgcolor);
    V_DrawBox(box_x, box_y,
              MOUSE_SPEED_BOX_WIDTH, MOUSE_SPEED_BOX_HEIGHT, bordercolor);

    // Calculate the position of the red line.  This is 1/3 of the way
    // along the box.

    redline_x = MOUSE_SPEED_BOX_WIDTH / 3;

    // Undo acceleration and get back the original mouse speed

    if (speed < mouse_threshold)
    {
        original_speed = speed;
    }
    else
    {
        original_speed = speed - mouse_threshold;
        original_speed = (int) (original_speed / mouse_acceleration);
        original_speed += mouse_threshold;
    }

    // Calculate line length

    linelen = (original_speed * redline_x) / mouse_threshold;

    // Draw horizontal "thermometer" 

    if (linelen > MOUSE_SPEED_BOX_WIDTH - 1)
    {
        linelen = MOUSE_SPEED_BOX_WIDTH - 1;
    }

    V_DrawHorizLine(box_x + 1, box_y + 4, MOUSE_SPEED_BOX_WIDTH - 2, black);

    if (linelen < redline_x)
    {
        V_DrawHorizLine(box_x + 1, box_y + MOUSE_SPEED_BOX_HEIGHT / 2,
                      linelen, white);
    }
    else
    {
        V_DrawHorizLine(box_x + 1, box_y + MOUSE_SPEED_BOX_HEIGHT / 2,
                        redline_x, white);
        V_DrawHorizLine(box_x + redline_x, box_y + MOUSE_SPEED_BOX_HEIGHT / 2,
                        linelen - redline_x, yellow);
    }

    // Draw red line

    V_DrawVertLine(box_x + redline_x, box_y + 1,
                 MOUSE_SPEED_BOX_HEIGHT - 2, red);
}

