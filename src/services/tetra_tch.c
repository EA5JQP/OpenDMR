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
 * OpenDMR, service: TETRA speech traffic channel (tetra_tch.h), ETSI EN 300 395-2 V1.3.1.
 *
 * A timeslot's 432 bits (5.5), or the 216 of the half left by a stolen one (5.6): descrambled (EN 300 392-2, 8.2.5),
 * deinterleaved, then three classes of bits in turn: the least sensitive 51 a frame as they are, 56 a frame at rate
 * 2/3 and 30 a frame with their parity bits at rate 8/18 (8/17), both punctured from one 16 state rate 1/3 code.
 */
#include "tetra_tch.h"

// the decoder's trellis runs from RAM on the radio: the flash is slower
#ifdef __CSKY__
#define HOT __attribute__((section(".staticcode")))
#else
#define HOT
#endif

#define STATES 16
#define TAIL   4

// a frame's bits in each class
#define CLASS0 51
#define CLASS1 56
#define CLASS2 30

#define STEPS_MAX (2 * (CLASS1 + CLASS2) + 8 + TAIL) // two frames, 8 parity bits

// the generators 1 + D + D^2 + D^3 + D^4, 1 + D + D^3 + D^4, 1 + D^2 + D^4 (5.4.3.1): the input in bit 0 of the register
static const uint8_t TAPS[3] = {0x1F, 0x1B, 0x15};

// 5.4.3.2: which bits of the mother code are sent, a bit a position of a period
#define AT(k)     (1u << ((k) - 1))
#define RATE_2_3  (AT(1) | AT(2) | AT(4)) // period 6: two input bits
#define RATE_8_18 (AT(1) | AT(2) | AT(3) | AT(4) | AT(5) | AT(7) | AT(8) | AT(10) | AT(11)) // period 12: four
#define RATE_8_17 /* period 24: eight */                                                                   \
    (RATE_8_18 | AT(13) | AT(14) | AT(16) | AT(17) | AT(19) | AT(20) | AT(22) | AT(23))

// tables 5 and 6: the speech frame's bit numbers in the order they are coded in, class 0, 1, 2. With two frames their
// bits alternate
static const uint8_t ORDER[TETRA_SPEECH_BITS] = {
    35, 36, 37, 38, 39, 40, 41, 42, 43, 47, 48, 56, 61, 62, 63, 64, 65, 66, 67, 68,
    69, 70, 74, 75, 83, 88, 89, 90, 91, 92, 93, 94, 95, 96, 97, 101, 102, 110, 115, 116,
    117, 118, 119, 120, 121, 122, 123, 124, 128, 129, 137, 58, 85, 112, 54, 81, 108, 135, 50, 77,
    104, 131, 45, 72, 99, 126, 55, 82, 109, 136, 5, 13, 34, 8, 16, 17, 22, 23, 24, 25,
    26, 6, 14, 7, 15, 60, 87, 114, 46, 73, 100, 127, 44, 71, 98, 125, 33, 49, 76, 103,
    130, 59, 86, 113, 57, 84, 111, 18, 19, 20, 21, 31, 32, 53, 80, 107, 134, 1, 2, 3,
    4, 9, 10, 11, 12, 27, 28, 29, 30, 52, 79, 106, 133, 51, 78, 105, 132};

// What differs between a whole slot (two frames) and a half (one)
typedef struct {
    int frames, bits;     // bits sent
    int parity;           // parity bits of class 2
    uint32_t polynomial;  // their CRC: the powers below the highest
    int a;                // the interleaver's step; 0: the (24, 18) matrix
    uint32_t rate2;       // class 2's puncturing and its period
    int period2;
} coding;

static const coding SLOT = {2, TETRA_TCH_BITS, 8, 0x09, 0, RATE_8_18, 12};  // 1 + X^3 + X^7 and an overall parity
static const coding HALF = {1, TETRA_TCH_HD_BITS, 4, 0x03, 101, RATE_8_17, 24}; // 1 + X + X^4; STCH's interleaver

