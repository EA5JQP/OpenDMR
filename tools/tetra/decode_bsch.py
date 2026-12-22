"""Reads the synchronization message (network, colour code, time) and the cell's SYSINFO out of wide_probe.py recordings.

  python3 tools/tetra/decode_bsch.py captures/*.s16 [--soft-out stream.s8]        (needs numpy and a host cc)

Demodulates with M17Forge's equalizer to soft bits and decodes with the firmware's own src/services/tetra_l1.c,
compiled for the host. --soft-out writes all the recordings' soft bits, one signed byte each.
"""
import argparse
import collections
import ctypes
import os
import subprocess
import tempfile

import numpy as np

import fit_eq

SERVICES = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'src', 'services')


class Info(ctypes.Structure):
    _fields_ = [('mcc', ctypes.c_uint16), ('mnc', ctypes.c_uint16)] + [
        (n, ctypes.c_uint8) for n in ('system_code', 'colour_code', 'timeslot', 'frame', 'multiframe', 'sharing')]


class Cell(ctypes.Structure):
    _fields_ = [('frequency', ctypes.c_uint32)] + [
        (n, ctypes.c_uint16) for n in ('main_carrier', 'location_area', 'subscriber_class', 'services')]


def decoder(directory):
    so = os.path.join(directory, 'l1.so')
    subprocess.run(['cc', '-O2', '-Wall', '-shared', '-fPIC', os.path.join(SERVICES, 'tetra_l1.c'), '-o', so],
                   check=True)
    lib = ctypes.CDLL(so)
    lib.tetra_bsch_decode.restype = lib.tetra_sysinfo_decode.restype = ctypes.c_bool
    lib.tetra_colour.restype = ctypes.c_uint32
    return lib


def pointer(a):
    return a.ctypes.data_as(ctypes.c_void_p)


def soft_bits(x, h):
    """the recording's bits, positive for a 1, at the timing whose phase steps lie closest to TETRA's four"""
    best = None
    for a in fit_eq.matrices(x):
        p = a @ h
        c = 0.0
        for _ in range(3):
            q = np.angle(np.exp(1j * (p + c)))
            c += np.clip(np.mean(fit_eq.decide(q) - q), -0.2, 0.2)
        q = np.angle(np.exp(1j * (p + c)))
        err = np.mean(np.abs(q - fit_eq.decide(q)))
        if best is None or err < best[0]:
            best = (err, q)
    q = best[1]
    # a dibit's first bit is 1 for a step backwards, its second for more than a quarter turn
    soft = np.stack((-np.sin(q), -np.cos(q)), axis=1).ravel()
    return np.clip(np.round(soft * 180), -127, 127).astype(np.int8)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('files', nargs='+')
    ap.add_argument('--soft-out')
    args = ap.parse_args()
    h = np.zeros(fit_eq.TAPS)
    h[:len(fit_eq.M17)] = fit_eq.M17 / 16384 * 1000 * 2 * np.pi / (32 * fit_eq.M17_CPK)
    stream, found, decoded, messages = [], 0, 0, collections.Counter()
    bursts, colours = [], collections.Counter()
    with tempfile.TemporaryDirectory() as directory:
        lib = decoder(directory)
        for name in args.files:
            soft = soft_bits(np.fromfile(name, '<i2').astype(float), h)
            stream.append(soft)
            hard = (soft > 0).astype(np.uint8)
            for at in range(120, len(hard) - 38 + 1, 2):
                if lib.tetra_sts_errors(pointer(hard[at:at + 38])) > 4:
                    continue
                found += 1
                # block 2: after the training sequence and the 30 broadcast bits, if the recording holds it
                if at + 68 + 216 <= len(soft):
                    bursts.append(np.ascontiguousarray(soft[at + 68:at + 68 + 216]))
                info = Info()
                block = np.ascontiguousarray(soft[at - 120:at])
                if lib.tetra_bsch_decode(pointer(block), ctypes.byref(info)):
                    decoded += 1
                    messages[(info.mcc, info.mnc, info.colour_code, info.sharing)] += 1
                    colours[lib.tetra_colour(info.mcc, info.mnc, info.colour_code)] += 1
        # every burst's second block with the cell's colour code, also where its own first block failed
        cells = collections.Counter()
        for block in bursts if colours else []:
            cell = Cell()
            if lib.tetra_sysinfo_decode(pointer(block), ctypes.c_uint32(colours.most_common(1)[0][0]),
                                        ctypes.byref(cell)):
                cells[(cell.frequency, cell.main_carrier, cell.location_area, cell.subscriber_class,
                       cell.services)] += 1
    if args.soft_out:
        np.concatenate(stream).tofile(args.soft_out)
    print('%d synchronization bursts found, %d passed the CRC' % (found, decoded))
    for (mcc, mnc, colour, sharing), n in messages.most_common():
        print('  %3d x MCC %d MNC %d colour code %d sharing %d' % (n, mcc, mnc, colour, sharing))
    print('%d second blocks, %d of them a SYSINFO that passed the CRC' % (len(bursts), sum(cells.values())))
    for (hz, carrier, area, classes, services), n in cells.most_common():
        print('  %3d x %.4f MHz (carrier %d), location area %d, subscriber classes 0x%04x, services 0x%03x' %
              (n, hz / 1e6, carrier, area, classes, services))


if __name__ == '__main__':
    main()
