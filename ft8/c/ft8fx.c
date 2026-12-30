// FT8 receive in integers: 500 - 2500 Hz, two time steps a symbol, 6.25 Hz bins, 4-bit waterfall
#include <string.h>
#include <ft8/constants.h>
#include <ft8/crc.h>
#include <ft8/message.h>
#include "ft8fx.h"
#include "tables.h"

#define BLOCKS 93
#define BINS 321                 // 6.25 Hz bins from 500 Hz
#define MIN_BIN 80
#define ROW (2 * BINS)
#define ROW_BYTES ((ROW + 1) / 2)
#define CANDS 140

static uint8_t wf[BLOCKS][ROW_BYTES];
static uint8_t floors[BLOCKS];
static int16_t hist[1024];
static int32_t fre[512], fim[512];
static uint8_t row[ROW];
static int16_t rs_line[32];
static int rs_at, rs_phase, hop_at, nblocks;

typedef struct { int16_t score, time; uint16_t freq; uint8_t sub; } cand_t;
static cand_t cands[CANDS];
static int16_t llr[174], post[174], R[83][7];

int ft8fx_blocks_done(void) { return nblocks; }

static int32_t sin_q15(int i) // i in 1/2048 of a turn
{
    i &= 2047;
    if (i < 512) return SINE[i];
    if (i < 1024) return SINE[1024 - i];
    if (i < 1536) return -SINE[i - 1024];
    return -SINE[2048 - i];
}

static void fft512(void)
{
    for (int i = 1, j = 0; i < 512; i++) {
        int bit = 256;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            int32_t t = fre[i]; fre[i] = fre[j]; fre[j] = t;
            t = fim[i]; fim[i] = fim[j]; fim[j] = t;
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
    if (!v) return 0;
    int n = 31 - __builtin_clz(v);
    uint32_t m = (n >= 6) ? (v >> (n - 6)) : (v << (6 - n));
    return (n << 8) + LOG2F[m - 64];
}

static int tsub, peak;
static uint16_t count[256];

static void step(void) // the last 1024 samples: half a row (a time step) of the waterfall
{
    if (nblocks >= BLOCKS) return;
    int32_t top = 1;
    for (int i = 0; i < 1024; i++) {
        int32_t v = hist[i] < 0 ? -hist[i] : hist[i];
        if (v > top) top = v;
    }
    int shift = 0;
    while ((top << (shift + 1)) < 32000) shift++;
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
        if (u > peak) peak = u;
    }
    if (++tsub < 2) return;
    tsub = 0;
    int med = 0, seen = 0;
    while (seen + count[med] <= ROW / 2) seen += count[med++];
    int floor = med - 12;
    if (floor < peak - 62) floor = peak - 62;
    if (floor < 0) floor = 0;
    floors[nblocks] = (uint8_t)floor;
    for (int i = 0; i < ROW; i++) {
        int q = (row[i] - floor) / 4;
        q = q < 0 ? 0 : (q > 15 ? 15 : q);
        if (i & 1) wf[nblocks][i >> 1] |= (uint8_t)(q << 4);
        else wf[nblocks][i >> 1] = (uint8_t)q;
    }
    nblocks++;
}

void ft8fx_start(void)
{
    memset(hist, 0, sizeof(hist));
    memset(rs_line, 0, sizeof(rs_line));
    rs_at = rs_phase = hop_at = nblocks = tsub = 0;
}

