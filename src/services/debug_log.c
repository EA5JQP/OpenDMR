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
 * OpenDMR, service: the debug log (debug_log.h). Text is programmed onto erased flash, no erase: a sector is erased
 * only when the ring comes to it. At the start: the newest marked sector (the highest number) and the newest text
 * sector are found, the text goes on at the text sector's first erased byte (text has no 0xFF byte).
 */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"
#include "flash.h"
#include "systime.h"
#include "datetime.h"
#include "debug_log.h"

#define XSTRINGIFY(x) STRINGIFY(x)
#define STRINGIFY(x)  #x
#define LINE_LENGTH      120

static uint32_t next_sector;  // the ring's next sector to take, 0 .. DEBUG_AREA_SECTORS - 1
static uint32_t next_number;  // its number
static uint32_t text_at;      // where the text goes on (raw address); 0: no text sector yet
static bool ready;
static StaticSemaphore_t mutex_buffer;
static SemaphoreHandle_t mutex;

static uint32_t sector_address(uint32_t s)
{
    return DEBUG_AREA_BASE + (s * FLASH_SECTOR_SIZE);
}

// A sector's head: its number and kind, false when it is not one of ours
static bool read_head(uint32_t s, uint32_t *number, char *kind)
{
    uint8_t h[DEBUG_SECTOR_HEAD];

    if (!flash_read_raw(sector_address(s), h, sizeof(h)) || (memcmp(h, "ODLG", 4) != 0)) {
        return false;
    }
    memcpy(number, &h[4], 4);
    *kind = (char)h[8];
    return true;
}

static void make_head(uint8_t *h, char kind)
{
    memset(h, 0, DEBUG_SECTOR_HEAD);
    memcpy(h, "ODLG", 4);
    memcpy(&h[4], &next_number, 4);
    h[8] = (uint8_t)kind;
}

// The next sector of the ring, its head made; the ring moves on
static uint32_t take(char kind, uint8_t *h)
{
    uint32_t address = sector_address(next_sector);

    make_head(h, kind);
    next_sector = (next_sector + 1) % DEBUG_AREA_SECTORS;
    next_number++;
    return address;
}

void debug_log_init(void)
{
    uint32_t newest = 0, newest_text = 0;
    int newest_at = -1, text_sector = -1;

    mutex = xSemaphoreCreateMutexStatic(&mutex_buffer);
    for (uint32_t s = 0; s < DEBUG_AREA_SECTORS; s++) {
        uint32_t number;
        char kind;

        if (!read_head(s, &number, &kind)) {
            continue;
        }
        if ((newest_at < 0) || (number > newest)) {
            newest = number;
            newest_at = (int)s;
        }
        if ((kind == 'T') && ((text_sector < 0) || (number > newest_text))) {
            newest_text = number;
            text_sector = (int)s;
        }
    }
    next_sector = (newest_at < 0) ? 0 : (((uint32_t)newest_at + 1) % DEBUG_AREA_SECTORS);
    next_number = (newest_at < 0) ? 1 : (newest + 1);
    text_at = 0;
    if (text_sector >= 0) {
        uint8_t chunk[64];
        uint32_t at = sector_address(text_sector) + DEBUG_SECTOR_HEAD;
        uint32_t end = sector_address(text_sector) + FLASH_SECTOR_SIZE;

        while ((at < end) && (text_at == 0) && flash_read_raw(at, chunk, sizeof(chunk))) {
            for (uint32_t i = 0; (i < sizeof(chunk)) && ((at + i) < end); i++) {
                if (chunk[i] == 0xFF) {
                    text_at = at + i;
                    break;
                }
            }
            at += sizeof(chunk);
        }
    }
    ready = true;
}

// Bytes onto the text, a new text sector taken (erased, its head written) when this one is full
static void put_text(const char *text, uint32_t length)
{
    while (length > 0) {
        uint32_t room;
        uint32_t n;

        if ((text_at == 0) || ((text_at % FLASH_SECTOR_SIZE) == 0)) {
            uint8_t h[DEBUG_SECTOR_HEAD];
            uint32_t address = take('T', h);

            if (!flash_erase_sector_raw(address) || !flash_program_raw(address, h, sizeof(h))) {
                text_at = 0;
                return;
            }
            text_at = address + DEBUG_SECTOR_HEAD;
        }
        room = FLASH_PAGE_SIZE - (text_at % FLASH_PAGE_SIZE); // within a page
        n = (length < room) ? length : room;
        if (!flash_program_raw(text_at, (const uint8_t *)text, n)) {
            return;
        }
        text_at += n;
        text += n;
        length -= n;
    }
}

static bool lock(void)
{
    if (!ready) {
        return false;
    }
    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        xSemaphoreTake(mutex, portMAX_DELAY);
    }
    return true;
}

static void unlock(void)
{
    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        xSemaphoreGive(mutex);
    }
}

void debug_log_line(const char *file, int line, const char *format, ...)
{
    char text[LINE_LENGTH + 2];
    uint32_t ms = systime_get_ms();
    va_list args;
    int n;

    n = snprintf(text, sizeof(text), "[%lu.%03lu] %s:%d ", (unsigned long)(ms / 1000), (unsigned long)(ms % 1000),
                 file, line);
    if ((n > 0) && (n < LINE_LENGTH)) {
        va_start(args, format);
        vsnprintf(&text[n], (size_t)(LINE_LENGTH - n), format, args);
        va_end(args);
    }
    n = (int)strlen(text);
    for (int i = 0; i < n; i++) {
        if (((uint8_t)text[i] == 0xFF) || (text[i] == '\n')) {
            text[i] = ' '; // 0xFF is erased flash, a line is one line
        }
    }
    text[n++] = '\n';
    if (lock()) {
        put_text(text, (uint32_t)n);
        unlock();
    }
}

void debug_log_start(void)
{
#if defined(GITVERSION)
    const char *version = XSTRINGIFY(GITVERSION);
#else
    const char *version = "?";
#endif

    char clock[40] = "not set";

    if (datetime_is_valid()) {
        datetime_fields_t t;

        datetime_to_fields(datetime_now(), &t);
        snprintf(clock, sizeof(clock), "%04u-%02u-%02u %02u:%02u:%02u UTC", t.year, t.month, t.day, t.hour, t.minute,
                 t.second);
    }
    debug_log("start: OpenDMR %s built %s %s, clock %s", version, __DATE__, __TIME__, clock);
    if (systime_last_reset[0] != 0) {
        debug_log("the last start was a reset of ours: what 0x%lx, %08lx %08lx %08lx %08lx",
                  (unsigned long)systime_last_reset[1], (unsigned long)systime_last_reset[2],
                  (unsigned long)systime_last_reset[3], (unsigned long)systime_last_reset[4],
                  (unsigned long)systime_last_reset[5]);
    }
}

uint32_t debug_log_take_sector(char kind, uint8_t *head)
{
    uint32_t address;

    if (!lock()) {
        return 0;
    }
    address = take(kind, head);
    if ((text_at != 0) && ((text_at - (text_at % FLASH_SECTOR_SIZE)) == address)) {
        text_at = 0; // the ring came round to the text sector: the text goes on in a new one
    }
    unlock();
    return address;
}
