"""A TETRA test signal from an ADALM-Pluto, with every bit known: for the DM-32's 32 kHz receive path.

  python3 pluto_tx.py --selftest                 no hardware: the signal demodulated again, errors counted
  python3 pluto_tx.py --freq 4XX.XXXXe6          transmits until Ctrl-C (--atten: TX gain, dB, default -60)
  python3 pluto_tx.py --check captures/*.s16     bit errors of wide_probe.py recordings of this signal

Needs numpy; to transmit, pyadi-iio and libiio (with libiio 0.26, as Fedora has it, pylibiio 0.25 and not 1.0). Transmit only where you are licensed to: the default limits are the
70 cm amateur band. By cable, put 30 dB or more between the Pluto and the radio, and never press PTT: the radio's
transmitter destroys the Pluto.

The signal is a downlink's shape (EN 300 392-2 9.4.4): 8 slots repeated, the first a synchronization burst, the rest
normal bursts, pi/4-DQPSK at 18000 symbols/s, root raised cosine 0.35. The blocks carry pseudo random bits from
--seed, not coded data: it measures the demodulator, a protocol decoder reads nothing in it.
"""
import argparse
import signal
import sys
import time

import numpy as np

SYMBOL_RATE = 18000
SLOTS = 8
SPS = 128  # 2.304 MS/s: above the AD9363's lowest rate without its interpolator
ROLLOFF = 0.35
CYCLE_S = SLOTS * 255 / SYMBOL_RATE
LO_OFFSET = round(200000 * CYCLE_S) / CYCLE_S  # the LO's leak away from the signal; whole turns a cycle
STEP = {(0, 0): 1, (0, 1): 3, (1, 1): -3, (1, 0): -1}  # eighths of a turn


def bits(text):
    return [int(c) for c in text]


NTS1 = bits('1101000011101001110100')
NTS3 = bits('1011011100000110101101')
STS = bits('11000001100111001110100111000001100111')
FCF = [1] * 8 + [0] * 64 + [1] * 8


def cycle_bits(seed):
    rng = np.random.default_rng(seed)

    def data(n):
        return list(rng.integers(0, 2, n))

    head, tail = NTS3[10:], NTS3[:10]
    out = []
    for slot in range(SLOTS):
        if slot == 0:
            out += head + data(2) + FCF + data(120) + STS + data(30) + data(2) + data(216) + tail
        else:
            out += head + data(2) + data(216) + data(14) + NTS1 + data(16) + data(216) + data(2) + tail
        assert len(out) == 510 * (slot + 1)
    # the phase must come round to where it began, or the repeated buffer jumps: the last burst's phase adjustment
    at = len(out) - 12
    for pair in STEP:
        out[at:at + 2] = pair
        if sum(steps(out)) % 8 == 0:
            return np.array(out, dtype=np.uint8)
    raise AssertionError('no phase adjustment closes the cycle')


def steps(b):
    return [STEP[(int(b[i]), int(b[i + 1]))] for i in range(0, len(b), 2)]


def baseband(b, sps):
    """one cycle of the signal, shaped round the ends so that it repeats without a seam"""
    symbols = np.exp(1j * np.pi / 4 * np.cumsum(steps(b)))
    x = np.zeros(len(symbols) * sps, complex)
    x[::sps] = symbols
    f = np.abs(np.fft.fftfreq(len(x), 1 / (sps * SYMBOL_RATE))) / SYMBOL_RATE  # in symbol rates
    lo, hi = (1 - ROLLOFF) / 2, (1 + ROLLOFF) / 2
    shape = np.where(f <= lo, 1.0, np.where(f >= hi, 0.0, np.cos(np.pi / (2 * ROLLOFF) * (f - lo))))
    x = np.fft.ifft(np.fft.fft(x) * shape)
    return x / np.abs(x).max()


def bit_errors(got, sent):
    """the best place of got in the repeating cycle: (wrong bits, offset)"""
    twice = np.tile(sent, 3)
    return min((int(np.sum(got != twice[s:s + len(got)])), s) for s in range(0, len(sent), 2))


def demodulate(x, h):
    import fit_eq
    _, text = fit_eq.best_timing(fit_eq.matrices(x), h)
    return np.array(bits(text), dtype=np.uint8)


