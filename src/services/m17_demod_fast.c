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
// The 19.2 kHz M17 demodulator (m17_demod_fast.h), the PC prototype's (#669, lock3) in integer but for each frame's
// equaliser solve (a 4 x 4 in double, once a frame)
#include <string.h>
#include "m17_core.h"
#include "m17_demod_fast.h"

#define SPS       4
#define FRAME     M17_FAST_FRAME
#define MASK      (M17_FAST_RING - 1)
#define SPAN      (7 * SPS)        // a sync's first to last symbol
#define WIN       2                // the sync looked for this many samples either side of where it should be
#define HUNT      3277             // Q12 correlations: hunting, the sync at m and a frame on, each 0.8 on average
#define KEEP      2458             // locked: the sync taken (0.6), else a miss
#define KEEP_GOOD 3277             // ... a sync this good not doubted (0.8)
#define MARGIN    614              // a sync elsewhere this much better (0.15) twice in a row: the lock moves there
#define GAIN      77               // the timing moved this much of the measured difference (0.3, Q8)
#define MAX_MISS  4
#define LICH_BAD  2                // stream frames in a row with a bad LICH: hunting again
#define CANDS     4                // hunting: the best this many tried for a LICH that decodes
#define SIGNS     7                // hunting: a start's correlation computed when this many of its 8 signs (against
                                   // the slow DC) are a sync's (6: 3 times as many on noise, no better on weak signals)
#define SIGN_MASK 0x11111111u      // the signs' history: a start's 8 symbols, bit 28 - 4 k (the newest bit 0)
#define SIGN_SYNC 0x00001101u      // ... the stream sync's positive ones (k 4, 5, 7)

enum { STREAM, LSF, PACKET, NONE };
#define ANY_SYNC  ((1u << STREAM) | (1u << LSF) | (1u << PACKET))
static const int8_t SYNC[3][8] = {
    {-3, -3, -3, -3, 3, 3, -3, 3}, // 0xFF5D
    {3, 3, 3, 3, -3, -3, 3, -3},   // 0x55F7
    {3, -3, 3, 3, -3, -3, -3, -3}, // 0x75FF
};
static const int8_t EOT[8] = {3, 3, 3, 3, 3, 3, -3, 3}; // 0x555D

// The fixed equaliser (Q14, the sum 1 << 14): fitted by least squares to the sent symbols (the levels at the symbol
// times) of weak captures, the fast recording as the radio reads it (COM10, -118 and -121 dBm, the #669 prototype):
// +1 dB at 1 kHz, +2 at 2, -1 at 3, -12 at 4, -14 at 5 kHz. Against 8 kHz (m17_demod.c) 1/2 .. 1/5 of the symbol
// errors at -115 .. -121 dBm
static const int16_t TAPS[M17_FAST_TAPS] = {-1357, -1426, 2865, 3748, 8218, 3766, 3870, -845, -2455};

#ifdef M17_FAST_COUNT
unsigned long m17_fast_n_corr, m17_fast_n_full, m17_fast_n_frame; // the PC tests: where hunting's time goes
#define COUNT(x) ((x)++)
#else
#define COUNT(x)
#endif
#ifdef M17_FAST_TRACE
#include <stdio.h>
#define TRACE(...) printf(__VA_ARGS__)
#else
#define TRACE(...)
#endif

static uint32_t isqrt32(uint32_t v)
{
    uint32_t r = 0, bit = 1U << 30;
    while (bit > v) {
        bit >>= 2;
    }
    while (bit) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return r;
}

// the sync correlation at start m (normalised, Q12): the stream sync's either sign (the LSF's is its negative) or, with
// packet, the packet sync's, the better; *kind which (NONE: no signal). In 32 bit: the samples / 8 (4096 at most), the
// energy under 2^29
// allow: the syncs looked for (1 << kind each); the best of them
static int32_t corr(const m17_fast *d, uint32_t m, int *kind, unsigned allow)
{
    int32_t v[8], sum = 0;
    COUNT(m17_fast_n_corr);
    for (int k = 0; k < 8; k++) {
        v[k] = d->x[(m + SPS * k) & MASK] >> 3;
        sum += v[k];
    }
    int32_t mean = sum >> 3;
    for (int k = 0; k < 8; k++) {
        v[k] -= mean;
    }
    *kind = NONE;
    COUNT(m17_fast_n_full);
    int32_t e = 0, ns = 0, np = 0;
    for (int k = 0; k < 8; k++) {
        e += v[k] * v[k];
        ns += v[k] * SYNC[STREAM][k];
        np += v[k] * SYNC[PACKET][k];
    }
    // num / sqrt(e x 67.5) (both patterns' energy without their mean: 67.5), Q12: num x 4096 / sqrt(67.5) x 2 / sqrt(4 e)
    uint32_t den = isqrt32((uint32_t)e << 2);
    if (!den) {
        return 0;
    }
    int32_t best = 0;
    if ((ns >= 0) && (allow & (1u << STREAM))) {
        best = ns;
        *kind = STREAM;
    } else if ((ns < 0) && (allow & (1u << LSF))) {
        best = -ns;
        *kind = LSF;
    }
    if ((allow & (1u << PACKET)) && (np > best)) {
        best = np;
        *kind = PACKET;
    }
    return (best * 997) / (int32_t)den;
}

