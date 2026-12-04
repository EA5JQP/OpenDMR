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

#include <string.h>
#include "widgets.h"
#include "draw.h"
#include "fonts.h"
#include "util.h"
#include "paint.h"
#include "text.h"
#include "ui.h"

// Menu of docs/ui-design.md (5.6) in the card style (widgets.h): the title on a band as the status bar's, rows of an
// icon on a coloured tile and a name (a value on the right, On / Off as a switch), the selected row on a faint band
// box of the accent colour inside the safe margins, faint lines between the others.
#define ROW_X        (WIDGET_SAFE + 6) // the text in a row
#define ROW_RIGHT    (FB_WIDTH - WIDGET_SAFE - 8)
#define LINE_ALPHA   7 // of FB_ALPHA_OPAQUE: the separators
#define TILE_WIDTH   26
#define TILE_HEIGHT  24
#define TILE_RADIUS  7
#define TILE_GAP     10 // after the tile
#define TITLE_TILE_WIDTH  24
#define TITLE_TILE_HEIGHT 22
#define SWITCH_W     34
#define SWITCH_H     18
#define SWITCH_KNOB  14


// A row's box: the selected one a faint band of the accent colour across the screen (the line above it cleared; the
// text on it in its usual colours), else the background and a faint line along its bottom from the text (the last row
// on the screen: none)
#define SELECTED_ALPHA_DARK  4 // of FB_ALPHA_OPAQUE: the selected band
#define SELECTED_ALPHA_LIGHT 3
static void draw_row_box(int32_t y, int32_t h, bool selected, int32_t line_x, bool line)
{
    draw_fill_rect(0, y, FB_WIDTH, h, THEME_COLOUR_BACKGROUND);
    if (selected) {
        draw_fill_rect(0, y - 1, FB_WIDTH, 1, THEME_COLOUR_BACKGROUND);
        paint_fill(0, y, FB_WIDTH, h, theme_colour(THEME_COLOUR_ACCENT),
                   theme_dark() ? SELECTED_ALPHA_DARK : SELECTED_ALPHA_LIGHT);
    } else if (line) {
        paint_fill(line_x, y + h - 1, FB_WIDTH - WIDGET_SAFE - line_x, 1, theme_colour(THEME_COLOUR_TEXT_DIM),
                   LINE_ALPHA);
    }
}

// The icon white on a tile of its own colour (the same on every theme, as the modes' colours: card.c)
static uint32_t tile_rgb(icons_id_t icon)
{
    static const uint32_t rgb[ICONS_COUNT] = {
        [ICONS_TALKGROUP] = 0x2F80ED,  [ICONS_CONTACT] = 0x2F80ED,  [ICONS_TONE] = 0xBB6BD9,
        [ICONS_SCAN] = 0xF2994A,       [ICONS_TX] = 0xEB5757,       [ICONS_ZONE] = 0xF2994A,
        [ICONS_CHANNEL] = 0x2BB3A3,    [ICONS_SIGNAL] = 0x27AE60,   [ICONS_INFO] = 0x828282,
        [ICONS_SETTINGS] = 0x6C7A89,   [ICONS_HISTORY] = 0x9B51E0,  [ICONS_RADIO_INFO] = 0x27AE60,
        [ICONS_SATELLITE] = 0x5B7CFA,  [ICONS_LOCATION] = 0xEB5757, [ICONS_KEYPAD] = 0x6C7A89,
        [ICONS_CONTACT_ADD] = 0x2F80ED, [ICONS_SLIDERS] = 0x6C7A89, [ICONS_DISPLAY] = 0x2D9CDB,
        [ICONS_SOUND] = 0xE0A800,      [ICONS_LANGUAGE] = 0x2D9CDB, [ICONS_WRENCH] = 0x6C7A89,
        [ICONS_THEME] = 0xBB6BD9,      [ICONS_FM_RADIO] = 0xEB5757, [ICONS_STEREO] = 0xEB5757,
        [ICONS_LOCK] = 0x828282,       [ICONS_MAIL] = 0x2BA3D9,     [ICONS_SQUELCH] = 0x828282,
    };

    return rgb[icon];
}

