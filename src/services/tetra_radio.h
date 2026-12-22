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

// OpenDMR, service: TETRA monitor, receive only (#669, experimental): the recording at 32 kHz, the FD6818's filters
// at their widest, tetra_demod.c. Started by radio_rx.c on a channel marked CODEPLUG_TETRA (tetra_screen.c).
#ifndef TETRA_RADIO_H
#define TETRA_RADIO_H

#include <stdint.h>
#include "tetra_demod.h"

typedef struct {
    tetra_rx_result found;
    uint32_t syncs, dropped; // bursts found; of them not decoded, the decoder busy
    uint32_t slots, aach; // timeslots followed, access assignments read
    int16_t usage[4];     // TETRA_USE_...
    uint32_t halves;      // of 8 ms, read
    uint32_t lost;        // ... and gone by unread
    uint32_t busy_us_max; // the longest a half took
    uint32_t busy_us_sum;
} tetra_radio_state;

void tetra_radio_start(void); // from the radio task, the channel set up as DMR
void tetra_radio_stop(void);
void tetra_radio_get(tetra_radio_state *out);

#endif
