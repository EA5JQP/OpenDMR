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
 * OpenDMR, service: the ACARS messages kept (acars_store.h, #759). Written by the input task only (acars_store_tick();
 * an erase takes tens of ms), or cleared by the UI task; which pages hold a message is a map in RAM.
 */

#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "flash.h"
#include "datetime.h"
#include "radio.h"
#include "codeplug.h"
#include "acars_radio.h"
#include "acars_store.h"

#define PAGE         FLASH_PAGE_SIZE
#define SECTOR_PAGES (FLASH_SECTOR_SIZE / FLASH_PAGE_SIZE)
#define AT_CRC       30
#define AT_TEXT      32
#define FROM_AIR     1
#define MORE         2
#define CORRECTED    4

_Static_assert((AT_TEXT + ACARS_TEXT_MAX) <= PAGE, "a message fits in a page");

static uint32_t held[ACARS_STORE_MAX / 32]; // the pages with a message
static uint32_t next_seq = 1;
static uint32_t changes;
static uint16_t next;  // the page written next
static uint16_t count;
static bool opened;

static uint32_t address(int page)
{
    return ACARS_STORE_BASE + ((uint32_t)page * PAGE);
}

static bool is_held(int page)
{
    return ((held[page / 32] >> (page % 32)) & 1) != 0;
}

static void hold(int page, bool on)
{
    taskENTER_CRITICAL();
    if (is_held(page) != on) {
        held[page / 32] ^= 1u << (page % 32);
        count = (uint16_t)(on ? (count + 1) : (count - 1));
    }
    taskEXIT_CRITICAL();
}

static uint16_t check_of(const uint8_t *p)
{
    return (uint16_t)(acars_crc(p, AT_CRC) ^ acars_crc(&p[AT_TEXT], PAGE - AT_TEXT));
}

static bool page_ok(const uint8_t *p)
{
    return (p[0] == 'A') && (p[1] == 'C') && (p[28] <= ACARS_TEXT_MAX) &&
           ((p[AT_CRC] | (p[AT_CRC + 1] << 8)) == check_of(p));
}

void acars_store_open(void)
{
    uint8_t head[PAGE];
    uint32_t newest = 0;

    if (opened) {
        return;
    }
    for (int page = 0; page < ACARS_STORE_MAX; page++) {
        uint32_t seq;

        if (!flash_read_raw(address(page), head, 2) || (head[0] != 'A') || (head[1] != 'C') ||
            !flash_read_raw(address(page), head, PAGE) || !page_ok(head)) {
            continue;
        }
        memcpy(&seq, &head[4], 4);
        hold(page, true);
        if (seq >= newest) {
            newest = seq;
            next = (uint16_t)((page + 1) % ACARS_STORE_MAX);
        }
    }
    next_seq = newest + 1;
    opened = true;
}

int acars_store_count(void)
{
    return count;
}

uint32_t acars_store_changes(void)
{
    return changes;
}

bool acars_store_get(int index, acars_record_t *out)
{
    uint8_t p[PAGE];
    int page = -1;

    taskENTER_CRITICAL();
    for (int i = 0, at = next; i < ACARS_STORE_MAX; i++) {
        at = (at + ACARS_STORE_MAX - 1) % ACARS_STORE_MAX;
        if (is_held(at) && (index-- == 0)) {
            page = at;
            break;
        }
    }
    taskEXIT_CRITICAL();
    if ((page < 0) || !flash_read_raw(address(page), p, PAGE) || !page_ok(p)) {
        return false;
    }

    acars_message_t *m = &out->message;
    const uint8_t *t = &p[AT_TEXT];

    memset(out, 0, sizeof(*out));
    out->dbm = (int8_t)p[3];
    memcpy(&out->seq, &p[4], 4);
    memcpy(&out->time, &p[8], 4);
    memcpy(&out->frequency, &p[12], 4);
    m->downlink = (p[2] & FROM_AIR) != 0;
    m->more = (p[2] & MORE) != 0;
    m->corrected = (p[2] & CORRECTED) ? 1 : 0;
    m->mode = p[16];
    m->ack = p[17];
    memcpy(m->label, &p[18], 2);
    m->block = p[20];
    memcpy(m->reg, &p[21], 7);
    m->length = p[28];
    if (m->downlink && (m->length >= 10)) {
        memcpy(m->number, t, 4);
        memcpy(m->flight, &t[4], 6);
        m->length = (uint8_t)(m->length - 10);
        t += 10;
    }
    memcpy(m->text, t, m->length);
    return true;
}

