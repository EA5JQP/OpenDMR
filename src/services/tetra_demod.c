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

// the search and the filter run from RAM: the flash is slower
#ifdef __CSKY__
#define HOT __attribute__((section(".staticcode")))
#else
#define HOT
#endif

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
// The symbols of a timeslot from where a synchronization burst's sequence would start (the continuous downlink bursts,
// 9.4.4.2.5 and table 9.9): a normal burst's broadcast block is 7 symbols, its training sequence 11, then 8 more; a
// synchronization burst's is 15
#define SLOT       (255 * SYMBOL)
#define NTS_STEPS  11
#define NTS_AT     15
#define BB1_AT     8
#define BB1_STEPS  7
#define BB2_AT     26
#define BB2_STEPS  8
#define BKN_STEPS  (TETRA_HD_BITS / 2)
#define TETRA_LOST 144 // slots without a synchronization message before they are given up (2 s)
#define NTS_LIMIT  2300u // a training sequence there: root mean square error under this (noise: ~5000)
#define LIMIT     (STS_STEPS * 2200u * 2200u) // a loose limit (weak signals): the CRCs tell

// The receive equalizer for the HR_C7000's discriminator path at 32 kHz, Q14, the newest sample's first: M17Forge's
// (MIT, platform/hrc7000/dmr_glue.c). It inverts the discriminator
static const int16_t TAPS[TETRA_FIR] = {691, -2510, 4512, -4832, 2921,  3821, -13069, 17,
                                        3362, -3634, 3119, -1440, 297, 285,  -305,   128};

// (9.11) as phase steps in eighths of a turn (table 5.1: 00: 1, 01: 3, 11: -3, 10: -1), and their signs
static const int8_t STS_STEP[STS_STEPS] = {-3, 1, 1, 3, -1, 3, -3, 1, -3, -1, -1, 3, -3, 1, 1, 3, -1, 3, -3};
// (9.4.4.3.2) training sequences 1 and 2 of the normal bursts, as phase steps
static const int8_t NTS_STEP[2][NTS_STEPS] = {{-3, 3, 1, 1, -3, -1, -1, 3, -3, 3, 1},
                                              {3, -3, -1, -1, 3, 1, 1, -3, 3, -3, -1}};
#define STS_SIGNS 0x45745u // bit 0 the last step's sign

void tetra_rx_init(tetra_rx *rx)
{
    memset(rx, 0, sizeof(*rx));
    rx->best_metric = UINT32_MAX;
    rx->unanchored = TETRA_LOST;
    for (int i = 0; i < 4; i++) {
        rx->usage[i] = rx->seen[i] = TETRA_USE_UNKNOWN;
    }
}

void tetra_rx_anchor(tetra_rx *rx, uint32_t point, const tetra_sync_info *sync)
{
    rx->anchor.set = 0;
    __asm__ volatile("" ::: "memory");
    rx->anchor.point = point;
    rx->anchor.colour = tetra_colour(sync->mcc, sync->mnc, sync->colour_code);
    rx->anchor.slot = (uint8_t)(sync->timeslot - 1);
    rx->anchor.frame = sync->frame;
    __asm__ volatile("" ::: "memory");
    rx->anchor.set = 1;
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

static void soft_symbol(int32_t d, int8_t *soft)
{
    int32_t size = d < 0 ? -d : d;
    int32_t back = -d;

    if (size > 2 * EIGHTH) { // past a quarter turn: nearer half a turn, less sure of the direction
        back = d < 0 ? 4 * EIGHTH - size : -(4 * EIGHTH - size);
    }
    soft[0] = (int8_t)(back / 40);
    soft[1] = (int8_t)((size - 2 * EIGHTH) / 40);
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
        soft_symbol(step_at(rx, first + (uint32_t)k * SYMBOL, offset), &soft[2 * k]);
    }
}

