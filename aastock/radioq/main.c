/* radioq: what a 193's radio processor says of itself, over CAN.
 *
 * Started from RAM by the SD loader (rnse-sdk's examples/sdload193).
 * It sends the radio processor the requests the stock software sends it
 * at its own start (seen in the emulator: 0b the version, 88 the
 * status, d0, d1, d9, dd and de [01]), nothing that sets anything, and
 * reports each answer; then the unit starts again.  The question
 * (2026-11-23): does the radio processor keep a software index of its
 * own, which the stock software's "AUDIO VERUP ... with SIDX check"
 * would compare a disc with?
 *
 * Records on 0x7F8: a0 alive; a1 per request (item = the request,
 * value = the answer's length or the error below zero, second = the
 * answer's command number); ff ff the end.  An answer's bytes on 0x7F9:
 * the request, the offset, six bytes. */
#include "rnse.h"

#define CAN 0xffdf0000
#define WATCHDOG 0xffc44008

static u32 strobe;

static void feed(void)
{
    strobe ^= 1;
    REG32(WATCHDOG) = (REG32(WATCHDOG) & ~1u) | strobe;
}

static void frame(u16 id, const u8 d[8])
{
    can_tell(id, d, 8, feed);
    feed();
}

static void say(u8 test, u8 item, u32 value, u32 second)
{
    u8 d[8] = { test, item, (u8)(value >> 24), (u8)(value >> 16), (u8)(value >> 8),
                (u8)value, (u8)(second >> 8), (u8)second };
    frame(0x7f8, d);
}

int main(void)
{
    static const struct { u8 cmd, n, data; } asks[] = {
        { 0x0b, 0, 0 }, { 0x88, 0, 0 }, { 0xd0, 0, 0 }, { 0xd1, 0, 0 }, { 0xd9, 0, 0 }, { 0xdd, 0, 0 }, { 0xde, 1, 0x01 },
    };
    static u8 answer[96];
    u32 i;
    int k, n;

    board_init();
    REG32(CAN + 0x28) = 0xfffffffe;     /* what the stock software had queued on mailbox 1, taken back */
    say(0xa0, 0, 0, 0);
    for (i = 0; i < sizeof asks / sizeof asks[0]; i++) {
        feed();
        for (k = 0; k < (int)sizeof answer; k++)
            answer[k] = 0;
        n = radio_command(asks[i].cmd, &asks[i].data, asks[i].n, answer, sizeof answer);
        say(0xa1, asks[i].cmd, (u32)n, (u32)radio_answered);
        for (k = 0; k < n && k < (int)sizeof answer; k += 6) {
            u8 d[8] = { asks[i].cmd, (u8)k, answer[k], answer[k + 1], answer[k + 2], answer[k + 3], answer[k + 4], answer[k + 5] };
            frame(0x7f9, d);
        }
    }
    say(0xff, 0xff, 0, 0);
    restart();
    return 0;
}