// the fraction of a sample (Q8, -128 .. 128) where the sync at m peaks: a parabola through m - 1, m, m + 1
static int32_t frac_peak(const m17_fast *d, uint32_t m)
{
    int k;
    int32_t cm = corr(d, m - 1, &k, ANY_SYNC), c0 = corr(d, m, &k, ANY_SYNC), cp = corr(d, m + 1, &k, ANY_SYNC);
    int32_t den = cm - 2 * c0 + cp;
    if (den >= 0) {
        return 0;
    }
    int32_t fr = 128 * (cm - cp) / den;
    return (fr > 128) ? 128 : (fr < -128) ? -128 : fr;
}

// piecewise linear from the centres c (ascending) to the levels -3 .. 3, x M17_SOFT_ONE (16)
static int32_t soft4(int32_t x, const int32_t *c)
{
    int i = (x <= c[1]) ? 0 : (x <= c[2]) ? 1 : 2;
    int32_t span = c[i + 1] - c[i];
    int32_t la = 16 * (2 * i - 3);
    return span ? (la + (32 * (x - c[i])) / span) : la; // (x - c[i]) under 2^24: in 32 bit
}

static int nearest(int32_t x, const int32_t *c)
{
    return (x <= (c[0] + c[1]) / 2) ? 0 : (x <= (c[1] + c[2]) / 2) ? 1 : (x <= (c[2] + c[3]) / 2) ? 2 : 3;
}

// 4 x 4 least squares (the normal equations a, right side b) solved into w; false: singular
static bool solve4(double a[4][4], double b[4], double w[4])
{
    for (int i = 0; i < 4; i++) {
        int p = i;
        for (int r = i + 1; r < 4; r++) {
            if (__builtin_fabs(a[r][i]) > __builtin_fabs(a[p][i])) {
                p = r;
            }
        }
        if (a[p][i] == 0.0) {
            return false;
        }
        for (int c = 0; c < 4; c++) {
            double s = a[i][c];
            a[i][c] = a[p][c];
            a[p][c] = s;
        }
        double s = b[i];
        b[i] = b[p];
        b[p] = s;
        for (int r = i + 1; r < 4; r++) {
            double f = a[r][i] / a[i][i];
            for (int c = i; c < 4; c++) {
                a[r][c] -= f * a[i][c];
            }
            b[r] -= f * b[i];
        }
    }
    for (int i = 3; i >= 0; i--) {
        double s = b[i];
        for (int c = i + 1; c < 4; c++) {
            s -= a[i][c] * w[c];
        }
        w[i] = s / a[i][i];
    }
    return true;
}

