/* aadiag: a diagnostic resident in the stock software of the 193, to be
 * asked over CAN.
 *
 * Packed behind the stock module APFM like aastock (rnse's
 * docs/firmware-format.md, "A program behind a module"), it changes no
 * word of the stock software, starts no task and reads no key.  At
 * stage 2 it claims a little RAM as the stock modules claim theirs; at
 * stage 3 it puts itself in front of the stock software's tick
 * handler; from the tick it answers requests on two mailboxes of the
 * CAN controller that the stock software leaves unused.
 *
 * The monitor is rnse-sdk's examples/side193 (its side.c, which ran on a
 * bench 193 from a disc), with what that run showed put right: a frame
 * is taken for sent when the controller acknowledges it, not when its
 * request bit reads clear, which on the unit let every second frame of
 * an answer of several be written over.  The mailboxes are set up from
 * the tick, three seconds after the start and again whenever they are
 * found changed, since at stage 3 the stock software has not yet set
 * the controller up itself.
 *
 * The protocol is examples/mon193's (rnse-sdk's tools/bench193.py
 * speaks it):
 *
 *   requests on 0x7F2: seq, op, six bytes
 *   answers on 0x7F3:  seq, status (0 done, 2 refused, 3 not
 *                      understood), value, two bytes
 *   a block's bytes on 0x7F9: three bytes of offset, five of data
 *   records on 0x7F8:  b3 at the start (version, SR), b2 every two
 *                      seconds (the clock in ms, requests done)
 *
 *   01 READ   address, size (1, 2, 4), count
 *   02 ARG    a value for the next WRITE
 *   03 WRITE  address, size: refused for the flash and the
 *             battery-backed memory
 *   04 BLOCK  address, count of bytes (16 bits): the bytes and their
 *             CRC-32
 *   05 INFO   item: 0 version, 1 clock, 2 SR, 3 VBR, 5 requests lost,
 *             6 what answers (3: this), 9 frames given up, 10 the stock
 *             tick handler, 11 the longest tick's work in timer
 *             counts, 12 times the mailboxes were set up
 *   10 OFF    "OFF!": the stock handler back in its table, and nothing
 *             more from here until the unit is started again
 *
 * There is no exception handler of its own here: an address the chip
 * does not have can end in the stock software's restart of the unit. */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

#define REG8(a) (*(volatile u8 *)(a))
#define REG16(a) (*(volatile u16 *)(a))
#define REG32(a) (*(volatile u32 *)(a))

#define VERSION 4
#define MARK 0x53494445u
#define REQUEST 0x7f2
#define ANSWER 0x7f3
#define RECORD 0x7f8
#define BYTES 0x7f9

#define CAN 0xffdf0000u
#define CAN_MB(n) (CAN + 0x100 + 0x20 * (n))
#define TX_MB 7
#define RX_MB 8
#define TX_BIT (1u << TX_MB)
#define RX_BIT (1u << RX_MB)
/* The low halves (mailboxes 15-0) of the controller's flag registers. */
#define TXPR0 (CAN + 0x22)
#define TXCR0 (CAN + 0x2a)
#define TXACK0 (CAN + 0x32)
#define ABACK0 (CAN + 0x3a)
#define RXPR0 (CAN + 0x42)
#define MBIMR0 (CAN + 0x52)
#define UMSR0 (CAN + 0x5a)

#define TCNT0 0xffd8000cu

void side_entry(void);
u32 rom_call(int number, u32 a, u32 b);
extern u32 _data_load[], _data_start[], _data_end[], _bss_end[], _ram_end[];
#define PHYS(a) ((u32)(a) & 0x1fffffff)
#define RUNS 0x41414447u    /* "AADG": the RAM is ours and set up */
u32 diag_mark;
/* For a reader of this RAM (rnse-sdk's examples/dump193) when nothing
 * is heard: the pool's break found at stage 2, and at stage 3 the stock
 * software's table of handlers and the tick handler in it. */
u32 pool_was, stage3_pool, stage3_calls, task_answer, task_rounds, hooked_by;
struct seen {
    u32 vbr, table, old;
} seen[3];

