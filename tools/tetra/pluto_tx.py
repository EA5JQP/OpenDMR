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

With --coded the synchronization bursts carry coded messages (needs a host cc), for the firmware's TETRA monitor: the
test network MCC 1 MNC 1, colour code 1, location area 1, the carrier that of --freq; a call to group 1001 set up and
handed over; speech frames (random bits) in timeslot 2. --sync-slots N sends N of them in
the 8 slots (about 9 a second each).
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
NTS2 = bits('0111101001000011011110')
NTS3 = bits('1011011100000110101101')
STS = bits('11000001100111001110100111000001100111')
FCF = [1] * 8 + [0] * 64 + [1] * 8


def put(out, at, n, value):
    for i in range(n):
        out[at + i] = (value >> (n - 1 - i)) & 1


# the access assignments sent, timeslots 1 - 4 (21.4.7.2): common control; traffic, marker 5; unallocated; marker 9
AACH = [0, 1 << 12 | 5 << 6 | 5, 1 << 12, 1 << 12 | 9 << 6 | 9]


def field(value, n):
    return [(value >> (n - 1 - i)) & 1 for i in range(n)]


def resource(ssi, message, n):
    """a block of n bits: a MAC-RESOURCE PDU to ssi (table 21.55) with a CMCE message in a BL-UDATA, then a null PDU"""
    sdu = field(2, 4) + field(2, 3) + message
    used = 43 + len(sdu)
    octets = (used + 7) // 8
    fill = octets * 8 - used
    out = (field(0, 2) + field(fill > 0, 1) + field(0, 4) + field(octets, 6) + field(1, 3) + field(ssi, 24) +
           field(0, 3) + sdu + ([1] + [0] * (fill - 1) if fill else []))
    out += field(0, 7) + field(2, 6) + field(0, 3)
    return np.array(out + [1] + [0] * (n - len(out) - 1), np.uint8)


# call 7 of group 1001: D-SETUP (table 14.15) from 2001, then D-TX GRANTED (table 14.18) to 2002
SETUP = (field(7, 5) + field(7, 14) + field(0, 4 + 1 + 1 + 8 + 2 + 1 + 4) + [1, 0, 0, 1] + field(1, 2) +
         field(2001, 24) + [0])
TX_GRANTED = field(11, 5) + field(7, 14) + field(0, 2 + 1 + 1 + 1) + [1, 0, 1] + field(1, 2) + field(2002, 24) + [0]


