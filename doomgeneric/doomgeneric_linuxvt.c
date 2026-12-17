//doomgeneric for a bare Linux VirtualTerminal
// Copyright (C) 2025 Techflash
// Based on doomgeneric_sdl.c
// Changed for the WiFi Pineapple Pager in 2026: the panel, the buttons, the
// frame thread, the picture drawn straight into the panel's image
//
// Part of doomgeneric, which is distributed under the GNU General Public
// License, version 2: see the file LICENSE.

#include "doomkeys.h"
#include "m_argv.h"
#include "doomgeneric.h"
#include "i_system.h"
#include "doomdef.h"   // For GS_LEVEL constant
#include "doomstat.h"  // For gamestate variable
#include "pager_opts.h"  // PAGER: function attributes
#include "d_loop.h"      // gametic, for the -fpslog tic histogram
#include "i_video.h"     // SCREENWIDTH / SCREENHEIGHT: the game buffer
#include "pager_blit.h"  // game buffer -> panel image
#include "pager_extras.h" // PGX_Reset: motor and lights, when killed

// XXX: HACK
// Linux's input-event-codes.h and doomkeys.h have many collisions.
// Redefine some of doomkeys.h's names here to work around this.
// I could try to redefine Linux's... but that sounds incredibly
// fragile, and is very likely not a good idea.
#undef KEY_TAB
#undef KEY_ENTER
#undef KEY_BACKSPACE
#undef KEY_MINUS
#undef KEY_F1
#undef KEY_F2
#undef KEY_F3
#undef KEY_F4
#undef KEY_F5
#undef KEY_F6
#undef KEY_F7
#undef KEY_F8
#undef KEY_F9
#undef KEY_F10
#undef KEY_F11
#define DOOM_KEY_TAB		9
#define DOOM_KEY_ENTER		13
#define DOOM_KEY_MINUS		0x2d
#define DOOM_KEY_BACKSPACE	0x7f
#define DOOM_KEY_F1		(0x80+0x3b)
#define DOOM_KEY_F2		(0x80+0x3c)
#define DOOM_KEY_F3		(0x80+0x3d)
#define DOOM_KEY_F4		(0x80+0x3e)
#define DOOM_KEY_F5		(0x80+0x3f)
#define DOOM_KEY_F6		(0x80+0x40)
#define DOOM_KEY_F7		(0x80+0x41)
#define DOOM_KEY_F8		(0x80+0x42)
#define DOOM_KEY_F9		(0x80+0x43)
#define DOOM_KEY_F10		(0x80+0x44)
#define DOOM_KEY_F11		(0x80+0x57)
#define DOOM_KEY_F12		(0x80+0x58)


#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <dirent.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <time.h>
#include <sys/ioctl.h>
#include <linux/input.h>
#include <linux/input-event-codes.h>
#include <linux/fb.h>
#include <linux/kd.h>
#include <linux/vt.h>
#include <signal.h>
#include <pthread.h>

#include <stdbool.h>

// External references to video buffers from i_video.c for optimized rendering
// I_VideoBuffer: 8-bit indexed palette buffer (320x200)
// rgb565_palette: Precomputed RGB565 lookup table (256 entries)
extern byte *I_VideoBuffer;
extern uint16_t rgb565_palette[256];

// MIPS 24KEc has 32-byte cache lines - align hot buffers for optimal performance
#define CACHE_LINE_SIZE 32

// Helper for cache-aligned allocation (reduces cache line splits)
static inline void *aligned_alloc_cached(size_t size) {
    void *ptr;
    // posix_memalign returns memory aligned to CACHE_LINE_SIZE boundary
    if (posix_memalign(&ptr, CACHE_LINE_SIZE, size) != 0)
        return NULL;
    return ptr;
}

#define KEYQUEUE_SIZE 16

#define MAX_INPUT_DEVS 16
#define INPUT_TYPE_KEYBOARD 0
#define INPUT_TYPE_JOYSTICK 1
#define INPUT_TYPE_MOUSE    2
#define INPUT_TYPE_TOUCH    3

// timing stuff
static struct timeval startTime;

// Compile-time debug/perf options (enable via -D flags in Makefile):
// -DENABLE_VSYNC       - fsync after write (no tearing but ~10 FPS) 
// -DENABLE_FPS_DEBUG   - FPS logging to /tmp/fps.log
// -DDISABLE_FRAME_CAP  - Uncapped framerate (for benchmarking)

#ifdef ENABLE_FPS_DEBUG
static uint32_t frameCount = 0;
static uint32_t lastFpsTime = 0;
static uint32_t currentFps = 0;
static uint32_t totalWriteTimeMs = 0;
static uint32_t avgWriteTimeMs = 0;
static int fpsFd = -1;
#define FPS_UPDATE_INTERVAL_MS 1000
#endif

// Frame rate cap - 35 FPS (DOOM's native TICRATE)
// Uses clock_nanosleep with absolute timing for precise, consistent frame pacing
// Runtime control: -uncap disables the cap (for benchmarking with -timedemo).
// -DDISABLE_FRAME_CAP builds default to uncapped (legacy benchmark builds).
#define DEFAULT_TARGET_FPS 35
static long frameTimeNs = 1000000000L / DEFAULT_TARGET_FPS;  // ~28.57ms
static struct timespec nextFrameTime;
#ifdef DISABLE_FRAME_CAP
static int frameCapEnabled = 0;
#else
static int frameCapEnabled = 1;
#endif

// ---------------------------------------------------------------------------
// Frame presentation
//
// PRESENT_ASYNC (legacy): write() the frame and let fbtft's deferred-io
//   worker push it whenever its timer fires. Cheap for the caller, but the
//   panel only receives a frame every (deferred delay + push time): ~57ms on
//   firmware 2.1.0, i.e. ~17 displayed fps no matter how fast we render, and
//   frames tear because the next write() lands mid-push.
//
// PRESENT_SYNC: a presenter thread does write()+fsync() back to back. fsync
//   forces the push immediately and returns when the panel has the frame, so
//   pushes run continuously with no deferred-timer gap and never tear.
//   Firmware 2.1.0 cut the full-frame push to ~37ms (was ~69ms), which makes
//   this ~26 displayed fps. The game thread is paced off the presenter: it
//   sleeps while a push is in flight and renders the next frame just in time
//   for the following one, so what reaches the panel is as fresh as possible.
//
// Selection: -present sync|async, otherwise auto (sync when a measured
// flush is fast enough to beat the async path, i.e. on the new firmware).
// -fpslog writes rendered/presented fps to /tmp/doom-fps.log once a second.
//
// Partial pushes: through mmap, fbtft only pushes the rows that were touched,
// and push time is linear in rows (480 rows 37.5ms, 360 rows 29.3ms). The
// presenter therefore copies just the band of rows a frame occupies.
// -rows N shrinks the gameplay image to N of the 480 rows (centred, black
// bars at the ends): around 340 rows a push fits inside one 28.6ms game tic,
// i.e. a true 35 fps with exactly one tic per frame.
// ---------------------------------------------------------------------------
enum { PRESENT_ASYNC, PRESENT_SYNC };
#define PRESENT_SYNC_MAX_FLUSH_US 48000  // slower than this: async shows more frames
#define PRESENT_MARGIN_NS 3000000L       // slack so the frame is ready before the slot

