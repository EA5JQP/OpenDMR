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
 * OpenDMR, service: TETRA speech traffic channel (TCH/S), receive: a timeslot's coded bits to its speech frames. From
 * ETSI EN 300 395-2 V1.3.1 clause 5 (numbers below); the codec that turns a frame into sound is not part of this.
 * Integer only, no state. Bits and soft bits as in tetra_l1.h.
 */
#ifndef TETRA_TCH_H
#define TETRA_TCH_H

#include <stdbool.h>
#include <stdint.h>

#define TETRA_SPEECH_BITS  137 // a frame of 30 ms, in the order of the speech encoder's output (B1 first)
#define TETRA_TCH_BITS     432 // a timeslot: two frames
#define TETRA_TCH_HD_BITS  216 // the second half of a timeslot whose first was stolen for signalling: one frame

// The two blocks of a traffic burst to their frames. false: bad frames (the CRC, which covers both, failed; frames are
// written all the same)
bool tetra_tch_decode(const int8_t soft[TETRA_TCH_BITS], uint32_t colour, uint8_t frames[2][TETRA_SPEECH_BITS]);

// The second block alone, its first half having been stolen: the second frame
bool tetra_tch_half_decode(const int8_t soft[TETRA_TCH_HD_BITS], uint32_t colour, uint8_t frame[TETRA_SPEECH_BITS]);

// The other way, for test signals
void tetra_tch_encode(const uint8_t frames[2][TETRA_SPEECH_BITS], uint32_t colour, uint8_t out[TETRA_TCH_BITS]);
void tetra_tch_half_encode(const uint8_t frame[TETRA_SPEECH_BITS], uint32_t colour, uint8_t out[TETRA_TCH_HD_BITS]);

#endif
