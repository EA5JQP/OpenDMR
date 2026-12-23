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
 * OpenDMR, service: TETRA lower layer (tetra_l1.h), ETSI EN 300 392-2 V3.8.1.
 *
 * The error control of a signalling block (8.3.1), undone from the end: scrambling (8.2.5), a (K, a) block interleaver
 * (8.2.4.1), the 16 state rate 1/4 mother code punctured to rate 2/3 (8.2.3.1), 4 tail bits, a 16 bit CRC (8.2.3.3).
 */
#include <string.h>
#include "tetra_l1.h"

// the decoder's trellis runs from RAM on the radio: the flash is slower
#ifdef __CSKY__
#define HOT __attribute__((section(".staticcode")))
#else
#define HOT
#endif

#define STATES    16
#define TAIL      4
#define CRC_BITS  16
#define K2_MAX    (TETRA_K1_MAX + CRC_BITS + TAIL)
#define K_MAX     (K2_MAX * 3 / 2)

// 8.2.5.2: the connection polynomial's powers 1, 2, 4, 5, 7, 8, 10, 11, 12, 16, 22, 23, 26, 32, bit i - 1 for power i
#define SCRAMBLER 0x82608EDBu

// (9.11)
static const uint8_t STS[TETRA_STS_BITS] = {1, 1, 0, 0, 0, 0, 0, 1, 1, 0, 0, 1, 1, 1, 0, 0, 1, 1, 1,
                                            0, 1, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0, 1, 1, 0, 0, 1, 1, 1};

int tetra_sts_errors(const uint8_t bits[TETRA_STS_BITS])
{
    int errors = 0;

    for (int i = 0; i < TETRA_STS_BITS; i++) {
        errors += bits[i] != STS[i];
    }
    return errors;
}

static uint32_t parity(uint32_t x)
{
    x ^= x >> 16;
    x ^= x >> 8;
    x ^= x >> 4;
    return (0x6996u >> (x & 15)) & 1;
}

// The next bit of the scrambling sequence; history bit i - 1 is p(k - i). Starts as e(1) .. e(30), 1, 1 (8.42)
static uint32_t scramble_bit(uint32_t *history)
{
    uint32_t p = parity(*history & SCRAMBLER);

    *history = (*history << 1) | p;
    return p;
}

// The generators 1 + D + D^4, 1 + D^2 + D^3 + D^4 (8.3, 8.4): the input in bit 0 of reg, b(k - j) in bit j
static uint32_t g1(uint32_t reg)
{
    return parity(reg & 0x13);
}

static uint32_t g2(uint32_t reg)
{
    return parity(reg & 0x1D);
}

// 8.2.3.3: preset to ones, the remainder complemented
static uint16_t crc16(const uint8_t *bits, int n)
{
    uint16_t crc = 0xFFFF;

    for (int i = 0; i < n; i++) {
        uint16_t top = (uint16_t)((crc >> 15) ^ bits[i]);

        crc = (uint16_t)(crc << 1);
        if (top & 1) {
            crc ^= 0x1021;
        }
    }
    return (uint16_t)~crc;
}

// Rate 2/3 keeps the mother code bits 1, 2 and 5 of every 8 (8.8): G1 and G2 of each odd type-2 bit, G1 of each even
// one. So the trellis takes two and one soft bits in turn, and nothing is depunctured first
HOT static __attribute__((noinline)) void tetra_viterbi(const int8_t *soft, int steps, uint8_t *out)
{
    // bit r of each: that generator's output for the register r
    uint32_t out1 = 0, out2 = 0;

    for (uint32_t r = 0; r < 2 * STATES; r++) {
        out1 |= g1(r) << r;
        out2 |= g2(r) << r;
    }
    int32_t metric[2][STATES];
    uint16_t from[K2_MAX]; // bit s: the older of the two ways into state s won
    int now = 0;

    for (int s = 0; s < STATES; s++) {
        metric[0][s] = s ? INT32_MIN / 2 : 0;
    }
    for (int k = 0; k < steps; k++) {
        int two = !(k & 1);
        int32_t a = *soft++;
        int32_t b = two ? *soft++ : 0;
        uint16_t chosen = 0;

        const int32_t gain[4] = {-a - b, a - b, b - a, a + b}; // by the two outputs

        for (int s = 0; s < STATES; s++) {
            // state s is b(k) .. b(k - 3); it comes from the two states that differ in b(k - 4)
            int high = s + STATES;
            int32_t m0 = metric[now][s >> 1] + gain[((out1 >> s) & 1) | (((out2 >> s) & 1) << 1)];
            int32_t m1 = metric[now][high >> 1] + gain[((out1 >> high) & 1) | (((out2 >> high) & 1) << 1)];

            if (m1 > m0) {
                m0 = m1;
                chosen |= (uint16_t)(1u << s);
            }
            metric[now ^ 1][s] = m0;
        }
        from[k] = chosen;
        now ^= 1;
    }
    // the tail bits end it in state 0
    for (int k = steps - 1, s = 0; k >= 0; k--) {
        out[k] = (uint8_t)(s & 1);
        s = (s >> 1) | (((from[k] >> s) & 1) << 3);
    }
}