/* The stock OS (TRAPA #32), as aastock/main.c has it. */
int os_call(int number, u32 a, u32 b, u32 c);
#define OS_DELAY 10
#define OS_TASK 30
#define TASK_ID 0x5d
struct os_task {
    u16 id;
    u32 entry;
    u16 priority;
    u32 stack, stack_size, zero;
    u16 x63, x2;
};
static struct os_task task_is;
static u8 task_stack[0x1000];

/* For start.S: the stack pointer of what the tick interrupted, the
 * resident's own stack, and the stock software's handler. */
u32 side_sp;
u32 side_stock_tick;
u32 side_stack[2048];

static u32 *slot;
static void task(void);
static void mailboxes(void);
static u32 canary = MARK;
static u32 ticks, requests, lost, given_up, longest, arg, off;

/* Frames waiting to go out, one a tick at most. */
#define QUEUE 64
static struct frame {
    u16 id;
    u8 d[8];
} queue[QUEUE];
static u32 q_in, q_out, sending, sending_since, setups;

/* A READ or a BLOCK under way: it goes on as the queue has room. */
static struct {
    u8 kind, seq, size;
    u32 addr, count, done, crc;
} job;

static u32 sr_get(void)
{
    u32 v;
    __asm__ volatile("stc sr, %0" : "=r"(v));
    return v;
}

static void sr_set(u32 v)
{
    __asm__ volatile("ldc %0, sr" : : "r"(v));
}

static u32 vbr_get(void)
{
    u32 v;
    __asm__ volatile("stc vbr, %0" : "=r"(v));
    return v;
}

static int room(void)
{
    return QUEUE - (q_in - q_out);
}

static void put(u16 id, const u8 *d)
{
    struct frame *f;
    int i;
    if (!room()) {
        given_up++;
        return;
    }
    f = &queue[q_in++ % QUEUE];
    f->id = id;
    for (i = 0; i < 8; i++)
        f->d[i] = d[i];
}

static void out(u16 id, u8 a, u8 b, u32 v, u8 x, u8 y)
{
    u8 d[8] = { a, b, (u8)(v >> 24), (u8)(v >> 16), (u8)(v >> 8), (u8)v, x, y };
    put(id, d);
}

/* The next frame, when the one before it has gone: when the
 * controller has acknowledged it (or its taking back).  A frame that
 * is not out after 50 ms (nobody on the bus to acknowledge it) is
 * taken back, so that the mailbox does not stay asked for ever. */
static void pump(void)
{
    struct frame *f;
    int i;
    if (sending) {
        if (REG16(TXACK0) & TX_BIT) {
            REG16(TXACK0) = TX_BIT;
            sending = 0;
        } else if (REG16(ABACK0) & TX_BIT) {
            REG16(ABACK0) = TX_BIT;
            sending = 0;
        } else {
            if (sending == 1 && ticks - sending_since > 50) {
                REG16(TXCR0) = TX_BIT;
                sending = 2;
                sending_since = ticks;
                given_up++;
            } else if (sending == 2 && ticks - sending_since > 50)
                sending = 0;        /* neither came: the controller was set up anew */
            return;
        }
    }
    if (q_in == q_out)
        return;
    f = &queue[q_out++ % QUEUE];
    REG16(CAN_MB(TX_MB) + 0x00) = (u16)(f->id << 2);
    for (i = 0; i < 8; i++)
        REG8(CAN_MB(TX_MB) + 0x08 + i) = f->d[i];
    REG16(CAN_MB(TX_MB) + 0x10) = 8;
    REG16(TXPR0) = TX_BIT;
    sending = 1;
    sending_since = ticks;
}

static u32 be32(const u8 *p)
{
    return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
}

/* Whether an access of that size there can be made without the risk
 * of an exception this code knows of. */
static int sound(u32 addr, u32 size)
{
    if (size != 1 && size != 2 && size != 4)
        return 0;
    if (addr & (size - 1))
        return 0;
    if (addr < 0xe0000000u && (addr & 0x1fffffffu) >= 0x1c000000u)
        return 0;
    if (addr >= 0xe0000000u && addr < 0xfe000000u)
        return 0;
    return 1;
}

