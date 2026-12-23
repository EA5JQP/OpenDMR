"""TETRA downlink layer 1 from ETSI EN 300 392-2 V3.8.1 (#669): the coding of the BSCH (SYNC PDU) and of SCH/HD /
BNCH (SYSINFO PDU), the continuous downlink bursts (synchronization and normal), pi/4-DQPSK. Clause numbers are the
standard's. Bits are lists of 0/1, b(1) first. The transmitter side of the firmware's receiver (src/services/tetra_phy.c),
for its tests: tetra_tx.py makes signals from these."""

# 9.4.4.3: the training sequences and the frequency correction field
N_TRAIN = [1, 1, 0, 1, 0, 0, 0, 0, 1, 1, 1, 0, 1, 0, 0, 1, 1, 1, 0, 1, 0, 0]  # (9.4)
P_TRAIN = [0, 1, 1, 1, 1, 0, 1, 0, 0, 1, 0, 0, 0, 0, 1, 1, 0, 1, 1, 1, 1, 0]  # (9.5)
Q_TRAIN = [1, 0, 1, 1, 0, 1, 1, 1, 0, 0, 0, 0, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1]  # (9.6)
Y_TRAIN = [1, 1, 0, 0, 0, 0, 0, 1, 1, 0, 0, 1, 1, 1, 0, 0, 1, 1, 1, 0, 1, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0, 1, 1, 0, 0,
           1, 1, 1]  # (9.11)
F_CORR = [1] * 8 + [0] * 64 + [1] * 8  # (9.1) - (9.3)

# Table 5.1: (B(2k-1), B(2k)) -> phase change, in units of pi/4
DPHI = {(1, 1): -3, (0, 1): 3, (0, 0): 1, (1, 0): -1}
BITS_OF = {v: k for k, v in DPHI.items()}


def crc16_block(bits):
    """8.2.3.3: the (K1 + 16, K1) block code: CRC-CCITT (X^16 + X^12 + X^5 + 1), preset to ones, inverted, f(15)
    first"""
    reg = 0xFFFF
    for b in bits:
        fb = ((reg >> 15) & 1) ^ b
        reg = (reg << 1) & 0xFFFF
        if fb:
            reg ^= 0x1021
    reg ^= 0xFFFF
    return bits + [(reg >> (15 - i)) & 1 for i in range(16)]


G = [(1, 1, 0, 0, 1), (1, 0, 1, 1, 1), (1, 1, 1, 0, 1), (1, 1, 0, 1, 1)]  # 8.2.3.1.1: g(i, j), j = 0 .. 4


def mother(bits):
    """8.2.3.1.1: rate 1/4, 16 states"""
    v, reg = [], [0, 0, 0, 0, 0]
    for b in bits:
        reg = [b] + reg[:4]
        for g in G:
            v.append(sum(r & c for r, c in zip(reg, g)) & 1)
    return v


