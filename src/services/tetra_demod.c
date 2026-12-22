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
 * OpenDMR, service: TETRA downlink receive (tetra_demod.h). Clause numbers: ETSI EN 300 392-2 V3.8.1.
 */
#include <string.h>
#include "tetra_demod.h"

// A turn of the phase: the equalizer's output summed (sum(x * taps) >> 14) over 19200 is one at 600 of its counts a
// kHz, and on the grid the phase is 9 times that
#define TURN      (19200 * 9)
#define EIGHTH    2400 // pi / 4, after the division by 9
#define SYMBOL    16   // grid points
#define STS_STEPS (TETRA_STS_BITS / 2)
#define SB1_STEPS (TETRA_SB1_BITS / 2)
#define BB_STEPS  15
#define BKN2_STEPS (TETRA_HD_BITS / 2)
#define BKN2_FROM (STS_STEPS + BB_STEPS) // symbols from the sequence's first (table 9.9)
#define LIMIT     (STS_STEPS * 2200u * 2200u) // a loose limit (weak signals): the CRCs tell

// The receive equalizer for the HR_C7000's discriminator path at 32 kHz, Q14, the newest sample's first: M17Forge's
// (MIT, platform/hrc7000/dmr_glue.c). It inverts the discriminator
static const int16_t TAPS[TETRA_FIR] = {691, -2510, 4512, -4832, 2921,  3821, -13069, 17,
                                        3362, -3634, 3119, -1440, 297, 285,  -305,   128};

// (9.11) as phase steps in eighths of a turn (table 5.1: 00: 1, 01: 3, 11: -3, 10: -1), and their signs
static const int8_t STS_STEP[STS_STEPS] = {-3, 1, 1, 3, -1, 3, -3, 1, -3, -1, -1, 3, -3, 1, 1, 3, -1, 3, -3};
#define STS_SIGNS 0x45745u // bit 0 the last step's sign

void tetra_rx_init(tetra_rx *rx)
{
    memset(rx, 0, sizeof(*rx));
    rx->best_metric = UINT32_MAX;
}

static int32_t wrap(int32_t d, int32_t turn)
{
    while (d > turn / 2) {
        d -= turn;
    }
    while (d <= -turn / 2) {
        d += turn;
    }
    return d;
}

// The phase at a grid point, 9 x
static uint32_t phase_at(const tetra_rx *rx, uint32_t point)
{
    uint32_t i = point / 9, f = point % 9;
    uint32_t a = rx->phase[i % TETRA_RING];

    return 9 * a + f * (rx->phase[(i + 1) % TETRA_RING] - a);
}

// The phase step of the symbol ending at grid point at, the offset taken out
static int32_t step_at(const tetra_rx *rx, uint32_t at, int32_t offset)
{
    int32_t d = wrap((int32_t)(phase_at(rx, at) - phase_at(rx, at - SYMBOL)), TURN) / 9;

    return wrap(d - offset, 8 * EIGHTH);
}

// The soft bits of count symbols, the first one ending at grid point first: a dibit's first bit is 1 for a step
// backwards, its second for more than a quarter turn
static void soft_bits(const tetra_rx *rx, uint32_t first, int count, int32_t offset, int8_t *soft)
{
    int32_t sum = 0;

    // the offset again, from the whole block: how far its steps are from the nearest of the four
    for (int k = 0; k < count; k++) {
        int32_t d = step_at(rx, first + (uint32_t)k * SYMBOL, offset);

        sum += d - (d < -2 * EIGHTH ? -3 : d < 0 ? -1 : d < 2 * EIGHTH ? 1 : 3) * EIGHTH;
    }
    offset += sum / count;
    for (int k = 0; k < count; k++) {
        int32_t d = step_at(rx, first + (uint32_t)k * SYMBOL, offset);
        int32_t size = d < 0 ? -d : d;
        int32_t back = -d;

        if (size > 2 * EIGHTH) { // past a quarter turn: nearer half a turn, less sure of the direction
            back = d < 0 ? 4 * EIGHTH - size : -(4 * EIGHTH - size);
        }
        soft[2 * k] = (int8_t)(back / 40);
        soft[2 * k + 1] = (int8_t)((size - 2 * EIGHTH) / 40);
    }
}

