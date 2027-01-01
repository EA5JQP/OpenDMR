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
 * OpenDMR, service: the FT8 decoder (ft8_demod.h, #716), in integers: 500 - 2500 Hz, two time steps a symbol, 6.25 Hz
 * bins, a 4-bit waterfall. Tables, CRC and message text from ft8_lib (../../ft8/c/ft8_lib, MIT).
 */

#include <string.h>
#include <ft8/constants.h>
#include <ft8/crc.h>
#include <ft8/message.h>
#include "ft8_demod.h"
#include "ft8_tables.h"

#ifdef FT8_HOST
#define FT8_BSS
#else
#define FT8_BSS __attribute__((section(".ft8_bss"))) // the overlay RAM (ckcpu.ld .ft8_rx), not zeroed
#endif

#define ROWS       FT8_ROWS
#define BINS       321 // 6.25 Hz bins from 500 Hz
#define MIN_BIN    80
#define ROW        (2 * BINS)
#define ROW_BYTES  ((ROW + 1) / 2)
#define CANDS      140
#define DT_ZERO_MS 560 // the usual start in its slot, 500, and the 60 the rows read late (measured: demod_test.c)

static uint8_t wf[ROWS][ROW_BYTES] FT8_BSS; // rolling: the block b in the row b % ROWS
static uint8_t floors[ROWS] FT8_BSS;
static int16_t hist[1024] FT8_BSS;
static int32_t fre[512] FT8_BSS;
static int32_t fim[512] FT8_BSS;
static uint8_t row[ROW] FT8_BSS;
static int16_t rs_line[32];
static int rs_at, rs_phase, hop_at, wr; // wr: the row being written
static volatile uint32_t total;         // blocks written
static int base, have;                  // the slot being decoded: its first row, its blocks fed

typedef struct {
    int16_t score, time;
    uint16_t freq;
    uint8_t sub;
} cand_t;
static cand_t cands[CANDS] FT8_BSS;
static int16_t llr[174] FT8_BSS;
static int16_t post[174] FT8_BSS;
static int16_t R[83][7] FT8_BSS;

uint32_t ft8_demod_blocks(void)
{
    return total;
}

static int32_t sin_q15(int i) // i in 1/2048 of a turn
{
    i &= 2047;
    if (i < 512) {
        return SINE[i];
    }
    if (i < 1024) {
        return SINE[1024 - i];
    }
    if (i < 1536) {
        return -SINE[i - 1024];
    }
    return -SINE[2048 - i];
}

static void fft512(void)
{
    for (int i = 1, j = 0; i < 512; i++) {
        int bit = 256;
        for (; j & bit; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            int32_t t = fre[i];
            fre[i] = fre[j];
            fre[j] = t;
            t = fim[i];
            fim[i] = fim[j];
            fim[j] = t;
        }
    }
    for (int len = 2; len <= 512; len <<= 1) {
        int step = 2048 / len;
        for (int k = 0; k < len / 2; k++) {
            int32_t c = sin_q15(k * step + 512), s = -sin_q15(k * step);
            for (int a = k; a < 512; a += len) {
                int b = a + len / 2;
                int32_t tr = (fre[b] * c - fim[b] * s) >> 15;
                int32_t ti = (fre[b] * s + fim[b] * c) >> 15;
                fre[b] = (fre[a] - tr) >> 1;
                fim[b] = (fim[a] - ti) >> 1;
                fre[a] = (fre[a] + tr) >> 1;
                fim[a] = (fim[a] + ti) >> 1;
            }
        }
    }
}

static int log2_q8(uint32_t v)
{
    if (!v) {
        return 0;
    }
    int n = 31 - __builtin_clz(v);
    uint32_t m = (n >= 6) ? (v >> (n - 6)) : (v << (6 - n));
    return (n << 8) + LOG2F[m - 64];
}

static int tsub, peak;
static uint16_t count[256] FT8_BSS;

static void step(void) // the last 1024 samples: half a row (a time step) of the waterfall
{
    int32_t top = 1;
    for (int i = 0; i < 1024; i++) {
        int32_t v = hist[i] < 0 ? -hist[i] : hist[i];
        if (v > top) {
            top = v;
        }
    }
    int shift = 0;
    while ((top << (shift + 1)) < 32000) {
        shift++;
    }
    for (int i = 0; i < 512; i++) {
        int e = 2 * i, o = e + 1;
        fre[i] = ((hist[e] << shift) * WIN[2 * (e <= 512 ? e : 1024 - e)]) >> 15;
        fim[i] = ((hist[o] << shift) * WIN[2 * (o <= 512 ? o : 1024 - o)]) >> 15;
    }
    fft512();
    if (!tsub) {
        memset(count, 0, sizeof(count));
        peak = 0;
    }
    for (int b = 0; b < BINS; b++) {
        int k = MIN_BIN + b, m = 512 - k;
        int32_t er = (fre[k] + fre[m]) >> 1, ei = (fim[k] - fim[m]) >> 1;
        int32_t orr = (fim[k] + fim[m]) >> 1, oi = (fre[m] - fre[k]) >> 1;
        int32_t c = sin_q15(2 * k + 512), s = -sin_q15(2 * k);
        int32_t xr = er + ((orr * c - oi * s) >> 15);
        int32_t xi = ei + ((orr * s + oi * c) >> 15);
        uint32_t p = (uint32_t)(xr * xr) + (uint32_t)(xi * xi);
        int u = ((log2_q8(p) * 1541) >> 16) - 12 * shift + 120; // 0.5 dB
        u = u < 0 ? 0 : (u > 255 ? 255 : u);
        row[tsub * BINS + b] = (uint8_t)u;
        count[u]++;
        if (u > peak) {
            peak = u;
        }
    }
    if (++tsub < 2) {
        return;
    }
    tsub = 0;
    int med = 0, seen = 0;
    while (seen + count[med] <= ROW / 2) {
        seen += count[med++];
    }
    int floor = med - 12;
    if (floor < peak - 62) {
        floor = peak - 62;
    }
    if (floor < 0) {
        floor = 0;
    }
    floors[wr] = (uint8_t)floor;
    for (int i = 0; i < ROW; i++) {
        int q = (row[i] - floor) / 4;
        q = q < 0 ? 0 : (q > 15 ? 15 : q);
        if (i & 1) {
            wf[wr][i >> 1] |= (uint8_t)(q << 4);
        } else {
            wf[wr][i >> 1] = (uint8_t)q;
        }
    }
    wr = (wr + 1 == ROWS) ? 0 : wr + 1;
    total++;
}

void ft8_demod_start(void)
{
    memset(hist, 0, sizeof(hist));
    memset(rs_line, 0, sizeof(rs_line));
    rs_at = rs_phase = hop_at = wr = tsub = 0;
    total = 0;
}

void ft8_demod_feed(const int16_t *pcm, int n)
{
    while (n--) {
        rs_at = (rs_at + 15) & 15;
        rs_line[rs_at] = rs_line[rs_at + 16] = *pcm++;
        while (rs_phase < 4) { // 4 up, 5 down
            int32_t acc = 0;
            for (int t = 0; t < 16; t++) {
                acc += (rs_line[rs_at + t] * RS_TAPS[t * 4 + rs_phase]) >> 4;
            }
            acc >>= 11;
            hist[512 + hop_at] = (int16_t)(acc > 32767 ? 32767 : (acc < -32768 ? -32768 : acc));
            if (++hop_at == 512) {
                step();
                memcpy(hist, hist + 512, 512 * sizeof(hist[0]));
                hop_at = 0;
            }
            rs_phase += 5;
        }
        rs_phase -= 4;
    }
}

static inline int mag(int t, int i)
{
    int r = base + t; // t: 0 .. have - 1 (no division: the sync search's inner loop)
    if (r >= ROWS) {
        r -= ROWS;
    }
    int q = wf[r][i >> 1];
    return floors[r] + (((i & 1) ? (q >> 4) : (q & 15)) << 2) + 2;
}

static int sync_score(int time, int base)
{
    int score = 0, n = 0;
    for (int m = 0; m < 3; m++) {
        for (int k = 0; k < 7; k++) {
            int t = time + 36 * m + k;
            if (t < 0) {
                continue;
            }
            if (t >= have) {
                break;
            }
            int sm = kFT8_Costas_pattern[k], v = mag(t, base + sm);
            if (sm > 0) {
                score += v - mag(t, base + sm - 1);
                n++;
            }
            if (sm < 7) {
                score += v - mag(t, base + sm + 1);
                n++;
            }
            if (k > 0 && t > 0) {
                score += v - mag(t - 1, base + sm);
                n++;
            }
            if (k < 6 && t + 1 < have) {
                score += v - mag(t + 1, base + sm);
                n++;
            }
        }
    }
    return n ? score / n : 0;
}

static int search(void)
{
    int n = 0, worst = 0;
    for (int sub = 0; sub < 2; sub++) {
        for (int time = -10; time < 20; time++) {
            for (int f = 0; f + 7 < BINS; f++) {
                int s = sync_score(time, sub * BINS + f);
                if (s < 10) {
                    continue;
                }
                if (n < CANDS) {
                    cands[n++] = (cand_t){s, time, f, sub};
                } else if (s > cands[worst].score) {
                    cands[worst] = (cand_t){s, time, f, sub};
                } else {
                    continue;
                }
                if (n == CANDS) {
                    worst = 0;
                    for (int i = 1; i < CANDS; i++) {
                        if (cands[i].score < cands[worst].score) {
                            worst = i;
                        }
                    }
                }
            }
        }
    }
    for (int i = 1; i < n; i++) { // the strongest first
        cand_t c = cands[i];
        int j = i;
        for (; j && cands[j - 1].score < c.score; j--) {
            cands[j] = cands[j - 1];
        }
        cands[j] = c;
    }
    return n;
}

static uint32_t isqrt32(uint32_t v)
{
    uint32_t r = 0, b = 1u << 30;
    while (b > v) {
        b >>= 2;
    }
    for (; b; b >>= 2) {
        if (v >= r + b) {
            v -= r + b;
            r = (r >> 1) + b;
        } else {
            r >>= 1;
        }
    }
    return r;
}

static int max4(int a, int b, int c, int d)
{
    int x = a > b ? a : b, y = c > d ? c : d;
    return x > y ? x : y;
}

static void likelihoods(const cand_t *c) // positive: a 0 bit
{
    int base = c->sub * BINS + c->freq;
    int32_t sum = 0, sum2 = 0;
    for (int k = 0; k < 58; k++) {
        int t = c->time + k + (k < 29 ? 7 : 14);
        int16_t *l = &llr[3 * k];
        if (t < 0 || t >= have) {
            l[0] = l[1] = l[2] = 0;
            continue;
        }
        int s[8];
        for (int j = 0; j < 8; j++) {
            s[j] = mag(t, base + kFT8_Gray_map[j]);
        }
        l[0] = max4(s[0], s[1], s[2], s[3]) - max4(s[4], s[5], s[6], s[7]);
        l[1] = max4(s[0], s[1], s[4], s[5]) - max4(s[2], s[3], s[6], s[7]);
        l[2] = max4(s[0], s[2], s[4], s[6]) - max4(s[1], s[3], s[5], s[7]);
    }
    for (int i = 0; i < 174; i++) {
        sum += llr[i];
        sum2 += llr[i] * llr[i];
    }
    int32_t var16 = (int32_t)(((int64_t)(174 * sum2 - sum * sum) * 16) / 30276); // variance x 16
    if (var16 < 1) {
        var16 = 1;
    }
    int32_t k = (int32_t)isqrt32(402653184u / (uint32_t)var16) * 8; // Q8, to Q5 likelihoods of variance 24
    for (int i = 0; i < 174; i++) {
        llr[i] = (int16_t)((llr[i] * k) >> 8);
    }
}

static int ldpc(uint8_t *plain) // normalized min-sum, a check node at a time; 0: a codeword
{
    memcpy(post, llr, sizeof(post));
    memset(R, 0, sizeof(R));
    for (int iter = 0; iter < 25; iter++) {
        int errors = 0, ones = 0;
        for (int n = 0; n < 174; n++) {
            plain[n] = post[n] < 0;
            ones += plain[n];
        }
        for (int m = 0; m < 83; m++) {
            int x = 0;
            for (int i = 0; i < kFTX_LDPC_Num_rows[m]; i++) {
                x ^= plain[kFTX_LDPC_Nm[m][i] - 1];
            }
            errors += x;
        }
        if (!ones) {
            return 1;
        }
        if (!errors) {
            return 0;
        }
        for (int m = 0; m < 83; m++) {
            int q[7], rows = kFTX_LDPC_Num_rows[m], min1 = 32767, min2 = 32767, at = 0, sign = 0;
            for (int i = 0; i < rows; i++) {
                q[i] = post[kFTX_LDPC_Nm[m][i] - 1] - R[m][i];
                int a = q[i] < 0 ? -q[i] : q[i];
                sign ^= q[i] < 0;
                if (a < min1) {
                    min2 = min1;
                    min1 = a;
                    at = i;
                } else if (a < min2) {
                    min2 = a;
                }
            }
            for (int i = 0; i < rows; i++) {
                int a = (i == at) ? min2 : min1;
                a -= a >> 2;
                int r = (sign ^ (q[i] < 0)) ? -a : a;
                int v = q[i] + r;
                R[m][i] = (int16_t)r;
                post[kFTX_LDPC_Nm[m][i] - 1] = (int16_t)(v > 4000 ? 4000 : (v < -4000 ? -4000 : v));
            }
        }
    }
    return 1;
}

int ft8_demod_decode(uint32_t first, ft8_message_t *messages, int max)
{
    static uint8_t plain[174] FT8_BSS;
    uint32_t fed = total;
    if (fed < first) {
        return 0;
    }
    if (fed - first >= ROWS) {
        return -1;
    }
    base = (int)(first % ROWS);
    have = (fed - first < FT8_SLOT_BLOCKS) ? (int)(fed - first) : FT8_SLOT_BLOCKS;

    int found = 0, n = search();
    for (int c = 0; c < n && found < max; c++) {
        likelihoods(&cands[c]);
        if (ldpc(plain)) {
            continue;
        }
        uint8_t a91[12] = {0};
        for (int i = 0; i < 91; i++) {
            a91[i / 8] |= (uint8_t)(plain[i] << (7 - i % 8));
        }
        ftx_message_t msg;
        memcpy(msg.payload, a91, 10);
        uint16_t got = ftx_extract_crc(a91);
        a91[9] &= 0xF8;
        a91[10] = 0;
        if (got != ftx_compute_crc(a91, 96 - 14)) {
            continue;
        }
        msg.hash = got;
        char t[FTX_MAX_MESSAGE_LENGTH + 1];
        ftx_message_offsets_t off;
        if (ftx_message_decode(&msg, NULL, t, &off) != FTX_MESSAGE_RC_OK) {
            continue;
        }
        t[FT8_TEXT - 1] = 0;
        int dup = 0;
        for (int i = 0; i < found; i++) {
            dup |= !strcmp(messages[i].text, t);
        }
        if (dup) {
            continue;
        }
        ft8_message_t *m = &messages[found++];
        strcpy(m->text, t);
        m->dt_ms = (int16_t)(cands[c].time * 160 + cands[c].sub * 80 - DT_ZERO_MS);
        m->freq_hz = (uint16_t)(((MIN_BIN + cands[c].freq) * 25) / 4);
    }
    return (total - first >= ROWS) ? -1 : found;
}