/* The flash and the battery-backed memory, whatever the address space
 * they are named through (as mon193 has it). */
static int guarded(u32 addr, u32 size)
{
    u32 first, last;
    if (addr >= 0xe0000000u)
        return 0;
    first = addr & 0x1fffffffu;
    last = first + size - 1;
    return first < 0x04000000u || (last >= 0x18000000u && first < 0x1c000000u);
}

static u32 peek(u32 addr, u32 size)
{
    return size == 1 ? REG8(addr) : size == 2 ? REG16(addr) : REG32(addr);
}

static void unhook(void)
{
    u32 sr = sr_get();
    sr_set(sr | 0xf0);
    if (slot && *slot == (u32)side_entry)
        *slot = side_stock_tick;
    sr_set(sr);
    off = 1;
}

static void request(const u8 *d)
{
    u8 seq = d[0];
    u32 addr = be32(d + 2);
    requests++;
    switch (d[1]) {
    case 0x01:
    case 0x04:
        if (job.kind) {
            out(ANSWER, seq, 2, 0, 0, 0);
            break;
        }
        job.seq = seq;
        job.addr = addr;
        job.done = 0;
        job.crc = 0xffffffff;
        if (d[1] == 0x01) {
            job.size = d[6];
            job.count = d[7] ? d[7] : 1;
            if (!sound(addr, job.size) || !sound(addr + (job.count - 1) * job.size, job.size)) {
                out(ANSWER, seq, 2, 0, 0, d[6]);
                break;
            }
        } else {
            job.size = 1;
            job.count = (u32)d[6] << 8 | d[7];
            if (!job.count || !sound(addr, 1) || !sound(addr + job.count - 1, 1)) {
                out(ANSWER, seq, 2, 0, d[6], d[7]);
                break;
            }
        }
        job.kind = d[1];
        break;
    case 0x02:
        arg = addr;
        out(ANSWER, seq, 0, arg, 0, 0);
        break;
    case 0x03:
        if (!sound(addr, d[6]) || guarded(addr, d[6])) {
            out(ANSWER, seq, 2, 0, 0, d[6]);
            break;
        }
        if (d[6] == 1)
            REG8(addr) = (u8)arg;
        else if (d[6] == 2)
            REG16(addr) = (u16)arg;
        else
            REG32(addr) = arg;
        out(ANSWER, seq, 0, arg, 0, d[6]);
        break;
    case 0x05: {
        u32 v = 0;
        u8 status = 0;
        switch (d[2]) {
        case 0: v = VERSION; break;
        case 1: v = ticks; break;
        case 2: v = sr_get(); break;
        case 3: v = vbr_get(); break;
        case 5: v = lost; break;
        case 6: v = 3; break;
        case 9: v = given_up; break;
        case 10: v = side_stock_tick; break;
        case 11: v = longest; break;
        case 12: v = setups; break;
        default: status = 3;
        }
        out(ANSWER, seq, status, v, 0, d[2]);
        break;
    }
    case 0x10:
        if (be32(d + 2) != 0x4f464621u) {
            out(ANSWER, seq, 2, 0, 0, 0);
            break;
        }
        out(ANSWER, seq, 0, 0, 0, 0);
        unhook();
        break;
    default:
        out(ANSWER, seq, 3, 0, 0, d[1]);
    }
}

/* A step of the job under way: a READ's next answer, or a BLOCK's
 * next five bytes, and its CRC at the end. */
static void work(void)
{
    int k;
    if (!job.kind || room() < 2)
        return;
    if (job.kind == 0x01) {
        out(ANSWER, job.seq, 0, peek(job.addr + job.done * job.size, job.size), (u8)job.done, job.size);
        if (++job.done == job.count)
            job.kind = 0;
        return;
    }
    if (job.done < job.count) {
        u32 at = job.done, i;
        u8 d[8] = { (u8)(at >> 16), (u8)(at >> 8), (u8)at, 0, 0, 0, 0, 0 };
        for (i = 0; i < 5 && job.done < job.count; i++, job.done++) {
            u32 v = REG8(job.addr + job.done);
            d[3 + i] = (u8)v;
            job.crc ^= v;
            for (k = 0; k < 8; k++)
                job.crc = (job.crc >> 1) ^ (0xedb88320u & (0u - (job.crc & 1)));
        }
        put(BYTES, d);
        return;
    }
    out(ANSWER, job.seq, 0, ~job.crc, (u8)(job.count >> 8), (u8)job.count);
    job.kind = 0;
}