bool tetra_block_decode(const int8_t *soft, int k1, int k, int a, uint32_t colour, uint8_t *out)
{
    int8_t type4[K_MAX], type3[K_MAX];
    uint8_t type2[K2_MAX];
    uint32_t history = colour | 0xC0000000u;
    int k2 = k1 + CRC_BITS + TAIL;
    uint16_t crc = 0;

    if ((k1 < 1) || (k1 > TETRA_K1_MAX) || (k * 2 != k2 * 3)) {
        return false;
    }
    for (int i = 0; i < k; i++) {
        int32_t v = soft[i] < -127 ? -127 : soft[i];

        type4[i] = (int8_t)(scramble_bit(&history) ? -v : v);
    }
    for (int i = 1; i <= k; i++) {
        type3[i - 1] = type4[(a * i) % k]; // (8.34)
    }
    tetra_viterbi(type3, k2, type2);
    memcpy(out, type2, (size_t)k1);
    for (int i = 0; i < CRC_BITS; i++) {
        crc = (uint16_t)((crc << 1) | type2[k1 + i]);
    }
    return crc == crc16(out, k1);
}

void tetra_block_encode(const uint8_t *in, int k1, int k, int a, uint32_t colour, uint8_t *out)
{
    uint8_t type2[K2_MAX] = {0}, type3[K_MAX];
    uint32_t history = colour | 0xC0000000u, reg = 0;
    int k2 = k1 + CRC_BITS + TAIL, n = 0;
    uint16_t crc = crc16(in, k1);

    memcpy(type2, in, (size_t)k1);
    for (int i = 0; i < CRC_BITS; i++) {
        type2[k1 + i] = (crc >> (15 - i)) & 1;
    }
    for (int i = 0; i < k2; i++) {
        reg = ((reg << 1) | type2[i]) & 31;
        type3[n++] = (uint8_t)g1(reg);
        if (!(i & 1)) {
            type3[n++] = (uint8_t)g2(reg);
        }
    }
    for (int i = 1; i <= k; i++) {
        out[(a * i) % k] = type3[i - 1];
    }
    for (int i = 0; i < k; i++) {
        out[i] ^= (uint8_t)scramble_bit(&history);
    }
}

static uint32_t field(const uint8_t *bits, int *at, int n)
{
    uint32_t v = 0;

    while (n--) {
        v = (v << 1) | bits[(*at)++];
    }
    return v;
}

// 8.3.1.2: 60 bits, (120, 11), scrambled with an all zero colour code. The message: the SYNC PDU (table 21.76, 31
// bits) with D-MLE-SYNC (table 18.17, 29 bits)
bool tetra_bsch_decode(const int8_t soft[TETRA_SB1_BITS], tetra_sync_info *info)
{
    uint8_t bits[TETRA_BSCH_BITS];
    int at = 0;

    if (!tetra_block_decode(soft, TETRA_BSCH_BITS, TETRA_SB1_BITS, 11, 0, bits)) {
        return false;
    }
    info->system_code = (uint8_t)field(bits, &at, 4);
    info->colour_code = (uint8_t)field(bits, &at, 6);
    info->timeslot = (uint8_t)(field(bits, &at, 2) + 1);
    info->frame = (uint8_t)field(bits, &at, 5);
    info->multiframe = (uint8_t)field(bits, &at, 6);
    info->sharing = (uint8_t)field(bits, &at, 2);
    at = 31;
    info->mcc = (uint16_t)field(bits, &at, 10);
    info->mnc = (uint16_t)field(bits, &at, 14);
    return true;
}

// Figure 23.5: e(1) .. e(10) the MCC, e(11) .. e(24) the MNC, e(25) .. e(30) the colour code, each from its top bit
uint32_t tetra_colour(uint16_t mcc, uint16_t mnc, uint8_t colour_code)
{
    uint32_t code = ((uint32_t)(mcc & 0x3FF) << 20) | ((uint32_t)(mnc & 0x3FFF) << 6) | (colour_code & 0x3F);
    uint32_t e = 0;

    for (int i = 0; i < 30; i++) {
        e |= ((code >> (29 - i)) & 1) << i;
    }
    return e;
}

