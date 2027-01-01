#!/usr/bin/env python3
"""FT8 transmit test over the programming cable, for measuring the radio's emissions. THE RADIO TRANSMITS, on the VFO
or channel shown, which must be FM: use a dummy load, or an attenuator rated for the power into the analyser.

tx_radio.py [--port /dev/ttyUSB0] [--peak 12] tone SECONDS      a steady carrier 1500 Hz above the dial
tx_radio.py [--port /dev/ttyUSB0] [--peak 12] ft8 N [MESSAGE]   N FT8 messages, each at a UTC slot's start

--peak: the envelope's peak, % of the PA curve's top (50: about power 1 on 144). Keep 25 or more on 144: at 12 one
DM-32's PA emitted spurs near 62, 82 and 206 MHz, -10 to -20 dB. Ctrl-C releases the PTT."""
import argparse
import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'tools', 'debug'))
from radio import Radio  # noqa: E402

ap = argparse.ArgumentParser()
ap.add_argument('what', choices=['tone', 'ft8'])
ap.add_argument('n', type=int)
ap.add_argument('message', nargs='?', default='CQ TEST')
ap.add_argument('--port', default='/dev/ttyUSB0')
ap.add_argument('--peak', type=int, default=50)
a = ap.parse_args()

r = Radio(a.port)
s = r.state('channel')
if not s['on_mode'].startswith('FM'):
    sys.exit('the radio must be on an FM VFO or channel: it is on %s' % s['on_mode'])
dial = int(s['on_rx']) / 1e5


def key(command, seconds):
    try:
        r.command('ft8 key')  # no FM carrier on the dial before the signal, or after it
        r.command('ptt on')
        time.sleep(0.3)
        r.command(command)
        print(time.strftime('%H:%M:%S'), 'transmitting:', command, flush=True)
        time.sleep(seconds)
    finally:
        try:
            r.request('ssb off')
        finally:
            r.command('ptt off')
    time.sleep(0.3)
    print(time.strftime('%H:%M:%S'), 'PTT released; transmitting =', r.state('radio')['transmitting'], flush=True)


print('dial %.4f MHz: the signal at %.4f MHz, peak %d %%' % (dial, dial + 0.0015, a.peak))
if a.what == 'tone':
    key('ssb tone 1500 0 usb %d' % a.peak, a.n)
else:
    for _ in range(a.n):
        time.sleep((0.2 - time.time()) % 15)  # the signal starts 0.5 s into the slot, as FT8 does
        key('ft8 tx %d %s' % (a.peak, a.message), 12.9)
