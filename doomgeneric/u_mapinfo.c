//
// u_mapinfo.c - what a WAD says about its own maps: the UMAPINFO lump.
//
// DOOM knows what follows each of its own maps, what a level is called,
// which sky and music it has and where the game ends. A WAD that puts
// other maps into those places, or adds an episode, has no way to say
// otherwise; the engine has to know the WAD (as it knows No Rest for the
// Living, SIGIL and SIGIL II: d_main.c), or the WAD brings a description
// that engines agree on. UMAPINFO is that description: a text lump,
//
//     map MAP18
//     {
//         levelname = "The Express Elevator to Hell"
//         skytexture = "SKYM3"
//         nextsecret = "MAP21"
//     }
//
// and the recent releases of the add-ons all carry one. This file reads
// it; the game asks gamemapinfo where it would otherwise decide by the
// number of the map (g_game.c, f_finale.c, wi_stuff.c, hu_stuff.c,
// s_sound.c, p_enemy.c, m_menu.c).
//
// What an entry says, and what its silence means, is as in Woof (which
// descends from the first implementation, PrBoom+um): a map with an
// entry is followed by the map of the next number unless the entry says
// otherwise or its place is one where DOOM ends; a secret exit leads
// where the plain one does unless "nextsecret" is given. What is not
// about the order of maps (sky, music, par time, the action when a boss
// dies, the text between maps) stays as the engine has it for the place
// when the entry does not mention it.
//
// The names of the things for "bossaction" are from Woof's g_umapinfo.c:
//
//  Copyright(C) 2017 Christoph Oelckers
//  Copyright(C) 2021 Roman Fomin
//
// The rest:
//
//  Copyright(C) 2026 Luke Macken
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

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "doomdef.h"
#include "doomstat.h"
#include "info.h"
#include "m_argv.h"
#include "m_misc.h"
#include "u_mapinfo.h"
#include "w_wad.h"
#include "z_zone.h"

mapentry_t *gamemapinfo;

umi_episode_t umi_episodes[UMI_MAXEPISODES];
int umi_numepisodes;
boolean umi_episodes_cleared;

static mapentry_t *entries;
static int numentries;

// The things of the game by the names UMAPINFO has for them, in the
// order of mobjtype_t.
static const char *const actor_names[NUMMOBJTYPES] =
{
    "DoomPlayer", "ZombieMan", "ShotgunGuy", "Archvile", "ArchvileFire",
    "Revenant", "RevenantTracer", "RevenantTracerSmoke", "Fatso", "FatShot",
    "ChaingunGuy", "DoomImp", "Demon", "Spectre", "Cacodemon",
    "BaronOfHell", "BaronBall", "HellKnight", "LostSoul",
    "SpiderMastermind", "Arachnotron", "Cyberdemon", "PainElemental",
    "WolfensteinSS", "CommanderKeen", "BossBrain", "BossEye", "BossTarget",
    "SpawnShot", "SpawnFire", "ExplosiveBarrel", "DoomImpBall",
    "CacodemonBall", "Rocket", "PlasmaBall", "BFGBall", "ArachnotronPlasma",
    "BulletPuff", "Blood", "TeleportFog", "ItemFog", "TeleportDest",
    "BFGExtra", "GreenArmor", "BlueArmor", "HealthBonus", "ArmorBonus",
    "BlueCard", "RedCard", "YellowCard", "YellowSkull", "RedSkull",
    "BlueSkull", "Stimpack", "Medikit", "Soulsphere",
    "InvulnerabilitySphere", "Berserk", "BlurSphere", "RadSuit", "Allmap",
    "Infrared", "Megasphere", "Clip", "ClipBox", "RocketAmmo", "RocketBox",
    "Cell", "CellPack", "Shell", "ShellBox", "Backpack", "BFG9000",
    "Chaingun", "Chainsaw", "RocketLauncher", "PlasmaRifle", "Shotgun",
    "SuperShotgun", "TechLamp", "TechLamp2", "Column", "TallGreenColumn",
    "ShortGreenColumn", "TallRedColumn", "ShortRedColumn", "SkullColumn",
    "HeartColumn", "EvilEye", "FloatingSkull", "TorchTree", "BlueTorch",
    "GreenTorch", "RedTorch", "ShortBlueTorch", "ShortGreenTorch",
    "ShortRedTorch", "Stalagtite", "TechPillar", "CandleStick",
    "Candelabra", "BloodyTwitch", "Meat2", "Meat3", "Meat4", "Meat5",
    "NonsolidMeat2", "NonsolidMeat4", "NonsolidMeat3", "NonsolidMeat5",
    "NonsolidTwitch", "DeadCacodemon", "DeadMarine", "DeadZombieMan",
    "DeadDemon", "DeadLostSoul", "DeadDoomImp", "DeadShotgunGuy",
    "GibbedMarine", "GibbedMarineExtra", "HeadsOnAStick", "Gibs",
    "HeadOnAStick", "HeadCandles", "DeadStick", "LiveStick", "BigTree",
    "BurningBarrel", "HangNoGuts", "HangBNoBrain", "HangTLookingDown",
    "HangTSkull", "HangTLookingUp", "HangTNoBrain", "ColonGibs",
    "SmallBloodPool", "BrainStem",
};