def rcpc_23(bits):
    """8.2.3.1.3: rate 2/3, P = (1, 2, 5), t = 3: k = 8 ((j - 1) div 3) + P(...)"""
    v = mother(bits)
    k3 = len(bits) * 3 // 2
    out = []
    for j in range(1, k3 + 1):
        k = 8 * ((j - 1) // 3) + (1, 2, 5)[(j - 1) % 3]
        out.append(v[k - 1])
    return out


def interleave(b3, a):
    """8.2.4.1: b4(k) = b3(i), k = 1 + ((a i) mod K)"""
    K = len(b3)
    b4 = [0] * K
    for i in range(1, K + 1):
        b4[(a * i) % K] = b3[i - 1]
    return b4


def scrambling(e30, n):
    """8.2.5.2: p(k) = sum c(i) p(k - i), c: 1 + X + X^2 + X^4 + X^5 + X^7 + X^8 + X^10 + X^11 + X^12 + X^16 + X^22
    + X^23 + X^26 + X^32; p(k) = e(1 - k) for k = -29 .. 0, p(-31) = p(-30) = 1"""
    taps = [1, 2, 4, 5, 7, 8, 10, 11, 12, 16, 22, 23, 26, 32]
    hist = {}
    for k in range(-29, 1):
        hist[k] = e30[1 - k - 1]
    hist[-31] = hist[-30] = 1
    out = []
    for k in range(1, n + 1):
        v = 0
        for i in taps:
            v ^= hist[k - i]
        hist[k] = v
        out.append(v)
    return out


def ext_colour_code(mcc, mnc, cc):
    """23.2.1: e(1) .. e(30) = MCC (10), MNC (14), colour code (6)"""
    return bits_of(mcc, 10) + bits_of(mnc, 14) + bits_of(cc, 6)


def bits_of(v, n):
    return [(v >> (n - 1 - i)) & 1 for i in range(n)]


def xor(a, b):
    return [x ^ y for x, y in zip(a, b)]


def bsch_block(type1_60):
    """8.3.1.2: 60 bits -> CRC (76) + 4 tail (80) -> rate 2/3 (120) -> (120, 11) -> scrambled with e = 0"""
    b2 = crc16_block(list(type1_60)) + [0, 0, 0, 0]
    b4 = interleave(rcpc_23(b2), 11)
    return xor(b4, scrambling([0] * 30, 120))


def schhd_block(type1_124, e30):
    """8.3.1.4.1: 124 bits -> CRC (140) + 4 tail (144) -> rate 2/3 (216) -> (216, 101) -> scrambled"""
    b2 = crc16_block(list(type1_124)) + [0, 0, 0, 0]
    b4 = interleave(rcpc_23(b2), 101)
    return xor(b4, scrambling(e30, 216))


RM_ROWS = ['1001101101100000', '0010110111100000', '1111110000100000', '1110000000111100', '1001100000111010',
           '0101010000110110', '0010110000101110', '1111111111011111', '1000001100111001', '0100001010110101',
           '0010000110101101', '0001001001110011', '0000100101101011', '0000010011100111']  # (8.13), as extracted


def aach_block(type1_14, e30):
    """8.3.1.1: the shortened (30, 14) RM code, scrambled"""
    par = [0] * 16
    for i, b in enumerate(type1_14):
        if b:
            par = [p ^ int(c) for p, c in zip(par, RM_ROWS[i])]
    return xor(list(type1_14) + par, scrambling(e30, 30))


def sync_pdu(cc, tn, fn, mn, mcc, mnc, system_code=3, sharing=0, ts_reserved=0, dtx=0, f18ext=0, nb=1, load=0,
             late=1):
    """21.4.4.2 Table 21.76 + 18.4.2.1 Table 18.17: 60 bits (tn 0 .. 3 = timeslot 1 .. 4, fn 1 .. 18, mn 1 .. 60)"""
    b = bits_of(system_code, 4) + bits_of(cc, 6) + bits_of(tn, 2) + bits_of(fn, 5) + bits_of(mn, 6)
    b += bits_of(sharing, 2) + bits_of(ts_reserved, 3) + [dtx, f18ext, 0]
    b += bits_of(mcc, 10) + bits_of(mnc, 14) + bits_of(nb, 2) + bits_of(load, 2) + [late]
    assert len(b) == 60
    return b


def sysinfo_pdu(main_carrier, band, offset=0, duplex=0, reverse=0, ncsc=0, txpwr=3, rxlev=3, access=5, rdt=3,
                hyperframe=0, la=1, subscriber_class=0xFFFF, bs_service=0x000):
    """21.4.4.1 Table 21.65 (optional field: default definition for access code A, 20 bits of zeros) + 18.4.2.2:
    124 bits"""
    b = bits_of(2, 2) + bits_of(0, 2) + bits_of(main_carrier, 12) + bits_of(band, 4) + bits_of(offset, 2)
    b += bits_of(duplex, 3) + [reverse] + bits_of(ncsc, 2) + bits_of(txpwr, 3) + bits_of(rxlev, 4)
    b += bits_of(access, 4) + bits_of(rdt, 4) + [0] + bits_of(hyperframe, 16) + bits_of(2, 2) + [0] * 20
    b += bits_of(la, 14) + bits_of(subscriber_class, 16) + bits_of(bs_service, 12)
    assert len(b) == 124, len(b)
    return b


def phase_adjust(burst, at, n1, n2):
    """9.4.4.3.6: the pair at symbol `at` (bits 2 at - 1, 2 at) so that it and symbols n1 .. n2 add up to no phase"""
    s = 0
    for n in range(n1, n2 + 1):
        if n == at:
            continue
        s += DPHI[(burst[2 * n - 2], burst[2 * n - 1])]
    want = (-s) % 8
    want = want - 8 if want > 4 else want
    burst[2 * at - 2], burst[2 * at - 1] = BITS_OF[want]


def sdb(sb120, bb30, bkn2_216):
    """Table 9.9: the synchronization continuous downlink burst, 510 bits"""
    b = Q_TRAIN[10:22] + [0, 0] + F_CORR + sb120 + Y_TRAIN + bb30 + bkn2_216 + [0, 0] + Q_TRAIN[0:10]
    assert len(b) == 510
    phase_adjust(b, 7, 8, 108)
    phase_adjust(b, 250, 109, 249)
    return b


def ndb(bkn1_216, bb30, bkn2_216, train2=False):
    """Table 9.7: the normal continuous downlink burst, 510 bits (training 1: one block of 432; 2: two halves)"""
    b = Q_TRAIN[10:22] + [0, 0] + bkn1_216 + bb30[0:14] + (P_TRAIN if train2 else N_TRAIN) + bb30[14:30]
    b += bkn2_216 + [0, 0] + Q_TRAIN[0:10]
    assert len(b) == 510
    phase_adjust(b, 7, 8, 122)
    phase_adjust(b, 250, 123, 249)
    return b


def dphi_of(bits):
    """the phase changes (units of pi/4) of a burst's 255 symbols"""
    return [DPHI[(bits[2 * k], bits[2 * k + 1])] for k in range(len(bits) // 2)]