static int presentMode = PRESENT_ASYNC;
static pthread_t presentThread;
static pthread_mutex_t presentLock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t presentHave = PTHREAD_COND_INITIALIZER;   // frame queued
static pthread_cond_t presentTaken = PTHREAD_COND_INITIALIZER;  // presenter took it
static uint16_t *presentPending = NULL;   // queued frame, not yet picked up
static uint16_t *presentFree[2];          // spare buffers
static int presentFreeCount = 0;
static int64_t presentStartNs = 0;        // when the in-flight push began
static int64_t presentFlushNs = 37000000; // smoothed write+fsync duration
static int64_t presentWorkNs = 8000000;   // smoothed tics+render time per frame
static int64_t presentReturnNs = 0;       // when DG_DrawFrame last returned
static unsigned int presentedFrames = 0;
static uint8_t *presentMap = NULL;        // mmap of the fb, for partial pushes
static int presentInvalidate = 0;         // panel content unknown: push everything
static unsigned int presentLastY0 = 0, presentLastY1 = 0;  // band currently in the fb

// Which rows of each frame buffer hold the image (the rest is black)
typedef struct { uint16_t *buf; unsigned int y0, y1; } frame_band_t;
static frame_band_t frameBands[3];
static int frameBandCount = 0;
static unsigned int ticHist[4];           // frames that advanced 0,1,2,3+ tics
static unsigned int renderedFrames = 0;
static int fpsLogFd = -1;
static int64_t fpsLogLastNs = 0;

static inline int64_t mono_ns(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

// framebuffer stuff 
static uint8_t *fbPtr;
// These are non-static so net_lobby.c can access them for lobby drawing
uint16_t *renderBuffer = NULL;  // Local render buffer for 16-bit mode
size_t renderBufferSize = 0;
int fbFd;
static int ttyFd = -1;  // TTY for graphics mode switching
unsigned int fbWidth, fbHeight;  // Non-static for net_lobby.c access
static unsigned int fbStride, fbBytesPerPixel, fbOffsetX, fbOffsetY;
static int fbIs16Bit = 0; // 1 if framebuffer is 16-bit RGB565

// Cleanup function for signal handling
static void cleanup_and_exit(int sig) {
	// Pager extras: the vibration motor off, the D-pad lights as found
	PGX_Reset();
	// Restore text mode if we switched to graphics mode
	if (ttyFd >= 0) {
		ioctl(ttyFd, KDSETMODE, KD_TEXT);
		close(ttyFd);
	}
	if (renderBuffer) free(renderBuffer);
#ifdef ENABLE_FPS_DEBUG
	if (fpsFd >= 0) close(fpsFd);
#endif
	if (fbFd >= 0) close(fbFd);
	_exit(sig ? 128 + sig : 0);
}

// input stuff
static int numInputFds = 0;
static int inputFds[MAX_INPUT_DEVS];
static bool shiftPressed = false;
static struct pollfd pollfds[MAX_INPUT_DEVS];

static unsigned short s_KeyQueue[KEYQUEUE_SIZE];
static unsigned int s_KeyQueueWriteIndex = 0;
static unsigned int s_KeyQueueReadIndex = 0;

// Track button states for combo detection
static int redButtonPressed = 0;   // BTN_SOUTH (0x130)
static int greenButtonPressed = 0; // BTN_EAST (0x131)
static int powerButtonPressed = 0; // KEY_POWER (116)

// Track D-pad states for green+direction combos
static int dpadUpPressed = 0;
static int dpadDownPressed = 0;
static int dpadLeftPressed = 0;
static int dpadRightPressed = 0;

// Track active combo key (to release when Green is released)
static int comboKeyActive = 0;

// Prefetch optimization - compile-time control
// DISABLED BY DEFAULT: Microbenchmark proved 35% SLOWER due to
// non-sequential lookup table access pattern polluting 32KB L1 cache.
// Enable with -DUSE_RENDER_PREFETCH=1 only for testing.
// See: perf/PREFETCH_ANALYSIS.md

// XXX: HACK
// Linux's evdev system doesn't make it feasible to just use
// tolower(key) like the existing conversions did, so we
// use a few ranges of maps here to avoid an obscenely long switch/case
static char evdevKeysToASCII1[10] = {
	'1', '2', '3', '4', '5', '6', '7', '8', '9', '0'
};
static char evdevKeysToASCII2[12] = {
	'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']'
};
static char evdevKeysToASCII3[12] = {
	'a', 's', 'd', 'f', 'g', 'h', 'i', 'j', 'k', 'l', ';', '\''
};
static char evdevKeysToASCII4[11] = {
	'\\', 'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/'
};


static char evdevShiftKeysToASCII1[12] = {
	'!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '{', '}'
};
static char evdevShiftKeysToASCII2[12] = {
	'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '{', '}'
};
static char evdevShiftKeysToASCII3[12] = {
	'a', 's', 'd', 'f', 'g', 'h', 'i', 'j', 'k', 'l', ':', '"'
};
static char evdevShiftKeysToASCII4[11] = {
	'|', 'z', 'x', 'c', 'v', 'b', 'n', 'm', '<', '>', '?'
};


