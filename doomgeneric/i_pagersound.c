/*
 * i_pagersound.c - Sound effects and music on the WiFi Pineapple Pager buzzer
 *
 * Firmware 2.1.0 exposes the buzzer as an ALSA PCM ("pager-pcm",
 * /dev/snd/pcmC0D0p: U8/S16_LE, 1-2 ch, 8-48 kHz, read/write access only).
 * The device ships no libasound, so this talks to the kernel PCM interface
 * directly with ioctls - the same way the stock `pwmplay` does.
 *
 * What is behind the device (from the pager_pcm module itself):
 *   - One PWM output at a 40 kHz carrier, 1000 duty steps (40 MHz / carrier),
 *     so about 10 bits whatever format is written.
 *   - A high-resolution timer fires once per sample and rewrites the duty
 *     register: every output sample is an interrupt. The rate chosen here is
 *     a CPU cost as well as a bandwidth.
 *   - The duty ramps between 0 and 50% over 30 ms when a stream starts and
 *     stops, so opening and closing the stream does not pop.
 *   - The buzzer has no bass: nothing to speak of comes out below 1 kHz.
 *     It resonates at about 4.2 kHz, some 20 dB above the flat stretch
 *     from 1.7 to 3 kHz (one unit, measured on a desk with a microphone).
 *
 * Design:
 *   - A small thread mixes everything and writes short blocking periods.
 *     The stream only runs while something is audible.
 *   - Effects: DOOM's DMX lumps (8-bit, 11025 Hz), up to 16 at once. Their
 *     energy is mostly below what the buzzer can radiate, so they are driven
 *     into a clipper (-sndfx sat), which turns low thumps into harmonics the
 *     buzzer does reproduce and is what makes a gunshot loud. -sndfx split
 *     clips lows and highs separately, so a loud thump no longer flattens
 *     the detail riding on it; -sndfx clean does not clip at all.
 *   - PC speaker effects (-sndpc): the WAD's DP* lumps are DOOM's own
 *     arrangement of every effect for a beeper: one square-wave tone per
 *     1/140 s. They can replace the digital effects or play on top of them.
 *   - Music, one of:
 *       pulse  the score on a few band-limited pulse-wave voices, shifted
 *              up into the buzzer's range, with or without drums. DOOM's
 *              MUS lumps, and the MIDI files that PWADs bring.
 *       opl    the Sound Blaster rendition: Chocolate Doom's DMX-compatible
 *              player (i_oplmusic.c, the WAD's GENMIDI patches) on a software
 *              OPL2 (DBOPL). MUS and MIDI lumps.
 *     Music can be ducked under effects (-musduck).
 *     The game does not leave the choice to these options: the player
 *     picks, on the "Pager extras" page, no music or one of three setups
 *     of the two synths (the first, OPL, is what a first start plays), and
 *     the song that is on starts again in it (I_PagerSound_SetMusic,
 *     -music in pager_extras.c). The options below still count there: one
 *     that is given stays as given in every setup.
 *   - Everything then goes through the shaping the stock `pwmplay` uses for
 *     MP3s: high-pass, a boost at the buzzer's resonance, soft clip.
 *
 * Command line:
 *   -sndrate <hz>      output rate (default 16000, as pwmplay)
 *   -sndgain <pct>     output gain, soft-clipped at full scale (default 100)
 *   -sndagc <n>        automatic gain, maximum boost (default 0 = off)
 *   -sndhpf <hz>       high-pass cutoff, 0 = off (default 1000)
 *   -sndboost <db>     boost at the resonance, 0 = off (default 12)
 *   -sndres <hz>       resonance centre (default 2700)
 *   -sndfx <mode>      sat, split or clean (default sat)
 *   -snddrive <pct>    effects gain into the clipper (default 1600:
 *                      ear-tested, the buzzer needs it)
 *   -sndsplit <hz>     split: crossover between lows and highs (default 1200)
 *   -sndlow <pct>      split: level of the clipped lows (default 100)
 *   -sndpreroll <ms>   silence written when the stream opens, ahead of the
 *                      sound that opened it (default 32). The driver fades
 *                      every new stream in over 30 ms, and with it the
 *                      attack of that sound, which with no music on is
 *                      nearly every one. 0: none, and the first sound is
 *                      not 32 ms late
 *   -sndpitch <pct>    play effects faster and higher (default 100)
 *   -sndpc <0|1|2>     PC speaker effects: 1 = instead of the digital ones,
 *                      2 = on top of them (default 0)
 *   -sndpcgain <pct>   their level (default 100)
 *   -sndpcoct <n>      shift them up n octaves (default 0)
 *   -mussynth <name>   pulse or opl (default pulse; in the game, what
 *                      the setup chosen with -music says, and so for the
 *                      other -mus options that a setup sets: -mustranspose,
 *                      -musdrive, -musduck, -mushpf, -musvoices, -musdrums,
 *                      -musos, -opldrums)
 *   -musgain <pct>     music level relative to effects (default 100). At 0,
 *                      or with the game's music volume at 0, the synth is
 *                      not run at all
 *   -mustranspose <n>  shift music by n semitones (default: pulse 24, two
 *                      octaves up into the band the buzzer is loud in; opl 0)
 *   -musdrive <pct>    music gain into a clipper of its own; 100 = clean
 *                      (default: pulse 100; opl 300, which clips about one
 *                      sample in eight of a busy song and makes up for FM
 *                      being much quieter than square waves. With opl the
 *                      game's volume comes after the clipper, so the slider
 *                      changes how loud the music is and not how hard it
 *                      clips; the pulse voices have it in them, ahead of
 *                      the clipper)
 *   -musduck <pct>     music level while effects play; 100 = no ducking
 *   -mushpf <hz>       high-pass the music before its clipper (default 0 =
 *                      off)
 *   -musvoices <n>     pulse: polyphony, 1-8 (default 2; fewer = cleaner)
 *   -musduty <pct>     pulse: pulse width, 5-50 (default 50 = square)
 *   -musdrums <0-4>    pulse: drums (default 0, none). 1: bursts of noise
 *                      that take one of the voices. 2 to 4 have a voice
 *                      of their own: soft noise; a kick and toms of
 *                      falling tones; kick and snare only
 *   -musos <1|2>       opl: run the chip at 2x the output rate (default 1;
 *                      the game's OPL setup says 2)
 *   -opldrums <0|2-4>  opl: one of the kits of -musdrums in place of the
 *                      chip's own percussion, played by the mixer after
 *                      the chip's clipper (default 0: the chip plays its
 *                      own; the game's OPL setup says 2, the soft noise)
 *   -sndlog            keep underrun/usage stats in /tmp/doom-snd.log,
 *                      with how much of the sound the clippers flattened
 *                      and for how many periods a music synth was run
 *
 * The mixer works in periods of 128 frames whatever the rate, and what it
 * times in periods or samples (the pulse voices' decay, how fast ducked
 * music comes back, the automatic gain) runs faster as -sndrate goes up:
 * the figures in the comments are for 16 kHz.
 *   -sndtrace <file>   no sound: write what the game asked for, one event
 *                      per line, for tools/sndlab to replay. The songs are
 *                      in it whether or not the setup plays them, and so
 *                      is each change of setup and of the music volume
 *
 * If the PCM device is missing (older firmware) Init fails and DOOM runs
 * silent, exactly as before.
 *
 * The PC speaker's divisors and the effects it skips are from Chocolate
 * Doom's i_pcsound.c.
 *
 * Copyright(C) 2005-2014 Simon Howard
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

#ifdef FEATURE_PAGER_SOUND

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <stdarg.h>
#include <errno.h>
#include <math.h>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <sound/asound.h>

#include "doomtype.h"
#include "d_loop.h"
#include "i_sound.h"
#include "i_timer.h"
#include "i_pagersound.h"
#include "m_argv.h"
#include "m_misc.h"
#include "midifile.h"
#include "opl.h"
#include "opl_pager.h"
#include "w_wad.h"
#include "z_zone.h"

#define PCM_DEVICE     "/dev/snd/pcmC0D0p"
#define MIX_CHANNELS   16
#define PERIOD_FRAMES  PAGER_SND_PERIOD     /* 8 ms at 16 kHz */
#define BUFFER_PERIODS 4                    /* 32 ms of device buffer */

/* A decoded sound effect, kept for the life of the process */
typedef struct {
    uint8_t *samples;               /* 8-bit unsigned PCM, or NULL */
    uint32_t length;                /* in samples */
    uint32_t rate;
    uint8_t *tones;                 /* PC speaker: a tone number per 1/140 s,
                                       or NULL */
    uint32_t ntones;
} pager_sfx_t;

typedef struct {
    const pager_sfx_t *sfx;         /* NULL = channel idle */
    boolean pcm, beep;              /* the layers still playing */
    uint32_t base;                  /* whole samples played before this period */
    uint32_t pos;                   /* 16.16 fixed-point sample position, from base */
    uint32_t step;                  /* 16.16 source samples per output frame */
    uint32_t tone_pos, tone_step;   /* the same, in PC speaker tones */
    uint32_t phase;                 /* of the PC speaker's square wave */
    int vol;                        /* 0..127 */
} mix_channel_t;

enum { FX_SAT, FX_SPLIT, FX_CLEAN };
enum { PC_OFF, PC_ONLY, PC_LAYER };
enum { SYNTH_PULSE, SYNTH_OPL };

boolean pager_sound_offline;        /* i_pagersound.h */

static boolean use_sfx_prefix;
static boolean snd_ready;          /* Init succeeded: device, file or tool */
static boolean snd_tried;          /* Init has been run */
static boolean snd_for_music;      /* ... by the music module (-nosfx) */
static int pcm_fd = -1;
static unsigned int out_rate = 16000;
/* DOOM's effects average about -27 dBFS, almost all of it below what the
   buzzer can radiate; see the header for the shaping chain. */
static int fx_mode = FX_SAT;
static int drive_pct = 1600;
static int split_hz = 1200;
static int low_pct = 100;
static int pitch_pct = 100;
static int pc_mode = PC_OFF;
static int pc_gain_pct = 100;
static int pc_octaves = 0;
static int gain_pct = 100;
static int agc_max = 0;             /* off: fixed levels, no pumping */
static int hpf_hz = 1000;
static int boost_db = 12;
static int res_hz = 2700;

#define AGC_TARGET 12000            /* level the AGC steers peaks towards */
#define AGC_FLOOR  48               /* below this it's noise: don't chase it */

#define SAT_LIMIT 28000             /* clipper ceiling */
#define BQ_SHIFT  13                /* biquad coefficients are Q13 */

#define PC_TICKRATE 140             /* PC speaker tones per second */
#define PC_CLOCK    1193181.0       /* the PC's timer, which they divide */
#define PC_PEAK     20000           /* a PC speaker tone at full volume */

typedef struct {
    int32_t b0, b1, b2, a1, a2;     /* a0 normalised to 1 */
    int32_t x1, x2, y1, y2;
    boolean on;
} biquad_t;

static biquad_t bq_hpf, bq_boost, bq_split_lo, bq_split_hi, bq_mus_hpf;
static int mus_hpf_hz = 0;          /* -mushpf: before the music's clipper */

static pthread_t mix_thread;
static boolean mix_thread_running;
static pthread_mutex_t mix_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t mix_wake = PTHREAD_COND_INITIALIZER;
static mix_channel_t channels[MIX_CHANNELS];
static boolean mix_quit;
static uint32_t pc_tone_inc[128];   /* phase step of each PC speaker tone */

/* The PC timer divisor of each tone (Chocolate Doom, i_pcsound.c) */
static const uint16_t pc_divisors[128] = {
    0,
    6818, 6628, 6449, 6279, 6087, 5906, 5736, 5575,
    5423, 5279, 5120, 4971, 4830, 4697, 4554, 4435,
    4307, 4186, 4058, 3950, 3836, 3728, 3615, 3519,
    3418, 3323, 3224, 3131, 3043, 2960, 2875, 2794,
    2711, 2633, 2560, 2485, 2415, 2348, 2281, 2213,
    2153, 2089, 2032, 1975, 1918, 1864, 1810, 1757,
    1709, 1659, 1612, 1565, 1521, 1478, 1435, 1395,
    1355, 1316, 1280, 1242, 1207, 1173, 1140, 1107,
    1075, 1045, 1015,  986,  959,  931,  905,  879,
     854,  829,  806,  783,  760,  739,  718,  697,
     677,  658,  640,  621,  604,  586,  570,  553,
     538,  522,  507,  493,  479,  465,  452,  439,
     427,  415,  403,  391,  380,  369,  359,  348,
     339,  329,  319,  310,  302,  293,  285,  276,
     269,  261,  253,  246,  239,  232,  226,  219,
     213,  207,  201,  195,  190,  184,  179,
};

