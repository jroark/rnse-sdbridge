/* apfmwrite: the stock module APFM of a bench 193, written to its flash
 * again from this program's own copy, over CAN.
 *
 * FOR A BENCH UNIT, AND ASKED FOR (2026-11-28): this program writes the
 * flash.  It is no part of any loader, menu or resident; it does one
 * thing when it is pushed to the SD loader (rnse-sdk's examples/sdload193,
 * `tools/canbench.py run PORT LOG --push apfmwrite-193.bin`) and starts
 * the unit again.
 *
 * What it writes: the erase blocks of the flash from 0x00b00000 that
 * the module APFM takes, its copy's or the one that is there, whichever
 * is longer: 128 KiB each (two of the chips' 64 KiB sectors side by
 * side: rnse's docs/hardware-193.md, "The boards"), eight at most, the
 * megabyte to 0x00c00000, which holds the module APFM and nothing else
 * (the next module of the stock software, FONT, is at 0x00e49000).  No
 * command is written anywhere else, and nothing is written at all
 * unless
 *
 *   - its copy of the module (payload.h, made by mkpayload.py from a
 *     disc `rnse staged` wrote) is a module APFM for 0x80b00000 whose
 *     sum is the one in its header, and fits the block;
 *   - the flash holds a module of the same tag, version and address
 *     there now, and the module directory names it at that address;
 *   - no other module is in those blocks by the directory, and they
 *     are erased (0xff) behind the module that is there (and
 *     the zeros the stock loader leaves up to the end of the module's
 *     last 2 KiB sector).
 *
 * The commands are the stock update loader's own, as the emulator shows
 * them (`rnse loader DISC --trace-flash`): every command a 32-bit word
 * with the command in both halves, the unlock addresses 0x1554 and
 * 0xaa8 above the megabyte; erase aa 55 80 aa 55 30, a word aa 55 a0
 * and the word.  The end of each is waited for by reading the place
 * until it reads twice what it should (the chips answer with status
 * bits while they work), with a count for a limit.
 *
 * If it goes wrong (power lost, a word that does not take), the module's
 * sum is wrong, the boot ROM asks for a disc ("Set Original CD-ROM") and
 * installs the stock software from it: the way back that needs nothing
 * from this program.
 *
 * Records on 0x7F8 (test, item, value[4], second[2]):
 *   0xc0 0     the start: value = the copy's length, second = SR's low half
 *   0xc1 n     a check that failed (nothing was written): 1 the copy,
 *              2 the module in flash, 3 the directory, 4 the blocks
 *              behind the module are not erased, 5 another module is in
 *              them; value = what was found
 *   0xc2 0     erasing a block (value: its address); 0xc2 1 erased:
 *              value = rounds waited, second = 1 if it did not read erased
 *   0xc3 n     written up to n * 4 KiB
 *   0xc4 0     the end: value = words that do not read as written (0:
 *              all right), second = the low half of the first such address
 *   0xc5 0     value = the sum of the module as it is in flash now,
 *              second = 1 if it is the header's
 *   0xff 0xff  before the restart */
#include "rnse.h"
#include "payload.h"

#define WATCHDOG 0xffc44008
#define CAN 0xffdf0000
#define P2(a) (0xa0000000u | ((a) & 0x1fffffffu))

#define BLOCK 0x00b00000u           /* the first erase block, and the module's place */
#define BLOCK_SIZE 0x20000u
#define BLOCKS_MOST 8u              /* to 0x00c00000 */
#define MODULE 0x80b00000u          /* the address in the module's header */
#define DIRECTORY 0x00400000u
#define UNLOCK1 (BLOCK + 0x1554)    /* 0x555 on the chips' address pins */
#define UNLOCK2 (BLOCK + 0xaa8)     /* 0x2aa */

_Static_assert(BLOCK == 0x00b00000u && BLOCK_SIZE == 0x20000u && BLOCKS_MOST == 8, "this program writes these blocks");
_Static_assert(sizeof payload >= 0x80 && sizeof payload <= BLOCKS_MOST * BLOCK_SIZE && sizeof payload % 4 == 0, "the copy of the module does not fit the blocks");

static u32 span;                    /* bytes from BLOCK that are the module's: whole blocks */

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

static u32 be32(const u8 *p)
{
    return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
}

/* A module's sum: its 32-bit words from 0x80 to its size. */
static u32 sum_of(const u8 *p, u32 size)
{
    u32 sum = 0, off;
    for (off = 0x80; off + 4 <= size; off += 4)
        sum += be32(p + off);
    return sum;
}

/* The one way a command or a word gets to the flash: into the
 * module's blocks, or not at all. */
static void put(u32 at, u32 word)
{
    if (span > BLOCKS_MOST * BLOCK_SIZE || at < BLOCK || at >= BLOCK + span || (at & 3))
        for (;;)
            ;                       /* the watchdog starts the unit again */
    REG32(P2(at)) = word;
}

/* Until the place reads `want` twice running; 0 if it does not within
 * `rounds`. */
static u32 settle(u32 at, u32 want, u32 rounds)
{
    u32 n, same = 0;
    for (n = 1; n <= rounds; n++) {
        if (REG32(P2(at)) == want) {
            if (++same == 2)
                return n;
        } else {
            same = 0;
        }
        if ((n & 0xff) == 0)
            feed();
    }
    return 0;
}

static void reset_chips(void)
{
    put(BLOCK, 0x00f000f0);
}

