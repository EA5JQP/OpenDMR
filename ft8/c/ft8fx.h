#include <stdint.h>
void ft8fx_start(void);                              // a new 15 s slot
void ft8fx_feed(const int16_t *pcm, int n);          // 8 kHz audio
int ft8fx_decode(char (*text)[36], int max_texts);   // the messages of the slot
extern int ft8fx_blocks_done(void);
