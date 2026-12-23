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

// OpenDMR, service: TETRA monitor (tetra_radio.h).
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "systime.h"
#include "trx_spi.h"
#include "vocoder.h"
#include "p25_phy.h"
#include "afrx.h"
#include "tetra_radio.h"
#ifdef TETRA_CODEC
#include "tetra_codec.h"
#include "voice_play.h"
#endif

#define HALF_US 8000 // 256 samples at 32 kHz

#ifdef TETRA_CODEC
#define DECODE_WORDS 1536 // 6 KB: the speech decoder's frames on top of the Viterbi's
#else
#define DECODE_WORDS 768 // 3 KB: the Viterbi's two blocks of metrics and bits ~2 KB
#endif

static tetra_rx rx __attribute__((section(".tetra_bss"))); // in the overlay's RAM while running
// The decoding's task, below the recording's: a burst takes longer to decode than the next half may wait. Its stack in
// the overlay's RAM too, so it is deleted when the receiver stops
static StackType_t decode_stack[DECODE_WORDS] __attribute__((section(".tetra_bss")));
static StaticTask_t decode_tcb;
static TaskHandle_t decoder;
static volatile bool decoding; // the decoder is using the overlay's RAM
static volatile bool stopping;
static tetra_rx_result found;  // the decoder's
static tetra_radio_state state;
static uint32_t first_us, first_halves;
// over the cable: [0] halves, [1] lost, [2] the longest a half took (us), [3] all of them summed (us),
// [4] training sequences, [5] synchronization messages, [6] SYSINFO, [7] bursts dropped, [8] the decoder's stack
// never used (words), [9] timeslots followed, [10] access assignments, [11 - 14] the timeslots' usage, [15] signalling
// blocks, [16] their CRC passed, [17] addressed PDUs, [18] call control messages, [19] blocks lost to a full queue,
// [20] encrypted PDUs, [21] speech frames with their CRC passed, [22] failed; with the speech decoder: [23] frames
// decoded, [24] the longest (us), [25] all of them summed (us), [26] frames dropped, the queue full, [27] blocks of
// silence played for want of a frame, [28] blocks written
volatile uint32_t tetra_debug[29];
static volatile uint32_t halves, busy_max, busy_sum;

#ifdef TETRA_CODEC
#define AUDIO_FRAMES 8        // 240 ms
#define AUDIO_START  4        // 120 ms: a slot brings 60 ms each 57, and none in the 18th frame
#define CALL_GAP_US  600000   // this long without a good block: the call is over

extern uint8_t __tetra_codec_start[], __tetra_codec_end[], __tetra_codec_bss_end[];
extern const uint8_t __tetra_codec_flash[];

static int16_t audio[AUDIO_FRAMES * TETRA_PCM_SAMPLES] __attribute__((section(".tetra_bss")));
static volatile uint32_t underruns, writes;
static int playing = -1; // the timeslot heard
static uint32_t heard_us;

static void audio_frame(const uint8_t *bits, bool bad)
{
    static int16_t spare[TETRA_PCM_SAMPLES]; // decoded all the same: the decoder's state goes on
    int16_t *out = voice_play_frame();
    uint32_t start = systime_get_us();

    tetra_codec_decode(bits, bad, out ? out : spare);
    uint32_t took = systime_get_us() - start;

    tetra_debug[23]++;
    tetra_debug[24] = took > tetra_debug[24] ? took : tetra_debug[24];
    tetra_debug[25] += took;
    if (out) {
        voice_play_put();
    } else {
        tetra_debug[26]++;
    }
}

// One timeslot's call at a time: the first heard, until it falls silent
static void audio_block(const tetra_rx_result *r)
{
    if (!r->speech_frames || (playing >= 0 && playing != r->speech_slot) || (playing < 0 && r->speech_bad)) {
        return;
    }
    if (playing < 0) {
        playing = r->speech_slot;
        tetra_codec_init();
        voice_play_prepare();
    }
    if (!r->speech_bad) {
        heard_us = systime_get_us();
    }
    if (r->speech_frames == 1) {
        audio_frame(r->speech[1], true); // the stolen one
    } else {
        audio_frame(r->speech[0], r->speech_bad);
    }
    audio_frame(r->speech[1], r->speech_bad);
}

