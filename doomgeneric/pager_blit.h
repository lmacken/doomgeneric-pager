//
// pager_blit.h - game buffer -> rotated RGB565 panel image
//
// See pager_blit.c.
//

#ifndef PAGER_BLIT_H
#define PAGER_BLIT_H

#include <stdint.h>

#include "doomtype.h"

// The four ordered-dither phases of the current palette, indexed by
// (panel row & 1) * 2 + (panel column & 1). Without -dither all four rows
// are the plain palette. Filled in by I_SetPalette.
extern uint16_t pager_palette[4][256];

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

#endif
