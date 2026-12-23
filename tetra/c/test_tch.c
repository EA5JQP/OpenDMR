/*
 * Host test of src/services/tetra_tch.c:  cc -O2 -Wall -I../../src/services test_tch.c ../../src/services/tetra_tch.c &&
 * ./a.out
 * A whole slot and a stolen one's half, encoded and decoded through a channel that flips bits. (The coding itself was
 * checked once against ETSI's reference encoder, which is not part of this repository: 500 slots of each, the same.)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tetra_tch.h"

static int failed;
#define CHECK(c, what) do { if (!(c)) { printf("FAIL %s\n", what); failed++; } } while (0)

int main(void)
{
    static const int percent[4] = {0, 2, 4, 25};

    srand(1);
    for (int half = 0; half < 2; half++) {
        int bits = half ? TETRA_TCH_HD_BITS : TETRA_TCH_BITS;

        for (int p = 0; p < 4; p++) {
            int good = 0, right = 0;

            for (int n = 0; n < 500; n++) {
                uint8_t in[2][TETRA_SPEECH_BITS], out[2][TETRA_SPEECH_BITS], coded[TETRA_TCH_BITS];
                int8_t soft[TETRA_TCH_BITS];
                uint32_t colour = 0x12345u * (uint32_t)n;

                for (int i = 0; i < 2 * TETRA_SPEECH_BITS; i++) {
                    in[i / TETRA_SPEECH_BITS][i % TETRA_SPEECH_BITS] = rand() & 1;
                }
                if (half) {
                    tetra_tch_half_encode(in[1], colour, coded);
                } else {
                    tetra_tch_encode((const uint8_t (*)[TETRA_SPEECH_BITS])in, colour, coded);
                }
                for (int i = 0; i < bits; i++) {
                    soft[i] = (coded[i] ^ (rand() % 100 < percent[p])) ? 100 : -100;
                }
                bool ok = half ? tetra_tch_half_decode(soft, colour, out[1]) : tetra_tch_decode(soft, colour, out);

                good += ok;
                right += ok && !memcmp(in[half], out[half], (size_t)(2 - half) * TETRA_SPEECH_BITS);
            }
            printf("%s, %2d%% channel errors: CRC passed %3d of 500, all bits right %3d\n", half ? "half" : "slot",
                   percent[p], good, right);
            if (p == 0) {
                CHECK(right == 500, "without errors");
            }
            if (p == 3) {
                CHECK(good < (half ? 80 : 20), "noise is refused");
            }
        }
    }
    printf(failed ? "%d FAILED\n" : "speech channel: ok\n", failed);
    return failed != 0;
}