// The burst around the training sequence that ends at rx->best_point: the bits of its two blocks taken while the
// phase is still kept. 19 symbols do not place a weak burst exactly, so at a few timings
static void take(tetra_rx *rx)
{
    static const int8_t NEAR[TETRA_TRIES] = {0, -1, 1};
    uint32_t first = rx->best_point - (STS_STEPS - 1) * SYMBOL; // the sequence's first symbol

    rx->syncs++;
    if (rx->ready) {
        rx->dropped++;
        return;
    }
    for (int i = 0; i < TETRA_TRIES; i++) {
        uint32_t at = first + (uint32_t)NEAR[i];

        soft_bits(rx, at - SB1_STEPS * SYMBOL, SB1_STEPS, rx->best_offset, rx->burst.sb1[i]);
        soft_bits(rx, at + BKN2_FROM * SYMBOL, BKN2_STEPS, rx->best_offset, rx->burst.bkn2[i]);
    }
    rx->burst.point = first;
    __asm__ volatile("" ::: "memory"); // the bits there before the flag
    rx->ready = 1;
}

static void speech(tetra_rx_result *result, const tetra_block *b, bool good, int frames)
{
    result->speech_frames = (uint8_t)frames;
    result->speech_slot = b->slot;
    result->speech_bad = !good;
    if (good) {
        result->voice_ok += (uint32_t)frames;
    } else {
        result->voice_bad += (uint32_t)frames;
    }
}

bool tetra_queue_decode(tetra_rx *rx, tetra_rx_result *result)
{
    uint8_t bits[TETRA_K1_MAX];

    if (rx->tail == rx->head) {
        return false;
    }
    const tetra_block *b = &rx->queue[rx->tail % TETRA_QUEUE];

    result->speech_frames = 0;
    if (b->halves) { // SCH/HD or STCH (124, 216, 101)
        for (int i = 0; i < 2; i++) {
            const int8_t *soft = b->soft + i * TETRA_HD_BITS;

            if (tetra_block_decode(soft, 124, TETRA_HD_BITS, 101, b->colour, bits)) {
                result->blocks++;
                result->blocks_ok++;
                tetra_mac_block(&result->calls, bits, 124);
            } else if (i && b->traffic) { // the second half not stolen too: a speech frame
                speech(result, b, tetra_tch_half_decode(soft, b->colour, result->speech[1]), 1);
            } else {
                result->blocks++;
            }
        }
    } else if (b->traffic) {
        speech(result, b, tetra_tch_decode(b->soft, b->colour, result->speech), 2);
    } else { // SCH/F (268, 432, 103)
        result->blocks++;
        if (tetra_block_decode(b->soft, 268, 2 * TETRA_HD_BITS, 103, b->colour, bits)) {
            result->blocks_ok++;
            tetra_mac_block(&result->calls, bits, 268);
        }
    }
    __asm__ volatile("" ::: "memory"); // done with it before it is given back
    rx->tail++;
    return true;
}

// The blocks of a normal burst at rx->next_slot, queued: its first block is 108 symbols ending where the
// broadcast block starts, its second follows the broadcast block
static void queue_blocks(tetra_rx *rx, uint32_t at, int32_t offset, bool halves, bool traffic)
{
    if ((uint8_t)(rx->head - rx->tail) >= TETRA_QUEUE) {
        rx->overflowed++;
        return;
    }
    tetra_block *b = &rx->queue[rx->head % TETRA_QUEUE];

    soft_bits(rx, at + (uint32_t)((BB1_AT - BKN_STEPS) * SYMBOL), BKN_STEPS, offset, b->soft);
    soft_bits(rx, at + (BB2_AT + BB2_STEPS) * SYMBOL, BKN_STEPS, offset, b->soft + TETRA_HD_BITS);
    b->colour = rx->colour;
    b->halves = halves;
    b->traffic = traffic;
    b->slot = rx->slot;
    __asm__ volatile("" ::: "memory");
    rx->head++;
}

// How far count symbols from grid point first (their ends) are from a training sequence: the mean square, the offset
// between taken out and given
static uint32_t distance(const tetra_rx *rx, uint32_t first, const int8_t *steps, int count, int32_t *offset)
{
    int32_t error[STS_STEPS], sum = 0;
    uint32_t metric = 0;

    for (int k = 0; k < count; k++) {
        error[k] = wrap(step_at(rx, first + (uint32_t)k * SYMBOL, 0) - steps[k] * EIGHTH, 8 * EIGHTH);
        sum += error[k];
    }
    sum /= count;
    for (int k = 0; k < count; k++) {
        int32_t e = wrap(error[k] - sum, 8 * EIGHTH);

        metric += (uint32_t)(e * e);
    }
    *offset = sum;
    return metric / (uint32_t)count;
}

