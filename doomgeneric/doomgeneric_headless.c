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
 * Build: make -f Makefile.mipsel HEADLESS=1 ...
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
#include "r_state.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

extern uint16_t rgb565_palette[256];

#define MAX_DUMPS 64
#define MAX_KEYS  64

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
static int trace;
static int num_keys;

// pending key events: each scripted key becomes a press then a release
static struct { int frame; int pressed; int key; } evq[MAX_KEYS * 2];
static int num_ev, next_ev;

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
	trace = M_CheckParm("-trace") > 0;
	PagerBlit_Init(PANEL_W, PANEL_H);
	if ((p = M_CheckParmWithArgs("-frames", 1)))
		last_frame = atoi(myargv[p + 1]);
	if ((p = M_CheckParmWithArgs("-frametime", 1)))
		frametime_ms = atoi(myargv[p + 1]);
	if ((p = M_CheckParmWithArgs("-keys", 1)))
		parse_list(myargv[p + 1], add_key);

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

void DG_DrawFrame(void)
{
	int i;

	frame_no++;
	if (trace && gamestate == GS_LEVEL)
		printf("trace %d %d %u %u %d %d %d\n", frame_no, gametic, vclock_ms,
		       (unsigned)viewangle, viewx, viewy, viewz);
	PagerBlit_Draw(I_VideoBuffer, panel, gamestate != GS_LEVEL, &band0, &band1);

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

int DG_GetKey(int *pressed, unsigned char *doomKey)
{
	if (next_ev < num_ev && evq[next_ev].frame <= gametic) {
		*pressed = evq[next_ev].pressed;
		*doomKey = (unsigned char)evq[next_ev].key;
		next_ev++;
		return 1;
	}
	return 0;
}

void DG_SetWindowTitle(const char *title)
{
	(void)title;
}

int main(int argc, char **argv)
{
	doomgeneric_Create(argc, argv);

	for (;;)
		doomgeneric_Tick();

	return 0;
}