// The burst around the training sequence that ends at rx->best_point: its two blocks. 19 symbols do not place a weak
// burst exactly, so a block that fails is tried a few grid points either side
static void decode(tetra_rx *rx)
{
    static const int8_t NEAR[] = {0, -1, 1, -2, 2, -3, 3};
    uint32_t first = rx->best_point - (STS_STEPS - 1) * SYMBOL; // the sequence's first symbol
    int8_t soft[TETRA_HD_BITS];
    tetra_sync_info sync;
    tetra_cell_info cell;

    rx->result.syncs++;
    for (unsigned i = 0; i < sizeof(NEAR); i++) {
        soft_bits(rx, first + (uint32_t)NEAR[i] - SB1_STEPS * SYMBOL, SB1_STEPS, rx->best_offset, soft);
        if (tetra_bsch_decode(soft, &sync)) {
            rx->result.sync = sync;
            rx->result.have_sync = true;
            rx->result.bsch++;
            break;
        }
    }
    if (!rx->result.have_sync) { // block 2 needs the cell's colour code
        return;
    }
    const tetra_sync_info *s = &rx->result.sync;
    uint32_t colour = tetra_colour(s->mcc, s->mnc, s->colour_code);

    for (unsigned i = 0; i < sizeof(NEAR); i++) {
        soft_bits(rx, first + (uint32_t)NEAR[i] + BKN2_FROM * SYMBOL, BKN2_STEPS, rx->best_offset, soft);
        if (tetra_sysinfo_decode(soft, colour, &cell)) {
            rx->result.cell = cell;
            rx->result.have_cell = true;
            rx->result.sysinfo++;
            break;
        }
    }
}

// A timing whose last 19 steps look like the sequence: how far they are from it, the offset between taken out
static void candidate(tetra_rx *rx, uint32_t point, int timing)
{
    uint32_t oldest = point / SYMBOL + 1; // in the circle
    int32_t error[STS_STEPS], sum = 0;
    uint32_t metric = 0;

    for (int k = 0; k < STS_STEPS; k++) {
        error[k] = wrap(rx->step[timing][(oldest + (uint32_t)k) % STS_STEPS] - STS_STEP[k] * EIGHTH, 8 * EIGHTH);
        sum += error[k];
    }
    sum /= STS_STEPS;
    for (int k = 0; k < STS_STEPS; k++) {
        int32_t e = error[k] - sum;

        e = e > 4 * EIGHTH ? 4 * EIGHTH : e < -4 * EIGHTH ? -4 * EIGHTH : e;
        metric += (uint32_t)(e * e);
    }
    if ((metric < LIMIT) && (metric < rx->best_metric)) {
        rx->best_metric = metric;
        rx->best_point = point;
        rx->best_offset = sum;
    }
}

static int ones(uint32_t x)
{
    int n = 0;

    for (; x; x &= x - 1) {
        n++;
    }
    return n;
}

static void grid_point(tetra_rx *rx, uint32_t point)
{
    static const uint32_t mask = (1u << STS_STEPS) - 1;
    int timing = (int)(point % SYMBOL);
    uint32_t now = phase_at(rx, point);
    int32_t d = wrap((int32_t)(now - rx->last[timing]), TURN) / 9;

    rx->last[timing] = now;
    rx->step[timing][(point / SYMBOL) % STS_STEPS] = (int16_t)d;
    rx->signs[timing] = ((rx->signs[timing] << 1) | (d < 0)) & mask;
    if (ones(rx->signs[timing] ^ STS_SIGNS) <= 4) {
        candidate(rx, point, timing);
    }
    // decoded once the burst's last bit is in, and no better timing can still come
    if ((rx->best_metric != UINT32_MAX) &&
        (point - rx->best_point >= (BKN2_FROM + BKN2_STEPS - STS_STEPS) * SYMBOL + 4)) {
        decode(rx);
        rx->best_metric = UINT32_MAX;
    }
}

void tetra_rx_samples(tetra_rx *rx, const int16_t *x, int n)
{
    while (n--) {
        int32_t sum = 0;

        rx->x[rx->n % TETRA_FIR] = *x++;
        for (int j = 0; j < TETRA_FIR; j++) {
            sum += TAPS[j] * rx->x[(rx->n - (uint32_t)j) % TETRA_FIR];
        }
        rx->phase[rx->n % TETRA_RING] = rx->phase[(rx->n - 1) % TETRA_RING] + (uint32_t)(sum >> 14);
        rx->n++;
        // the grid up to the sample before this one (the interpolation needs the next)
        while (rx->n >= 2 && rx->point < 9 * (rx->n - 1)) {
            grid_point(rx, rx->point++);
        }
    }
}