static boolean snd_log;
static unsigned int stat_underruns, stat_periods, stat_starts, stat_streams;
static unsigned int stat_cpu_ms;    /* CPU time the mixer thread has used */
/* How much the clippers had to do: samples of music and of output that
   were not silent, and how many of them were flattened */
static unsigned int stat_mus_frames, stat_mus_clipped;
static unsigned int stat_out_frames, stat_out_limited;
/* Periods for which a music synth was run: none while there is no music */
static unsigned int stat_mus_periods;

/* -sndtrace: nothing is played; what the game asks for is written down.
   Sounds then "last" as long as their samples would. */
static FILE *trace_fp;
static int trace_end[MIX_CHANNELS]; /* the tic each channel falls silent */
static int trace_vol[MIX_CHANNELS];

/* Tenths of a percent, without overflowing on a long session */
static unsigned int Permille(unsigned int part, unsigned int whole)
{
    return whole == 0 ? 0 : (unsigned int) ((uint64_t) part * 1000 / whole);
}

static int ClipStats(char *buf, int size)
{
    unsigned int m = Permille(stat_mus_clipped, stat_mus_frames);
    unsigned int o = Permille(stat_out_limited, stat_out_frames);

    return snprintf(buf, size, "music clipped %u.%u%% | output limited %u.%u%% | "
                    "music synth ran for %u periods\n",
                    m / 10, m % 10, o / 10, o % 10, stat_mus_periods);
}

/* -sndlog: the same figures in the game's own output, at shutdown */
static void PrintClipStats(void)
{
    char buf[160];

    if (!snd_log)
        return;
    ClipStats(buf, sizeof(buf));
    printf("I_PagerSound: %s", buf);
}

