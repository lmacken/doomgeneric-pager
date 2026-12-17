/*
 * doomgeneric_headless.c - test backend: no display, no input devices.
 *
 * Runs the game on a virtual clock (so it never waits on real time) and
 * writes chosen frames out as PPM images. Each frame goes through the same
 * blit as on the device (pager_blit.c) into a 222x480 RGB565 "panel", and
 * the dump is that panel turned upright again: 480x222, what the Pager's
 * screen would show, including -rows bars, scaling and dithering. Lets
 * rendering changes be checked under qemu-user without the Pager.
 *
 *   -dump N[,N...]   game tics to write a frame at: the first frame drawn
 *                    once gametic reaches N. Tics, not frame counts, so the
 *                    same number means the same game state in every build
 *                    (screen wipes take a resolution-dependent number of
 *                    frames). With -timedemo there is one frame per tic.
 *   -dumpframes N,.. as -dump but by frame count (shot_NNNNN.ppm); the only
 *                    way to catch a screen wipe, during which no tics run
 *   -dumpdir DIR     where to write frame_NNNNN.ppm (default ".")
 *   -dumpraw         dump the game buffer itself (SCREENWIDTH x SCREENHEIGHT)
 *                    instead of the panel image
 *   -frames N        exit once gametic reaches N (default: last dump)
 *   -frametime MS    virtual milliseconds per frame (default 28, ~1 tic)
 *   -keys T:K[:D],.. press doom key K (decimal, see doomkeys.h) at tic T
 *                    and release it D tics later (default 2)
 *   -trace           print "frame tic ms viewangle x y z" for every frame
 *
 * For the test suite (tests/run in the tooling repository):
 *
 *   -hash [N]        every N tics (default 35) print
 *                        hash TIC SIM PIX
 *                    SIM: a checksum of the game's state - players, things,
 *                    sectors, lines, the random number index - folded in
 *                    once per tic seen. Two builds that play a demo the
 *                    same print the same values, whatever they draw.
 *                    PIX: a checksum of every panel image shown so far.
 *                    Both run on from one line to the next, so the first
 *                    line that differs tells when things went apart.
 *   -stats           at exit print the most the renderer's fixed tables
 *                    held in any frame, the least memory the zone had
 *                    free, and frame counts ("stat ..." lines); and as
 *                    each level starts, the memory free then ("level ...")
 *                    and its sky, music and title ("about ..."); at each
 *                    tally the par time and the next map ("tally ...");
 *                    each part of a finale as it starts ("finale ...")
 *   -marks           make a marker system call at the start and the end of
 *                    every frame presented, for the instruction-counting
 *                    qemu plugin (tests/emu/insncount.c). Without the
 *                    plugin the calls fail and nothing else happens.
 *   -monkey SEED     press and release keys at random (the same ones for
 *                    the same seed): move, turn, fire, use, change weapon,
 *                    now and then the map, the screen size, the detail
 *                    level. To see what breaks. Needs a game to play
 *                    (-warp): on the title screen any key opens the menu.
 *   -sweep [N]       put the camera where each thing of the level stood
 *                    when it started, one after the other, and look in N
 *                    directions (default 8) from each, one per tic; exit
 *                    when all have been seen. With -stats this tells what
 *                    a map asks of the renderer's tables, from places a
 *                    player can stand. The player cannot be hurt. Use it
 *                    with -warp and -nointerp.
 *   -leave N         leave every level N tics after it starts, as if the
 *                    player had reached its exit; with -leavesecret M, map
 *                    M by its secret exit. For what happens between the
 *                    levels: which one follows, the intermission, the
 *                    closing text (keys are still needed to get past
 *                    those).
 *   -massacre N      N tics into a level, every monster on it dies. For
 *                    what a level does when its last boss has died.
 *   -sector N        at exit print the floor and the ceiling of sector N
 *                    of the level that is on ("sector ...").
 *   -thing N         at exit print the hit points and flags that thing N
 *                    is given, numbered as DEHACKED numbers them (from
 *                    1), and what the player has ("thing ...",
 *                    "player ...").
 *   -state N         at exit print whether state (frame) N does something
 *                    ("state N action 1") or not.
 *
 * A summary line ("headless: end ...") is printed however the game exits,
 * including through I_Error, which is how a -timedemo ends.
 *
 * Build: make -f Makefile.mipsel HEADLESS=1 ...
 *
 * Copyright(C) 2026 Luke Macken
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 */
#include "doomkeys.h"
#include "m_argv.h"
#include "doomgeneric.h"
#include "i_system.h"
#include "i_video.h"
#include "d_loop.h"
#include "doomdef.h"
#include "doomstat.h"
#include "pager_blit.h"
#include "r_local.h"
#include "p_local.h"
#include "m_random.h"
#include "z_zone.h"
#include "f_finale.h"
#include "g_game.h"
#include "d_main.h"
#include "hu_stuff.h"
#include "r_sky.h"
#include "s_sound.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <limits.h>
#include <unistd.h>
#include <sys/syscall.h>

