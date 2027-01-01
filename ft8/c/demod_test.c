// Host test of the FT8 decoder (src/services/ft8_demod.c): its own FT8 signals in noise, slots fed back to back.
// From the repository's top:
//   L=ft8/c/ft8_lib; gcc -O2 -Wall -Wno-format -DFT8_HOST -DHAVE_STPCPY -D_GNU_SOURCE -I$L -Isrc/services
//       ft8/c/demod_test.c src/services/ft8_demod.c $L/ft8/{constants,crc,message,text}.c -lm -o demod_test
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ft8/constants.h>
#include <ft8/crc.h>
#include <ft8/message.h>
#include "ft8_demod.h"

#define FS    8000
#define SLOT  (15 * FS)
#define BLOCK 1280 // samples
#define SLOTS 8
#define PER   6 // messages a slot
#define PI    3.14159265358979323846

static int16_t stream[(SLOTS + 1) * SLOT];
static size_t fed;
static int failures;

#define CHECK(x, ...)                                                                                                  \
    do {                                                                                                               \
        if (!(x)) {                                                                                                    \
            failures++;                                                                                                \
            printf("FAIL line %d: ", __LINE__);                                                                        \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

static double uniform(void)
{
    return (rand() + 1.0) / (RAND_MAX + 2.0);
}
static double gauss(void)
{
    return sqrt(-2 * log(uniform())) * cos(2 * PI * uniform());
}

static void tones_of(const char *text, uint8_t *tones)
{
    ftx_message_t msg;
    uint8_t a91[12], bits[174];
    if (ftx_message_encode(&msg, NULL, text) != FTX_MESSAGE_RC_OK) {
        printf("cannot encode %s\n", text);
        exit(1);
    }
    ftx_add_crc(msg.payload, a91);
    for (int i = 0; i < 91; i++) {
        bits[i] = (a91[i / 8] >> (7 - i % 8)) & 1;
    }
    for (int m = 0; m < 83; m++) {
        int x = 0;
        for (int i = 0; i < 91; i++) {
            x ^= bits[i] & (kFTX_LDPC_generator[m][i / 8] >> (7 - i % 8));
        }
        bits[91 + m] = x & 1;
    }
    for (int k = 0, d = 0; k < 79; k++) {
        if (k % 36 < 7) {
            tones[k] = kFT8_Costas_pattern[k % 36];
        } else {
            tones[k] = kFT8_Gray_map[(bits[d] << 2) | (bits[d + 1] << 1) | bits[d + 2]];
            d += 3;
        }
    }
}

// added to the audio: starting start seconds into it, its lowest tone at hz, snr dB in 2500 Hz
static void add(double *audio, const char *text, double start, double hz, double snr)
{
    uint8_t tones[79];
    double phase = 0, a = sqrt(2 * pow(10, snr / 10) * 2500.0 / (FS / 2));
    long at = lround(start * FS);
    tones_of(text, tones);
    for (int k = 0; k < 79 * BLOCK; k++) {
        phase += 2 * PI * (hz + 6.25 * tones[k / BLOCK]) / FS;
        audio[at + k] += a * sin(phase);
    }
}

typedef struct {
    char text[FT8_TEXT];
    double start, hz;
} sent_t;
static sent_t sent[SLOTS][PER];

static void make_stream(void)
{
    static double audio[(SLOTS + 1) * SLOT];
    for (size_t i = 0; i < sizeof(audio) / sizeof(audio[0]); i++) {
        audio[i] = gauss();
    }
    for (int s = 0; s < SLOTS; s++) {
        for (int i = 0; i < PER; i++) {
            sent_t *w = &sent[s][i];
            snprintf(w->text, sizeof(w->text), "CQ K%dA%c%c FN%d%d", 1 + s, 'B' + i, 'C' + s, i, s);
            w->start = 0.5 + ((i % 3) - 1) * 0.4 + uniform() * 0.05;
            w->hz = 560 + i * 300 + uniform() * 100;
            add(audio + s * SLOT, w->text, w->start, w->hz, -10);
        }
    }
    for (size_t i = 0; i < sizeof(stream) / sizeof(stream[0]); i++) {
        stream[i] = (int16_t)lround(audio[i] * 3000);
    }
}

static void feed_to(uint32_t block)
{
    while (ft8_demod_blocks() < block && fed < sizeof(stream) / sizeof(stream[0])) {
        ft8_demod_feed(&stream[fed], 80); // 10 ms
        fed += 80;
    }
    CHECK(ft8_demod_blocks() == block, "fed %u blocks, wanted %u", (unsigned)ft8_demod_blocks(), (unsigned)block);
}

static void restart(void)
{
    ft8_demod_start();
    fed = 0;
}

static uint32_t first_of(int slot)
{
    return (uint32_t)(slot * 375 + 2) / 4;
}

static void expect(int slot, const ft8_message_t *m, int count, const char *when)
{
    int got = 0;
    for (int i = 0; i < PER; i++) {
        const sent_t *w = &sent[slot][i];
        for (int j = 0; j < count; j++) {
            if (strcmp(m[j].text, w->text) != 0) {
                continue;
            }
            got++;
            double dt = m[j].dt_ms - (w->start - 0.5) * 1000;
            CHECK(fabs(dt) <= 100, "%s: dt off by %.0f ms", w->text, dt);
            CHECK(fabs(m[j].freq_hz - w->hz) <= 4, "%s: %u Hz, sent %.1f", w->text, m[j].freq_hz, w->hz);
        }
    }
    CHECK(got == PER && count == PER, "slot %d %s: %d of %d, %d messages", slot, when, got, PER, count);
}

int main(void)
{
    static ft8_message_t m[32];
    srand(1);
    make_stream();

    // every slot decoded as soon as it is in, the buffer going round 6 times
    restart();
    for (int s = 0; s < SLOTS; s++) {
        feed_to(first_of(s) + FT8_SLOT_BLOCKS);
        expect(s, m, ft8_demod_decode(first_of(s), m, 32), "at once");
    }
    // as late as allowed: the next slot's rows written into what the slot does not use
    restart();
    for (int s = 0; s < SLOTS; s++) {
        feed_to(first_of(s) + FT8_ROWS - 1);
        expect(s, m, ft8_demod_decode(first_of(s), m, 32), "late");
    }
    // too late, not yet fed, and a fuller list than asked for
    restart();
    feed_to(FT8_ROWS);
    CHECK(ft8_demod_decode(0, m, 32) == -1, "an overwritten slot decoded");
    CHECK(ft8_demod_decode(FT8_ROWS + 5, m, 32) == 0, "a slot not fed decoded");
    restart();
    feed_to(FT8_SLOT_BLOCKS);
    CHECK(ft8_demod_decode(0, m, 2) == 2, "max not kept");

    printf("%s: %d failures\n", failures ? "FAIL" : "OK", failures);
    return failures != 0;
}
