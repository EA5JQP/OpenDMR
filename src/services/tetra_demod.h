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

#define TETRA_RING    512 // samples of phase kept: a synchronization burst is ~360
#define TETRA_TIMINGS 16
#define TETRA_FIR     16

typedef struct {
    uint32_t syncs;    // synchronization training sequences found
    uint32_t bsch;     // ... with their synchronization message decoded
    uint32_t sysinfo;  // ... and the cell's SYSINFO
    bool have_sync, have_cell;
    tetra_sync_info sync; // the last of each
    tetra_cell_info cell;
} tetra_rx_result;

typedef struct {
    int16_t x[TETRA_FIR];          // the last samples, a circle
    uint32_t phase[TETRA_RING];    // the equalized samples summed; wraps
    uint32_t n;                    // samples taken
    uint32_t last[TETRA_TIMINGS];  // each timing's phase a symbol ago (9 x)
    int16_t step[TETRA_TIMINGS][19]; // its last phase steps, a circle
    uint32_t signs[TETRA_TIMINGS]; // their signs, newest in bit 0
    uint32_t point;                // grid points taken
    uint32_t best_point, best_metric; // a training sequence seen, not yet decoded (best_metric UINT32_MAX: none)
    int32_t best_offset;              // its phase step offset
    tetra_rx_result result;
} tetra_rx;

void tetra_rx_init(tetra_rx *rx);
void tetra_rx_samples(tetra_rx *rx, const int16_t *x, int n);

#endif
