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

// The FT8 decoder (ft8_demod.c). The audio is fed without a pause into a rolling waterfall of FT8_ROWS blocks of
// 0.16 s; a slot is decoded from its first block once its FT8_SLOT_BLOCKS are in, while the next one is being fed, and
// must be done before the writing comes round to it: FT8_ROWS - FT8_SLOT_BLOCKS blocks (2.7 s). Blocks count from
// ft8_demod_start(); a slot is 93.75 of them, so the slot n of a stream started on one begins at (n * 375 + 2) / 4.
// Feed and decode may be two tasks, the feeding one above; one decode at a time. The arrays are in the FT8 overlay
// (vocoder.h OVERLAY_FT8): claimed and zeroed before ft8_demod_start()
#ifndef DM32_FT8_DEMOD_H
#define DM32_FT8_DEMOD_H

#include <stdint.h>

#define FT8_TEXT        36  // a message's text, its end
#define FT8_SLOT_BLOCKS 93  // of a slot, decoded
#define FT8_ROWS        110 // kept

typedef struct {
    char text[FT8_TEXT];
    int16_t dt_ms;    // the start, against the usual 0.5 s into the slot
    uint16_t freq_hz; // the lowest tone
} ft8_message_t;

void ft8_demod_start(void);                     // a new stream: block 0 next
void ft8_demod_feed(const int16_t *pcm, int n); // 8 kHz audio
uint32_t ft8_demod_blocks(void);                // whole blocks fed
// The messages of the slot starting at block first, the strongest first: how many, or -1 when its rows were
// overwritten (asked or finished too late: nothing of it to be trusted)
int ft8_demod_decode(uint32_t first, ft8_message_t *messages, int max);

#endif
