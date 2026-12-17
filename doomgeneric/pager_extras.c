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
//                      1). In G_BuildTiccmd too, with P_AutoUseLine.
//   -autosave <0|1>    save at the start of every level; dying then goes
//                      back to the last save of the level instead of a
//                      pistol start (default 1). In g_game.c; never in a
//                      demo or a net game.
//   -secrets <0|1>     say so when a secret is found (default 1; DOOM
//                      itself says nothing, and counts them up at the end
//                      of the level). In p_spec.c.
//   -crosshair <0-2>   1: a cross where the shots go; 2: it turns red when
//                      something would be hit (default 0). Here.
//   -statusbar <0-2>   0: the HUD, health, armour, ammo and keys drawn
//                      over a view that fills the screen (default). 1:
//                      DOOM's status bar across the width, with the view
//                      above it. 2: the bar at its own size, centred.
//                      -sbar hud|stretch|1x says the same by name. In
//                      v_video.c (v_barmode) and st_stuff.c; here it can
//                      be changed while the game runs.
//   -vibrate <0-2>     the motor, 1: when hurt; 2: also for the player's
//                      own guns and for pickups (default 2). Here, called
//                      from p_inter.c and p_pspr.c.
//   -leds <0|1>        the D-pad lights flash red when hurt, and are dark
//                      otherwise (default 1). Here.
//   -music <0-3>       music on the buzzer, which has no bass (default
//                      1). 0: none. 1: the Sound Blaster's OPL chip in
//                      software, its drums played by a kit of the
//                      mixer's; 2: two square-wave voices; 3: those and
//                      soft drums on a voice of their own. In
//                      i_pagersound.c, where the setups are
//                      (I_PagerSound_SetMusic): the song that is on
//                      starts again in the new one.
//   -fxlog <file>      note every switch of the motor and the lights there
//
//   -features <file>   remember what is changed in the menu in this file.
//                      What it holds wins over the options above.
//
// The motor and the lights are plain files (a GPIO and LED class devices)
// that need switching off again on time, also when the game is busy
// loading a level, so a small thread does it. Where the files are not
// there, as on anything that is not a Pager, nothing happens.
// PAGER_VIBRATOR and PAGER_LEDS name other files to write to, for testing
// off the device.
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

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "doomstat.h"
#include "i_pagersound.h"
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
static const char *const bar_states[] = { "HUD", "BAR", "BAR 1:1" };
static const char *const vib_states[] = { "OFF", "HITS", "ALL" };
static const char *const music_states[] = { "OFF", "OPL", "PULSE", "PULSE+DRUMS" };

pgx_t pgx[PGX_COUNT] =
{
    { "alwaysrun", "ALWAYS RUN",     "RUN WITHOUT A RUN KEY",          0, 1, off_on },
    { "autouse",   "AUTO USE",       "DOORS AND SWITCHES YOU WALK UP TO", 1, 1, off_on },
    { "autosave",  "AUTOSAVE",       "SAVE EACH LEVEL, RELOAD ON DEATH", 1, 1, off_on },
    { "secrets",   "SECRET MESSAGE", "SAY WHEN A SECRET IS FOUND",     1, 1, off_on },
    { "crosshair", "CROSSHAIR",      "TARGET: RED WHEN A SHOT WOULD HIT", 0, 2, cross_states },
    { "statusbar", "STATUS BAR",     "DOOM'S BAR, OR A HUD AND MORE TO SEE", 0, 2, bar_states },
    { "vibrate",   "VIBRATION",      "ALL: ALSO YOUR GUNS AND PICKUPS", 2, 2, vib_states },
    { "leds",      "D-PAD LIGHTS",   "FLASH RED WHEN YOU ARE HIT",     1, 1, off_on },
    { "music",     "MUSIC",          "",                               1, PAGER_MUSIC_MODES - 1, music_states },
};

static const char *features_file;

// ---- the motor and the lights -----------------------------------------------

#define NUM_LEDS    4
#define RUMBLE_MAX  400         // ms: nothing keeps the motor on longer
#define FLASH_MAX   700

enum { LEDS_SAVED, LEDS_DARK, LEDS_RED };

static const char *const led_names[NUM_LEDS] = { "up", "down", "left", "right" };
static const char *const led_colours[3] = { "red", "green", "blue" };

static int vib_fd = -1;
static int led_fd[NUM_LEDS][3];
static char led_saved[NUM_LEDS][3];     // '0' or '1', as found
static boolean fx_opened, fx_have_leds;
static FILE *fx_log;

static pthread_t fx_thread;
static boolean fx_running;
static pthread_mutex_t fx_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t fx_wake;
static volatile boolean fx_quit;        // also set by PGX_Reset, in a signal handler
static uint64_t motor_until, flash_until;   // CLOCK_MONOTONIC ms
static boolean leds_wanted;                 // the setting, for the thread
static boolean motor_on;
static int leds_state = LEDS_SAVED;

