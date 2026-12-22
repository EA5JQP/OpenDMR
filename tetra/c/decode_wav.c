/*
 * The firmware's TETRA receiver on recordings (wide_probe.py --save), each on its own:
 *   cc -O2 -I../../src/services decode_wav.c ../../src/services/tetra_demod.c ../../src/services/tetra_l1.c
 *   ./a.out captures/x.s16 ...
 */
#include <stdio.h>
#include <string.h>
#include "tetra_demod.h"

int main(int argc, char **argv)
{
    static tetra_rx rx;
    uint32_t syncs = 0, bsch = 0, sysinfo = 0;

    for (int i = 1; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb");
        int16_t x[256];
        size_t n;

        if (!f) {
            perror(argv[i]);
            return 1;
        }
        tetra_rx_init(&rx);
        while ((n = fread(x, 2, 256, f)) > 0) {
            tetra_rx_samples(&rx, x, (int)n);
        }
        fclose(f);
        syncs += rx.result.syncs;
        bsch += rx.result.bsch;
        sysinfo += rx.result.sysinfo;
        if (rx.result.have_sync) {
            printf("%s: MCC %d MNC %d colour %d", argv[i], rx.result.sync.mcc, rx.result.sync.mnc,
                   rx.result.sync.colour_code);
            if (rx.result.have_cell) {
                printf(", %u Hz LA %d", (unsigned)rx.result.cell.frequency, rx.result.cell.location_area);
            }
            printf("\n");
        }
    }
    printf("%u training sequences, %u synchronization messages, %u SYSINFO\n", (unsigned)syncs, (unsigned)bsch,
           (unsigned)sysinfo);
    return 0;
}