// The tile at x, centred on a row of height h from y; returns the text's x after it
static int32_t draw_tile(int32_t x, int32_t y, int32_t h, icons_id_t icon)
{
    int32_t ty = y + ((h - TILE_HEIGHT) / 2);

    paint_round_rect(x, ty, TILE_WIDTH, TILE_HEIGHT, TILE_RADIUS, paint_rgb(tile_rgb(icon)), FB_ALPHA_OPAQUE);
    icons_draw(x + ((TILE_WIDTH - ICONS_WIDTH) / 2), ty + ((TILE_HEIGHT - ICONS_SIZE) / 2), icon, THEME_COLOUR_WHITE);
    return x + TILE_WIDTH + TILE_GAP;
}

void list_view_draw_title(const char *title, const char *position)
{
    const font_t *font = &font_roboto17_bold;
    const int32_t text_y = (WIDGET_STATUS_BAR_HEIGHT - font->line_height) / 2;

    band_draw(0, WIDGET_STATUS_BAR_HEIGHT, theme_colour(THEME_COLOUR_PANEL), true);    // the panel, no line
    draw_fill_rect(0, WIDGET_STATUS_BAR_HEIGHT, FB_WIDTH, 2, THEME_COLOUR_BACKGROUND); // as the status bar: 32 rows

    int32_t x = ROW_X;
    uint8_t icon = ui_title_icon();

    if (icon < ICONS_COUNT) { // the item's tile, a size smaller
        int32_t ty = (WIDGET_STATUS_BAR_HEIGHT - TITLE_TILE_HEIGHT) / 2;

        paint_round_rect(x - 2, ty, TITLE_TILE_WIDTH, TITLE_TILE_HEIGHT, TILE_RADIUS - 1, paint_rgb(tile_rgb(icon)),
                         FB_ALPHA_OPAQUE);
        icons_draw(x - 2 + ((TITLE_TILE_WIDTH - ICONS_WIDTH) / 2), ty + ((TITLE_TILE_HEIGHT - ICONS_SIZE) / 2),
                   (icons_id_t)icon, THEME_COLOUR_WHITE);
        x += TITLE_TILE_WIDTH + 6;
    }
    if (title) {
        draw_text(x, text_y, title, font, FONT_ALIGN_LEFT, THEME_COLOUR_PANEL_TEXT);
    }

    if (position) {
        draw_text(FB_WIDTH - WIDGET_SAFE - 4, text_y, position, &font_roboto17, FONT_ALIGN_RIGHT,
                  THEME_COLOUR_PANEL_LABEL);
    }
}

// On / Off as a switch, right aligned at right: the receive colour with the knob on the right, or the dim text colour
// with it on the left
static void draw_switch(int32_t right, int32_t y, bool on)
{
    int32_t x = right - SWITCH_W;
    int32_t kx = on ? (x + SWITCH_W - 2 - SWITCH_KNOB) : (x + 2);

    paint_round_rect(x, y, SWITCH_W, SWITCH_H, SWITCH_H / 2, theme_colour(on ? THEME_COLOUR_RX : THEME_COLOUR_TEXT_DIM),
                     FB_ALPHA_OPAQUE);
    paint_round_rect(kx, y + 2, SWITCH_KNOB, SWITCH_KNOB, SWITCH_KNOB / 2, paint_rgb(0xFFFFFF), FB_ALPHA_OPAQUE);
}

// A switch's value: 1 on, 0 off; -1 not a switch
static int switch_value(const list_view_row_t *data)
{
    if (!data->is_switch || !data->value) {
        return -1;
    }
    return (strcmp(data->value, text(TEXT_ON)) == 0) ? 1 : 0;
}

// Bytes of the UTF-8 character starting with c
static int32_t utf8_length(uint8_t c)
{
    return (((c & 0x80) == 0) ? 1 : (((c & 0xE0) == 0xC0) ? 2 : (((c & 0xF0) == 0xE0) ? 3 : 4)));
}

// At most len bytes of src, and at most size - 1
static void copy_text(char *dst, int32_t size, const char *src, int32_t len)
{
    len = MIN(len, (size - 1));
    memcpy(dst, src, len);
    dst[len] = 0;
}

