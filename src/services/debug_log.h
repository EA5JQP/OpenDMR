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

#ifndef DM32_DEBUG_LOG_H
#define DM32_DEBUG_LOG_H

#include <stdint.h>

// The debug log (debug_log.c): lines of text printed into the data flash where something fails, kept through power
// offs, for a radio's owner to send us (tools/debug/debug_log.py). Each line: [seconds since the start] file:line text
//
// The debug area: a ring of sectors below the window, the newest over the oldest, shared with the AMBE capture of a
// test build (rx_capture.c). Each sector starts with 16 bytes: "ODLG", its number (4, LE), what it holds ('T' text,
// 'C' capture). It was erased on the two DM-32s checked; on others it may hold stock data, which this firmware does
// not use: a sector without the mark is taken as free
#define DEBUG_AREA_BASE    0x68C000
#define DEBUG_AREA_SECTORS 80 // to 0x6DC000
#define DEBUG_SECTOR_HEAD  16

void debug_log_init(void);  // after flash_init(): the ring found, the log task made
void debug_log_start(void); // after systime_init() and datetime_init(): the start's lines (version, clock, reset)

// debug_log("format", ...): from any task, real time ones too (not an interrupt): the line is only posted (a queue
// entry of 40 bytes, never waiting; a full queue: dropped and counted), the log task formats it and writes it. So
// the arguments are kept as they are, not formatted: up to DEBUG_LOG_ARGS integers or pointers to text that stays
// (a string literal, a const table: not a buffer on the stack). The format is checked as printf's (32 bits each:
// %d %u %lx %s ...). A line is cut at 120 bytes
#define DEBUG_LOG_ARGS 6

void debug_log_post(const char *file, int line, const char *format, const uintptr_t *args);
static inline void __attribute__((format(printf, 1, 2))) debug_log_check(const char *format, ...)
{
    (void)format;
}
// each argument as an uintptr_t (0 - 6 of them)
#define DEBUG_LOG_N(...)                          DEBUG_LOG_N_(0, ##__VA_ARGS__, 6, 5, 4, 3, 2, 1, 0)
#define DEBUG_LOG_N_(z, a, b, c, d, e, f, n, ...) n
#define DEBUG_LOG_CAT(x, y)                       DEBUG_LOG_CAT_(x, y)
#define DEBUG_LOG_CAT_(x, y)                      x##y
#define DEBUG_LOG_U(x)                            ((uintptr_t)(x))
#define DEBUG_LOG_C0()                            0
#define DEBUG_LOG_C1(a)                           DEBUG_LOG_U(a)
#define DEBUG_LOG_C2(a, b)                        DEBUG_LOG_U(a), DEBUG_LOG_U(b)
#define DEBUG_LOG_C3(a, b, c)                     DEBUG_LOG_C2(a, b), DEBUG_LOG_U(c)
#define DEBUG_LOG_C4(a, b, c, d)                  DEBUG_LOG_C3(a, b, c), DEBUG_LOG_U(d)
#define DEBUG_LOG_C5(a, b, c, d, e)               DEBUG_LOG_C4(a, b, c, d), DEBUG_LOG_U(e)
#define DEBUG_LOG_C6(a, b, c, d, e, f)            DEBUG_LOG_C5(a, b, c, d, e), DEBUG_LOG_U(f)
#define debug_log(format, ...)                                                                                  \
    do {                                                                                                        \
        if (0) {                                                                                                \
            debug_log_check((format), ##__VA_ARGS__);                                                           \
        }                                                                                                       \
        debug_log_post(__FILE_NAME__, __LINE__, (format),                                                       \
                       (const uintptr_t[DEBUG_LOG_ARGS]){                                                       \
                           DEBUG_LOG_CAT(DEBUG_LOG_C, DEBUG_LOG_N(__VA_ARGS__))(__VA_ARGS__)});                 \
    } while (0)

// A whole sector of the ring for the capture: its head (DEBUG_SECTOR_HEAD bytes) put in head; the address to write the
// sector to (flash_write_sector_raw()), 0: none
uint32_t debug_log_take_sector(char kind, uint8_t *head);

#endif