extern uint16_t rgb565_palette[256];

#define MAX_DUMPS 64
#define MAX_KEYS  256

static uint32_t vclock_ms = 1000;
static unsigned clock_calls;
static int frametime_ms = 28;

static int frame_no;
static int last_frame;
static int dump_at[MAX_DUMPS];
static int dump_done[MAX_DUMPS];
static int shot_at[MAX_DUMPS];
static int num_shots;
static int num_dumps;
static const char *dump_dir = ".";
static int dump_raw;

// the Pager's panel, as the kernel presents it
#define PANEL_W 222
#define PANEL_H 480
static uint16_t panel[PANEL_W * PANEL_H];
static unsigned int band0, band1;

static struct { int frame; int key; int hold; } keys[MAX_KEYS];
static int tracing;
static int num_keys;

// pending key events: each scripted key becomes a press then a release
static struct { int frame; int pressed; int key; } evq[MAX_KEYS * 2];
static int num_ev, next_ev;

// -hash: running checksums of the game state and of the panel
static int hashing, hash_every = 35, hash_next, hash_tic = -1;
static uint64_t sim_hash = 14695981039346656037ULL;
static uint64_t pix_hash = 14695981039346656037ULL;

// -stats: the most (or least) of each seen in any frame, and at which tic
typedef struct { int v, tic; } mark_t;
static int stats;
static mark_t hi_visplanes, hi_drawsegs, hi_vissprites, hi_things;
static mark_t lo_openings = { INT_MAX, 0 }, lo_zone = { INT_MAX, 0 };
static int zone_next;
static int frames_same_tic, frames_skipped_tics, prev_frame_tic = -1;
static int in_level, level_map, level_time;
static int finale_stage = -1;
static int tallied = -1;		// the level (by the tic it started at) whose tally was reported

// -marks: tell an instruction-counting emulator where frames start and end
#define MARK_MAGIC 0x444f4f4d
enum { MARK_INIT, MARK_FRAME_START, MARK_FRAME_END };
static int marks;

// -monkey
static int monkey;
static uint32_t monkey_rng;
static int monkey_tic = 4;	// leave the first tics alone

// -leave, -leavesecret
static int leave_after, leave_secret, left_level = -1;
static int massacre_after = -1, massacred_level = -1;
static int watch_sector = -1;
static int watch_thing = -1;
static int watch_state = -1;

// -sweep
static int sweeping, sweep_angles = 8;
static fixed_t *sweep_x, *sweep_y;
static int sweep_spots, sweep_at, sweep_level = -1;

static int ended;

// the renderer's tables (r_plane.c, r_things.c) and the index of the
// random numbers the game itself draws (m_random.c)
extern visplane_t visplanes[];
extern visplane_t *lastvisplane;
extern const int maxvisplanes;
extern vissprite_t *vissprite_p;
extern int prndindex;

// what net_lobby.c expects of the framebuffer backend (never used here)
int DG_CheckLobbyInput(void) { return 0; }
void DG_PresentInvalidate(void) { }
uint16_t *renderBuffer = NULL;
size_t renderBufferSize = 0;
int fbFd = -1;
unsigned int fbWidth, fbHeight;

