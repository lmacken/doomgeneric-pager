//
// pager_blit.c - game buffer -> rotated RGB565 panel image
//
// The Pager's panel is 222 pixels wide and 480 tall as the kernel sees it,
// and mounted a quarter turn round: panel row y shows game column y, and
// panel column x shows game row (height-1-x). This file turns the 8-bit
// game buffer into that image.
//
// It is shared by the real backend (doomgeneric_linuxvt.c) and the test
// backend (doomgeneric_headless.c), so that what gets checked under
// emulation is what the panel is sent.
//
// Paths:
//   native   game buffer == panel size (PAGER_HIRES build): rotate only
//   nearest  any other size: nearest-neighbour scale + rotate, by table
//   smooth   -smoothscale: as nearest, but output pixels that fall between
//            two source pixels get their average (a 3-level bilinear)
//
// Options:
//   -rows N        use only N of the panel's 480 rows, centred (a narrower
//                  image is pushed to the panel faster)
//   -smoothscale   see above; no effect on the native path
//   -dither        2x2 ordered dither when reducing the palette's 8 bits per
//                  channel to the panel's 5/6/5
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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "doomtype.h"
#include "i_system.h"
#include "i_video.h"
#include "m_argv.h"
#include "pager_blit.h"
#include "pager_opts.h"

uint16_t pager_palette[4][256];

static unsigned int panelw, panelh;

static boolean dither;
static boolean smooth;

// One scaling layout: which game column each panel row shows, and which
// game row (as a buffer offset) each panel column shows. The B tables are
// the second sample for the smooth path; equal to A where no blend is due.
typedef struct
{
    unsigned int rows;          // panel rows used
    unsigned int offset;        // first panel row used
    unsigned int *col_a;        // [rows]
    unsigned int *col_b;
    unsigned int *rowofs_a;     // [panelw]
    unsigned int *rowofs_b;
    boolean native;
} layout_t;

static layout_t stretch;        // gameplay: fills the panel (or -rows)
static layout_t aspect;         // 320x200 build only: letterboxed titles
static boolean have_aspect;

//
// Palette
//

// The panel has 5 bits of red and blue and 6 of green. Plain truncation
// throws the low bits away, which bands dark gradients and tints greys
// (green keeps one more bit than red and blue). Ordered dithering adds a
// position-dependent fraction of one output step before truncating, so the
// average over a 2x2 block lands much closer to the 8-bit colour.
//
// Bayer 2x2 thresholds, in quarters of a step: [0 2; 3 1].

void PagerBlit_SetColour(int index, int r, int g, int b)
{
    static const int bayer[4] = { 0, 2, 3, 1 };
    int i, t, rr, gg, bb;

    for (i = 0; i < 4; i++)
    {
        t = dither ? bayer[i] : 0;

        rr = r + t * 2;         // step is 8
        gg = g + t;             // step is 4
        bb = b + t * 2;

        if (rr > 255) rr = 255;
        if (gg > 255) gg = 255;
        if (bb > 255) bb = 255;

        pager_palette[i][index] =
            ((rr & 0xF8) << 8) | ((gg & 0xFC) << 3) | (bb >> 3);
    }
}

//
// Tables
//

static void *blit_alloc(size_t n)
{
    void *p = NULL;

    if (posix_memalign(&p, 32, n ? n : 32) != 0 || !p)
        I_Error("pager_blit: out of memory");

    return p;
}

// Which source pixel(s) output pixel j of n shows, when srcn source pixels
// are spread over them. a is the nearest-neighbour choice (the same one the
// 2D layout tables in v_video.c make); b differs from a only for the smooth
// path, where an output pixel centred between two source pixels takes both.

static void map_axis(unsigned int j, unsigned int n, unsigned int srcn,
                     unsigned int *a, unsigned int *b)
{
    unsigned int nn = j * srcn / n;

    if (nn >= srcn)
        nn = srcn - 1;

    *a = *b = nn;

    if (smooth && n != srcn)
    {
        // source position of the output pixel's centre, in 1/256ths
        int pos = (int) (((2 * j + 1) * srcn * 256) / (2 * n)) - 128;
        int i0 = pos >> 8;
        int frac = pos & 255;

        if (frac < 85)
            *a = *b = i0;
        else if (frac > 170)
            *a = *b = i0 + 1;
        else
        {
            *a = i0;
            *b = i0 + 1;
        }

        if ((int) *a < 0) *a = 0;
        if ((int) *b < 0) *b = 0;
        if (*a >= srcn) *a = srcn - 1;
        if (*b >= srcn) *b = srcn - 1;
    }
}

