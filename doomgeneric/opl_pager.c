/*
 * opl_pager.c - OPL back end for the Pager's sound mixer
 *
 * i_oplmusic.c (Chocolate Doom's DMX-compatible player: GENMIDI patches,
 * MUS and MIDI scores) talks to an OPL chip through opl.h. Chocolate Doom
 * puts opl.c and an SDL driver behind that interface; here it is a software
 * chip (DOSBox's DBOPL, integer only once its tables are built) rendered on
 * demand by the mixer in i_pagersound.c. Timing follows Chocolate Doom's
 * opl_sdl.c: the player schedules callbacks in microseconds and they are
 * run at the exact sample they fall on.
 *
 * Threading: there is no lock of its own. Everything here, and every call
 * into i_oplmusic.c, happens with the mixer's lock held (the mixer thread
 * while it renders, the game thread inside the music module's wrappers).
 *
 * OPL_InitRegisters is from Chocolate Doom's opl.c.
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
#include <stdint.h>

#include "dbopl.h"
#include "opl.h"
#include "opl_queue.h"
#include "opl_pager.h"

#define OPL_BLOCK 256               /* most frames generated in one go */

static Chip opl_chip;
static opl_callback_queue_t *callback_queue;
static unsigned int mixing_freq;
static int oversample = 1;
static int opl_paused;

/* Time is counted in frames, and a callback's follow-up from when it was
   due (see OPL_SetCallback), so the tempo does not drift by rounding. */
static uint64_t frames_done, frames_paused;
static uint64_t callback_due;       /* of the callback being run ... */
static int in_callback;             /* ... while this is set */

static int32_t decim_prev;          /* last chip sample of the previous block */

static uint64_t FramesToUs(uint64_t frames)
{
    return frames * OPL_SECOND / mixing_freq;
}

/* ---- opl.h ---------------------------------------------------------------- */

void OPL_SetSampleRate(unsigned int rate)
{
    mixing_freq = rate;
}

/* 1 = run the chip at the output rate; 2 = at twice that, then halve. FM
   makes partials well above the fundamental, and whatever lands above half
   the chip's rate folds back as tones that are not in the music. */
void OPL_Pager_SetOversample(int n)
{
    oversample = n < 1 ? 1 : n > 2 ? 2 : n;
}

opl_init_result_t OPL_Init(unsigned int port_base)
{
    (void) port_base;

    if (mixing_freq == 0)
        return OPL_INIT_NONE;

    DBOPL_InitTables();
    Chip__Chip(&opl_chip);
    Chip__Setup(&opl_chip, mixing_freq * oversample);

    callback_queue = OPL_Queue_Create();
    frames_done = frames_paused = 0;
    in_callback = 0;
    opl_paused = 0;
    decim_prev = 0;

    return OPL_INIT_OPL2;
}

void OPL_Shutdown(void)
{
    if (callback_queue != NULL)
    {
        OPL_Queue_Destroy(callback_queue);
        callback_queue = NULL;
    }
}

void OPL_WriteRegister(int reg, int value)
{
    Chip__WriteReg(&opl_chip, reg, value);
}

/* As Chocolate Doom's opl.c, which does what DMX does (OPL2 only here). */
void OPL_InitRegisters(int opl3)
{
    int r;

    (void) opl3;

    for (r = OPL_REGS_LEVEL; r <= OPL_REGS_LEVEL + OPL_NUM_OPERATORS; ++r)
        OPL_WriteRegister(r, 0x3f);

    /* These two loops write to registers that don't exist, but this is
       what Doom does; the <= is intentional too. */
    for (r = OPL_REGS_ATTACK; r <= OPL_REGS_WAVEFORM + OPL_NUM_OPERATORS; ++r)
        OPL_WriteRegister(r, 0x00);

    for (r = 1; r < OPL_REGS_LEVEL; ++r)
        OPL_WriteRegister(r, 0x00);

    OPL_WriteRegister(OPL_REG_TIMER_CTRL, 0x60);
    OPL_WriteRegister(OPL_REG_TIMER_CTRL, 0x80);
    OPL_WriteRegister(OPL_REG_WAVEFORM_ENABLE, 0x20);
    OPL_WriteRegister(OPL_REG_FM_MODE, 0x40);
}

