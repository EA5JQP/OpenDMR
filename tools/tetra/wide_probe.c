/*
 * The on-radio half of wide_probe.py: linked at a free RAM address, uploaded and called over the cable. Follows the
 * modem's FM receive recording (RX RAM 0x160004E0, two halves of 256 samples) by FM_ADDR_SW, too fast for the cable
 * at 32 kHz.
 */
#include <stdint.h>

#define FM_ADDR_SW (*(volatile uint32_t *)0x1100056C) // 1: the first half is whole, 2: the second
#define FM_REC     ((const volatile uint8_t *)0x160004E0)
#define HALF_BYTES 512
#define SPINS      3000000u // no change for this long: the recording isn't running

// Waits for halves + 1 changes of half (the first only aligns); with dst, copies each half after the first change.
// Returns the changes seen after the first. Byte reads: the modem RAM is byte wide
__attribute__((section(".entry"))) uint32_t wide_probe(uint8_t *dst, uint32_t halves)
{
    uint32_t last = FM_ADDR_SW & 3;
    uint32_t seen = 0;

    for (uint32_t i = 0; i <= halves; i++) {
        uint32_t now, spins = 0;
        do {
            now = FM_ADDR_SW & 3;
            if (++spins > SPINS) {
                return seen;
            }
        } while ((now == last) || (now == 0) || (now == 3));
        last = now;
        if (i == 0) {
            continue;
        }
        seen++;
        if (dst) {
            const volatile uint8_t *src = FM_REC + (now - 1) * HALF_BYTES;
            for (int b = 0; b < HALF_BYTES; b++) {
                *dst++ = src[b];
            }
        }
    }
    return seen;
}
