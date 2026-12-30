// Host harness of the integer decoder. stdin: trials of char ignored[32], int16 x[120000] (15 s at 8 kHz);
// stdout: a line a trial, the messages decoded, each followed by ';'
#include <stdio.h>
#include "ft8fx.h"
static int16_t x[120000];
int main(void)
{
    char skip[32], text[50][36];
    while (fread(skip, 1, 32, stdin) == 32 && fread(x, 2, 120000, stdin) == 120000) {
        ft8fx_start();
        ft8fx_feed(x, 120000);
        int k = ft8fx_decode(text, 50);
        for (int i = 0; i < k; i++) printf("%s;", text[i]);
        printf("\n");
    }
}
