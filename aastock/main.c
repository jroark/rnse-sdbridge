/* aastock: Android Auto in the stock software of the 193.
 *
 * Milestone 1, the take-over: a watcher in the stock software's tick
 * looks at the faceplate's keys as the stock software keeps them; MEDIA
 * held for a second and a half stops the stock software and starts the
 * viewer (../aaviewer, the program a loader disc starts today) from
 * its copy in flash behind this code.  The viewer's way out is a
 * restart of the unit, which brings the stock software back.
 *
 * What is the stock software's and differs from build to build is in
 * `builds` below, found in the emulator; a build that is not there is
 * left alone: the watcher is not hooked in, and the unit is the stock
 * unit. */
#include "aastock.h"

u32 vbr_get(void);
u32 sr_get(void);
void sr_set(u32 sr);
void stock_printf_at(u32 printf, const char *format, u32 a, u32 b);
void aa_tick_entry(void);
int os_call(int number, u32 a, u32 b, u32 c);     /* TRAPA #32: the stock OS */
u32 rom_call(int number, u32 a, u32 b);             /* TRAPA #62: the boot ROM */
void aa_jump(u32 first, u32 third, u32 stack) __attribute__((noreturn));
extern const u8 _viewer[];
static u32 be32(const u8 *p);

/* One build of the stock software: where it has what this program
 * uses of it (aastock/find/find.py finds them in a build's OS module). */
struct build {
    char os[8];     /* the OS module's version, at 0x80400206 */
    u32 printf;     /* its printf (rnse's Machine::known_printf) */
    u32 sd_read;    /* int (drive, sector, buffer, count): sectors of a card
                     * the stock software has started, through its own
                     * driver; drive 0 is the unit's slot 2.  0 = read */
    u32 sd_lock, sd_unlock, sd;     /* the SD driver's lock, and its state (shim.c) */
    u32 key_report, knob_report;    /* the faceplate driver's routines */
    u32 table;                      /* their words in its table (start.S patches them) */
};
static const struct build builds[] = {
    /* V57510AA (aastock/find/find.py) */
    { "V57510AA", 0x8067b886, 0x80653598, 0x80653b44, 0x80653b10, 0x8ead1118, 0x805fb0cc, 0x805fb148, 0x8054ea10 },
    /* V5751050 (aastock/find/find.py): the same places */
    { "V5751050", 0x8067b886, 0x80653598, 0x80653b44, 0x80653b10, 0x8ead1118, 0x805fb0cc, 0x805fb148, 0x8054ea10 },
};
/* start.S and shim.c have these as constants: every build above must
 * have them where they are. */
#define SAME(b) ((b)->sd_lock == 0x80653b44 && (b)->sd_unlock == 0x80653b10 && (b)->sd == 0x8ead1118 && (b)->key_report == 0x805fb0cc \
                 && (b)->knob_report == 0x805fb148 && (b)->table == 0x8054ea10)
#define OS_VERSION 0x80400206
/* The faceplate's keys: bit numbers from bit 0 of the first byte, as
 * rnse's src/dev/panel.rs has them. */
#define KEY_MEDIA 6
#define KEY_DISPLAY 13      /* opens and closes the display: always the stock software's */
#define KEY_CD_EJECT 31     /* so is this */
#define HOLD_MS 1500
#define SHOW_MS 250
#ifndef TASK_ID
#define TASK_ID 0x5d
#endif
#ifndef VIEWER_PRIORITY
#define VIEWER_PRIORITY 60
#endif

extern u32 _data_load[], _data_start[], _data_end[], _bss_end[], _ram_end[];
#define MARK 0x41415354     /* "AAST": the RAM is ours and set up */
#define RUNS 0x41415255     /* "AARU": and the tick is hooked */

u32 aa_mark, aa_sp, aa_stock_tick, pool_was, pool_now;
u8 aa_stack[8192];
static const struct build *build;
static u32 fired;
static volatile u32 now_ms, toggle;
u8 aa_key_state[6];         /* the keys as the faceplate last reported them */
static u8 key_latch[6];     /* those that went down while Android Auto was in front */

