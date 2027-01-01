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
 * OpenDMR, screen: FT8 (ft8_screen.h). Over the list the frequency, what places the 15 s slots, the signal and how long
 * the last decode took; the messages, the newest slot's first, a line between slots; under them the selected one's
 * slot (UTC), audio frequency and DT.
 *
 * UP / DOWN select, LEFT / RIGHT and the knob change between the 2 m and 70 cm FT8 frequencies (the digits type
 * another), the left key: a slot starts now (for without a GPS, pressed at second 00, 15, 30 or 45).
 *
 * The receiver runs while the page is open (ft8_radio.h, by the channel's CODEPLUG_FT8): USB, its RAM the vocoder's
 * overlay.
 *
 * Transmitting, only while Radio options' SSB TX is on: the PTT shows the messages to answer the selected one with
 * (ft8_msg.h; LEFT / RIGHT and the knob set the report), the PTT or the left key chooses one, and it goes once, in
 * the next slot that is ours (the one after theirs, then every other). The PTT or back gives it up. Our callsign is
 * the radio name, our locator the radio's position's (the GPS's or the one typed).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util.h"
#include "widgets.h"
#include "draw.h"
#include "fonts.h"
#include "codeplug.h"
#include "datetime.h"
#include "freq_entry.h"
#include "list_screen.h"
#include "radio.h"
#include "sound.h"
#include "ft8_radio.h"
#include "ft8_msg.h"
#include "ft8_tx.h"
#include "ssb_tx.h"
#include "position.h"
#include "systime.h"
#include "lock_screen.h"
#include "ft8_screen.h"

#define POLL_MS  250
#define HEAD_Y   LIST_VIEW_TOP
#define HEAD_H   46
#define ROWS_Y   (HEAD_Y + HEAD_H)
#define PITCH    22
#define DETAIL_Y (WIDGET_BOTTOM_BAR_TOP - 20)
#define ROWS     ((DETAIL_Y - ROWS_Y - 2) / PITCH)
#define RX_ONLY  0x04 // codeplug_channel_t flag4
#define NO_ECO   0x20 // libre_dmr_flag1

// A transmission (ms)
#define ARMED_POLL_MS 20
#define START_MS      450   // keyed so far into the slot: the message starts 0.5 s into it
#define DECODE_MS     1000  // ... or so much later, waiting for the last slot's decode (the receiver stops)
#define LATE_MS       1500  // past this the slot is missed: the next one
#define SENDING_MS    12800 // the PTT released
#define REFUSED_MS    600   // not on the air by then: the radio refused
#define NOTICE_MS     3000
#define REPORT_MIN    (-24)
#define REPORT_MAX    20

static const uint32_t usual[] = {14417400, 43217400}; // 10 Hz
#define USUAL ((int)(sizeof(usual) / sizeof(usual[0])))

static codeplug_channel_t channel;
static ft8_entry_t entry_shown; // the one drawn (not on the UI task's stack)
static ft8_radio_state_t state; // as shown
static bool running;
static int16_t dbm;
static int first;

static enum {
    TX_IDLE,
    TX_PICK,
    TX_ARMED,
    TX_SENDING
} tx_state;
static struct {
    ft8_msg_kind_t kinds[FT8_MSG_KINDS]; // offered
    int count;
    int at;
    int report;
    char mine[FT8_CALL];
    char grid[7];
    char theirs[FT8_CALL]; // "": a CQ only
    bool reply;            // their_ms holds: our slots are the other ones from theirs
    uint32_t their_ms;
    uint32_t at_ms; // ARMED: the slot's start; SENDING: when keyed
    char message[FT8_TEXT];
} tx;
static text_id_t notice;
static uint32_t notice_at; // 0: none

static void tune(uint32_t frequency)
{
    memset(&channel, 0, sizeof(channel));
    memset(channel.name, 0xFF, sizeof(channel.name));
    channel.mode = CODEPLUG_MODE_USB;
    channel.rx_freq = frequency;
    channel.tx_freq = frequency;
    channel.rx_tone = CODEPLUG_CSS_NONE;
    channel.tx_tone = CODEPLUG_CSS_NONE;
    channel.flag4 = ssb_tx_enabled ? 0 : RX_ONLY;
    channel.libre_dmr_flag1 = NO_ECO;
    channel.not_in_codeplug_flag = 0x01 | CODEPLUG_FT8;
}

static const codeplug_channel_t *radio_channel(void)
{
    return &channel;
}

static void step_frequency(int steps)
{
    int at = (steps > 0) ? -1 : USUAL; // from a typed one to the first or the last

    for (int i = 0; i < USUAL; i++) {
        if (usual[i] == channel.rx_freq) {
            at = i;
        }
    }
    at = (at + steps) % USUAL;
    tune(usual[(at < 0) ? (at + USUAL) : at]);
}

static uint32_t entry_now(void)
{
    return channel.rx_freq;
}

static bool entry_set(uint32_t frequency)
{
    if (!codeplug_frequency_is_valid(frequency)) {
        ui_key_beep(SOUND_ERROR);
        return false;
    }
    tune(frequency);
    return true;
}

static const freq_entry_t entry = {TEXT_FT8, entry_now, entry_set};

static int kept(void)
{
    return running ? (int)MIN(state.heard, (uint32_t)FT8_RADIO_HISTORY) : 0;
}

static void clamp(int32_t *selected)
{
    *selected = CLAMP(*selected, 0, MAX(kept() - 1, 0));
    first = CLAMP(first, (int)*selected - (ROWS - 1), (int)*selected);
    first = MAX(first, 0);
}

static void say(text_id_t id)
{
    notice = id;
    notice_at = systime_get_ms() | 1u;
    ui_key_beep(SOUND_ERROR);
}

// the radio name's first word, our locator from our own position ("" without one); false: no callsign there
static bool station(void)
{
    char name[9];
    size_t n = 0;
    int32_t latitude, longitude;

    codeplug_get_radio_name(name);
    for (; (n < (sizeof(name) - 1)) && (name[n] != '\0') && (name[n] != ' '); n++) {
        tx.mine[n] = ((name[n] >= 'a') && (name[n] <= 'z')) ? (char)(name[n] - 'a' + 'A') : name[n];
    }
    tx.mine[n] = '\0';
    tx.grid[0] = '\0';
    if (position_own(&latitude, &longitude)) {
        position_locator(tx.grid, latitude, longitude);
        tx.grid[4] = '\0';
    }
    return ft8_msg_is_call(tx.mine);
}

static bool composed(int i, char out[FT8_TEXT])
{
    static uint8_t tones[FT8_TX_SYMBOLS]; // only whether FT8 carries it (a compound callsign may not fit)

    return ft8_msg_compose(tx.kinds[i], tx.mine, tx.grid, tx.theirs, tx.report, out) && ft8_tx_encode(out, tones);
}

// The PTT: the messages that answer the selected one (or a CQ), the one that usually follows it selected
static void pick(int selected)
{
    char out[FT8_TEXT];
    ft8_msg_kind_t usually = FT8_MSG_CQ;

    if (lock_screen_refuses_tx()) {
        return;
    }
    if (!ssb_tx_enabled) {
        say(TEXT_FT8_NO_SSB_TX);
        return;
    }
    if (!station()) {
        say(TEXT_FT8_NO_CALL);
        return;
    }
    if (radio_tx_check() != RADIO_TX_OK) {
        say(TEXT_FT8_REFUSED);
        return;
    }
    // the slots are known by a time, a key, or something decoded
    if ((state.slot_ms == 0) || (!state.slot.locked && (state.slot.time == FT8_TIME_NONE))) {
        say(TEXT_FT8_NO_SLOT);
        return;
    }
    tx.theirs[0] = '\0';
    tx.reply = false;
    if ((kept() > 0) && ft8_radio_message(selected, &entry_shown) &&
        ft8_msg_sender(entry_shown.message.text, tx.theirs)) {
        if (strcmp(tx.theirs, tx.mine) == 0) {
            tx.theirs[0] = '\0';
        } else {
            tx.reply = true;
            tx.their_ms = entry_shown.ms;
            usually = ft8_msg_answer(entry_shown.message.text, tx.mine);
        }
    }
    tx.report = -10;
    tx.count = 0;
    tx.at = 0;
    for (int k = 0; k < FT8_MSG_KINDS; k++) {
        tx.kinds[tx.count] = (ft8_msg_kind_t)k;
        if (composed(tx.count, out)) {
            if (k == (int)usually) {
                tx.at = tx.count;
            }
            tx.count++;
        }
    }
    if (tx.count == 0) {
        say(TEXT_FT8_NO_CALL);
        return;
    }
    tx_state = TX_PICK;
}

// The next start that is ours, from now: any slot for a CQ, for a reply the other ones from theirs
static void next_slot(void)
{
    uint32_t now = systime_get_ms();
    int32_t since = (int32_t)(now - state.slot_ms);
    int32_t k = (since / 15000) - 2;

    for (;; k++) {
        uint32_t at = state.slot_ms + (uint32_t)(k * 15000);

        if ((int32_t)(at + LATE_MS / 2 - now) < 0) {
            continue;
        }
        if (tx.reply) {
            int32_t apart = (int32_t)(at - tx.their_ms);
            int32_t slots = (apart + ((apart < 0) ? -7500 : 7500)) / 15000;

            if ((slots & 1) == 0) {
                continue;
            }
        }
        tx.at_ms = at;
        return;
    }
}

static void arm(void)
{
    if (!composed(tx.at, tx.message)) {
        tx_state = TX_IDLE;
        return;
    }
    next_slot();
    tx_state = TX_ARMED;
    ui_timer_start(ARMED_POLL_MS);
}

static void give_up(void)
{
    if (tx_state == TX_SENDING) {
        radio_transmit(false);
        radio_ft8_tx(NULL); // refused, say: not for a later keying
    }
    tx_state = TX_IDLE;
}

// The timer while a transmission waits or goes; true: the screen to be drawn again
static bool transmission(void)
{
    static uint8_t tones[FT8_TX_SYMBOLS];
    uint32_t now = systime_get_ms();
    int32_t in = (int32_t)(now - tx.at_ms);

    if (tx_state == TX_SENDING) {
        if ((in >= SENDING_MS) || ((in >= REFUSED_MS) && !radio_is_transmitting())) {
            if (in < SENDING_MS) {
                say(TEXT_FT8_REFUSED);
            }
            give_up();
            return true;
        }
        return false;
    }
    if ((tx_state != TX_ARMED) || (in < START_MS) || (ft8_radio_busy() && (in < DECODE_MS))) {
        return false;
    }
    if (in >= LATE_MS) {
        next_slot();
        return true;
    }
    if (!ssb_tx_enabled || (radio_tx_check() != RADIO_TX_OK) || !ft8_tx_encode(tx.message, tones)) {
        say(TEXT_FT8_REFUSED);
        tx_state = TX_IDLE;
        return true;
    }
    radio_ft8_tx(tones);
    radio_transmit(true);
    tx.at_ms = now;
    tx_state = TX_SENDING;
    return true;
}

// The keys while a message is chosen, waits or goes
static bool tx_keys(const ui_event_t *ev)
{
    bool press = (ev->type == UI_EVENT_KEY_PRESS);
    bool step = press || (ev->type == UI_EVENT_KEY_REPEAT);
    int report = 0;

    if (ev->key == UI_KEY_RED) { // back as everywhere: let go, and held to the home screen (leave() gives up)
        if ((ev->type == UI_EVENT_KEY_RELEASE) && !ev->long_press) {
            give_up();
            return true;
        }
        if (ev->type == UI_EVENT_KEY_LONG) {
            list_handle_back(ev);
        }
        return false;
    }
    if (tx_state != TX_PICK) {
        if (press && (ev->key == UI_KEY_PTT)) {
            give_up();
            return true;
        }
        return false;
    }
    if (press && ((ev->key == UI_KEY_PTT) || (ev->key == UI_KEY_GREEN))) {
        arm();
        return true;
    }
    if (step && ((ev->key == UI_KEY_UP) || (ev->key == UI_KEY_DOWN))) {
        tx.at = CLAMP(tx.at + ((ev->key == UI_KEY_DOWN) ? 1 : -1), 0, tx.count - 1);
        return true;
    }
    if (ev->type == UI_EVENT_ROTARY) {
        report = ev->steps;
    } else if (step && ((ev->key == UI_KEY_LEFT) || (ev->key == UI_KEY_RIGHT))) {
        report = (ev->key == UI_KEY_RIGHT) ? 1 : -1;
    }
    tx.report = CLAMP(tx.report + report, REPORT_MIN, REPORT_MAX);
    return report != 0;
}

// true: something shown changed; the selection stays on its message as others come, the top one stays the top one
static bool poll(int32_t *selected)
{
    static ft8_radio_state_t now; // not on the UI task's stack
    bool on = ft8_radio_running();
    int16_t signal = (int16_t)radio_signal_dbm();

    ft8_radio_state(&now);
    bool changed = (on != running) || (signal != dbm) || (now.heard != state.heard) || (now.slots != state.slots) ||
                   (now.slot.time != state.slot.time) || (now.slot.locked != state.slot.locked);

    if (on && running && (now.heard > state.heard) && (*selected > 0)) {
        *selected += (int32_t)(now.heard - state.heard);
        first += (int)(now.heard - state.heard);
    }
    running = on;
    dbm = signal;
    memcpy(&state, &now, sizeof(state));
    clamp(selected);
    return changed;
}

static void enter(void *arg)
{
    (void)arg;
    tune((channel.rx_freq == 0) ? usual[0] : channel.rx_freq); // receive only unless SSB TX is on now
    tx_state = TX_IDLE;
    notice_at = 0;
    ui_timer_start(POLL_MS);
}

static void leave(void)
{
    give_up(); // the page left or covered: nothing goes
    ui_timer_stop();
}

static bool handle(const ui_event_t *ev)
{
    int32_t *selected = ui_state();
    bool press = (ev->type == UI_EVENT_KEY_PRESS);
    bool step = press || (ev->type == UI_EVENT_KEY_REPEAT);

    if (ev->type == UI_EVENT_TIMER) {
        bool changed = transmission();

        changed = poll(selected) || changed;
        if (notice_at && ((systime_get_ms() - notice_at) >= NOTICE_MS)) {
            notice_at = 0;
            changed = true;
        }
        changed = changed || (tx_state == TX_ARMED) || (tx_state == TX_SENDING); // the seconds
        ui_timer_start((tx_state == TX_ARMED) ? ARMED_POLL_MS : POLL_MS);
        return changed;
    }
    if (tx_state != TX_IDLE) {
        return tx_keys(ev);
    }
    if (press && (ev->key == UI_KEY_PTT)) {
        pick((int)*selected);
        return true;
    }
    if (ev->type == UI_EVENT_ROTARY) {
        step_frequency(ev->steps);
        return true;
    }
    if (step && ((ev->key == UI_KEY_LEFT) || (ev->key == UI_KEY_RIGHT))) {
        step_frequency((ev->key == UI_KEY_RIGHT) ? 1 : -1);
        return true;
    }
    if (step && ((ev->key == UI_KEY_UP) || (ev->key == UI_KEY_DOWN))) {
        *selected += (ev->key == UI_KEY_DOWN) ? 1 : -1;
        clamp(selected);
        return true;
    }
    if (press && (ev->key == UI_KEY_GREEN)) {
        ft8_radio_sync();
        return false;
    }
    if (press && (ui_key_digit(ev->key) >= 0)) {
        ui_push(&freq_entry_screen, (void *)&entry);
        (void)freq_entry_screen.handle(ev); // its first digit
        return false;
    }
    list_handle_back(ev);
    return false;
}

static const char *time_source(void)
{
    switch (state.slot.time) {
        case FT8_TIME_GPS:
            return text(TEXT_FT8_TIME_GPS);
        case FT8_TIME_GPS_NOFIX:
            return text(TEXT_FT8_TIME_NOFIX);
        case FT8_TIME_SYNC:
            return text(TEXT_FT8_TIME_MANUAL);
        default:
            return text(state.slot.locked ? TEXT_FT8_TIME_SIGNALS : TEXT_FT8_TIME_SEARCH);
    }
}

static void draw_head(void)
{
    char line[40];
    int32_t right = FB_WIDTH - WIDGET_SAFE;

    snprintf(line, sizeof(line), "%lu.%03lu", (unsigned long)(channel.rx_freq / 100000u),
             (unsigned long)((channel.rx_freq / 100u) % 1000u));
    draw_text(WIDGET_SAFE, HEAD_Y + 1, line, &font_roboto24_bold, FONT_ALIGN_LEFT, THEME_COLOUR_TEXT);
    draw_text(WIDGET_SAFE, HEAD_Y + 27, running ? time_source() : "", &font_roboto14, FONT_ALIGN_LEFT,
              state.slot.locked ? THEME_COLOUR_RX : THEME_COLOUR_TEXT_LABEL);
    snprintf(line, sizeof(line), "%d dBm", (int)dbm);
    draw_text(right, HEAD_Y + 3, line, &font_roboto17, FONT_ALIGN_RIGHT, THEME_COLOUR_TEXT_DIM);
    if (running && (state.slots > 0)) {
        uint32_t cs = (state.decode_us + 5000u) / 10000u;

        snprintf(line, sizeof(line), "%s %lu.%02lu s", text(TEXT_FT8_DECODE), (unsigned long)(cs / 100u),
                 (unsigned long)(cs % 100u));
        draw_text(right, HEAD_Y + 27, line, &font_roboto14, FONT_ALIGN_RIGHT, THEME_COLOUR_TEXT_LABEL);
    }
}

static void draw_detail(void)
{
    const ft8_message_t *m = &entry_shown.message;
    char line[48], when[12] = "";
    int tenths = (m->dt_ms + ((m->dt_ms < 0) ? -50 : 50)) / 100;

    if (entry_shown.utc != 0) {
        datetime_fields_t t;

        datetime_to_fields(entry_shown.utc, &t);
        snprintf(when, sizeof(when), "%02u:%02u:%02u", t.hour, t.minute, t.second);
    }
    snprintf(line, sizeof(line), "%s   %u Hz   DT %c%d.%d s", when, (unsigned)m->freq_hz, (tenths < 0) ? '-' : '+',
             ((tenths < 0) ? -tenths : tenths) / 10, ((tenths < 0) ? -tenths : tenths) % 10);
    draw_text(WIDGET_SAFE, DETAIL_Y, line, &font_roboto14, FONT_ALIGN_LEFT, THEME_COLOUR_TEXT_LABEL);
}

// Over the list while one is chosen
static void draw_choices(void)
{
    char out[FT8_TEXT];

    for (int i = 0; i < tx.count; i++) {
        int32_t y = ROWS_Y + 1 + (i * PITCH);

        if (i == tx.at) {
            draw_fill_rect(0, y, FB_WIDTH, PITCH, THEME_COLOUR_ACCENT);
        }
        if (composed(i, out)) {
            draw_text_fitted(WIDGET_SAFE, y + 2, out, &font_roboto17, FB_WIDTH - (2 * WIDGET_SAFE), THEME_COLOUR_TEXT);
        }
    }
}

// In the detail's place: what waits or goes, or why not
static void draw_tx_line(void)
{
    char line[64];
    int32_t in = (int32_t)(systime_get_ms() - tx.at_ms);

    if (tx_state == TX_PICK) {
        snprintf(line, sizeof(line), "%s %+d", text(TEXT_FT8_REPORT), tx.report);
    } else if (tx_state == TX_ARMED) {
        snprintf(line, sizeof(line), "%s %s  %ld s", text(TEXT_FT8_NEXT), tx.message,
                 (long)((in < START_MS) ? ((START_MS + 999 - in) / 1000) : 0));
    } else if (tx_state == TX_SENDING) {
        snprintf(line, sizeof(line), "%s %s", text(TEXT_FT8_SENDING), tx.message);
    } else {
        snprintf(line, sizeof(line), "%s", text(notice));
    }
    draw_text_fitted(WIDGET_SAFE, DETAIL_Y, line, &font_roboto14, FB_WIDTH - (2 * WIDGET_SAFE),
                     (tx_state == TX_PICK) ? THEME_COLOUR_TEXT_LABEL : THEME_COLOUR_TX);
}

static void draw(void)
{
    char line[16];
    int selected = (int)*ui_state();
    int count = kept();
    uint32_t slot = 0;

    snprintf(line, sizeof(line), "%d/%d", selected + 1, count);
    bars_draw_title(text(TEXT_FT8), (count > 0) ? line : NULL);
    draw_head();
    separator_draw(0, ROWS_Y - 1, FB_WIDTH);
    if (tx_state == TX_PICK) {
        bars_hint_t choose = {BARS_KEY_MENU, text(TEXT_FT8_SEND), 0};
        bars_hint_t set = {BARS_KEY_ARROWS_KNOB, text(TEXT_FT8_REPORT), BARS_ARROW_LEFT | BARS_ARROW_RIGHT};
        bars_hint_t no = {BARS_KEY_BACK, text(TEXT_UI_BACK), 0};

        draw_choices();
        draw_tx_line();
        bars_draw_hints(&choose, &set, &no);
        return;
    }
    if (count == 0) {
        draw_text(WIDGET_SAFE, ROWS_Y + 12, text(TEXT_FT8_WAITING), &font_roboto17, FONT_ALIGN_LEFT,
                  THEME_COLOUR_TEXT_DIM);
    }
    for (int r = 0; (r < ROWS) && ((first + r) < count); r++) {
        int32_t y = ROWS_Y + 1 + (r * PITCH);
        bool on = (first + r) == selected;

        if (!ft8_radio_message(first + r, &entry_shown)) {
            break;
        }
        if (on) {
            draw_fill_rect(0, y, FB_WIDTH, PITCH, THEME_COLOUR_ACCENT);
        }
        if ((r > 0) && (entry_shown.utc != slot)) {
            draw_hline(WIDGET_SAFE, y, FB_WIDTH - (2 * WIDGET_SAFE), THEME_COLOUR_TEXT_DIM);
        }
        slot = entry_shown.utc;
        draw_text_fitted(WIDGET_SAFE, y + 2, entry_shown.message.text, &font_roboto17, FB_WIDTH - (2 * WIDGET_SAFE),
                         (!on && (strncmp(entry_shown.message.text, "CQ ", 3) == 0)) ? THEME_COLOUR_RX
                                                                                     : THEME_COLOUR_TEXT);
    }
    if ((tx_state != TX_IDLE) || notice_at) {
        draw_tx_line();
    } else if ((count > 0) && ft8_radio_message(selected, &entry_shown)) {
        draw_detail();
    }
    if (tx_state != TX_IDLE) {
        bars_hint_t stop = {BARS_KEY_BACK, text(TEXT_FT8_STOP), 0};

        bars_draw_hints(NULL, NULL, &stop);
        return;
    }

    bars_hint_t left = {BARS_KEY_MENU, text(TEXT_FT8_SYNC), 0};
    bars_hint_t middle = {BARS_KEY_ARROWS_KNOB, "MHz", BARS_ARROW_LEFT | BARS_ARROW_RIGHT};
    bars_hint_t right = {BARS_KEY_BACK, text(TEXT_UI_BACK), 0};

    bars_draw_hints(&left, &middle, &right);
}

const ui_screen_t ft8_screen = {
    .enter = enter,
    .leave = leave,
    .handle = handle,
    .draw = draw,
    .channel = radio_channel,
};
