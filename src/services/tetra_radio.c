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

// The TETRA receiver on the radio (#669, tetra_radio.h): afrx's recording at 38.4 kHz, as it comes, into tetra_phy.c;
// what it decoded copied out every few ms for the screen and the cable.

#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "vocoder.h"
#include "afrx.h"
#include "p25_phy.h"
#include "trx.h"
#include "ui.h"
#include "tetra_radio.h"

#define TETRA_BSS __attribute__((section(".tetra_bss"))) // the overlay RAM (ckcpu.ld .tetra_rx), not zeroed

volatile tetra_radio_stats_t tetra_radio_stats;
volatile tetra_result_t tetra_radio_view;
volatile uint32_t tetra_radio_inject_at, tetra_radio_inject_n;

static tetra_phy phy TETRA_BSS;
static uint32_t inject_pos TETRA_BSS;

static void rx_init(void)
{
    tetra_phy_init(&phy);
    inject_pos = 0;
}

static void samples(int16_t *x, int n)
{
    uint32_t inject_n = tetra_radio_inject_n;
    if (inject_n) {
        const int16_t *in = (const int16_t *)tetra_radio_inject_at;
        for (int i = 0; i < n; i++) {
            x[i] = in[inject_pos];
            inject_pos = (inject_pos + 1 < inject_n) ? inject_pos + 1 : 0;
        }
    }
    tetra_phy_samples(&phy, x, n);
}

// every few ms: the result copied out of the overlay
static void poll(void)
{
    tetra_result_t r;
    r.locked = phy.locked;
    r.cell = phy.cell;
    r.stats = phy.stats;
    r.tn = phy.tn;
    r.fn = phy.fn;
    r.mn = phy.mn;
    taskENTER_CRITICAL();
    r.seq = tetra_radio_view.seq;
    if ((r.stats.sync_ok != tetra_radio_view.stats.sync_ok) ||
        (r.stats.sysinfo_ok != tetra_radio_view.stats.sysinfo_ok) || (r.locked != tetra_radio_view.locked)) {
        r.seq++;
    }
    bool changed = (r.seq != tetra_radio_view.seq);
    memcpy((void *)&tetra_radio_view, &r, sizeof(r));
    taskEXIT_CRITICAL();
    if (changed) {
        ui_event_t ev = {.type = UI_EVENT_DATA, .what = UI_DATA_SIGNAL};

        ui_post(&ev); // the screens redraw the cell
    }
}

// the recording's samples until the task reads them (p25_phy.c afrec_ring(): the 1 ms tick writes); 53 ms
#define REC_RING 2048
static int16_t rec_ring[REC_RING] TETRA_BSS;

static const afrx_ops_t ops = {
    .bw = AFREC_BW_FLAT, // no band-pass, no de-emphasis
    .rate = AFREC_38K4,  // the recording as it comes
    .ring = rec_ring,
    .ring_n = REC_RING,
    .overlay = OVERLAY_TETRA,
    .rx_init = rx_init,
    .samples = samples,
    .poll = poll,
    .stats = {
        .halves = &tetra_radio_stats.halves,
        .missed = &tetra_radio_stats.missed,
        .busy_us_max = &tetra_radio_stats.busy_us_max,
        .busy_us_sum = &tetra_radio_stats.busy_us_sum,
    },
};

void tetra_radio_start(void)
{
    taskENTER_CRITICAL();
    memset((void *)&tetra_radio_view, 0, sizeof(tetra_radio_view));
    taskEXIT_CRITICAL();
    trx_wide_baseband(true);
    (void)afrx_start(&ops);
}

void tetra_radio_stop(void)
{
    if (afrx_running(&ops)) {
        afrx_stop();
    }
    trx_wide_baseband(false);
}

void tetra_radio_result(tetra_result_t *out)
{
    taskENTER_CRITICAL();
    memcpy(out, (const void *)&tetra_radio_view, sizeof(*out));
    taskEXIT_CRITICAL();
}

bool tetra_radio_cell(tetra_result_t *out)
{
    if (!afrx_running(&ops)) {
        return false;
    }
    tetra_radio_result(out);
    return out->locked && out->cell.sync_valid;
}