static void audio_check(void)
{
    if (playing >= 0 && systime_get_us() - heard_us > CALL_GAP_US) {
        playing = -1;
        voice_play_end();
    }
    tetra_debug[27] = underruns;
    tetra_debug[28] = writes;
}

// Into the RAM the receiver has claimed, then the playback
static void audio_start(void)
{
    static const voice_play_cfg_t cfg = {.frames = audio,
                                         .count = AUDIO_FRAMES,
                                         .frame_samples = TETRA_PCM_SAMPLES,
                                         .start = AUDIO_START,
                                         .underruns = &underruns,
                                         .writes = &writes,
                                         .agc = true};

    memcpy(__tetra_codec_start, __tetra_codec_flash, (size_t)(__tetra_codec_end - __tetra_codec_start));
    memset(__tetra_codec_end, 0, (size_t)(__tetra_codec_bss_end - __tetra_codec_end));
    underruns = writes = 0;
    for (int i = 23; i < 29; i++) {
        tetra_debug[i] = 0;
    }
    playing = -1;
    voice_play_start(&cfg);
}
#endif

static void decode_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100));
        decoding = true;
        while (!stopping && (rx.ready || rx.head != rx.tail)) {
            static tetra_rx_result r; // off the stack; this task's only

            r = found;
            if (rx.ready) {
                if (tetra_burst_decode(&rx.burst, &r)) {
                    tetra_rx_anchor(&rx, rx.burst.point, &r.sync);
                }
                rx.ready = 0;
            }
            bool block = tetra_queue_decode(&rx, &r);
#ifdef TETRA_CODEC
            if (block) {
                audio_block(&r);
            }
#else
            (void)block;
#endif
            taskENTER_CRITICAL();
            found = r;
            taskEXIT_CRITICAL();
            tetra_debug[8] = uxTaskGetStackHighWaterMark(NULL);
        }
#ifdef TETRA_CODEC
        audio_check();
#endif
        decoding = false;
    }
}

static void rx_init(void)
{
    tetra_rx_init(&rx);
}

static void samples(int16_t *x, int n)
{
    tetra_rx_samples(&rx, x, n);
    if ((rx.ready || rx.head != rx.tail) && decoder) {
        xTaskNotifyGive(decoder);
    }
}

#define CARRIER_US 3000000

static uint32_t carrier_good, carrier_us; // the blocks decoded, and when the last one was

static void poll(void)
{
    uint32_t now = systime_get_us(), n = halves, lost = state.lost;

    if (n < 2) {
        first_us = now;
        first_halves = n;
    } else if (now - first_us >= 1000000) { // a second's halves counted against the time
        uint32_t due = (now - first_us) / HALF_US, got = n - first_halves;

        lost += due > got + 1 ? due - got - 1 : 0;
        first_us = now;
        first_halves = n;
    }
    uint32_t good = found.bsch + found.blocks_ok;

    if (good != carrier_good) {
        carrier_good = good;
        carrier_us = now;
    }
    taskENTER_CRITICAL();
    state.found = found;
    state.syncs = rx.syncs;
    state.dropped = rx.dropped;
    state.slots = rx.slots;
    state.aach = rx.aach;
    memcpy(state.usage, rx.usage, sizeof(state.usage));
    state.halves = n;
    state.lost = lost;
    state.busy_us_max = busy_max;
    state.busy_us_sum = busy_sum;
    taskEXIT_CRITICAL();
    tetra_debug[0] = n;
    tetra_debug[1] = lost;
    tetra_debug[2] = busy_max;
    tetra_debug[3] = busy_sum;
    tetra_debug[4] = rx.syncs;
    tetra_debug[5] = found.bsch;
    tetra_debug[6] = found.sysinfo;
    tetra_debug[7] = rx.dropped;
    tetra_debug[9] = rx.slots;
    tetra_debug[10] = rx.aach;
    tetra_debug[15] = found.blocks;
    tetra_debug[16] = found.blocks_ok;
    tetra_debug[17] = found.calls.pdus;
    tetra_debug[18] = found.calls.cmce;
    tetra_debug[19] = rx.overflowed;
    tetra_debug[20] = found.calls.encrypted;
    tetra_debug[21] = found.voice_ok;
    tetra_debug[22] = found.voice_bad;
    for (int i = 0; i < 4; i++) {
        tetra_debug[11 + i] = (uint32_t)rx.usage[i];
    }
}