// The page for the next message: its sector erased when it begins one, or when the page isn't blank (stock data, a
// write cut by a power off)
static bool make_room(void)
{
    uint8_t p[PAGE];
    bool blank = flash_read_raw(address(next), p, PAGE);

    for (int i = 0; blank && (i < PAGE); i++) {
        blank = p[i] == 0xFF;
    }
    if (blank && ((next % SECTOR_PAGES) != 0)) {
        return true;
    }
    if (!blank) {
        next = (uint16_t)(((next + SECTOR_PAGES - 1) / SECTOR_PAGES * SECTOR_PAGES) % ACARS_STORE_MAX);
    }
    for (int i = 0; i < SECTOR_PAGES; i++) {
        hold(next + i, false);
    }
    return flash_erase_sector_raw(address(next));
}

bool acars_store_put(acars_record_t *r)
{
    const acars_message_t *m = &r->message;
    uint8_t p[PAGE];
    uint8_t *t = &p[AT_TEXT];

    acars_store_open();
    if (!make_room()) {
        return false;
    }
    r->seq = next_seq++;
    memset(p, 0, sizeof(p));
    p[0] = 'A';
    p[1] = 'C';
    p[3] = (uint8_t)r->dbm;
    memcpy(&p[4], &r->seq, 4);
    memcpy(&p[8], &r->time, 4);
    memcpy(&p[12], &r->frequency, 4);
    p[16] = m->mode;
    p[17] = m->ack;
    memcpy(&p[18], m->label, 2);
    p[20] = m->block;
    memcpy(&p[21], m->reg, strlen(m->reg));
    p[28] = m->length;
    p[2] = (uint8_t)((m->downlink ? FROM_AIR : 0) | (m->more ? MORE : 0) | (m->corrected ? CORRECTED : 0));
    if (m->downlink && (m->flight[0] != '\0')) {
        memcpy(t, m->number, 4);
        memcpy(&t[4], m->flight, 6);
        t += 10;
        p[28] = (uint8_t)(m->length + 10);
    }
    memcpy(t, m->text, m->length);

    uint16_t check = check_of(p);
    p[AT_CRC] = (uint8_t)check;
    p[AT_CRC + 1] = (uint8_t)(check >> 8);

    int page = next;
    next = (uint16_t)((next + 1) % ACARS_STORE_MAX);
    if (!flash_program_raw(address(page), p, PAGE)) {
        return false;
    }
    hold(page, true);
    changes++;
    return true;
}

bool acars_store_clear(void)
{
    bool ok = true;

    for (int s = 0; s < ACARS_STORE_MAX; s += SECTOR_PAGES) {
        bool any = false;

        for (int i = 0; i < SECTOR_PAGES; i++) {
            any = any || is_held(s + i);
            hold(s + i, false);
        }
        if (any && !flash_erase_sector_raw(address(s))) {
            ok = false;
        }
    }
    changes++;
    return ok;
}

void acars_store_tick(void)
{
    acars_record_t r;
    int dbm;

    if (!acars_radio_get(&r.message, &dbm)) {
        return;
    }
    codeplug_channel_t channel;

    r.time = datetime_is_valid() ? datetime_now() : 0;
    r.frequency = radio_get_channel(&channel) ? channel.rx_freq : 0;
    r.dbm = (int8_t)((dbm < -127) ? -127 : ((dbm > 127) ? 127 : dbm));
    (void)acars_store_put(&r);
}
