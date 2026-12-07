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
//	WAD I/O functions.
//


#ifndef __W_WAD__
#define __W_WAD__

#include <stdio.h>

#include "doomtype.h"
#include "d_mode.h"

#include "w_file.h"


// The column drawers index a column with (frac>>FRACBITS)&127 whatever its
// height: a wall higher than its texture, or a sprite post whose first row
// rounds to just above it (-1 & 127 is 127), takes them past the end of the
// column, and in the last column of a patch or of a composite texture past
// the end of the block, by up to 127 bytes. Vanilla does the same. On the
// Pager that reads whatever follows in the zone and shows now and then as
// a stray pixel or a few, mostly along the top of a small sprite: in DEMO3,
// 25 pixels over 9 of 2134 frames. Which bytes those are depends on what
// was allocated before. The test build (make HEADLESS=1) therefore puts
// this many zeroed bytes behind every lump and every composite texture: its
// pictures depend on the game alone, whatever the allocator, and a build
// that checks every access (HOST=1 SANITIZE=address) can tell this known
// habit from a real overrun. 0 in the build for the Pager.
#ifndef LUMP_SLACK
#define LUMP_SLACK 0
#endif

//
// TYPES
//

//
// WADFILE I/O related stuff.
//

typedef struct lumpinfo_s lumpinfo_t;

struct lumpinfo_s
{
    char	name[8];
    wad_file_t *wad_file;
    int		position;
    int		size;
    void       *cache;

    // Used for hash table lookups

    lumpinfo_t *next;
};


extern lumpinfo_t *lumpinfo;

// The name of the file a lump came from, without its directories.
const char *W_WadNameForLump(const lumpinfo_t *lump);
extern unsigned int numlumps;

wad_file_t *W_AddFile (char *filename);

int	W_CheckNumForName (char* name);
int	W_GetNumForName (char* name);

int	W_LumpLength (unsigned int lump);
void    W_ReadLump (unsigned int lump, void *dest);

void*	W_CacheLumpNum (int lump, int tag);
void*	W_CacheLumpName (char* name, int tag);

void    W_GenerateHashTable(void);

extern unsigned int W_LumpNameHash(const char *s);

void    W_ReleaseLumpNum(int lump);
void    W_ReleaseLumpName(char *name);

void W_CheckCorrectIWAD(GameMission_t mission);

#endif