static void receive(void)
{
    u8 d[8];
    u16 id;
    int i;
    if (REG16(UMSR0) & RX_BIT) {
        REG16(UMSR0) = RX_BIT;
        lost++;
    }
    if (!(REG16(RXPR0) & RX_BIT))
        return;
    id = (u16)(REG16(CAN_MB(RX_MB)) >> 2 & 0x7ff);
    for (i = 0; i < 8; i++)
        d[i] = REG8(CAN_MB(RX_MB) + 0x08 + i);
    REG16(RXPR0) = RX_BIT;
    if (id == REQUEST)
        request(d);
}

/* Every millisecond, ahead of the stock software's tick handler, at
 * that handler's interrupt level. */
void side_tick(void)
{
    u32 from;
    if (off)
        return;
    if (canary != MARK || diag_mark != RUNS) {
        /* Somebody else writes here: out of the way, for good. */
        unhook();
        return;
    }
    from = REG32(TCNT0);
    ticks++;
    if (ticks < 3000)
        return;
    if (ticks % 1000 == 0 || !setups)
        mailboxes();
    receive();
    work();
    if (ticks % 2000 == 0)
        out(RECORD, 0xb2, 0, ticks, (u8)(requests >> 8), (u8)requests);
    pump();
    /* The tick's timer counts down. */
    from -= REG32(TCNT0);
    if (from < 0x10000 && from > longest)
        longest = from;
}

/* Where the stock software's interrupt entry looks its handlers up:
 * read out of that entry's own code (at VBR + 0x600), which gets the
 * table's address from a literal into r1 and then the handler with
 * mov.l @(r0, r1), r3.  0 if the code there is not of that kind. */
static u32 *table(void)
{
    u32 pc = vbr_get() + 0x600, lit = 0;
    int i;
    for (i = 0; i < 24; i++, pc += 2) {
        u16 op = REG16(pc);
        if ((op & 0xff00) == 0xd100)
            lit = ((pc + 4) & ~3u) + (op & 0xff) * 4;
        else if (op == 0x031e && lit)
            return (u32 *)REG32(lit);
    }
    return 0;
}

/* Whether a resident is at work: its entry is in the table. */
int side_live(void)
{
    u32 *t = table();
    return t && t[0x400 / 0x20] == (u32)side_entry && !off;
}

/* The builds of the stock software this program is for: the OS
 * module's version, at 0x80400206.  (Nothing of the stock software is
 * called here, its printf included: at these stages it has not started
 * yet.  What this program has to say it says on CAN, later.) */
static const char builds[][8] = {
    { 'V', '5', '7', '5', '1', '0', 'A', 'A' },
    { 'V', '5', '7', '5', '1', '0', '5', '0' },
};

static int known_build(void)
{
    u32 i, j;
    for (i = 0; i < sizeof builds / sizeof builds[0]; i++) {
        for (j = 0; j < 8 && REG8(0x80400206 + j) == (u8)builds[i][j]; j++)
            ;
        if (j == 8)
            return 1;
    }
    return 0;
}

/* Stage 2: the RAM, claimed from the boot ROM's pool where and as the
 * stock modules claim theirs (services 4 and 5 of TRAPA #62; this runs
 * behind APFM's own functions of the stage, which have claimed APFM's),
 * if the stock software is a build this program knows and the pool
 * stands below where the program is linked and near it.  Otherwise
 * nothing is done here or later, and the unit is the stock unit.
 *
 * Not at stage 1: a claim made there did not hold on a bench 193
 * (2026-11-28, software 1050).  The operating system's own pool header
 * was found in the claimed RAM afterwards: on a unit the pool is not
 * yet where the modules take from it when the first stage runs. */