static uint32_t parity(uint32_t x)
{
    x ^= x >> 16;
    x ^= x >> 8;
    x ^= x >> 4;
    return (0x6996u >> (x & 15)) & 1;
}

// EN 300 392-2, 8.2.5: history bit i - 1 is p(k - i)
static uint32_t scramble_bit(uint32_t *history)
{
    uint32_t p = parity(*history & 0x82608EDBu);

    *history = (*history << 1) | p;
    return p;
}

// Where type 3 bit i is sent
static int position(const coding *c, int i)
{
    if (c->a) {
        return (c->a * (i + 1)) % c->bits;
    }
    return (i % 18) * 24 + i / 18; // 5.5.3: the matrix transposed
}

// The CRC of class 2, its first bit the lowest power (5.4.2), into bits[n] on
static void crc_append(const coding *c, uint8_t *bits, int n)
{
    int degree = c->frames == 2 ? 7 : 4;
    uint32_t reg = 0, sum = 0;

    for (int i = n - 1; i >= 0; i--) {
        uint32_t top = ((reg >> (degree - 1)) ^ bits[i]) & 1;

        reg = (reg << 1) & ((1u << degree) - 1);
        if (top) {
            reg ^= c->polynomial;
        }
        sum ^= bits[i];
    }
    for (int i = 0; i < degree; i++) {
        bits[n + i] = (reg >> i) & 1;
        sum ^= bits[n + i];
    }
    if (c->parity > degree) {
        bits[n + degree] = (uint8_t)sum;
    }
}

// Viterbi over classes 1 and 2: soft holds the sent bits in their order; the tail ends it in state 0
HOT static __attribute__((noinline)) void viterbi(const coding *c, const int8_t *soft, int steps, uint8_t *out)
{
    uint8_t outputs[2 * STATES]; // the three generators' for each register
    int32_t metric[2][STATES];
    uint16_t from[STEPS_MAX]; // bit s: the older of the two ways into state s won
    int now = 0, class1 = c->frames * CLASS1, bit = 0;

    for (uint32_t r = 0; r < 2 * STATES; r++) {
        outputs[r] = (uint8_t)(parity(r & TAPS[0]) | (parity(r & TAPS[1]) << 1) | (parity(r & TAPS[2]) << 2));
    }
    for (int s = 0; s < STATES; s++) {
        metric[0][s] = s ? INT32_MIN / 2 : 0;
    }
    for (int k = 0; k < steps; k++) {
        uint32_t rate = k < class1 ? RATE_2_3 : c->rate2;
        int period = k < class1 ? 6 : c->period2;
        int32_t got[3], gain[8];
        uint16_t chosen = 0;

        if (k == class1) {
            bit = 0; // class 2's puncturing starts at its first bit
        }
        for (int g = 0; g < 3; g++) {
            got[g] = (rate >> bit) & 1 ? *soft++ : 0;
            bit = bit + 1 == period ? 0 : bit + 1;
        }
        for (int v = 0; v < 8; v++) {
            gain[v] = (v & 1 ? got[0] : -got[0]) + (v & 2 ? got[1] : -got[1]) + (v & 4 ? got[2] : -got[2]);
        }
        for (int s = 0; s < STATES; s++) {
            // state s is b(k) .. b(k - 3); it comes from the two states that differ in b(k - 4)
            int high = s + STATES;
            int32_t m0 = metric[now][s >> 1] + gain[outputs[s]];
            int32_t m1 = metric[now][high >> 1] + gain[outputs[high]];

            if (m1 > m0) {
                m0 = m1;
                chosen |= (uint16_t)(1u << s);
            }
            metric[now ^ 1][s] = m0;
        }
        from[k] = chosen;
        now ^= 1;
    }
    for (int k = steps - 1, s = 0; k >= 0; k--) {
        out[k] = (uint8_t)(s & 1);
        s = (s >> 1) | (((from[k] >> s) & 1) << 3);
    }
}

