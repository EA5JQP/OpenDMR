"""TETRA step 1 (issue #669): the FM receive recording at 32 kHz on the DM-32, timed and captured.

  python3 tools/tetra/wide_probe.py --port /dev/ttyUSB0 [--save wide.s16]

The radio: the firmware in src/build (--elf; for a release build, without its ELF, give --image, --free and
--spi-write), on a DMR channel or VFO, idle: on an FM one the received audio does not demodulate. Nothing is
transmitted. It measures the recording's rate, sets the audio clock divider (modem 0x1100001C b26:16) to four times as
fast, the FD6818 to the digital receive set-up with its widest filters and the audio switch to the modem, measures
again, captures --halves of 8 ms and puts every register back. A power cycle restores them too.

The register values are M17Forge's (docs/spec/modem-hrc7000.md 10.5).
"""
import argparse
import os
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'debug'))
import dm32dbg  # noqa: E402

AUDIO_DIV = 0x1100001C
DIV_MASK = 0x7FF << 16
DIV_NORMAL = 0x600 << 16
DIV_WIDE = 0x180 << 16
UPDATE_AREA = 0x44400
GPIOB_DR = 0x14100000
AUDIO_SW = 1 << 15  # GPIO 0x2F: high on an FM channel, the FD6818's audio to the speaker and not to the modem
FLASH_BASE = 0x0300C000
HALF_BYTES = 512
# The FD6818 during the capture: the firmware's DMR receive set-up (drivers/trx_fd6818.c: 0x50 = 0xBB20 gives the modem
# the raw baseband, 0x2B and 0x7E no audio filters), with M17Forge's widest filters (0x43) and 0x47. FM's words give
# processed audio that doesn't demodulate
WIDE = {0x50: 0xBB20, 0x48: 0xBBBF, 0x7E: 0x303F, 0x2B: 0x0700, 0x43: 0x4048 | 0x7E20, 0x47: 0x6140}


def build(cross, address, directory):
    """wide_probe.c linked at address: the bytes to upload"""
    elf = os.path.join(directory, 'probe.elf')
    script = os.path.join(directory, 'probe.ld')
    with open(script, 'w') as f:
        f.write('SECTIONS { . = 0x%x; .all : { *(.entry) *(.text*) *(.rodata*) *(.data*) *(.bss*) } }\n' % address)
    subprocess.run([cross + 'gcc', '-mcpu=ck803s', '-O2', '-ffreestanding', '-nostdlib', '-Wall', '-Wl,-e,wide_probe',
                    '-T', script, os.path.join(HERE, 'wide_probe.c'), '-o', elf], check=True)
    binary = elf + '.bin'
    subprocess.run([cross + 'objcopy', '-O', 'binary', elf, binary], check=True)
    with open(binary, 'rb') as f:
        return f.read()


