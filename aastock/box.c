/* aastock's black box (BOX=1 ./build.sh): what the program does and
 * where the stock software stops, said on CAN while it happens.
 *
 * For a start that goes wrong on a unit and leaves nothing to read
 * afterwards (2026-11-29: the stock software with aastock behind APFM
 * started the unit again half a second after its first frames, ten
 * times, and the RAM was empty when it was looked at).  Nothing here
 * is needed for Android Auto, and a build without BOX has none of it.
 *
 * It sends on mailbox 7 of the CAN controller, which the stock software
 * leaves unused (as aastock/diag.c, which ran on a bench 193), and only
 * once the stock software has taken the controller out of its reset.
 * Records on 0x7F8, eight bytes:
 *
 *   b6 n  SPC[4] PR[2]     every 20 ms from the tick: where the tick
 *                          interrupted the stock software (n counts),
 *                          and the low half of that program's PR
 *   b4 n  value[4] ms[2]   a register of the sound path, when it is not
 *                          what it was 10 ms before (box_watch; n as
 *                          `watched` has them: 0 the sound interface's
 *                          control, 1 its status' upper half, 2 the
 *                          mute line's port, 3 0xff90301c, 4 the
 *                          modules' enables, 5 the DMA channel's
 *                          control, 6 its interrupts' mask, 7 its
 *                          status without the set's bits)
 *   b5 n  six characters   a line of the viewer's console (box_text): n
 *                          = the line's number in its high three bits
 *                          and the piece's in the low five
 *   b7 c  value[4] ms[2]   an event (box_event): c as main.c has them
 *   b8 n  SPC[4] EXPEVT[2] an exception of the processor, the n-th:
 *   b9 n  TEA[4] SSR[2]      the address it was about, SSR's high half
 *   ba n  PR[4] R15[2]       PR, and the low half of the stack pointer
 *
 * The exceptions: the stock software's table of handlers (the one the
 * tick is in) has one for each; box_hook puts box_exc_entry (start.S)
 * in front of those for a wrong address, a wrong instruction and the
 * MMU's, which says the three records (the first eight times) with the
 * frames waited for, and goes on into the stock handler. */
#include "aastock.h"

#define RECORD 0x7f8
#define CAN 0xffdf0000u
#define CAN_MB(n) (CAN + 0x100 + 0x20 * (n))
#define TX_MB 7
#define TX_BIT (1u << TX_MB)
#define MCR (CAN + 0x00)
#define TXPR0 (CAN + 0x22)
#define TXCR0 (CAN + 0x2a)
#define TXACK0 (CAN + 0x32)
#define ABACK0 (CAN + 0x3a)
#define MBIMR0 (CAN + 0x52)
#define EXPEVT 0xff000024u
#define TEA 0xff00000cu

u32 sr_get(void);
void sr_set(u32 sr);
void box_exc_entry(void);

u32 box_sp;
u8 box_stack[2048];

#define QUEUE 64
static struct frame {
    u8 d[8];
} queue[QUEUE];
static u32 q_in, q_out, sending, waited, beats, exceptions;
static u32 *slots;
static u32 stock[0x840 >> 5];
static const u16 hooked[] = { 0x040, 0x060, 0x080, 0x0a0, 0x0c0, 0x0e0, 0x100, 0x180, 0x1a0 };

static void put(u8 a, u8 b, u32 v, u32 w)
{
    struct frame *f;
    if (q_in - q_out >= QUEUE)
        return;
    f = &queue[q_in++ % QUEUE];
    f->d[0] = a;
    f->d[1] = b;
    f->d[2] = (u8)(v >> 24);
    f->d[3] = (u8)(v >> 16);
    f->d[4] = (u8)(v >> 8);
    f->d[5] = (u8)v;
    f->d[6] = (u8)(w >> 8);
    f->d[7] = (u8)w;
}

/* One step: the frame under way is seen out (or, after `patience`
 * steps, taken back), and the next one is handed to the controller.
 * 1 while there is something left to do. */
static int pump(u32 patience)
{
    struct frame *f;
    int i;
    if ((REG16(MCR) & 3) != 0) {    /* the controller is in its reset or asked to stop */
        sending = 0;
        return 0;
    }
    if (sending) {
        if (REG16(TXACK0) & TX_BIT) {
            REG16(TXACK0) = TX_BIT;
            sending = 0;
        } else if (REG16(ABACK0) & TX_BIT) {
            REG16(ABACK0) = TX_BIT;
            sending = 0;
        } else {
            if (++waited > patience) {
                if (sending == 1) {
                    REG16(TXCR0) = TX_BIT;
                    sending = 2;
                    waited = 0;
                } else {
                    sending = 0;
                }
            }
            return 1;
        }
    }
    if (q_in == q_out)
        return 0;
    f = &queue[q_out++ % QUEUE];
    REG16(MBIMR0) = REG16(MBIMR0) | TX_BIT;     /* no interrupt of this mailbox */
    REG16(CAN_MB(TX_MB) + 0x10) = 0x0000;       /* sends */
    REG16(CAN_MB(TX_MB) + 0x00) = (u16)(RECORD << 2);
    for (i = 0; i < 8; i++)
        REG8(CAN_MB(TX_MB) + 0x08 + i) = f->d[i];
    REG16(CAN_MB(TX_MB) + 0x10) = 8;
    REG16(TXPR0) = TX_BIT;
    sending = 1;
    waited = 0;
    return 1;
}

