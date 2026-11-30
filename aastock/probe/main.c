/* aaprobe: how far aastock got in a unit's RAM, over CAN.
 *
 * Pushed to the SD loader (rnse-sdk's examples/sdload193; `canbench.py
 * run PORT LOG --push aaprobe-193.bin`) after a start of the stock
 * software with aastock behind APFM that went wrong: the RAM is not
 * cleared between starts, so what aastock's stage 2 left is still
 * there.  Reads only (as examples/dump193), and starts the unit again.
 *
 * Records on 0x7F8 (test, item, value[4], second[2]):
 *   0xe0 0     the start: value = FIRST, second = SR's low half
 *   0xe1 n     word n of WORDS: value = the word, second = the low half
 *              of its address
 *   0xe2 n     STEP n (64 KiB unless given) from FIRST: value = words that are not zero
 *              there, second = the low half of the first such offset / 4
 *   0xff 0xff  before the restart
 * FIRST and END: aastock's variables as its build has them (nm of
 * aastock/out/aastock.elf: _data_start, _bss_end); WORDS the same. */
#include "rnse.h"

#define CAN 0xffdf0000
#define WATCHDOG 0xffc44008
#define P2(a) (0xa0000000u | ((a) & 0x1fffffffu))

#ifndef FIRST
#define FIRST 0x0cb00000u
#endif
#ifndef END
#define END 0x0cc00fd0u
#endif
#ifndef STEP
#define STEP 0x10000u
#endif
#ifndef WORDS
/* v, t (the tasks' descriptions), stage2_answer, now_ms, build,
 * pool_was, aa_stock_tick, aa_mark */
#define WORDS 0x0cb00100u, 0x0cb00104u, 0x0cb0011cu, 0x0cb00120u, 0x0cb10138u, 0x0cb14168u, 0x0cb1416cu, 0x0cb16170u, 0x0cb16174u, 0x0cb1617cu
#endif

static u32 strobe;

static void feed(void)
{
    strobe ^= 1;
    REG32(WATCHDOG) = (REG32(WATCHDOG) & ~1u) | strobe;
}

static void say(u8 test, u8 item, u32 value, u32 second)
{
    u8 d[8] = { test, item, (u8)(value >> 24), (u8)(value >> 16), (u8)(value >> 8),
                (u8)value, (u8)(second >> 8), (u8)second };
    can_tell(0x7f8, d, 8, feed);
    feed();
}

int main(void)
{
    static const u32 words[] = { WORDS };
    u32 sr, i, at;
    __asm__ volatile("stc sr, %0" : "=r"(sr));
    REG32(CAN + 0x28) = 0xfffffffe;
    say(0xe0, 0, FIRST, sr);
    for (i = 0; i < sizeof words / sizeof words[0]; i++)
        say(0xe1, (u8)i, REG32(P2(words[i])), words[i]);
    for (at = FIRST, i = 0; at < END; at += STEP, i++) {
        u32 n = 0, first = 0xffff, off;
        for (off = 0; off < STEP && at + off < END; off += 4) {
            if (REG32(P2(at + off))) {
                if (!n++)
                    first = off >> 2;
            }
            if ((off & 0xfff) == 0)
                feed();
        }
        say(0xe2, (u8)i, n, first);
    }
    say(0xff, 0xff, 0, 0);
    restart();
    return 0;
}
