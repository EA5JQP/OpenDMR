#include <string.h>
#include <stdint.h>
#include "ft8fx.h"
static char text[20][36];
static uint32_t stack[1024];
int on_stack(int a, int b, int (*fn)(int, int), uint32_t *top);
static int dec(int a, int b) { return ft8fx_decode(text, 20); }
static int fed(int p, int n) { ft8fx_feed((const int16_t *)p, n); return ft8fx_blocks_done(); }
static int rep(int p, int n) { for (int i = 0; i < n; i++) ft8fx_feed((const int16_t *)p, 1280); return ft8fx_blocks_done(); }
__attribute__((section(".entry"), used)) int entry(int op, void *p, int n)
{
    extern char __bss_start__[], __bss_end__[];
    if (op == 0) {
        memset(__bss_start__, 0, __bss_end__ - __bss_start__);
        for (int i = 0; i < 1024; i++) stack[i] = 0x5a5a5a5a;
        ft8fx_start();
        return (int)text;
    }
    if (op == 1) return on_stack((int)p, n, fed, stack + 1024);
    if (op == 2) return on_stack(0, 0, dec, stack + 1024);
    if (op == 3) return on_stack((int)p, n, rep, stack + 1024);
    if (op == 4) { int i = 0; while (i < 1024 && stack[i] == 0x5a5a5a5a) i++; return (1024 - i) * 4; }
    return -1;
}