int main(void)
{
    const u8 *now = (const u8 *)P2(BLOCK);
    u32 sr, size = be32(payload + 0x74), now_size, off, bad = 0, first = 0, rounds, i, n, found = 0, other = 0, block;

    __asm__ volatile("stc sr, %0" : "=r"(sr));
    /* No interrupt while the flash is written. */
    __asm__ volatile("ldc %0, sr" : : "r"(sr | 0xf0));
    REG32(CAN + 0x28) = 0xfffffffe;     /* as examples/dump193: mailbox 1 taken back */
    say(0xc0, 0, sizeof payload, sr);

    /* The copy. */
    if (payload[0] != '.' || payload[1] != 'A' || payload[2] != 'P' || payload[3] != 'L' || payload[4] != '\r' || payload[5] != '\n'
        || be32(payload + 0x70) != MODULE || size < 0x80 || size > sizeof payload || sum_of(payload, size) != be32(payload + 0x78)) {
        say(0xc1, 1, be32(payload + 0x78), 0);
        goto out;
    }
    /* The module that is there: the same tag, version and address. */
    for (i = 0; i < 14; i++)
        if (now[i] != payload[i])
            break;
    now_size = be32(now + 0x74);
    if (i < 14 || be32(now + 0x70) != MODULE || now_size < 0x80 || now_size > BLOCKS_MOST * BLOCK_SIZE) {
        say(0xc1, 2, be32(now), (u16)now_size);
        goto out;
    }
    /* The blocks: those of the longer of the two. */
    span = (((now_size > sizeof payload ? now_size : sizeof payload) + BLOCK_SIZE - 1) / BLOCK_SIZE) * BLOCK_SIZE;
    /* The directory: an entry of that tag and version at that address,
     * and no other module's in the blocks. */
    n = REG32(P2(DIRECTORY + 0x18));
    for (i = 0; i < n && i < 8; i++) {
        const u8 *e = (const u8 *)P2(DIRECTORY + 0x1c + 16 * i);
        u32 k, at = be32(e + 12) & 0x1fffffffu;
        if (at > BLOCK && at < BLOCK + span)
            other = at;
        if (be32(e + 12) != MODULE)
            continue;
        for (k = 0; k < 4 && e[k] == payload[k]; k++)
            ;
        for (; k >= 4 && k < 12 && e[k] == payload[k + 2]; k++)
            ;
        found = k == 12;
    }
    if (!found) {
        say(0xc1, 3, n, 0);
        goto out;
    }
    if (other) {
        say(0xc1, 5, other, 0);
        goto out;
    }
    /* Nothing behind the module in its blocks. */
    for (off = (now_size + 3) & ~3u; off < span; off += 4) {
        u32 v = REG32(P2(BLOCK + off));
        /* (The stock loader writes a module as the disc has it: with
         * zeros up to the end of its last 2 KiB sector.  On a bench 193,
         * 2026-11-29, a module of 0x1d384 bytes had them to 0x1d800.) */
        if (v != 0xffffffffu && !(v == 0 && off < ((now_size + 0x7ff) & ~0x7ffu))) {
            say(0xc1, 4, BLOCK + off, 0);
            goto out;
        }
        if ((off & 0xfff) == 0)
            feed();
    }

    /* Erase, a block at a time. */
    for (block = BLOCK; block < BLOCK + span; block += BLOCK_SIZE) {
        say(0xc2, 0, block, 0);
        put(UNLOCK1, 0x00aa00aa);
        put(UNLOCK2, 0x00550055);
        put(UNLOCK1, 0x00800080);
        put(UNLOCK1, 0x00aa00aa);
        put(UNLOCK2, 0x00550055);
        put(block, 0x00300030);
        rounds = settle(block, 0xffffffffu, 400000000u);
        reset_chips();
        for (off = 0; off < BLOCK_SIZE; off += 4) {
            if (REG32(P2(block + off)) != 0xffffffffu)
                bad++;
            if ((off & 0xfff) == 0)
                feed();
        }
        say(0xc2, 1, rounds, bad != 0);
        if (bad)
            goto end;
    }

    /* The module, a word at a time. */
    for (off = 0; off < sizeof payload; off += 4) {
        u32 word = be32(payload + off);
        if (word != 0xffffffffu) {
            put(UNLOCK1, 0x00aa00aa);
            put(UNLOCK2, 0x00550055);
            put(UNLOCK1, 0x00a000a0);
            put(BLOCK + off, word);
            if (!settle(BLOCK + off, word, 4000000u)) {
                reset_chips();
                break;
            }
        }
        if ((off & 0xfff) == 0xffc)
            say(0xc3, (u8)((off + 4) >> 12), BLOCK + off + 4, 0);
        if ((off & 0xff) == 0)
            feed();
    }
    reset_chips();

end:
    /* What is there now, against the copy and 0xff behind it. */
    bad = 0;
    for (off = 0; off < span; off += 4) {
        u32 want = off < sizeof payload ? be32(payload + off) : 0xffffffffu;
        if (REG32(P2(BLOCK + off)) != want && !bad++)
            first = BLOCK + off;
        if ((off & 0xfff) == 0)
            feed();
    }
    say(0xc4, 0, bad, first);
    n = sum_of(now, size);
    say(0xc5, 0, n, n == be32(now + 0x78));
out:
    say(0xff, 0xff, 0, 0);
    restart();
    return 0;
}
