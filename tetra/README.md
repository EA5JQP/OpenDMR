# TETRA receive (#669)

The radio's TETRA downlink receiver, written from ETSI EN 300 392-2 V3.8.1 (no code from other projects): the cell's
SYNC (BSCH) and SYSINFO (BNCH on SCH/HD), on a channel or VFO in mode TETRA (`CODEPLUG_MODE_TETRA`, stored as a
digital channel with `opendmr_mode` 0xA9): the cell's card in the call panel's place (`qso_panel_draw_tetra()`).
Receive only, signalling only: no speech, no messages, no talkgroups.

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

Over the air (2026-12-23, `tetra_tx.py iq` from a HackRF on 438.5 MHz, COM10 in mode TETRA, 40 s a level; the levels
from the HackRF's gain, roughly):

| Level | Before (same day) | Now: first SYNC | SYNC decoded | SYSINFO |
|---|---|---|---|---|
| -102 dBm | 38 of 38 | 2 s | 39 of 40 | 39 |
| -112 dBm | 55 of 73 | 2 s | 38 of 39 | 39 |
| -115 dBm | - | 2 s | 35 of 40 | 39 |
| -117 dBm | none | 6 s | 19 of 38 | 35 |
| -119 dBm | none | 4 s | 9 of 38 | 37 |

CPU: 18.7 % hunting (no cell; 14 % before the lower hunting thresholds), 7 % locked, 18 ms the longest call.

What gave it (modelled recordings, 11 of 20 s at each SNR: those with a SYNC decoded / with SYSINFO, before -> now):
6 dB 1 / 1 -> 7 / 6, 7 dB 4 / 2 -> 10 / 10, 8 dB 9 / 8 -> 11 / 11; about 2 dB:
- the hunt's thresholds lower (HUNT_R2 640 -> 400, FOUND_R2 500 -> 300: no false find on noise, the BSCH's CRC
  decides);
- a find whose BSCH does not decode keeps its time line, the BSCH tried where the next synchronization bursts can be
  (71 bursts on, 75 once in four) for 8 multiframes; the equaliser refitted on the first strong one;
- locked, the synchronization burst by its place (frame 18, timeslot 4 - (MN + 1) mod 4), decoded however weak;
- SYSINFO (the same PDU each multiframe) combined over the last three synchronization bursts' soft bits.
Tried and dropped: decision feedback on the absolute phase (worse: the audio path's low pass makes the phase noise of
neighbouring symbols alike, which the plain difference cancels), the equaliser fitted on every burst (no change).

## Assumptions to check against a real cell

- The extended colour code for the scrambling: MCC (10), MNC (14), colour code (6), e(1) first (the figure in 8.2.5.2
  did not come through the PDF's text).
- The downlink frequency: band x 100 MHz + main carrier x 25 kHz + offset (0, +6.25, -6.25, +12.5 kHz).
- The AACH's (30,14) code matrix as extracted is unreliable; the receiver does not use the AACH.