def coded_blocks(freq, speech_file=None):
    """for each slot: synchronization block 1, block 2 and the broadcast block, the test cell's SYNC, SYSINFO and
    ACCESS-ASSIGN encoded by the firmware's tetra_l1.c"""
    import ctypes
    import os
    import subprocess
    import tempfile
    services = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'src', 'services')
    band = int(freq // 100e6)
    # the offset (table 21.65: 0, +6.25, -6.25, +12.5 kHz) that leaves a whole number of 25 kHz carriers
    offset, hz = next((code, o) for code, o in enumerate((0, 6250, -6250, 12500)) if (round(freq) - o) % 25000 == 0)
    sync = np.zeros(60, np.uint8)  # table 21.76, then D-MLE-SYNC (table 18.17)
    put(sync, 4, 6, 1)  # colour code; timeslot 1, frame and multiframe 1
    put(sync, 17, 6, 1)
    put(sync, 31, 10, 1)  # MCC
    put(sync, 41, 14, 1)  # MNC
    cell = np.zeros(124, np.uint8)  # table 21.65: broadcast, SYSINFO; D-MLE-SYSINFO in the last 42 bits
    put(cell, 0, 4, 8)
    put(cell, 4, 12, (round(freq) - hz - band * 100000000) // 25000)
    put(cell, 16, 4, band)
    put(cell, 20, 2, offset)
    put(cell, 82, 14, 1)  # location area
    with tempfile.TemporaryDirectory() as directory:
        so = os.path.join(directory, 'l1.so')
        subprocess.run(['cc', '-O2', '-shared', '-fPIC', os.path.join(services, 'tetra_l1.c'),
                        os.path.join(services, 'tetra_tch.c'), '-o', so], check=True)
        lib = ctypes.CDLL(so)
        lib.tetra_colour.restype = ctypes.c_uint32

        def encode(message, k, a, colour):
            out = np.zeros(k, np.uint8)
            lib.tetra_block_encode(message.ctypes.data_as(ctypes.c_void_p), len(message), k, a,
                                   ctypes.c_uint32(colour), out.ctypes.data_as(ctypes.c_void_p))
            return list(out)

        colour = lib.tetra_colour(1, 1, 1)
        slots = []
        for slot in range(SLOTS):
            put(sync, 10, 2, slot % 4)  # timeslot and frame as the slot has them
            put(sync, 12, 5, 1 + slot // 4)
            bb = np.zeros(30, np.uint8)
            lib.tetra_aach_encode(ctypes.c_uint16(AACH[slot % 4]), ctypes.c_uint32(colour),
                                  bb.ctypes.data_as(ctypes.c_void_p))
            slots.append((encode(sync, 120, 11, 0), encode(cell, 216, 101, colour), list(bb), None))
        # signalling in two normal bursts: a whole slot (timeslot 1) and two half slots (timeslot 3)
        full = encode(resource(1001, SETUP, 268), 432, 103, colour)
        slots[4] = slots[4][:3] + ((NTS1, full[:216], full[216:]),)
        null = np.array(field(0, 7) + field(2, 6) + field(0, 3) + [1] + [0] * 107, np.uint8)
        slots[6] = slots[6][:3] + ((NTS2, encode(resource(1001, TX_GRANTED, 124), 216, 101, colour),
                                    encode(null, 216, 101, colour)),)
        # speech in timeslot 2, random bits as its frames: a whole slot, then one whose first half is stolen. Timeslot 4
        # is marked as traffic too but keeps its uncoded data: bad frames
        frames = np.random.default_rng(2).integers(0, 2, 2 * 137).astype(np.uint8)
        other = frames[137:]
        if speech_file:  # three frames of it, as ETSI's speech encoder writes them: the flag, then the 137 bits
            sent = np.fromfile(speech_file, '<i2').reshape(-1, 138)[:, 1:].astype(np.uint8)
            frames, other = np.concatenate((sent[len(sent) // 2], sent[len(sent) // 2 + 1])), sent[len(sent) // 2 + 2].copy()
        speech, half = np.zeros(432, np.uint8), np.zeros(216, np.uint8)
        lib.tetra_tch_encode(frames.ctypes.data_as(ctypes.c_void_p), ctypes.c_uint32(colour),
                             speech.ctypes.data_as(ctypes.c_void_p))
        lib.tetra_tch_half_encode(other.ctypes.data_as(ctypes.c_void_p), ctypes.c_uint32(colour),
                                  half.ctypes.data_as(ctypes.c_void_p))
        slots[1] = slots[1][:3] + ((NTS1, list(speech[:216]), list(speech[216:])),)
        slots[5] = slots[5][:3] + ((NTS2, encode(null, 216, 101, colour), list(half)),)
        return slots


def cycle_bits(seed, coded=None, sync_slots=1):
    rng = np.random.default_rng(seed)

    def data(n):
        return list(rng.integers(0, 2, n))

    head, tail = NTS3[10:], NTS3[:10]
    out = []
    for slot in range(SLOTS):
        sb1, block2, bb, normal = coded[slot] if coded else (None, None, None, None)
        if slot % (SLOTS // sync_slots) == 0:
            out += (head + data(2) + FCF + (sb1 or data(120)) + STS + (bb or data(30)) + (block2 or data(216)) +
                    data(2) + tail)
        else:
            training, first, second = normal or (NTS1, data(216), None)
            out += (head + data(2) + first + (bb[:14] if bb else data(14)) + training +
                    (bb[14:] if bb else data(16)) + (second or data(216)) + data(2) + tail)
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
    coded = coded_blocks(args.freq, args.speech) if args.coded else None
    x = baseband(cycle_bits(args.seed, coded, args.sync_slots), SPS)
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
    ap.add_argument('--coded', action='store_true', help='coded synchronization messages and SYSINFO')
    ap.add_argument('--sync-slots', type=int, default=1, choices=(1, 2, 4, 8))
    ap.add_argument('--speech', metavar='FILE', help='with --coded: speech frames from ETSI\'s speech encoder (scoder\'s serial file)')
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