/* The stock software's table of interrupt handlers, as its interrupt
 * entry (VBR + 0x600) finds it: a literal into r1 and then the handler
 * with mov.l @(r0, r1), r3. */
static u32 *table(void);
u32 *aa_table(void)
{
    u32 *t = aa_mark == RUNS ? table() : 0;
    return t && ((u32)t >> 24) == 0x8e ? t : 0;
}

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

/* The black box's events (box.c, a build with BOX): 1 the task runs
 * (value: the tasks' descriptions' answers), 2 the tick's hook is tried
 * (the table), 3 it is in (the stock handler), 4 before the stock
 * printf (the format), 5 behind it, 6 a report of the keys (its first
 * four bytes; the first three), 7 one of the knobs, 8 the viewer's
 * task behind its wait, 9 where the pool stood, 10 where it stands
 * behind the claim, 11 CCR, 12 MMUCR. */
void say(const char *format, u32 a, u32 b)
{
    if (build) {
        box_event(4, (u32)format);
        stock_printf_at(build->printf, format, a, b);
        box_event(5, (u32)format);
    }
}

static const struct build *find_build(void)
{
    u32 i, j;
    for (i = 0; i < sizeof builds / sizeof builds[0]; i++) {
        for (j = 0; j < 8 && REG8(OS_VERSION + j) == (u8)builds[i].os[j]; j++)
            ;
        if (j == 8)
            return SAME(&builds[i]) ? &builds[i] : 0;
    }
    return 0;
}

/* The RAM, at stage 2 (aa_stage2).  The stock modules claim theirs
 * there from the boot ROM's pool 0 (service 4 says where it stands, 5
 * moves it; the OS's heap is made later of what is left: rnse's
 * docs/boot-rom.md and docs/hardware-193.md, "Main software"), and this
 * runs behind APFM's own functions of that stage.  The program is
 * linked for RAM a little above where the pool then stands; if the pool
 * stands above it or far below, or the stock software is a build this
 * program does not know, nothing is claimed, the mark is not set, and
 * nothing more is done: the unit is the stock unit.
 *
 * Measured on a bench 193 with aastock/diag.c (software 1050,
 * 2026-11-28): a claim at stage 1 does not hold (the operating
 * system's own pool header was in the claimed RAM afterwards), the
 * pool at stage 2 stands at 0x0caf0fe8, a task described there runs,
 * and the third stage is not called at all.  So there is no stage 1 or
 * 3 here, and the tick is hooked by the task (hook_tick). */
/* (This, and what it calls, is in flash: link.ld.  The rest of the
 * program is in the RAM only when the loops here are through, so they
 * must be loops and not calls of memcpy and memset; and the code among
 * what is copied is written back from the data cache, line by line,
 * before any of it is run: the processor reads its instructions past
 * that cache.) */
__attribute__((optimize("no-tree-loop-distribute-patterns")))
static int claim(void)
{
    const struct build *b = find_build();
    u32 at, *from = _data_load, *to = _data_start, line;
    if (!b)
        return 0;
    at = rom_call(4, 0, 0);
    if (at > PHYS(_data_start) || PHYS(_data_start) - at >= 0x100000)
        return 0;
    rom_call(5, 0, PHYS(_ram_end));
    while (to < _data_end)
        *to++ = *from++;
    while (to < _bss_end)
        *to++ = 0;
    for (line = (u32)_data_start & ~31u; line < (u32)_data_end; line += 32)
        __asm__ volatile("ocbwb @%0" : : "r"(line));
    build = b;
    pool_was = at;
    pool_now = rom_call(4, 0, 0);       /* for the black box: whether the boot ROM took it */
    aa_mark = MARK;
    return 1;
}

/* The viewer's image behind this program: its length, then the image
 * as rnse-sdk's build.sh writes it, linked for VIEWER_LOAD + 0x80 (the
 * loader's place, where a loader disc puts it too). */