/* A callback runs on the first frame at or after the time it was due, so
   up to a frame late. What it schedules in turn (a track's next event) is
   timed from when it was due: timed from now, every event would add its
   lateness to the tempo, and the tracks of a MIDI file, which each keep
   their own time, would drift apart by tens of milliseconds a minute. */
void OPL_SetCallback(uint64_t us, opl_callback_t callback, void *data)
{
    uint64_t from = in_callback ? callback_due
                                : FramesToUs(frames_done - frames_paused);

    OPL_Queue_Push(callback_queue, callback, data, from + us);
}

void OPL_ClearCallbacks(void)
{
    OPL_Queue_Clear(callback_queue);
}

void OPL_AdjustCallbacks(float factor)
{
    OPL_Queue_AdjustCallbacks(callback_queue,
                              FramesToUs(frames_done - frames_paused), factor);
}

void OPL_Lock(void)
{
    /* the caller holds the mixer's lock: see the top of this file */
}

void OPL_Unlock(void)
{
}

void OPL_SetPaused(int paused)
{
    opl_paused = paused;
}

/* ---- rendering -------------------------------------------------------------- */

/* Add n frames of chip output to acc, scaled by gain_q8 / 256. Returns the
   largest magnitude the chip produced. */
static int32_t Generate(int32_t *acc, int n, int gain_q8)
{
    static int32_t buf[OPL_BLOCK * 2];
    int32_t peak = 0;
    int i;

    if (oversample == 2)
    {
        int32_t prev = decim_prev;

        Chip__GenerateBlock2(&opl_chip, n * 2, buf);
        for (i = 0; i < n; i++)
        {
            /* [1 2 1] / 4: a null at the chip's Nyquist, -3 dB at ours */
            int32_t s = (prev + 2 * buf[2 * i] + buf[2 * i + 1]) >> 2;
            prev = buf[2 * i + 1];
            buf[i] = s;
        }
        decim_prev = prev;
    }
    else
    {
        Chip__GenerateBlock2(&opl_chip, n, buf);
    }

    for (i = 0; i < n; i++)
    {
        int32_t s = buf[i];
        int32_t mag = s < 0 ? -s : s;
        if (mag > peak)
            peak = mag;
        acc[i] += (s * gain_q8) >> 8;
    }
    return peak;
}

static int callback_at;             /* frames into the block, for the callback
                                       that is running */

int OPL_Pager_Offset(void)
{
    return in_callback ? callback_at : 0;
}

int32_t OPL_Pager_Render(int32_t *acc, int total, int gain_q8)
{
    int32_t peak = 0;
    int filled = 0;

    if (callback_queue == NULL)
        return 0;

    while (filled < total)
    {
        opl_callback_t callback;
        void *callback_data;
        int n = total - filled;

        /* Up to the next callback, or the end of the block */
        if (!opl_paused && !OPL_Queue_IsEmpty(callback_queue))
        {
            uint64_t next = OPL_Queue_Peek(callback_queue);
            uint64_t now = FramesToUs(frames_done - frames_paused);

            if (next <= now)
            {
                n = 0;
            }
            else
            {
                uint64_t until = ((next - now) * mixing_freq + OPL_SECOND - 1)
                               / OPL_SECOND;
                if (until < (uint64_t) n)
                    n = (int) until;
            }
        }
        if (n > OPL_BLOCK)
            n = OPL_BLOCK;

        if (n > 0)
        {
            int32_t p = Generate(acc + filled, n, gain_q8);
            if (p > peak)
                peak = p;
            filled += n;
            frames_done += n;
            if (opl_paused)
                frames_paused += n;
        }

        while (!opl_paused && !OPL_Queue_IsEmpty(callback_queue)
            && FramesToUs(frames_done - frames_paused)
               >= OPL_Queue_Peek(callback_queue))
        {
            callback_due = OPL_Queue_Peek(callback_queue);
            if (!OPL_Queue_Pop(callback_queue, &callback, &callback_data))
                break;
            in_callback = 1;
            callback_at = filled;
            callback(callback_data);
            in_callback = 0;
        }
    }
    return peak;
}

/* True while the player still has something scheduled. */
int OPL_Pager_Busy(void)
{
    return callback_queue != NULL && !OPL_Queue_IsEmpty(callback_queue);
}

#endif /* FEATURE_PAGER_SOUND */