// The timeslot at rx->next_slot: which burst it is, by its training sequence, then its access assignment. The timing
// follows the sequence a grid point a slot
static void slot(tetra_rx *rx)
{
    static const int8_t NEAR[] = {0, -2, 2};
    uint32_t best = NTS_LIMIT * NTS_LIMIT, at = rx->next_slot;
    int32_t offset = 0;
    int kind = -1, move = 0;

    for (unsigned n = 0; n < sizeof(NEAR); n++) {
        for (int k = 0; k < 3; k++) { // normal 1, normal 2, synchronization
            int32_t off;
            uint32_t first = at + (uint32_t)NEAR[n] + (k < 2 ? NTS_AT * SYMBOL : 0);
            uint32_t m = distance(rx, first, k < 2 ? NTS_STEP[k] : STS_STEP, k < 2 ? NTS_STEPS : STS_STEPS, &off);

            if (m < best) {
                best = m;
                offset = off;
                kind = k;
                move = NEAR[n];
            }
        }
    }
    if (kind >= 0) {
        int8_t soft[TETRA_BB_BITS];
        uint16_t message;

        at += (uint32_t)move;
        for (int k = 0; k < TETRA_BB_BITS / 2; k++) {
            uint32_t symbol = kind == 2 ? (uint32_t)(STS_STEPS + k)
                                        : (uint32_t)(k < BB1_STEPS ? BB1_AT + k : BB2_AT + k - BB1_STEPS);

            soft_symbol(step_at(rx, at + symbol * SYMBOL, offset), &soft[2 * k]);
        }
        rx->slots++;
        // by this slot's own access assignment, or, unreadable, the timeslot's usual one
        bool traffic = rx->frame != 18 && rx->usage[rx->slot] > 3;

        if (tetra_aach_decode(soft, rx->colour, &message) >= 0) {
            traffic = rx->frame != 18 && (message >> 12) && ((message >> 6) & 63) > 3;
            rx->aach++;
            if (rx->frame != 18) { // header 00: common control; else field 1 is the downlink usage marker
                int16_t use = (int16_t)((message >> 12) ? (message >> 6) & 63 : TETRA_USE_COMMON);

                if (use == rx->seen[rx->slot]) { // no CRC: shown once two readings in a row agree
                    rx->usage[rx->slot] = use;
                }
                rx->seen[rx->slot] = use;
            }
        }
        // a whole slot under training sequence 1, half slots under 2 (a synchronization burst's is decoded with it)
        if (kind == 0 || kind == 1) {
            queue_blocks(rx, at, offset, kind == 1, traffic);
        }
        rx->next_slot += (uint32_t)(move / 2); // half of it: noise moves it less
    }
    rx->done = rx->next_slot;
    rx->next_slot += SLOT;
    if (++rx->slot == 4) {
        rx->slot = 0;
        rx->frame = (uint8_t)(rx->frame % 18 + 1);
    }
    rx->unanchored++;
}

// A new anchor taken, moved on to the first slot still to come
static void follow(tetra_rx *rx)
{
    if (rx->anchor.set) {
        rx->next_slot = rx->anchor.point;
        rx->colour = rx->anchor.colour;
        rx->slot = rx->anchor.slot;
        rx->frame = rx->anchor.frame;
        rx->anchor.set = 0;
        rx->unanchored = 0;
        // past what is over, and what has been followed already: the anchor comes about when its next slot is due
        while ((int32_t)(rx->point - rx->next_slot) > 150 * SYMBOL ||
               (uint32_t)(rx->done - rx->next_slot + SLOT / 2) < 4 * SLOT) {
            rx->next_slot += SLOT;
            if (++rx->slot == 4) {
                rx->slot = 0;
                rx->frame = (uint8_t)(rx->frame % 18 + 1);
            }
        }
    }
    // all its symbols in: the last ends 141 symbols after the start
    while (rx->unanchored < TETRA_LOST && (int32_t)(rx->point - rx->next_slot) > 142 * SYMBOL) {
        slot(rx);
    }
}

