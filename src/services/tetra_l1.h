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
 * OpenDMR, service: TETRA lower layer, receive: channel decoding of a block of the downlink and the synchronization
 * message (BSCH). From ETSI EN 300 392-2 V3.8.1 (clause numbers below). Integer only, no state.
 *
 * Bits are one per byte, the first of the standard's numbering first. Soft bits are int8: positive for a 1, the size
 * how sure; +-1 does for hard decisions.
 */
#ifndef TETRA_L1_H
#define TETRA_L1_H

#include <stdbool.h>
#include <stdint.h>

#define TETRA_STS_BITS  38  // the synchronization training sequence (9.4.4.3.4)
#define TETRA_SB1_BITS  120 // synchronization block 1: the bits just before it (9.4.4.2.6)
#define TETRA_BSCH_BITS 60  // its message
#define TETRA_HD_BITS   216 // a half slot block: block 2 of a synchronization burst starts 68 bits after the sequence
#define TETRA_K1_MAX    268 // the longest block's message (SCH/F)
#define TETRA_BB_BITS   30  // the broadcast block of every downlink slot: the access assignment (AACH)
#define TETRA_AACH_BITS 14  // its message

typedef struct {
    uint16_t mcc, mnc;
    uint8_t system_code, colour_code;
    uint8_t timeslot;   // 1 - 4
    uint8_t frame;      // 1 - 18
    uint8_t multiframe; // 1 - 60
    uint8_t sharing;    // 0 continuous, 1 carrier, 2 MCCH, 3 traffic carrier sharing
} tetra_sync_info;

typedef struct {
    uint32_t frequency; // Hz, the main carrier's downlink
    uint16_t main_carrier, location_area, subscriber_class, services; // services: BS service details, 12 bits
} tetra_cell_info;

// The bits of 38 that differ from the synchronization training sequence
int tetra_sts_errors(const uint8_t bits[TETRA_STS_BITS]);

// A block of k coded bits holding k1 message bits (k = 3 (k1 + 20) / 2, the rate 2/3 channels): descrambled with the
// extended colour code (bit i - 1 is e(i)), deinterleaved with step a, Viterbi decoded, its CRC checked. false: the
// CRC failed (out is written all the same)
bool tetra_block_decode(const int8_t *soft, int k1, int k, int a, uint32_t colour, uint8_t *out);

// The other way, for test signals
void tetra_block_encode(const uint8_t *in, int k1, int k, int a, uint32_t colour, uint8_t *out);

// Synchronization block 1 to its message; false: the CRC failed
bool tetra_bsch_decode(const int8_t soft[TETRA_SB1_BITS], tetra_sync_info *info);

// The extended colour code a cell's blocks are scrambled with, from its synchronization message (23.2.1)
uint32_t tetra_colour(uint16_t mcc, uint16_t mnc, uint8_t colour_code);

// The same from its 124 decoded bits; false: the block holds something else
bool tetra_sysinfo_parse(const uint8_t *bits, tetra_cell_info *info);

// A half slot block to the cell's SYSINFO: 1; 0: the block holds something else; -1: the CRC failed
int tetra_sysinfo_decode(const int8_t soft[TETRA_HD_BITS], uint32_t colour, tetra_cell_info *info);

// The access assignment (21.4.7.2): header in bits 13..12, field 1 in 11..6, field 2 in 5..0. Its code corrects but
// has no CRC: the number of bits corrected (up to 3), -1: more are wrong. Noise passes 1 time in 14
int tetra_aach_decode(const int8_t soft[TETRA_BB_BITS], uint32_t colour, uint16_t *message);
void tetra_aach_encode(uint16_t message, uint32_t colour, uint8_t out[TETRA_BB_BITS]);

#endif