//
// The words of the lump
//

enum
{
    T_END,
    T_NAME,         // map, levelname, true, clear, E1M1
    T_STRING,       // "..."
    T_NUMBER,
    T_SIGN          // { } = ,
};

typedef struct
{
    const char *at;     // what is left of the text
    int line;
    int type;           // of the word just read
    char *text;         // T_NAME, T_STRING; room for the whole lump
    int number;         // T_NUMBER
    int sign;           // T_SIGN
    boolean failed;
} scan_t;

static void Fail(scan_t *s, const char *why, ...)
{
    va_list args;

    if (s->failed)
    {
        return;
    }
    s->failed = true;

    printf("UMAPINFO, line %d: ", s->line);
    va_start(args, why);
    vprintf(why, args);
    va_end(args);
    printf(" (the rest of the lump is not read)\n");
}

static void Next(scan_t *s)
{
    const char *p = s->at;
    char *out = s->text;

    // blanks and comments
    for (;;)
    {
        if (*p == '\n')
        {
            s->line++;
            p++;
        }
        else if (isspace((unsigned char) *p))
        {
            p++;
        }
        else if (p[0] == '/' && p[1] == '/')
        {
            while (*p && *p != '\n')
            {
                p++;
            }
        }
        else if (p[0] == '/' && p[1] == '*')
        {
            p += 2;
            while (*p && !(p[0] == '*' && p[1] == '/'))
            {
                if (*p == '\n')
                {
                    s->line++;
                }
                p++;
            }
            if (*p)
            {
                p += 2;
            }
        }
        else
        {
            break;
        }
    }

    if (!*p)
    {
        s->type = T_END;
    }
    else if (*p == '"')
    {
        int start = s->line;

        s->type = T_STRING;
        p++;
        while (*p && *p != '"')
        {
            if (*p == '\\' && p[1])
            {
                p++;
                *out++ = *p == 'n' ? '\n' : *p == 't' ? '\t' : *p;
                p++;
            }
            else
            {
                if (*p == '\n')
                {
                    s->line++;
                }
                *out++ = *p++;
            }
        }
        if (*p)
        {
            p++;
        }
        else
        {
            s->line = start;
            Fail(s, "a text without its closing quote");
        }
    }
    else if (isdigit((unsigned char) *p)
          || ((*p == '-' || *p == '+') && isdigit((unsigned char) p[1])))
    {
        char *end;

        s->type = T_NUMBER;
        s->number = strtol(p, &end, 0);
        p = end;
    }
    else if (isalpha((unsigned char) *p) || *p == '_')
    {
        s->type = T_NAME;
        while (isalnum((unsigned char) *p) || *p == '_')
        {
            *out++ = *p++;
        }
    }
    else
    {
        s->type = T_SIGN;
        s->sign = *p++;
    }

    *out = '\0';
    s->at = p;
}

