// ft8_lib's own floating point decoder, as the reference. usage: reference fmin fmax time_osr freq_osr; stdin: trials
// of char ignored[32], float x[180000] (15 s at 12 kHz); stdout as host.c
#include <stdio.h>
#include <stdlib.h>
#include <ft8/decode.h>
#include <ft8/message.h>
#include <common/monitor.h>
static float sig[180000];
int main(int argc, char **argv)
{
    if (argc != 5) {
        return 1;
    }
    monitor_config_t cfg = {.f_min = atof(argv[1]),
                            .f_max = atof(argv[2]),
                            .sample_rate = 12000,
                            .time_osr = atoi(argv[3]),
                            .freq_osr = atoi(argv[4]),
                            .protocol = FTX_PROTOCOL_FT8};
    monitor_t m;
    monitor_init(&m, &cfg);
    char skip[32];
    while (fread(skip, 1, 32, stdin) == 32 && fread(sig, 4, 180000, stdin) == 180000) {
        monitor_reset(&m);
        for (int p = 0; p + m.block_size <= 180000; p += m.block_size) {
            monitor_process(&m, sig + p);
        }
        ftx_candidate_t cand[140];
        int n = ftx_find_candidates(&m.wf, 140, cand, 10);
        for (int i = 0; i < n; i++) {
            ftx_message_t msg;
            ftx_decode_status_t st;
            char text[FTX_MAX_MESSAGE_LENGTH];
            ftx_message_offsets_t off;
            if (ftx_decode_candidate(&m.wf, &cand[i], 25, &msg, &st) &&
                ftx_message_decode(&msg, NULL, text, &off) == FTX_MESSAGE_RC_OK) {
                printf("%s;", text);
            }
        }
        printf("\n");
    }
}