static void parse_list(const char *s, void (*add)(int, int, int))
{
	while (*s) {
		char *end;
		long a = strtol(s, &end, 10), b = 0, c = 0;
		if (end == s)
			break;
		if (*end == ':')
			b = strtol(end + 1, &end, 10);
		if (*end == ':')
			c = strtol(end + 1, &end, 10);
		add((int)a, (int)b, (int)c);
		s = (*end == ',') ? end + 1 : end;
	}
}

static void add_dump(int f, int unused, int unused2)
{
	(void)unused;
	(void)unused2;
	if (num_dumps < MAX_DUMPS)
		dump_at[num_dumps++] = f;
	if (f > last_frame)
		last_frame = f;
}

static void add_shot(int f, int unused, int unused2)
{
	(void)unused;
	(void)unused2;
	if (num_shots < MAX_DUMPS)
		shot_at[num_shots++] = f;
}

static void add_key(int f, int k, int hold)
{
	if (num_keys < MAX_KEYS) {
		keys[num_keys].frame = f;
		keys[num_keys].key = k;
		keys[num_keys].hold = hold > 0 ? hold : 2;
		num_keys++;
	}
}

static int ev_cmp(const void *a, const void *b)
{
	return *(const int *)a - *(const int *)b;   // frame is the first member
}

static inline void mark(int kind, int value)
{
	if (marks)
		syscall(SYS_prctl, MARK_MAGIC, kind, value, 0, 0);
}

#define FOLD(h, v) ((h) = ((h) ^ (uint32_t)(v)) * 1099511628211ULL)

//
// Everything that decides how the game goes on from here, and nothing that
// drawing a frame may change. (Scrolling walls' textureoffset is moved by
// the renderer between tics, R_InterpolateTextureOffsets; a sector's
// interp* heights likewise. Neither is read.)
//
static int fold_world(void)
{
	thinker_t *th;
	int i, j, things = 0;

	FOLD(sim_hash, gametic);
	FOLD(sim_hash, gamestate);
	FOLD(sim_hash, prndindex);
	if (gamestate != GS_LEVEL)
		return 0;	// no level loaded, or its data is on its way out

	FOLD(sim_hash, gameepisode);
	FOLD(sim_hash, gamemap);
	FOLD(sim_hash, leveltime);
	for (i = 0; i < MAXPLAYERS; i++) {
		const player_t *pl = &players[i];

		if (!playeringame[i])
			continue;
		FOLD(sim_hash, pl->playerstate);
		FOLD(sim_hash, pl->health);
		FOLD(sim_hash, pl->armorpoints);
		FOLD(sim_hash, pl->armortype);
		FOLD(sim_hash, pl->readyweapon);
		FOLD(sim_hash, pl->pendingweapon);
		FOLD(sim_hash, pl->viewz);
		FOLD(sim_hash, pl->killcount);
		FOLD(sim_hash, pl->itemcount);
		FOLD(sim_hash, pl->secretcount);
		FOLD(sim_hash, pl->damagecount);
		FOLD(sim_hash, pl->bonuscount);
		for (j = 0; j < NUMAMMO; j++)
			FOLD(sim_hash, pl->ammo[j]);
		for (j = 0; j < NUMWEAPONS; j++)
			FOLD(sim_hash, pl->weaponowned[j]);
		for (j = 0; j < NUMCARDS; j++)
			FOLD(sim_hash, pl->cards[j]);
		for (j = 0; j < NUMPOWERS; j++)
			FOLD(sim_hash, pl->powers[j]);
	}
	for (th = thinkercap.next; th != &thinkercap; th = th->next) {
		const mobj_t *mo = (const mobj_t *)th;

		if (th->function.acp1 != (actionf_p1)P_MobjThinker)
			continue;
		things++;
		FOLD(sim_hash, mo->x);
		FOLD(sim_hash, mo->y);
		FOLD(sim_hash, mo->z);
		FOLD(sim_hash, mo->angle);
		FOLD(sim_hash, mo->momx);
		FOLD(sim_hash, mo->momy);
		FOLD(sim_hash, mo->momz);
		FOLD(sim_hash, mo->type);
		FOLD(sim_hash, mo->health);
		FOLD(sim_hash, mo->tics);
		FOLD(sim_hash, mo->flags);
		FOLD(sim_hash, mo->state - states);
	}
	FOLD(sim_hash, things);
	for (i = 0; i < numsectors; i++) {
		FOLD(sim_hash, sectors[i].floorheight);
		FOLD(sim_hash, sectors[i].ceilingheight);
		FOLD(sim_hash, sectors[i].lightlevel);
		FOLD(sim_hash, sectors[i].special);
	}
	for (i = 0; i < numlines; i++)
		FOLD(sim_hash, lines[i].special);
	for (i = 0; i < numsides; i++) {
		FOLD(sim_hash, sides[i].toptexture);
		FOLD(sim_hash, sides[i].midtexture);
		FOLD(sim_hash, sides[i].bottomtexture);
	}
	return things;
}