/* Everything that waits, out now: for what may be the last thing said. */
static void drain(void)
{
    u32 n;
    /* (Not for long: interrupts are held off meanwhile.) */
    for (n = 0; n < 60000 && pump(20000); n++)
        ;
}

/* The sound path's registers, read (never written) every 10 ms, for a
 * sound that stutters beside the stock software (a bench 193,
 * 2026-11-29): whether anything changes them while it plays. */
static const struct {
    u32 at, mask;
} watched[] = {
    { 0xff984000, 0xffffffff }, { 0xff984004, 0xffff0000 }, { 0xff93e008, 0x00002000 }, { 0xff90301c, 0xffffffff },
    { 0xff9900b8, 0x00000070 }, { 0xff8011ac, 0xffffffff }, { 0xff801418, 0x000000c0 }, { 0xff8011b4, 0xffffff9f },
};
static u32 watch_was[sizeof watched / sizeof watched[0]], watch_said;

static void box_watch(void)
{
    u32 i;
    for (i = 0; i < sizeof watched / sizeof watched[0]; i++) {
        u32 v = REG32(watched[i].at) & watched[i].mask;
        if (v == watch_was[i])
            continue;
        watch_was[i] = v;
        /* (Not more than 20 a second, and the beats keep their room.) */
        if (watch_said < 2 && q_in - q_out < QUEUE / 2) {
            watch_said++;
            put(0xb4, (u8)i, v, aa_millis());
        }
    }
}

/* From the tick (main.c's aa_tick), every millisecond: `sp` is the
 * interrupted program's stack as start.S's aa_tick_entry left it (r1,
 * r0, and the stock entry's SPC, SSR and PR). */
void box_tick(u32 *sp)
{
    if (++beats % 20 == 0 && q_in - q_out < QUEUE / 2)
        put(0xb6, (u8)(beats / 20), sp[2], sp[4]);
    if (beats % 10 == 5)
        box_watch();
    if (beats % 100 == 0)
        watch_said = 0;
    pump(50);
}

/* From the tasks and the key routines. */
void box_event(u8 code, u32 value)
{
    u32 sr = sr_get();
    sr_set(sr | 0xf0);
    put(0xb7, code, value, aa_millis());
    if (!beats)
        drain();                    /* no tick of ours yet to send it */
    sr_set(sr);
}

/* From box_exc_entry: the stock handler for this exception, to go on
 * into. */
u32 box_exception(u32 pr, u32 r15)
{
    u32 event = REG32(EXPEVT), spc, ssr;
    __asm__ volatile("stc spc, %0" : "=r"(spc));
    __asm__ volatile("stc ssr, %0" : "=r"(ssr));
    if (exceptions < 8) {
        u8 n = (u8)exceptions++;
        put(0xb8, n, spc, event);
        put(0xb9, n, REG32(TEA), ssr >> 16);
        put(0xba, n, pr, r15);
        drain();
    }
    return stock[(event >> 5) % (sizeof stock / sizeof stock[0])];
}

/* From the task, with the stock software's table of handlers (the
 * tick's: main.c's hook_tick has checked where it is). */
void box_hook(u32 *table)
{
    u32 i, sr = sr_get();
    if (slots)
        return;
    sr_set(sr | 0xf0);
    for (i = 0; i < sizeof hooked / sizeof hooked[0]; i++) {
        u32 n = hooked[i] >> 5;
        if ((table[n] >> 24) != 0x80)
            continue;               /* not a handler of the stock software's */
        stock[n] = table[n];
        table[n] = (u32)box_exc_entry;
    }
    slots = table;
    sr_set(sr);
}

/* From the viewer's console (shim.c): a line, six characters a frame,
 * as far as the queue has room. */
void box_text(const char *line)
{
    static u32 lines;
    u32 sr = sr_get(), piece, i;
    sr_set(sr | 0xf0);
    lines++;
    for (piece = 0; piece < 32 && *line; piece++) {
        struct frame *f;
        if (q_in - q_out >= QUEUE - 8)
            break;
        f = &queue[q_in++ % QUEUE];
        f->d[0] = 0xb5;
        f->d[1] = (u8)(lines << 5 | piece);
        for (i = 0; i < 6; i++)
            f->d[2 + i] = *line ? (u8)*line++ : 0;
    }
    sr_set(sr);
}

/* From the viewer (../aaviewer's say): one of its own records, as it is. */
void box_record(const u8 *d)
{
    u32 sr = sr_get(), i;
    sr_set(sr | 0xf0);
    if (q_in - q_out < QUEUE - 8) {
        struct frame *f = &queue[q_in++ % QUEUE];
        for (i = 0; i < 8; i++)
            f->d[i] = d[i];
    }
    sr_set(sr);
}