def half_ms(radio, probe):
    """the time of one half: two runs 32 halves apart, so the cable's round trip cancels"""
    times = []
    for halves in (4, 36):
        start = time.monotonic()
        seen = radio.call(probe, [0, halves])
        times.append(time.monotonic() - start)
        if seen != halves:
            raise SystemExit('the recording is not running (%d of %d halves): is the radio in FM?' % (seen, halves))
    return (times[1] - times[0]) * 1000 / 32


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--port', default='/dev/ttyUSB0')
    ap.add_argument('--elf', default=dm32dbg.ELF, help='the flashed firmware')
    ap.add_argument('--cross', default=os.path.expanduser('~/csky-gnu/bin/csky-elfabiv2-'))
    ap.add_argument('--image', help='the flashed .bin, when there is no ELF for it')
    ap.add_argument('--free', type=lambda x: int(x, 0), help='with --image: free RAM, up to 0x44400')
    ap.add_argument('--spi-write', type=lambda x: int(x, 0), help="with --image: trx_spi_write()'s address")
    ap.add_argument('--halves', type=int, default=4,
                    help='halves of 8 ms to capture, as many as the free RAM holds (18 with release 0.12.9)')
    ap.add_argument('--save', help='the captured samples, signed 16 bit little endian')
    args = ap.parse_args()

    dm32dbg.NM = args.cross + 'nm'
    radio = dm32dbg.Radio(args.port)
    if args.image and (args.free is None or args.spi_write is None):
        ap.error('--image needs --free and --spi-write')

    # The image must be the flashed one: the free RAM and the function called depend on it
    with open(args.image or os.path.splitext(args.elf)[0] + '.bin', 'rb') as f:
        image = f.read()
    for at in (0, len(image) // 2, len(image) - 256):
        if radio.mem_read(FLASH_BASE + at, 256) != image[at:at + 256]:
            raise SystemExit('the radio does not run this image: flash it, or give --elf or --image')

    if args.image:
        free, spi_write = (args.free + 15) & ~15, args.spi_write
    else:
        sym = dm32dbg.Symbols(args.elf)
        free = (sym.resolve('g_top_irqstack') + 15) & ~15
        spi_write = sym.resolve('trx_spi_write')
    with tempfile.TemporaryDirectory() as directory:
        code = build(args.cross, free, directory)
    samples_at = (free + len(code) + 15) & ~15
    room = (UPDATE_AREA - samples_at) // HALF_BYTES
    if not 0 < args.halves <= room:
        raise SystemExit('--halves must be 1 to %d with the free RAM of this image' % room)
    radio.mem_write_bytes(free, code)

    div = radio.value_read(AUDIO_DIV, 4)
    print('0x1100001C = %08x, b26:16 = %03x' % (div, (div & DIV_MASK) >> 16))
    if (div & DIV_MASK) != DIV_NORMAL:
        raise SystemExit('not the 8 kHz divider (0x600): nothing written')
    print('as it is: a half every %.1f ms (8 kHz: 32 ms)' % half_ms(radio, free))

    def fd_line(values):
        return ', '.join('0x%02x = %04x' % v for v in values.items())

    saved = {reg: radio.fd_read(reg) for reg in WIDE}
    print('FD6818', fd_line(saved))
    switch = radio.value_read(GPIOB_DR, 4) & AUDIO_SW
    try:
        radio.bits(GPIOB_DR, 4, AUDIO_SW, 0)
        radio.value_write(AUDIO_DIV, 4, (div & ~DIV_MASK) | DIV_WIDE)
        for reg, value in WIDE.items():
            radio.call(spi_write, [reg, value])
        print('wide: a half every %.1f ms (32 kHz: 8 ms)' % half_ms(radio, free))
        if radio.call(free, [samples_at, args.halves]) != args.halves:
            raise SystemExit('the capture stopped early')
        raw = radio.mem_read(samples_at, args.halves * HALF_BYTES)
    finally:
        radio.value_write(AUDIO_DIV, 4, div)
        for reg, value in saved.items():
            radio.call(spi_write, [reg, value])
        radio.bits(GPIOB_DR, 4, AUDIO_SW, switch)
        print('restored: 0x1100001C = %08x, %s' %
              (radio.value_read(AUDIO_DIV, 4), fd_line({reg: radio.fd_read(reg) for reg in WIDE})))

    s = [int.from_bytes(raw[i:i + 2], 'big', signed=True) for i in range(0, len(raw), 2)]
    mean = sum(s) / len(s)
    rms = (sum((x - mean) ** 2 for x in s) / len(s)) ** 0.5
    # A real 32 kHz stream: neighbours differ and are correlated; samples repeated or zeroed show here
    repeats = sum(a == b for a, b in zip(s, s[1:]))
    print('%d samples: mean %.0f, rms %.0f, peak %d, zeros %d, equal neighbours %d' %
          (len(s), mean, rms, max(map(abs, s)), s.count(0), repeats))
    if args.save:
        with open(args.save, 'wb') as f:
            f.write(b''.join(x.to_bytes(2, 'little', signed=True) for x in s))


if __name__ == '__main__':
    main()
