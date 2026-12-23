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

// OpenDMR, screen: TETRA monitor (tetra_screen.h).
#include <stdio.h>
#include "widgets.h"
#include "list_screen.h"
#include "codeplug.h"
#include "vfo_screen.h"
#include "sound.h"
#include "tetra_radio.h"
#include "tetra_screen.h"

#define POLL_MS       500
#define RX_ONLY       0x04 // codeplug_channel_t flag4
#define BANDWIDTH_25K 0x02

static codeplug_channel_t received;

void tetra_screen_open(void)
{
    if (!vfo_screen_is_home()) {
        ui_key_beep(SOUND_ERROR);
        return;
    }
    ui_push(&tetra_screen, (void *)1);
}

static void enter(void *arg)
{
    if (arg != NULL) {
        received = *vfo_screen_vfo(vfo_screen_current());
        received.mode = CODEPLUG_MODE_DMR;
        received.flag4 = (uint8_t)((received.flag4 | RX_ONLY) & ~BANDWIDTH_25K);
        received.rx_tone = CODEPLUG_CSS_NONE;
        received.tx_tone = CODEPLUG_CSS_NONE;
        received.not_in_codeplug_flag |= CODEPLUG_TETRA;
    }
    ui_timer_start(POLL_MS);
}

static void leave(void)
{
    ui_timer_stop();
}

static const codeplug_channel_t *channel(void)
{
    return &received;
}

static void row(int index, const char *name, const char *value)
{
    list_view_row_t data = {.icon = ICONS_COUNT, .name = name, .value = value};

    list_view_draw_row(index, &data);
}

static void draw(void)
{
    char value[32];
    tetra_radio_state s;
    uint32_t hz = received.rx_freq; // 10 Hz units

    tetra_radio_get(&s);
    bars_draw_title("TETRA", NULL);
    snprintf(value, sizeof(value), "%lu.%05lu", (unsigned long)(hz / 100000), (unsigned long)(hz % 100000));
    row(0, "Rx", value);
    if (s.found.have_sync) {
        snprintf(value, sizeof(value), "%u-%u CC%u", s.found.sync.mcc, s.found.sync.mnc, s.found.sync.colour_code);
    } else {
        snprintf(value, sizeof(value), "--");
    }
    row(1, "Network", value);
    if (s.found.have_cell) {
        snprintf(value, sizeof(value), "%u  %lu.%04lu", s.found.cell.location_area,
                 (unsigned long)(s.found.cell.frequency / 1000000),
                 (unsigned long)(s.found.cell.frequency % 1000000 / 100));
    } else {
        snprintf(value, sizeof(value), "--");
    }
    row(2, "LA", value);
    snprintf(value, sizeof(value), "%lu/%lu/%lu", (unsigned long)s.syncs, (unsigned long)s.found.bsch,
             (unsigned long)s.found.sysinfo);
    row(3, "Bursts", value);
    // the processor: the halves' time over the time they span (8 ms each); and the halves lost
    uint32_t load = s.halves ? s.busy_us_sum / (s.halves * 80) : 0;

    snprintf(value, sizeof(value), "%lu%%  lost %lu", (unsigned long)load, (unsigned long)s.lost);
    row(4, "CPU", value);
    // the four timeslots: CC common control, AC assigned, -- free, T and its usage marker
    int n = 0;

    for (int i = 0; i < 4; i++) {
        int use = s.found.have_sync ? s.usage[i] : TETRA_USE_UNKNOWN;
        const char *name = use == TETRA_USE_UNKNOWN    ? "?"
                           : use == TETRA_USE_FREE     ? "--"
                           : use == TETRA_USE_ASSIGNED ? "AC"
                           : use <= 3                  ? "CC"
                                                       : NULL;

        if (name) {
            n += snprintf(value + n, sizeof(value) - (size_t)n, "%s%s", i ? " " : "", name);
        } else {
            n += snprintf(value + n, sizeof(value) - (size_t)n, "%sT%d", i ? " " : "", use);
        }
    }
    row(5, "Slots", value);
    static const char *const state[] = {"", "setup", "talking", "quiet", "ended"};
    const tetra_calls *c = &s.found.calls;

    if (c->state != TETRA_CALL_NONE) {
        snprintf(value, sizeof(value), "%lu %s", (unsigned long)c->to, state[c->state]);
    } else {
        snprintf(value, sizeof(value), "--");
    }
    row(6, "Call", value);
    if (c->state != TETRA_CALL_NONE && c->from) {
        snprintf(value, sizeof(value), "%lu", (unsigned long)c->from);
    } else {
        snprintf(value, sizeof(value), "--");
    }
    row(7, "From", value);
    bars_draw_keys(NULL, text(TEXT_UI_BACK));
}

static bool handle(const ui_event_t *ev)
{
    if (ev->type == UI_EVENT_TIMER) {
        ui_timer_start(POLL_MS);
        return true;
    }
    list_handle_back(ev);
    return false;
}

const ui_screen_t tetra_screen = {
    .enter = enter,
    .leave = leave,
    .handle = handle,
    .draw = draw,
    .channel = channel,
};