static void fold_panel(void)
{
	const uint32_t *w = (const uint32_t *)panel;
	int n = PANEL_W * PANEL_H / 2;

	while (n--)
		FOLD(pix_hash, *w++);
}

static void note_hi(mark_t *m, int v)
{
	if (v > m->v) {
		m->v = v;
		m->tic = gametic;
	}
}

static void note_lo(mark_t *m, int v)
{
	if (v < m->v) {
		m->v = v;
		m->tic = gametic;
	}
}

// Runs however the game ends: -frames, a menu's Quit, I_Error.
static void report(void)
{
	if (ended)
		return;
	ended = 1;
	if (hashing)
		printf("hash end %d %016llx %016llx\n", gametic,
		       (unsigned long long)sim_hash, (unsigned long long)pix_hash);
	if (stats) {
		printf("stat frames %d tics %d same_tic %d skipped_tics %d\n",
		       frame_no, gametic, frames_same_tic, frames_skipped_tics);
		printf("stat visplanes %d at %d of %d\n", hi_visplanes.v, hi_visplanes.tic,
		       maxvisplanes);
		printf("stat drawsegs %d at %d of %d\n", hi_drawsegs.v,
		       hi_drawsegs.tic, MAXDRAWSEGS);
		printf("stat vissprites %d at %d of %d\n", hi_vissprites.v,
		       hi_vissprites.tic, MAXVISSPRITES);
		if (lo_openings.v != INT_MAX)
			printf("stat openings_left %d at %d\n", lo_openings.v,
			       lo_openings.tic);
		printf("stat things %d at %d\n", hi_things.v, hi_things.tic);
		if (lo_zone.v != INT_MAX)
			printf("stat zone_free %d at %d of %u\n", lo_zone.v,
			       lo_zone.tic, Z_ZoneSize());
	}
	if (watch_sector >= 0 && gamestate == GS_LEVEL && watch_sector < numsectors)
		printf("sector %d floor %d ceiling %d\n", watch_sector,
		       sectors[watch_sector].floorheight >> FRACBITS,
		       sectors[watch_sector].ceilingheight >> FRACBITS);
	if (watch_thing >= 1 && watch_thing <= NUMMOBJTYPES) {
		player_t *pl = &players[consoleplayer];

		printf("thing %d health %d flags %x\n", watch_thing,
		       mobjinfo[watch_thing - 1].spawnhealth,
		       (unsigned)mobjinfo[watch_thing - 1].flags);
		printf("player health %d bullets %d\n", pl->health, pl->ammo[am_clip]);
	}
	if (watch_state >= 0 && watch_state < NUMSTATES)
		printf("state %d action %d\n", watch_state,
		       states[watch_state].action.acv != NULL);
	printf("headless: end at tic %d after %d frames\n", gametic, frame_no);
	fflush(stdout);
}

