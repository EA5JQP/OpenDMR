/*
 * Host test of src/services/tetra_l1.c:  cc -O2 -Wall -I../../src/services test_l1.c ../../src/services/tetra_l1.c &&
 * ./a.out
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tetra_l1.h"

static int failed;
#define CHECK(c, what) do { if (!(c)) { printf("FAIL %s\n", what); failed++; } } while (0)

// a block sent through a channel that flips each bit with probability percent
static int trial(int k1, int k, int a, uint32_t colour, int percent)
{
    uint8_t in[TETRA_K1_MAX], out[TETRA_K1_MAX], coded[432];
    int8_t soft[432];

    for (int i = 0; i < k1; i++) {
        in[i] = rand() & 1;
    }
    tetra_block_encode(in, k1, k, a, colour, coded);
    for (int i = 0; i < k; i++) {
        soft[i] = (coded[i] ^ (rand() % 100 < percent)) ? 100 : -100;
    }
    if (!tetra_block_decode(soft, k1, k, a, colour, out)) {
        return 0;
    }
    return memcmp(in, out, k1) ? -1 : 1;
}

int main(void)
{
    // (K1, K, a) of BSCH, SCH/HD and SCH/F (8.3.1)
    static const int chan[3][3] = {{60, 120, 11}, {124, 216, 101}, {268, 432, 103}};
    uint8_t sts[TETRA_STS_BITS] = {1, 1, 0, 0, 0, 0, 0, 1, 1, 0, 0, 1, 1, 1, 0, 0, 1, 1, 1,
                                   0, 1, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0, 1, 1, 0, 0, 1, 1, 1};

    CHECK(tetra_sts_errors(sts) == 0, "training sequence");
    srand(1);
    for (int c = 0; c < 3; c++) {
        static const int percent[4] = {0, 2, 5, 25};
        for (int p = 0; p < 4; p++) {
            int good = 0, wrong = 0;
            for (int n = 0; n < 500; n++) {
                int r = trial(chan[c][0], chan[c][1], chan[c][2], 0x12345u * c, percent[p]);
                good += r > 0;
                wrong += r < 0;
            }
            printf("%3d bits, %2d%% channel errors: %3d of 500 decoded, %d wrong\n", chan[c][0], percent[p], good, wrong);
            CHECK(wrong == 0, "a wrong message passed the CRC");
            CHECK(percent[p] > 0 || good == 500, "clean channel");
            CHECK(percent[p] != 2 || good > 350, "a few errors corrected"); // hard decisions: not all
            CHECK(percent[p] < 25 || good == 0, "noise decoded");
        }
    }
    // a SYSINFO message: main carrier 874 in the 400 MHz band, location area 102
    {
        uint8_t in[124] = {1, 0, 0, 0}, coded[TETRA_HD_BITS];
        int8_t soft[TETRA_HD_BITS];
        tetra_cell_info cell;
        uint32_t colour = tetra_colour(1, 2, 3);
        for (int i = 0; i < 12; i++) {
            in[4 + i] = (874 >> (11 - i)) & 1;
        }
        in[17] = 1; // band 0100
        for (int i = 0; i < 14; i++) {
            in[82 + i] = (102 >> (13 - i)) & 1;
        }
        tetra_block_encode(in, 124, TETRA_HD_BITS, 101, colour, coded);
        for (int i = 0; i < TETRA_HD_BITS; i++) {
            soft[i] = coded[i] ? 100 : -100;
        }
        CHECK(tetra_sysinfo_decode(soft, colour, &cell) == 1, "sysinfo");
        CHECK(cell.frequency == 421850000 && cell.location_area == 102, "sysinfo fields");
        CHECK(tetra_sysinfo_decode(soft, colour ^ 1, &cell) == -1, "another cell's colour code");
    }
    // the access assignment: every message survives 3 wrong bits; its code's words differ in 8 or more
    {
        uint8_t coded[TETRA_BB_BITS], zero[TETRA_BB_BITS];
        int8_t soft[TETRA_BB_BITS];
        uint16_t out = 0;
        int least = 99, good = 0, noise = 0;
        tetra_aach_encode(0, 0, zero);
        for (int m = 0; m < 16384; m++) {
            int weight = 0;
            tetra_aach_encode((uint16_t)m, 0, coded);
            for (int i = 0; i < TETRA_BB_BITS; i++) {
                weight += coded[i] != zero[i];
            }
            if (m && weight < least) {
                least = weight;
            }
        }
        CHECK(least == 8, "AACH code distance");
        for (int n = 0; n < 2000; n++) {
            uint16_t in = rand() & 0x3FFF;
            tetra_aach_encode(in, 0x1234, coded);
            for (int i = 0; i < TETRA_BB_BITS; i++) {
                soft[i] = coded[i] ? 100 : -100;
            }
            for (int e = 0; e < n % 4; e++) {
                int i = (n * 7 + e * 11) % TETRA_BB_BITS;
                soft[i] = (int8_t)-soft[i];
            }
            good += tetra_aach_decode(soft, 0x1234, &out) == n % 4 && out == in;
            for (int i = 0; i < TETRA_BB_BITS; i++) {
                soft[i] = rand() % 201 - 100;
            }
            noise += tetra_aach_decode(soft, 0x1234, &out) >= 0;
        }
        printf("AACH: %d of 2000 with up to 3 errors decoded, noise accepted %d\n", good, noise);
        CHECK(good == 2000, "AACH");
    }
    return failed != 0;
}
