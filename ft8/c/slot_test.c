// ft8_slot.c on the computer: a band whose slots are TRUE ms off what the receiver's clock says, decodes where the
// DT is within the decoder's reach.
//   cc -O2 -Wall -Wextra -DFT8_HOST -I ../../src/services -I ft8_lib slot_test.c ../../src/services/ft8_slot.c -o /tmp/slot_test
#include <stdio.h>
#include <stdlib.h>

#include "ft8_slot.h"

static int failures;

typedef struct {
    ft8_time_t clock; // what the radio has
    int error_ms;     // its clock ahead of the band's
    int every;        // a station in every slot (1), or in the odd or even ones (2)
    int parity;
} band_t;

static int mod(int64_t a, int b)
{
    return (int)(((a % b) + b) % b);
}

// runs from sample "from" to "to"; returns the decodes, *first_ms the first one's time, *last_dt the last DT
static int run(const band_t *b, uint64_t from, uint64_t to, int *first_ms, int *last_dt)
{
    int decodes = 0;

    for (uint64_t fed = from + 64; fed <= to; fed += 64) {
        ft8_slot_t s;
        uint64_t now_ms = fed / 8;
        uint64_t clock_ms = 1000000005000ull + now_ms; // 5 s into a slot at the start
        uint32_t blocks = (uint32_t)(fed / 1280);

        if (!ft8_slot_next(fed, blocks, b->clock == FT8_TIME_NONE ? FT8_TIME_NONE : b->clock, clock_ms, &s)) {
            continue;
        }
        // the slot taken starts here in stream time; the band's start where the clock less its error says
        int64_t start_ms = (int64_t)s.first * 160 - s.offset_ms;
        int64_t band_ms = (int64_t)(1000000005000ull % 15000) + start_ms - b->error_ms;
        int into = mod(band_ms, 15000);
        int dt = into > 7500 ? 15000 - into : -into; // the band's signals against the slot taken
        int64_t n = (band_ms + 7500) / 15000;
        ft8_message_t m = {0};
        int got = 0;

        if ((dt > -2100) && (dt < 2500) && ((b->every == 1) || ((n & 1) == b->parity))) {
            got = 1;
            m.dt_ms = (int16_t)dt;
            if (decodes++ == 0) {
                *first_ms = (int)now_ms;
            }
            *last_dt = dt;
        }
        ft8_slot_result(s.phase, &m, got);
    }
    return decodes;
}

static void check(const char *name, band_t b, int lock_s, int dt_ms)
{
    int first = -1, last = 99999;
    ft8_slot_info_t info;

    ft8_slot_reset();
    int decodes = run(&b, 0, 600ull * 8000, &first, &last);
    ft8_slot_info(&info);
    int ok = (decodes > 0) && (first <= (lock_s * 1000)) && (abs(last) <= dt_ms) && info.locked;

    printf("%s %-28s error %6d: first decode %d s, %d decodes, last DT %d ms, trim %d\n", ok ? "ok  " : "FAIL", name,
           b.error_ms, first / 1000, decodes, last, info.trim_ms);
    failures += !ok;
}

int main(void)
{
    for (int e = -7500; e < 7500; e += 500) {
        check("no clock", (band_t){FT8_TIME_NONE, e, 1, 0}, 180, 320);
        check("no clock, even slots", (band_t){FT8_TIME_NONE, e, 2, 0}, 180, 320);
        check("no clock, odd slots", (band_t){FT8_TIME_NONE, e, 2, 1}, 180, 320);
        check("no-fix time", (band_t){FT8_TIME_GPS_NOFIX, e, 2, 0}, 420, 320);
    }
    for (int e = -400; e <= 400; e += 200) {
        check("fix", (band_t){FT8_TIME_GPS, e, 1, 0}, 40, 400);
    }

    // locked, then quiet for 4 min: still there
    band_t b = {FT8_TIME_NONE, 4000, 1, 0}, quiet = {FT8_TIME_NONE, 4000, 1000000, 999999};
    int first = -1, last = 99999;
    ft8_slot_info_t before, after;

    ft8_slot_reset();
    (void)run(&b, 0, 300ull * 8000, &first, &last);
    ft8_slot_info(&before);
    (void)run(&quiet, 300ull * 8000, 540ull * 8000, &first, &last);
    ft8_slot_info(&after);
    printf("%s quiet 4 min keeps the lock: trim %d, %d\n", before.trim_ms == after.trim_ms ? "ok  " : "FAIL",
           before.trim_ms, after.trim_ms);
    failures += before.trim_ms != after.trim_ms;

    // a pause (a transmission): the slots stay where they were, the stream starting again at 0
    {
        band_t locked = {FT8_TIME_NONE, 4000, 1, 0};
        const uint64_t stop_at = 300ull * 8000, gone = stop_at + 13ull * 8000 + 777;
        int dt = 99999;

        ft8_slot_reset();
        (void)run(&locked, 0, stop_at, &first, &last);
        ft8_slot_resume(gone);
        for (uint64_t fed = 64; (fed < 60ull * 8000) && (dt == 99999); fed += 64) {
            ft8_slot_t s;

            if (ft8_slot_next(fed, (uint32_t)(fed / 1280), FT8_TIME_NONE, 0, &s)) {
                int64_t start_ms = (int64_t)s.first * 160 - s.offset_ms + (int64_t)(gone / 8);
                int into = mod((int64_t)(1000000005000ull % 15000) + start_ms - 4000, 15000);

                dt = (into > 7500) ? (15000 - into) : -into;
            }
        }
        int ok = abs(dt) <= 320;

        printf("%s resumed after a pause: DT %d ms\n", ok ? "ok  " : "FAIL", dt);
        failures += !ok;
    }

    // a right time on a quiet band, then a station: found soon, however long it was quiet
    int worst = 0;

    for (int quiet_s = 0; quiet_s <= 900; quiet_s += 15) {
        for (int parity = 0; parity < 2; parity++) {
            band_t silent = {FT8_TIME_GPS_NOFIX, 0, 1000000, 999999}, then = {FT8_TIME_GPS_NOFIX, 0, 2, parity};

            first = -1;
            ft8_slot_reset();
            (void)run(&silent, 0, (uint64_t)quiet_s * 8000, &first, &last);
            (void)run(&then, (uint64_t)quiet_s * 8000, (uint64_t)(quiet_s + 600) * 8000, &first, &last);
            int wait = (first < 0) ? 9999 : ((first / 1000) - quiet_s);
            worst = (wait > worst) ? wait : worst;
        }
    }
    printf("%s right no-fix time after a quiet spell: a station found within %d s\n", worst <= 90 ? "ok  " : "FAIL",
           worst);
    failures += worst > 90;

    // the key: pressed 1 s late, corrected by the decodes
    ft8_slot_reset();
    ft8_slot_sync(0);
    b = (band_t){FT8_TIME_NONE, 6000, 1, 0}; // sample 0 is 5 s into the clock's slot: 1 s late on the band's
    (void)run(&b, 0, 300ull * 8000, &first, &last);
    printf("%s key 1 s off: last DT %d\n", abs(last) <= 320 ? "ok  " : "FAIL", last);
    failures += abs(last) > 320;

    printf("%d failures\n", failures);
    return failures != 0;
}