// the frame at t (samples Q8): its 192 symbols, the levels (carried in d->cen), the equaliser; into z (x 16,
// -126 .. 126); returns its sync's kind (of those allowed)
static int frame(m17_fast *d, int64_t t, int8_t *z, unsigned allow)
{
    int32_t v[192];
    COUNT(m17_fast_n_frame);
    uint32_t i0 = (uint32_t)(t >> 8);
    int32_t a = (int32_t)(t & 255);
    for (int i = 0; i < 192; i++) {
        uint32_t j = i0 + SPS * i;
        v[i] = d->x[j & MASK] * (256 - a) + d->x[(j + 1) & MASK] * a;
    }
    int kind;
    corr(d, (uint32_t)((t + 128) >> 8), &kind, allow);
    if (kind == NONE) {
        kind = (allow & (1u << STREAM)) ? STREAM : PACKET;
    }
    const int8_t *s = SYNC[kind];
    int sd[8]; // the sync symbols' levels (0 .. 3)
    for (int k = 0; k < 8; k++) {
        sd[k] = (s[k] + 3) / 2;
    }
    int32_t c[4];
    if (d->have_cen) {
        memcpy(c, d->cen, sizeof(c));
    } else { // gain and DC fitted to the sync
        int64_t sv = 0, sum = 0, ss = 0, sm = 0;
        for (int k = 0; k < 8; k++) {
            sm += s[k];
            sum += v[k];
        }
        for (int k = 0; k < 8; k++) {
            int32_t sc = 8 * s[k] - (int32_t)sm; // x 8
            sv += (int64_t)sc * v[k];
            ss += (int64_t)sc * sc;
        }
        int32_t g = (int32_t)((8 * sv) / ss); // per level step of 1 (samples Q8)
        if (g <= 0) {
            g = 256;
        }
        int32_t dc = (int32_t)((sum - (int64_t)g * sm) / 8);
        for (int j = 0; j < 4; j++) {
            c[j] = dc + g * (2 * j - 3);
        }
    }
    for (int pass = 0; pass < 2; pass++) { // decision directed: each level the mean of its decisions
        int32_t sum[4] = {0}, cnt[4] = {0}; // v under 2^23: 192 of them in 32 bit
        for (int i = 0; i < 192; i++) {
            int j = (i < 8) ? sd[i] : nearest(v[i], c);
            sum[j] += v[i];
            cnt[j]++;
        }
        int32_t nc[4];
        for (int j = 0; j < 4; j++) {
            nc[j] = cnt[j] ? (sum[j] / cnt[j]) : c[j];
        }
        if ((nc[0] < nc[1]) && (nc[1] < nc[2]) && (nc[2] < nc[3])) {
            memcpy(c, nc, sizeof(c));
        }
    }
    if (d->have_cen) {
        for (int j = 0; j < 4; j++) {
            d->cen[j] = (d->cen[j] + c[j]) / 2;
        }
    } else {
        memcpy(d->cen, c, sizeof(c));
        d->have_cen = true;
    }
    d->g = (c[3] - c[0]) / 6;
    // the 3-tap equaliser (and a bias) fitted to the decisions: least squares in 32 bit (the samples / 16, 2^11 at
    // most: 190 products under 2^30), solved in double
    int32_t m[4][4] = {{0}}, r[4] = {0};
    int32_t u[192];
    for (int i = 0; i < 192; i++) {
        u[i] = v[i] >> 12;
    }
    for (int i = 1; i < 191; i++) {
        int j = (i < 8) ? sd[i] : nearest(v[i], c);
        int32_t row[4] = {u[i - 1], u[i], u[i + 1], 1};
        int32_t lv = 2 * j - 3;
        for (int p = 0; p < 4; p++) {
            for (int q = p; q < 4; q++) {
                m[p][q] += row[p] * row[q];
            }
            r[p] += row[p] * lv;
        }
    }
    double fa[4][4], fb[4], w[4];
    for (int p = 0; p < 4; p++) {
        for (int q = 0; q < 4; q++) {
            fa[p][q] = (double)m[(p < q) ? p : q][(p < q) ? q : p];
        }
        fb[p] = (double)r[p];
    }
    bool eq = solve4(fa, fb, w);
    int32_t wq[4];
    if (eq) { // the taps Q16 for z x 16: 3 of them times 2^11 in 32 bit
        for (int p = 0; p < 4; p++) {
            double f = w[p] * 16.0 * 65536.0;
            if ((f > 300000.0) || (f < -300000.0)) {
                eq = false;
            }
            wq[p] = (int32_t)f;
        }
    }
    for (int i = 0; i < 192; i++) {
        int32_t zz;
        if (eq && (i > 0) && (i < 191)) {
            zz = (wq[0] * u[i - 1] + wq[1] * u[i] + wq[2] * u[i + 1] + wq[3] + 32768) >> 16;
        } else {
            zz = soft4(v[i], c);
        }
        z[i] = (int8_t)((zz > 126) ? 126 : (zz < -126) ? -126 : zz);
    }
    return kind;
}

void m17_fast_init(m17_fast *d, m17_demod_cb cb, void *ctx)
{
    memset(d, 0, sizeof(*d));
    d->cb = cb;
    d->ctx = ctx;
}

static void unlock(m17_fast *d, uint32_t from)
{
    TRACE("unlock at t %ld, hunt from %lu\n", (long)(d->t >> 8), (unsigned long)from);
    d->locked = false;
    d->lost++;
    d->cb(d->ctx, M17_DEMOD_LOST);
    d->n = from;
}