#define VIEWER_LOAD 0x09b60000
static void take_over(void)
{
    u32 n = (u32)_viewer[0] << 24 | _viewer[1] << 16 | _viewer[2] << 8 | _viewer[3];
    const u8 *from = _viewer + 4;
    u8 *to = (u8 *)(0xa0000000 | (VIEWER_LOAD + 0x80));     /* uncached */
    u32 i;
    sr_set(sr_get() | 0x100000f0);                          /* BL, mask 15 */
    for (i = 0; i < n; i++)
        to[i] = from[i];
    aa_jump(REG32(to), REG32(to + 8), 0x8c000000 - 16);
}

/* The keys between the faceplate and the stock software (V57510AA;
 * the patches in start.S).
 *
 * The faceplate driver has a routine for each kind of message.  The one
 * for a report of the keys (STOCK_KEY_REPORT: six bytes) compares it
 * with the last, tells the stock software of keys gone down, keeps it
 * for those who ask what is down now, and sends it on to the user
 * interface's task.  The one for the knobs (STOCK_KNOB_REPORT: the
 * volume knob's detents in the first byte, the select knob's in the
 * third, each with bit 7 for one direction) adds them up for the same.
 *
 * Patched, the driver calls aa_key_report and aa_knob_report, which
 * change the report and hand it to the stock routine: what the stock
 * software is to know of.  MEDIA is kept from it while it is down; let
 * go within HOLD_MS it was the stock software's key after all: the
 * report that takes it back shows it down instead, and SHOW_MS later
 * the task hands the stock routine a report of its own without it.
 * Held for HOLD_MS it is ours (aa_tick).  While Android Auto is in
 * front the stock software is shown no key but those that open the
 * display and eject the disc, and the select knob stands still for it;
 * the volume knob is always its own. */
#define STOCK_KEY_REPORT ((int (*)(u8 *))0x805fb0cc)
#define STOCK_KNOB_REPORT ((int (*)(u8 *))0x805fb148)
#define BIT(keys, k) ((keys)[(k) / 8] & (1 << ((k) % 8)))
/* The function keys beside the display (RADIO, NAME, TEL, NAV, INFO in
 * the report's first byte, CAR and SETUP in its second) are the stock
 * software's whatever is in front: one of them pressed while Android
 * Auto is brings the stock screens back and is the stock software's
 * key like any other (the user's wish, 2026-11-29); so is MEDIA let go
 * before HOLD_MS.  MEDIA held brings Android Auto in front again. */
#define FUNCTION_0 0xae
#define FUNCTION_1 0xc0
static volatile u32 to_stock;       /* the task's to do: the stock screens in front */
static u32 media_down, media_since, media_long;
static volatile u32 media_up_due, media_up_at;
volatile int aa_knob;       /* the select knob's detents while Android Auto is in front */

/* Every tick of the stock software (1 ms), before its own handler. */
void aa_tick(u32 *sp)
{
    now_ms++;
    box_tick(sp);
    if (fired)
        return;
#ifdef AA_BESIDE
    beside_tick();
    aa_sound_tick();
    aa_wheel_tick();
#endif
    if (media_down && !media_long && now_ms - media_since >= HOLD_MS) {
        media_long = 1;
#ifdef AA_BESIDE
        toggle = 1;                 /* the task's to do */
#else
        fired = 1;
        say("aastock: MEDIA held, the viewer takes over\n", 0, 0);
        take_over();
#endif
    }
}

/* What the stock software is shown of the keys in aa_key_state. */
static void for_stock(u8 *keys)
{
    int i;
    for (i = 0; i < 6; i++)
        keys[i] = aa_key_state[i];
    if (beside_front() && !to_stock)
        for (i = 0; i < 6; i++)
            keys[i] &= i == KEY_DISPLAY / 8 ? 1 << (KEY_DISPLAY % 8) : i == KEY_CD_EJECT / 8 ? 1 << (KEY_CD_EJECT % 8) : 0;
    keys[KEY_MEDIA / 8] &= ~(1 << (KEY_MEDIA % 8));
}