static unsigned char convertToDoomKey(unsigned int key){
	switch (key) {
		case KEY_ENTER:
			key = DOOM_KEY_ENTER;
			break;
		case KEY_ESC:
			key = KEY_ESCAPE;
			break;
		case KEY_LEFT:
			key = KEY_LEFTARROW;
			break;
		case KEY_RIGHT:
			key = KEY_RIGHTARROW;
			break;
		case KEY_UP:
			key = KEY_UPARROW;
			break;
		case KEY_DOWN:
			key = KEY_DOWNARROW;
			break;
		case KEY_LEFTCTRL:
		case KEY_RIGHTCTRL:
			key = KEY_FIRE;
			break;
		case KEY_SPACE:
			key = KEY_USE;
			break;
		case KEY_LEFTSHIFT:
		case KEY_RIGHTSHIFT:
			key = KEY_RSHIFT;
			break;
		case KEY_LEFTALT:
		case KEY_RIGHTALT:
			key = KEY_LALT;
			break;
		case KEY_F2:
			key = DOOM_KEY_F2;
			break;
		case KEY_F3:
			key = DOOM_KEY_F3;
			break;
		case KEY_F4:
			key = DOOM_KEY_F4;
			break;
		case KEY_F5:
			key = DOOM_KEY_F5;
			break;
		case KEY_F6:
			key = DOOM_KEY_F6;
			break;
		case KEY_F7:
			key = DOOM_KEY_F7;
			break;
		case KEY_F8:
			key = DOOM_KEY_F8;
			break;
		case KEY_F9:
			key = DOOM_KEY_F9;
			break;
		case KEY_F10:
			key = DOOM_KEY_F10;
			break;
		case KEY_F11:
			key = DOOM_KEY_F11;
			break;
		case KEY_EQUAL:
			key = KEY_EQUALS;
			break;
		case KEY_MINUS:
			key = DOOM_KEY_MINUS;
			break;
		case KEY_BACKSPACE:
			key = DOOM_KEY_BACKSPACE;
			break;
		case KEY_TAB:
			key = DOOM_KEY_TAB;
			break;

		// WiFi Pineapple Pager button mappings
		case 0x130:  // BTN_SOUTH (304) - red button
			key = KEY_FIRE;
			break;
		case 0x131:  // BTN_EAST (305) - green button
			key = DOOM_KEY_ENTER;
			break;

		// sadly, yes, we need to handle every single alphanumeric
		// key here, since evdev doesn't spit out keys in anything
		// remotely resembling ASCII.....
		// though, we can take many shortcuts
		case KEY_1:
		case KEY_2:
		case KEY_3:
		case KEY_4:
		case KEY_5:
		case KEY_6:
		case KEY_7:
		case KEY_8:
		case KEY_9:
		case KEY_0:
			if (shiftPressed)
				key = evdevShiftKeysToASCII1[key - KEY_1];
			else
				key = evdevKeysToASCII1[key - KEY_1];
			break;
		case KEY_Q:
		case KEY_W:
		case KEY_E:
		case KEY_R:
		case KEY_T:
		case KEY_Y:
		case KEY_U:
		case KEY_I:
		case KEY_O:
		case KEY_P:
		case KEY_LEFTBRACE:
		case KEY_RIGHTBRACE:
			if (shiftPressed)
				key = evdevShiftKeysToASCII2[key - KEY_Q];
			else
				key = evdevKeysToASCII2[key - KEY_Q];
			break;
		case KEY_A:
		case KEY_S:
		case KEY_D:
		case KEY_F:
		case KEY_G:
		case KEY_H:
		case KEY_J:
		case KEY_K:
		case KEY_L:
		case KEY_SEMICOLON:
		case KEY_APOSTROPHE:
			if (shiftPressed)
				key = evdevShiftKeysToASCII3[key - KEY_A];
			else
				key = evdevKeysToASCII3[key - KEY_A];
			break;
		case KEY_BACKSLASH:
		case KEY_Z:
		case KEY_X:
		case KEY_C:
		case KEY_V:
		case KEY_B:
		case KEY_N:
		case KEY_M:
		case KEY_COMMA:
		case KEY_DOT:
		case KEY_SLASH:
			if (shiftPressed)
				key = evdevShiftKeysToASCII4[key - KEY_BACKSLASH];
			else
				key = evdevKeysToASCII4[key - KEY_BACKSLASH];
			break;
		default:
			key = 0xFF;
			break;
	}

	return key;
}

