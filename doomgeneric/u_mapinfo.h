//
// u_mapinfo.h - what a WAD says about its own maps: the UMAPINFO lump.
//
// See u_mapinfo.c.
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

#ifndef __U_MAPINFO__
#define __U_MAPINFO__

#include "doomtype.h"

// mapentry_t.flags
#define UMI_LABELCLEAR       1   // label = clear: the name alone on the automap
#define UMI_NOINTERMISSION   2   // nointermission = true
#define UMI_TEXTCLEAR        4   // intertext = clear
#define UMI_SECRETTEXTCLEAR  8   // intertextsecret = clear
#define UMI_BOSSCLEAR       16   // bossaction = clear

// How the game ends after a map, if it does
typedef enum
{
    UMI_END_CLEAR = -1,     // endgame = false: it does not, whatever the place
    UMI_END_NONE,           // nothing said
    UMI_END_GAME,           // endgame = true: as the map's place always ended
    UMI_END_PIC,            // endpic: a picture
    UMI_END_CAST,           // endcast: the cast
    UMI_END_BUNNY           // endbunny: the scroller of Episode 3
} umi_end_t;

// A line special to set off when the last thing of a type has died
typedef struct
{
    int type;               // mobjtype_t
    int special;
    int tag;
} umi_bossaction_t;

typedef struct mapentry_s
{
    char mapname[9];        // "E5M1", "MAP07"
    int episode;            // 1 in DOOM II
    int map;

    char *levelname;
    char *label;
    char *intertext;
    char *intertextsecret;

    // names of lumps and textures, empty when not given
    char levelpic[9];
    char nextmap[9];
    char nextsecret[9];
    char music[9];
    char skytexture[9];
    char endpic[9];
    char exitpic[9];
    char enterpic[9];
    char interbackdrop[9];
    char intermusic[9];

    int partime;            // seconds, 0 when not given
    int flags;
    umi_end_t end;

    int numbossactions;
    umi_bossaction_t *bossactions;
} mapentry_t;

// An entry for the episode menu
#define UMI_MAXEPISODES 8

typedef struct
{
    char patch[9];          // the picture of its name
    char *name;             // its name, for where the picture is missing
    char key;               // the menu's hot key
    int episode;            // where it starts
    int map;
} umi_episode_t;

extern umi_episode_t umi_episodes[UMI_MAXEPISODES];
extern int umi_numepisodes;
extern boolean umi_episodes_cleared;    // "episode = clear": not the game's own

// The entry of the map that is being played, or was until the intermission
// and finale that follow it; NULL when no WAD says anything about it.
extern mapentry_t *gamemapinfo;

// Reads a UMAPINFO lump. A later lump replaces what an earlier one said
// about the same map.
void U_ParseMapInfo(int lumpnum);

// Reads every UMAPINFO lump of the WADs that are loaded, in their order.
// Returns the number of maps that have an entry.
int U_LoadMapInfo(void);

mapentry_t *U_MapEntry(int episode, int map);

// "E5M1" or "MAP07" to numbers. False when the game that is running has
// no maps of such a name.
boolean U_MapForName(const char *name, int *episode, int *map);

// ... and back. The buffer is of nine characters.
void U_MapName(int episode, int map, char *name);

#endif