static const afrx_ops_t ops = {
    .bw = AFREC_BW_FLAT | AFREC_WIDE,
    .overlay = OVERLAY_IDENT, // no code, only the RAM
    .rx_init = rx_init,
    .samples = samples,
    .poll = poll,
    .stats = {.halves = &halves, .busy_us_max = &busy_max, .busy_us_sum = &busy_sum},
};

void tetra_radio_start(void)
{
    // the FD6818 as the DMR receive has it, with the widest filters: a TETRA carrier takes 25 kHz (M17Forge,
    // docs/spec/modem-hrc7000.md 10.5). The next tune writes the chip's tables again
    static const struct {
        uint8_t reg;
        uint16_t value;
    } wide[] = {{0x50, 0xBB20}, {0x48, 0xBBBF},          {0x7E, 0x303F},
                {0x2B, 0x0700}, {0x43, 0x4048 | 0x7E20}, {0x47, 0x6140}};

    taskENTER_CRITICAL();
    memset(&state, 0, sizeof(state));
    memset(&found, 0, sizeof(found));
    taskEXIT_CRITICAL();
    halves = busy_max = busy_sum = 0;
    carrier_good = 0;
    for (unsigned i = 0; i < sizeof(wide) / sizeof(wide[0]); i++) {
        trx_spi_write(wide[i].reg, wide[i].value);
    }
    stopping = false;
    if (afrx_start(&ops) && !decoder) { // the overlay claimed, rx set up
#ifdef TETRA_CODEC
        audio_start();
#endif
        decoder = xTaskCreateStatic(decode_task, "tetra", DECODE_WORDS, NULL, tskIDLE_PRIORITY + 2, decode_stack,
                                    &decode_tcb);
    }
}

void tetra_radio_stop(void)
{
    TaskHandle_t task = decoder;

    stopping = true;
    decoder = NULL; // no more notifications
    if (task) {     // done with the overlay before it goes
        while (decoding) {
            vTaskDelay(1);
        }
        vTaskDelete(task);
#ifdef TETRA_CODEC
        voice_play_stop(); // done with the frames before their RAM goes
#endif
    }
    if (afrx_running(&ops)) {
        afrx_stop();
    }
    taskENTER_CRITICAL();
    state.found.have_sync = false;
    taskEXIT_CRITICAL();
}

// The carrier decoded in the last 3 s: what was heard before it was lost says nothing now
static bool heard(void)
{
    return state.found.have_sync && (systime_get_us() - carrier_us < CARRIER_US);
}

bool tetra_radio_call(tetra_call_t *out)
{
    taskENTER_CRITICAL();
    const tetra_calls *c = &state.found.calls;
    bool on = heard() && (c->state == TETRA_CALL_SETUP || c->state == TETRA_CALL_TALKING) && (c->to || c->from);

    out->to = c->to;
    out->from = c->from;
    taskEXIT_CRITICAL();
    return on;
}

bool tetra_radio_network(uint16_t *mcc, uint16_t *mnc)
{
    taskENTER_CRITICAL();
    bool on = heard();

    *mcc = state.found.sync.mcc;
    *mnc = state.found.sync.mnc;
    taskEXIT_CRITICAL();
    return on;
}

bool tetra_radio_has_codec(void)
{
#ifdef TETRA_CODEC
    return true;
#else
    return false;
#endif
}

void tetra_radio_get(tetra_radio_state *out)
{
    taskENTER_CRITICAL();
    *out = state;
    taskEXIT_CRITICAL();
}
