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
#include "ft8_radio.h"

#define FT8_BSS     __attribute__((section(".ft8_bss"))) // the overlay RAM (ckcpu.ld .ft8_rx), zeroed by start()
#define STACK_WORDS 512 // 2 KB; 532 bytes used by a decode (measured)

extern uint8_t __ft8_ram_start[], __ft8_ram_end[];

volatile bool ft8_radio_test;

static StackType_t stack[STACK_WORDS] FT8_BSS;
static ft8_message_t decoding[FT8_RADIO_MESSAGES] FT8_BSS;
static ft8_message_t kept[FT8_RADIO_MESSAGES] FT8_BSS;
static StaticTask_t tcb;
static TaskHandle_t task;
static ft8_radio_state_t st;
static uint32_t origin, slot; // the slots: the block the first one started at, the one being fed
static volatile bool sync_asked;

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

        vTaskSuspendAll();
        st.decode_us = took;
        if (took > st.decode_us_max) {
            st.decode_us_max = took;
        }
        st.stack_free = free;
        if (n < 0) {
            st.lost++;
        } else {
            memcpy(kept, decoding, (size_t)n * sizeof(kept[0]));
            st.count = n;
            st.slots++;
        }
        (void)xTaskResumeAll();
    }
}

static void stop(void)
{
    vTaskSuspendAll();
    if (task) {
        vTaskDelete(task);
        task = NULL;
    }
    (void)xTaskResumeAll();
}

static void start(void)
{
    stop();
    memset(__ft8_ram_start, 0, (size_t)(__ft8_ram_end - __ft8_ram_start));
    memset(&st, 0, sizeof(st));
    ft8_demod_start();
    origin = 0;
    slot = 0;
    sync_asked = false;
    task = xTaskCreateStatic(decode_task, "ft8", STACK_WORDS, NULL, tskIDLE_PRIORITY + 1, stack, &tcb);
}

static void samples(const int16_t *pcm, int n)
{
    ft8_demod_feed(pcm, n);
    uint32_t blocks = ft8_demod_blocks();

    if (sync_asked) {
        sync_asked = false;
        origin = blocks;
        slot = 0;
    }
    uint32_t first = origin + (slot * 375 + 2) / 4; // a slot is 93.75 blocks

    if (blocks >= first + FT8_SLOT_BLOCKS) {
        st.asked++;
        (void)xTaskNotify(task, first, eSetValueWithOverwrite); // still busy: the newest one next
        slot++;
    }
}

const ssb_radio_sink_t ft8_radio_sink = {
    .overlay = OVERLAY_FT8,
    .start = start,
    .samples = samples,
    .stop = stop,
};

// the overlay is the decoder's only while its task exists
bool ft8_radio_running(void)
{
    return task != NULL;
}

void ft8_radio_sync(void)
{
    sync_asked = true;
}

void ft8_radio_state(ft8_radio_state_t *state)
{
    vTaskSuspendAll();
    memcpy(state, &st, sizeof(*state));
    (void)xTaskResumeAll();
}

bool ft8_radio_message(int i, ft8_message_t *message)
{
    bool ok;

    vTaskSuspendAll(); // the radio task may stop the receiver, whose RAM is then another's
    ok = (task != NULL) && (i >= 0) && (i < st.count);
    if (ok) {
        memcpy(message, &kept[i], sizeof(*message));
    }
    (void)xTaskResumeAll();
    return ok;
}
