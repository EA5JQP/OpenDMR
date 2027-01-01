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
 * OpenDMR, service: the messages of an FT8 contact (#716): whose a received one is, and the standard ones to send.
 * No hardware here: ft8/c/msg_test.c.
 */

#ifndef DM32_FT8_MSG_H
#define DM32_FT8_MSG_H

#include <stdbool.h>

#include "ft8_demod.h"

#define FT8_CALL 12 // a callsign, its end

typedef enum {
    FT8_MSG_CQ,      // CQ MINE GRID
    FT8_MSG_GRID,    // THEIRS MINE GRID
    FT8_MSG_REPORT,  // THEIRS MINE -10
    FT8_MSG_RREPORT, // THEIRS MINE R-10
    FT8_MSG_RR73,
    FT8_MSG_73,
    FT8_MSG_KINDS
} ft8_msg_kind_t;

// a station's callsign: letters, digits and '/', a letter and a digit at least, not a locator or RR73
bool ft8_msg_is_call(const char *word);
// who sent a received message; false: it doesn't say
bool ft8_msg_sender(const char *message, char call[FT8_CALL]);
// the one that usually follows a received message, mine: our callsign
ft8_msg_kind_t ft8_msg_answer(const char *message, const char *mine);
// grid: "" without one; theirs: "" for a CQ only; report: -30 .. 30. false: this kind can't be made of them
bool ft8_msg_compose(ft8_msg_kind_t kind, const char *mine, const char *grid, const char *theirs, int report,
                     char out[FT8_TEXT]);

#endif
