/*
 * Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM
 *
 * Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
 * following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following
 *    disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the
 *    following disclaimer in the documentation and/or other materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or promote
 *    products derived from this software without specific prior written permission.
 *
 * 4. Use of this source code or binary releases for commercial purposes is strictly forbidden without the written
 *    permission of the copyright holder. This includes, without limitation, incorporation in a commercial product or
 *    incorporation into a product or project which allows commercial use.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDER AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
 * INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * Host test of src/services/tetra_mac.c:
 *   cc -O2 -Wall -I../../src/services test_mac.c ../../src/services/tetra_mac.c && ./a.out
 */
#include <stdio.h>
#include <string.h>
#include "tetra_mac.h"

static int failed;
#define CHECK(c, what) do { if (!(c)) { printf("FAIL %s\n", what); failed++; } } while (0)

static uint8_t block[268];
static int at;

static void put(uint32_t value, int n)
{
    while (n--) {
        block[at++] = (value >> n) & 1;
    }
}

// a MAC-RESOURCE to ssi around the call control message written by body(), the rest a null PDU and fill
static int pdu(uint32_t ssi, uint32_t llc_type, void (*body)(void))
{
    memset(block, 0, sizeof(block));
    at = 0;
    put(0, 7);  // MAC-RESOURCE, no fill yet, position, not encrypted, random access
    put(0, 6);  // length, set below
    put(1, 3);  // address: SSI
    put(ssi, 24);
    put(0, 3);  // no power control, slot grant, channel allocation
    put(llc_type, 4);
    put(0, llc_type == 1 ? 1 : 0); // BL-DATA: N(S)
    put(2, 3);  // CMCE
    body();
    int used = at, octets = (used + 7) / 8, end = octets * 8;

    if (end > used) {
        block[2] = 1; // fill bits
        block[used] = 1;
    }
    for (int i = 0; i < 6; i++) {
        block[7 + i] = (octets >> (5 - i)) & 1;
    }
    return end;
}

static void setup(void)
{
    put(7, 5);
    put(123, 14);
    put(0, 4 + 1 + 1 + 8 + 2 + 1 + 4);
    put(1, 1); // optional elements
    put(0, 2); // no notification indicator, no temporary address
    put(1, 1);
    put(1, 2); // calling party: SSI
    put(2001, 24);
    put(0, 1);
}

static void granted(void)
{
    put(11, 5);
    put(123, 14);
    put(0, 5);
    put(1, 1);
    put(0, 1);
    put(1, 1);
    put(1, 2);
    put(2002, 24);
    put(0, 1);
}

static void ceased(void)
{
    put(9, 5);
    put(123, 14);
    put(0, 2);
}

static void release(void)
{
    put(6, 5);
    put(123, 14);
    put(0, 6);
}

int main(void)
{
    tetra_calls c;

    memset(&c, 0, sizeof(c));
    pdu(1001, 2, setup);
    tetra_mac_block(&c, block, 268);
    CHECK(c.to == 1001 && c.from == 2001 && c.call_id == 123 && c.state == TETRA_CALL_TALKING, "D-SETUP");
    pdu(1001, 1, granted); // BL-DATA: one more bit
    tetra_mac_block(&c, block, 124);
    CHECK(c.from == 2002 && c.state == TETRA_CALL_TALKING, "D-TX GRANTED");
    pdu(1001, 2, ceased);
    tetra_mac_block(&c, block, 124);
    CHECK(c.state == TETRA_CALL_QUIET && c.from == 2002, "D-TX CEASED");
    pdu(1001, 2, release);
    tetra_mac_block(&c, block, 124);
    CHECK(c.state == TETRA_CALL_ENDED && c.cmce == 4 && c.pdus == 4, "D-RELEASE");
    // a length past the block, and every cut of a good one: nothing read past the end
    memset(&c, 0, sizeof(c));
    int n = pdu(1001, 2, setup);
    for (int cut = 0; cut < n; cut++) {
        tetra_mac_block(&c, block, cut);
    }
    CHECK(c.pdus == 0 && c.state == TETRA_CALL_NONE, "cut short");
    printf("%s\n", failed ? "failed" : "signalling: ok");
    return failed != 0;
}