int aa_key_report(u8 *keys)
{
    int i, tap = 0;
#ifdef AA_BOX
    static u32 said;
    if (said < 3 && ++said)
        box_event(6, be32(keys));
#endif
    if (aa_mark != RUNS || fired)
        return STOCK_KEY_REPORT(keys);
    if (beside_front() && ((keys[0] & ~aa_key_state[0] & FUNCTION_0) || (keys[1] & ~aa_key_state[1] & FUNCTION_1)))
        to_stock = 1;
    for (i = 0; i < 6; i++) {
        if (beside_front() && !to_stock)
            key_latch[i] |= keys[i] & ~aa_key_state[i];
        aa_key_state[i] = keys[i];
    }
    media_up_due = 0;               /* this report says all there is to say */
    if (BIT(keys, KEY_MEDIA)) {
        if (!media_down) {
            media_long = 0;
            media_since = now_ms;
            media_down = 1;
        }
    } else if (media_down) {
        media_down = 0;
        tap = !media_long;
        if (tap && beside_front())
            to_stock = 1;
    }
    for_stock(keys);
    if (tap) {
        keys[KEY_MEDIA / 8] |= 1 << (KEY_MEDIA % 8);
        media_up_at = now_ms + SHOW_MS;
        media_up_due = 1;
    }
    return STOCK_KEY_REPORT(keys);
}

int aa_knob_report(u8 *knobs)
{
#ifdef AA_BOX
    static u32 said;
    if (said < 1 && ++said)
        box_event(7, be32(knobs));
#endif
    if (aa_mark == RUNS && !fired && beside_front()) {
        aa_knob += knobs[2] & 0x80 ? (knobs[2] & 0x7f) : -(int)(knobs[2] & 0x7f);
        knobs[2] = 0;
    }
    return STOCK_KNOB_REPORT(knobs);
}

/* For the viewer (shim.c): a key down, a key gone down since it was
 * last asked about, the select knob's detents since then; all only
 * while Android Auto is in front, and never MEDIA. */
int aa_key(int key)
{
    return beside_front() && !to_stock && key != KEY_MEDIA && key < 48 && BIT(aa_key_state, key) != 0;
}

int aa_key_pressed(int key)
{
    int was;
    if (key >= 48)
        return 0;
    was = BIT(key_latch, key) != 0;
    key_latch[key / 8] &= ~(1 << (key % 8));
    return was && key != KEY_MEDIA;
}

int aa_knob_take(void)
{
    int n = aa_knob;
    aa_knob -= n;
    return n;
}

u32 aa_millis(void)
{
    return now_ms;
}

/* From the task, every 20 ms: the short MEDIA let go for the stock
 * software. */
static void keys_task(void)
{
    u8 keys[8];
    if (media_up_due && (int)(now_ms - media_up_at) >= 0) {
        media_up_due = 0;
        for_stock(keys);
        STOCK_KEY_REPORT(keys);
    }
}

#ifdef AA_BESIDE
/* The stock software parked.  Behind Android Auto its screens go on,
 * and one of them does not keep still: the navigation's with no disc of
 * its own in the drive, which sets the display's planes anew every five
 * seconds for as long as it is shown (seen on a bench 193 and in the
 * emulator, 2026-11-29; its radio and settings screens do not).  Each
 * time is put right within a millisecond (beside.c), and now and then
 * the display catches it all the same: a flash of the stock screen.
 *
 * So when the planes have been set anew four times within half a
 * minute, seconds apart, with Android Auto in front, the stock software is given a
 * key of its own that takes it out of the navigation: CAR, pressed and
 * let go, by reports of this program's as the short MEDIA is.  (In the
 * emulator CAR, TEL, MEDIA and RADIO end it, SETUP, INFO and NAME do
 * not: those are shown over the navigation, which goes on behind
 * them.  CAR changes nothing of the sound.)  When MEDIA held brings
 * its screens back it is given NAV, the screen it was on; a function
 * key pressed instead is that key's screen anyway. */
#define KEY_CAR 15
#define KEY_NAV 2
static u32 parked, park_key, park_step, park_at, park_from, park_count, park_times, park_last;

static void park_press(u32 key)
{
    park_key = key;
    park_step = 1;
    park_at = now_ms;
}