void DG_Init(void)
{
	int p;

	if ((p = M_CheckParmWithArgs("-dump", 1)))
		parse_list(myargv[p + 1], add_dump);
	if ((p = M_CheckParmWithArgs("-dumpframes", 1)))
		parse_list(myargv[p + 1], add_shot);
	if ((p = M_CheckParmWithArgs("-dumpdir", 1)))
		dump_dir = myargv[p + 1];
	dump_raw = M_CheckParm("-dumpraw") > 0;
	tracing = M_CheckParm("-trace") > 0;
	PagerBlit_Init(PANEL_W, PANEL_H);
	if ((p = M_CheckParmWithArgs("-frames", 1)))
		last_frame = atoi(myargv[p + 1]);
	if ((p = M_CheckParmWithArgs("-frametime", 1)))
		frametime_ms = atoi(myargv[p + 1]);
	if ((p = M_CheckParmWithArgs("-keys", 1)))
		parse_list(myargv[p + 1], add_key);
	if ((p = M_CheckParm("-hash"))) {
		hashing = 1;
		if (p + 1 < myargc && atoi(myargv[p + 1]) > 0)
			hash_every = atoi(myargv[p + 1]);
		hash_next = hash_every;
	}
	stats = M_CheckParm("-stats") > 0;
	marks = M_CheckParm("-marks") > 0;
	if ((p = M_CheckParmWithArgs("-leave", 1)))
		leave_after = atoi(myargv[p + 1]);
	if ((p = M_CheckParmWithArgs("-leavesecret", 1)))
		leave_secret = atoi(myargv[p + 1]);
	if ((p = M_CheckParmWithArgs("-massacre", 1)))
		massacre_after = atoi(myargv[p + 1]);
	if ((p = M_CheckParmWithArgs("-sector", 1)))
		watch_sector = atoi(myargv[p + 1]);
	if ((p = M_CheckParmWithArgs("-thing", 1)))
		watch_thing = atoi(myargv[p + 1]);
	if ((p = M_CheckParmWithArgs("-state", 1)))
		watch_state = atoi(myargv[p + 1]);
	if ((p = M_CheckParm("-sweep"))) {
		sweeping = 1;
		if (p + 1 < myargc && myargv[p + 1][0] != '-')
			sweep_angles = atoi(myargv[p + 1]);
		if (sweep_angles < 1)
			sweep_angles = 1;
	}
	if ((p = M_CheckParmWithArgs("-monkey", 1))) {
		monkey = 1;
		monkey_rng = (uint32_t)strtoul(myargv[p + 1], NULL, 10) * 2654435761u + 1;
	}
	atexit(report);

	for (p = 0; p < num_keys; p++) {
		evq[num_ev].frame = keys[p].frame;
		evq[num_ev].pressed = 1;
		evq[num_ev++].key = keys[p].key;
		evq[num_ev].frame = keys[p].frame + keys[p].hold;
		evq[num_ev].pressed = 0;
		evq[num_ev++].key = keys[p].key;
	}
	qsort(evq, num_ev, sizeof(evq[0]), ev_cmp);

	printf("headless: buffer %dx%d, %d dump(s), stop at tic %d\n",
	       SCREENWIDTH, SCREENHEIGHT, num_dumps, last_frame);
	mark(MARK_INIT, 0);
}

static void put565(FILE *f, uint16_t c)
{
	unsigned r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;

	fputc((r << 3) | (r >> 2), f);
	fputc((g << 2) | (g >> 4), f);
	fputc((b << 3) | (b >> 2), f);
}

static void dump_frame(int tic, const char *prefix)
{
	char name[512];
	FILE *f;
	int x, y;

	snprintf(name, sizeof(name), "%s/%s_%05d.ppm", dump_dir, prefix, tic);
	f = fopen(name, "wb");
	if (!f) {
		perror(name);
		return;
	}
	if (dump_raw) {
		fprintf(f, "P6\n%d %d\n255\n", SCREENWIDTH, SCREENHEIGHT);
		for (x = 0; x < SCREENWIDTH * SCREENHEIGHT; x++)
			put565(f, rgb565_palette[I_VideoBuffer[x]]);
	} else {
		// panel row = screen column; panel column = screen row, bottom up
		fprintf(f, "P6\n%d %d\n255\n", PANEL_H, PANEL_W);
		for (y = 0; y < PANEL_W; y++)
			for (x = 0; x < PANEL_H; x++)
				put565(f, panel[x * PANEL_W + (PANEL_W - 1 - y)]);
	}
	fclose(f);
}

