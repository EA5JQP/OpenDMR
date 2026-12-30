#!/usr/bin/env python3
"""FT8 transmit test, nothing flashed: the radio's SSB TX test tone ('ssb tone', docs/cli.md), its frequency changed
in RAM every 160 ms. The radio TRANSMITS on the VFO or channel shown (FM, USB of that frequency): use a dummy load or
a frequency you may use.

Needs pyserial and ft8_lib's gen_ft8: tx_test.py PORT GEN_FT8 STEP1_ADDRESS "MESSAGE"
STEP1_ADDRESS is ssb_tx.c's s.step1 in the build on the radio (0x3b384 in the 0.13.3 release)."""
import os
import re
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'tools', 'debug'))
from dm32dbg import Radio  # noqa: E402

BASE_HZ, PEAK, STEP_PER_HZ = 1000, 12, 536871


def main():
    if len(sys.argv) != 5:
        sys.exit(__doc__)
    port, gen, address, message = sys.argv[1], sys.argv[2], int(sys.argv[3], 0), sys.argv[4]
    out = subprocess.run([gen, message, os.path.join(tempfile.mkdtemp(), 'ref.wav'), str(BASE_HZ)],
                         capture_output=True, text=True, check=True).stdout
    tones = [int(c) for c in re.search(r'FSK tones:\s*([0-7]{79})', out).group(1)]
    r = Radio(port)

    def command(line):
        reply = r.cli(line, retries=1).decode(errors='replace').strip()
        if reply.startswith('error'):
            raise RuntimeError('%s: %s' % (line, reply))

    try:
        command('ptt on')
        time.sleep(0.5)
        command('ssb tone %d 0 usb %d' % (BASE_HZ, PEAK))
        if r.value_read(address, 4) != BASE_HZ * STEP_PER_HZ:
            raise RuntimeError('0x%x is not the tone\'s step in this build' % address)
        start = time.monotonic() + 0.02
        for i, tone in enumerate(tones):
            while time.monotonic() < start + i * 0.16:
                time.sleep(0.0005)
            command('mem set 0x%x 4 0x%x' % (address, round((BASE_HZ + 6.25 * tone) * STEP_PER_HZ)))
        while time.monotonic() < start + len(tones) * 0.16:
            time.sleep(0.0005)
    finally:
        try:
            r.cli('ssb off', retries=1)
        finally:
            r.cli('ptt off')


if __name__ == '__main__':
    main()
