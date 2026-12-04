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

#ifndef DSTAR_RADIO_H
#define DSTAR_RADIO_H

#include <stdbool.h>
#include <stdint.h>

// The D-STAR receiver (dstar/README.md): the HR_C7000's recording of the discriminator (8 kHz) demodulated in
// software (dstar_demod.c: GMSK, 4800 bit/s), the bits into dstar_core.c (the header, voice frames, slow data), the
// AMBE 3600x2400 frames through our vocoder to the speaker through the prompt FIFO. Transmits from the radio's
// callsign to CQCQCQ, simplex. Started by radio.c on a D-STAR channel, once the RF and the modem are set up as for DMR.

typedef struct {
    bool active;   // a call is being received
    bool header;   // its header known (received, or resent in the slow data): the callsigns below
    char my1[9];   // the caller, MY2 its suffix
    char my2[5];
    char ur[9];    // to: "CQCQCQ", a callsign, a reflector command
    char rpt1[9];  // the repeaters ("DIRECT" in simplex)
    char rpt2[9];
    char msg[21];  // the slow data's message ("" none)
} dstar_call_t;

void dstar_radio_start(void);
void dstar_radio_stop(void);
bool dstar_radio_call(dstar_call_t *out); // the call now (false: none)
// Where a transmission goes (NUL terminated, space padded when sent): YOUR ("CQCQCQ", a callsign, a reflector
// command), RPT1 and RPT2 ("DIRECT" simplex; via a repeater or a hotspot: its callsign with the module letter in the
// 8th place, and with 'G' for the gateway), MY2 (the caller's suffix). Simplex to CQCQCQ by default.
typedef struct {
    char your[9], rpt1[9], rpt2[9], my2[5];
} dstar_route_t;
extern dstar_route_t dstar_tx_route;
void dstar_radio_transmit(bool on);       // the PTT
bool dstar_radio_transmitting(void);

// counters, read over the cable
typedef struct {
    uint32_t halves, missed_halves, busy_us_max;
    uint32_t headers, headers_bad, frames, syncs_missed, lost, ends, resent, calls;
    uint32_t voice_frames, voice_errs, pcm_drops, underruns, dec_us_max, demod_syncs, demod_lost; // voice_errs: bits
    // the AMBE frames' Golay codes corrected and C1's parity wrong (48 bits of each frame, as MMDVMHost counts)
} dstar_radio_stats_t;
extern volatile dstar_radio_stats_t dstar_radio_stats;

#endif