// Type 2 bit i of classes 0, 1 and 2 (the parity bits after them) is bit ORDER[i / frames] of frame i % frames
static bool decode(const coding *c, const int8_t *soft, uint32_t colour, uint8_t (*frames)[TETRA_SPEECH_BITS])
{
    int8_t type4[TETRA_TCH_BITS], type3[TETRA_TCH_BITS];
    uint8_t type2[STEPS_MAX], check[2 * CLASS2 + 8];
    uint32_t history = colour | 0xC0000000u;
    int class0 = c->frames * CLASS0, class1 = c->frames * CLASS1, class2 = c->frames * CLASS2;
    bool good = true;

    for (int i = 0; i < c->bits; i++) {
        int32_t v = soft[i] < -127 ? -127 : soft[i];

        type4[i] = (int8_t)(scramble_bit(&history) ? -v : v);
    }
    for (int i = 0; i < c->bits; i++) {
        type3[i] = type4[position(c, i)];
    }
    viterbi(c, type3 + class0, class1 + class2 + c->parity + TAIL, type2);
    for (int i = 0; i < class0 + class1 + class2; i++) {
        int bit = i < class0 ? type3[i] > 0 : type2[i - class0];

        frames[i % c->frames][ORDER[i / c->frames] - 1] = (uint8_t)bit;
    }
    for (int i = 0; i < class2; i++) {
        check[i] = type2[class1 + i];
    }
    crc_append(c, check, class2);
    for (int i = 0; i < c->parity; i++) {
        good = good && check[class2 + i] == type2[class1 + class2 + i];
    }
    return good;
}

static void encode(const coding *c, const uint8_t (*frames)[TETRA_SPEECH_BITS], uint32_t colour, uint8_t *out)
{
    uint8_t type2[STEPS_MAX] = {0}, type3[TETRA_TCH_BITS];
    uint32_t history = colour | 0xC0000000u, reg = 0;
    int class0 = c->frames * CLASS0, class1 = c->frames * CLASS1, class2 = c->frames * CLASS2;
    int n = 0, bit = 0;

    for (int i = 0; i < class0; i++) {
        type3[n++] = frames[i % c->frames][ORDER[i / c->frames] - 1];
    }
    for (int i = 0; i < class1 + class2; i++) {
        int at = class0 + i;

        type2[i] = frames[at % c->frames][ORDER[at / c->frames] - 1];
    }
    crc_append(c, type2 + class1, class2);
    for (int k = 0; k < class1 + class2 + c->parity + TAIL; k++) {
        uint32_t rate = k < class1 ? RATE_2_3 : c->rate2;
        int period = k < class1 ? 6 : c->period2;

        if (k == class1) {
            bit = 0;
        }
        reg = ((reg << 1) | type2[k]) & 31;
        for (int g = 0; g < 3; g++) {
            if ((rate >> bit) & 1) {
                type3[n++] = (uint8_t)parity(reg & TAPS[g]);
            }
            bit = bit + 1 == period ? 0 : bit + 1;
        }
    }
    for (int i = 0; i < c->bits; i++) {
        out[position(c, i)] = type3[i];
    }
    for (int i = 0; i < c->bits; i++) {
        out[i] ^= (uint8_t)scramble_bit(&history);
    }
}

bool tetra_tch_decode(const int8_t soft[TETRA_TCH_BITS], uint32_t colour, uint8_t frames[2][TETRA_SPEECH_BITS])
{
    return decode(&SLOT, soft, colour, frames);
}

bool tetra_tch_half_decode(const int8_t soft[TETRA_TCH_HD_BITS], uint32_t colour, uint8_t frame[TETRA_SPEECH_BITS])
{
    return decode(&HALF, soft, colour, (uint8_t (*)[TETRA_SPEECH_BITS])frame);
}

void tetra_tch_encode(const uint8_t frames[2][TETRA_SPEECH_BITS], uint32_t colour, uint8_t out[TETRA_TCH_BITS])
{
    encode(&SLOT, frames, colour, out);
}

void tetra_tch_half_encode(const uint8_t frame[TETRA_SPEECH_BITS], uint32_t colour, uint8_t out[TETRA_TCH_HD_BITS])
{
    encode(&HALF, (const uint8_t (*)[TETRA_SPEECH_BITS])frame, colour, out);
}