static uint64_t NowMs (void)
{
    struct timespec ts;

    clock_gettime (CLOCK_MONOTONIC, &ts);
    return (uint64_t) ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void Put (int fd, char c)
{
    if (fd >= 0 && pwrite (fd, &c, 1, 0) < 0)
    {
        // the device went away; nothing to be done about it here
    }
}

static void SetMotor (boolean on)
{
    if (on == motor_on)
        return;
    motor_on = on;
    Put (vib_fd, on ? '1' : '0');
    if (fx_log != NULL)
    {
        fprintf (fx_log, "%llu motor %d\n", (unsigned long long) NowMs (), on);
        fflush (fx_log);
    }
}

static void SetLeds (int state)
{
    int i, c;

    if (state == leds_state || !fx_have_leds)
        return;
    leds_state = state;
    for (i = 0; i < NUM_LEDS; i++)
    {
        for (c = 0; c < 3; c++)
        {
            char v = state == LEDS_SAVED ? led_saved[i][c]
                   : state == LEDS_RED && c == 0 ? '1' : '0';
            Put (led_fd[i][c], v);
        }
    }
    if (fx_log != NULL)
    {
        fprintf (fx_log, "%llu leds %s\n", (unsigned long long) NowMs (),
                 state == LEDS_SAVED ? "as found" : state == LEDS_RED ? "red" : "dark");
        fflush (fx_log);
    }
}

// Switches things on when asked and off when their time is up.
static void *FxThread (void *arg)
{
    (void) arg;

    pthread_mutex_lock (&fx_lock);
    for (;;)
    {
        uint64_t now = NowMs (), next = 0;

        SetMotor (!fx_quit && motor_until > now);
        SetLeds (fx_quit || !leds_wanted ? LEDS_SAVED
                 : flash_until > now ? LEDS_RED : LEDS_DARK);
        if (fx_quit)
            break;

        if (motor_until > now)
            next = motor_until;
        if (flash_until > now && (next == 0 || flash_until < next))
            next = flash_until;

        if (next == 0)
        {
            pthread_cond_wait (&fx_wake, &fx_lock);
        }
        else
        {
            struct timespec ts;

            ts.tv_sec = next / 1000;
            ts.tv_nsec = (next % 1000) * 1000000;
            pthread_cond_timedwait (&fx_wake, &fx_lock, &ts);
        }
    }
    pthread_mutex_unlock (&fx_lock);
    return NULL;
}

static void FxShutdown (void)
{
    if (!fx_running)
        return;
    pthread_mutex_lock (&fx_lock);
    fx_quit = true;
    pthread_cond_signal (&fx_wake);
    pthread_mutex_unlock (&fx_lock);
    pthread_join (fx_thread, NULL);     // it leaves the motor off, the lights as found
    fx_running = false;
}

// For the signal handler of a game that is being killed, where the exit
// handlers do not run: the motor off and the lights as found, with nothing
// but writes to files that are open already. The thread may be in the
// middle of a switch of its own; it is told to stop first, and the process
// is gone a moment later.
void PGX_Reset (void)
{
    int i, c;

    if (!fx_running)
        return;
    fx_quit = true;
    if (fx_have_leds && leds_state != LEDS_SAVED)
    {
        for (i = 0; i < NUM_LEDS; i++)
            for (c = 0; c < 3; c++)
                Put (led_fd[i][c], led_saved[i][c]);
    }
    Put (vib_fd, '0');
}

// Open the device files and start the thread, the first time either is
// wanted. Returns false if there is nothing to drive.
static boolean FxStart (void)
{
    const char *vib = getenv ("PAGER_VIBRATOR");
    const char *leds = getenv ("PAGER_LEDS");
    pthread_condattr_t attr;
    char path[160];
    int i, c, p;

    if (fx_opened)
        return fx_running;
    fx_opened = true;

    p = M_CheckParmWithArgs ("-fxlog", 1);
    if (p)
        fx_log = fopen (myargv[p + 1], "a");

    vib_fd = open (vib != NULL ? vib : "/sys/class/gpio/vibrator/value",
                   O_WRONLY | O_CLOEXEC);
    if (vib_fd < 0)
        printf ("PGX_Init: no vibration motor (%s)\n", strerror (errno));

    fx_have_leds = true;
    for (i = 0; i < NUM_LEDS; i++)
    {
        for (c = 0; c < 3; c++)
        {
            M_snprintf (path, sizeof (path), "%s/%s-led-%s/brightness",
                        leds != NULL ? leds : "/sys/class/leds",
                        led_names[i], led_colours[c]);
            led_fd[i][c] = open (path, O_RDWR | O_CLOEXEC);
            led_saved[i][c] = '0';
            if (led_fd[i][c] < 0 || pread (led_fd[i][c], &led_saved[i][c], 1, 0) != 1)
                fx_have_leds = false;
            if (led_saved[i][c] != '0')
                led_saved[i][c] = '1';
        }
    }
    if (!fx_have_leds)
        printf ("PGX_Init: no D-pad lights\n");

    if (vib_fd < 0 && !fx_have_leds)
        return false;

    // deadlines are on the monotonic clock
    pthread_condattr_init (&attr);
    pthread_condattr_setclock (&attr, CLOCK_MONOTONIC);
    pthread_cond_init (&fx_wake, &attr);
    pthread_condattr_destroy (&attr);

    if (pthread_create (&fx_thread, NULL, FxThread, NULL) != 0)
    {
        printf ("PGX_Init: no thread for the motor and the lights\n");
        return false;
    }
    fx_running = true;
    // however the game ends; when it is killed, the backend's signal
    // handler calls PGX_Reset instead
    atexit (FxShutdown);
    return true;
}

static void Rumble (int ms)
{
    uint64_t until;

    if (!FxStart ())
        return;
    if (ms > RUMBLE_MAX)
        ms = RUMBLE_MAX;
    pthread_mutex_lock (&fx_lock);
    until = NowMs () + ms;
    if (until > motor_until)
        motor_until = until;
    pthread_cond_signal (&fx_wake);
    pthread_mutex_unlock (&fx_lock);
}

static void Flash (int ms)
{
    uint64_t until;

    if (!FxStart ())
        return;
    if (ms > FLASH_MAX)
        ms = FLASH_MAX;
    pthread_mutex_lock (&fx_lock);
    until = NowMs () + ms;
    if (until > flash_until)
        flash_until = until;
    pthread_cond_signal (&fx_wake);
    pthread_mutex_unlock (&fx_lock);
}

// The lights setting changed: dark while it is on, as found when off.
static void ApplyLeds (void)
{
    if (!pgx_leds && !fx_running)
        return;                         // never touched: leave them alone
    if (!FxStart ())
        return;
    pthread_mutex_lock (&fx_lock);
    leds_wanted = pgx_leds != 0;
    pthread_cond_signal (&fx_wake);
    pthread_mutex_unlock (&fx_lock);
}

void PGX_Damage (int damage)
{
    if (demoplayback || damage <= 0)
        return;
    if (pgx_vibrate)
        Rumble (60 + damage * 4);       // 100 ms for a scratch, 400 for a rocket
    if (pgx_leds)
        Flash (150 + damage * 6);
}

void PGX_Fire (int ms)
{
    if (!demoplayback && pgx_vibrate >= 2)
        Rumble (ms);
}

void PGX_Pickup (void)
{
    if (!demoplayback && pgx_vibrate >= 2)
        Rumble (30);
}

// ---- the settings --------------------------------------------------------------

static void Clamp (pgx_t *x, int v)
{
    x->value = v < 0 ? 0 : v > x->max ? x->max : v;
}

// The music setting, to the sound module: it is the one that has music.
static void ApplyMusic (void)
{
#ifdef FEATURE_PAGER_SOUND
    I_PagerSound_SetMusic (pgx_music);
#endif
}

// The status bar setting, to the drawing code: the view is sized again
// at the next frame, as when the screen size is changed in the menu, and
// with that the bar or the HUD is drawn afresh.
static void ApplyBar (void)
{
    extern boolean setsizeneeded;

    v_barmode = pgx_statusbar == 1 ? V_BAR_STRETCH
              : pgx_statusbar == 2 ? V_BAR_NATIVE : V_BAR_HUD;
    setsizeneeded = true;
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

    // -sbar <name> is the status bar setting by name (v_video.c has read
    // it, and refused a name it does not know)
    if (M_CheckParmWithArgs ("-sbar", 1) && !M_CheckParmWithArgs ("-statusbar", 1))
        pgx_statusbar = v_barmode == V_BAR_STRETCH ? 1 : v_barmode == V_BAR_NATIVE ? 2 : 0;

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

    ApplyLeds ();
    ApplyMusic ();
    ApplyBar ();
}

void PGX_Change (pgx_id_t id, int dir)
{
    pgx_t *x = &pgx[id];

    x->value += dir ? 1 : -1;
    if (x->value > x->max)
        x->value = 0;
    else if (x->value < 0)
        x->value = x->max;

    if (id == PGX_LEDS)
        ApplyLeds ();
    else if (id == PGX_VIBRATE && x->value)
        Rumble (80);                    // this is what it feels like
    else if (id == PGX_MUSIC)
        ApplyMusic ();                  // and this is what it sounds like
    else if (id == PGX_STATUSBAR)
        ApplyBar ();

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
