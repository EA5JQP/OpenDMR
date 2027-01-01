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
 * OpenDMR, service: where FT8's 15 s slots are in the received audio (#716). The first of these there is:
 *  - ft8_slot_sync(), a key pressed as a slot starts;
 *  - the GPS's time with a fix;
 *  - the GPS's time without one, which may be wrong;
 *  - the receiver's start, which says nothing.
 * All but the fix's are then moved by what the decodes say (their DT), and while nothing decodes they are tried 3 s
 * apart until something does, going back to the key's or the GPS's place between the others. No RTOS and no hardware here: ft8/c/slot_test.c runs it on the computer.
 */

#ifndef DM32_FT8_SLOT_H
#define DM32_FT8_SLOT_H

#include <stdbool.h>
#include <stdint.h>

#include "ft8_demod.h"

typedef enum {
    FT8_TIME_NONE,
    FT8_TIME_GPS_NOFIX,
    FT8_TIME_SYNC,
    FT8_TIME_GPS
} ft8_time_t;

typedef struct {
    ft8_time_t time; // what places the slots
    bool locked;     // something decoded with them there
    int trim_ms;     // how much later than it says, by the decodes and the search
} ft8_slot_info_t;

typedef struct {
    uint32_t first;    // the slot's first block, for ft8_demod_decode()
    int16_t offset_ms; // the block's start after the slot's: to be added to the messages' DT
    uint16_t phase;    // for ft8_slot_result()
} ft8_slot_t;

void ft8_slot_reset(void);        // a new stream: sample 0
void ft8_slot_sync(uint64_t fed); // a slot starts now, at this sample
// A new stream after a pause (a transmission): what was sample gone is now sample 0, the slots stay where they were
void ft8_slot_resume(uint64_t gone);
// After each feed of the decoder: fed samples so far, blocks ft8_demod_blocks(), the GPS's time (gps: FT8_TIME_GPS,
// FT8_TIME_GPS_NOFIX or FT8_TIME_NONE without it; utc_ms). true: *slot's blocks are all in, decode it
bool ft8_slot_next(uint64_t fed, uint32_t blocks, ft8_time_t gps, uint64_t utc_ms, ft8_slot_t *slot);
// A slot's decode: n messages (0: none), their DT from the slot's start already
void ft8_slot_result(uint16_t phase, const ft8_message_t *messages, int n);
void ft8_slot_info(ft8_slot_info_t *info);

#endif
