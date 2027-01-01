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
 * OpenDMR, service: an FT8 transmission's tones and envelope (#716), for ssb_tx.c: 79 symbols of 160 ms, 8 tones
 * 6.25 Hz apart, the changes between them Gaussian (BT = 2), a raised cosine of 20 ms at the start and the end. No
 * hardware here: ft8/c/tx_test.c decodes what it makes.
 */

#ifndef DM32_FT8_TX_H
#define DM32_FT8_TX_H

#include <stdbool.h>
#include <stdint.h>

#define FT8_TX_SYMBOLS 79
#define FT8_TX_SYMBOL  1280                             // samples at 8 kHz
#define FT8_TX_SAMPLES (FT8_TX_SYMBOLS * FT8_TX_SYMBOL) // 12.64 s
#define FT8_TX_TONE    3355444                          // 6.25 Hz as a phase step a sample, 2^32 a turn
#define FT8_TX_EDGE    256                              // samples either side of a symbol's start the tone changes in
#define FT8_TX_RAMP    160                              // samples of the start and the end
// Tone 0 asked for 1500 Hz on the air: the FM path gives 0.98 of it there (one DM-32, 144 and 432 MHz)
#define FT8_TX_BASE_HZ 1530
#define FT8_TX_PEAK    16384 // the envelope's peak, Q15 of the PA curve's top (ssb_tx.c): about 1 W at 144, 2 W at 432

// the message's tones; false: not a message FT8 can carry
bool ft8_tx_encode(const char *text, uint8_t tones[FT8_TX_SYMBOLS]);

// In RAM (.data), read by the interrupt: a tone change (Q15, every 4 samples), the start's ramp (likewise)
static const int16_t ft8_tx_edge[129] __attribute__((section(".data.ft8_tx"))) = {
    42,    49,    57,    66,    76,    88,    102,   118,   135,   155,   178,   204,   232,   265,   301,
    341,   386,   436,   492,   554,   622,   697,   780,   870,   970,   1079,  1197,  1326,  1466,  1618,
    1782,  1959,  2150,  2354,  2573,  2807,  3057,  3323,  3605,  3904,  4221,  4554,  4905,  5274,  5660,
    6064,  6486,  6924,  7380,  7852,  8340,  8843,  9361,  9893,  10439, 10996, 11565, 12145, 12733, 13329,
    13932, 14540, 15152, 15767, 16384, 17000, 17615, 18227, 18835, 19438, 20034, 20622, 21202, 21771, 22328,
    22874, 23406, 23924, 24427, 24915, 25387, 25843, 26281, 26703, 27107, 27493, 27862, 28213, 28546, 28863,
    29162, 29444, 29710, 29960, 30194, 30413, 30617, 30808, 30985, 31149, 31301, 31441, 31570, 31688, 31797,
    31897, 31987, 32070, 32145, 32213, 32275, 32331, 32381, 32426, 32466, 32502, 32535, 32563, 32589, 32612,
    32632, 32649, 32665, 32679, 32691, 32701, 32710, 32718, 32725};
static const int16_t ft8_tx_ramp[41] __attribute__((section(".data.ft8_tx"))) = {
    0,     51,    202,   453,   802,   1247,  1786,  2414,  3129,  3925,  4799,  5743,  6754,  7823,
    8946,  10114, 11321, 12559, 13821, 15098, 16383, 17669, 18946, 20208, 21446, 22653, 23821, 24944,
    26013, 27024, 27968, 28842, 29638, 30353, 30981, 31520, 31965, 32314, 32565, 32716, 32767};

// Sample n's tone above tone 0, as a phase step (n < FT8_TX_SAMPLES)
static inline __attribute__((always_inline)) uint32_t ft8_tx_step(const uint8_t *tones, uint32_t n)
{
    uint32_t symbol = (n + FT8_TX_EDGE) / FT8_TX_SYMBOL; // whose start is the nearest one ahead or just passed
    int32_t into = (int32_t)(n + FT8_TX_EDGE - symbol * FT8_TX_SYMBOL); // 0 .. 2 EDGE: in that change
    int32_t tone = tones[n / FT8_TX_SYMBOL];

    if ((symbol == 0) || (symbol >= FT8_TX_SYMBOLS) || (into >= (2 * FT8_TX_EDGE))) {
        return (uint32_t)(tone * FT8_TX_TONE);
    }
    int32_t from = tones[symbol - 1];
    int32_t by = (tones[symbol] - from) * FT8_TX_TONE;

    return (uint32_t)(from * FT8_TX_TONE + (by >> 15) * ft8_tx_edge[into / 4]);
}

// Sample n's envelope, Q15; 0 from the end on
static inline __attribute__((always_inline)) int32_t ft8_tx_envelope(uint32_t n)
{
    if (n >= FT8_TX_SAMPLES) {
        return 0;
    }
    uint32_t from_end = FT8_TX_SAMPLES - 1u - n;
    uint32_t edge = (n < from_end) ? n : from_end;

    return (edge >= FT8_TX_RAMP) ? 32767 : ft8_tx_ramp[edge / 4];
}

#endif
