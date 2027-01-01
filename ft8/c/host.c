// Host harness of the integer decoder. stdin: trials of char ignored[32], int16 x[120000] (15 s at 8 kHz);
// stdout: a line a trial, the messages decoded, each followed by ';'
#include <stdio.h>
#include "ft8_demod.h"
static int16_t x[120000];
int main(void)
{
    char skip[32];
    static ft8_message_t m[50];
    while (fread(skip, 1, 32, stdin) == 32 && fread(x, 2, 120000, stdin) == 120000) {
        ft8_demod_start();
        ft8_demod_feed(x, 120000);
        int k = ft8_demod_decode(0, m, 50);
        for (int i = 0; i < k; i++) {
            printf("%s;", m[i].text);
        }
        printf("\n");
    }
}
