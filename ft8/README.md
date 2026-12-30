# FT8 on the DM-32: feasibility work

Not part of the firmware: nothing here is built into it. A receive decoder in integers, its tests, and a transmit test.

| Path | What |
|---|---|
| `c/ft8fx.[ch]` | The decoder: 8 kHz audio in, the messages of a 15 s slot out |
| `c/tables.h` | Its tables (`py/gen_tables.py`) |
| `c/ft8_lib/` | Tables, CRC and message text from [ft8_lib](https://github.com/kgoba/ft8_lib) `9fec6ca`, unchanged (MIT, its LICENSE there) |
| `c/host.c`, `c/reference.c` | Host harnesses: the decoder, and ft8_lib's floating point one |
| `c/radio/` | To run the decoder from the radio's RAM |
| `py/sim.py` | Both decoders on simulated signals |
| `py/run_on_radio.py` | The decoder timed on a radio, nothing flashed |
| `py/tx_test.py` | One FT8 message sent with `ssb tone`, the tone changed over the cable |

## The decoder

500 - 2500 Hz, the audio resampled to 6.4 kHz, a waterfall of two time steps a symbol and 6.25 Hz bins in 4 bits
(29 KB), ft8_lib's Costas search, soft bits, a normalized min-sum LDPC decoder; no floating point.

The 4 bits' range is 31 dB a symbol: its floor max(median - 6 dB, peak - 31 dB). From the median alone, strong signals
failed. **One time step a symbol (with 3.125 Hz bins, the same size) is not enough**: at some start times almost no
message decodes, however strong.

## Measured on a DM-32UV (0.13.3, 2026-12-30)

| | |
|---|---|
| Decode | 0.5 - 0.6 s with one signal, 0.88 s with 20 |
| Audio processing | 0.67 s of CPU a 15 s slot |
| Code, RAM, stack | about 15 KB, 40 KB, 440 bytes |
| Free RAM in USB receive | 0x44400 - 0x518EC (53 KB) untouched for 60 s |
| USB receive's CPU | about 9 % more than FM |
| Program flash free in 0.13.4 | about 170 KB |

These ran in FM, on recordings of the radio's USB audio (a PlutoSDR transmitting) and on a simulated crowded band.

## Simulated (`sim.py`)

SNR in 2500 Hz; reference: ft8_lib, 200 - 3000 Hz, two time and two frequency steps, floating point (163 KB).

| | Reference | This decoder |
|---|---|---|
| Half the messages decoded | -19 dB | -17 dB |
| -10 dB and stronger, any start time | 100 % | 100 % |
| 10 / 20 / 30 signals, -16 .. 0 dB | 85 / 73 / 62 % | 79 / 64 / 52 % |
| -15 dB, slow / fast fading | 61 / 52 % | 11 / 6 % |
| -10 dB, slow / fast fading | 97 / 100 % | 85 / 78 % |

No wrong message in these runs. Fading of weak signals is where it is weakest.

## Transmit

With the 0.13.3 release, `tx_test.py`'s method (at 12 % drive on 432.174 MHz) was received by a PlutoSDR and decoded:
tone error 2.3 Hz rms, 4.7 Hz at most; drift 3.6 - 5.6 Hz a message, the PlutoSDR's included. Output power and spurious
emissions were not measured.

Both `run_on_radio.py` and `tx_test.py` were run on the radio as committed (2026-12-30). `run_on_radio.py` gave the
figures above again (stack up to 496 bytes); `tx_test.py`'s message decoded, tone error 1.5 Hz rms, 3.5 Hz at most,
drift 1.8 Hz.

**Power the radio off and on between `run_on_radio.py` and any transmit test.** After it (RAM loads, then `reboot`),
`ssb tone` failed twice: no clean tone, the signal spread from about -1.0 to +1.1 kHz round the carrier. After a
power off and on it was right, and it was also right after a `reboot` with nothing loaded before (one try). The likely
cause is something the loaded blocks leave in RAM that a restart keeps; not established.

## Not done

A receive mode in the firmware: the audio from the SSB receiver, the slots timed by GPS, the messages on screen.
Nothing has decoded audio as it arrives. A decode takes under 1 s of the second or two between messages; stations
with late clocks may be cut off.