static void build_layout(layout_t *l, unsigned int rows, unsigned int offset)
{
    unsigned int x, y, a, b;

    l->rows = rows;
    l->offset = offset;
    l->col_a = blit_alloc(rows * sizeof(unsigned int));
    l->col_b = blit_alloc(rows * sizeof(unsigned int));
    l->rowofs_a = blit_alloc(panelw * sizeof(unsigned int));
    l->rowofs_b = blit_alloc(panelw * sizeof(unsigned int));

    // panel row y <- game column
    for (y = 0; y < rows; y++)
    {
        map_axis(y, rows, SCREENWIDTH, &a, &b);
        l->col_a[y] = a;
        l->col_b[y] = b;
    }

    // panel column x <- game row, bottom to top
    for (x = 0; x < panelw; x++)
    {
        map_axis(panelw - 1 - x, panelw, SCREENHEIGHT, &a, &b);
        l->rowofs_a[x] = a * SCREENWIDTH;
        l->rowofs_b[x] = b * SCREENWIDTH;
    }

    l->native = (rows == SCREENWIDTH && panelw == SCREENHEIGHT);
}

void PagerBlit_Init(unsigned int w, unsigned int h)
{
    unsigned int rows;
    int p;

    panelw = w;
    panelh = h;

    //!
    // Average neighbouring pixels where the image has to be stretched,
    // instead of repeating one of them.
    //
    smooth = M_CheckParm("-smoothscale") > 0;

    //!
    // Ordered dithering down to the panel's 16-bit colour.
    //
    dither = M_CheckParm("-dither") > 0;

    // -rows N: use only N panel rows for the image. 355 is DOOM's 320:200
    // shape on this panel.
    rows = panelh;
    p = M_CheckParmWithArgs("-rows", 1);

    if (p)
    {
        int n = atoi(myargv[p + 1]);

        if (n < 160) n = 160;
        if (n > (int) panelh) n = panelh;

        rows = n & ~1;
    }

    build_layout(&stretch, rows, (panelh - rows) / 2);

    printf("Gameplay: Doom %dx%d -> Display %ux%u rows %u..%u (%s)%s\n",
           SCREENWIDTH, SCREENHEIGHT, panelw, rows,
           stretch.offset, stretch.offset + rows,
           stretch.native ? "native, rotated"
           : smooth ? "smooth-scaled + rotated" : "scaled + rotated",
           dither ? ", dithered" : "");

#ifdef PAGER_HIRES
    // The game lays title and intermission art out between black bars in
    // its own buffer (V_LAYOUT_ASPECT), so there is one layout for
    // everything.
    have_aspect = false;

    if (rows == panelh && !stretch.native)
        printf("WARNING: built for a %dx%d panel, this one is %ux%u: "
               "the image will be rescaled\n",
               SCREENWIDTH, SCREENHEIGHT, panelh, panelw);
#else
    // Letterboxed layout for title screens: 320x200 at its square-pixel
    // shape, full panel width (the image's height): 222 * 320/200 = 355
    // panel rows, centred.
    {
        unsigned int arows = (panelw * SCREENWIDTH) / SCREENHEIGHT;

        if (arows > panelh)
            arows = panelh;

        build_layout(&aspect, arows, (panelh - arows) / 2);
        have_aspect = true;

        printf("Aspect-correct: Doom %dx%d -> %ux%u rows + %u row offset "
               "(for menus)\n",
               SCREENWIDTH, SCREENHEIGHT, panelw, arows, aspect.offset);
    }
#endif
}

//
// Blitters
//

// Average of two RGB565 pixels, per channel, without unpacking.
#define AVG565(a, b) ((uint16_t) ((((a) ^ (b)) & 0xF7DE) >> 1) + ((a) & (b)))

// (PAL16(p, i), colour i of palette p: pager_blit.h)

// The game buffer is exactly the panel: nothing to scale, only the quarter
// turn. Panel row y is game column y read bottom to top, so walk up that
// column instead of looking each pixel up.

static HOT_FUNC void blit_native(const byte *src, uint16_t *dst)
{
    const byte *col = src + (SCREENHEIGHT - 1) * SCREENWIDTH;
    unsigned int y;

    for (y = 0; y < SCREENWIDTH; y++, col++, dst += SCREENHEIGHT)
    {
        const uint16_t *p0 = pager_palette[(y & 1) * 2];
        const uint16_t *p1 = pager_palette[(y & 1) * 2 + 1];
        const byte *s = col;
        unsigned int x = 0;

        for (; x + 3 < SCREENHEIGHT; x += 4, s -= 4 * SCREENWIDTH)
        {
            dst[x]   = PAL16(p0, s[0]);
            dst[x+1] = PAL16(p1, s[-SCREENWIDTH]);
            dst[x+2] = PAL16(p0, s[-2 * SCREENWIDTH]);
            dst[x+3] = PAL16(p1, s[-3 * SCREENWIDTH]);
        }
        for (; x < SCREENHEIGHT; x++, s -= SCREENWIDTH)
            dst[x] = PAL16((x & 1) ? p1 : p0, *s);
    }
}

