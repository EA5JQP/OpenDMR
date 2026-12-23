// src/services/tetra_phy.c on the PC: a discriminator recording at 38.4 kHz (int16, little endian; tetra/py/tetra_tx.py
// disc) through the receiver in chunks of 256, as the radio's recording comes; what it decoded printed.
#include <stdio.h>
#include <stdlib.h>

#include "tetra_phy.h"

static tetra_phy phy;

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: tetra_rx FILE [CHUNK]\n");
        return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f) {
        perror(argv[1]);
        return 2;
    }
    int chunk = (argc > 2) ? atoi(argv[2]) : 256;
    tetra_phy_init(&phy);
    static int16_t x[4096];
    size_t n;
    bool had_sync = false, had_sysinfo = false;
    uint32_t samples = 0;
    while ((n = fread(x, 2, (size_t)chunk, f)) > 0) {
        tetra_phy_samples(&phy, x, (int)n);
        samples += (uint32_t)n;
        if (phy.cell.sync_valid && !had_sync) {
            had_sync = true;
            printf("sync at %.3f s\n", samples / 38400.0);
        }
        if (phy.cell.sysinfo_valid && !had_sysinfo) {
            had_sysinfo = true;
            printf("sysinfo at %.3f s\n", samples / 38400.0);
        }
    }
    fclose(f);
    const tetra_cell *c = &phy.cell;
    const tetra_stats *s = &phy.stats;
    printf("locked %d inverted %d tn %u fn %u mn %u\n", phy.locked, phy.inverted, phy.tn, phy.fn, phy.mn);
    printf("mcc %u mnc %u cc %u system code %u sharing %u\n", c->mcc, c->mnc, c->colour_code, c->system_code,
           c->sharing_mode);
    printf("carrier %u band %u offset %u duplex %u reverse %u la %u class 0x%04X service 0x%03X hyperframe %u\n",
           c->main_carrier, c->band, c->offset, c->duplex, c->reverse, c->location_area, c->subscriber_class,
           c->bs_service, c->hyperframe);
    printf("bursts %u sync %u/%u sysinfo %u schhd %u bad %u hunts %u lost %u train errs %u/%u\n", s->bursts,
           s->sync_ok, s->sync_bursts, s->sysinfo_ok, s->schhd_ok, s->schhd_bad, s->hunts, s->lost, s->train_errs,
           s->train_syms);
    return 0;
}