static void addKeyToQueue(int pressed, unsigned int keyCode) {
	if ((keyCode == KEY_LEFTSHIFT || keyCode == KEY_RIGHTSHIFT) &&
		(pressed == 1 || pressed == 0))
		shiftPressed = pressed;

	// Track button states for combo detection
	if (keyCode == 0x130) {  // Red button
		redButtonPressed = pressed;
	} else if (keyCode == 0x131) {  // Green button
		int wasGreen = greenButtonPressed;
		greenButtonPressed = pressed;
		
		// When Green is PRESSED while D-pad already held, switch to strafe
		if (!wasGreen && pressed) {
			unsigned char comboKey = 0;
			unsigned char arrowKey = 0;
			if (dpadLeftPressed) { comboKey = KEY_STRAFE_L; arrowKey = KEY_LEFTARROW; }
			else if (dpadRightPressed) { comboKey = KEY_STRAFE_R; arrowKey = KEY_RIGHTARROW; }
			
			if (comboKey) {
				// Release arrow key first (stop turning)
				unsigned short releaseArrow = (0 << 8) | arrowKey;
				s_KeyQueue[s_KeyQueueWriteIndex] = releaseArrow;
				s_KeyQueueWriteIndex = (s_KeyQueueWriteIndex + 1) % KEYQUEUE_SIZE;
				// Then press strafe
				comboKeyActive = comboKey;
				unsigned short pressCombo = (1 << 8) | comboKey;
				s_KeyQueue[s_KeyQueueWriteIndex] = pressCombo;
				s_KeyQueueWriteIndex = (s_KeyQueueWriteIndex + 1) % KEYQUEUE_SIZE;
			}
		}
		
		// When Green is RELEASED, release combo and resume arrow if D-pad held
		if (wasGreen && !pressed && comboKeyActive) {
			unsigned short releaseCombo = (0 << 8) | comboKeyActive;
			s_KeyQueue[s_KeyQueueWriteIndex] = releaseCombo;
			s_KeyQueueWriteIndex = (s_KeyQueueWriteIndex + 1) % KEYQUEUE_SIZE;
			
			// Resume turning if D-pad still held
			unsigned char arrowKey = 0;
			if (dpadLeftPressed) arrowKey = KEY_LEFTARROW;
			else if (dpadRightPressed) arrowKey = KEY_RIGHTARROW;
			if (arrowKey) {
				unsigned short pressArrow = (1 << 8) | arrowKey;
				s_KeyQueue[s_KeyQueueWriteIndex] = pressArrow;
				s_KeyQueueWriteIndex = (s_KeyQueueWriteIndex + 1) % KEYQUEUE_SIZE;
			}
			comboKeyActive = 0;
		}
	}
	
	// Track power button state for GREEN+POWER quicksave
	if (keyCode == KEY_POWER) {
		powerButtonPressed = pressed;
	}
	
	// Track D-pad states
	if (keyCode == KEY_UP) dpadUpPressed = pressed;
	else if (keyCode == KEY_DOWN) dpadDownPressed = pressed;
	else if (keyCode == KEY_LEFT) dpadLeftPressed = pressed;
	else if (keyCode == KEY_RIGHT) dpadRightPressed = pressed;
	
	// GREEN + POWER = Quicksave (F6)
	if (greenButtonPressed && powerButtonPressed && pressed &&
	    (keyCode == KEY_POWER || keyCode == 0x131)) {
		unsigned short qsaveData = (1 << 8) | DOOM_KEY_F6;
		s_KeyQueue[s_KeyQueueWriteIndex] = qsaveData;
		s_KeyQueueWriteIndex = (s_KeyQueueWriteIndex + 1) % KEYQUEUE_SIZE;
		// Also send key release
		unsigned short qsaveRelease = (0 << 8) | DOOM_KEY_F6;
		s_KeyQueue[s_KeyQueueWriteIndex] = qsaveRelease;
		s_KeyQueueWriteIndex = (s_KeyQueueWriteIndex + 1) % KEYQUEUE_SIZE;
		return;  // Don't process further
	}
	
	// RED + POWER = Quickload (F9)
	if (redButtonPressed && powerButtonPressed && pressed &&
	    (keyCode == KEY_POWER || keyCode == 0x130)) {
		unsigned short qloadData = (1 << 8) | DOOM_KEY_F9;
		s_KeyQueue[s_KeyQueueWriteIndex] = qloadData;
		s_KeyQueueWriteIndex = (s_KeyQueueWriteIndex + 1) % KEYQUEUE_SIZE;
		// Also send key release
		unsigned short qloadRelease = (0 << 8) | DOOM_KEY_F9;
		s_KeyQueue[s_KeyQueueWriteIndex] = qloadRelease;
		s_KeyQueueWriteIndex = (s_KeyQueueWriteIndex + 1) % KEYQUEUE_SIZE;
		return;  // Don't process further
	}
	
	// POWER alone = Next weapon (']' key)
	if (keyCode == KEY_POWER && pressed && !greenButtonPressed && !redButtonPressed) {
		unsigned short nextWpnData = (1 << 8) | ']';
		s_KeyQueue[s_KeyQueueWriteIndex] = nextWpnData;
		s_KeyQueueWriteIndex = (s_KeyQueueWriteIndex + 1) % KEYQUEUE_SIZE;
		// Also send key release
		unsigned short nextWpnRelease = (0 << 8) | ']';
		s_KeyQueue[s_KeyQueueWriteIndex] = nextWpnRelease;
		s_KeyQueueWriteIndex = (s_KeyQueueWriteIndex + 1) % KEYQUEUE_SIZE;
		return;  // Don't process further
	}
	
	// Both buttons pressed together = ESC (main menu)
	if (redButtonPressed && greenButtonPressed && pressed) {
		unsigned short escData = (1 << 8) | KEY_ESCAPE;
		s_KeyQueue[s_KeyQueueWriteIndex] = escData;
		s_KeyQueueWriteIndex++;
		s_KeyQueueWriteIndex %= KEYQUEUE_SIZE;
		return;  // Don't also send the individual button
	}
	
	// Green + D-pad combos (when green is held and D-pad pressed)
	if (greenButtonPressed && pressed) {
		unsigned char comboKey = 0;
		
		if (keyCode == KEY_UP) {
			comboKey = KEY_USE;  // Open doors/switches
		} else if (keyCode == KEY_DOWN) {
			comboKey = DOOM_KEY_TAB;  // Automap toggle
		} else if (keyCode == KEY_LEFT) {
			comboKey = KEY_STRAFE_L;  // Strafe left
		} else if (keyCode == KEY_RIGHT) {
			comboKey = KEY_STRAFE_R;  // Strafe right
		}
		
		if (comboKey != 0) {
			comboKeyActive = comboKey;
			unsigned short comboData = (1 << 8) | comboKey;
			s_KeyQueue[s_KeyQueueWriteIndex] = comboData;
			s_KeyQueueWriteIndex = (s_KeyQueueWriteIndex + 1) % KEYQUEUE_SIZE;
			return;  // Don't send the regular D-pad key
		}
	}
	
	// Handle D-pad release while in combo mode
	if (!pressed && comboKeyActive) {
		unsigned char comboKey = 0;
		
		if (keyCode == KEY_UP && comboKeyActive == KEY_USE) comboKey = KEY_USE;
		else if (keyCode == KEY_DOWN && comboKeyActive == DOOM_KEY_TAB) comboKey = DOOM_KEY_TAB;
		else if (keyCode == KEY_LEFT && comboKeyActive == KEY_STRAFE_L) comboKey = KEY_STRAFE_L;
		else if (keyCode == KEY_RIGHT && comboKeyActive == KEY_STRAFE_R) comboKey = KEY_STRAFE_R;
		
		if (comboKey != 0) {
			unsigned short comboData = (0 << 8) | comboKey;  // Release
			s_KeyQueue[s_KeyQueueWriteIndex] = comboData;
			s_KeyQueueWriteIndex = (s_KeyQueueWriteIndex + 1) % KEYQUEUE_SIZE;
			comboKeyActive = 0;
			return;
		}
	}
		
	unsigned char key = convertToDoomKey(keyCode);
	if (key == 0xFF) // unknown, don't process it
		return;

	if (pressed > 1 || pressed < 0) // bogus value
		return;

	unsigned short keyData = (pressed << 8) | key;

	s_KeyQueue[s_KeyQueueWriteIndex] = keyData;
	s_KeyQueueWriteIndex++;
	s_KeyQueueWriteIndex %= KEYQUEUE_SIZE;
}



