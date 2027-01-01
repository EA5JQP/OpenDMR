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

// FT8 reception (#716): the SSB receiver's audio into the decoder (ssb_radio.h's sink), each 15 s slot decoded in a
// task below the receivers', the messages of the last one kept. It runs on a USB / LSB channel with CODEPLUG_FT8, its
// RAM the FT8 overlay (vocoder.h). Where the slots are: ft8_slot.h
#ifndef DM32_FT8_RADIO_H
#define DM32_FT8_RADIO_H

#include <stdbool.h>
#include <stdint.h>

#include "ft8_demod.h"
#include "ft8_slot.h"
#include "ssb_radio.h"

#define FT8_RADIO_MESSAGES 32 // of a slot
#define FT8_RADIO_HISTORY  64 // kept, of the last slots

typedef struct {
    ft8_message_t message;
    uint32_t utc; // its slot's start (datetime_now()'s seconds), 0: the clock not set
    uint32_t ms;  // and as systime_get_ms()'s, for a reply's slot
} ft8_entry_t;

typedef struct {
    uint32_t slots;     // decoded
    uint32_t lost;      // overwritten before their decode ended
    uint32_t asked;     // full: more than decoded + lost, and the one decoding, were skipped
    uint32_t decode_us; // the last decode, with what preempted it
    uint32_t decode_us_max;
    uint32_t stack_free;  // the decode task's, bytes never used
    int count;            // messages of the last slot decoded
    uint32_t heard;       // messages since the receiver's start
    ft8_slot_info_t slot; // where the slots are
    uint32_t slot_ms;     // one slot's start, systime_get_ms()'s; 0: none yet
} ft8_radio_state_t;

extern const ssb_radio_sink_t ft8_radio_sink;
extern volatile bool ft8_radio_no_gps; // over the cable, for testing: the GPS's time not used

bool ft8_radio_running(void);
void ft8_radio_sync(void); // a slot starts now
bool ft8_radio_busy(void); // a slot is being decoded
// A transmission on the FT8 channel: the receiver stops and starts again, the messages and the slots kept. The caller
// keeps the overlay claimed meanwhile
void ft8_radio_hold(bool on);
void ft8_radio_state(ft8_radio_state_t *state);
// The i-th message kept, 0 the newest slot's first (its strongest); false: no more, or not running
bool ft8_radio_message(int i, ft8_entry_t *entry);

#endif