int diag_stage2(void)
{
    u32 at, *from = _data_load, *to = _data_start;
    if (!known_build())
        return 0;
    at = rom_call(4, 0, 0);
    if (at > PHYS(_data_start) || PHYS(_data_start) - at >= 0x100000)
        return 0;
    rom_call(5, 0, PHYS(_ram_end));
    while (to < _data_end)
        *to++ = *from++;
    while (to < _bss_end)
        *to++ = 0;
    pool_was = at;
    diag_mark = RUNS;
    task_is.id = TASK_ID;
    task_is.entry = (u32)task;
    task_is.priority = 16;
    task_is.stack = (u32)task_stack;
    task_is.stack_size = sizeof task_stack;
    task_is.x63 = 63;
    task_is.x2 = 2;
    task_answer = 0x1000 + (u32)os_call(OS_TASK, (u32)&task_is, 0, 0);
    return 0;
}

/* In front of the stock software's tick handler, with interrupts held
 * off for the two instructions that takes.  Nothing is hooked if the
 * table or the handler in it are not where and what the stock
 * software's are known to be.  `who`: 1 stage 3, 2 the task. */
static void hook(u32 who)
{
    u32 *t, sr, old;
    if (slot)
        return;
    t = table();
    old = t && ((u32)t >> 24) == 0x8e ? t[0x400 / 0x20] : 0;
    seen[who].vbr = vbr_get();
    seen[who].table = (u32)t;
    seen[who].old = old;
    if ((old >> 24) != 0x80)
        return;
    sr = sr_get();
    sr_set(sr | 0xf0);
    slot = &t[0x400 / 0x20];
    side_stock_tick = old;
    *slot = (u32)side_entry;
    sr_set(sr);
    hooked_by = who;
}

/* A task among the stock software's (as aastock's): what stage 3 could
 * not do on a bench 193 (2026-11-28: the RAM claimed, the tick not
 * hooked, why not recorded) it does once the stock software runs, and
 * it counts its rounds for a reader of this RAM. */
static void task(void)
{
    os_call(OS_DELAY, 3000, 0, 0);
    for (;;) {
        task_rounds++;
        if (diag_mark == RUNS && !off)
            hook(2);
        os_call(OS_DELAY, 1000, 0, 0);
    }
}

/* Stage 3. */
int diag_stage3(void)
{
    if (!known_build() || diag_mark != RUNS)
        return 0;
    stage3_pool = rom_call(4, 0, 0);
    stage3_calls++;
    if (stage3_pool < PHYS(_ram_end))
        return 0;
#ifndef NO_STAGE3_HOOK         /* for a test of the task's way alone */
    hook(1);
#endif
    return 0;
}

/* The two mailboxes, from the tick: set up when they are not as this
 * leaves them (the first time, and after the stock software has set
 * the controller up anew). */
static void mailboxes(void)
{
    if (setups && (REG16(MBIMR0) & (TX_BIT | RX_BIT)) == (TX_BIT | RX_BIT) && REG16(CAN_MB(RX_MB) + 0x10) >> 8 == 0x03
        && (REG16(CAN_MB(RX_MB) + 0x00) >> 2 & 0x7ff) >> 2 == 0x7f0 >> 2)
        return;
    /* No interrupt of these two mailboxes, whatever they hold. */
    REG16(MBIMR0) = REG16(MBIMR0) | TX_BIT | RX_BIT;
    REG16(CAN_MB(TX_MB) + 0x10) = 0x0000;          /* sends */
    REG16(CAN_MB(RX_MB) + 0x10) = 0x0700;          /* out of use while it changes */
    REG16(CAN_MB(RX_MB) + 0x00) = (u16)(0x7f0 << 2);
    REG16(CAN_MB(RX_MB) + 0x04) = (u16)(0x003 << 2); /* 0x7F0-0x7F3 */
    REG16(CAN_MB(RX_MB) + 0x10) = 0x0300;          /* receives */
    REG16(UMSR0) = RX_BIT;
    REG16(RXPR0) = RX_BIT;
    sending = 0;
    if (!setups++)
        out(RECORD, 0xb3, VERSION, sr_get(), 0, 0);
}

/* For programs brought in later (not yet): a line of text out. */
void side_log(const char *text)
{
    (void)text;
}
