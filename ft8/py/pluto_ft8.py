#!/usr/bin/env python3
"""FT8 slots from a PlutoSDR to a DM-32 running the FT8 receiver, on UTC slot boundaries (the computer's clock), and
what the radio decoded of each, over the programming cable. TRANSMITS with the Pluto.

pluto_ft8.py GEN_FT8 [--freq 432.174e6] [--atten -60] [--slots 8] [--no-gps] [--sync] [--port /dev/ttyUSB0] [--dry OUT.raw]

The radio on its channel or VFO screen or anywhere in the menus: the script opens Tools > FT8.

GEN_FT8: ft8_lib's gen_ft8. --freq: the dial (USB). --atten: the Pluto's output, dB (0 the most). --dry: no radio,
no Pluto: one slot as the receiver should hear it, 16 bit 8 kHz, for ft8/c/host.c."""
import argparse
import os
import subprocess
import sys
import tempfile
import time
import wave

import numpy as np
from scipy.signal import hilbert, resample_poly

RATE = 576000       # the Pluto's, 48 x gen_ft8's 12 kHz
OFFSET = 100000     # the signal this far above the Pluto's oscillator: its leak out of the radio's passband
SENT = 162000       # 13.5 s at 12 kHz: the rest of the slot silent

ap = argparse.ArgumentParser()
ap.add_argument('gen')
ap.add_argument('--freq', type=float, default=432.174e6)
ap.add_argument('--atten', type=float, default=-60)
ap.add_argument('--slots', type=int, default=8)
ap.add_argument('--port', default='/dev/ttyUSB0')
ap.add_argument('--uri', default='usb:')
ap.add_argument('--dry')
ap.add_argument('--sync', action='store_true')  # the radio's slots from this computer's clock ("ft8 sync")
ap.add_argument('--no-gps', action='store_true')  # the radio finds the slots from the decodes alone
a = ap.parse_args()


def slot(n):
    """The n-th message and its 15 s at RATE, complex, the transmission from 0.5 s on"""
    msg = 'CQ K%dABC FN%02d' % (n % 10, n % 100)
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run([a.gen, msg, tmp + '/g.wav', '%d' % (1000 + 150 * (n % 8))], capture_output=True, check=True)
        with wave.open(tmp + '/g.wav') as w:
            x = np.frombuffer(w.readframes(w.getnframes()), np.int16).astype(float) / 32768
    used = np.nonzero(np.abs(x) > 1e-3)[0]  # gen_ft8 centres it in 15 s: moved to 0.5 s
    x = x[used[0]:used[-1] + 1]
    y = np.zeros(SENT)
    y[6000:6000 + len(x)] = x
    return msg, iq(hilbert(y).astype(np.complex64))


def iq(low):
    """The analytic signal at 12 kHz up to RATE, OFFSET above, in pieces of half a second (all at once: over 1 GB)"""
    up, part, edge = RATE // 12000, 6000, 120
    padded = np.pad(low, (edge, edge))
    out = np.empty(len(low) * up, np.complex64)
    for i in range(0, len(low), part):
        piece = resample_poly(padded[i:i + part + 2 * edge], up, 1)[edge * up:(edge + part) * up]
        n = np.arange(i * up, i * up + len(piece))
        out[i * up:i * up + len(piece)] = piece * np.exp(2j * np.pi * (OFFSET * n % RATE) / RATE)
    out *= 0.9 / np.max(np.abs(out))
    return out


if a.dry:
    msg, z = slot(0)
    z *= np.exp(-2j * np.pi * (OFFSET * np.arange(len(z)) % RATE) / RATE).astype(np.complex64)
    y = np.pad(resample_poly(z.real, 1, RATE // 8000), (0, 15 * 8000))[:15 * 8000]
    np.clip(y * 8000, -32767, 32767).astype('<i2').tofile(a.dry)
    print(msg)
    sys.exit()

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'tools', 'debug'))
import adi  # noqa: E402
from radio import Radio  # noqa: E402

radio = Radio(a.port)
sdr = adi.Pluto(a.uri)
sdr.tx_hardwaregain_chan0 = a.atten  # first: never louder than asked, on any frequency
sdr.sample_rate = RATE
sdr.tx_rf_bandwidth = 400000
sdr.tx_lo = int(a.freq - OFFSET)
sdr.tx_cyclic_buffer = False

radio.command('ft8 gps %s' % ('off' if a.no_gps else 'on'))
# the FT8 page, on the frequency asked for (typed, if it is not on it)
radio.home()
radio.main_menu('Tools', 'FT8')
dial = round(a.freq / 10)
if radio.state('channel')['on_rx'] != str(dial):
    radio.keys(*'%06d' % round(a.freq / 1e3))
    radio.key('green')
    time.sleep(3)
assert radio.state('channel')['on_rx'] == str(dial), 'the radio is not on %d' % dial
time.sleep(3)


def ft8_state():
    return dict(line.split('=', 1) for line in radio.request('state ft8').split('\n') if '=' in line)


if a.sync:
    time.sleep(15 - time.time() % 15)
    radio.command('ft8 sync')
CHUNK = RATE // 2
sdr.tx_buffer_size = CHUNK
try:
    for slot_n in range(a.slots):
        msg, z = slot(slot_n)
        time.sleep(15 - time.time() % 15)  # the slot's start: the buffers queue behind it
        print(time.strftime('%H:%M:%S'), 'sent', msg, flush=True)
        for i in range(0, len(z), CHUNK):
            sdr.tx(z[i:i + CHUNK] * 2 ** 14)
        time.sleep((17 - time.time() % 15) % 15)  # 2 s into the next slot: this one decoded
        v = ft8_state()
        heard = [v[k] for k in sorted(v) if k.startswith('ft8_') and k[4].isdigit()]
        print('         radio: ft8=%s time=%s ssb=%s %s' % (v['ft8'], v['ft8_time'], v['ft8_ssb'], heard), flush=True)
finally:
    radio.command('ft8 gps on')
    sdr.tx_destroy_buffer()
    sdr.tx_hardwaregain_chan0 = -89.75