static void lock(m17_fast *d, uint32_t m)
{
    d->t = ((int64_t)m << 8) + frac_peak(d, m);
    TRACE("lock %lu\n", (unsigned long)m);
    d->locked = true;
    d->misses = d->rivals = d->bad_run = 0;
    d->found = 0;
    d->confirmed = false;
    d->lock_m = m;
    d->allow = ANY_SYNC;
    d->lich_seen = false;
    d->lich_run = 0;
    d->lsf_n = 0;
    d->have_cen = false;
    d->syncs++;
}

// hunting over [n, n + FRAME): the starts whose sync is there a frame on too (the stream's, or after an LSF the
// packet's), the best few, the first whose LICH decodes or an LSF whose CRC is good (else the best); false: none (n a
// frame on)
static bool hunt(m17_fast *d)
{
    d->hunts++;
    for (int k = 0; k < FRAME; k++) {
        uint32_t m = d->n + (uint32_t)k;
        int32_t c0 = d->c[m & MASK], c1 = d->c[(m + FRAME) & MASK];
        c0 = (c0 < 0) ? -c0 : c0;
        c1 = (c1 < 0) ? -c1 : c1;
        if ((c0 + c1 < 2 * HUNT) && (c0 + 4096 >= 2 * HUNT)) {
            // an LSF whose next frame is a packet's (its own sync, not in d->c): that one in full
            int kind;
            c1 = corr(d, m + FRAME, &kind, 1u << PACKET);
        }
        d->score[k] = (int16_t)((c0 + c1) / 2);
    }
    if (d->excluded_set) { // where the LICH failed: not again
        for (int e = -1; e <= 1; e++) {
            int32_t at = (int32_t)(d->excluded + e * FRAME - d->n);
            for (int k = at - WIN; k <= at + WIN; k++) {
                if ((k >= 0) && (k < FRAME)) {
                    d->score[k] = -32768;
                }
            }
        }
        d->excluded_set = false;
    }
    uint32_t first = 0;
    bool any = false;
    for (int cand = 0; cand < CANDS; cand++) {
        int best = 0;
        for (int k = 1; k < FRAME; k++) {
            if (d->score[k] > d->score[best]) {
                best = k;
            }
        }
        if (d->score[best] < HUNT) {
            break;
        }
        for (int k = best - WIN; k <= best + WIN; k++) {
            if ((k >= 0) && (k < FRAME)) {
                d->score[k] = -32768;
            }
        }
        uint32_t m = d->n + (uint32_t)best;
        if (!any) {
            first = m;
            any = true;
        }
        int8_t z[192];
        d->have_cen = false;
        int64_t t = ((int64_t)m << 8) + frac_peak(d, m);
        int kind = frame(d, t, z, ANY_SYNC);
        if (((kind == STREAM) && m17_lich_check(&z[8])) || ((kind == LSF) && m17_lsf_check(&z[8]))) {
            first = m;
            break;
        }
    }
    if (!any) {
        d->n += FRAME;
        return false;
    }
    TRACE("hunt [%lu ..) -> %lu\n", (unsigned long)d->n, (unsigned long)first);
    lock(d, first);
    return true;
}

