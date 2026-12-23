# TETRA receive (#669)

The radio's TETRA downlink receiver, written from ETSI EN 300 392-2 V3.8.1 (no code from other projects): the cell's
SYNC (BSCH) and SYSINFO (BNCH on SCH/HD), shown by the VFO tile "TETRA" (`src/app/tetra_screen.c`). Receive only, no
speech, no talkgroups yet.

| Where | What |
|---|---|
| `src/services/tetra_phy.c` | The receiver: pi/4-DQPSK from the FM discriminator at 38.4 kHz (the running sum of the samples is the phase), hunting on the y training sequence, burst tracking, an adaptive equaliser, descrambling, deinterleaving, Viterbi (RCPC 2/3), CRC, SYNC and SYSINFO. No OS, no hardware: also built on the PC |
| `src/services/tetra_radio.c` | On the radio: the recording at 38.4 kHz (afrx, `AFREC_38K4`), the FD6818's widest filters (`trx_wide_baseband()`), the state in the overlay RAM (`OVERLAY_TETRA`); a test hook to inject samples over the cable |
| `tetra/py/tetra_l1.py` | The transmit side from the standard (training sequences, CRC, RCPC, interleaving, scrambling, bursts) |
| `tetra/py/tetra_tx.py` | A continuous downlink (MCC 302, MNC 1, CC 5, LA 1234, carrier 1940 in band 4): `iq` for a HackRF, `disc` through a model of the radio's discriminator (38.4 kHz int16, as the recording) |
| `tetra/c/tetra_rx.c` | `tetra_phy.c` on a recording file |
| `tetra/c/check_rx.py` | The test (`tests/firmware/test_tetra_rx.py`): clean, 15 dB, inverted, 3 kHz off, 3 s without signal |

```
py tetra/py/tetra_tx.py disc out.raw 20 --snr 15
gcc -O2 -Isrc/services -o tetra_rx tetra/c/tetra_rx.c src/services/tetra_phy.c -lm
./tetra_rx out.raw
```

## Results (2026-12-23)

Modelled recordings (20 s each): SYNC and SYSINFO all decoded from 12 dB SNR (in 25 kHz) up; at 10 dB SYNC 14 of
16, SYSINFO 9 of 16. At 1/8 of the level, 3 kHz off frequency, inverted, 100 ppm clock error: the same as at 15 dB.
On the radio (COM10, the samples injected over the cable): 36 of 36 SYNC and SYSINFO, CPU 13.5% hunting (no cell),
7.1% locked (12.6 ms the longest call; the ring holds 53 ms).

Not tested yet: a real TETRA signal on the radio (the HackRF was not available).

## Assumptions to check against a real cell

- The extended colour code for the scrambling: MCC (10), MNC (14), colour code (6), e(1) first (the figure in 8.2.5.2
  did not come through the PDF's text).
- The downlink frequency: band x 100 MHz + main carrier x 25 kHz + offset (0, +6.25, -6.25, +12.5 kHz).
- The AACH's (30,14) code matrix as extracted is unreliable; the receiver does not use the AACH.