// Nearest-neighbour scale + rotate: one table lookup per pixel for the
// source row, one per panel row for the source column.

static HOT_FUNC void blit_nearest(const byte *src, uint16_t *dst,
                                  const layout_t *l)
{
    const unsigned int *rowofs = l->rowofs_a;
    unsigned int y;

    dst += l->offset * panelw;

    for (y = 0; y < l->rows; y++, dst += panelw)
    {
        const uint16_t *p0 = pager_palette[(y & 1) * 2];
        const uint16_t *p1 = pager_palette[(y & 1) * 2 + 1];
        const byte *s = src + l->col_a[y];
        unsigned int x = 0;

        for (; x + 3 < panelw; x += 4)
        {
            dst[x]   = PAL16(p0, s[rowofs[x]]);
            dst[x+1] = PAL16(p1, s[rowofs[x+1]]);
            dst[x+2] = PAL16(p0, s[rowofs[x+2]]);
            dst[x+3] = PAL16(p1, s[rowofs[x+3]]);
        }
        for (; x < panelw; x++)
            dst[x] = PAL16((x & 1) ? p1 : p0, s[rowofs[x]]);
    }
}

// As blit_nearest, but a panel pixel that lies between two source rows
// and/or columns shows their average.

static HOT_FUNC void blit_smooth(const byte *src, uint16_t *dst,
                                 const layout_t *l)
{
    const unsigned int *ra = l->rowofs_a;
    const unsigned int *rb = l->rowofs_b;
    unsigned int x, y;

    dst += l->offset * panelw;

    for (y = 0; y < l->rows; y++, dst += panelw)
    {
        const uint16_t *p0 = pager_palette[(y & 1) * 2];
        const uint16_t *p1 = pager_palette[(y & 1) * 2 + 1];
        const byte *sa = src + l->col_a[y];
        const byte *sb = src + l->col_b[y];

        if (sa == sb)
        {
            // on a source column: blend along it only
            for (x = 0; x < panelw; x++)
            {
                const uint16_t *p = (x & 1) ? p1 : p0;
                uint16_t a = p[sa[ra[x]]];
                uint16_t b = p[sa[rb[x]]];

                dst[x] = AVG565(a, b);
            }
        }
        else
        {
            // between two source columns
            for (x = 0; x < panelw; x++)
            {
                const uint16_t *p = (x & 1) ? p1 : p0;
                uint16_t a = p[sa[ra[x]]];
                uint16_t b = p[sb[ra[x]]];
                uint16_t c = AVG565(a, b);

                if (ra[x] != rb[x])
                {
                    uint16_t d;

                    a = p[sa[rb[x]]];
                    b = p[sb[rb[x]]];
                    d = AVG565(a, b);
                    c = AVG565(c, d);
                }

                dst[x] = c;
            }
        }
    }
}

// The image the game is drawing this frame into itself, if it is
static uint16_t *direct_dst;

boolean PagerBlit_Direct(uint16_t *dst)
{
    direct_dst = NULL;

    if (dst == NULL || dither || !stretch.native
        || stretch.rows != panelh || stretch.offset != 0)
        return false;

    direct_dst = dst;
    return true;
}

void PagerBlit_Convert(const byte *src, uint16_t *dst)
{
    // (only ever asked for where PagerBlit_Direct said yes: the native
    // layout, the whole panel)
    blit_native(src, dst);
}

void PagerBlit_Draw(const byte *src, uint16_t *dst, boolean title,
                    unsigned int *band0, unsigned int *band1)
{
    const layout_t *l = &stretch;

    if (direct_dst != NULL)
    {
        // the game has drawn this one: the whole panel, as it is
        boolean drawn = direct_dst == dst;

        direct_dst = NULL;

        if (drawn)
        {
            *band0 = 0;
            *band1 = panelh;
            return;
        }
    }

    if (UNLIKELY(title) && have_aspect)
    {
        // Letterboxed: the bars have to be black, and the whole panel is
        // pushed so that they are.
        l = &aspect;
        memset(dst, 0, panelw * panelh * sizeof(uint16_t));
        *band0 = 0;
        *band1 = panelh;
    }
    else if (*band0 != l->offset || *band1 != l->offset + l->rows)
    {
        // Rows outside the image must be black in this buffer; it may
        // last have held a letterboxed frame or a different layout.
        if (l->rows != panelh)
            memset(dst, 0, panelw * panelh * sizeof(uint16_t));

        *band0 = l->offset;
        *band1 = l->offset + l->rows;
    }

    if (l->native)
        blit_native(src, dst + l->offset * panelw);
    else if (smooth)
        blit_smooth(src, dst, l);
    else
        blit_nearest(src, dst, l);
}