// The text cut (whole characters) to fit in width pixels
static const char *fit_text(char *buffer, int32_t size, const char *text, const font_t *font, int32_t width)
{
    int32_t len;

    if (font_text_width(font, text) <= width) {
        return text;
    }

    copy_text(buffer, size, text, strlen(text));
    len = strlen(buffer);

    while ((len > 0) && (font_text_width(font, buffer) > width)) {
        do {
            len--;
        } while ((len > 0) && ((buffer[len] & 0xC0) == 0x80));
        buffer[len] = 0;
    }

    return buffer;
}

// Value right aligned at x, with the text entry cursor (an underline) if any
static void draw_value(int32_t x, int32_t y, const list_view_row_t *data, const font_t *font, theme_colour_t colour,
                       theme_colour_t cursor_colour)
{
    char part[48];
    int32_t len, index, before, char_width, total;

    if (data->cursor <= 0) {
        draw_text(x, y, data->value, font, FONT_ALIGN_RIGHT, colour);
        return;
    }

    len = strlen(data->value);
    index = MIN(data->cursor - 1, len);

    copy_text(part, sizeof(part), data->value, index);
    before = font_text_width(font, part);

    if (index < len) {
        copy_text(part, sizeof(part), &data->value[index], MIN(utf8_length(data->value[index]), (len - index)));
        char_width = font_text_width(font, part);
        total = font_text_width(font, data->value);
    } else {
        // after the text: room for one more character
        char_width = font_text_width(font, "0");
        total = font_text_width(font, data->value) + char_width;
    }

    x -= total;
    draw_text(x, y, data->value, font, FONT_ALIGN_LEFT, colour);
    draw_fill_rect(x + before, y + font->line_height - 1, MAX(char_width, 4), 2, cursor_colour);
}

// The width of a value as draw_value() draws it (with room for the cursor after the text)
static int32_t value_width(const list_view_row_t *data, const font_t *font)
{
    int32_t width = font_text_width(font, data->value);

    if ((data->cursor > 0) && ((data->cursor - 1) >= (int32_t)strlen(data->value))) {
        width += font_text_width(font, "0");
    }
    return width;
}

#define NAME_GAP      8 // at least between the name and the value
#define SWATCH_WIDTH  28
#define SWATCH_HEIGHT 18
#define SWATCH_X      (ROW_RIGHT - SWATCH_WIDTH)

void list_view_draw_row(int32_t row, const list_view_row_t *data)
{
    const font_t *font = &font_roboto20;
    int32_t y = LIST_VIEW_TOP + (row * LIST_VIEW_ROW_HEIGHT);
    int32_t text_y = y + ((LIST_VIEW_ROW_HEIGHT - font->line_height) / 2);
    int32_t x = ROW_X;
    theme_colour_t name_colour = (data->dimmed ? THEME_COLOUR_TEXT_DIM : THEME_COLOUR_TEXT);
    theme_colour_t value_colour = THEME_COLOUR_TEXT_LABEL;
    int on = switch_value(data);

    if ((row < 0) || (row >= LIST_VIEW_ROWS)) {
        return;
    }

    draw_row_box(y, LIST_VIEW_ROW_HEIGHT, data->selected,
                 ((data->icon < ICONS_COUNT) ? (ROW_X + TILE_WIDTH + TILE_GAP) : ROW_X), (row < (LIST_VIEW_ROWS - 1)));

    if (data->icon < ICONS_COUNT) {
        x = draw_tile(x, y, LIST_VIEW_ROW_HEIGHT, data->icon);
    }

    // the value first, the name in what is left: a long value (a key combination) a size smaller, then the name too,
    // then the name cut
    int32_t right = ROW_RIGHT - (data->swatch ? (SWATCH_WIDTH + 8) : 0);
    int32_t name_right = right;
    const font_t *name_font = font;

    if (on >= 0) {
        draw_switch(right, y + ((LIST_VIEW_ROW_HEIGHT - SWITCH_H) / 2), (on == 1));
        name_right = right - SWITCH_W - NAME_GAP;
    } else if (data->value) {
        const font_t *value_font = (data->small_value ? &font_roboto17 : font);
        int32_t name_width = (data->name ? font_text_width(font, data->name) : 0);
        int32_t width = value_width(data, value_font);

        if ((x + name_width + NAME_GAP + width) > right) {
            value_font = &font_roboto17;
            width = value_width(data, value_font);
            if ((x + name_width + NAME_GAP + width) > right) {
                name_font = &font_roboto17;
            }
        }
        draw_value(right, text_y + (font->ascent - value_font->ascent), data, value_font, value_colour,
                   THEME_COLOUR_ACCENT);
        name_right = right - width - NAME_GAP;
    }

    if (data->name) {
        char buffer[64];

        draw_text(x, text_y + (font->ascent - name_font->ascent),
                  fit_text(buffer, sizeof(buffer), data->name, name_font, name_right - x), name_font, FONT_ALIGN_LEFT,
                  name_colour);
    }

    if (data->swatch) {
        // the frame, filled later (list_view_fill_swatch())
        int32_t sy = y + ((LIST_VIEW_ROW_HEIGHT - SWATCH_HEIGHT) / 2);
        theme_colour_t frame = THEME_COLOUR_TEXT_LABEL;

        draw_fill_rect(SWATCH_X, sy, SWATCH_WIDTH, 1, frame);
        draw_fill_rect(SWATCH_X, sy + SWATCH_HEIGHT - 1, SWATCH_WIDTH, 1, frame);
        draw_fill_rect(SWATCH_X, sy, 1, SWATCH_HEIGHT, frame);
        draw_fill_rect(SWATCH_X + SWATCH_WIDTH - 1, sy, 1, SWATCH_HEIGHT, frame);
    }
}

