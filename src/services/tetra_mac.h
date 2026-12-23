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
 * OpenDMR, service: TETRA signalling, downlink (tetra_mac.c): the MAC PDUs of a decoded block, their LLC and MLE
 * headers, and the call control (CMCE) messages that say who is calling whom. From ETSI EN 300 392-2 V3.8.1. Bits one
 * per byte. Short data and status messages are only counted, their contents not read.
 */
#ifndef TETRA_MAC_H
#define TETRA_MAC_H

#include <stdint.h>

enum { TETRA_CALL_NONE, TETRA_CALL_SETUP, TETRA_CALL_TALKING, TETRA_CALL_QUIET, TETRA_CALL_ENDED };

typedef struct {
    // the last call seen
    uint32_t to;   // the address the message went to (a group's in a group call); 0: not given
    uint32_t from; // the calling or transmitting party; 0: not given
    uint16_t call_id;
    uint8_t state; // TETRA_CALL_...
    // counted
    uint32_t pdus;      // MAC-RESOURCE PDUs with an address
    uint32_t cmce;      // ... holding a call control message
    uint32_t data;      // ... of them short data or status
    uint32_t encrypted; // PDUs encrypted on air
    uint32_t fragments; // messages in several blocks (only their start is read)
} tetra_calls;

// The n bits of a block that passed its CRC (268: SCH/F; 124: SCH/HD, STCH)
void tetra_mac_block(tetra_calls *calls, const uint8_t *bits, int n);

#endif