// SCH/HD coding: (216, 101) (8.3.1.4.1). The message: the SYSINFO PDU (table 21.65) ending in D-MLE-SYSINFO (table
// 18.19). The downlink frequency (21.4.4.1): the band times 100 MHz, the carrier times 25 kHz, the offset
bool tetra_sysinfo_parse(const uint8_t *bits, tetra_cell_info *info)
{
    static const int32_t offset[4] = {0, 6250, -6250, 12500};
    int at = 0;

    // MAC PDU type broadcast, broadcast type SYSINFO
    if (field(bits, &at, 4) != 0x8) {
        return false;
    }
    info->main_carrier = (uint16_t)field(bits, &at, 12);
    info->frequency = field(bits, &at, 4) * 100000000u + info->main_carrier * 25000u;
    info->frequency += (uint32_t)offset[field(bits, &at, 2)];
    at = 124 - 42;
    info->location_area = (uint16_t)field(bits, &at, 14);
    info->subscriber_class = (uint16_t)field(bits, &at, 16);
    info->services = (uint16_t)field(bits, &at, 12);
    return true;
}

int tetra_sysinfo_decode(const int8_t soft[TETRA_HD_BITS], uint32_t colour, tetra_cell_info *info)
{
    uint8_t bits[124];

    if (!tetra_block_decode(soft, 124, TETRA_HD_BITS, 101, colour, bits)) {
        return -1;
    }
    return tetra_sysinfo_parse(bits, info);
}

// 8.2.3.2: the (30, 14) shortened Reed-Muller code's parity bits for each message bit, the first bit's row first; in a
// row bit 15 is type-2 bit 15
static const uint16_t AACH_ROWS[TETRA_AACH_BITS] = {0x9B60, 0x2DE0, 0xFC20, 0xE03C, 0x983A, 0x5436, 0x2C2E, 0xFFDF, 0x8339, 0x42B5, 0x21AD, 0x1273, 0x096B, 0x04E7};

static uint32_t aach_parity(uint32_t message)
{
    uint32_t p = 0;

    for (int i = 0; i < TETRA_AACH_BITS; i++) {
        if (message & (1u << (TETRA_AACH_BITS - 1 - i))) {
            p ^= AACH_ROWS[i];
        }
    }
    return p;
}

void tetra_aach_encode(uint16_t message, uint32_t colour, uint8_t out[TETRA_BB_BITS])
{
    uint32_t word = ((uint32_t)message << 16) | aach_parity(message), history = colour | 0xC0000000u;

    for (int i = 0; i < TETRA_BB_BITS; i++) {
        out[i] = (uint8_t)(((word >> (TETRA_BB_BITS - 1 - i)) & 1) ^ scramble_bit(&history));
    }
}

// The message flips tried (up to 3), the parity bits then follow: the combination whose flipped bits were the least sure
int tetra_aach_decode(const int8_t soft[TETRA_BB_BITS], uint32_t colour, uint16_t *message)
{
    uint8_t sure[TETRA_BB_BITS];
    uint32_t word = 0, history = colour | 0xC0000000u;
    uint32_t best = UINT32_MAX;
    int best_flips = -1;

    for (int i = 0; i < TETRA_BB_BITS; i++) {
        int v = soft[i] < -127 ? -127 : soft[i];

        v = scramble_bit(&history) ? -v : v;
        word = (word << 1) | (v > 0);
        sure[i] = (uint8_t)((v < 0 ? -v : v) + 1);
    }
    uint32_t got = word >> 16, syndrome = aach_parity(got) ^ (word & 0xFFFF);

    // i < j < k of the message bits to flip, TETRA_AACH_BITS: none
    for (int i = 0; i <= TETRA_AACH_BITS; i++) {
        for (int j = i < TETRA_AACH_BITS ? i + 1 : i; j <= TETRA_AACH_BITS; j++) {
            for (int k = j < TETRA_AACH_BITS ? j + 1 : j; k <= TETRA_AACH_BITS; k++) {
                const int at[3] = {i, j, k};
                uint32_t flip = 0, p = syndrome, cost = 0;
                int flips = 0;

                for (int n = 0; n < 3; n++) {
                    if (at[n] < TETRA_AACH_BITS) {
                        flip |= 1u << (TETRA_AACH_BITS - 1 - at[n]);
                        p ^= AACH_ROWS[at[n]];
                        cost += sure[at[n]];
                        flips++;
                    }
                    if (k == TETRA_AACH_BITS && j == TETRA_AACH_BITS && i == TETRA_AACH_BITS) {
                        break;
                    }
                }
                for (int b = 0; p; b++, p >>= 1) { // the parity bits wrong: bit b is type-2 bit 30 - b
                    if (p & 1) {
                        cost += sure[TETRA_BB_BITS - 1 - b];
                        flips++;
                    }
                }
                if (flips <= 3 && cost < best) {
                    best = cost;
                    best_flips = flips;
                    *message = (uint16_t)(got ^ flip);
                }
            }
        }
    }
    return best_flips;
}
