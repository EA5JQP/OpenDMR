/*
 * Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM
 *
 * Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
 * following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following
 *    disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the
 *    following disclaimer in the documentation and/or other materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or promote
 *    products derived from this software without specific prior written permission.
 *
 * 4. Use of this source code or binary releases for commercial purposes is strictly forbidden without the written
 *    permission of the copyright holder. This includes, without limitation, incorporation in a commercial product or
 *    incorporation into a product or project which allows commercial use.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDER AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
 * INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * OpenDMR, service: TETRA downlink receive from the FM discriminator recorded at 32 kHz (tetra_demod.c): the
 * synchronization bursts found, their two blocks decoded (tetra_l1.h). Integer only, its state the caller's.
 *
 * The equalizer's output is summed into a phase. At 32 kHz a symbol (18000 a second) is 16/9 samples, so on a grid of
 * 9 points a sample a symbol is 16 points: 16 timings, each with its own phase steps.
 */
#ifndef TETRA_DEMOD_H
#define TETRA_DEMOD_H

#include <stdbool.h>
#include <stdint.h>
#include "tetra_l1.h"
#include "tetra_mac.h"
#include "tetra_tch.h"

#define TETRA_RING    512 // samples of phase kept: a synchronization burst is ~360
#define TETRA_TIMINGS 8   // searched: every other grid point of a symbol
#define TETRA_HISTORY 32  // phase steps kept a timing: 19 and a power of two
#define TETRA_FIR     16

#define TETRA_TRIES 3 // timings a burst's bits are taken at: the sequence's best, a grid point either side

// A synchronization burst's two blocks, from the search (the recording's task) to the decoding (any other)
typedef struct {
    int8_t sb1[TETRA_TRIES][TETRA_SB1_BITS];
    int8_t bkn2[TETRA_TRIES][TETRA_HD_BITS];
    uint32_t point; // where its training sequence starts, for tetra_rx_anchor()
} tetra_burst;

// What a timeslot of the frames 1 - 17 is carrying, from its access assignment (21.4.7.2): the downlink usage
#define TETRA_USE_UNKNOWN  (-1)
#define TETRA_USE_FREE     0 // unallocated
#define TETRA_USE_ASSIGNED 1 // assigned control
#define TETRA_USE_COMMON   2 // common control (3: common and assigned), 4 up: traffic, its usage marker

#define TETRA_QUEUE 4 // blocks waiting for the decoding

// The bits of a normal burst's two blocks, from the search to the decoding
typedef struct {
    int8_t soft[2 * TETRA_HD_BITS];
    uint32_t colour;
    uint8_t halves;  // two logical channels of a half slot each (training sequence 2), else one of a slot
    uint8_t traffic; // the slot carries a call's voice: a whole one is speech, of halves the second may be
    uint8_t slot;    // 0 - 3
} tetra_block;

typedef struct {
    uint32_t bsch;     // bursts with their synchronization message decoded
    uint32_t sysinfo;  // ... and the cell's SYSINFO
    bool have_sync, have_cell;
    tetra_sync_info sync; // the last of each
    tetra_cell_info cell;
    uint32_t blocks, blocks_ok; // signalling blocks tried, and those whose CRC passed
    tetra_calls calls;
    // speech (tetra_tch.h): the frames of the last traffic block decoded, those with their CRC passed and failed so far
    uint8_t speech[2][TETRA_SPEECH_BITS];
    uint8_t speech_frames; // of speech, from that block: 0, 1 (the second) or 2
    uint8_t speech_slot;   // 0 - 3
    bool speech_bad;
    uint32_t voice_ok, voice_bad;
} tetra_rx_result;

typedef struct {
    int16_t x[2 * TETRA_FIR];      // the last samples, a circle written twice
    uint32_t phase[TETRA_RING];    // the equalized samples summed; wraps
    uint32_t n;                    // samples taken
    uint32_t last[TETRA_TIMINGS];  // each timing's phase a symbol ago (9 x)
    int32_t step[TETRA_TIMINGS][TETRA_HISTORY]; // its last phase steps (9 x), a circle
    uint32_t signs[TETRA_TIMINGS]; // their signs, newest in bit 0
    uint32_t point;                // grid points taken, 9 a sample
    uint32_t best_point, best_metric; // a training sequence seen, not yet decoded (best_metric UINT32_MAX: none)
    int32_t best_offset;              // its phase step offset
    uint32_t syncs;   // synchronization training sequences found
    uint32_t dropped; // ... not taken: the one before still being decoded
    volatile uint32_t ready; // burst holds one, to be decoded and then cleared
    struct {
        uint32_t point, colour;
        uint8_t slot, frame;
        volatile uint8_t set; // for the search to take
    } anchor;
    tetra_burst burst;
    // the timeslots followed, from the last synchronization message
    uint32_t next_slot;   // the point the next one's training sequence would start if it were a synchronization burst
    uint32_t done;        // the last one followed, so that an anchor taken late does not bring it again
    uint32_t colour;
    uint8_t slot, frame;  // that one's: timeslot 0 - 3, frame 1 - 18
    uint16_t unanchored;  // slots since the last synchronization message; TETRA_LOST and up: none followed
    uint32_t slots, aach; // timeslots with their training sequence seen; ... and their access assignment read
    int16_t usage[4];     // timeslots 1 - 4: TETRA_USE_...
    int16_t seen[4];      // ... each one's last reading
    tetra_block queue[TETRA_QUEUE];
    volatile uint8_t head, tail; // blocks put by the search, taken by the decoding
    uint32_t overflowed;         // blocks lost to a full queue
} tetra_rx;

void tetra_rx_init(tetra_rx *rx);
// Searches the samples; a burst complete is left in rx->burst, rx->ready set
void tetra_rx_samples(tetra_rx *rx, const int16_t *x, int n);
// The burst's blocks decoded into result (kept between bursts: the cell's colour code); interruptible, slow
bool tetra_burst_decode(const tetra_burst *burst, tetra_rx_result *result); // true: a new synchronization message
// One block of rx->queue decoded into result, if one waits: true. Its messages read, or its speech frames.
// Interruptible, slow
bool tetra_queue_decode(tetra_rx *rx, tetra_rx_result *result);
// ... which then places the timeslots (from any task, between two tetra_burst_decode() at least a few ms apart)
void tetra_rx_anchor(tetra_rx *rx, uint32_t point, const tetra_sync_info *sync);

#endif