// locked: the sync near where it should be, the timing; false: no frame now (lost: hunting again, or moved)
static bool track(m17_fast *d)
{
    int32_t ti = (int32_t)((d->t + 128) >> 8);
    uint32_t m = (uint32_t)ti;
    int32_t c = -1;
    for (int k = -WIN; k <= WIN; k++) { // in full here (the signs' check would drop a weak sync with 2 wrong)
        uint32_t mk = (uint32_t)(ti + k);
        int kind;
        int32_t ck = corr(d, mk, &kind, d->allow); // only the syncs that can come next: noise taken less often
        if (ck > c) {
            c = ck;
            m = mk;
        }
    }
    if (c >= KEEP) {
        int64_t meas = ((int64_t)m << 8) + frac_peak(d, m);
        d->t += (GAIN * (meas - d->t)) / 256;
        d->misses = 0;
        if (++d->found >= 2) { // the first was hunting's own second frame: a third sync confirms the lock
            d->confirmed = true;
        }
    } else {
        // the stream's end: the EOT where the sync should be, at the levels followed
        if (d->have_cen) {
            int same = 0;
            int32_t z[8];
            for (int k = 0; k < 8; k++) {
                int32_t v = d->x[((uint32_t)ti + SPS * k) & MASK] << 8;
                z[k] = soft4(v, d->cen);
                same += (nearest(v, d->cen) == (EOT[k] + 3) / 2);
            }
            if (same >= 7) {
                for (int k = 0; k < 8; k++) {
                    d->cb(d->ctx, (z[k] > 126) ? 126 : (z[k] < -126) ? -126 : (int)z[k]);
                }
                d->eots++;
                TRACE("eot at %d\n", ti);
                d->locked = false;
                d->n = (uint32_t)ti + 8 * SPS;
                return false;
            }
        }
        if (!d->confirmed) { // noise taken for two syncs (a few times a second): its frames scanned again at once, a
                             // short transmission (an SMS: an LSF, a packet frame, the EOT) not missed meanwhile
            unlock(d, d->lock_m + WIN + 1);
            return false;
        }
        if (++d->misses >= MAX_MISS) {
            unlock(d, (uint32_t)ti);
            return false;
        }
    }
    ti = (int32_t)((d->t + 128) >> 8);
    uint32_t a = (uint32_t)ti + WIN + 1, b = (uint32_t)ti + FRAME - WIN;
    // an LSF elsewhere in the frame while no LICH has shown this lock a stream's (ours may be noise's): its frame
    // decoded once all in (lsf_check()), the lock moved there if its CRC is good (an LSF comes once; an SMS is an LSF, a
    // packet frame and the EOT: no time for a second look)
    if (!d->lich_seen && !d->lsf_n) { // the best few (random data has LSF-like starts too), each a peak
        int32_t lc[M17_FAST_LSF_CANDS];
        for (uint32_t j = a; j < b; j++) {
            int32_t v = -d->c[j & MASK];
            if (v < HUNT) {
                continue;
            }
            int i = d->lsf_n;
            if (i && ((j - d->lsf_at[i - 1]) <= WIN)) { // the same peak
                if (v <= lc[i - 1]) {
                    continue;
                }
                i--;
            } else if (i == M17_FAST_LSF_CANDS) { // the weakest left out
                int w = 0;
                for (int q = 1; q < i; q++) {
                    w = (lc[q] < lc[w]) ? q : w;
                }
                if (v <= lc[w]) {
                    continue;
                }
                for (int q = w; q < i - 1; q++) {
                    lc[q] = lc[q + 1];
                    d->lsf_at[q] = d->lsf_at[q + 1];
                }
                i--;
            } else {
                d->lsf_n++;
            }
            lc[i] = v;
            d->lsf_at[i] = j;
        }
    }
    // a stronger sync elsewhere in the frame (ours not good): a false lock, moved there the second time in a row
    if (c < KEEP_GOOD) {
        uint32_t k = a;
        int32_t kc = 0;
        for (uint32_t j = a; j < b; j++) {
            int32_t cj = (d->c[j & MASK] < 0) ? -d->c[j & MASK] : d->c[j & MASK];
            if (cj > kc) {
                kc = cj;
                k = j;
            }
        }
        if (kc > c + MARGIN) {
            if (++d->rivals >= (d->confirmed ? 2 : 1)) { // the frames before not this signal's: the frame receiver over, a
                                    // new lock there (any sync next: it may be an LSF)
                d->moves++;
                d->cb(d->ctx, M17_DEMOD_LOST);
                lock(d, k);
                return false; // its frame once all its samples are in, its sync checked there first
            }
        } else {
            d->rivals = 0;
        }
    } else {
        d->rivals = 0;
    }
    return true;
}

// the LSFs track() saw, once their frames are all in: its CRC good: the lock moved there; true: moved
static bool lsf_check(m17_fast *d)
{
    int n = d->lsf_n;
    if (!n || ((int32_t)(d->cn - (d->lsf_at[n - 1] + FRAME)) < 0)) { // in time order: the last one's frame all in
        return false;
    }
    d->lsf_n = 0;
    int32_t cen[4];
    bool have = d->have_cen;
    memcpy(cen, d->cen, sizeof(cen));
    for (int i = 0; i < n; i++) {
        uint32_t m = d->lsf_at[i];
        int8_t z[192];
        d->have_cen = false;
        TRACE("lsf cand %lu\n", (unsigned long)m);
        if ((frame(d, ((int64_t)m << 8) + frac_peak(d, m), z, 1u << LSF) == LSF) && m17_lsf_check(&z[8])) {
            TRACE("lsf at %lu\n", (unsigned long)m);
            d->moves++;
            d->cb(d->ctx, M17_DEMOD_LOST);
            lock(d, m);
            return true;
        }
    }
    d->have_cen = have;
    memcpy(d->cen, cen, sizeof(cen));
    return false;
}

