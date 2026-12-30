#!/usr/bin/env python3
"""The decoder timed on a DM-32 over the programming cable, nothing flashed: built to run from free RAM, written
there, and called with 'call' (docs/cli.md) on recordings (16 bit mono 12 kHz WAV).

Needs pyserial, numpy, scipy and csky-elfabiv2-gcc on the PATH: run_on_radio.py PORT FILE.wav ...
The radio is put in FM (the loaded block overlaps the SSB receiver's memory) and restarted at the end. Power it off
and on before transmitting: 'ssb tone' failed after this script (README.md). A fault in the
loaded code restarts the radio. The addresses are those of 0.13.x's RAM layout: check opendmr.map for another build."""
import os
import statistics
import subprocess
import sys
import tempfile
import time
import wave

import numpy as np
from scipy.signal import resample_poly

HERE = os.path.dirname(os.path.abspath(__file__))
C = os.path.join(HERE, '..', 'c')
sys.path.insert(0, os.path.join(HERE, '..', '..', 'tools', 'debug'))
from dm32dbg import Radio  # noqa: E402

LOAD, AUDIO = 0x44400, 0x53800


def build():
    tmp = tempfile.mkdtemp()
    lib = os.path.join(C, 'ft8_lib')
    sources = [os.path.join(C, f) for f in ('radio/entry.c', 'ft8fx.c', 'radio/onstack.S')]
    sources += [os.path.join(lib, 'ft8', f) for f in ('constants.c', 'crc.c', 'message.c', 'text.c')]
    flags = ['csky-elfabiv2-gcc', '-mcpu=ck803s', '-O2', '-ffunction-sections', '-fdata-sections', '-DHAVE_STPCPY',
             '-I' + lib, '-I' + C]
    objects = []
    for s in sources:
        objects.append(os.path.join(tmp, os.path.splitext(os.path.basename(s))[0] + '.o'))
        subprocess.run(flags + ['-c', s, '-o', objects[-1]], check=True, stderr=subprocess.DEVNULL)
    subprocess.run(['csky-elfabiv2-gcc', '-mcpu=ck803s', '-nostartfiles', '-Wl,--gc-sections', '-T',
                    os.path.join(C, 'radio', 'blob.ld')] + sorted(objects, key=os.path.basename) + ['-o', tmp + '/blob.elf'],
                   check=True, stderr=subprocess.DEVNULL)
    subprocess.run(['csky-elfabiv2-objcopy', '-O', 'binary', '-j', '.text', tmp + '/blob.elf', tmp + '/blob.bin'],
                   check=True)
    with open(tmp + '/blob.bin', 'rb') as f:
        return f.read()


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    blob = build()
    r = Radio(sys.argv[1])
    r.cli('set mode=FM sql=15')
    time.sleep(1)

    def call(op, p=0, n=0):
        """The block's entry(op, p, n): its result and the seconds it took"""
        t = time.monotonic()
        reply = r.cli('call 0x%x %d 0x%x %d' % (LOAD, op, p, n), timeout=60, retries=1).decode()
        if 'r0=' not in reply:
            raise RuntimeError(reply)
        return int(reply.split('r0=')[1].split()[0], 16), time.monotonic() - t

    try:
        r.mem_write_bytes(LOAD, blob)
        if r.mem_read(LOAD, len(blob)) != blob:
            sys.exit('the code did not arrive')
        overhead = statistics.median(call(9)[1] for _ in range(10))
        for name in sys.argv[2:]:
            with wave.open(name) as w:
                x = np.frombuffer(w.readframes(w.getnframes()), np.int16).astype(float)
            y = np.clip(resample_poly(x, 2, 3), -32767, 32767).astype('<i2')[:120000]
            y = np.pad(y, (0, 120000 - len(y)))
            text, _ = call(0)
            for i in range(0, len(y), 4096):
                chunk = y[i:i + 4096]
                r.mem_write_bytes(AUDIO, chunk.tobytes())
                call(1, AUDIO, len(chunk))
            count, seconds = call(2)
            found = [r.mem_read(text + 36 * i, 36).split(b'\0')[0].decode(errors='replace') for i in range(count)]
            print('%s: decode %.2f s, stack %d B: %s' % (name, seconds - overhead, call(4)[0], found))
        call(0)
        r.mem_write_bytes(AUDIO, y[20000:21280].tobytes())
        print('audio processing of 93 blocks (14.9 s): %.3f s' % (call(3, AUDIO, 93)[1] - overhead))
    finally:
        r.reboot()


if __name__ == '__main__':
    main()
