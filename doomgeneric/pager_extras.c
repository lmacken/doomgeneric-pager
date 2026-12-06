//
// pager_extras.c - conveniences for playing on the Pager, which has a
// D-pad, two buttons, a vibration motor and four lights, and no keyboard.
//
// Every one is a setting the player can change while playing (Options,
// "Pager extras"), with an option that says what a first start begins
// with. The settings are kept here; what each one does is done where the
// game does that kind of thing:
//
//   -alwaysrun <0|1>   run without a run key, which the Pager does not
//                      have (default 0). In G_BuildTiccmd, so it is part of
//                      the player's input and demos and net games work as
//                      ever.
//   -autouse <0|1>     open the door or press the switch the player walks
//                      up to: not exits, and not without the key (default
//                      0). In G_BuildTiccmd too, with P_AutoUseLine.
//   -autosave <0|1>    save at the start of every level; dying then goes
//                      back to the last save of the level instead of a
//                      pistol start (default 0). In g_game.c; never in a
//                      demo or a net game.
//   -secrets <0|1>     say so when a secret is found (default 0). In
//                      p_spec.c.
//   -crosshair <0-2>   1: a cross where the shots go; 2: it turns red when
//                      something would be hit (default 0). Here.
//
//   -features <file>   remember what is changed in the menu in this file.
//                      What it holds wins over the options above.
//

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "doomstat.h"
#include "i_video.h"
#include "m_argv.h"
#include "m_misc.h"
#include "p_local.h"
#include "r_state.h"
#include "v_video.h"
#include "w_wad.h"
#include "z_zone.h"

#include "pager_extras.h"

static const char *const off_on[] = { "OFF", "ON" };
static const char *const cross_states[] = { "OFF", "ON", "TARGET" };

pgx_t pgx[PGX_COUNT] =
{
    { "alwaysrun", "ALWAYS RUN",     "RUN WITHOUT A RUN KEY",          0, 1, off_on },
    { "autouse",   "AUTO USE",       "DOORS AND SWITCHES YOU WALK UP TO", 0, 1, off_on },
    { "autosave",  "AUTOSAVE",       "SAVE EACH LEVEL, RELOAD ON DEATH", 0, 1, off_on },
    { "secrets",   "SECRET MESSAGE", "SAY WHEN A SECRET IS FOUND",     0, 1, off_on },
    { "crosshair", "CROSSHAIR",      "TARGET: RED WHEN A SHOT WOULD HIT", 0, 2, cross_states },
};

static const char *features_file;

// ---- the settings --------------------------------------------------------------

static void Clamp (pgx_t *x, int v)
{
    x->value = v < 0 ? 0 : v > x->max ? x->max : v;
}

static void LoadFeatures (void)
{
    char line[80], name[32];
    FILE *f;
    int v, i;

    if (features_file == NULL || (f = fopen (features_file, "r")) == NULL)
        return;
    while (fgets (line, sizeof (line), f) != NULL)
    {
        if (sscanf (line, "%31s %d", name, &v) != 2)
            continue;
        for (i = 0; i < PGX_COUNT; i++)
        {
            if (!strcmp (name, pgx[i].name))
                Clamp (&pgx[i], v);
        }
    }
    fclose (f);
}

static void SaveFeatures (void)
{
    FILE *f;
    int i;

    if (features_file == NULL || (f = fopen (features_file, "w")) == NULL)
        return;
    for (i = 0; i < PGX_COUNT; i++)
        fprintf (f, "%s %d\n", pgx[i].name, pgx[i].value);
    fclose (f);
}

void PGX_Init (void)
{
    char opt[40];
    int i, p;

    for (i = 0; i < PGX_COUNT; i++)
    {
        M_snprintf (opt, sizeof (opt), "-%s", pgx[i].name);
        p = M_CheckParmWithArgs (opt, 1);
        if (p)
            Clamp (&pgx[i], atoi (myargv[p + 1]));
    }

    p = M_CheckParmWithArgs ("-features", 1);
    if (p)
    {
        features_file = myargv[p + 1];
        LoadFeatures ();
    }

    printf ("PGX_Init:");
    for (i = 0; i < PGX_COUNT; i++)
        printf (" %s %d", pgx[i].name, pgx[i].value);
    printf ("\n");
}

void PGX_Change (pgx_id_t id, int dir)
{
    pgx_t *x = &pgx[id];

    x->value += dir ? 1 : -1;
    if (x->value > x->max)
        x->value = 0;
    else if (x->value < 0)
        x->value = x->max;

    SaveFeatures ();
}

// ---- the crosshair ---------------------------------------------------------------

// The palette entry nearest to a colour.
static int NearestColour (const byte *pal, int r, int g, int b)
{
    int best = 0, bestd = 1 << 30, i;

    for (i = 0; i < 256; i++)
    {
        int dr = pal[3 * i] - r, dg = pal[3 * i + 1] - g, db = pal[3 * i + 2] - b;
        int d = dr * dr + dg * dg + db * db;

        if (d < bestd)
        {
            bestd = d;
            best = i;
        }
    }
    return best;
}

// A bar with a dark edge round it, so that it shows on any wall.
static void Bar (int x, int y, int w, int h, int colour, int edge)
{
    if (x < 1 || y < 1 || x + w + 1 > SCREENWIDTH || y + h + 1 > SCREENHEIGHT)
        return;
    V_DrawFilledBox (x - 1, y - 1, w + 2, h + 2, edge);
    V_DrawFilledBox (x, y, w, h, colour);
}

// Four short bars round the point the shots go to: the middle of the view,
// whatever its size. With -crosshair 2 they turn red while the game's own
// aiming finds something there (which is what a shot would hit, at any
// height: DOOM aims up and down by itself). That asks the game between
// tics, so it is left out, and the cross stays white, wherever others must
// arrive at the same game as this machine: net games and demos.
void PGX_DrawCrosshair (void)
{
    static int white = -1, red, black;
    const player_t *player = &players[displayplayer];
    int cx, cy, colour;

    if (!pgx_crosshair || player->playerstate != PST_LIVE || player->mo == NULL)
        return;

    if (white < 0)
    {
        const byte *pal = W_CacheLumpName ("PLAYPAL", PU_CACHE);

        white = NearestColour (pal, 255, 255, 255);
        red = NearestColour (pal, 255, 0, 0);
        black = NearestColour (pal, 0, 0, 0);
    }

    colour = white;
    if (pgx_crosshair >= 2 && !netgame && !demoplayback && !demorecording)
    {
        // Looking only: it draws no random numbers. Of what it leaves
        // behind, the game reads one thing before setting it again: the
        // range of the last attack, by which a puff of smoke tells a
        // punch from a shot (P_SpawnPuff). That is put back.
        fixed_t range = attackrange;

        P_AimLineAttack (player->mo, player->mo->angle, 16 * 64 * FRACUNIT);
        attackrange = range;
        if (linetarget != NULL)
            colour = red;
    }

    cx = viewwindowx + scaledviewwidth / 2;
    cy = viewwindowy + viewheight / 2;

    Bar (cx - 8, cy - 1, 5, 2, colour, black);      // left
    Bar (cx + 3, cy - 1, 5, 2, colour, black);      // right
    Bar (cx - 1, cy - 8, 2, 5, colour, black);      // up
    Bar (cx - 1, cy + 3, 2, 5, colour, black);      // down
}
