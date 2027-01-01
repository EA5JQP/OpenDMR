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
 * OpenDMR, service: FT8 reception (ft8_radio.h, #716).
 */

#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "systime.h"
#include "vocoder.h"
#include "gps.h"
#include "datetime.h"
#include "util.h"
#include "ft8_radio.h"

#define FT8_BSS     __attribute__((section(".ft8_bss"))) // the overlay RAM (ckcpu.ld .ft8_rx), zeroed by start()
#define STACK_WORDS 512                                  // 2 KB; 556 bytes used by a decode (measured)
#define FT8_KEEP    __attribute__((section(".ft8_keep"))) // the overlay's part kept through a transmission
#define KEPT_MARK   0x46543821u                           // the kept part is this receiver's

extern uint8_t __ft8_ram_start[], __ft8_ram_kept_end[], __ft8_ram_end[];

volatile bool ft8_radio_no_gps;

static StackType_t stack[STACK_WORDS] FT8_BSS;
static ft8_message_t decoding[FT8_RADIO_MESSAGES] FT8_BSS;
static ft8_entry_t kept[FT8_RADIO_HISTORY] FT8_KEEP; // a ring, the next one at heard
static uint32_t mark FT8_KEEP;
static volatile bool held; // stopped for a transmission (ft8_radio_hold())
static uint32_t stopped_ms;
static volatile bool decoding_now;
static volatile uint32_t taken_ms_at; // ... and its start, systime_get_ms()'s
static StaticTask_t tcb;
static TaskHandle_t task;
static ft8_radio_state_t st;
static uint64_t fed;                  // samples given to the decoder
static volatile int16_t taken_ms;     // for the slot the decode task has: ft8_slot_t's offset_ms ...
static volatile uint16_t taken_phase; // ... and phase
static volatile bool sync_asked;

// The slot just decoded began 15 s and the decode ago: to the clock's 15 s
static uint32_t slot_utc(void)
{
    return datetime_is_valid() ? (((datetime_now() - 8u) / 15u) * 15u) : 0;
}

static void decode_task(void *arg)
{
    (void)arg;
    for (;;) {
        uint32_t first;

        (void)xTaskNotifyWait(0, 0, &first, portMAX_DELAY);
        uint32_t t0 = systime_get_us();
        int n = ft8_demod_decode(first, decoding, FT8_RADIO_MESSAGES);
        uint32_t took = systime_get_us() - t0;
        uint32_t free = uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t);

        uint32_t utc = slot_utc();

        vTaskSuspendAll();
        st.decode_us = took;
        if (took > st.decode_us_max) {
            st.decode_us_max = took;
        }
        st.stack_free = free;
        if (n < 0) {
            st.lost++;
        } else {
            for (int i = 0; i < n; i++) {
                decoding[i].dt_ms = (int16_t)(decoding[i].dt_ms + taken_ms); // from the slot's start, not the block's
            }
            ft8_slot_result(taken_phase, decoding, n);
            for (int i = n - 1; i >= 0; i--) { // the first one newest
                ft8_entry_t *e = &kept[st.heard++ % FT8_RADIO_HISTORY];

                e->message = decoding[i];
                e->utc = utc;
                e->ms = taken_ms_at;
            }
            st.count = n;
            st.slots++;
        }
        decoding_now = false;
        (void)xTaskResumeAll();
    }
}

static void stop(void)
{
    vTaskSuspendAll();
    if (task) {
        vTaskDelete(task);
        task = NULL;
        stopped_ms = systime_get_ms();
    }
    decoding_now = false;
    (void)xTaskResumeAll();
}

static void start(void)
{
    stop();
    if (held && (mark == KEPT_MARK)) { // after a transmission
        memset(__ft8_ram_kept_end, 0, (size_t)(__ft8_ram_end - __ft8_ram_kept_end));
        ft8_slot_resume(fed + (uint64_t)(systime_get_ms() - stopped_ms) * 8u);
    } else {
        memset(__ft8_ram_start, 0, (size_t)(__ft8_ram_end - __ft8_ram_start));
        memset(&st, 0, sizeof(st));
        ft8_slot_reset();
        mark = KEPT_MARK;
    }
    held = false;
    ft8_demod_start();
    fed = 0;
    sync_asked = false;
    task = xTaskCreateStatic(decode_task, "ft8", STACK_WORDS, NULL, tskIDLE_PRIORITY + 1, stack, &tcb);
}

static void samples(const int16_t *pcm, int n)
{
    uint64_t utc = 0;
    ft8_time_t gps = FT8_TIME_NONE;
    ft8_slot_t slot;

    ft8_demod_feed(pcm, n);
    fed += (uint32_t)n;
    if (!ft8_radio_no_gps) {
        gps_time_t known = gps_utc_ms(&utc);

        gps = (known == GPS_TIME_FIX) ? FT8_TIME_GPS
                                      : ((known == GPS_TIME_ESTIMATE) ? FT8_TIME_GPS_NOFIX : FT8_TIME_NONE);
    }
    vTaskSuspendAll(); // the decode task's ft8_slot_result()
    if (sync_asked) {
        sync_asked = false;
        ft8_slot_sync(fed);
    }
    bool due = ft8_slot_next(fed, ft8_demod_blocks(), gps, utc, &slot);
    (void)xTaskResumeAll();

    if (due) {
        taken_ms = slot.offset_ms;
        taken_phase = slot.phase;
        uint32_t ago = (uint32_t)((fed - (uint64_t)slot.first * 1280u) / 8u); // the first block, 1280 samples each
        uint32_t start_ms = systime_get_ms() - ago - (uint32_t)(int32_t)slot.offset_ms;

        taken_ms_at = start_ms;
        st.slot_ms = (start_ms != 0) ? start_ms : 1u;
        decoding_now = true;
        st.asked++;
        (void)xTaskNotify(task, slot.first, eSetValueWithOverwrite); // still busy: the newest one next
    }
}

const ssb_radio_sink_t ft8_radio_sink = {
    .overlay = OVERLAY_FT8,
    .start = start,
    .samples = samples,
    .stop = stop,
};

// the overlay is the decoder's while its task exists, and through a transmission
bool ft8_radio_running(void)
{
    return (task != NULL) || held;
}

bool ft8_radio_busy(void)
{
    return decoding_now;
}

void ft8_radio_hold(bool on)
{
    held = on;
}

void ft8_radio_sync(void)
{
    sync_asked = true;
}

void ft8_radio_state(ft8_radio_state_t *state)
{
    vTaskSuspendAll();
    memcpy(state, &st, sizeof(*state));
    ft8_slot_info(&state->slot);
    (void)xTaskResumeAll();
}

bool ft8_radio_message(int i, ft8_entry_t *entry)
{
    bool ok;

    vTaskSuspendAll(); // the radio task may stop the receiver, whose RAM is then another's
    ok = ((task != NULL) || held) && (i >= 0) && ((uint32_t)i < MIN(st.heard, (uint32_t)FT8_RADIO_HISTORY));
    if (ok) {
        memcpy(entry, &kept[(st.heard - 1u - (uint32_t)i) % FT8_RADIO_HISTORY], sizeof(*entry));
    }
    (void)xTaskResumeAll();
    return ok;
}
