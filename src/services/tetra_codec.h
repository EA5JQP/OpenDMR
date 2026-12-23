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
 * OpenDMR, service: TETRA speech decoder, a frame of 137 bits (tetra_tch.h) to 30 ms of audio. The decoder is ETSI's
 * reference code (EN 300 395-2, the files attached to it), which is not part of OpenDMR and may not be distributed with
 * it: a build of one's own with tools/tetra/fetch_codec.py and make TETRA_CODEC=../tetra/codec. Without it, no audio.
 * Its code, tables and state are loaded into the receiver's RAM (ckcpu.ld .tetra_codec): tetra_radio.c.
 */
#ifndef TETRA_CODEC_H
#define TETRA_CODEC_H

#include <stdbool.h>
#include <stdint.h>
#include "tetra_tch.h"

#define TETRA_PCM_SAMPLES 240 // a frame's, 8 kHz

// Once the codec is loaded, and for a new call
void tetra_codec_init(void);
// bad: the frame did not pass its CRC, or is not there: the decoder fills in
void tetra_codec_decode(const uint8_t bits[TETRA_SPEECH_BITS], bool bad, int16_t pcm[TETRA_PCM_SAMPLES]);

#endif
