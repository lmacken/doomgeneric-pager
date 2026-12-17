//
// pager_blit.h - game buffer -> rotated RGB565 panel image
//
// See pager_blit.c.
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

#ifndef PAGER_BLIT_H
#define PAGER_BLIT_H

#include <stdint.h>

#include "doomtype.h"

// The four ordered-dither phases of the current palette, indexed by
// (panel row & 1) * 2 + (panel column & 1). Without -dither all four rows
// are the plain palette. Filled in by I_SetPalette.
extern uint16_t pager_palette[4][256];

// PAL16(p, i): colour i of palette p. On the Pager's 24KEc this is the
// DSP extension's indexed load (lhx), which the compiler has for signed
// halfwords and does not choose by itself for this table: asked for by
// name, a pixel of the blitters is four instructions (load the
// byte, double it, lhx, store) where plain indexing compiles to five. lhx
// sign-extends, and only the low 16 bits are stored. Any other compiler
// gets the plain expression.
#ifdef __mips_dsp
#define PAL16(p, i) ((uint16_t) __builtin_mips_lhx((void *) (p), (int) (i) << 1))
#else
#define PAL16(p, i) ((p)[i])
#endif

// Fill pager_palette from 8-bit RGB (after gamma). Called per colour by
// I_SetPalette.
void PagerBlit_SetColour(int index, int r, int g, int b);

// panelw x panelh: the framebuffer as the kernel sees it (222 x 480 on the
// Pager). Reads -rows, -smoothscale and -dither.
void PagerBlit_Init(unsigned int panelw, unsigned int panelh);

// Convert the game buffer (SCREENWIDTH x SCREENHEIGHT, 8-bit) to a panel
// image in dst (panelw x panelh, RGB565).
//
// title: the game is showing a title / intermission / finale screen. Only
// matters to the 320x200 build, which letterboxes those here; the native
// build's game buffer already holds them letterboxed.
//
// band0/band1: in, the panel rows dst last held an image in; out, the rows
// it holds one in now. Rows outside are black. The caller pushes only this
// band to the panel.
void PagerBlit_Draw(const byte *src, uint16_t *dst, boolean title,
                    unsigned int *band0, unsigned int *band1);

// The game drawing a frame into the panel image itself (r_draw.h, the
// -direct option), 16 bits a pixel and turned as the panel is: column x,
// row y of the game's screen is dst[x * panelw + (panelw-1 - y)].
//
// A backend asks with the image its next PagerBlit_Draw will be given.
// True: the game may draw this frame there, and that PagerBlit_Draw leaves
// the image as it finds it. False: not this build or these options (the
// game's screen is not the panel's size, only a part of the panel is
// used, or colours are dithered by their place on the panel).
boolean PagerBlit_Direct(uint16_t *dst);

// The game's screen into such an image now, as PagerBlit_Draw would have
// done it: for a frame that is made of the game's screen and then drawn
// over in the image (the wipe, d_main.c).
void PagerBlit_Convert(const byte *src, uint16_t *dst);

#endif