void list_view_fill_swatch(int32_t row, uint16_t colour)
{
    int32_t sy = LIST_VIEW_TOP + (row * LIST_VIEW_ROW_HEIGHT) + ((LIST_VIEW_ROW_HEIGHT - SWATCH_HEIGHT) / 2);

    if ((row >= 0) && (row < LIST_VIEW_ROWS)) {
        fb_fill(SWATCH_X + 1, sy + 1, SWATCH_X + SWATCH_WIDTH - 1, sy + SWATCH_HEIGHT - 1, colour);
    }
}

void list_view_draw_row2(int32_t y, const list_view_row_t *data)
{
    const font_t *font = &font_roboto17;
    const font_t *sub_font = &font_roboto14;
    const int32_t name_y = y + 3;
    const int32_t sub_y = name_y + font->line_height;
    int32_t x = ROW_X;
    int32_t right = ROW_RIGHT;
    char buffer[64];

    draw_row_box(y, LIST_VIEW_ROW2_HEIGHT, data->selected,
                 ((data->icon < ICONS_COUNT) ? (ROW_X + TILE_WIDTH + TILE_GAP) : ROW_X),
                 ((y + LIST_VIEW_ROW2_HEIGHT) < WIDGET_BOTTOM_BAR_TOP - 4));

    if (data->icon < ICONS_COUNT) {
        x = draw_tile(x, y, LIST_VIEW_ROW2_HEIGHT, data->icon);
    }

    if (data->value) {
        draw_text(right, y + ((LIST_VIEW_ROW2_HEIGHT - font->line_height) / 2), data->value, font, FONT_ALIGN_RIGHT,
                  THEME_COLOUR_TEXT_LABEL);
        right -= font_text_width(font, data->value) + 8;
    }

    if (data->name) {
        draw_text(x, name_y, fit_text(buffer, sizeof(buffer), data->name, font, right - x), font, FONT_ALIGN_LEFT,
                  (data->dimmed ? THEME_COLOUR_TEXT_DIM : THEME_COLOUR_TEXT));
    }

    if (data->sub) {
        draw_text(x, sub_y, fit_text(buffer, sizeof(buffer), data->sub, sub_font, right - x), sub_font, FONT_ALIGN_LEFT,
                  THEME_COLOUR_TEXT_LABEL);
    }
}

void list_view_draw_text(const char *line1, const char *line2, theme_colour_t colour)
{
    const font_t *font = &font_roboto20;
    const int32_t y = WIDGET_MAIN_TOP + 18;

    if (line1) {
        draw_text(ROW_X, y, line1, font, FONT_ALIGN_LEFT, colour);
    }

    if (line2) {
        draw_text(ROW_X, y + font->line_height + 8, line2, font, FONT_ALIGN_LEFT, colour);
    }
}