static boolean IsSign(scan_t *s, int sign)
{
    return s->type == T_SIGN && s->sign == sign;
}

// The word just read has to be of this kind; on to the next.
static boolean Expect(scan_t *s, int type, const char *what)
{
    if (s->failed)
    {
        return false;
    }
    if (s->type != type)
    {
        Fail(s, "%s expected", what);
        return false;
    }
    return true;
}

static void ExpectSign(scan_t *s, int sign)
{
    if (!s->failed && !IsSign(s, sign))
    {
        Fail(s, "'%c' expected", sign);
    }
    Next(s);
}

//
// Values
//

static void SetString(char **to, const char *from)
{
    free(*to);
    *to = M_StringDuplicate(from);
}

// "one", "two", ...: a text of several lines
static char *ReadLines(scan_t *s)
{
    char *text = NULL;

    for (;;)
    {
        if (!Expect(s, T_STRING, "a text"))
        {
            break;
        }
        if (text == NULL)
        {
            text = M_StringDuplicate(s->text);
        }
        else
        {
            char *longer = M_StringJoin(text, "\n", s->text, NULL);

            free(text);
            text = longer;
        }
        Next(s);
        if (!IsSign(s, ','))
        {
            break;
        }
        Next(s);
    }

    return text;
}

// The name of a lump or a texture, of eight characters at most
static void ReadLumpName(scan_t *s, char *name)
{
    if (!Expect(s, T_STRING, "a name in quotes"))
    {
        return;
    }
    if (strlen(s->text) > 8)
    {
        Fail(s, "\"%s\" is longer than the eight characters of a name", s->text);
        return;
    }
    M_StringCopy(name, s->text, 9);
    M_ForceUppercase(name);
    Next(s);
}

static boolean ReadBool(scan_t *s)
{
    boolean value = false;

    if (Expect(s, T_NAME, "true or false"))
    {
        if (!strcasecmp(s->text, "true"))
        {
            value = true;
        }
        else if (strcasecmp(s->text, "false"))
        {
            Fail(s, "true or false expected");
        }
        Next(s);
    }

    return value;
}

static int ReadNumber(scan_t *s)
{
    int value = 0;

    if (Expect(s, T_NUMBER, "a number"))
    {
        value = s->number;
        Next(s);
    }

    return value;
}

// "clear" where a property takes that word or a value
static boolean ReadClear(scan_t *s)
{
    if (s->type != T_NAME)
    {
        return false;
    }
    if (strcasecmp(s->text, "clear"))
    {
        Fail(s, "\"clear\" or a value expected");
    }
    Next(s);
    return true;
}

//
// Maps and their names
//

void U_MapName(int episode, int map, char *name)
{
    if (gamemode == commercial)
    {
        M_snprintf(name, 9, "MAP%02d", map);
    }
    else
    {
        M_snprintf(name, 9, "E%dM%d", episode, map);
    }
}

boolean U_MapForName(const char *name, int *episode, int *map)
{
    char upper[9], canonical[9];
    int e = 1, m = 0;

    if (strlen(name) > 8)
    {
        return false;
    }
    M_StringCopy(upper, name, sizeof(upper));
    M_ForceUppercase(upper);

    if (gamemode == commercial)
    {
        if (sscanf(upper, "MAP%d", &m) != 1)
        {
            return false;
        }
    }
    else if (sscanf(upper, "E%dM%d", &e, &m) != 2)
    {
        return false;
    }

    if (e < 1 || m < 1)
    {
        return false;
    }

    // nothing but the name: not "MAP1", not "E1M1X"
    U_MapName(e, m, canonical);
    if (strcmp(upper, canonical))
    {
        return false;
    }

    if (episode)
    {
        *episode = e;
    }
    if (map)
    {
        *map = m;
    }
    return true;
}

