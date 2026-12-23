/*
 * The firmware's TETRA receiver on recordings (wide_probe.py --save), each on its own:
 *   cc -O2 -I../../src/services decode_wav.c ../../src/services/tetra_demod.c ../../src/services/tetra_l1.c ../../src/services/tetra_mac.c ../../src/services/tetra_tch.c
 *   ./a.out captures/x.s16 ...
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tetra_demod.h"

// Each timeslot's frames appended to <recording>.ts<n>.speech, in the form ETSI's speech decoder reads (EN 300 395-2,
// sdecoder): 16 bit words, the bad frame flag, then the 137 bits
static void write_speech(const char *recording, const tetra_rx_result *result)
{
    char name[1024];

    snprintf(name, sizeof(name), "%s.ts%d.speech", recording, result->speech_slot + 1);
    FILE *f = fopen(name, "ab");

    if (!f) {
        perror(name);
        exit(1);
    }
    for (int i = 2 - result->speech_frames; i < 2; i++) {
        int16_t frame[1 + TETRA_SPEECH_BITS] = {result->speech_bad};

        for (int k = 0; k < TETRA_SPEECH_BITS; k++) {
            frame[1 + k] = result->speech[i][k];
        }
        fwrite(frame, 2, 1 + TETRA_SPEECH_BITS, f);
    }
    fclose(f);
}

int main(int argc, char **argv)
{
    static tetra_rx rx;
    static tetra_rx_result result;
    uint32_t syncs = 0, bsch = 0, sysinfo = 0, slots = 0, aach = 0, blocks = 0, blocks_ok = 0, pdus = 0, cmce = 0;
    uint32_t voice_ok = 0, voice_bad = 0;

    bool speech = argc > 1 && !strcmp(argv[1], "--speech");

    for (int i = speech ? 2 : 1; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb");
        int16_t x[256];
        size_t n;

        if (!f) {
            perror(argv[i]);
            return 1;
        }
        tetra_rx_init(&rx);
        memset(&result, 0, sizeof(result));
        while ((n = fread(x, 2, 256, f)) > 0) {
            tetra_rx_samples(&rx, x, (int)n);
            if (rx.ready) {
                if (tetra_burst_decode(&rx.burst, &result)) {
                    tetra_rx_anchor(&rx, rx.burst.point, &result.sync);
                }
                rx.ready = 0;
            }
            while (tetra_queue_decode(&rx, &result)) {
                if (speech && result.speech_frames) {
                    write_speech(argv[i], &result);
                }
            }
        }
        fclose(f);
        slots += rx.slots;
        voice_ok += result.voice_ok;
        voice_bad += result.voice_bad;
        blocks += result.blocks;
        blocks_ok += result.blocks_ok;
        pdus += result.calls.pdus;
        cmce += result.calls.cmce;
        aach += rx.aach;
        if (rx.slots) {
            printf("%s: %u timeslots, %u read; usage", argv[i], (unsigned)rx.slots, (unsigned)rx.aach);
            for (int k = 0; k < 4; k++) {
                printf(" %d", rx.usage[k]);
            }
            printf("\n");
        }
        syncs += rx.syncs;
        bsch += result.bsch;
        sysinfo += result.sysinfo;
        if (result.have_sync) {
            printf("%s: MCC %d MNC %d colour %d", argv[i], result.sync.mcc, result.sync.mnc,
                   result.sync.colour_code);
            if (result.have_cell) {
                printf(", %u Hz LA %d", (unsigned)result.cell.frequency, result.cell.location_area);
            }
            printf("\n");
        }
    }
    printf("%u training sequences, %u synchronization messages, %u SYSINFO\n", (unsigned)syncs, (unsigned)bsch,
           (unsigned)sysinfo);
    printf("%u timeslots with their training sequence, %u access assignments\n", (unsigned)slots, (unsigned)aach);
    printf("%u signalling blocks, %u passed the CRC; %u addressed PDUs, %u call control messages\n", (unsigned)blocks,
           (unsigned)blocks_ok, (unsigned)pdus, (unsigned)cmce);
    printf("%u speech frames passed the CRC, %u failed\n", (unsigned)voice_ok, (unsigned)voice_bad);
    return 0;
}
