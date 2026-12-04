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
 * OpenDMR: drawing in true colour (paint.h).
 */

#include "framebuffer.h"
#include "panel.h"
#include "util.h"
#include "paint.h"

uint16_t paint_rgb(uint32_t rgb888)
{
    return panel_rgb888_to_native(rgb888);
}

// Native colours are byte swapped BGR565: mixed per channel after swapping
uint16_t paint_mix(uint16_t a, uint16_t b, int32_t t)
{
    uint16_t x = __builtin_bswap16(a);
    uint16_t y = __builtin_bswap16(b);
    int32_t r = ((int32_t)((x >> 11) & 0x1F) * (256 - t) + (int32_t)((y >> 11) & 0x1F) * t) >> 8;
    int32_t g = ((int32_t)((x >> 5) & 0x3F) * (256 - t) + (int32_t)((y >> 5) & 0x3F) * t) >> 8;
    int32_t bl = ((int32_t)(x & 0x1F) * (256 - t) + (int32_t)(y & 0x1F) * t) >> 8;

    return __builtin_bswap16((uint16_t)((r << 11) | (g << 5) | bl));
}

void paint_fill(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t colour, int32_t alpha)
{
    int32_t y0 = MAX(y, fb_strip_top());
    int32_t y1 = MIN(y + h, fb_strip_bottom());

    if (alpha >= FB_ALPHA_OPAQUE) {
        fb_fill(x, y0, x + w, y1, colour);
        return;
    }
    for (int32_t yy = y0; yy < y1; yy++) {
        for (int32_t xx = x; xx < (x + w); xx++) {
            fb_blend_pixel(xx, yy, colour, alpha);
        }
    }
}

void paint_vgradient(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t top, uint16_t bottom)
{
    int32_t y0 = MAX(y, fb_strip_top());
    int32_t y1 = MIN(y + h, fb_strip_bottom());

    for (int32_t yy = y0; yy < y1; yy++) {
        fb_fill(x, yy, x + w, yy + 1, paint_mix(top, bottom, (h > 1) ? (((yy - y) * 256) / (h - 1)) : 0));
    }
}

// Coverage (0 - 256) of a corner pixel whose centre is dx, dy (in quarter pixels) from the corner's centre, for a
// radius r_q (quarter pixels): full inside r - 0.5 px, none outside r + 0.5 px, linear in the squared distance between
static int32_t corner_coverage(int32_t dx_q, int32_t dy_q, int32_t r_q)
{
    int32_t d2 = (dx_q * dx_q) + (dy_q * dy_q);
    int32_t inner = (r_q - 2) * (r_q - 2);
    int32_t outer = (r_q + 2) * (r_q + 2);

    if (d2 <= inner) {
        return 256;
    }
    if (d2 >= outer) {
        return 0;
    }
    return ((outer - d2) * 256) / (outer - inner);
}

void paint_round_rect_cols(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint16_t colour, int32_t alpha,
                           int32_t clip_x0, int32_t clip_x1)
{
    int32_t y0 = MAX(y, fb_strip_top());
    int32_t y1 = MIN(y + h, fb_strip_bottom());
    int32_t cx0 = MAX(x, clip_x0);
    int32_t cx1 = MIN(x + w, clip_x1);

    r = MIN(r, MIN(w, h) / 2);
    for (int32_t yy = y0; yy < y1; yy++) {
        // the row's distance into a corner (0: none), in quarter pixels from the corner's centre
        int32_t dy = 0;

        if (yy < (y + r)) {
            dy = ((y + r) - yy) * 4 - 2;
        } else if (yy >= (y + h - r)) {
            dy = (yy - (y + h - r)) * 4 + 2;
        }
        for (int32_t xx = cx0; xx < cx1; xx++) {
            int32_t cover = 256;

            if (dy != 0) {
                int32_t dx = 0;

                if (xx < (x + r)) {
                    dx = ((x + r) - xx) * 4 - 2;
                } else if (xx >= (x + w - r)) {
                    dx = (xx - (x + w - r)) * 4 + 2;
                }
                if (dx != 0) {
                    cover = corner_coverage(dx, dy, r * 4);
                }
            }
            if (cover > 0) {
                fb_blend_pixel(xx, yy, colour, (alpha * cover) >> 8);
            }
        }
    }
}

void paint_round_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint16_t colour, int32_t alpha)
{
    paint_round_rect_cols(x, y, w, h, r, colour, alpha, 0, FB_WIDTH);
}

#define METER_GREEN     0x34C759
#define METER_YELLOW    0xFFCC00
#define METER_RED       0xFF3B30
#define METER_YELLOW_AT 154 // 60 % of the scale

uint16_t paint_meter_colour(int32_t pos)
{
    static uint16_t green, yellow, red;

    if (green == 0) {
        green = paint_rgb(METER_GREEN);
        yellow = paint_rgb(METER_YELLOW);
        red = paint_rgb(METER_RED);
    }
    pos = CLAMP(pos, 0, 256);
    if (pos < METER_YELLOW_AT) {
        return paint_mix(green, yellow, (pos * 256) / METER_YELLOW_AT);
    }
    return paint_mix(yellow, red, ((pos - METER_YELLOW_AT) * 256) / (256 - METER_YELLOW_AT));
}

void paint_meter_bar(int32_t x, int32_t y, int32_t w, int32_t h, int32_t lit, int32_t unlit_alpha)
{
    if ((y + h <= fb_strip_top()) || (y >= fb_strip_bottom()) || (w <= 0)) {
        return;
    }
    for (int32_t i = 0; i < w; i++) {
        uint16_t c = paint_meter_colour((i * 256) / w);

        paint_fill(x + i, y, 1, h, c, (i < lit) ? FB_ALPHA_OPAQUE : unlit_alpha);
    }
}