mapentry_t *U_MapEntry(int episode, int map)
{
    int i;

    for (i = 0; i < numentries; i++)
    {
        if (entries[i].map == map
         && (gamemode == commercial || entries[i].episode == episode))
        {
            return &entries[i];
        }
    }

    return NULL;
}

static void FreeEntry(mapentry_t *entry)
{
    free(entry->levelname);
    free(entry->label);
    free(entry->intertext);
    free(entry->intertextsecret);
    free(entry->bossactions);
}

//
// The episode menu
//

static void AddEpisode(mapentry_t *entry, const char *patch,
                       const char *name, char key)
{
    umi_episode_t *epi = NULL;
    int i;

    // an episode that starts where one already does takes its place
    for (i = 0; i < umi_numepisodes; i++)
    {
        if (umi_episodes[i].episode == entry->episode
         && umi_episodes[i].map == entry->map)
        {
            epi = &umi_episodes[i];
        }
    }
    if (epi == NULL)
    {
        if (umi_numepisodes == UMI_MAXEPISODES)
        {
            return;
        }
        epi = &umi_episodes[umi_numepisodes++];
        epi->name = NULL;
    }

    M_StringCopy(epi->patch, patch, sizeof(epi->patch));
    SetString(&epi->name, name ? name : "");
    epi->key = key;
    epi->episode = entry->episode;
    epi->map = entry->map;
}

//
// One property of a map: name = value
//