// the samples in: equalised, their signs, each start's correlation once its last symbol is in
static void put(m17_fast *d, const int16_t *x, int count)
{
    for (int k = 0; k < count; k++) { // the equaliser: its input kept twice over (h[i], h[i + TAPS]), read in one run
        int i = d->hi;
        d->h[i] = d->h[i + M17_FAST_TAPS] = x[k];
        d->hi = (i + 1 == M17_FAST_TAPS) ? 0 : (i + 1);
        const int16_t *h = &d->h[d->hi]; // the oldest first
        int32_t acc = 0;
        for (int j = 0; j < M17_FAST_TAPS; j++) {
            acc += TAPS[j] * h[j];
        }
        acc >>= 14;
        int32_t y = (acc > 32767) ? 32767 : (acc < -32768) ? -32768 : acc;
        d->x[d->w & MASK] = (int16_t)y;
        d->signs = (d->signs << 1) | (uint32_t)((y << 8) > d->dc);
        d->dc += ((y << 8) - d->dc) >> 10;
        d->w++;
        // the start whose last symbol this is: its correlation, the stream sync only (the LSF's its negative): hunting
        // needs no other (an LSF before a packet's frames), and repeated data like a packet sync once a frame held a
        // lock never checked by its LICH. Computed in full only when SIGNS of its 8 signs are a sync's
        uint32_t m = d->w - 1 - SPAN;
        uint32_t diff = (d->signs ^ SIGN_SYNC) & SIGN_MASK;
        diff += diff >> 4;
        diff += diff >> 8;
        diff += diff >> 16;
        int same = 8 - (int)(diff & 0xF);
        int16_t cv = 0;
        if ((same >= SIGNS) || (same <= 8 - SIGNS)) {
            int kind;
            cv = (int16_t)corr(d, m, &kind, (1u << STREAM) | (1u << LSF));
            cv = (kind == LSF) ? (int16_t)-cv : cv;
        }
        d->c[m & MASK] = cv;
        d->cn = m + 1;
    }
}

void m17_fast_samples(m17_fast *d, const int16_t *x, int count)
{
    put(d, x, count);
    for (;;) {
        if (!d->locked) {
            if ((int32_t)(d->w - d->n) > M17_FAST_RING - 16) { // fallen behind: the oldest kept
                d->n = d->w - (M17_FAST_RING - 16);
            }
            if ((int32_t)(d->cn - (d->n + 2 * FRAME)) < 0) {
                return;
            }
            if (!hunt(d)) {
                continue;
            }
        } else {
            int32_t ti = (int32_t)((d->t + 128) >> 8);
            // the rival search's starts and the frame's samples all in
            if ((int32_t)(d->cn - ((uint32_t)ti + FRAME)) < 0) {
                return;
            }
            if (lsf_check(d)) {
                continue;
            }
            if (!track(d)) {
                continue;
            }
        }
        int8_t z[192];
        uint32_t ti = (uint32_t)((d->t + 128) >> 8);
        int kind = frame(d, d->t, z, d->allow);
        // the next frame's sync: a stream's after a stream frame, a stream's or a packet's after the LSF, a packet's
        // after a packet frame
        d->allow = (kind == STREAM) ? (1u << STREAM) : (kind == LSF) ? ((1u << STREAM) | (1u << PACKET)) : (1u << PACKET);
        TRACE("frame %lu kind %d\n", (unsigned long)ti, kind);
        if (kind == STREAM) { // the LICH bad twice in a row: hunting again, this lock left out
            if (m17_lich_check(&z[8])) {
                d->bad_run = 0;
                // a stream's lock: two LICHs in a row (one decodes from random data 1 time in 10: Golay corrects 3)
                d->lich_seen = d->lich_seen || (++d->lich_run >= 2);
                d->confirmed = true;
            } else if (d->lich_run = 0, ++d->bad_run >= LICH_BAD) {
                d->lich_drops++;
                d->excluded = ti;
                d->excluded_set = true;
                unlock(d, ti);
                continue;
            }
        }
        for (int i = 0; i < 192; i++) {
            d->cb(d->ctx, z[i]);
        }
        d->t += (int64_t)FRAME << 8;
    }
}
