"""Fits the equalizer of the 32 kHz discriminator path to TETRA recordings (wide_probe.py --save), and scores it.

  python3 tools/tetra/fit_eq.py captures/*.s16        (needs numpy)

A symbol's phase step is the sum of the equalized samples over the symbol, so it is linear in the taps: least squares.
It fits on fixed symbols only: the synchronization training sequence and the frequency correction field of each
synchronization burst, the bursts located with M17Forge's equalizer (MIT, platform/hrc7000/dmr_glue.c). Each quarter
of the recordings is scored by a fit of the other three. Fitting from no equalizer does not work: too few real bursts
are found to start from. The score favours M17Forge's, which chose the bursts.
"""
import sys

import numpy as np

SPS = 32000 / 18000
TAPS = 24
TAUS = np.arange(16) * SPS / 16
STEP = {'00': 1, '01': 3, '11': -3, '10': -1}  # EN 300 392-2 5: the phase step of a dibit, eighths of a turn
STS = '11000001100111001110100111000001100111'
FCF = '1' * 8 + '0' * 64 + '1' * 8  # EN 300 392-2 9.4.4.2: 100 symbols before the training sequence
M17 = np.array([691, -2510, 4512, -4832, 2921, 3821, -13069, 17, 3362, -3634, 3119, -1440, 297, 285, -305, 128])
M17_CPK = 600  # the level measured on our radio through those taps
STEPS_DIBIT = {v: k for k, v in STEP.items()}


def phases(bits):
    return np.array([STEP[bits[i:i + 2]] for i in range(0, len(bits), 2)]) * np.pi / 4


def matrices(x):
    """for each timing, A: symbols x taps, A @ h the phase steps"""
    cum = np.concatenate(([0.0], np.cumsum(x / 1000.0)))
    n = np.arange(len(cum))
    out = []
    for tau in TAUS:
        k = int((len(x) - TAPS - tau) / SPS) - 1
        t = TAPS + tau + SPS * np.arange(k + 1)
        out.append(np.stack([np.diff(np.interp(t - j, n, cum)) for j in range(TAPS)], axis=1))
    return out


def decide(p):
    return (np.floor(p / (np.pi / 2)) * 2 + 1) * np.pi / 4


def best_timing(mats, h):
    """the timing whose phase steps lie closest to the four that TETRA sends: (timing, bits)"""
    best = None
    for i, a in enumerate(mats):
        p = a @ h
        c = 0.0
        for _ in range(3):
            q = np.angle(np.exp(1j * (p + c)))
            c += np.clip(np.mean(decide(q) - q), -0.2, 0.2)
        q = np.angle(np.exp(1j * (p + c)))
        err = np.mean(np.abs(q - decide(q)))
        if best is None or err < best[0]:
            best = (err, i, ''.join(STEPS_DIBIT[int(v)] for v in np.round(decide(q) / (np.pi / 4))))
    return best[1], best[2]


def fixed_symbols(mats, h):
    """(A, phase steps) of every fixed symbol of a recording's synchronization bursts, or None"""
    i, bits = best_timing(mats, h)
    a, want = [], []
    for at in range(0, len(bits) - len(STS) + 1, 2):
        if sum(x != y for x, y in zip(bits[at:at + len(STS)], STS)) > 4:
            continue
        for symbol, pattern in ((at // 2, STS), (at // 2 - 100, FCF)):
            if symbol >= 0:
                y = phases(pattern)
                a.append(mats[i][symbol:symbol + len(y)])
                want.append(y)
    return (np.vstack(a), np.concatenate(want)) if a else None


def solve(rows):
    """the taps, with a carrier offset for each recording"""
    n = len(rows)
    blocks = []
    for k, (a, y) in enumerate(rows):
        off = np.zeros((len(y), n))
        off[:, k] = 1
        blocks.append(np.hstack((a, off)))
    ridge = np.diag([0.3] * TAPS + [1.0] * n)
    z = np.linalg.lstsq(np.vstack(blocks + [ridge]),
                        np.concatenate([y for _, y in rows] + [np.zeros(TAPS + n)]), rcond=None)[0]
    return z[:TAPS]


def errors(rows, h):
    """the fixed symbols decided wrong, and all of them; the carrier offset taken from the symbols themselves"""
    bad = total = 0
    for a, y in rows:
        p = a @ h
        c = np.angle(np.mean(np.exp(1j * (y - p))))
        bad += np.sum(np.abs(np.angle(np.exp(1j * (p + c - y)))) > np.pi / 4)
        total += len(y)
    return bad, total


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    m17 = np.zeros(TAPS)
    m17[:len(M17)] = M17 / 16384 * 1000 * 2 * np.pi / (32 * M17_CPK)
    rows = [fixed_symbols(matrices(np.fromfile(f, '<i2').astype(float)), m17) for f in sys.argv[1:]]
    rows = [r for r in rows if r]
    print('synchronization bursts in %d of %d recordings' % (len(rows), len(sys.argv) - 1))
    if len(rows) < 4:
        raise SystemExit('too few to fit')
    bad = total = 0
    for fold in range(4):
        h = solve([r for k, r in enumerate(rows) if k % 4 != fold])
        b, t = errors([r for k, r in enumerate(rows) if k % 4 == fold], h)
        bad, total = bad + b, total + t
    print('fixed symbols wrong: fitted (scored on recordings left out) %.1f%%, M17Forge %.1f%% of %d' %
          ((100 * bad / total,) + (100 * errors(rows, m17)[0] / total, total)))
    h = solve(rows)
    print('taps, newest sample first, Q14 of the largest:', ', '.join(map(str, np.round(h / np.abs(h).max() * 16384).astype(int))))


if __name__ == '__main__':
    main()