static void ReadProperty(scan_t *s, mapentry_t *entry)
{
    char name[32];

    if (!Expect(s, T_NAME, "the name of a property"))
    {
        return;
    }
    M_StringCopy(name, s->text, sizeof(name));
    Next(s);
    ExpectSign(s, '=');
    if (s->failed)
    {
        return;
    }

    if (!strcasecmp(name, "levelname"))
    {
        if (Expect(s, T_STRING, "a text"))
        {
            SetString(&entry->levelname, s->text);
            Next(s);
        }
    }
    else if (!strcasecmp(name, "label"))
    {
        if (ReadClear(s))
        {
            entry->flags |= UMI_LABELCLEAR;
        }
        else if (Expect(s, T_STRING, "a text"))
        {
            entry->flags &= ~UMI_LABELCLEAR;
            SetString(&entry->label, s->text);
            Next(s);
        }
    }
    else if (!strcasecmp(name, "episode"))
    {
        if (ReadClear(s))
        {
            umi_numepisodes = 0;
            umi_episodes_cleared = true;
        }
        else
        {
            char patch[9] = "";
            char *alt = NULL;
            char key = 0;

            ReadLumpName(s, patch);
            if (IsSign(s, ','))
            {
                Next(s);
                if (Expect(s, T_STRING, "a text"))
                {
                    alt = M_StringDuplicate(s->text);
                    Next(s);
                }
                if (IsSign(s, ','))
                {
                    Next(s);
                    if (Expect(s, T_STRING, "a text"))
                    {
                        key = tolower((unsigned char) s->text[0]);
                        Next(s);
                    }
                }
            }
            if (!s->failed)
            {
                AddEpisode(entry, patch, alt, key);
            }
            free(alt);
        }
    }
    else if (!strcasecmp(name, "next"))
    {
        ReadLumpName(s, entry->nextmap);
        if (!s->failed && !U_MapForName(entry->nextmap, NULL, NULL))
        {
            Fail(s, "%s is not the name of a map", entry->nextmap);
        }
    }
    else if (!strcasecmp(name, "nextsecret"))
    {
        ReadLumpName(s, entry->nextsecret);
        if (!s->failed && !U_MapForName(entry->nextsecret, NULL, NULL))
        {
            Fail(s, "%s is not the name of a map", entry->nextsecret);
        }
    }
    else if (!strcasecmp(name, "levelpic"))
    {
        ReadLumpName(s, entry->levelpic);
    }
    else if (!strcasecmp(name, "skytexture"))
    {
        ReadLumpName(s, entry->skytexture);
    }
    else if (!strcasecmp(name, "music"))
    {
        ReadLumpName(s, entry->music);
    }
    else if (!strcasecmp(name, "endpic"))
    {
        ReadLumpName(s, entry->endpic);
        entry->end = UMI_END_PIC;
    }
    else if (!strcasecmp(name, "endcast"))
    {
        entry->end = ReadBool(s) ? UMI_END_CAST : UMI_END_CLEAR;
    }
    else if (!strcasecmp(name, "endbunny"))
    {
        entry->end = ReadBool(s) ? UMI_END_BUNNY : UMI_END_CLEAR;
    }
    else if (!strcasecmp(name, "endgame"))
    {
        entry->end = ReadBool(s) ? UMI_END_GAME : UMI_END_CLEAR;
    }
    else if (!strcasecmp(name, "exitpic"))
    {
        ReadLumpName(s, entry->exitpic);
    }
    else if (!strcasecmp(name, "enterpic"))
    {
        ReadLumpName(s, entry->enterpic);
    }
    else if (!strcasecmp(name, "nointermission"))
    {
        if (ReadBool(s))
        {
            entry->flags |= UMI_NOINTERMISSION;
        }
        else
        {
            entry->flags &= ~UMI_NOINTERMISSION;
        }
    }
    else if (!strcasecmp(name, "partime"))
    {
        entry->partime = ReadNumber(s);
    }
    else if (!strcasecmp(name, "intertext"))
    {
        if (ReadClear(s))
        {
            entry->flags |= UMI_TEXTCLEAR;
        }
        else
        {
            entry->flags &= ~UMI_TEXTCLEAR;
            free(entry->intertext);
            entry->intertext = ReadLines(s);
        }
    }
    else if (!strcasecmp(name, "intertextsecret"))
    {
        if (ReadClear(s))
        {
            entry->flags |= UMI_SECRETTEXTCLEAR;
        }
        else
        {
            entry->flags &= ~UMI_SECRETTEXTCLEAR;
            free(entry->intertextsecret);
            entry->intertextsecret = ReadLines(s);
        }
    }
    else if (!strcasecmp(name, "interbackdrop"))
    {
        ReadLumpName(s, entry->interbackdrop);
    }
    else if (!strcasecmp(name, "intermusic"))
    {
        ReadLumpName(s, entry->intermusic);
    }
    else if (!strcasecmp(name, "bossaction"))
    {
        if (!Expect(s, T_NAME, "\"clear\" or the name of a thing"))
        {
            return;
        }
        if (!strcasecmp(s->text, "clear"))
        {
            entry->flags |= UMI_BOSSCLEAR;
            free(entry->bossactions);
            entry->bossactions = NULL;
            entry->numbossactions = 0;
            Next(s);
        }
        else
        {
            int type, special, tag;

            for (type = 0; type < NUMMOBJTYPES; type++)
            {
                if (!strcasecmp(s->text, actor_names[type]))
                {
                    break;
                }
            }
            // (a thing of another engine: read, and left out)
            Next(s);
            ExpectSign(s, ',');
            special = ReadNumber(s);
            ExpectSign(s, ',');
            tag = ReadNumber(s);

            // No special without a tag, unless it ends the level: it
            // would act on whatever is behind the first line of the map.
            if (!s->failed && type < NUMMOBJTYPES
             && (tag != 0 || special == 11 || special == 51
              || special == 52 || special == 124))
            {
                entry->flags &= ~UMI_BOSSCLEAR;
                entry->bossactions = realloc(entry->bossactions,
                    (entry->numbossactions + 1) * sizeof(umi_bossaction_t));
                entry->bossactions[entry->numbossactions].type = type;
                entry->bossactions[entry->numbossactions].special = special;
                entry->bossactions[entry->numbossactions].tag = tag;
                entry->numbossactions++;
            }
        }
    }
    else
    {
        // Not known here (other engines have properties of their own):
        // its values are passed over.
        for (;;)
        {
            if (s->type == T_END || s->type == T_SIGN)
            {
                Fail(s, "a value expected for \"%s\"", name);
                break;
            }
            Next(s);
            if (!IsSign(s, ','))
            {
                break;
            }
            Next(s);
        }
    }
}