static void WriteStats(void)
{
    char buf[320];
    int fd, len;

    if (!snd_log)
        return;
    fd = open("/tmp/doom-snd.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0)
        return;
    len = snprintf(buf, sizeof(buf),
                   "sounds started %u | streams %u | periods %u (%u s) | "
                   "underruns %u | mixer cpu %u ms\n",
                   stat_starts, stat_streams, stat_periods,
                   stat_periods * PERIOD_FRAMES / out_rate, stat_underruns,
                   stat_cpu_ms);
    len += ClipStats(buf + len, sizeof(buf) - len);
    write(fd, buf, len);
    close(fd);
}

/* ---- raw ALSA helpers --------------------------------------------------- */

static struct snd_interval *hw_interval(struct snd_pcm_hw_params *p, int n)
{
    return &p->intervals[n - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
}

static void hw_set_interval(struct snd_pcm_hw_params *p, int n, unsigned int v)
{
    struct snd_interval *i = hw_interval(p, n);
    i->min = i->max = v;
    i->openmin = i->openmax = 0;
    i->integer = 1;
}

static void hw_set_mask(struct snd_pcm_hw_params *p, int n, unsigned int bit)
{
    struct snd_mask *m = &p->masks[n - SNDRV_PCM_HW_PARAM_FIRST_MASK];
    memset(m->bits, 0, sizeof(m->bits));
    m->bits[bit >> 5] = 1U << (bit & 31);
}

static boolean pcm_configure(void)
{
    struct snd_pcm_hw_params p;
    struct snd_pcm_sw_params sw;
    int i;

    memset(&p, 0, sizeof(p));
    for (i = 0; i <= SNDRV_PCM_HW_PARAM_LAST_MASK - SNDRV_PCM_HW_PARAM_FIRST_MASK; i++)
        memset(p.masks[i].bits, 0xff, sizeof(p.masks[i].bits));
    for (i = 0; i <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL; i++)
        p.intervals[i].max = ~0U;
    p.rmask = ~0U;
    p.info = ~0U;

    hw_set_mask(&p, SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED);
    hw_set_mask(&p, SNDRV_PCM_HW_PARAM_FORMAT, SNDRV_PCM_FORMAT_S16_LE);
    hw_set_interval(&p, SNDRV_PCM_HW_PARAM_CHANNELS, 1);
    hw_set_interval(&p, SNDRV_PCM_HW_PARAM_RATE, out_rate);
    hw_set_interval(&p, SNDRV_PCM_HW_PARAM_PERIOD_SIZE, PERIOD_FRAMES);
    hw_set_interval(&p, SNDRV_PCM_HW_PARAM_PERIODS, BUFFER_PERIODS);

    if (ioctl(pcm_fd, SNDRV_PCM_IOCTL_HW_PARAMS, &p) < 0)
    {
        fprintf(stderr, "I_PagerSound: HW_PARAMS failed: %s\n", strerror(errno));
        return false;
    }

    /* Start playing as soon as the first period is written, and wake the
       writer whenever one period of space is free. */
    memset(&sw, 0, sizeof(sw));
    sw.tstamp_mode = SNDRV_PCM_TSTAMP_NONE;
    sw.period_step = 1;
    sw.avail_min = PERIOD_FRAMES;
    sw.start_threshold = PERIOD_FRAMES;
    sw.stop_threshold = PERIOD_FRAMES * BUFFER_PERIODS;
    sw.silence_threshold = 0;
    sw.silence_size = 0;
    sw.boundary = PERIOD_FRAMES * BUFFER_PERIODS;
    while (sw.boundary * 2 <= 0x7fffffffUL - PERIOD_FRAMES * BUFFER_PERIODS)
        sw.boundary *= 2;
    if (ioctl(pcm_fd, SNDRV_PCM_IOCTL_SW_PARAMS, &sw) < 0)
    {
        fprintf(stderr, "I_PagerSound: SW_PARAMS failed: %s\n", strerror(errno));
        return false;
    }
    return true;
}

/* Write one period, recovering from underruns. Returns false on hard error. */
static boolean pcm_write(const int16_t *buf, unsigned int frames)
{
    while (frames > 0)
    {
        struct snd_xferi x;
        x.result = 0;
        x.buf = (void *) buf;
        x.frames = frames;
        if (ioctl(pcm_fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x) < 0)
        {
            if (errno == EINTR)
                continue;
            if (errno == EPIPE || errno == ESTRPIPE)
            {
                /* Underrun: the game thread starved us. Restart the stream. */
                stat_underruns++;
                if (ioctl(pcm_fd, SNDRV_PCM_IOCTL_PREPARE) < 0)
                    return false;
                continue;
            }
            return false;
        }
        buf += x.result;
        frames -= x.result;
    }
    return true;
}

/* ---- output shaping -------------------------------------------------------- */

static void bq_set(biquad_t *q, double b0, double b1, double b2,
                   double a0, double a1, double a2)
{
    const double k = (double) (1 << BQ_SHIFT) / a0;

    q->b0 = (int32_t) lrint(b0 * k);
    q->b1 = (int32_t) lrint(b1 * k);
    q->b2 = (int32_t) lrint(b2 * k);
    q->a1 = (int32_t) lrint(a1 * k);
    q->a2 = (int32_t) lrint(a2 * k);
    q->x1 = q->x2 = q->y1 = q->y2 = 0;
    q->on = true;
}

/* RBJ cookbook filters. Floating point is fine here: they are set up when
   the game starts, and the music's again when its setup is changed. */

/* -mushpf. Called with mix_lock held once the mixer runs. */
static void InitMusicFilter(void)
{
    int top = (int) out_rate * 2 / 5;

    if (mus_hpf_hz > top) mus_hpf_hz = top;

    bq_mus_hpf.on = false;

    if (mus_hpf_hz > 0)
    {
        double w = 2.0 * M_PI * mus_hpf_hz / out_rate;
        double al = sin(w) / (2.0 * 0.7071), c = cos(w);
        bq_set(&bq_mus_hpf, (1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + al, -2 * c, 1 - al);
    }
}

static void InitFilters(void)
{
    /* A high-pass at half the rate passes nothing at all (-sndrate 8000
       with a cutoff of 4000): keep the corners where there is still
       something above them. */
    int top = (int) out_rate * 2 / 5;

    if (hpf_hz > top) hpf_hz = top;
    if (split_hz > top) split_hz = top;

    bq_hpf.on = bq_boost.on = false;

    InitMusicFilter();

    if (fx_mode == FX_SPLIT)
    {
        /* Second-order Butterworth pair for the two clippers */
        double w = 2.0 * M_PI * split_hz / out_rate;
        double al = sin(w) / (2.0 * 0.7071), c = cos(w);
        bq_set(&bq_split_lo, (1 - c) / 2, 1 - c, (1 - c) / 2, 1 + al, -2 * c, 1 - al);
        bq_set(&bq_split_hi, (1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + al, -2 * c, 1 - al);
    }

    if (hpf_hz > 0)
    {
        double w = 2.0 * M_PI * hpf_hz / out_rate;
        double al = sin(w) / (2.0 * 0.7071), c = cos(w);
        bq_set(&bq_hpf, (1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + al, -2 * c, 1 - al);
    }
    if (boost_db > 0 && res_hz > 0 && res_hz < (int) out_rate / 2)
    {
        double A = pow(10.0, boost_db / 40.0);
        double w = 2.0 * M_PI * res_hz / out_rate;
        double al = sin(w) / (2.0 * 1.41), c = cos(w);  /* ~1 octave wide */
        bq_set(&bq_boost, 1 + al * A, -2 * c, 1 - al * A, 1 + al / A, -2 * c, 1 - al / A);
    }
}

static inline int32_t bq_run(biquad_t *q, int32_t x)
{
    int64_t acc = (int64_t) q->b0 * x + (int64_t) q->b1 * q->x1 + (int64_t) q->b2 * q->x2
                - (int64_t) q->a1 * q->y1 - (int64_t) q->a2 * q->y2;
    int32_t y = (int32_t) (acc >> BQ_SHIFT);

    /* Keep the state bounded whatever the settings */
    if (y > (1 << 22)) y = 1 << 22;
    else if (y < -(1 << 22)) y = -(1 << 22);

    q->x2 = q->x1; q->x1 = x;
    q->y2 = q->y1; q->y1 = y;
    return y;
}

/* A product that may not fit 32 bits any more (automatic gain of up to 64
   times, -sndgain of up to 50), held where the limiter can still take it:
   narrowed as it is, it would wrap round and come out as a click. */
static inline int32_t Narrow(int64_t v)
{
    const int32_t most = 1 << 30;

    return v > most ? most : v < -most ? -most : (int32_t) v;
}

/* Shape the mix for the buzzer and bring it down to 16-bit. */
static void mix_finish(const int32_t *acc, int16_t *out)
{
    unsigned int busy = 0, limited = 0;
    int i;

    for (i = 0; i < PERIOD_FRAMES; i++)
    {
        int32_t y = acc[i];

        if (bq_hpf.on)
            y = bq_run(&bq_hpf, y);
        if (bq_boost.on)
            y = bq_run(&bq_boost, y);

        if (agc_max > 0)
        {
            /* Peak follower: fast attack, release over 2048 samples
               (about 130 ms at 16 kHz) */
            static int32_t env;
            static int32_t agc_q8 = 256;
            int32_t mag = y < 0 ? -y : y;
            int32_t want;

            if (mag > env) env += (mag - env + 3) >> 2;
            else env -= env >> 11;

            if (env > AGC_FLOOR)
            {
                want = (AGC_TARGET << 8) / env;
                if (want > agc_max << 8) want = agc_max << 8;
                if (want < 256) want = 256;
                if (want < agc_q8) agc_q8 = want;           /* duck at once */
                else agc_q8 += (want - agc_q8 + 511) >> 9;  /* recover slowly */
            }
            y = Narrow(((int64_t) y * agc_q8) >> 8);
        }

        y = Narrow((int64_t) y * gain_pct / 100);

        /* Soft knee above ~70% of full scale, hard limit at full scale */
        if (y > 23000)
        {
            y = 23000 + (y - 23000) / 4;
            if (y > 32767) y = 32767;
            limited++;
        }
        else if (y < -23000)
        {
            y = -23000 + (y + 23000) / 4;
            if (y < -32767) y = -32767;
            limited++;
        }
        busy += y != 0;

        out[i] = (int16_t) y;
    }
    stat_out_frames += busy;
    stat_out_limited += limited;
}

/* ---- effects ------------------------------------------------------------- */

/* PolyBLEP residual for a unit step at phase 0, scaled by a. Rounds off the
   edge over one sample so a square's harmonics above Nyquist don't fold
   back as inharmonic "crunch". t = phase since the edge, dt = phase step. */
static inline int32_t PulseBlep(uint32_t t, uint32_t dt, int32_t a)
{
    int32_t x, r;

    if (t < dt)
    {
        x = (int32_t) (((t >> 10) << 10) / (dt >> 10));         /* Q10, 0..1 */
        r = 2 * x - ((x * x) >> 10) - 1024;
    }
    else if (t > (uint32_t) (0u - dt))
    {
        x = -(int32_t) ((((0u - t) >> 10) << 10) / (dt >> 10)); /* Q10, -1..0 */
        r = ((x * x) >> 10) + 2 * x + 1024;
    }
    else
    {
        return 0;
    }
    return (a * r) >> 10;
}

static inline int32_t Clip(int32_t y)
{
    return y > SAT_LIMIT ? SAT_LIMIT : y < -SAT_LIMIT ? -SAT_LIMIT : y;
}

/* Mix one period of effects into acc, which it clears first. Returns false
   when every channel is idle. Called with mix_lock held. */
static boolean mix_effects(int32_t *acc)
{
    static int32_t beep[PERIOD_FRAMES];
    boolean active = false, beeping = false;
    int c, i;

    memset(acc, 0, PERIOD_FRAMES * sizeof(*acc));

    for (c = 0; c < MIX_CHANNELS; c++)
    {
        mix_channel_t *ch = &channels[c];
        const pager_sfx_t *sfx = ch->sfx;

        if (sfx == NULL)
            continue;

        active = true;

        if (ch->pcm)
        {
            /* The position counts from ch->base, which moves up after
               every period: 16 bits of whole samples on their own would
               wrap after 65536 of them (six seconds), and a longer sound
               from a PWAD would loop there for ever. */
            const uint8_t *src = sfx->samples + ch->base;
            uint32_t pos = ch->pos, step = ch->step;
            uint32_t end = sfx->length > ch->base ? sfx->length - ch->base : 0;
            int vol = ch->vol;

            for (i = 0; i < PERIOD_FRAMES; i++)
            {
                uint32_t idx = pos >> 16;
                int s0, s1, frac;
                if (idx + 1 >= end)
                {
                    ch->pcm = false;        /* finished */
                    break;
                }
                /* Linear interpolation: the source is 11025 Hz, we are not */
                s0 = (int) src[idx] - 128;
                s1 = (int) src[idx + 1] - 128;
                frac = (pos >> 8) & 0xff;
                /* (-128..127) * (0..127): one channel peaks near half scale */
                acc[i] += (s0 * 256 + (s1 - s0) * frac) * vol >> 8;
                pos += step;
            }
            ch->base += pos >> 16;
            if (ch->base > sfx->length)
                ch->base = sfx->length;
            ch->pos = pos & 0xffff;
        }

        if (ch->beep)
        {
            uint32_t tpos = ch->tone_pos, tstep = ch->tone_step;
            uint32_t phase = ch->phase;
            int32_t a = PC_PEAK * ch->vol / 127 * pc_gain_pct / 100;

            if (!beeping)
            {
                memset(beep, 0, sizeof(beep));
                beeping = true;
            }
            for (i = 0; i < PERIOD_FRAMES; i++)
            {
                uint32_t tone = tpos >> 16;
                uint32_t inc;
                if (tone >= sfx->ntones)
                {
                    ch->beep = false;
                    break;
                }
                inc = pc_tone_inc[sfx->tones[tone] & 127];
                if (inc != 0)               /* tone 0 is a rest */
                {
                    int32_t o = phase < 0x80000000u ? a : -a;
                    o += PulseBlep(phase, inc, a);
                    o -= PulseBlep(phase - 0x80000000u, inc, a);
                    beep[i] += o;
                    phase += inc;
                }
                tpos += tstep;
            }
            ch->tone_pos = tpos;
            ch->phase = phase;
        }

        if (!ch->pcm && !ch->beep)
            ch->sfx = NULL;
    }

    /* The digital effects, into the clipper. A gunshot is one spike and a
       quiet tail; squashing the spike is what makes it loud, and it turns
       low thumps into harmonics the buzzer can reproduce. */
    switch (fx_mode)
    {
        case FX_SAT:
            if (active && drive_pct != 100)
            {
                for (i = 0; i < PERIOD_FRAMES; i++)
                    acc[i] = Clip(acc[i] * drive_pct / 100);
            }
            break;

        case FX_SPLIT:
            /* Lows and highs each into a clipper of their own: the lows
               still become harmonics, but they no longer hold the output
               against the rail while the highs try to play. (Runs when idle
               as well, so the filters settle.) */
            for (i = 0; i < PERIOD_FRAMES; i++)
            {
                int32_t lo = bq_run(&bq_split_lo, acc[i]);
                int32_t hi = bq_run(&bq_split_hi, acc[i]);
                lo = Clip((int32_t) ((int64_t) lo * drive_pct / 100));
                hi = Clip((int32_t) ((int64_t) hi * drive_pct / 100));
                acc[i] = hi + lo * low_pct / 100;
            }
            break;

        default:                            /* FX_CLEAN: level only */
            if (active && drive_pct != 100)
            {
                for (i = 0; i < PERIOD_FRAMES; i++)
                    acc[i] = (int32_t) ((int64_t) acc[i] * drive_pct / 100);
            }
            break;
    }

    /* PC speaker tones are square already */
    if (beeping)
    {
        for (i = 0; i < PERIOD_FRAMES; i++)
            acc[i] += beep[i];
    }
    return active;
}

/* ---- music ----------------------------------------------------------------- */

static int mus_synth = SYNTH_PULSE;
static boolean music_ready;         /* the music module's Init succeeded */
static int mus_drive_pct = 100;
static int mus_duck_pct = 100;
static int mus_os = 1;
static int preroll_ms = 32;         /* -sndpreroll */

/* The setups of the "Pager extras" page (I_PagerSound_SetMusic, modes 1
   to 3; 0 is no music), with the music stepping back to a quarter while
   effects sound. They are the three that held up when the setups there
   were (seven of them, and more behind options) were compared by ear on
   the buzzer, round against round. The first is the one a first start
   plays: OPL, with the chip at twice the output rate, its bass filtered
   out ahead of the clipper, and its percussion played by the mixer's soft
   noise kit in place of the chip's own. An option given on the command
   line stays as given, in any of them. */
typedef struct {
    int synth, transpose, drive_pct, hpf_hz, nvoices, drums, duck_pct;
    int os, opl_drums;
} mus_setup_t;

static const mus_setup_t mus_setups[PAGER_MUSIC_MODES - 1] = {
    { SYNTH_OPL,    0, 600, 1000, 0, 0, 25, 2, 2 },   /* OPL */
    { SYNTH_PULSE, 24, 100,    0, 2, 0, 25, 1, 0 },   /* two square-wave voices */
    { SYNTH_PULSE, 24, 100,    0, 2, 2, 25, 1, 0 },   /* two, and soft drums */
};

static int mus_mode = -1;           /* as last asked for; -1: never, and the
                                       music is what the options say */
static boolean mus_off;             /* mode 0: no song is started */
static boolean opl_ready;           /* the OPL player is up (it stays up) */
static boolean mus_synth_up;        /* the synth that is to play is set up */

#define MUS_SAT 24000               /* ceiling of the music's own clipper */

/* ---- music: MUS sequencer + pulse-wave synth ----------------------------- */

#define MUS_VOICES   8              /* upper bound; -musvoices picks */
#define MUS_SLOTS    (MUS_VOICES + 1)   /* and one for the drum kits 2 to 4 */
#define MUS_DRUM_SLOT MUS_VOICES
#define MUS_TICKRATE 140            /* MUS delays are in 1/140 s */
#define MUS_PEAK     28000          /* one full-velocity voice, in mix units:
                                       ~10000 at the default music volume */
#define MUS_PERC     15             /* percussion channel */

/* A MIDI file for the pulse voices: a reader for each of its tracks, which
   read the file where it lies, in the song's copy of the lump. */
typedef struct {
    const uint8_t *start, *end;     /* its events */
    const uint8_t *ptr;
    uint32_t wait;                  /* ticks until its next event */
    uint8_t status;                 /* running status */
    boolean done;
} midi_track_t;

typedef struct {
    int ntracks;
    uint32_t division;              /* ticks to the quarter note */
    midi_track_t tracks[];
} midi_score_t;

/* A song as the game registered it: a copy of its lump, MUS or MIDI. */
typedef struct {
    int len;
    void *opl;                      /* the OPL player's reading of it, while
                                       it plays there */
    midi_score_t *midi;             /* the tracks of a MIDI file, for the
                                       pulse voices; NULL for a MUS score */
    uint8_t data[];
} mus_song_t;

typedef struct {
    boolean on, releasing;
    uint8_t chan, note, vel;
    uint32_t phase, inc;            /* 32-bit phase accumulator */
    int32_t env;                    /* Q16 envelope */
    uint32_t age;
    /* a drum: what is left of it in samples; noise, a new value every
       noise_hold samples */
    int noise_left, noise_hold, noise_cnt, noise_cur;
    /* a drum of the kits 2 to 4 (drum_total is 0 otherwise): its length,
       its level in percent, what it is, and for a tone (noise_hold 0) how
       its pitch falls */
    int drum_total, drum_level, drum_kind;
    /* samples to wait before it starts (a drum the OPL player asked for
       in the middle of a period) */
    int delay;
    int32_t inc_step;
} mus_voice_t;

static mus_voice_t mus_voices[MUS_SLOTS];
static mus_song_t *mus_song;        /* the song that is on: the last one the
                                       game started and has not stopped,
                                       whether or not anything plays it */
static const uint8_t *mus_ptr, *mus_start, *mus_end;
static boolean mus_playing, mus_looping, mus_paused, mus_progress;
static int mus_volume = 64;         /* 0..127 from the game */
static int mus_gain_pct = 100;
static int mus_transpose = 24;
static boolean mus_transpose_set, mus_drive_set;
static int mus_nvoices = 2;         /* ear-tested: 2 beats 4 on the buzzer */
static int mus_duty_pct = 50;
static int opl_drums = 0;           /* -opldrums: a kit for the OPL synth */
static int mus_drums = 0;           /* 0 none (ear-tested: cleaner without),
                                       1 bursts of noise that take a voice,
                                       2 to 4 the kits of mus_kits */
static uint32_t mus_duty;           /* pulse width as a phase */

/* After transposing, fold notes into the range the buzzer handles:
   E3 (165 Hz, harmonics still reach the resonance) .. E7 (2637 Hz). */
#define MUS_NOTE_LO 52
#define MUS_NOTE_HI 100
static uint64_t mus_delay_fp;       /* 16.16 output frames until next event */
static uint32_t mus_tick_fp;        /* 16.16 output frames per MUS tick */
static uint32_t mus_age;
static uint32_t mus_lfsr = 0xACE1u;
static uint8_t mus_chan_vol[16], mus_chan_vel[16];
static int16_t mus_chan_bend[16];   /* 64 per semitone; -128..127 from a MUS
                                       score, a MIDI file can ask for more */
static uint32_t mus_note_inc[128];
static double mus_bend_mul[256];    /* frequency ratio for each bend, from -128 */

static uint32_t MusVoiceInc(const mus_voice_t *v)
{
    int note = v->note + mus_transpose;
    int bend = mus_chan_bend[v->chan];
    uint32_t inc;

    /* Further than the table goes (a MIDI file that set a bend range of
       its own): the whole semitones go into the note */
    if (bend < -128 || bend > 127)
    {
        int semis = bend >= 0 ? bend / 64 : -((63 - bend) / 64);
        note += semis;
        bend -= semis * 64;
    }

    while (note < MUS_NOTE_LO) note += 12;
    while (note > MUS_NOTE_HI) note -= 12;
    inc = mus_note_inc[note];
    if (bend != 0)
        inc = (uint32_t) (inc * mus_bend_mul[bend + 128]);
    return inc;
}

static void MusAllOff(void)
{
    memset(mus_voices, 0, sizeof(mus_voices));
}

static void MusNoteOff(int ch, int note)
{
    int i;

    for (i = 0; i < MUS_SLOTS; i++)
    {
        mus_voice_t *v = &mus_voices[i];
        if (v->on && v->chan == ch && v->note == note && v->noise_left == 0)
            v->releasing = true;
    }
}

/* All of a channel's notes off (MUS system events 10 and 11, MIDI
   controllers 120 and 123). */
static void MusChannelOff(int ch)
{
    int i;

    for (i = 0; i < MUS_SLOTS; i++)
        if (mus_voices[i].chan == ch)
            mus_voices[i].releasing = true;
}

/* The pitch wheel of a channel, 64 to the semitone. */
static void MusBend(int ch, int bend)
{
    int i;

    mus_chan_bend[ch] = (int16_t) bend;
    for (i = 0; i < MUS_SLOTS; i++)
        if (mus_voices[i].on && mus_voices[i].chan == ch
         && mus_voices[i].noise_left == 0)
            mus_voices[i].inc = MusVoiceInc(&mus_voices[i]);
}

/* ---- music: drum kits ------------------------------------------------------ */

/* The kits 2 to 4 (-musdrums) play on a voice of their own, so that the
   drums take nothing from the melody and the melody nothing from them. One
   drum at a time: a new one cuts the last one off, unless that is a
   heavier one still sounding (a tick does not cut a kick short). Each
   fades over its length. Kit 1, the first there was, is in MusNoteOn. */

enum { DRUM_NONE, DRUM_TICK, DRUM_CYMBAL, DRUM_TOM, DRUM_SNARE, DRUM_KICK, DRUM_KINDS };

/* General MIDI's percussion, sorted into what a buzzer can tell apart */
static int DrumKind(int note)
{
    switch (note)
    {
        case 35: case 36:
            return DRUM_KICK;
        case 37: case 38: case 39: case 40:     /* side stick, snares, clap */
            return DRUM_SNARE;
        case 41: case 43: case 45: case 47: case 48: case 50:
            return DRUM_TOM;
        case 46: case 49: case 51: case 52: case 53: case 55: case 57: case 59:
            return DRUM_CYMBAL;                 /* open hi-hat, crashes, rides */
        default:
            return DRUM_TICK;                   /* closed hi-hat and the rest */
    }
}

typedef struct {
    uint8_t ms;                     /* how long; 0: not in this kit */
    uint8_t hold;                   /* noise: samples per value (more is
                                       duller); 0: a tone instead */
    uint8_t level;                  /* percent of a note's level */
    uint16_t hz0, hz1;              /* a tone: where it starts and ends */
} mus_drum_t;

static const mus_drum_t mus_kits[3][DRUM_KINDS] = {
    {   /* 2, soft: noise that fades, its hi-hats short and quiet */
        [DRUM_TICK] = { 12, 1, 30 }, [DRUM_CYMBAL] = { 45, 1, 30 }, [DRUM_TOM] = { 50, 4, 80 },
        [DRUM_SNARE] = { 60, 2, 85 }, [DRUM_KICK] = { 40, 6, 100 },
    },
    {   /* 3, blips: kick and toms are tones that fall, the rest noise */
        [DRUM_TICK] = { 8, 1, 25 }, [DRUM_CYMBAL] = { 30, 1, 25 }, [DRUM_TOM] = { 60, 0, 65, 1000, 550 },
        [DRUM_SNARE] = { 45, 2, 85 }, [DRUM_KICK] = { 45, 0, 100, 1400, 350 },
    },
    {   /* 4, kick and snare: kit 2 without its hi-hats and cymbals */
        [DRUM_TOM] = { 50, 4, 80 }, [DRUM_SNARE] = { 60, 2, 85 }, [DRUM_KICK] = { 40, 6, 100 },
    },
};

/* A drum of kit `kit`, to start `delay` samples from now. */
static void MusDrum(int kit, int note, int vel, int delay)
{
    mus_voice_t *v = &mus_voices[MUS_DRUM_SLOT];
    int kind = DrumKind(note);
    const mus_drum_t *d = &mus_kits[kit - 2][kind];

    if (d->ms == 0)
        return;
    if (v->on && v->noise_left > 0 && v->drum_kind > kind)
        return;

    memset(v, 0, sizeof(*v));
    v->delay = delay;
    v->on = true;
    v->chan = MUS_PERC;
    v->note = note;
    v->vel = vel;
    v->env = 65536;
    v->drum_kind = kind;
    v->drum_level = d->level;
    v->noise_hold = d->hold;
    v->noise_left = v->drum_total = (int) (out_rate * d->ms / 1000);
    if (v->drum_total == 0)
    {
        v->on = false;
        return;
    }

    if (d->hold == 0)
    {
        uint32_t hz0 = d->hz0, hz1 = d->hz1;
        uint32_t inc0, inc1;

        /* the toms of a kit, from the floor tom up */
        if (kind == DRUM_TOM)
        {
            int step = note <= 41 ? 0 : note <= 43 ? 1 : note <= 45 ? 2
                     : note <= 47 ? 3 : note <= 48 ? 4 : 5;
            hz0 += hz0 * step / 5;
            hz1 += hz1 * step / 5;
        }
        inc0 = (uint32_t) (((uint64_t) hz0 << 32) / out_rate);
        inc1 = (uint32_t) (((uint64_t) hz1 << 32) / out_rate);
        v->inc = inc0;
        v->inc_step = (int32_t) (((int64_t) inc1 - (int64_t) inc0) / v->drum_total);
    }
}

static void MusNoteOn(int ch, int note, int vel)
{
    mus_voice_t *v = NULL;
    int i;

    if (vel == 0)
    {
        MusNoteOff(ch, note);
        return;
    }

    if (ch == MUS_PERC)
    {
        if (!mus_drums)
            return;
        if (mus_drums > 1)
        {
            MusDrum(mus_drums, note, vel, 0);
            return;
        }
    }

    /* A free voice, else the oldest one (prefer one already releasing) */
    for (i = 0; i < mus_nvoices; i++)
    {
        mus_voice_t *c = &mus_voices[i];
        if (!c->on) { v = c; break; }
        if (v == NULL
         || (c->releasing && !v->releasing)
         || (c->releasing == v->releasing && c->age < v->age))
            v = c;
    }

    /* mus_nvoices is always at least 1, but the compiler cannot know that */
    if (v == NULL)
        return;

    memset(v, 0, sizeof(*v));
    v->on = true;
    v->chan = ch;
    v->note = note;
    v->vel = vel;
    v->env = 65536;
    v->age = ++mus_age;

    if (ch == MUS_PERC)
    {
        /* Drums: a burst of noise. Kicks are short and "low" (held noise),
           snares longer and bright, everything else a tick. */
        int ms, hold;
        if (note == 35 || note == 36)      { ms = 45; hold = 6; }
        else if (note == 38 || note == 40) { ms = 70; hold = 1; }
        else if (note >= 41 && note <= 50 && (note & 1)) { ms = 60; hold = 4; } /* toms */
        else                               { ms = 22; hold = 1; }
        v->noise_left = (int) (out_rate * ms / 1000);
        v->noise_hold = hold;
    }
    else
    {
        v->inc = MusVoiceInc(v);
    }
}

/* Process one group of MUS events (up to and including its delay). */
static void MusRunEvents(void)
{
    for (;;)
    {
        const uint8_t *p = mus_ptr;
        int desc, type, ch, b;

        if (p + 4 > mus_end)
            goto score_end;

        desc = *p++;
        type = (desc >> 4) & 7;
        ch = desc & 15;

        switch (type)
        {
            case 0:                             /* release note */
                MusNoteOff(ch, *p++ & 127);
                break;
            case 1:                             /* play note */
                b = *p++;
                if (b & 0x80)
                    mus_chan_vel[ch] = *p++ & 127;
                MusNoteOn(ch, b & 127, mus_chan_vel[ch]);
                break;
            case 2:                             /* pitch wheel */
                MusBend(ch, (int) *p++ - 128);
                break;
            case 3:                             /* system event */
                b = *p++;
                if (b == 10 || b == 11)         /* all sounds / notes off */
                    MusChannelOff(ch);
                break;
            case 4:                             /* controller */
                b = *p++;
                if (b == 3)
                    mus_chan_vol[ch] = *p > 127 ? 127 : *p;
                p++;
                break;
            case 5:                             /* end of measure */
                break;
            case 6:                             /* score end */
                goto score_end;
            default:
                p++;
                break;
        }

        mus_ptr = p;

        if (desc & 0x80)
        {
            uint32_t delay = 0;
            while (mus_ptr < mus_end)
            {
                b = *mus_ptr++;
                delay = delay * 128 + (b & 127);
                if (!(b & 0x80))
                    break;
            }
            mus_delay_fp += (uint64_t) delay * mus_tick_fp;
            if (delay > 0)
                mus_progress = true;
            return;
        }
        continue;

score_end:
        /* Loop, unless the score never advanced time (would spin forever) */
        if (mus_looping && mus_progress)
        {
            mus_ptr = mus_start;
            mus_progress = false;
            continue;
        }
        mus_playing = false;
        return;
    }
}

/* ---- music: MIDI files on the pulse voices -------------------------------- */

/* PWADs bring their music as standard MIDI files (SIGIL does). The track
   that is due next plays its event; the notes go to the same voices as
   those of a MUS score. Everything is checked against the end of its
   track: a file can say anything, and what cannot be read ends the track.

   Time is in ticks, so many to the quarter note (the file's division), and
   the tempo, in microseconds to the quarter note, can change on the way.
   MIDI has its drums on channel 9; here that is MUS_PERC, and the two
   change places. */

#define MIDI_MAX_TRACKS 64
#define MIDI_TEMPO      500000      /* until the file says otherwise */

static midi_score_t *midi_score;    /* the MIDI file that plays; NULL while
                                       it is a MUS score */
static uint64_t midi_tick_fp;       /* 16.16 output frames per tick */
static uint64_t midi_played_fp;     /* 16.16 frames since the file's start */
static uint8_t midi_vol[16], midi_expr[16];     /* controllers 7 and 11 */
static uint8_t midi_rpn_hi[16], midi_rpn_lo[16];
static uint8_t midi_bend_range[16]; /* semitones either way */

static uint32_t Be32(const uint8_t *p)
{
    return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3];
}

/* The tracks of a MIDI file, or NULL for anything else, and for a file
   that counts its time in frames of film. A file cut short plays as far
   as it goes. */
static midi_score_t *MidiScan(const uint8_t *data, int len)
{
    midi_score_t *score = NULL;
    uint32_t hdr, format, division;
    int pass, pos, n = 0;

    if (len < 14 || memcmp(data, "MThd", 4) != 0)
        return NULL;

    hdr = Be32(data + 4);
    format = (uint32_t) data[8] << 8 | data[9];
    division = (uint32_t) data[12] << 8 | data[13];
    if (hdr < 6 || hdr > (uint32_t) len - 8 || format > 2
     || division == 0 || (division & 0x8000) != 0)
        return NULL;

    /* count the tracks, then note where they are */
    for (pass = 0; pass < 2; pass++)
    {
        n = 0;
        for (pos = 8 + (int) hdr; len - pos >= 8 && n < MIDI_MAX_TRACKS; )
        {
            uint32_t size = Be32(data + pos + 4);

            if (size > (uint32_t) (len - pos - 8))
                size = (uint32_t) (len - pos - 8);
            if (memcmp(data + pos, "MTrk", 4) == 0)
            {
                if (score != NULL)
                {
                    score->tracks[n].start = data + pos + 8;
                    score->tracks[n].end = data + pos + 8 + size;
                }
                n++;
                if (format == 2)                /* songs of their own: the first */
                    break;
            }
            pos += 8 + (int) size;
        }

        if (n == 0)
            return NULL;
        if (score == NULL)
        {
            score = calloc(1, sizeof(*score) + n * sizeof(score->tracks[0]));
            if (score == NULL)
                return NULL;
        }
    }

    score->ntracks = n;
    score->division = division;
    return score;
}

static void MidiSetTempo(uint32_t us)
{
    midi_tick_fp = (uint64_t) us * out_rate * 65536
                 / ((uint64_t) midi_score->division * 1000000);
    /* a tick of seconds is no music, and waits must not overflow */
    if (midi_tick_fp > 0xFFFFFFFFu)
        midi_tick_fp = 0xFFFFFFFFu;
}

/* A number of variable length: seven bits to the byte, four bytes at most. */
static uint32_t MidiNumber(midi_track_t *t)
{
    uint32_t v = 0;
    int i;

    for (i = 0; i < 4 && t->ptr < t->end; i++)
    {
        uint8_t b = *t->ptr++;

        v = v << 7 | (b & 127);
        if ((b & 0x80) == 0)
            return v;
    }
    t->done = true;
    return 0;
}

/* How long until the track's next event, if it has one. */
static void MidiNextWait(midi_track_t *t)
{
    if (t->ptr >= t->end)
        t->done = true;
    else
        t->wait = MidiNumber(t);
}

static void MidiRewind(void)
{
    int i;

    for (i = 0; i < midi_score->ntracks; i++)
    {
        midi_track_t *t = &midi_score->tracks[i];

        t->ptr = t->start;
        t->status = 0;
        t->wait = 0;
        t->done = false;
        MidiNextWait(t);
    }
    MidiSetTempo(MIDI_TEMPO);
    midi_played_fp = 0;
}

static void MidiController(int ch, int ctl, int value)
{
    switch (ctl)
    {
        case 7:                                 /* volume */
        case 11:                                /* expression: volume again */
            if (ctl == 7)
                midi_vol[ch] = (uint8_t) value;
            else
                midi_expr[ch] = (uint8_t) value;
            mus_chan_vol[ch] = (uint8_t) (midi_vol[ch] * midi_expr[ch] / 127);
            break;
        case 101:                               /* which parameter data entry */
            midi_rpn_hi[ch] = (uint8_t) value;  /* (6) sets: 0, 0 is how far */
            break;                              /* the pitch wheel bends */
        case 100:
            midi_rpn_lo[ch] = (uint8_t) value;
            break;
        case 98:                                /* a parameter of the maker's */
        case 99:                                /* own: data entry is not ours */
            midi_rpn_hi[ch] = midi_rpn_lo[ch] = 127;
            break;
        case 6:
            if (midi_rpn_hi[ch] == 0 && midi_rpn_lo[ch] == 0)
                midi_bend_range[ch] = (uint8_t) (value > 24 ? 24 : value);
            break;
        case 120:                               /* all sound off */
        case 123:                               /* all notes off */
            MusChannelOff(ch);
            break;
        case 121:                               /* reset the controllers */
            midi_expr[ch] = 127;
            midi_rpn_hi[ch] = midi_rpn_lo[ch] = 127;
            mus_chan_vol[ch] = midi_vol[ch];
            MusBend(ch, 0);
            break;
        default:
            break;
    }
}

/* Play the event a track is at, and see how long until its next. */
static void MidiEvent(midi_track_t *t)
{
    int status, ch, a, b, n;

    if (t->ptr >= t->end)
    {
        t->done = true;
        return;
    }

    /* A status byte, or the last one again (of the channel events: the
       others do not count for that) */
    status = *t->ptr;
    if (status & 0x80)
    {
        t->ptr++;
        if (status < 0xF0)
            t->status = (uint8_t) status;
    }
    else
    {
        status = t->status;
    }

    if (status == 0xFF || status == 0xF0 || status == 0xF7)
    {
        /* Meta event (a type first) or system exclusive: a length and
           that many bytes */
        int type = -1;
        uint32_t size;

        if (status == 0xFF)
        {
            if (t->ptr >= t->end)
            {
                t->done = true;
                return;
            }
            type = *t->ptr++;
        }
        size = MidiNumber(t);
        if (t->done || size > (uint32_t) (t->end - t->ptr) || type == 0x2F)
        {
            t->done = true;                     /* 0x2F: the end of the track */
            return;
        }
        if (type == 0x51 && size >= 3)          /* tempo */
        {
            uint32_t us = (uint32_t) t->ptr[0] << 16 | (uint32_t) t->ptr[1] << 8 | t->ptr[2];

            if (us != 0)
                MidiSetTempo(us);
        }
        t->ptr += size;
    }
    else if (status < 0x80 || status >= 0xF0)
    {
        t->done = true;                         /* nothing a file should hold */
        return;
    }
    else
    {
        n = (status & 0xE0) == 0xC0 ? 1 : 2;    /* program, channel pressure: 1 */
        if (t->end - t->ptr < n)
        {
            t->done = true;
            return;
        }
        a = t->ptr[0] & 127;
        b = n == 2 ? t->ptr[1] & 127 : 0;
        t->ptr += n;

        ch = status & 15;
        ch = ch == 9 ? MUS_PERC : ch == MUS_PERC ? 9 : ch;

        switch (status & 0xF0)
        {
            case 0x80:
                MusNoteOff(ch, a);
                break;
            case 0x90:
                MusNoteOn(ch, a, b);            /* at velocity 0, a release */
                break;
            case 0xB0:
                MidiController(ch, a, b);
                break;
            case 0xE0:                          /* 14 bits, 8192 is the middle */
                MusBend(ch, ((b << 7 | a) - 8192) * midi_bend_range[ch] / 128);
                break;
            default:                            /* aftertouch, program, pressure */
                break;
        }
    }

    MidiNextWait(t);
}

/* Play what is due, and let the time to the next event pass. */
static void MidiRunEvents(void)
{
    for (;;)
    {
        uint32_t wait = 0xFFFFFFFFu;
        boolean any = false;
        int i;

        for (i = 0; i < midi_score->ntracks; i++)
        {
            midi_track_t *t = &midi_score->tracks[i];

            while (!t->done && t->wait == 0)
                MidiEvent(t);
            if (!t->done)
            {
                any = true;
                if (t->wait < wait)
                    wait = t->wait;
            }
        }

        if (any)
        {
            uint64_t delay = (uint64_t) wait * midi_tick_fp;

            for (i = 0; i < midi_score->ntracks; i++)
                if (!midi_score->tracks[i].done)
                    midi_score->tracks[i].wait -= wait;
            mus_delay_fp += delay;
            if (midi_played_fp < (uint64_t) 1 << 60)
                midi_played_fp += delay;
            return;
        }

        /* Every track is at its end. Again from the start, unless the
           file lasts no time to speak of: looping that would keep the
           mixer here for good */
        if (mus_looping && midi_played_fp >= ((uint64_t) out_rate << 16) / 10)
        {
            MidiRewind();
            continue;
        }
        mus_playing = false;
        return;
    }
}

/* A drum of the kits 2 to 4: noise or a falling tone, fading to nothing
   over its length. */
static void MusRenderDrum(mus_voice_t *v, int32_t *acc, int n, int32_t a)
{
    int i;

    a = a * v->drum_level / 100;

    if (v->noise_hold > 0)
    {
        for (i = 0; i < n && v->noise_left > 0; i++, v->noise_left--)
        {
            int32_t amp = a * v->noise_left / v->drum_total;

            if (v->noise_cnt-- <= 0)
            {
                mus_lfsr = (mus_lfsr >> 1) ^ (-(mus_lfsr & 1u) & 0xB400u);
                v->noise_cur = (mus_lfsr & 1) ? 1 : -1;
                v->noise_cnt = v->noise_hold - 1;
            }
            acc[i] += v->noise_cur * amp;
        }
    }
    else
    {
        uint32_t phase = v->phase, inc = v->inc;

        for (i = 0; i < n && v->noise_left > 0; i++, v->noise_left--)
        {
            int32_t amp = a * v->noise_left / v->drum_total;
            int32_t o = phase < 0x80000000u ? amp : -amp;

            o += PulseBlep(phase, inc, amp);
            o -= PulseBlep(phase - 0x80000000u, inc, amp);
            acc[i] += o;
            phase += inc;
            inc += (uint32_t) v->inc_step;
        }
        v->phase = phase;
        v->inc = inc;
    }
}

static void MusRenderVoices(int32_t *acc, int n)
{
    int vi, i;

    for (vi = 0; vi < MUS_SLOTS; vi++)
    {
        mus_voice_t *v = &mus_voices[vi];
        int32_t a;

        if (!v->on)
            continue;

        a = MUS_PEAK * v->vel / 127 * mus_chan_vol[v->chan] / 127;
        a = a * mus_volume / 127 * mus_gain_pct / 100;
        a = (int32_t) (((int64_t) a * v->env) >> 16);

        if (v->noise_left > 0 && v->drum_total > 0)
        {
            MusRenderDrum(v, acc, n, a);
            if (v->noise_left == 0)
                v->on = false;
        }
        else if (v->noise_left > 0)
        {
            /* kit 1: a burst of noise at the level of a note */
            for (i = 0; i < n && v->noise_left > 0; i++, v->noise_left--)
            {
                if (v->noise_cnt-- <= 0)
                {
                    mus_lfsr = (mus_lfsr >> 1) ^ (-(mus_lfsr & 1u) & 0xB400u);
                    v->noise_cur = (mus_lfsr & 1) ? a : -a;
                    v->noise_cnt = v->noise_hold - 1;
                }
                acc[i] += v->noise_cur;
            }
            if (v->noise_left == 0)
                v->on = false;
        }
        else
        {
            /* Band-limited pulse */
            uint32_t phase = v->phase, inc = v->inc, duty = mus_duty;
            if (inc < (1u << 12))
                inc = 1u << 12;
            for (i = 0; i < n; i++)
            {
                int32_t o = phase < duty ? a : -a;
                o += PulseBlep(phase, inc, a);
                o -= PulseBlep(phase - duty, inc, a);
                acc[i] += o;
                phase += inc;
            }
            v->phase = phase;
        }
    }
}

/* Render one period of the pulse synth into buf (added to what is there).
   Returns true while a song is playing. Called with mix_lock held. */
static boolean pulse_render(int32_t *buf)
{
    int done = 0, i;

    if (!mus_playing || mus_paused)
        return false;

    while (done < PERIOD_FRAMES)
    {
        int n;

        while (mus_playing && mus_delay_fp < 0x10000)
        {
            if (midi_score != NULL)
                MidiRunEvents();
            else
                MusRunEvents();
        }
        if (!mus_playing)
            break;

        n = PERIOD_FRAMES - done;
        if ((mus_delay_fp >> 16) < (uint64_t) n)
            n = (int) (mus_delay_fp >> 16);
        MusRenderVoices(buf + done, n);
        mus_delay_fp -= (uint64_t) n << 16;
        done += n;
    }

    /* Envelopes, once per period: decay to a sustain level like a plucked
       or struck note, quick fade on release. */
    for (i = 0; i < MUS_SLOTS; i++)
    {
        mus_voice_t *v = &mus_voices[i];
        if (!v->on || v->noise_left > 0)
            continue;
        if (v->releasing)
        {
            v->env -= v->env >> 1;
            if (v->env < 1500)
                v->on = false;
        }
        else
        {
            v->env -= (v->env - 36000) >> 4;
        }
    }

    if (!mus_playing)
        MusAllOff();
    return mus_playing;
}

/* ---- music: OPL ------------------------------------------------------------ */

/* The player and the chip live in i_oplmusic.c and opl_pager.c. */
extern music_module_t music_opl_module;
extern int opl_transpose;

/* Chip output to mix units. x4 puts a loud passage just under full scale.
   Its peaks are, but on average that is still some 9 dB quieter than the
   pulse synth, whose square waves sit at full level all the time, which is
   why the OPL synth's default -musdrive is 300. */
#define OPL_LEVEL_Q8      1024
#define OPL_QUIET_PERIODS 250       /* 2 s of nothing: the song has ended */

static int opl_quiet;               /* periods of silence with nothing queued */

/* As pulse_render. A song that has played out (the title music does not
   loop) stops counting as audible, so it does not hold the stream open. */
static boolean opl_render(int32_t *buf)
{
    int32_t peak;

    if (!mus_playing || mus_paused)
        return false;

    peak = OPL_Pager_Render(buf, PERIOD_FRAMES, OPL_LEVEL_Q8);
    if (peak > 0 || OPL_Pager_Busy())
        opl_quiet = 0;
    else if (opl_quiet < OPL_QUIET_PERIODS)
        opl_quiet++;

    return opl_quiet < OPL_QUIET_PERIODS;
}

/* -opldrums: a note of the percussion channel that the OPL player hands
   over (I_PagerSound_OplDrum, from one of its callbacks, which run inside
   OPL_Pager_Render and so with mix_lock held), and the drum it starts,
   added to a period of the chip's music after that has been through its
   clipper. The chip's percussion goes through its high-pass and its
   clipper with everything else; the kit's does not. */
int I_PagerSound_OplDrum(int key, int vel, int chan_vol)
{
    if (opl_drums < 2 || mus_synth != SYNTH_OPL)
        return 0;

    mus_chan_vol[MUS_PERC] = (uint8_t) (chan_vol < 0 ? 0 : chan_vol > 127 ? 127 : chan_vol);
    MusDrum(opl_drums, key, vel < 0 ? 0 : vel > 127 ? 127 : vel, OPL_Pager_Offset());
    return 1;
}

static void opl_kit_drum(int32_t *mus)
{
    mus_voice_t *v = &mus_voices[MUS_DRUM_SLOT];

    if (v->on && v->noise_left > 0 && v->drum_total > 0)
    {
        int skip = v->delay < PERIOD_FRAMES ? v->delay : PERIOD_FRAMES;

        /* the music's volume comes after this, in music_mix */
        v->delay -= skip;
        if (skip < PERIOD_FRAMES)
            MusRenderDrum(v, mus + skip, PERIOD_FRAMES - skip,
                          MUS_PEAK * v->vel / 127 * mus_chan_vol[MUS_PERC] / 127);
        if (v->noise_left == 0)
            v->on = false;
    }
}

/* ---- music into the mix ----------------------------------------------------- */

#define DUCK_THRESHOLD 1500         /* effects quieter than this don't duck */

static int32_t duck_q12 = 4096;     /* music gain, as the ducker left it */

/* Add one period of music to acc. fx_peak is the level of the effects
   already in there. Returns true while music is audible. Called with
   mix_lock held. */
static boolean music_mix(int32_t *acc, int32_t fx_peak)
{
    static int32_t mus[PERIOD_FRAMES];
    int32_t g0, g1, level;
    boolean active;
    int i;

    /* No song playing: none was started (the music setup "off" starts
       none), it has ended, or the game has paused it. Or the music is
       turned all the way down (the Options menu, or -musgain 0). Then
       music costs nothing: no synth is run and the song waits where it
       is, so the mixer can sleep and release the stream between effects. */
    if (!music_ready || !mus_playing || mus_paused
        || mus_volume == 0 || mus_gain_pct == 0)
    {
        duck_q12 = 4096;
        return false;
    }
    stat_mus_periods++;

    /* The pulse synth with nothing after it goes straight into the mix */
    if (mus_synth == SYNTH_PULSE && mus_drive_pct == 100 && mus_duck_pct >= 100
        && !bq_mus_hpf.on)
        return pulse_render(acc);

    memset(mus, 0, sizeof(mus));
    active = mus_synth == SYNTH_OPL ? opl_render(mus) : pulse_render(mus);
    if (!active)
    {
        duck_q12 = 4096;
        return false;
    }

    /* -mushpf: take out, before the clipper, the lows that the buzzer
       cannot play. They are most of the level of a song, so with them
       gone the part that can be heard gets much louder before anything
       clips. What is lost is the fuzz the clipper made of the bass. */
    if (bq_mus_hpf.on)
    {
        for (i = 0; i < PERIOD_FRAMES; i++)
            mus[i] = bq_run(&bq_mus_hpf, mus[i]);
    }

    /* A clipper for the music as well: FM bass is close to a sine, which
       the buzzer cannot play; clipped, its harmonics can be heard. */
    if (mus_drive_pct != 100)
    {
        unsigned int busy = 0, clipped = 0;

        for (i = 0; i < PERIOD_FRAMES; i++)
        {
            int32_t y = (int32_t) ((int64_t) mus[i] * mus_drive_pct / 100);
            busy += y != 0;
            if (y > MUS_SAT) { y = MUS_SAT; clipped++; }
            else if (y < -MUS_SAT) { y = -MUS_SAT; clipped++; }
            mus[i] = y;
        }
        stat_mus_frames += busy;
        stat_mus_clipped += clipped;
    }

    if (mus_synth == SYNTH_OPL && opl_drums)
        opl_kit_drum(mus);

    /* Ducking: step aside quickly when an effect starts, come back over a
       tenth of a second. The gain glides across the period. */
    g0 = g1 = duck_q12;
    if (mus_duck_pct < 100)
    {
        int32_t target = fx_peak > DUCK_THRESHOLD ? 4096 * mus_duck_pct / 100 : 4096;
        if (target < g0)
            g1 = g0 + (target - g0) / 2;
        else
            g1 = g0 + (target - g0 + 15) / 16;
        duck_q12 = g1;
    }

    /* -musgain and the game's music volume: the pulse synth has them in
       its voices already. For OPL they come here, after the clipper, so
       that they set how loud the music is and not how hard it clips (the
       chip itself always plays at full volume). */
    level = mus_synth == SYNTH_OPL ? mus_gain_pct * mus_volume / 127 : 100;

    if (g0 == 4096 && g1 == 4096 && level == 100)
    {
        for (i = 0; i < PERIOD_FRAMES; i++)
            acc[i] += mus[i];
    }
    else
    {
        g0 = g0 * level / 100;
        g1 = g1 * level / 100;
        for (i = 0; i < PERIOD_FRAMES; i++)
        {
            int32_t g = g0 + (g1 - g0) * i / PERIOD_FRAMES;
            acc[i] += (int32_t) (((int64_t) mus[i] * g) >> 12);
        }
    }
    return true;
}

/* ---- the mixer ---------------------------------------------------------------- */

/* One period of everything, before the output shaping. Returns false when
   nothing is audible. Called with mix_lock held. */
static boolean render_mix(int32_t *acc)
{
    boolean active = mix_effects(acc);
    int32_t fx_peak = 0;
    int i;

    if (active && mus_duck_pct < 100)
    {
        for (i = 0; i < PERIOD_FRAMES; i++)
        {
            int32_t mag = acc[i] < 0 ? -acc[i] : acc[i];
            if (mag > fx_peak)
                fx_peak = mag;
        }
    }

    active |= music_mix(acc, fx_peak);
    return active;
}

unsigned int I_PagerSound_Rate(void)
{
    return out_rate;
}

boolean I_PagerSound_Render(int16_t *out)
{
    static int32_t acc[PERIOD_FRAMES];
    boolean active;

    pthread_mutex_lock(&mix_lock);
    active = render_mix(acc);
    pthread_mutex_unlock(&mix_lock);
    mix_finish(acc, out);
    return active;
}

static void MixerCpuTime(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) == 0)
        stat_cpu_ms = (unsigned int) (ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static void *mix_thread_main(void *arg)
{
    static int32_t acc[PERIOD_FRAMES];
    static int16_t out[PERIOD_FRAMES];
    sigset_t all;
    static const int16_t silence[PERIOD_FRAMES];
    boolean streaming = false;
    int tail = 0;
    /* -sndpreroll in periods, rounded up */
    const int preroll = (int) ((preroll_ms * out_rate / 1000 + PERIOD_FRAMES - 1) / PERIOD_FRAMES);
    int k;

    (void) arg;

    /* Leave signal handling to the main thread */
    sigfillset(&all);
    pthread_sigmask(SIG_BLOCK, &all, NULL);

    for (;;)
    {
        boolean active;

        pthread_mutex_lock(&mix_lock);
        active = render_mix(acc);
        while (!active && tail == 0 && !mix_quit)
        {
            /* Nothing audible and the tail has been written: let the
               buffered audio play out, release the stream and sleep. */
            if (streaming)
            {
                pthread_mutex_unlock(&mix_lock);
                ioctl(pcm_fd, SNDRV_PCM_IOCTL_DRAIN);
                streaming = false;
                MixerCpuTime();
                WriteStats();
                pthread_mutex_lock(&mix_lock);
            }
            else
            {
                pthread_cond_wait(&mix_wake, &mix_lock);
            }
            active = render_mix(acc);
        }
        pthread_mutex_unlock(&mix_lock);

        if (mix_quit)
            break;

        if (active)
            tail = 2;                   /* periods of silence to settle the filter */
        else
            tail--;

        mix_finish(acc, out);

        if (!streaming)
        {
            if (ioctl(pcm_fd, SNDRV_PCM_IOCTL_PREPARE) < 0)
                break;
            streaming = true;
            stat_streams++;

            /* The driver fades a new stream in over 30 ms. Let that pass
               over silence, so that the sound which opened the stream
               keeps its attack. */
            for (k = 0; k < preroll; k++)
            {
                if (!pcm_write(silence, PERIOD_FRAMES))
                    break;
            }
        }
        if (!pcm_write(out, PERIOD_FRAMES))
        {
            fprintf(stderr, "I_PagerSound: write failed: %s\n", strerror(errno));
            break;
        }
        stat_periods++;
    }

    ioctl(pcm_fd, SNDRV_PCM_IOCTL_DROP);
    MixerCpuTime();
    return NULL;
}

/* ---- sound lump loading ------------------------------------------------- */

static void GetSfxLumpName(sfxinfo_t *sfx, const char *prefix, char *buf, size_t buf_len)
{
    /* Linked sfx lumps? Get the lump number for the sound linked to. */
    if (sfx->link != NULL)
        sfx = sfx->link;

    /* Doom adds a DS* prefix to sound lumps; Heretic and Hexen don't. */
    if (use_sfx_prefix)
        M_snprintf(buf, buf_len, "%s%s", prefix, sfx->name);
    else
        M_StringCopy(buf, sfx->name, buf_len);
}

/* A DMX digital sound: format 3, sample rate, sample count; then 16 pad
   bytes on each side of the samples. */
static void LoadDigital(pager_sfx_t *sfx, int lumpnum)
{
    unsigned int lumplen, rate, length;
    byte *data;

    if (lumpnum < 0)
        return;

    lumplen = W_LumpLength(lumpnum);
    data = W_CacheLumpNum(lumpnum, PU_STATIC);

    if (lumplen >= 8 && data[0] == 0x03 && data[1] == 0x00)
    {
        rate = (data[3] << 8) | data[2];
        length = ((unsigned int) data[7] << 24) | (data[6] << 16) | (data[5] << 8) | data[4];

        if (length <= lumplen - 8 && length > 48 && rate >= 4000 && rate <= 48000)
        {
            length -= 32;
            sfx->samples = malloc(length);
            if (sfx->samples != NULL)
            {
                memcpy(sfx->samples, data + 8 + 16, length);
                sfx->length = length;
                sfx->rate = rate;
            }
        }
    }

    W_ReleaseLumpNum(lumpnum);
}

/* A PC speaker sound: format 0, tone count, then the tones. */
static void LoadTones(pager_sfx_t *sfx, sfxinfo_t *sfxinfo)
{
    char name[9];
    unsigned int lumplen, count;
    int lumpnum;
    byte *data;

    if (!use_sfx_prefix)
        return;

    GetSfxLumpName(sfxinfo, "dp", name, sizeof(name));
    lumpnum = W_CheckNumForName(name);
    if (lumpnum < 0)
        return;

    lumplen = W_LumpLength(lumpnum);
    data = W_CacheLumpNum(lumpnum, PU_STATIC);

    if (lumplen > 4 && data[0] == 0x00 && data[1] == 0x00)
    {
        count = (data[3] << 8) | data[2];
        if (count > 0 && count <= lumplen - 4)
        {
            sfx->tones = malloc(count);
            if (sfx->tones != NULL)
            {
                memcpy(sfx->tones, data + 4, count);
                sfx->ntones = count;
            }
        }
    }

    W_ReleaseLumpNum(lumpnum);
}

/* DOOM never played these through the PC speaker, though the lumps are
   there (the list is Chocolate Doom's): monsters idling and in pain, the
   chainsaw ticking over. As beeps they would never stop. */
static boolean PcSpeakerSkips(sfxinfo_t *sfxinfo)
{
    static const char *const skipped[] = {
        "posact", "bgact", "dmact", "dmpain", "popain", "sawidl",
    };
    const char *name = sfxinfo->link != NULL ? sfxinfo->link->name : sfxinfo->name;
    unsigned int i;

    for (i = 0; i < arrlen(skipped); i++)
        if (!strcasecmp(name, skipped[i]))
            return true;
    return false;
}

/* Decode a sound into our own heap copy (not the zone: the mixer thread
   reads it, and the zone may move or purge cached lumps). */
static pager_sfx_t *LoadSfx(sfxinfo_t *sfxinfo)
{
    static pager_sfx_t invalid;         /* marks lumps we couldn't use */
    pager_sfx_t *sfx;

    if (sfxinfo->driver_data != NULL)
    {
        sfx = sfxinfo->driver_data;
        return sfx == &invalid ? NULL : sfx;
    }

    sfxinfo->driver_data = &invalid;

    sfx = calloc(1, sizeof(*sfx));
    if (sfx == NULL)
        return NULL;

    if (pc_mode != PC_OFF && !PcSpeakerSkips(sfxinfo))
        LoadTones(sfx, sfxinfo);

    /* With PC speaker effects only, a sound DOOM kept off the speaker stays
       silent; one a PWAD gave no PC speaker version plays digitally. */
    if (pc_mode != PC_ONLY
     || (sfx->tones == NULL && !PcSpeakerSkips(sfxinfo)))
        LoadDigital(sfx, sfxinfo->lumpnum);

    if (sfx->samples == NULL && sfx->tones == NULL)
    {
        free(sfx);
        return NULL;
    }

    sfxinfo->driver_data = sfx;
    return sfx;
}

/* ---- sound_module_t ----------------------------------------------------- */

static int ArgInt(char *name, int def, int lo, int hi)
{
    int p = M_CheckParmWithArgs(name, 1);
    int v;

    if (!p)
        return def;
    /* "-sndgain -sndlog" must not mean a gain of 0 */
    if (sscanf(myargv[p + 1], "%d", &v) != 1)
    {
        fprintf(stderr, "I_PagerSound: %s needs a number, not '%s': left at %d\n",
                name, myargv[p + 1], def);
        return def;
    }
    return v < lo ? lo : v > hi ? hi : v;
}

/* The index of the argument's value in names, or def. */
static int ArgName(char *name, int def, const char *const *names, int count)
{
    int p = M_CheckParmWithArgs(name, 1);
    int i;

    if (!p)
        return def;
    for (i = 0; i < count; i++)
        if (!strcasecmp(myargv[p + 1], names[i]))
            return i;
    fprintf(stderr, "I_PagerSound: %s %s: not known, ignored\n", name, myargv[p + 1]);
    return def;
}

static void Trace(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static void Trace(const char *fmt, ...)
{
    va_list args;

    fprintf(trace_fp, "%d ", gametic);
    va_start(args, fmt);
    vfprintf(trace_fp, fmt, args);
    va_end(args);
    fputc('\n', trace_fp);
    fflush(trace_fp);
}

static boolean I_Pager_InitSound(boolean _use_sfx_prefix)
{
    static const char *const fx_names[] = { "sat", "split", "clean" };
    static const char *const synth_names[] = { "pulse", "opl" };
    int p, n;

    use_sfx_prefix = _use_sfx_prefix;
    snd_tried = true;

    out_rate = ArgInt("-sndrate", out_rate, 8000, 48000);
    fx_mode = ArgName("-sndfx", fx_mode, fx_names, arrlen(fx_names));
    drive_pct = ArgInt("-snddrive", drive_pct, 1, 5000);
    split_hz = ArgInt("-sndsplit", split_hz, 200, 4000);
    low_pct = ArgInt("-sndlow", low_pct, 0, 400);
    pitch_pct = ArgInt("-sndpitch", pitch_pct, 50, 300);
    pc_mode = ArgInt("-sndpc", pc_mode, PC_OFF, PC_LAYER);
    pc_gain_pct = ArgInt("-sndpcgain", pc_gain_pct, 0, 400);
    pc_octaves = ArgInt("-sndpcoct", pc_octaves, 0, 3);
    agc_max = ArgInt("-sndagc", agc_max, 0, 64);
    gain_pct = ArgInt("-sndgain", gain_pct, 0, 5000);
    hpf_hz = ArgInt("-sndhpf", hpf_hz, 0, 4000);
    boost_db = ArgInt("-sndboost", boost_db, 0, 24);
    res_hz = ArgInt("-sndres", res_hz, 500, 8000);

    mus_synth = ArgName("-mussynth", mus_synth, synth_names, arrlen(synth_names));
    mus_gain_pct = ArgInt("-musgain", mus_gain_pct, 0, 1000);
    mus_transpose_set = M_CheckParmWithArgs("-mustranspose", 1) > 0;
    mus_transpose = ArgInt("-mustranspose", mus_synth == SYNTH_OPL ? 0 : 24, -36, 48);
    mus_drive_set = M_CheckParmWithArgs("-musdrive", 1) > 0;
    mus_drive_pct = ArgInt("-musdrive", mus_synth == SYNTH_OPL ? 300 : 100, 1, 5000);
    mus_duck_pct = ArgInt("-musduck", mus_duck_pct, 0, 100);
    mus_hpf_hz = ArgInt("-mushpf", mus_hpf_hz, 0, 4000);
    mus_nvoices = ArgInt("-musvoices", mus_nvoices, 1, MUS_VOICES);
    mus_duty_pct = ArgInt("-musduty", mus_duty_pct, 5, 50);
    mus_drums = ArgInt("-musdrums", mus_drums, 0, 4);
    mus_duty = (uint32_t) (4294967296.0 * mus_duty_pct / 100.0);
    mus_os = ArgInt("-musos", mus_os, 1, 2);
    opl_drums = ArgInt("-opldrums", opl_drums, 0, 4);
    if (opl_drums == 1)
        opl_drums = 0;
    preroll_ms = ArgInt("-sndpreroll", preroll_ms, 0, 200);

    snd_log = M_CheckParm("-sndlog") > 0;
    InitFilters();

    /* The PC's timer divisor for each tone, as Chocolate Doom's i_pcsound.c
       has them: quarter tones from 175 Hz to 6.7 kHz. Tones this rate
       cannot carry are dropped an octave. */
    for (n = 1; n < 128; n++)
    {
        double hz = PC_CLOCK / pc_divisors[n] * (1 << pc_octaves);
        while (hz > out_rate * 0.42)
            hz /= 2;
        pc_tone_inc[n] = (uint32_t) (hz / out_rate * 4294967296.0);
    }

    p = M_CheckParmWithArgs("-sndtrace", 1);
    if (p)
    {
        trace_fp = fopen(myargv[p + 1], "w");
        if (trace_fp == NULL)
        {
            fprintf(stderr, "I_PagerSound: %s: %s\n", myargv[p + 1], strerror(errno));
            return false;
        }
        mus_synth = SYNTH_PULSE;        /* enough to see what was asked for */
        printf("I_PagerSound: no sound; events go to %s\n", myargv[p + 1]);
    }

    if (trace_fp != NULL || pager_sound_offline)
    {
        snd_ready = true;
        return true;
    }

    /* O_NONBLOCK only for the open itself, so a busy device (the Pager UI
       or pwmplay holding it) fails fast instead of hanging startup. */
    pcm_fd = open(PCM_DEVICE, O_WRONLY | O_NONBLOCK);
    if (pcm_fd < 0)
    {
        fprintf(stderr, "I_PagerSound: %s: %s (no sound)\n", PCM_DEVICE, strerror(errno));
        return false;
    }
    fcntl(pcm_fd, F_SETFL, fcntl(pcm_fd, F_GETFL) & ~O_NONBLOCK);

    if (!pcm_configure())
    {
        close(pcm_fd);
        pcm_fd = -1;
        return false;
    }

    if (pthread_create(&mix_thread, NULL, mix_thread_main, NULL) != 0)
    {
        close(pcm_fd);
        pcm_fd = -1;
        return false;
    }
    mix_thread_running = true;
    snd_ready = true;

    printf("I_PagerSound: buzzer PCM at %u Hz, gain %d%%, agc x%d, "
           "high-pass %d Hz, +%d dB at %d Hz, effects %s, drive %d%%\n",
           out_rate, gain_pct, agc_max, hpf_hz, boost_db, res_hz,
           fx_names[fx_mode], drive_pct);
    if (pc_mode != PC_OFF)
        printf("I_PagerSound: PC speaker effects %s\n",
               pc_mode == PC_ONLY ? "instead of the digital ones" : "on top");
    return true;
}

static void I_Pager_ShutdownSound(void)
{
    if (trace_fp != NULL)
    {
        fclose(trace_fp);
        trace_fp = NULL;
    }
    snd_ready = false;

    if (!mix_thread_running)
    {
        PrintClipStats();           /* rendered through I_PagerSound_Render */
        return;
    }

    pthread_mutex_lock(&mix_lock);
    mix_quit = true;
    memset(channels, 0, sizeof(channels));
    pthread_cond_signal(&mix_wake);
    pthread_mutex_unlock(&mix_lock);
    pthread_join(mix_thread, NULL);
    mix_thread_running = false;

    close(pcm_fd);
    pcm_fd = -1;

    WriteStats();
    PrintClipStats();
}

static int I_Pager_GetSfxLumpNum(sfxinfo_t *sfx)
{
    char namebuf[9];

    GetSfxLumpName(sfx, "ds", namebuf, sizeof(namebuf));
    return W_GetNumForName(namebuf);
}

static void I_Pager_UpdateSound(void)
{
    /* The mixer thread does the work */
}

static void I_Pager_UpdateSoundParams(int channel, int vol, int sep)
{
    (void) sep;                         /* one buzzer: no stereo */

    if (channel < 0 || channel >= MIX_CHANNELS)
        return;

    if (trace_fp != NULL)
    {
        if (gametic < trace_end[channel] && vol != trace_vol[channel])
        {
            Trace("vol %d %d", channel, vol);
            trace_vol[channel] = vol;
        }
        return;
    }

    pthread_mutex_lock(&mix_lock);
    channels[channel].vol = vol;
    pthread_mutex_unlock(&mix_lock);
}

static int I_Pager_StartSound(sfxinfo_t *sfxinfo, int channel, int vol, int sep)
{
    pager_sfx_t *sfx;
    mix_channel_t *ch;

    (void) sep;

    if (channel < 0 || channel >= MIX_CHANNELS)
        return -1;

    sfx = LoadSfx(sfxinfo);
    if (sfx == NULL)
        return -1;

    if (trace_fp != NULL)
    {
        int tics = sfx->samples != NULL
                 ? (int) (((uint64_t) sfx->length * TICRATE + sfx->rate - 1) / sfx->rate)
                 : (int) ((sfx->ntones * TICRATE + PC_TICKRATE - 1) / PC_TICKRATE);

        Trace("sfx %d %s %d", channel,
              sfxinfo->link != NULL ? sfxinfo->link->name : sfxinfo->name, vol);
        trace_end[channel] = gametic + tics;
        trace_vol[channel] = vol;
        return channel;
    }

    ch = &channels[channel];

    pthread_mutex_lock(&mix_lock);
    ch->sfx = sfx;
    ch->pcm = sfx->samples != NULL && (pc_mode != PC_ONLY || sfx->tones == NULL);
    ch->beep = sfx->tones != NULL;
    ch->base = 0;
    ch->pos = 0;
    ch->step = ch->pcm
             ? (uint32_t) (((uint64_t) sfx->rate << 16) * pitch_pct / 100 / out_rate)
             : 0;
    ch->tone_pos = 0;
    ch->tone_step = (PC_TICKRATE << 16) / out_rate;
    ch->phase = 0;
    ch->vol = vol;
    stat_starts++;
    pthread_cond_signal(&mix_wake);
    pthread_mutex_unlock(&mix_lock);

    return channel;
}

static void I_Pager_StopSound(int channel)
{
    if (channel < 0 || channel >= MIX_CHANNELS)
        return;

    if (trace_fp != NULL)
    {
        if (gametic < trace_end[channel])
            Trace("stop %d", channel);
        trace_end[channel] = 0;
        return;
    }

    pthread_mutex_lock(&mix_lock);
    channels[channel].sfx = NULL;
    pthread_mutex_unlock(&mix_lock);
}

static boolean I_Pager_SoundIsPlaying(int channel)
{
    boolean playing;

    if (channel < 0 || channel >= MIX_CHANNELS)
        return false;

    if (trace_fp != NULL)
        return gametic < trace_end[channel];

    pthread_mutex_lock(&mix_lock);
    playing = channels[channel].sfx != NULL;
    pthread_mutex_unlock(&mix_lock);
    return playing;
}

static snddevice_t sound_pager_devices[] =
{
    SNDDEVICE_SB,
    SNDDEVICE_PAS,
    SNDDEVICE_GUS,
    SNDDEVICE_WAVEBLASTER,
    SNDDEVICE_SOUNDCANVAS,
    SNDDEVICE_AWE32,
};

sound_module_t pager_sound_module =
{
    sound_pager_devices,
    arrlen(sound_pager_devices),
    I_Pager_InitSound,
    I_Pager_ShutdownSound,
    I_Pager_GetSfxLumpNum,
    I_Pager_UpdateSound,
    I_Pager_UpdateSoundParams,
    I_Pager_StartSound,
    I_Pager_StopSound,
    I_Pager_SoundIsPlaying,
    NULL,                               /* CacheSounds: loaded on first use */
};

/* ---- music_module_t ------------------------------------------------------ */

/* The game sets this module up whether or not Init succeeded, and calls it
   regardless: everything below checks music_ready.

   The game's handle for a song is a copy of its lump. Which synth plays it
   is this module's business and can change while it plays
   (I_PagerSound_SetMusic), so the OPL player's own reading of a song is
   made when the song starts there and dropped when it stops.

   The OPL player is Chocolate Doom's. Calls into it hold mix_lock, because
   the mixer thread runs the player's timer callbacks and the chip (see
   opl_pager.c); the two that do not are setting it up and having it read a
   song, which take long and touch nothing that is playing. Only the game's
   thread starts, stops or switches anything: the mixer plays. */

static boolean trace_music;         /* -sndtrace: a song is on in the trace */

static boolean Given(char *option)
{
    return M_CheckParmWithArgs(option, 1) > 0;
}

/* The MUS score in a song, for the pulse synth. False for anything else
   (a MIDI file has its tracks in song->midi). */
static boolean MusScore(const mus_song_t *song, unsigned int *start,
                        unsigned int *len)
{
    if (song->len < 16 || memcmp(song->data, "MUS\x1a", 4) != 0)
        return false;

    *len = song->data[4] | (song->data[5] << 8);
    *start = song->data[6] | (song->data[7] << 8);
    if (*start >= (unsigned int) song->len)
        return false;
    if (*len > song->len - *start)
        *len = song->len - *start;
    return true;
}

/* Have the synth that is to play ready: the pulse voices' tables of notes,
   or the OPL player (0.2 s on the Pager, for the chip's tables), which
   then stays. Called when a setup is chosen that plays, and otherwise
   before the first song: with no music neither synth is ever set up. Not
   under mix_lock: the mixer keeps away from a synth that plays nothing. */
static void MusSynthUp(void)
{
    if (mus_synth_up)
        return;
    mus_synth_up = true;

    if (mus_synth == SYNTH_OPL && !opl_ready)
    {
        int genmidi = W_CheckNumForName("GENMIDI");

        /* i_oplmusic.c checks the lump's header and takes the rest on
           trust: 8 bytes, 175 instruments of 36 and as many names of 32 */
        if (genmidi < 0 || W_LumpLength(genmidi) < 8 + 175 * (36 + 32))
        {
            fprintf(stderr, "I_PagerMusic: no GENMIDI lump, or not a whole one\n");
        }
        else
        {
            OPL_SetSampleRate(out_rate);
            OPL_Pager_SetOversample(mus_os);
            opl_transpose = mus_transpose;
            opl_ready = music_opl_module.Init();
        }

        if (opl_ready)
        {
            /* The chip always plays at full volume: the game's volume is
               applied in music_mix, after the clipper */
            music_opl_module.SetMusicVolume(127);
        }
        else
        {
            fprintf(stderr, "I_PagerMusic: OPL not available, using the pulse synth\n");
            pthread_mutex_lock(&mix_lock);
            mus_synth = SYNTH_PULSE;
            if (!mus_transpose_set)
                mus_transpose = 24;
            if (!mus_drive_set)
                mus_drive_pct = 100;
            pthread_mutex_unlock(&mix_lock);
        }
    }

    /* What the pulse voices need (also when the OPL player was wanted and
       could not be had), the first time they are wanted */
    if (mus_synth == SYNTH_PULSE && mus_tick_fp == 0)
    {
        uint32_t tick = (uint32_t) (((uint64_t) out_rate << 16) / MUS_TICKRATE);
        int n;

        for (n = 0; n < 128; n++)
            mus_note_inc[n] = (uint32_t) (440.0 * pow(2.0, (n - 69) / 12.0)
                                          / out_rate * 4294967296.0);
        /* pow() once here, not for every note of a pitch-bend sweep */
        for (n = 0; n < 256; n++)
            mus_bend_mul[n] = pow(2.0, (n - 128) / 768.0);

        pthread_mutex_lock(&mix_lock);
        mus_tick_fp = tick;
        pthread_mutex_unlock(&mix_lock);
    }

    if (mus_synth == SYNTH_OPL)
        printf("I_PagerMusic: OPL2 at %u Hz, transpose %+d, drive %d%%, "
               "ducked to %d%%\n", out_rate * mus_os, mus_transpose,
               mus_drive_pct, mus_duck_pct);
    else
        printf("I_PagerMusic: pulse synth, %d voices, %d%% duty, transpose %+d\n",
               mus_nvoices, mus_duty_pct, mus_transpose);
}

/* The OPL player's reading of the song that is on, if it is to play
   there. Not under mix_lock (the conversion goes through a file); nothing
   plays the song meanwhile. */
static void MusPrepare(void)
{
    mus_song_t *song = mus_song;

    if (song == NULL || mus_off || mus_synth != SYNTH_OPL || !opl_ready
        || song->opl != NULL)
        return;

    song->opl = music_opl_module.RegisterSong(song->data, song->len);

    /* A MIDI file can claim no ticks to the beat, and the player divides
       by them */
    if (song->opl != NULL && MIDI_GetFileTimeDivision(song->opl) == 0)
    {
        fprintf(stderr, "I_PagerMusic: MIDI file with a time division of 0\n");
        music_opl_module.UnRegisterSong(song->opl);
        song->opl = NULL;
    }
}

/* Start the song that is on, from its beginning, in the synth that is to
   play. Called with mix_lock held, after MusPrepare. */
static void MusStart(void)
{
    mus_song_t *song = mus_song;
    unsigned int score_len = 0, score_start = 0;
    int i;

    mus_playing = false;
    if (song == NULL || mus_off)
        return;

    if (mus_synth == SYNTH_OPL)
    {
        if (song->opl == NULL)
            return;
        music_opl_module.PlaySong(song->opl, mus_looping);
        /* The setup was changed while the game has its music paused: the
           song waits, as the one before it did */
        if (mus_paused)
            music_opl_module.PauseMusic();
        opl_quiet = 0;
        mus_playing = true;
        return;
    }

    if (mus_tick_fp == 0)
        return;
    if (song->midi == NULL && !MusScore(song, &score_start, &score_len))
        return;

    MusAllOff();
    mus_progress = false;
    mus_delay_fp = 0;
    for (i = 0; i < 16; i++)
    {
        mus_chan_vol[i] = midi_vol[i] = 100;
        mus_chan_vel[i] = midi_expr[i] = 127;
        mus_chan_bend[i] = 0;
        midi_rpn_hi[i] = midi_rpn_lo[i] = 127;
        midi_bend_range[i] = 2;
    }

    midi_score = song->midi;
    if (midi_score != NULL)
    {
        MidiRewind();
    }
    else
    {
        mus_start = mus_ptr = song->data + score_start;
        mus_end = mus_start + score_len;
    }
    mus_playing = true;
}

/* Stop what plays. The song stays the one that is on. Called with
   mix_lock held. */
static void MusHalt(void)
{
    mus_song_t *song = mus_song;

    if (song != NULL && song->opl != NULL)
    {
        /* the player is left running: a song is paused, not the player */
        if (mus_paused)
            music_opl_module.ResumeMusic();
        music_opl_module.StopSong();
        music_opl_module.UnRegisterSong(song->opl);
        song->opl = NULL;
    }
    mus_playing = false;
    midi_score = NULL;
    MusAllOff();
}

/* Put mus_mode into effect (I_PagerSound_SetMusic). */
static void MusSetMode(void)
{
    const mus_setup_t *s = mus_mode > 0 ? &mus_setups[mus_mode - 1] : NULL;

    pthread_mutex_lock(&mix_lock);
    MusHalt();
    mus_off = s == NULL;
    if (s != NULL)
    {
        if (!Given("-mussynth"))
            mus_synth = s->synth;
        if (!Given("-mustranspose"))
            mus_transpose = s->transpose;
        if (!Given("-musdrive"))
            mus_drive_pct = s->drive_pct;
        if (!Given("-mushpf"))
            mus_hpf_hz = s->hpf_hz;
        if (!Given("-musduck"))
            mus_duck_pct = s->duck_pct;
        if (s->synth == SYNTH_PULSE)
        {
            if (!Given("-musvoices"))
                mus_nvoices = s->nvoices;
            if (!Given("-musdrums"))
                mus_drums = s->drums;
        }
        if (!Given("-musos"))
            mus_os = s->os;
        if (!Given("-opldrums"))
            opl_drums = s->opl_drums;
        /* A trace is of what the game asked for, not of how it sounds:
           the pulse synth is enough for it, as in I_Pager_InitSound */
        if (trace_fp != NULL)
            mus_synth = SYNTH_PULSE;
        if (mus_synth == SYNTH_OPL)
            opl_transpose = mus_transpose;
        InitMusicFilter();
        duck_q12 = 4096;
        mus_synth_up = false;
    }
    pthread_mutex_unlock(&mix_lock);

    if (s == NULL)
    {
        printf("I_PagerMusic: off\n");
        return;
    }

    MusSynthUp();
    MusPrepare();

    pthread_mutex_lock(&mix_lock);
    MusStart();
    pthread_cond_signal(&mix_wake);
    pthread_mutex_unlock(&mix_lock);
}

void I_PagerSound_SetMusic(int mode)
{
    if (mode < 0)
        mode = 0;
    if (mode >= PAGER_MUSIC_MODES)
        mode = PAGER_MUSIC_MODES - 1;

    if (mode == mus_mode)
        return;
    mus_mode = mode;

    if (trace_fp != NULL)
        Trace("musicmode %d", mode);

    /* Before Init, or with no music to be had, it is only kept */
    if (music_ready)
        MusSetMode();
}

static boolean I_Pager_InitMusic(void)
{
    /* Music shares the effects' stream. With -nosfx the game never starts
       the effects module, so the stream is brought up from here, and taken
       down again in I_Pager_ShutdownMusic. */
    if (!snd_tried)
        snd_for_music = I_Pager_InitSound(false);

    if (!snd_ready)
        return false;

    music_ready = true;

    /* A setup that was chosen before this (I_PagerSound_SetMusic). The
       game chooses one after this, "off" unless it was changed; where
       none is ever chosen (the tools), the synth the options name is set
       up when the first song starts. */
    if (mus_mode >= 0)
        MusSetMode();
    return true;
}

static void I_Pager_StopSong(void)
{
    if (!music_ready)
        return;

    if (trace_fp != NULL && trace_music)
    {
        Trace("music stop");
        trace_music = false;
    }

    pthread_mutex_lock(&mix_lock);
    MusHalt();
    mus_song = NULL;
    pthread_mutex_unlock(&mix_lock);
}

static void I_Pager_ShutdownMusic(void)
{
    if (music_ready)
    {
        I_Pager_StopSong();

        pthread_mutex_lock(&mix_lock);
        music_ready = false;
        if (opl_ready)
        {
            music_opl_module.Shutdown();
            opl_ready = false;
        }
        pthread_mutex_unlock(&mix_lock);
    }

    if (snd_for_music)
    {
        snd_for_music = false;
        I_Pager_ShutdownSound();
    }
}

static void I_Pager_SetMusicVolume(int volume)
{
    if (!music_ready)
        return;

    if (trace_fp != NULL)
        Trace("musvol %d", volume);

    pthread_mutex_lock(&mix_lock);
    mus_volume = volume < 0 ? 0 : volume > 127 ? 127 : volume;
    pthread_cond_signal(&mix_wake);             /* up from 0: play on */
    pthread_mutex_unlock(&mix_lock);
}

static void I_Pager_PauseSong(void)
{
    if (!music_ready)
        return;

    pthread_mutex_lock(&mix_lock);
    if (!mus_paused && mus_song != NULL && mus_song->opl != NULL)
        music_opl_module.PauseMusic();
    mus_paused = true;
    pthread_mutex_unlock(&mix_lock);
}

static void I_Pager_ResumeSong(void)
{
    if (!music_ready)
        return;

    pthread_mutex_lock(&mix_lock);
    if (mus_paused && mus_song != NULL && mus_song->opl != NULL)
        music_opl_module.ResumeMusic();
    mus_paused = false;
    pthread_cond_signal(&mix_wake);
    pthread_mutex_unlock(&mix_lock);
}

static void *I_Pager_RegisterSong(void *data, int len)
{
    mus_song_t *song;

    if (!music_ready || data == NULL || len <= 0)
        return NULL;

    /* Our own copy: the lump is the game's to release, and a change of
       setup starts the song again from it */
    song = malloc(sizeof(*song) + len);
    if (song == NULL)
        return NULL;
    song->len = len;
    song->opl = NULL;
    memcpy(song->data, data, len);
    song->midi = MidiScan(song->data, len);
    return song;
}

static void I_Pager_UnRegisterSong(void *handle)
{
    if (!music_ready || handle == NULL)
        return;

    if (mus_song == handle)
        I_Pager_StopSong();
    free(((mus_song_t *) handle)->midi);
    free(handle);
}

static void I_Pager_PlaySong(void *handle, boolean looping)
{
    mus_song_t *song = handle;
    unsigned int score_len, score_start;

    if (!music_ready || handle == NULL)
        return;

    /* what the game asked for, whatever plays it or does not */
    if (trace_fp != NULL
     && (song->midi != NULL || MusScore(song, &score_start, &score_len)))
    {
        Trace("music %d %d", song->len, looping);
        trace_music = true;
    }

    pthread_mutex_lock(&mix_lock);
    MusHalt();
    mus_song = song;
    mus_looping = looping;
    /* The game starts songs while paused (pause, then load a game) and
       does not resume first. A new song always plays. */
    mus_paused = false;
    pthread_mutex_unlock(&mix_lock);

    if (!mus_off)
        MusSynthUp();
    MusPrepare();

    pthread_mutex_lock(&mix_lock);
    MusStart();
    pthread_cond_signal(&mix_wake);
    pthread_mutex_unlock(&mix_lock);
}

static boolean I_Pager_MusicIsPlaying(void)
{
    boolean playing;

    if (!music_ready)
        return false;

    pthread_mutex_lock(&mix_lock);
    playing = mus_song != NULL && mus_song->opl != NULL
            ? music_opl_module.MusicIsPlaying() : mus_playing;
    pthread_mutex_unlock(&mix_lock);
    return playing;
}

static snddevice_t music_pager_devices[] =
{
    SNDDEVICE_ADLIB,
    SNDDEVICE_SB,
    SNDDEVICE_PAS,
    SNDDEVICE_GUS,
    SNDDEVICE_WAVEBLASTER,
    SNDDEVICE_SOUNDCANVAS,
    SNDDEVICE_GENMIDI,
    SNDDEVICE_AWE32,
};

music_module_t pager_music_module =
{
    music_pager_devices,
    arrlen(music_pager_devices),
    I_Pager_InitMusic,
    I_Pager_ShutdownMusic,
    I_Pager_SetMusicVolume,
    I_Pager_PauseSong,
    I_Pager_ResumeSong,
    I_Pager_RegisterSong,
    I_Pager_UnRegisterSong,
    I_Pager_PlaySong,
    I_Pager_StopSong,
    I_Pager_MusicIsPlaying,
    NULL,                               /* Poll */
};

#endif /* FEATURE_PAGER_SOUND */