// -stats: where the game has got to, said once each: a level that starts,
// the tally after it, the parts of a finale.
static void note_progress(void)
{
	// a level just started (or started again, or was loaded): what
	// is free now is what is left once it and all before it are in
	if (gamestate == GS_LEVEL
	    && (!in_level || gamemap != level_map || leveltime < level_time))
	{
		char sky[9], music[9];

		printf("level %d %d tic %d zone_free %d\n", gameepisode,
		       gamemap, gametic, Z_FreeMemory());
		// ... and what it was given: a WAD can say (UMAPINFO)
		R_TextureName(skytexture, sky);
		S_MusicName(music);
		printf("about %d %d sky %s music %s title %s\n", gameepisode,
		       gamemap, sky, music[0] ? music : "-", HU_Title());
	}
	in_level = gamestate == GS_LEVEL;
	level_map = gamemap;
	level_time = leveltime;
	// the tally after a level: its par time (-1: none is shown)
	// and where the game goes from it
	if (gamestate == GS_INTERMISSION && tallied != levelstarttic) {
		tallied = levelstarttic;
		printf("tally %d %d tic %d par %d next %d %d\n", gameepisode,
		       gamemap, gametic,
		       wminfo.haspar ? wminfo.partime / TICRATE : -1,
		       wminfo.nextep + 1, wminfo.next + 1);
	}
	// the text after an episode, the picture or the cast after it
	{
		int stage = gamestate == GS_FINALE ? F_Stage() : -1;

		if (stage >= 0 && stage != finale_stage)
			printf("finale %d %d tic %d stage %d\n", gameepisode,
			       gamemap, gametic, stage);
		finale_stage = stage;
	}
}

uint16_t *DG_DirectFrame(void)
{
	return PagerBlit_Direct(panel) ? panel : NULL;
}

void DG_DrawFrame(void)
{
	int i;

	mark(MARK_FRAME_START, gametic);
	frame_no++;
	if (tracing && gamestate == GS_LEVEL)
		printf("trace %d %d %u %u %d %d %d\n", frame_no, gametic, vclock_ms,
		       (unsigned)viewangle, viewx, viewy, viewz);
	PagerBlit_Draw(I_VideoBuffer, panel, gamestate != GS_LEVEL, &band0, &band1);
	mark(MARK_FRAME_END, gametic);

	if (hashing || stats) {
		// the game's state once per tic seen: a screen wipe shows many
		// frames of one tic, and how many depends on the resolution
		if (gametic != hash_tic) {
			int things = (hashing || gamestate == GS_LEVEL) ? fold_world() : 0;

			hash_tic = gametic;
			if (stats && gamestate == GS_LEVEL)
				note_hi(&hi_things, things);
		}
		if (hashing) {
			fold_panel();
			if (gametic >= hash_next) {
				printf("hash %d %016llx %016llx\n", gametic,
				       (unsigned long long)sim_hash,
				       (unsigned long long)pix_hash);
				/* (so that a run that crashes has said
				 * how far it got) */
				fflush(stdout);
				while (hash_next <= gametic)
					hash_next += hash_every;
			}
		}
	}
	if (stats) {
		if (gametic == prev_frame_tic)
			frames_same_tic++;
		else if (prev_frame_tic >= 0 && gametic > prev_frame_tic + 1)
			frames_skipped_tics += gametic - prev_frame_tic - 1;
		prev_frame_tic = gametic;
		// (while the map is up the 3D view is not drawn, and these are
		// what the last frame that drew it left behind)
		if (gamestate == GS_LEVEL) {
			note_hi(&hi_visplanes, lastvisplane - visplanes);
			note_hi(&hi_drawsegs, ds_p - drawsegs);
			note_hi(&hi_vissprites, vissprite_p - vissprites);
			note_lo(&lo_openings, R_OpeningsLeft());
		}
		// walking the whole zone is not free: once a second will do
		if (gametic >= zone_next) {
			note_lo(&lo_zone, Z_FreeMemory());
			zone_next = gametic + 35;
		}
		note_progress();
	}

	for (i = 0; i < num_dumps; i++)
		if (!dump_done[i] && gametic >= dump_at[i]) {
			dump_done[i] = 1;
			dump_frame(dump_at[i], "frame");
		}
	for (i = 0; i < num_shots; i++)
		if (shot_at[i] == frame_no)
			dump_frame(frame_no, "shot");

	vclock_ms += frametime_ms;

	if (last_frame && gametic >= last_frame) {
		printf("headless: done at tic %d after %d frames\n", gametic, frame_no);
		fflush(stdout);
		exit(0);
	}
}

