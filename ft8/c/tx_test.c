// An FT8 transmission as ssb_tx.c makes it (src/services/ft8_tx.h), as audio into the decoder. From the repository's top:
//   L=ft8/c/ft8_lib; gcc -O2 -Wall -Wno-format -DFT8_HOST -DHAVE_STPCPY -D_GNU_SOURCE -I$L -Isrc/services
//       ft8/c/tx_test.c src/services/ft8_tx.c src/services/ft8_demod.c $L/ft8/{constants,crc,message,text,encode}.c
//       -lm -o tx_test
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft8_demod.h"
#include "ft8_tx.h"

static int16_t slot[15 * 8000];

int main(void)
{
    static const char *const texts[] = {"CQ K1ABC FN42", "K1ABC W9XYZ -11", "W9XYZ K1ABC RR73", "TNX BOB 73 GL"};
    int failures = 0;

    for (int i = 0; i < 4; i++) {
        uint8_t tones[FT8_TX_SYMBOLS];
        ft8_message_t m[8];
        uint32_t phase = 0;
        const uint32_t base = 1500u * 536871u;
        uint32_t jump = 0, last = 0;

        if (!ft8_tx_encode(texts[i], tones)) {
            printf("FAIL %s: not encoded\n", texts[i]);
            failures++;
            continue;
        }
        memset(slot, 0, sizeof(slot));
        for (uint32_t n = 0; n < FT8_TX_SAMPLES; n++) {
            uint32_t step = ft8_tx_step(tones, n);
            uint32_t d = (uint32_t)abs((int32_t)(step - last)); // a step may be just under 0

            if ((n > 0) && (d > jump)) {
                jump = d;
            }
            last = step;
            phase += base + step;
            slot[4000 + n] = (int16_t)(8000.0 * sin(phase * (2.0 * M_PI / 4294967296.0)) * ft8_tx_envelope(n) / 32767.0);
        }
        ft8_demod_start();
        ft8_demod_feed(slot, 15 * 8000);
        int k = ft8_demod_decode(0, m, 8);
        int ok = (k == 1) && (strcmp(m[0].text, texts[i]) == 0) && (jump < (FT8_TX_TONE / 4));

        printf("%s %-20s decoded %d: %s, DT %d ms, %u Hz; largest step between samples %.3f Hz\n", ok ? "ok  " : "FAIL",
               texts[i], k, k > 0 ? m[0].text : "", k > 0 ? m[0].dt_ms : 0, k > 0 ? m[0].freq_hz : 0, jump / 536871.0);
        failures += !ok;
    }
    printf("%d failures\n", failures);
    return failures != 0;
}