void ft8fx_feed(const int16_t *pcm, int n)
{
    while (n--) {
        rs_at = (rs_at + 15) & 15;
        rs_line[rs_at] = rs_line[rs_at + 16] = *pcm++;
        while (rs_phase < 4) { // 4 up, 5 down
            int32_t acc = 0;
            for (int t = 0; t < 16; t++) acc += (rs_line[rs_at + t] * RS_TAPS[t * 4 + rs_phase]) >> 4;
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
    int q = wf[t][i >> 1];
    return floors[t] + (((i & 1) ? (q >> 4) : (q & 15)) << 2) + 2;
}

static int sync_score(int time, int base)
{
    int score = 0, n = 0;
    for (int m = 0; m < 3; m++) {
        for (int k = 0; k < 7; k++) {
            int t = time + 36 * m + k;
            if (t < 0) continue;
            if (t >= nblocks) break;
            int sm = kFT8_Costas_pattern[k], v = mag(t, base + sm);
            if (sm > 0) { score += v - mag(t, base + sm - 1); n++; }
            if (sm < 7) { score += v - mag(t, base + sm + 1); n++; }
            if (k > 0 && t > 0) { score += v - mag(t - 1, base + sm); n++; }
            if (k < 6 && t + 1 < nblocks) { score += v - mag(t + 1, base + sm); n++; }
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
                if (s < 10) continue;
                if (n < CANDS) cands[n++] = (cand_t){s, time, f, sub};
                else if (s > cands[worst].score) cands[worst] = (cand_t){s, time, f, sub};
                else continue;
                if (n == CANDS) {
                    worst = 0;
                    for (int i = 1; i < CANDS; i++) if (cands[i].score < cands[worst].score) worst = i;
                }
            }
        }
    }
    for (int i = 1; i < n; i++) { // the strongest first
        cand_t c = cands[i];
        int j = i;
        for (; j && cands[j - 1].score < c.score; j--) cands[j] = cands[j - 1];
        cands[j] = c;
    }
    return n;
}

static uint32_t isqrt32(uint32_t v)
{
    uint32_t r = 0, b = 1u << 30;
    while (b > v) b >>= 2;
    for (; b; b >>= 2) {
        if (v >= r + b) { v -= r + b; r = (r >> 1) + b; }
        else r >>= 1;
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
        if (t < 0 || t >= nblocks) { l[0] = l[1] = l[2] = 0; continue; }
        int s[8];
        for (int j = 0; j < 8; j++) s[j] = mag(t, base + kFT8_Gray_map[j]);
        l[0] = max4(s[0], s[1], s[2], s[3]) - max4(s[4], s[5], s[6], s[7]);
        l[1] = max4(s[0], s[1], s[4], s[5]) - max4(s[2], s[3], s[6], s[7]);
        l[2] = max4(s[0], s[2], s[4], s[6]) - max4(s[1], s[3], s[5], s[7]);
    }
    for (int i = 0; i < 174; i++) { sum += llr[i]; sum2 += llr[i] * llr[i]; }
    int32_t var16 = (int32_t)(((int64_t)(174 * sum2 - sum * sum) * 16) / 30276); // variance x 16
    if (var16 < 1) var16 = 1;
    int32_t k = (int32_t)isqrt32(402653184u / (uint32_t)var16) * 8; // Q8, to Q5 likelihoods of variance 24
    for (int i = 0; i < 174; i++) llr[i] = (int16_t)((llr[i] * k) >> 8);
}

static int ldpc(uint8_t *plain) // normalized min-sum, a check node at a time; 0: a codeword
{
    memcpy(post, llr, sizeof(post));
    memset(R, 0, sizeof(R));
    for (int iter = 0; iter < 25; iter++) {
        int errors = 0, ones = 0;
        for (int n = 0; n < 174; n++) { plain[n] = post[n] < 0; ones += plain[n]; }
        for (int m = 0; m < 83; m++) {
            int x = 0;
            for (int i = 0; i < kFTX_LDPC_Num_rows[m]; i++) x ^= plain[kFTX_LDPC_Nm[m][i] - 1];
            errors += x;
        }
        if (!ones) return 1;
        if (!errors) return 0;
        for (int m = 0; m < 83; m++) {
            int q[7], rows = kFTX_LDPC_Num_rows[m], min1 = 32767, min2 = 32767, at = 0, sign = 0;
            for (int i = 0; i < rows; i++) {
                q[i] = post[kFTX_LDPC_Nm[m][i] - 1] - R[m][i];
                int a = q[i] < 0 ? -q[i] : q[i];
                sign ^= q[i] < 0;
                if (a < min1) { min2 = min1; min1 = a; at = i; }
                else if (a < min2) min2 = a;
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

int ft8fx_decode(char (*text)[36], int max_texts)
{
    static uint8_t plain[174];
    int found = 0, n = search();
    for (int c = 0; c < n && found < max_texts; c++) {
        likelihoods(&cands[c]);
        if (ldpc(plain)) continue;
        uint8_t a91[12] = {0};
        for (int i = 0; i < 91; i++) a91[i / 8] |= (uint8_t)(plain[i] << (7 - i % 8));
        ftx_message_t msg;
        memcpy(msg.payload, a91, 10);
        uint16_t got = ftx_extract_crc(a91);
        a91[9] &= 0xF8;
        a91[10] = 0;
        if (got != ftx_compute_crc(a91, 96 - 14)) continue;
        msg.hash = got;
        char t[FTX_MAX_MESSAGE_LENGTH + 1];
        ftx_message_offsets_t off;
        if (ftx_message_decode(&msg, NULL, t, &off) != FTX_MESSAGE_RC_OK) continue;
        t[35] = 0;
        int dup = 0;
        for (int i = 0; i < found; i++) dup |= !strcmp(text[i], t);
        if (!dup) strcpy(text[found++], t);
    }
    return found;
}
