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
 * OpenDMR, service: FT8's slots (ft8_slot.h, #716).
 */

#include "ft8_slot.h"

#define SLOT_MS      15000
#define SLOT_SAMPLES (SLOT_MS * 8) // at 8 kHz
#define BLOCK        1280          // samples a block of the waterfall

// The search: places STEP_MS apart, less than the 4.5 s of DT the decoder finds signals in; 2 slots a place or more,
// as a station sends in every other one. Without a clock the 5 places in turn (10 slots, 2.5 min). With a time that
// may be wrong it is more likely right on a quiet band: its place is gone back to between every two others
// (AROUND), 4 slots there
#define STEP_MS       3000
#define MISSES_NONE   2  // slots without a decode before moving: nothing says where the slots are
#define MISSES_TOLD   4  // a time that may be wrong, or a key's
#define MISSES_LOCKED 20 // they were right: the band may only be quiet

#define TRIM_MS 300 // a median DT beyond this is taken whole, less than it by quarters
#define DTS     16  // messages the median is of

#define PLACES 8
static const int16_t AROUND[PLACES] = {0, STEP_MS, 0, -STEP_MS, 0, 2 * STEP_MS, 0, -2 * STEP_MS};

static ft8_slot_info_t state;
static int64_t synced_at; // the sample of the key's slot start (before 0 after a resume)
static bool synced;
static int misses;
static int anchor_ms;      // the trim the search is around: 0, or what last decoded
static int place;          // in AROUND
static uint16_t phase;     // changes with each move of the slots: a decode of the old ones says nothing of the new
static int64_t last_start; // the sample the slot taken last started at
static ft8_slot_t next;    // that slot, waiting for its blocks
static bool pending;

static void moved(void)
{
    phase++;
    misses = 0;
}

// the slots from somewhere else altogether
static void restart(ft8_time_t time)
{
    state.time = time;
    state.locked = false;
    state.trim_ms = 0;
    anchor_ms = 0;
    place = 0;
    last_start = INT64_MIN / 2;
    pending = false;
    moved();
}

void ft8_slot_reset(void)
{
    synced = false;
    synced_at = 0;
    restart(FT8_TIME_NONE);
}

void ft8_slot_sync(uint64_t fed)
{
    synced = true;
    synced_at = (int64_t)fed;
    restart(FT8_TIME_SYNC);
}

void ft8_slot_resume(uint64_t gone)
{
    synced_at = (synced_at - (int64_t)gone) % SLOT_SAMPLES;
    last_start = INT64_MIN / 2;
    pending = false;
    moved();
}

bool ft8_slot_next(uint64_t fed, uint32_t blocks, ft8_time_t gps, uint64_t utc_ms, ft8_slot_t *slot)
{
    ft8_time_t time = synced ? FT8_TIME_SYNC : gps;

    // a time that may be wrong does not undo slots that decode
    if ((time == FT8_TIME_GPS_NOFIX) && (state.time == FT8_TIME_NONE) && state.locked) {
        time = FT8_TIME_NONE;
    }
    if (time != state.time) {
        restart(time);
    }

    bool clock = (time == FT8_TIME_GPS) || (time == FT8_TIME_GPS_NOFIX);
    int64_t into = clock ? (int64_t)(utc_ms % SLOT_MS) * 8 : ((int64_t)fed - synced_at) % SLOT_SAMPLES;

    into = (into - (int64_t)state.trim_ms * 8) % SLOT_SAMPLES;
    if (into < 0) {
        into += SLOT_SAMPLES;
    }
    int64_t start = (int64_t)fed - into; // of the slot now on

    // the next slot: half a slot past the last at least (the GPS's time moves a few ms at each fix)
    if (start > (last_start + (SLOT_SAMPLES / 2))) {
        last_start = start;
        if (start >= 0) { // one begun before the receiver: left out
            next.first = (uint32_t)((start + (BLOCK / 2)) / BLOCK);
            next.offset_ms = (int16_t)(((int64_t)next.first * BLOCK - start) / 8);
            next.phase = phase;
            pending = true;
        }
    }
    if (!pending || (blocks < (next.first + FT8_SLOT_BLOCKS))) {
        return false;
    }
    pending = false;
    *slot = next;
    return true;
}

static int median_dt(const ft8_message_t *messages, int n)
{
    int dt[DTS];

    if (n > DTS) {
        n = DTS; // the strongest
    }
    for (int i = 0; i < n; i++) {
        int v = messages[i].dt_ms, j = i;

        for (; (j > 0) && (dt[j - 1] > v); j--) {
            dt[j] = dt[j - 1];
        }
        dt[j] = v;
    }
    return (dt[(n - 1) / 2] + dt[n / 2]) / 2;
}

// kept within half a slot either way
static int wrapped(int ms)
{
    return (ms + SLOT_MS + (SLOT_MS / 2)) % SLOT_MS - (SLOT_MS / 2);
}

static void trim(int by)
{
    state.trim_ms = wrapped(state.trim_ms + by);
}

void ft8_slot_result(uint16_t of, const ft8_message_t *messages, int n)
{
    if (of != phase) {
        return;
    }
    if (n > 0) {
        misses = 0;
        state.locked = true;
        if (state.time != FT8_TIME_GPS) {
            int dt = median_dt(messages, n);

            if ((dt > TRIM_MS) || (dt < -TRIM_MS)) {
                trim(dt);
                phase++; // the slot being fed is still at the old place
            } else {
                trim(dt / 4);
            }
        }
        anchor_ms = state.trim_ms;
        place = 0;
        return;
    }
    bool blind = state.time == FT8_TIME_NONE;
    int limit =
        state.locked ? MISSES_LOCKED : (blind ? MISSES_NONE : ((AROUND[place] == 0) ? MISSES_TOLD : MISSES_NONE));

    if ((state.time != FT8_TIME_GPS) && (++misses >= limit)) {
        state.locked = false;
        if (blind) {
            trim(STEP_MS);
        } else {
            place = (place + 1) % PLACES;
            state.trim_ms = wrapped(anchor_ms + AROUND[place]);
        }
        moved();
    }
}

void ft8_slot_info(ft8_slot_info_t *info)
{
    *info = state;
}
