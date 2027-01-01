// The messages of a contact (src/services/ft8_msg.h): whose they are, and that the ones made encode and decode back to
// themselves. From the repository's top:
//   L=ft8/c/ft8_lib; gcc -O2 -Wall -Wno-format -DFT8_HOST -DHAVE_STPCPY -D_GNU_SOURCE -I$L -Isrc/services
//       ft8/c/msg_test.c src/services/ft8_msg.c $L/ft8/{constants,crc,message,text}.c -o msg_test
#include <stdio.h>
#include <string.h>

#include <ft8/message.h>

#include "ft8_msg.h"

static int failures;

static void sender(const char *message, const char *want)
{
    char call[FT8_CALL] = "";
    bool got = ft8_msg_sender(message, call);
    int ok = want ? (got && (strcmp(call, want) == 0)) : !got;

    if (!ok) {
        printf("FAIL sender of '%s': '%s', wanted '%s'\n", message, call, want ? want : "none");
        failures++;
    }
}

static void made(ft8_msg_kind_t kind, const char *mine, const char *grid, const char *theirs, int report,
                 const char *want)
{
    char out[FT8_TEXT] = "", back[FT8_TEXT + 8] = "";
    ftx_message_t message;
    ftx_message_offsets_t offsets;
    bool got = ft8_msg_compose(kind, mine, grid, theirs, report, out);

    if (!want) {
        if (got) {
            printf("FAIL composed '%s', wanted nothing\n", out);
            failures++;
        }
        return;
    }
    if (!got || (strcmp(out, want) != 0) || (ftx_message_encode(&message, NULL, out) != FTX_MESSAGE_RC_OK) ||
        (ftx_message_decode(&message, NULL, back, &offsets) != FTX_MESSAGE_RC_OK) || (strcmp(back, out) != 0)) {
        printf("FAIL '%s': composed '%s', decodes as '%s'\n", want, out, back);
        failures++;
    }
}

int main(void)
{
    sender("CQ K1ABC FN42", "K1ABC");
    sender("CQ DX K1ABC FN42", "K1ABC");
    sender("CQ POTA W9XYZ EM59", "W9XYZ");
    sender("CQ 290 K1ABC", "K1ABC");
    sender("K1ABC W9XYZ EM59", "W9XYZ");
    sender("K1ABC W9XYZ -11", "W9XYZ");
    sender("W9XYZ K1ABC RR73", "K1ABC");
    sender("<PJ4/K1ABC> W9XYZ", "W9XYZ");
    sender("TNX BOB 73 GL", NULL);
    sender("CQ", NULL);
    sender("", NULL);

    made(FT8_MSG_CQ, "EA1ABC", "IN80", "", 0, "CQ EA1ABC IN80");
    made(FT8_MSG_CQ, "EA1ABC", "IN80ab", "", 0, "CQ EA1ABC IN80");
    made(FT8_MSG_CQ, "EA1ABC", "", "", 0, "CQ EA1ABC");
    made(FT8_MSG_GRID, "EA1ABC", "IN80", "K1ABC", 0, "K1ABC EA1ABC IN80");
    made(FT8_MSG_REPORT, "EA1ABC", "IN80", "K1ABC", -7, "K1ABC EA1ABC -07");
    made(FT8_MSG_REPORT, "EA1ABC", "IN80", "K1ABC", 5, "K1ABC EA1ABC +05");
    made(FT8_MSG_RREPORT, "EA1ABC", "IN80", "K1ABC", -10, "K1ABC EA1ABC R-10");
    made(FT8_MSG_RR73, "EA1ABC", "IN80", "K1ABC", 0, "K1ABC EA1ABC RR73");
    made(FT8_MSG_73, "EA1ABC", "IN80", "K1ABC", 0, "K1ABC EA1ABC 73");
    made(FT8_MSG_GRID, "EA1ABC", "IN80", "", 0, NULL);
    made(FT8_MSG_CQ, "RADIO", "IN80", "", 0, NULL);
    static const struct {
        const char *message;
        ft8_msg_kind_t want;
    } answers[] = {{"CQ K1ABC FN42", FT8_MSG_GRID},       {"W9XYZ K1ABC -11", FT8_MSG_GRID},
                   {"EA1ABC K1ABC FN42", FT8_MSG_REPORT}, {"EA1ABC K1ABC -11", FT8_MSG_RREPORT},
                   {"EA1ABC K1ABC R-09", FT8_MSG_RR73},   {"EA1ABC K1ABC RR73", FT8_MSG_73},
                   {"EA1ABC K1ABC 73", FT8_MSG_CQ},       {"TNX BOB 73 GL", FT8_MSG_CQ}};

    for (size_t i = 0; i < sizeof(answers) / sizeof(answers[0]); i++) {
        ft8_msg_kind_t got = ft8_msg_answer(answers[i].message, "EA1ABC");

        if (got != answers[i].want) {
            printf("FAIL answer to '%s': %d, wanted %d\n", answers[i].message, got, answers[i].want);
            failures++;
        }
    }
    printf("%d failures\n", failures);
    return failures != 0;
}