def selftest(seed):
    import fit_eq
    sent = cycle_bits(seed)
    # 576 kS/s through the matched filter a receiver has, then a discriminator, averaged down to 32 kHz
    sps = 32
    x = baseband(sent, sps)
    f = np.abs(np.fft.fftfreq(len(x), 1 / (sps * SYMBOL_RATE))) / SYMBOL_RATE
    lo, hi = (1 - ROLLOFF) / 2, (1 + ROLLOFF) / 2
    shape = np.where(f <= lo, 1.0, np.where(f >= hi, 0.0, np.cos(np.pi / (2 * ROLLOFF) * (f - lo))))
    x = np.fft.ifft(np.fft.fft(x) * shape)
    x = np.tile(x, 2)
    phase = np.unwrap(np.angle(x))
    t = np.arange(int(len(x) / (sps * SYMBOL_RATE) * 32000) - 1) / 32000
    at_32k = np.interp(t, np.arange(len(x)) / (sps * SYMBOL_RATE), phase)
    counts = np.diff(at_32k) * 32000 / (2 * np.pi) * 0.6
    h = np.zeros(fit_eq.TAPS)
    h[fit_eq.TAPS // 2] = 1000 * 2 * np.pi * 1000 / (600 * 32000)
    got = demodulate(counts[:4608], h)
    wrong, offset = bit_errors(got, sent)
    print('self-test: %d wrong of %d bits (offset %d)' % (wrong, len(got), offset))
    return wrong == 0


def check(files, seed):
    import fit_eq
    sent = cycle_bits(seed)
    h = np.zeros(fit_eq.TAPS)
    h[:len(fit_eq.M17)] = fit_eq.M17 / 16384 * 1000 * 2 * np.pi / (32 * fit_eq.M17_CPK)
    total = count = 0
    for name in files:
        got = demodulate(np.fromfile(name, '<i2').astype(float), h)
        wrong, _ = bit_errors(got, sent)
        total, count = total + wrong, count + len(got)
        print('%s: %d of %d bits wrong (%.1f%%)' % (name, wrong, len(got), 100 * wrong / len(got)))
    print('bit error rate %.2f%% (M17Forge equalizer; 50%% is nothing received)' % (100 * total / count))


def transmit(args):
    in_band = 430e6 <= args.freq - LO_OFFSET - 20e3 and args.freq + 20e3 <= 440e6
    if not in_band and not args.any_frequency:
        raise SystemExit('%.4f MHz (with the LO %d kHz below) is outside 430-440 MHz; --any-frequency if you may '
                         'transmit there' % (args.freq / 1e6, LO_OFFSET / 1000))
    import adi
    sdr = adi.Pluto(args.uri)
    rate = SPS * SYMBOL_RATE
    x = baseband(cycle_bits(args.seed), SPS)
    x = x * np.exp(2j * np.pi * LO_OFFSET * np.arange(len(x)) / rate)
    sdr.sample_rate = rate
    sdr.tx_rf_bandwidth = 1000000
    sdr.tx_lo = int(round(args.freq - LO_OFFSET))
    sdr.tx_hardwaregain_chan0 = args.atten
    sdr.tx_cyclic_buffer = True
    signal.signal(signal.SIGTERM, signal.default_int_handler)  # killed: the Pluto muted all the same
    try:
        sdr.tx((x * 0.7 * 2 ** 14).astype(np.complex64))
        print('transmitting on %.4f MHz (LO %.4f), TX gain %g dB; Ctrl-C stops' %
              (args.freq / 1e6, (args.freq - LO_OFFSET) / 1e6, args.atten))
        if args.seconds:
            time.sleep(args.seconds)
        else:
            while True:
                time.sleep(1)
    except KeyboardInterrupt:
        pass
    finally:
        sdr.tx_destroy_buffer()
        sdr.tx_hardwaregain_chan0 = -89
        print('stopped')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--freq', type=float, help='Hz, the signal centre')
    ap.add_argument('--atten', type=float, default=-60, help='Pluto TX gain, -89 to 0 dB (default -60)')
    ap.add_argument('--seconds', type=float, help='stop by itself after this long')
    ap.add_argument('--uri', default='usb:')
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--any-frequency', action='store_true')
    ap.add_argument('--selftest', action='store_true')
    ap.add_argument('--check', nargs='+', metavar='FILE')
    args = ap.parse_args()
    if args.selftest:
        sys.exit(0 if selftest(args.seed) else 1)
    if args.check:
        return check(args.check, args.seed)
    if args.freq is None:
        ap.error('--freq is needed to transmit')
    if not -89 <= args.atten <= 0:
        ap.error('--atten is from -89 to 0')
    transmit(args)


if __name__ == '__main__':
    main()