void DG_SleepMs(uint32_t ms)
{
	vclock_ms += ms;
}

uint32_t DG_GetTicksMs(void)
{
	// creep forward so nothing can spin forever waiting for the clock
	if ((++clock_calls & 15) == 0)
		vclock_ms++;
	return vclock_ms;
}

//
// The monkey. One tic in four it changes one of the keys that are held to
// play - pressed if it was up, released if it was down - drawn from a list
// in which the ones that matter come up more often. Now and then it taps
// another key instead: a weapon, the screen size, the detail level, the
// gamma, or the map, which it puts away again a couple of seconds later.
// Keys that could end the run or park it in a menu (Escape, Enter, the
// save and load keys, pause) are not on either list.
//
static const unsigned char monkey_held[] = {
	KEY_UPARROW, KEY_UPARROW, KEY_UPARROW, KEY_UPARROW, KEY_UPARROW,
	KEY_UPARROW, KEY_DOWNARROW, KEY_DOWNARROW,
	KEY_LEFTARROW, KEY_LEFTARROW, KEY_LEFTARROW,
	KEY_RIGHTARROW, KEY_RIGHTARROW, KEY_RIGHTARROW,
	KEY_STRAFE_L, KEY_STRAFE_R,
	KEY_FIRE, KEY_FIRE, KEY_FIRE, KEY_FIRE,
	KEY_USE, KEY_USE, KEY_USE,
	KEY_RSHIFT, KEY_RSHIFT,
};
static const unsigned char monkey_taps[] = {
	'1', '2', '3', '4', '5', '6', '7', '2', '3', '4',
	KEY_MINUS, KEY_EQUALS, KEY_EQUALS, KEY_F5, KEY_F11, KEY_TAB,
};
#define MONKEY_QUEUE 8
static struct { int tic; unsigned char key, pressed; } monkey_q[MONKEY_QUEUE];
static int monkey_queued;
static unsigned char monkey_down[256];

static void monkey_add(int tic, int key, int pressed)
{
	if (monkey_queued < MONKEY_QUEUE) {
		monkey_q[monkey_queued].tic = tic;
		monkey_q[monkey_queued].key = (unsigned char)key;
		monkey_q[monkey_queued].pressed = (unsigned char)pressed;
		monkey_queued++;
	}
}

static void monkey_tap(int tic, int key)
{
	monkey_add(tic, key, 1);
	monkey_add(tic + 2, key, 0);
}

static int monkey_next(int *pressed, unsigned char *doomKey)
{
	int i;

	if (gametic > monkey_tic) {
		uint32_t r;

		monkey_tic = gametic;
		monkey_rng = monkey_rng * 1664525u + 1013904223u;
		r = monkey_rng >> 8;
		if ((r & 3) == 0) {
			int key = monkey_held[(r >> 8) % sizeof(monkey_held)];

			monkey_add(gametic, key, monkey_down[key] ^= 1);
		} else if ((r & 63) == 1) {
			int key = monkey_taps[(r >> 8) % sizeof(monkey_taps)];

			monkey_tap(gametic, key);
			if (key == KEY_TAB)
				monkey_tap(gametic + 70, key);
		}
	}
	for (i = 0; i < monkey_queued; i++)
		if (monkey_q[i].tic <= gametic) {
			*doomKey = monkey_q[i].key;
			*pressed = monkey_q[i].pressed;
			monkey_q[i] = monkey_q[--monkey_queued];
			return 1;
		}
	return 0;
}

