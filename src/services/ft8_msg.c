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
 * OpenDMR, service: FT8's messages (ft8_msg.h, #716).
 */

#include <stdio.h>
#include <string.h>

#include "ft8_msg.h"

static bool letter(char c)
{
    return (c >= 'A') && (c <= 'Z');
}

static bool digit(char c)
{
    return (c >= '0') && (c <= '9');
}

bool ft8_msg_is_call(const char *word)
{
    size_t n = strlen(word);
    bool letters = false;
    bool digits = false;

    if ((n < 3) || (n >= FT8_CALL) || (strcmp(word, "RR73") == 0)) {
        return false;
    }
    if ((n == 4) && letter(word[0]) && letter(word[1]) && digit(word[2]) && digit(word[3])) {
        return false; // a locator
    }
    for (size_t i = 0; i < n; i++) {
        if (letter(word[i])) {
            letters = true;
        } else if (digit(word[i])) {
            digits = true;
        } else if (word[i] != '/') {
            return false;
        }
    }
    return letters && digits;
}

// the next word of *at, without the <> of a hashed callsign; false: no more
static bool word(const char **at, char out[FT8_TEXT])
{
    const char *p = *at;
    size_t n = 0;

    while (*p == ' ') {
        p++;
    }
    for (; (*p != '\0') && (*p != ' '); p++) {
        if ((*p != '<') && (*p != '>') && (n < (FT8_TEXT - 1))) {
            out[n++] = *p;
        }
    }
    out[n] = '\0';
    *at = p;
    return n != 0;
}

bool ft8_msg_sender(const char *message, char call[FT8_CALL])
{
    const char *at = message;
    char first[FT8_TEXT], next[FT8_TEXT];

    if (!word(&at, first) || !word(&at, next)) {
        return false;
    }
    // "CQ DX K1ABC FN42": the word after CQ may say whom it calls
    if ((strcmp(first, "CQ") == 0) && !ft8_msg_is_call(next) && !word(&at, next)) {
        return false;
    }
    if (!ft8_msg_is_call(next)) {
        return false;
    }
    memcpy(call, next, strlen(next) + 1);
    return true;
}

ft8_msg_kind_t ft8_msg_answer(const char *message, const char *mine)
{
    const char *at = message;
    char first[FT8_TEXT], last[FT8_TEXT] = "", next[FT8_TEXT];
    char sender[FT8_CALL];

    if (!ft8_msg_sender(message, sender) || !word(&at, first)) {
        return FT8_MSG_CQ;
    }
    if (strcmp(first, mine) != 0) { // a CQ, or a contact of others: our locator to its sender
        return FT8_MSG_GRID;
    }
    while (word(&at, next)) {
        memcpy(last, next, sizeof(last));
    }
    if ((strcmp(last, "73") == 0) || (strcmp(last, "RR73") == 0) || (strcmp(last, "RRR") == 0)) {
        return (last[1] == '3') ? FT8_MSG_CQ : FT8_MSG_73;
    }
    if (last[0] == 'R') {
        return FT8_MSG_RR73;
    }
    if ((last[0] == '+') || (last[0] == '-')) {
        return FT8_MSG_RREPORT;
    }
    return FT8_MSG_REPORT; // their locator, or nothing
}

bool ft8_msg_compose(ft8_msg_kind_t kind, const char *mine, const char *grid, const char *theirs, int report,
                     char out[FT8_TEXT])
{
    char end[8];
    int n;

    if (!ft8_msg_is_call(mine) || ((kind != FT8_MSG_CQ) && !ft8_msg_is_call(theirs)) || (report < -30) ||
        (report > 30)) {
        return false;
    }
    switch (kind) {
        case FT8_MSG_CQ:
        case FT8_MSG_GRID:
            snprintf(end, sizeof(end), "%.4s", grid);
            break;
        case FT8_MSG_REPORT:
        case FT8_MSG_RREPORT:
            snprintf(end, sizeof(end), "%s%c%02d", (kind == FT8_MSG_RREPORT) ? "R" : "", (report < 0) ? '-' : '+',
                     (report < 0) ? -report : report);
            break;
        case FT8_MSG_RR73:
            snprintf(end, sizeof(end), "RR73");
            break;
        case FT8_MSG_73:
            snprintf(end, sizeof(end), "73");
            break;
        default:
            return false;
    }
    n = snprintf(out, FT8_TEXT, "%s %s%s%s", (kind == FT8_MSG_CQ) ? "CQ" : theirs, mine, end[0] ? " " : "", end);
    return (n > 0) && (n < FT8_TEXT);
}