static void checkKeys() {
	int ret, i;
	bool keepGoing;
	struct input_event ev;

	keepGoing = true;
	while (keepGoing) {
		keepGoing = false; // exit if we haven't gotten anything
		ret = poll(pollfds, numInputFds, 0);  // don't wait at all, just give anything we've got

		if (ret < 0) {
			// borked
			return;
		}

		for (i = 0; i < MAX_INPUT_DEVS; i++) {
			if (pollfds[i].revents & POLLIN) {
				read(inputFds[i], &ev, sizeof(ev));
				keepGoing = true; // we read something, so keep trying
				addKeyToQueue(ev.value, ev.code);
			}
		}
	}

	// we read the entire backlog, get back to doom
	return;
}

// Check for lobby-specific input:
//   1  = GREEN (select/join)
//  -1  = RED (back/quit)
//   2  = UP (navigate up)
//   3  = DOWN (navigate down)
//   4  = LEFT (unused)
//   5  = RIGHT (unused)
//   0  = nothing
// Pager buttons: 0x131 (305) = GREEN button, 0x130 (304) = RED button
int DG_CheckLobbyInput(void)
{
	int ret, i;
	struct input_event ev;
	int result = 0;
	
	ret = poll(pollfds, numInputFds, 0);
	if (ret <= 0) return 0;
	
	for (i = 0; i < MAX_INPUT_DEVS; i++) {
		if (pollfds[i].revents & POLLIN) {
			read(inputFds[i], &ev, sizeof(ev));
			if (ev.type == EV_KEY && ev.value == 1) {  // Key press
				// Use exact codes: 0x131 = GREEN, 0x130 = RED
				if (ev.code == 0x131 || ev.code == KEY_SPACE || ev.code == KEY_ENTER) {
					result = 1;  // GREEN = Start/Select
				} else if (ev.code == 0x130 || ev.code == KEY_ESC) {
					result = -1; // RED = Back/Quit
				} else if (ev.code == KEY_UP) {
					result = 2;  // UP = Navigate up
				} else if (ev.code == KEY_DOWN) {
					result = 3;  // DOWN = Navigate down
				} else if (ev.code == KEY_LEFT) {
					result = 4;  // LEFT
				} else if (ev.code == KEY_RIGHT) {
					result = 5;  // RIGHT
				}
			}
		}
	}
	return result;
}

#define TEST_KEY(k) (keybits[(k)/8] & (1 << ((k)%8)))
static int isKeyboard(const char *devPath) {
	unsigned long evbits;
	unsigned char keybits[KEY_MAX/8 + 1];
	int fd = open(devPath, O_RDONLY);
	if (fd < 0) {
		perror("Failed to open device");
		return 0;
	}

	evbits = 0;
	if (ioctl(fd, EVIOCGBIT(0, sizeof(evbits)), &evbits) < 0) {
		close(fd);
		return 0;
	}

	/* Must support EV_KEY */
	if (!(evbits & (1 << EV_KEY))) {
		close(fd);
		return 0;
	}


	memset(keybits, 0, sizeof(keybits));
	if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keybits)), keybits) < 0) {
		close(fd);
		return 0;
	}

	/* Accept full keyboards OR any device with button keys (for GPIO buttons) */
	if (TEST_KEY(KEY_A) && TEST_KEY(KEY_ENTER)) {
		close(fd);
		return 1;  /* looks like a keyboard */
	}
	
	/* Also accept devices with BTN_SOUTH/BTN_EAST (Pineapple Pager buttons) */
	if (TEST_KEY(0x130) || TEST_KEY(0x131)) {
		close(fd);
		return 1;  /* has GPIO buttons */
	}

	close(fd);
	return 0;
}

static void checkInputDevs() {
	struct dirent *dp;
	DIR *dir;

	/* check for devices */
	dir = opendir("/dev/input");

	while ((dp = readdir(dir)) != NULL) {
		char fullpath[268]; /* d_name is 256 bytes */
		int fd;

		if (numInputFds >= MAX_INPUT_DEVS)
			I_Error("Out of room in input devices array");

		printf("checking %s\n", dp->d_name);
		if (strncmp(dp->d_name, "event", 5) != 0)
			continue;

		sprintf(fullpath, "/dev/input/%s", dp->d_name);

		printf("%s is a valid event device\n", fullpath);
		if (!isKeyboard(fullpath)) {
			printf("%s is not a keyboard, moving on\n", fullpath);
			continue;
		}

		fd = open(fullpath, O_RDONLY | O_NONBLOCK);
		if (fd < 0) {
			// not necessarily fatal
			perror("Failed to open device");
			continue;
		}

		pollfds[numInputFds].fd = fd;
		pollfds[numInputFds].events = POLLIN;
		inputFds[numInputFds++] = fd;
		printf("adding %s keyboard\n", fullpath);
		ioctl(fd, EVIOCGRAB, 1); // grab exclusive access to the device
	}
	closedir(dir);
}

static frame_band_t *band_of(uint16_t *buf) {
	static frame_band_t whole;
	for (int i = 0; i < frameBandCount; i++)
		if (frameBands[i].buf == buf) return &frameBands[i];
	whole.y0 = 0; whole.y1 = fbHeight;
	return &whole;
}

static void band_register(uint16_t *buf) {
	if (frameBandCount < 3) {
		frameBands[frameBandCount].buf = buf;
		frameBands[frameBandCount].y0 = 0;
		frameBands[frameBandCount].y1 = fbHeight;
		frameBandCount++;
	}
}

// Something else drew to the panel (lobby screens write() the fb directly):
// make the next presented frame a full push.
void DG_PresentInvalidate(void) {
	pthread_mutex_lock(&presentLock);
	presentInvalidate = 1;
	pthread_mutex_unlock(&presentLock);
}

// Copy a frame's rows into the mapped framebuffer: its own band plus whatever
// the previous frame left outside it (black in this buffer), nothing else.
// Presenter thread only.
static void present_copy(const uint16_t *buf) {
	const size_t rowBytes = fbWidth * sizeof(uint16_t);
	unsigned int y0 = band_of((uint16_t *)buf)->y0, y1 = band_of((uint16_t *)buf)->y1;
	unsigned int a, b;

	pthread_mutex_lock(&presentLock);
	if (presentInvalidate) {
		presentInvalidate = 0;
		presentLastY0 = 0; presentLastY1 = fbHeight;
	}
	pthread_mutex_unlock(&presentLock);

	a = y0 < presentLastY0 ? y0 : presentLastY0;
	b = y1 > presentLastY1 ? y1 : presentLastY1;
	memcpy(presentMap + a * rowBytes, (const uint8_t *)buf + a * rowBytes,
	       (b - a) * rowBytes);
	presentLastY0 = y0; presentLastY1 = y1;
}

