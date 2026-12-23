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
 * OpenDMR, screen: the TETRA cell (#669, tetra_screen.h). The VFO in use received as a DMR channel marked
 * CODEPLUG_TETRA, receive only: radio_rx.c runs the TETRA receiver (tetra_radio.c) instead of DMR's. Shown: the
 * frequency, then what the cell broadcasts: its network (MCC, MNC) and colour code (SYNC), its location area and main
 * carrier's downlink frequency (SYSINFO), or "no TETRA cell" while nothing is found.
 */

#include <stdio.h>
#include <string.h>
#include "widgets.h"
#include "list_screen.h"
#include "radio.h"
#include "systime.h"
#include "codeplug.h"
#include "vfo_screen.h"
#include "sound.h"
#include "tetra_radio.h"
#include "tetra_screen.h"

#define POLL_MS       200
#define NOTHING_MS    3000 // nothing found by then: "no TETRA cell" (still looking; a SYNC comes every 1.02 s)
#define RX_ONLY       0x04 // codeplug_channel_t flag4
#define BANDWIDTH_25K 0x02

static struct {
    codeplug_channel_t channel; // the VFO received as DMR, marked TETRA, receive only
    tetra_result_t found;
    uint32_t started;
} te;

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
        te.channel = *vfo_screen_vfo(vfo_screen_current());
        te.channel.mode = CODEPLUG_MODE_DMR;
        te.channel.flag4 = (uint8_t)((te.channel.flag4 | RX_ONLY) | BANDWIDTH_25K);
        te.channel.rx_tone = CODEPLUG_CSS_NONE;
        te.channel.tx_tone = CODEPLUG_CSS_NONE;
        te.channel.not_in_codeplug_flag |= CODEPLUG_TETRA;
        memset(&te.found, 0, sizeof(te.found));
        te.started = systime_get_ms();
    }
    ui_timer_start(POLL_MS);
}

static void leave(void)
{
    ui_timer_stop();
}

static const codeplug_channel_t *channel(void)
{
    return &te.channel;
}

static bool handle(const ui_event_t *ev)
{
    if (ev->type == UI_EVENT_TIMER) {
        tetra_result_t r;

        tetra_radio_result(&r);
        bool changed = (r.seq != te.found.seq);
        uint32_t waited = systime_get_ms() - te.started;

        te.found = r;
        ui_timer_start(POLL_MS);
        return changed || (!r.cell.sync_valid && (waited >= NOTHING_MS) && (waited < (NOTHING_MS + POLL_MS)));
    }
    list_handle_back(ev);
    return false;
}

static void row(int index, const char *name, const char *value)
{
    list_view_row_t data = {.icon = ICONS_COUNT, .name = name, .value = value};

    list_view_draw_row(index, &data);
}

static void frequency(char *out, size_t size, uint32_t hz_x10)
{
    snprintf(out, size, "%lu.%05lu", (unsigned long)(hz_x10 / 100000), (unsigned long)(hz_x10 % 100000));
}

static void draw(void)
{
    char value[24];
    const tetra_cell *c = &te.found.cell;

    bars_draw_title("TETRA", NULL);
    frequency(value, sizeof(value), te.channel.rx_freq);
    row(0, text(TEXT_UI_RX), value);
    if (!c->sync_valid) {
        bool nothing = (systime_get_ms() - te.started) >= NOTHING_MS;

        row(1, "", text(nothing ? TEXT_TETRA_NO_CELL : TEXT_TETRA_SEARCHING));
        bars_draw_keys(NULL, text(TEXT_UI_BACK));
        return;
    }
    snprintf(value, sizeof(value), "%u / %u", c->mcc, c->mnc);
    row(1, "MCC / MNC", value);
    snprintf(value, sizeof(value), "%u", c->colour_code);
    row(2, text(TEXT_COLOUR_CODE), value);
    if (c->sysinfo_valid) {
        snprintf(value, sizeof(value), "%u", c->location_area);
        row(3, "LA", value);
        // 21.4.4.1: the main carrier's downlink, 25 kHz steps from the band's base (100 MHz a band), and the offset
        static const int32_t OFFSET_X10[4] = {0, 625, -625, 1250}; // 0, +6.25, -6.25, +12.5 kHz (10 Hz units)
        uint32_t dl = (uint32_t)c->band * 10000000u + (uint32_t)c->main_carrier * 2500u;
        dl = (uint32_t)((int32_t)dl + OFFSET_X10[c->offset & 3]);
        frequency(value, sizeof(value), dl);
        row(4, "DL", value);
    }
    bars_draw_keys(NULL, text(TEXT_UI_BACK));
}

const ui_screen_t tetra_screen = {
    .enter = enter,
    .leave = leave,
    .handle = handle,
    .draw = draw,
    .channel = channel,
};