bool tetra_burst_decode(const tetra_burst *burst, tetra_rx_result *result)
{
    tetra_sync_info sync;
    tetra_cell_info cell;
    bool synced = false;

    for (int i = 0; i < TETRA_TRIES; i++) {
        if (tetra_bsch_decode(burst->sb1[i], &sync)) {
            result->sync = sync;
            result->have_sync = true;
            result->bsch++;
            synced = true;
            break;
        }
    }
    if (!result->have_sync) { // block 2 needs the cell's colour code
        return false;
    }
    uint32_t colour = tetra_colour(result->sync.mcc, result->sync.mnc, result->sync.colour_code);

    for (int i = 0; i < TETRA_TRIES; i++) {
        uint8_t bits[124];

        if (tetra_block_decode(burst->bkn2[i], 124, TETRA_HD_BITS, 101, colour, bits)) {
            if (tetra_sysinfo_parse(bits, &cell)) {
                result->cell = cell;
                result->have_cell = true;
                result->sysinfo++;
            } else {
                tetra_mac_block(&result->calls, bits, 124);
            }
            break;
        }
    }
    return synced;
}

// A timing whose last 19 steps look like the sequence: how far they are from it, the offset between taken out
static void candidate(tetra_rx *rx, uint32_t point, int timing)
{
    uint32_t oldest = point / SYMBOL - (STS_STEPS - 1); // in the circle
    int32_t error[STS_STEPS], sum = 0;
    uint32_t metric = 0;

    for (int k = 0; k < STS_STEPS; k++) {
        int32_t d = rx->step[timing][(oldest + (uint32_t)k) % TETRA_HISTORY] / 9;

        error[k] = wrap(d - STS_STEP[k] * EIGHTH, 8 * EIGHTH);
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

// The bits set, without a loop or a multiplication
static inline uint32_t ones(uint32_t x)
{
    x -= (x >> 1) & 0x55555555u;
    x = (x & 0x33333333u) + ((x >> 2) & 0x33333333u);
    x = (x + (x >> 4)) & 0x0F0F0F0Fu;
    x += x >> 8;
    return (x + (x >> 16)) & 63;
}

// A grid point of a searched timing (even points), its phase (9 x) given: the hot loop, no divisions
static inline void grid_point(tetra_rx *rx, uint32_t point, uint32_t now)
{
    uint32_t timing = (point % SYMBOL) / 2;
    int32_t d = (int32_t)(now - rx->last[timing]);

    rx->last[timing] = now;
    while (d > TURN / 2) {
        d -= TURN;
    }
    while (d <= -TURN / 2) {
        d += TURN;
    }
    rx->step[timing][(point / SYMBOL) % TETRA_HISTORY] = d;
    uint32_t signs = ((rx->signs[timing] << 1) | ((uint32_t)d >> 31)) & ((1u << STS_STEPS) - 1);

    rx->signs[timing] = signs;
    if (ones(signs ^ STS_SIGNS) <= 4) {
        candidate(rx, point, (int)timing);
    }
}

HOT void tetra_rx_samples(tetra_rx *rx, const int16_t *x, int n)
{
    while (n--) {
        uint32_t at = rx->n % TETRA_FIR;
        int32_t sum = 0;

        rx->x[at] = rx->x[at + TETRA_FIR] = *x++;
        const int16_t *newest = &rx->x[at + TETRA_FIR];
        for (int j = 0; j < TETRA_FIR; j++) {
            sum += TAPS[j] * newest[-j];
        }
        uint32_t before = rx->phase[(rx->n - 1) % TETRA_RING];
        uint32_t after = before + (uint32_t)(sum >> 14);

        rx->phase[rx->n % TETRA_RING] = after;
        rx->n++;
        if (rx->n < 2) {
            continue;
        }
        // the 9 grid points from the sample before this one to this one
        uint32_t v = 9 * before, delta = after - before;
        for (int f = 0; f < 9; f++, v += delta, rx->point++) {
            if (!(rx->point & 1)) {
                grid_point(rx, rx->point, v);
            }
        }
        // decoded once the burst's last bit is in, and no better timing can still come
        if ((rx->best_metric != UINT32_MAX) &&
            ((int32_t)(rx->point - rx->best_point) > (BKN2_FROM + BKN2_STEPS - STS_STEPS) * SYMBOL + 2)) {
            take(rx);
            rx->best_metric = UINT32_MAX;
        }
        follow(rx);
    }
}
