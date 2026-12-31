#!/usr/bin/env python3
"""The integer decoder against ft8_lib's floating point one on the same simulated signals.

Needs numpy, scipy, gcc and a built ft8_lib (https://github.com/kgoba/ft8_lib, `make`): sim.py FT8_LIB_DIR
SNR is in 2500 Hz, as WSJT-X gives it."""
import os
import random
import subprocess
import sys
import tempfile
import wave

import numpy as np
from scipy.signal import hilbert, resample_poly

FS, N = 12000, 180000
C = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'c')
LIB = os.path.abspath(sys.argv[1])
TMP = tempfile.mkdtemp()
random.seed(2)
rng = np.random.default_rng(2)


def build():
    own = os.path.join(C, 'ft8_lib', 'ft8')
    subprocess.run(['gcc', '-O2', '-DHAVE_STPCPY', '-I' + os.path.join(C, 'ft8_lib'), '-I' + C,
                    os.path.join(C, 'host.c'), os.path.join(C, '..', '..', 'src', 'services', 'ft8_demod.c'), '-DFT8_HOST',
                    '-I' + os.path.join(C, '..', '..', 'src', 'services')]
                   + [os.path.join(own, f) for f in ('constants.c', 'crc.c', 'message.c', 'text.c')]
                   + ['-o', TMP + '/host'], check=True, stderr=subprocess.DEVNULL)
    fft = os.path.join(LIB, '.build', 'fft')
    subprocess.run(['gcc', '-O3', '-DHAVE_STPCPY', '-I' + LIB, os.path.join(C, 'reference.c')]
                   + [os.path.join(fft, f) for f in os.listdir(fft) if f.endswith('.o')]
                   + ['-L' + LIB, '-lft8', '-lm', '-o', TMP + '/reference'], check=True)


def make_pool():
    pool = []
    for _ in range(60):
        call = random.choice('KWGF') + str(random.randint(1, 9)) + ''.join(random.choice('ABCDEFGHJKLMN')
                                                                           for _ in range(3))
        msg = 'CQ %s %s%s%02d' % (call, random.choice('FIJKEDM'), random.choice('MNOPQ'), random.randint(10, 89))
        subprocess.run([LIB + '/gen_ft8', msg, TMP + '/g.wav', '%.1f' % random.uniform(550, 2400)],
                       capture_output=True, check=True)
        with wave.open(TMP + '/g.wav') as w:
            x = np.frombuffer(w.readframes(N), np.int16).astype(np.float64) / 32768
        pool.append((msg, hilbert(np.pad(x, (0, N - len(x))))))
    return pool


build()
POOL = make_pool()
LEVEL = np.mean(np.abs(POOL[0][1][np.abs(POOL[0][1]) > 1e-3].real) ** 2)
NOISE = np.sqrt(LEVEL * 6000 / 2500)  # a signal of amplitude 1 is then at 0 dB


def fading(spread):
    """Two equal Rayleigh paths, Gaussian Doppler spectrum (2 sigma = spread)"""
    f = np.fft.fftfreq(N, 1 / FS)
    h = np.exp(-f ** 2 / (2 * (spread / 2) ** 2)) ** 0.5

    def path():
        g = np.fft.ifft(np.fft.fft(rng.standard_normal(N) + 1j * rng.standard_normal(N)) * h)
        return g / np.sqrt(np.mean(np.abs(g) ** 2) * 2)
    return path(), path()


def signal(i, snr, spread=0, drift=0, shift=None):
    msg, z = POOL[i % len(POOL)]
    z = np.roll(z, int(rng.uniform(-0.5, 0.5) * FS) if shift is None else shift)
    if spread:
        a, b = fading(spread)
        z = a * z + b * np.roll(z, 12)  # the second path 1 ms later
    if drift:
        t = np.arange(N) / FS
        z = z * np.exp(1j * np.pi * drift / 12.6 * t * t)
    return msg, z.real * 10 ** (snr / 20)


def score(trials):
    """trials: (set of messages, audio). Percent decoded and wrong messages: reference, integer"""
    a, b = bytearray(), bytearray()
    for _, y in trials:
        y = y + rng.standard_normal(N) * NOISE
        y = (y / np.std(y) * 3000).astype(np.float32)
        a += bytes(32) + (y / 32768).astype(np.float32).tobytes()
        b += bytes(32) + np.clip(resample_poly(y, 2, 3), -32767, 32767).astype(np.int16)[:120000].tobytes()
    out = []
    for cmd, blob in (([TMP + '/reference', '200', '3000', '2', '2'], a), ([TMP + '/host'], b)):
        lines = subprocess.run(cmd, input=bytes(blob), capture_output=True, check=True).stdout.decode().split('\n')
        got = total = wrong = 0
        for (want, _), line in zip(trials, lines):
            found = set(x for x in line.split(';') if x)
            got += len(found & want)
            total += len(want)
            wrong += len(found - want)
        out.append((100 * got / total, wrong))
    return out


def show(name, trials):
    (f, fw), (i, iw) = score(trials)
    print('%-42s reference %5.1f %%   integer %5.1f %%   wrong %d/%d' % (name, f, i, fw, iw), flush=True)


def one(i, snr, **kw):
    msg, y = signal(i, snr, **kw)
    return {msg}, y


for snr in range(-21, -12):
    show('one signal %d dB' % snr, [one(t, snr) for t in range(200)])
for snr in (-10, -3, 20):
    for ms in range(0, 160, 20):
        show('%d dB, start %d ms off' % (snr, ms), [one(t, snr, shift=ms * 12) for t in range(40)])
for count in (10, 20, 30):
    trials = []
    for _ in range(30):
        y, want = np.zeros(N), set()
        for i in random.sample(range(60), count):
            msg, s = signal(i, random.uniform(-16, 0))
            y += s
            want.add(msg)
        trials.append((want, y))
    show('crowded: %d signals, -16..0 dB' % count, trials)
for snr in (-15, -10, -3):
    for name, kw in (('steady', {}), ('slow fading 0.5 Hz', {'spread': 0.5}), ('fast fading 2 Hz', {'spread': 2}),
                     ('drift 6 Hz a message', {'drift': 6}), ('drift 12 Hz a message', {'drift': 12})):
        show('%d dB, %s' % (snr, name), [one(t, snr, **kw) for t in range(100)])