int DG_GetKey(int *pressed, unsigned char *doomKey)
{
	if (next_ev < num_ev && evq[next_ev].frame <= gametic) {
		*pressed = evq[next_ev].pressed;
		*doomKey = (unsigned char)evq[next_ev].key;
		next_ev++;
		return 1;
	}
	if (monkey)
		return monkey_next(pressed, doomKey);
	return 0;
}

void DG_SetWindowTitle(const char *title)
{
	(void)title;
}

// The sweep: before each tic, the player is set down on the next spot.
static void sweep_step(void)
{
	player_t *pl = &players[consoleplayer];
	mobj_t *mo = pl->mo;
	thinker_t *th;
	int spot, level = gameepisode * 100 + gamemap;

	if (gamestate != GS_LEVEL || !mo)
		return;
	if (level != sweep_level) {		// a level has started: where is everything?
		sweep_level = level;
		sweep_spots = sweep_at = 0;
		for (th = thinkercap.next; th != &thinkercap; th = th->next)
			if (th->function.acp1 == (actionf_p1)P_MobjThinker)
				sweep_spots++;
		sweep_x = realloc(sweep_x, sweep_spots * sizeof(fixed_t));
		sweep_y = realloc(sweep_y, sweep_spots * sizeof(fixed_t));
		sweep_spots = 0;
		for (th = thinkercap.next; th != &thinkercap; th = th->next)
			if (th->function.acp1 == (actionf_p1)P_MobjThinker) {
				sweep_x[sweep_spots] = ((mobj_t *)th)->x;
				sweep_y[sweep_spots++] = ((mobj_t *)th)->y;
			}
	}
	spot = sweep_at / sweep_angles;
	if (spot >= sweep_spots) {
		printf("sweep %d spots %d directions\n", sweep_spots, sweep_angles);
		printf("headless: done at tic %d after %d frames\n", gametic, frame_no);
		fflush(stdout);
		exit(0);
	}
	P_UnsetThingPosition(mo);
	mo->x = sweep_x[spot];
	mo->y = sweep_y[spot];
	P_SetThingPosition(mo);
	mo->floorz = mo->subsector->sector->floorheight;
	mo->ceilingz = mo->subsector->sector->ceilingheight;
	mo->z = mo->floorz;
	mo->momx = mo->momy = mo->momz = 0;
	mo->angle = (angle_t)(((uint64_t)(sweep_at % sweep_angles) << 32) / sweep_angles);
	pl->viewz = mo->z + pl->viewheight;
	pl->cheats |= CF_GODMODE;
	pl->health = mo->health = 100;
	sweep_at++;
}

// -leave: the level ends, once, when it has run for long enough.
static void leave_step(void)
{
	if (gamestate != GS_LEVEL || gameaction != ga_nothing
	    || leveltime < leave_after || left_level == levelstarttic)
		return;
	left_level = levelstarttic;
	if (gamemap == leave_secret)
		G_SecretExitLevel();
	else
		G_ExitLevel();
}

// -massacre: every monster of the level dies, once, in the way a shot
// would have killed it (so that what its death sets off happens).
static void massacre_step(void)
{
	thinker_t *th, *next;

	if (gamestate != GS_LEVEL || leveltime < massacre_after
	    || massacred_level == levelstarttic)
		return;
	massacred_level = levelstarttic;
	for (th = thinkercap.next; th != &thinkercap; th = next) {
		mobj_t *mo = (mobj_t *)th;

		next = th->next;
		if (th->function.acp1 == (actionf_p1)P_MobjThinker
		    && ((mo->flags & MF_COUNTKILL) || mo->type == MT_SKULL)
		    && mo->health > 0)
			P_DamageMobj(mo, NULL, NULL, 10000);
	}
}

int main(int argc, char **argv)
{
	doomgeneric_Create(argc, argv);

	for (;;) {
		if (sweeping)
			sweep_step();
		if (leave_after)
			leave_step();
		if (massacre_after >= 0)
			massacre_step();
		doomgeneric_Tick();
	}

	return 0;
}