static void park_task(void)
{
    u8 keys[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    if (park_step == 1) {
        keys[park_key / 8] = (u8)(1 << (park_key % 8));
        STOCK_KEY_REPORT(keys);
        park_step = 2;
        park_at = now_ms;
    } else if (park_step == 2 && now_ms - park_at >= 200) {
        STOCK_KEY_REPORT(keys);
        park_step = 0;
    }
    /* The navigation's way of doing it: again and again, seconds apart.
     * (A change of the stock software's screen sets the planes anew
     * too, several times within a second, and so does its start: those
     * are one time each here, and nothing is looked at in the unit's
     * first half minute.)  Four times within half a minute, each two
     * seconds or more after the one before. */
    if (!beside_front() || parked || park_step || now_ms < 30000) {
        park_from = now_ms;
        park_count = beside_resets();
        park_times = 0;
        return;
    }
    if (beside_resets() != park_count) {
        park_count = beside_resets();
        if (now_ms - park_last >= 2000)
            park_times++;
        park_last = now_ms;
    }
    if (now_ms - park_from >= 30000) {
        park_from = now_ms;
        park_times = 0;
    } else if (park_times >= 4) {
        park_times = 0;
        parked = 1;
        say("aastock: the stock software's screen does not keep still: CAR for it\n", 0, 0);
        park_press(KEY_CAR);
    }
}
#endif

/* The stock OS's services (TRAPA #32), as the stock module APFM uses
 * them for its own task REX_TSK. */
#define OS_DELAY 10         /* (time) */
#define OS_TASK 30          /* (description): a task to start with the others */
struct os_task {
    u16 id;
    u32 entry;
    u16 priority;
    u32 stack, stack_size, zero;
    u16 x63, x2;
};
static u8 task_stack[0x4000];
static u32 stage2_answer;

/* The bridge (../src/volume.c) is a card whose file AALINK.BIN begins
 * at this sector, with how things stand in its first (../aaviewer/aalink.h). */
#define BRIDGE_SLOT 0
#define AALINK_SECTOR 16801
#define AALINK_CTL_MAGIC 0x41414c43u
#define AALINK_PHONE 0x0001
static u8 sector[512] __attribute__((aligned(32)));
static u32 bridge_seen;

static u32 be32(const u8 *p)
{
    return (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static void hook_tick(void);

/* Our task among the stock software's.  Twice a second it asks the
 * bridge, through the stock driver, whether a phone is there. */
static void task(void)
{
    int (*sd_read)(int, int, void *, int) = (int (*)(int, int, void *, int))build->sd_read;
    u32 round = 0;
    (void)sd_read;
#ifdef AA_TASK_WAIT                     /* a trial: the stock software's start first, as aastock/diag.c */
    os_call(OS_DELAY, AA_TASK_WAIT, 0, 0);
#endif
    box_event(1, stage2_answer);
    box_event(9, pool_was);
    box_event(10, pool_now);
    box_event(11, REG32(0xff00001c));   /* the caches' control register, as the stock software has it */
    box_event(12, REG32(0xff000010));   /* and the MMU's */
    hook_tick();
    for (;;) {
        os_call(OS_DELAY, 20, 0, 0);
        if (aa_mark != RUNS) {
            if (++round % 50 == 0)
                hook_tick();        /* the table was not there yet: once a second */
            continue;
        }
        keys_task();
#ifdef AA_SOURCE_PROBE              /* the emulator only: what the stock routine at AA_SOURCE_PROBE sends for each code */
        {
            static u32 n;
            if (now_ms > 25000 && now_ms / 3000 != n) {
                n = now_ms / 3000;
                say("aastock: probe %d\n", n - 8, 0);
                ((void (*)(int))AA_SOURCE_PROBE)((int)(n - 8));
            }
        }
#endif
#ifdef AA_BESIDE
        if (toggle) {
            toggle = 0;
            to_stock = 0;
            beside_show(!beside_front());
            if (!beside_front() && parked) {
                parked = 0;
                park_press(KEY_NAV);        /* back to the screen it was on */
            }
        }
        if (to_stock) {
            if (beside_front())
                beside_show(0);
            to_stock = 0;
            parked = 0;                     /* the key pressed is its screen now */
        }
        park_task();
        beside_task();
        continue;
#endif
        if (++round % 25)
            continue;
        if (fired || sd_read(BRIDGE_SLOT, AALINK_SECTOR, sector, 1) != 0 || be32(sector) != AALINK_CTL_MAGIC) {
            bridge_seen = 0;
            continue;
        }
        if (!bridge_seen++)
            say("aastock: the bridge is in slot 2 (flags %04x)\n", sector[20] << 8 | sector[21], 0);
        if (sector[21] & AALINK_PHONE) {
            fired = 1;
            say("aastock: a phone at the bridge, the viewer takes over\n", 0, 0);
            take_over();
        }
    }
}

void aa_sleep(u32 ms)
{
    os_call(OS_DELAY, ms, 0, 0);
}

int aa_sd_read(int slot, u32 sector, void *buf, u32 count)
{
    return ((int (*)(int, int, void *, int))build->sd_read)(slot, (int)sector, buf, (int)count);
}

#ifdef AA_BESIDE
/* The viewer (../aaviewer, on shim.c), a task below the stock
 * software's: it runs when they leave the processor alone. */
int viewer_main(void);
static u8 viewer_stack[0x10000];
static void viewer_task(void)
{
    os_call(OS_DELAY, 3000, 0, 0);      /* the stock software's start first */
    box_event(8, 0);
#ifndef AA_NOVIEWER                     /* a trial of the start alone */
    viewer_main();
#endif
    for (;;)
        os_call(OS_DELAY, 1000, 0, 0);
}
#endif

/* Stage 2: the RAM, and the tasks' descriptions for the OS to start
 * with its own.  (Nothing is said here: the stock software's printf is
 * for when it runs; the task says it.) */
int aa_stage2(void)
{
    static struct os_task t;
    int r;
    if (!claim())
        return 0;
    t.id = TASK_ID;
    t.entry = (u32)task;
    t.priority = 16;
    t.stack = (u32)task_stack;
    t.stack_size = sizeof task_stack;
    t.x63 = 63;
    t.x2 = 2;
    r = os_call(OS_TASK, (u32)&t, 0, 0);
    stage2_answer = 0x1000 + r;
#if defined(AA_BESIDE) && !defined(AA_ONE_TASK)    /* (a trial without the viewer's task) */
    {
        static struct os_task v;
        v.id = TASK_ID + 1;
        v.entry = (u32)viewer_task;
        v.priority = VIEWER_PRIORITY;
        v.stack = (u32)viewer_stack;
        v.stack_size = sizeof viewer_stack;
        v.x63 = 63;
        v.x2 = 2;
        stage2_answer += 0x100 * os_call(OS_TASK, (u32)&v, 0, 0);
    }
#endif
    return 0;
}

/* From the task, once the stock software runs: in front of its tick
 * handler, with interrupts held off for the two instructions that
 * takes.  Nothing is hooked while the table or the handler in it are
 * not where and what the stock software's are known to be. */
static void hook_tick(void)
{
    u32 *t, sr;
    if (aa_mark != MARK)
        return;
    t = table();
    box_event(2, (u32)t);
    if (!t || ((u32)t >> 24) != 0x8e || (t[0x400 >> 5] >> 24) != 0x80) {
        say("aastock: no tick handler to hook (table %08x)\n", (u32)t, 0);
        return;
    }
    sr = sr_get();
    sr_set(sr | 0xf0);
    aa_stock_tick = t[0x400 >> 5];
    t[0x400 >> 5] = (u32)aa_tick_entry;
    aa_mark = RUNS;
    sr_set(sr);
    box_hook(t);
    box_event(3, aa_stock_tick);
    say("aastock: the pool stood at %08x, the tasks' descriptions were answered %x\n", pool_was, stage2_answer - 0x1000);
    say("aastock: started (tick handler %08x, viewer %d bytes)\n", aa_stock_tick, (u32)_viewer[0] << 24 | _viewer[1] << 16 | _viewer[2] << 8 | _viewer[3]);
}
