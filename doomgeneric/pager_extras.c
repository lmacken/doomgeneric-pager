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
//
//   -features <file>   remember what is changed in the menu in this file.
//                      What it holds wins over the options above.
//

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "m_argv.h"
#include "m_misc.h"

#include "pager_extras.h"

static const char *const off_on[] = { "OFF", "ON" };

pgx_t pgx[PGX_COUNT] =
{
    { "alwaysrun", "ALWAYS RUN",     "RUN WITHOUT A RUN KEY",          0, 1, off_on },
    { "autouse",   "AUTO USE",       "DOORS AND SWITCHES YOU WALK UP TO", 0, 1, off_on },
    { "autosave",  "AUTOSAVE",       "SAVE EACH LEVEL, RELOAD ON DEATH", 0, 1, off_on },
    { "secrets",   "SECRET MESSAGE", "SAY WHEN A SECRET IS FOUND",     0, 1, off_on },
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
