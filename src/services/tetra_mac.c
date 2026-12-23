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
 * OpenDMR, service: TETRA signalling (tetra_mac.h). Clause and table numbers: ETSI EN 300 392-2 V3.8.1.
 */
#include <stdbool.h>
#include "tetra_mac.h"

typedef struct {
    const uint8_t *bits;
    int at, end;
    bool short_of; // a field ran past the end
} reader;

static uint32_t get(reader *r, int n)
{
    uint32_t v = 0;

    if (r->at + n > r->end) {
        r->short_of = true;
        r->at = r->end;
        return 0;
    }
    while (n--) {
        v = (v << 1) | r->bits[r->at++];
    }
    return v;
}

// The calling or transmitting party after the O and P bits of the type 2 elements before it (notification indicator,
// temporary address if the message has one): its type identifier 1 or 2 puts an SSI first
static uint32_t party(reader *r, bool temporary)
{
    if (!get(r, 1)) { // O: no optional elements
        return 0;
    }
    if (get(r, 1)) {
        get(r, 6);
    }
    if (temporary && get(r, 1)) {
        get(r, 24);
    }
    if (!get(r, 1)) {
        return 0;
    }
    uint32_t type = get(r, 2);
    uint32_t ssi = (type == 1 || type == 2) ? get(r, 24) : 0;

    return r->short_of ? 0 : ssi;
}

// Clause 14: the call control message after its protocol discriminator
static void cmce(tetra_calls *c, reader *r, uint32_t address)
{
    uint32_t type = get(r, 5);
    uint32_t id, from = 0;
    uint8_t state;

    if (r->short_of) {
        return;
    }
    c->cmce++;
    if (type == 8 || type == 15) { // D-STATUS, D-SDS-DATA
        c->data++;
        return;
    }
    id = get(r, 14);
    switch (type) {
        case 7: { // D-SETUP (table 14.15)
            get(r, 4 + 1 + 1 + 8); // time-out, hook, duplex, basic service
            uint32_t grant = get(r, 2);

            get(r, 1 + 4); // request permission, priority
            state = (grant == 0 || grant == 3) ? TETRA_CALL_TALKING : TETRA_CALL_SETUP;
            from = r->short_of ? 0 : party(r, true);
            break;
        }
        case 2: // D-CONNECT (table 14.7)
            state = TETRA_CALL_SETUP;
            break;
        case 11: { // D-TX GRANTED (table 14.18)
            uint32_t grant = get(r, 2);

            get(r, 3); // request permission, encryption control, reserved
            if (grant == 1 || grant == 2) { // not granted, queued: nothing changes
                return;
            }
            state = TETRA_CALL_TALKING;
            from = r->short_of ? 0 : party(r, false);
            break;
        }
        case 9: // D-TX CEASED
            state = TETRA_CALL_QUIET;
            break;
        case 6: // D-RELEASE
            state = TETRA_CALL_ENDED;
            break;
        default:
            return;
    }
    if (id == 0 && r->short_of) {
        return;
    }
    if (id != c->call_id || c->state == TETRA_CALL_NONE) {
        // another call: the end of one not followed says nothing
        if (state == TETRA_CALL_ENDED || state == TETRA_CALL_QUIET) {
            return;
        }
        c->to = c->from = 0;
        c->call_id = (uint16_t)id;
    }
    c->state = state;
    if (address) {
        c->to = address;
    }
    if (from) {
        c->from = from;
    }
}

// 21.2.1, table 21.1: the basic link's PDUs, then the MLE protocol discriminator (table 18.87)
static void llc(tetra_calls *c, reader *r, uint32_t address)
{
    uint32_t type = get(r, 4);
    static const uint8_t NUMBERS[4] = {2, 1, 0, 1}; // BL-ADATA, BL-DATA, BL-UDATA, BL-ACK: their N(R), N(S) bits

    if (type > 7) { // the advanced link and the rest: not read
        return;
    }
    if (type > 3) { // with a frame check sequence at the end
        r->end -= 32;
    }
    get(r, NUMBERS[type & 3]);
    if (get(r, 3) == 2 && !r->short_of) { // CMCE
        cmce(c, r, address);
    }
}

// Table 21.55. The PDUs of a block follow one another until a null PDU or the end
void tetra_mac_block(tetra_calls *c, const uint8_t *bits, int n)
{
    static const uint8_t ADDRESS_BITS[8] = {0, 24, 10, 24, 24, 34, 30, 34};
    int start = 0;

    while (n - start >= 16) {
        reader r = {bits, start, n, false};

        if (get(&r, 2) != 0) { // MAC-FRAG, MAC-END, broadcast, supplementary
            return;
        }
        uint32_t fill = get(&r, 1);

        get(&r, 1); // position of grant
        uint32_t encryption = get(&r, 2);

        get(&r, 1); // random access
        uint32_t length = get(&r, 6), type = get(&r, 3);
        uint32_t address = 0;

        if (type == 0) { // the null PDU ends the block
            return;
        }
        if (type == 2) {
            get(&r, 10); // an event label only
        } else {
            address = get(&r, 24);
            get(&r, ADDRESS_BITS[type] - 24); // its event label or usage marker
        }
        int end;

        if (length == 62 || length == 63) { // the second half slot stolen; fragmentation starts
            end = n;
            c->fragments += length == 63;
        } else if (length >= 1 && length <= 58) {
            end = start + (int)length * 8; // Y2 = Z2 = 1 octet (table 21.98)
        } else {
            return;
        }
        if (r.short_of || end > n || end < r.at) {
            return;
        }
        r.end = end;
        c->pdus++;
        if (encryption) {
            c->encrypted++;
        } else {
            if (get(&r, 1)) {
                get(&r, 4); // power control
            }
            if (get(&r, 1)) {
                get(&r, 8); // basic slot granting
            }
            if (get(&r, 1)) { // channel allocation (table 21.87)
                get(&r, 2 + 4);
                uint32_t direction = get(&r, 2);

                get(&r, 1 + 1 + 12);
                if (get(&r, 1)) {
                    get(&r, 4 + 2 + 3 + 1); // extended carrier numbering
                }
                if (get(&r, 2) == 0) {
                    get(&r, 2); // the frame 18 monitoring pattern
                }
                if (direction == 0) { // augmented: not on this modulation
                    r.short_of = true;
                }
            }
            if (fill) { // fill bits: a 1 and zeros at the end
                while (r.end > r.at && !bits[r.end - 1]) {
                    r.end--;
                }
                if (r.end > r.at) {
                    r.end--;
                }
            }
            if (!r.short_of && r.end > r.at) {
                llc(c, &r, address);
            }
        }
        start = end;
    }
}