static void *present_thread_main(void *arg) {
	(void)arg;
	// Never run signal handlers (cleanup_and_exit) on this thread
	sigset_t all;
	sigfillset(&all);
	pthread_sigmask(SIG_BLOCK, &all, NULL);

	uint16_t *done = NULL;
	int64_t took = 0;
	for (;;) {
		pthread_mutex_lock(&presentLock);
		if (done) {
			// Hand the pushed buffer back and fold in how long the push took
			presentFree[presentFreeCount++] = done;
			presentFlushNs += ((mono_ns() - took) - presentFlushNs) / 8;
			presentedFrames++;
		}
		while (!presentPending)
			pthread_cond_wait(&presentHave, &presentLock);
		done = presentPending;
		presentPending = NULL;
		took = presentStartNs = mono_ns();
		pthread_cond_signal(&presentTaken);
		pthread_mutex_unlock(&presentLock);

		if (!presentMap)
			pwrite(fbFd, done, renderBufferSize, 0);
		else
			present_copy(done);
		fsync(fbFd);  // forces the deferred push now; returns when it's on the panel
	}
	return NULL;
}

// Decide how frames get to the panel. Called once the fb is open and
// renderBuffer (cleared) exists.
static void present_init(void) {
	const char *why = "default";
	int want = -1;  // auto
	int p = M_CheckParmWithArgs("-present", 1);
	if (p) {
		if (!strcmp(myargv[p + 1], "sync")) want = PRESENT_SYNC;
		else if (!strcmp(myargv[p + 1], "async")) want = PRESENT_ASYNC;
		why = "-present";
	}
#ifdef ENABLE_VSYNC
	if (want < 0) { want = PRESENT_ASYNC; why = "ENABLE_VSYNC build"; }
#endif

	// Time a forced flush (best of 3). This is the real per-frame display
	// cost and tells old firmware (~69ms) from 2.1.0+ (~37ms).
	long best = 1000000;
	for (int i = 0; i < 3; i++) {
		int64_t a = mono_ns();
		pwrite(fbFd, renderBuffer, renderBufferSize, 0);
		fsync(fbFd);
		long us = (long)((mono_ns() - a) / 1000);
		if (us < best) best = us;
	}
	if (want < 0) {
		want = best <= PRESENT_SYNC_MAX_FLUSH_US ? PRESENT_SYNC : PRESENT_ASYNC;
		why = "auto";
	}

	if (want == PRESENT_SYNC) {
		for (int i = 0; i < 2; i++) {
			presentFree[i] = (uint16_t *)aligned_alloc_cached(renderBufferSize);
			if (!presentFree[i]) { want = PRESENT_ASYNC; why = "out of memory"; break; }
			memset(presentFree[i], 0, renderBufferSize);
			presentFreeCount = i + 1;
			band_register(presentFree[i]);
		}
	}
	if (want == PRESENT_SYNC && !M_CheckParm("-nommap") &&
	    fbStride == fbWidth * sizeof(uint16_t)) {
		void *m = mmap(NULL, renderBufferSize, PROT_READ | PROT_WRITE, MAP_SHARED, fbFd, 0);
		if (m != MAP_FAILED) {
			presentMap = m;
			presentLastY0 = 0; presentLastY1 = fbHeight;
		}
	}
	// (Tried and dropped: having the game thread copy the next frame into
	// the fb while the previous one is still going out. Slower, 24.2 against
	// 25.2 fps: fb deferred-io holds its lock for the whole push, so the
	// copy's page faults block until it ends.)
	if (want == PRESENT_SYNC) {
		presentFlushNs = (int64_t)best * 1000;
		if (pthread_create(&presentThread, NULL, present_thread_main, NULL) != 0) {
			want = PRESENT_ASYNC; why = "thread create failed";
		}
	}
	presentMode = want;
	printf("Present: %s (%s), full flush %ld.%ld ms -> %ld fps, partial pushes %s\n",
	       presentMode == PRESENT_SYNC ? "sync" : "async", why,
	       best / 1000, (best % 1000) / 100, best ? 1000000 / best : 0,
	       presentMap ? "on" : "off");

	if (M_CheckParm("-fpslog")) {
		fpsLogFd = open("/tmp/doom-fps.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
		fpsLogLastNs = mono_ns();
	}
}

// Queue renderBuffer for the presenter and pick up a fresh buffer to draw
// the next frame into.
static void present_frame_sync(void) {
	int64_t slot = 0;

	pthread_mutex_lock(&presentLock);
	if (presentReturnNs)
		presentWorkNs += ((mono_ns() - presentReturnNs) - presentWorkNs) / 8;

	if (presentPending) {
		// Presenter hasn't picked up the last frame yet (uncapped runs):
		// newest frame wins, recycle the stale one as our next buffer.
		uint16_t *stale = presentPending;
		presentPending = renderBuffer;
		renderBuffer = stale;
	} else {
		presentPending = renderBuffer;
		renderBuffer = presentFree[--presentFreeCount];
	}
	pthread_cond_signal(&presentHave);

	if (frameCapEnabled) {
		// Back-pressure: wait for the presenter to start pushing this frame,
		// then note when the push after it can begin.
		while (presentPending)
			pthread_cond_wait(&presentTaken, &presentLock);
		slot = presentStartNs + presentFlushNs - presentWorkNs - PRESENT_MARGIN_NS;
	}
	pthread_mutex_unlock(&presentLock);

	// Late latch: idle through most of the in-flight push, then let the game
	// run its tics and render so the frame completes right as the slot opens.
	if (slot > mono_ns()) {
		struct timespec ts = { slot / 1000000000LL, slot % 1000000000LL };
		clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
	}
}

// Completed panel pushes, counted by the SPI core. Works in async mode too,
// where nothing in userspace knows which frames made it out.
#define SPI_SYNC_STAT "/sys/bus/spi/devices/spi1.0/statistics/spi_sync"
#define SPI_MSGS_PER_FLUSH 6  // firmware 2.1.0: window setup + one data transfer
static long spi_sync_count(void) {
	char b[24] = {0};
	int fd = open(SPI_SYNC_STAT, O_RDONLY);
	if (fd < 0) return -1;
	read(fd, b, sizeof(b) - 1);
	close(fd);
	return atol(b);
}

static void fps_log_tick(void) {
	int64_t now = mono_ns();
	if (now - fpsLogLastNs < 1000000000LL) return;
	static unsigned int lastPresented, lastRendered;
	static long lastSpi = -1;
	long spi = spi_sync_count();
	pthread_mutex_lock(&presentLock);
	unsigned int pres = presentedFrames;
	long flushUs = (long)(presentFlushNs / 1000), workUs = (long)(presentWorkNs / 1000);
	pthread_mutex_unlock(&presentLock);
	char buf[224];
	int64_t el = (now - fpsLogLastNs) / 1000;  // us
	long panel10 = (lastSpi >= 0 && spi >= 0)
		? (long)((spi - lastSpi) * 10000000LL / SPI_MSGS_PER_FLUSH / el) : 0;
	int len = snprintf(buf, sizeof(buf),
		"rendered %u.%u fps | panel %ld.%ld fps | presenter %u.%u fps | flush %ld.%ld ms | work %ld.%ld ms | tics/frame 0:%u 1:%u 2:%u 3+:%u\n",
		(unsigned)((renderedFrames - lastRendered) * 1000000LL / el),
		(unsigned)((renderedFrames - lastRendered) * 10000000LL / el % 10),
		panel10 / 10, panel10 % 10,
		(unsigned)((pres - lastPresented) * 1000000LL / el),
		(unsigned)((pres - lastPresented) * 10000000LL / el % 10),
		flushUs / 1000, (flushUs % 1000) / 100, workUs / 1000, (workUs % 1000) / 100,
		ticHist[0], ticHist[1], ticHist[2], ticHist[3]);
	memset(ticHist, 0, sizeof(ticHist));
	write(fpsLogFd, buf, len);
	lastSpi = spi;
	lastPresented = pres;
	lastRendered = renderedFrames;
	fpsLogLastNs = now;
}

void DG_Init() {
	int ret;
	struct fb_var_screeninfo info;
	struct fb_fix_screeninfo finfo;

	// Print compile-time config
#ifdef ENABLE_VSYNC
	printf("VSync: enabled (compile-time)\n");
#endif
	if (M_CheckParm("-uncap"))
		frameCapEnabled = 0;
	if (frameCapEnabled) {
		printf("Frame cap: %d FPS\n", DEFAULT_TARGET_FPS);
		clock_gettime(CLOCK_MONOTONIC, &nextFrameTime);
	} else {
		printf("Frame cap: disabled\n");
	}
#ifdef ENABLE_FPS_DEBUG
	printf("FPS debug: enabled (/tmp/fps.log)\n");
#endif

	// Set up signal handlers for clean exit
	signal(SIGINT, cleanup_and_exit);
	signal(SIGTERM, cleanup_and_exit);
	signal(SIGSEGV, cleanup_and_exit);

	//
	// Try to get exclusive graphics mode access
	// This prevents the console/other apps from interfering
	//
	ttyFd = open("/dev/tty0", O_RDWR);
	if (ttyFd < 0)
		ttyFd = open("/dev/tty", O_RDWR);
	if (ttyFd < 0)
		ttyFd = open("/dev/console", O_RDWR);
	
	if (ttyFd >= 0) {
		// Switch to graphics mode - prevents console from drawing
		if (ioctl(ttyFd, KDSETMODE, KD_GRAPHICS) == 0) {
			printf("Switched to graphics mode\n");
		} else {
			printf("Warning: Could not switch to graphics mode\n");
		}
	}

	//
	// set up the framebuffer
	//
	fbFd = open("/dev/fb0", O_RDWR);
	if (fbFd < 0)
		I_Error("Failed to open /dev/fb0: %s", strerror(errno));

	// get info
	ret = ioctl(fbFd, FBIOGET_VSCREENINFO, &info);
	if (ret != 0)
		I_Error("Failed to get framebuffer info: %s", strerror(errno));

	// get other info (this can optionally fail, since we can guess the stride)
	ret = ioctl(fbFd, FBIOGET_FSCREENINFO, &finfo);
	if (ret != 0) {
		printf("Failed to get framebuffer info: %s", strerror(errno));
		fbStride = fbWidth * fbBytesPerPixel;
	}
	else {
		fbStride = finfo.line_length;
	}

	fbWidth = info.xres;
	fbHeight = info.yres;
	fbBytesPerPixel = info.bits_per_pixel / 8;
	
	// Detect 16-bit RGB565 framebuffer
	if (info.bits_per_pixel == 16) {
		fbIs16Bit = 1;
		printf("Framebuffer: %dx%d, 16-bit RGB565\n", fbWidth, fbHeight);
		
		// Use write() for SPI displays - mmap causes glitches with fbtft
		// OPTIMIZED: Cache-aligned allocation for better memory access patterns
		renderBufferSize = fbWidth * fbHeight * sizeof(uint16_t);
		renderBuffer = (uint16_t *)aligned_alloc_cached(renderBufferSize);
		if (!renderBuffer)
			I_Error("Failed to allocate render buffer");
		memset(renderBuffer, 0, renderBufferSize);
		band_register(renderBuffer);
		
		// Clear the display
		lseek(fbFd, 0, SEEK_SET);
		write(fbFd, renderBuffer, renderBufferSize);

		// Pick async vs sync presentation (measures the panel flush time)
		present_init();
		
		fbPtr = NULL;
		fbOffsetX = 0;
		fbOffsetY = 0;
		
		// Scaling / rotation tables and the -rows, -smoothscale and
		// -dither options live in pager_blit.c.
		PagerBlit_Init(fbWidth, fbHeight);
	} else {
		printf("Framebuffer: %dx%d, %d-bit\n", fbWidth, fbHeight, info.bits_per_pixel);
		
		// For 32-bit displays, use mmap as normal
		fbOffsetX = ((fbWidth - DOOMGENERIC_RESX) / 2) * fbBytesPerPixel;
		fbOffsetY = ((fbHeight - DOOMGENERIC_RESY) / 2) * fbStride;

		fbPtr = mmap(NULL, fbStride * fbHeight, PROT_READ | PROT_WRITE,
				MAP_SHARED, fbFd, 0);

		if (!fbPtr)
			I_Error("Failed to mmap /dev/fb0: %s", strerror(errno));

		// clear the screen
		memset(fbPtr, 0, fbStride * fbHeight);
	}

	//
	// set up input
	//
	checkInputDevs();
	
	if (numInputFds == 0)
		I_Error("Failed to find any compatible input device, see the logs above for potential problems");

	// get the start time
	gettimeofday(&startTime, NULL);
}

// Fallback: Convert 32-bit ARGB to 16-bit RGB565 (only used for 32-bit path)
static inline uint16_t rgb32_to_rgb565(uint32_t pixel) {
	uint8_t r = (pixel >> 16) & 0xFF;
	uint8_t g = (pixel >> 8) & 0xFF;
	uint8_t b = pixel & 0xFF;
	return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
}

// The image the next DG_DrawFrame hands to the panel, for a frame the game
// draws itself. (renderBuffer changes hands only at the end of
// DG_DrawFrame, when the presenter takes it.)
uint16_t *DG_DirectFrame(void) {
	return fbIs16Bit && PagerBlit_Direct(renderBuffer) ? renderBuffer : NULL;
}

HOT_FUNC void DG_DrawFrame() {

	if (fbIs16Bit) {
		// 8-bit game buffer -> rotated RGB565 panel image, straight from
		// I_VideoBuffer through the precomputed palette (pager_blit.c).
		// Title and intermission screens are letterboxed; gameplay fills
		// the panel.
		{
			frame_band_t *fb = band_of(renderBuffer);

			PagerBlit_Draw(I_VideoBuffer, renderBuffer,
			               gamestate != GS_LEVEL, &fb->y0, &fb->y1);
		}
		
		// Write frame to display
#ifdef ENABLE_FPS_DEBUG
		uint32_t writeStart = DG_GetTicksMs();
#endif
		if (presentMode == PRESENT_SYNC) {
			present_frame_sync();  // hands off + paces against the presenter
		} else {
			lseek(fbFd, 0, SEEK_SET);
			write(fbFd, renderBuffer, renderBufferSize);
#ifdef ENABLE_VSYNC
			fsync(fbFd);  // Blocking flush on the game thread (legacy)
#endif
		}
#ifdef ENABLE_FPS_DEBUG
		totalWriteTimeMs += DG_GetTicksMs() - writeStart;
#endif
	} else {
		// Original 32-bit mmap path
		for (int line = 0; line < DOOMGENERIC_RESY; line++) {
			memcpy(
				(void *)((uintptr_t)(fbPtr) + (fbStride * line) + fbOffsetY + fbOffsetX),
				(void *)(((uintptr_t)DG_ScreenBuffer) + (DOOMGENERIC_RESX * line * fbBytesPerPixel)),
				(fbBytesPerPixel * DOOMGENERIC_RESX)
			);
		}
	}

#ifdef ENABLE_FPS_DEBUG
	// FPS tracking - writes to file (stderr causes SIGIL to crash!)
	frameCount++;
	uint32_t now = DG_GetTicksMs();
	if (now - lastFpsTime >= FPS_UPDATE_INTERVAL_MS) {
		currentFps = (frameCount * 1000) / (now - lastFpsTime);
		avgWriteTimeMs = frameCount > 0 ? totalWriteTimeMs / frameCount : 0;
		uint32_t displayFps = avgWriteTimeMs > 0 ? 1000 / avgWriteTimeMs : 0;
		if (fpsFd < 0) {
			fpsFd = open("/tmp/fps.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
		}
		if (fpsFd >= 0) {
			char buf[64];
			int len = snprintf(buf, sizeof(buf), "FPS: %u | write: %ums | display: ~%u fps\n", 
				currentFps, avgWriteTimeMs, displayFps);
			write(fpsFd, buf, len);
		}
		frameCount = 0;
		totalWriteTimeMs = 0;
		lastFpsTime = now;
	}
#endif

	// Frame rate cap using clock_nanosleep with absolute timing.
	// Pacing happens AFTER the frame is pushed to the display (not before):
	// sleeping first would let the freshly rendered frame sit stale for the
	// remainder of the frame budget, adding up to ~18ms of input latency.
	// (Sync presentation paces itself against the panel instead.)
	renderedFrames++;
	if (fpsLogFd >= 0) {
		static int lastGametic;
		int dt = gametic - lastGametic;
		lastGametic = gametic;
		ticHist[dt < 0 ? 0 : dt > 3 ? 3 : dt]++;
		fps_log_tick();
	}
	if (frameCapEnabled && presentMode != PRESENT_SYNC) {
		struct timespec nowTs;
		nextFrameTime.tv_nsec += frameTimeNs;
		if (nextFrameTime.tv_nsec >= 1000000000L) {
			nextFrameTime.tv_nsec -= 1000000000L;
			nextFrameTime.tv_sec++;
		}
		// If we fell behind by more than one frame (level load, savegame),
		// resync instead of racing uncapped to catch up
		clock_gettime(CLOCK_MONOTONIC, &nowTs);
		if ((int64_t)(nowTs.tv_sec - nextFrameTime.tv_sec) * 1000000000LL
		    + (nowTs.tv_nsec - nextFrameTime.tv_nsec) > frameTimeNs) {
			nextFrameTime = nowTs;
		}
		clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &nextFrameTime, NULL);
	}

	// Poll input after the pacing sleep so the next tic sees the freshest state
	checkKeys();
	presentReturnNs = mono_ns();
}

void DG_SleepMs(uint32_t ms) {
	usleep(ms * 1000);
}

uint32_t DG_GetTicksMs() {
	struct timeval curTime;
	long seconds, usec;

	gettimeofday(&curTime, NULL);
	seconds = curTime.tv_sec - startTime.tv_sec;
	usec = curTime.tv_usec - startTime.tv_usec;

	return (seconds * 1000) + (usec / 1000);
}

int DG_GetKey(int* pressed, unsigned char* doomKey) {
	checkKeys();

	if (s_KeyQueueReadIndex == s_KeyQueueWriteIndex) {
		//key queue is empty

		return 0;
	}
	else {
		unsigned short keyData = s_KeyQueue[s_KeyQueueReadIndex];
		s_KeyQueueReadIndex++;
		s_KeyQueueReadIndex %= KEYQUEUE_SIZE;

		*pressed = keyData >> 8;
		*doomKey = keyData & 0xFF;

		return 1;
	}

}

void DG_SetWindowTitle(const char * title) {
	// Silenced - no window in framebuffer mode
	(void)title;
}

int main(int argc, char **argv) {
	doomgeneric_Create(argc, argv);

	while (1)
	{
		doomgeneric_Tick();
	}

	return 0;
}
