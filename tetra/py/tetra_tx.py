"""A TETRA continuous downlink (#669) from tetra_l1.py: frames 1 .. 18 of 4 timeslots, a synchronization burst
(SYNC on the BSCH, SYSINFO on the BNCH) in frame 18 on timeslot 4 - ((MN + 1) mod 4) (9.5.2), normal bursts with
random SCH/F-like blocks elsewhere; pi/4-DQPSK, root raised cosine 0.35, 18000 symbols/s.

  py tetra/py/tetra_tx.py iq OUT.iq SECONDS [--shift HZ --fix HZ --amp A]   (HackRF: 2 MS/s int8)
  py tetra/py/tetra_tx.py disc OUT.raw SECONDS [--snr DB]                    (an FM discriminator model at 38.4 kHz,
                                                                               int16 as the radio's recording)
The cell: MCC 302 (Canada), MNC 1, colour code 5, LA 1234, main carrier 1940 in band 4 (448.5 MHz)."""
import argparse
import random
import sys
from pathlib import Path

import numpy as np
from scipy import signal

sys.path.insert(0, str(Path(__file__).resolve().parent))
import tetra_l1 as L  # noqa: E402

SYM_RATE = 18000
MCC, MNC, CC, LA = 302, 1, 5, 1234
MAIN_CARRIER, BAND = 1940, 4


def rrc(alpha, sps, span):
    t = np.arange(-span * sps, span * sps + 1) / sps
    h = np.zeros_like(t)
    for i, x in enumerate(t):
        if abs(x) < 1e-9:
            h[i] = 1 - alpha + 4 * alpha / np.pi
        elif abs(abs(x) - 1 / (4 * alpha)) < 1e-9:
            h[i] = alpha / np.sqrt(2) * ((1 + 2 / np.pi) * np.sin(np.pi / (4 * alpha)) +
                                         (1 - 2 / np.pi) * np.cos(np.pi / (4 * alpha)))
        else:
            h[i] = (np.sin(np.pi * x * (1 - alpha)) + 4 * alpha * x * np.cos(np.pi * x * (1 + alpha))) / \
                   (np.pi * x * (1 - (4 * alpha * x) ** 2))
    return h / np.sqrt(np.sum(h ** 2))


def bursts(seconds, seed=1):
    """the bursts' bits in order, and a log (tn, fn, mn, kind)"""
    rnd = random.Random(seed)
    e30 = L.ext_colour_code(MCC, MNC, CC)
    n = int(seconds * SYM_RATE / 255) + 1
    out, log = [], []
    fn, mn, tn = 1, 1, 0
    sysinfo = L.schhd_block(L.sysinfo_pdu(MAIN_CARRIER, BAND, la=LA), e30)
    for _ in range(n):
        aach = L.aach_block([rnd.randint(0, 1) for _ in range(14)], e30)
        if fn == 18 and tn == (3 - (mn + 1) % 4):
            sb = L.bsch_block(L.sync_pdu(CC, tn, fn, mn, MCC, MNC))
            out.append(L.sdb(sb, aach, sysinfo))
            log.append((tn, fn, mn, 'SDB'))
        else:
            blk1 = [rnd.randint(0, 1) for _ in range(216)]
            blk2 = [rnd.randint(0, 1) for _ in range(216)]
            out.append(L.ndb(blk1, aach, blk2))
            log.append((tn, fn, mn, 'NDB'))
        tn += 1
        if tn == 4:
            tn = 0
            fn += 1
            if fn > 18:
                fn = 1
                mn = mn % 60 + 1
    return out, log


def baseband(bits_list, fs):
    """complex baseband at fs (a multiple of 18 kHz), unit power"""
    sps = fs // SYM_RATE
    ph = 0
    syms = []
    for b in bits_list:
        for d in L.dphi_of(b):
            ph = (ph + d) % 8
            syms.append(np.exp(1j * np.pi / 4 * ph))
    up = np.zeros(len(syms) * sps, complex)
    up[::sps] = syms
    return np.convolve(up, rrc(0.35, sps, 8), 'same')


def disc(z, fs, snr_db, rng):
    """the radio's recording, modelled: noise, an IF filter (+-13 kHz), the discriminator (Hz), its audio response as
    measured at 38.4 kHz with #669's FD6818 settings (-6 dB at 8 kHz, -10.5 at 10, -20 at 12, -29 at 13), 38.4 kHz,
    1.49 units a Hz (a 1.5 kHz tone measured 2238)"""
    p = np.mean(abs(z) ** 2)
    if snr_db is not None:
        n0 = p / 10 ** (snr_db / 10) * (fs / 25000)  # the SNR in 25 kHz
        z = z + rng.normal(scale=np.sqrt(n0 / 2), size=len(z)) + 1j * rng.normal(scale=np.sqrt(n0 / 2), size=len(z))
    b, a = signal.butter(6, 13000, fs=fs)
    z = signal.lfilter(b, a, z)
    f = np.angle(z[1:] * np.conj(z[:-1])) * fs / (2 * np.pi)
    pts = [(0, 0), (1000, 0), (4000, -1.5), (7000, -4.4), (8000, -6), (10000, -10.5), (12000, -20), (13000, -29),
           (16000, -45), (fs / 2, -60)]
    h = signal.firwin2(255, [q[0] for q in pts], [10 ** (q[1] / 20) for q in pts], fs=fs)
    f = np.convolve(f, h, 'same')
    y = f[:: fs // 38400] * 1.49
    return np.clip(np.round(y), -32768, 32767).astype('<i2')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('kind', choices=['iq', 'disc'])
    ap.add_argument('out')
    ap.add_argument('seconds', type=float)
    ap.add_argument('--shift', type=float, default=100000)
    ap.add_argument('--fix', type=float, default=0)
    ap.add_argument('--amp', type=float, default=100)
    ap.add_argument('--snr', type=float, default=None)
    ap.add_argument('--seed', type=int, default=1)
    a = ap.parse_args()
    bl, log = bursts(a.seconds, a.seed)
    if a.kind == 'disc':
        fs = 1152000  # 64 x 18 kHz, 30 x 38.4 kHz
        z = baseband(bl, fs)
        disc(z, fs, a.snr, np.random.default_rng(a.seed)).tofile(a.out)
    else:
        fs = 144000
        z = baseband(bl, fs)
        z = signal.resample_poly(z, 125, 9)  # 2 MS/s
        n = np.arange(len(z))
        z = z * np.exp(2j * np.pi * (a.shift + a.fix) * n / 2e6)
        z = z / np.max(abs(z)) * a.amp
        iq = np.empty(2 * len(z), np.int8)
        iq[0::2] = np.round(z.real)
        iq[1::2] = np.round(z.imag)
        iq.tofile(a.out)
    print('%d bursts, %d synchronization bursts' % (len(bl), sum(1 for q in log if q[3] == 'SDB')))


if __name__ == '__main__':
    main()