// What follows a map whose entry does not say: the end where DOOM ends,
// the map of the next number everywhere else.
static void DefaultOrder(mapentry_t *entry)
{
    if (entry->end > UMI_END_NONE)
    {
        entry->nextmap[0] = '\0';
        return;
    }
    if (entry->nextmap[0] || entry->end == UMI_END_CLEAR)
    {
        return;
    }

    if (gamemode == commercial)
    {
        if (entry->map == 30)
        {
            entry->end = UMI_END_CAST;
            return;
        }
    }
    else if (entry->map == 8 && entry->episode <= 4)
    {
        static const char *const pics[] = { "CREDIT", "VICTORY2", "", "ENDPIC" };

        if (entry->episode == 3)
        {
            entry->end = UMI_END_BUNNY;
        }
        else
        {
            entry->end = UMI_END_PIC;
            M_StringCopy(entry->endpic,
                         entry->episode == 1 && gamemode != retail
                             ? "HELP2" : pics[entry->episode - 1],
                         sizeof(entry->endpic));
        }
        return;
    }

    U_MapName(entry->episode, entry->map + 1, entry->nextmap);
}

void U_ParseMapInfo(int lumpnum)
{
    int length = W_LumpLength(lumpnum);
    char *text = malloc(length + 1);
    scan_t scan, *s = &scan;
    int i;

    W_ReadLump(lumpnum, text);
    text[length] = '\0';

    memset(s, 0, sizeof(*s));
    s->at = text;
    s->line = 1;
    s->text = malloc(length + 1);

    Next(s);

    while (!s->failed && s->type != T_END)
    {
        mapentry_t entry;

        memset(&entry, 0, sizeof(entry));

        // map E5M1 {
        if (!Expect(s, T_NAME, "\"map\"") || strcasecmp(s->text, "map"))
        {
            Fail(s, "\"map\" expected");
            break;
        }
        Next(s);
        if (!Expect(s, T_NAME, "the name of a map"))
        {
            break;
        }
        if (!U_MapForName(s->text, &entry.episode, &entry.map))
        {
            Fail(s, "%s is not the name of a map", s->text);
            break;
        }
        U_MapName(entry.episode, entry.map, entry.mapname);
        Next(s);
        ExpectSign(s, '{');

        while (!s->failed && !IsSign(s, '}'))
        {
            ReadProperty(s, &entry);
        }

        if (s->failed)
        {
            FreeEntry(&entry);
            break;
        }
        Next(s);        // }

        DefaultOrder(&entry);

        // this map's entry of an earlier lump goes
        for (i = 0; i < numentries; i++)
        {
            if (!strcmp(entries[i].mapname, entry.mapname))
            {
                FreeEntry(&entries[i]);
                break;
            }
        }
        if (i == numentries)
        {
            entries = realloc(entries, ++numentries * sizeof(mapentry_t));
        }
        entries[i] = entry;
    }

    free(s->text);
    free(text);
}

int U_LoadMapInfo(void)
{
    unsigned int i;

    //!
    // @vanilla
    //
    // Do not read the UMAPINFO lumps of the WADs: every map is followed
    // by what the game has always had in its place.
    //
    if (M_CheckParm("-nomapinfo"))
    {
        return 0;
    }

    for (i = 0; i < numlumps; i++)
    {
        if (!strncasecmp(lumpinfo[i].name, "UMAPINFO", 8))
        {
            U_ParseMapInfo(i);
        }
    }

    return numentries;
}
