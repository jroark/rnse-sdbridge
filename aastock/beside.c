/* aastock, milestone 2: Android Auto beside the stock software.
 *
 * The picture: a plane of the display unit that the stock software
 * leaves out of use (it shows 1, 2, 3, 6, 7 and 8; rnse's
 * docs/hardware-193.md, "Display unit"), with a surface in this
 * program's RAM, over the whole screen and put in front of the others
 * through the plane priority register while
 * Android Auto is in front.  The stock software goes on drawing its
 * own planes behind it and writes that register when its screens
 * change; the tick puts the plane back in front within a millisecond. */
#include "aastock.h"

#define DU 0xfff80000
#define DPPR (DU + 0x18)
#define PLANE(n) (DU + 0x100 * (n))
#define OURS 4                      /* the plane, 1 to 8 */
#define STRIDE BESIDE_STRIDE
#define LINES 496
#define LOST_MS 3000
#define MODE 0x04004002

static u16 surface[STRIDE * LINES] __attribute__((aligned(32)));
static u32 front, plane_set;
static volatile u32 put_back, put_back_from, set_again, set_again_mode;
/* The viewer's own picture buffer (YCbCr, 832 x 496 with the picture at
 * 16, 8: ../aaviewer's show_yuv) in the place of the surface, while it
 * draws its pictures so: its physical address, the plane's mode for it
 * and the word at +0x4c; 0 = the surface. */
static volatile u32 yuv_at, yuv_mode, yuv_4c;
static volatile u32 picture, picture_seen, gone;

/* The priority register with our plane in front (lowest nibble), or,
 * `in` 0, with it out of use behind the others: the others keep their
 * order. */
static u32 priority(u32 v, int in)
{
    u32 out = 0, n = in ? 1 : 0, i;
    for (i = 0; i < 8; i++) {
        u32 nib = v >> (4 * i) & 15;
        if ((nib & 7) == OURS - 1)
            continue;
        out |= nib << (4 * n++);
    }
    return in ? out | (8 | (OURS - 1)) : out | (u32)(OURS - 1) << 28;
}

/* Our plane: the whole screen, as the stock software has its main
 * plane when that fills it (800 x 496 of a surface 832 wide, 16 bits a
 * pixel: read from a bench unit, rnse's docs/hardware-193.md, "On the
 * bench 193"); the registers the stock software's size and position
 * do not say are as rnse-sdk's src/hw193.c sets them for its own. */
static void plane_setup(void)
{
    u32 yuv = yuv_at, at = yuv ? yuv : PHYS(surface);
    /* ARGB 1555 with no transparent colour (bit 14).  With one, 0x8000,
     * which no pixel here is, a bench 193 showed the stock software's
     * screens through the picture (2026-11-29). */
    REG32(PLANE(OURS) + 0x00) = yuv ? yuv_mode : MODE;
    REG32(PLANE(OURS) + 0x04) = STRIDE;
    REG32(PLANE(OURS) + 0x08) = 0xff;
    REG32(PLANE(OURS) + 0x10) = 800;
    REG32(PLANE(OURS) + 0x14) = yuv ? LINES - 8 : LINES;
    REG32(PLANE(OURS) + 0x18) = 0;
    REG32(PLANE(OURS) + 0x1c) = 0;
    REG32(PLANE(OURS) + 0x20) = at;
    REG32(PLANE(OURS) + 0x24) = at;
    REG32(PLANE(OURS) + 0x28) = at;
    REG32(PLANE(OURS) + 0x30) = yuv ? 16 : 0;
    REG32(PLANE(OURS) + 0x34) = yuv ? 8 : 0;
    REG32(PLANE(OURS) + 0x38) = 0x3ff0;
    REG32(PLANE(OURS) + 0x3c) = 0x0fff;
    REG32(PLANE(OURS) + 0x40) = 0;
    REG32(PLANE(OURS) + 0x44) = 0;
    REG32(PLANE(OURS) + 0x48) = 0x8000;         /* the transparent colour: one never drawn */
    REG32(PLANE(OURS) + 0x4c) = yuv ? yuv_4c : 0;
    REG32(PLANE(OURS) + 0x50) = 0x400;
    plane_set = 1;
}

/* A faster look than the tick's.  The stock software sets its planes
 * anew whenever a screen of its own changes behind ours (its
 * navigation asking for its disc does, every five seconds), and what
 * the display unit shows of that depends on whether a picture begins
 * before the planes are put right: a millisecond (the tick) let its
 * screens flash through every few minutes on a bench 193 (2026-11-29).
 * So while Android Auto is in front, and only then, timer 1 of the
 * processor's three, which the stock software does not use (off, its
 * interrupt's priority 0), interrupts every 100 us to do the tick's
 * look: its handler in the stock software's table like the tick's
 * (INTEVT 0x420, with the mask its entry gives the handler, the byte
 * at 0x8e8d0600 + INTEVT / 32, at 15), priority 5, below the tick's 7.
 * The timer runs on the peripheral clock / 4 as the tick's does (12.5
 * MHz: the tick's constant is 12487). */
#define TMU 0xffd80000
#define TSTR (TMU + 0x04)
#define TCOR1 (TMU + 0x14)
#define TCNT1 (TMU + 0x18)
#define TCR1 (TMU + 0x1c)
#define IPRA 0xffd00004
#define FAST_SLOT (0x420 >> 5)
#define FAST_MASKS 0x8e8d0600
u32 aa_fast_sp;
u8 aa_fast_stack[1024];
void aa_fast_entry(void);
u32 sr_get(void);
void sr_set(u32 sr);
static u32 fast_runs, fast_old;
static u8 fast_old_mask;
void beside_tick(void);

void beside_fast(void)
{
    REG16(TCR1) = 0x0020;           /* the underflow taken note of, its interrupt left on */
    beside_tick();
}

static void fast(int on)
{
    u32 *t = aa_table(), sr;
#ifndef AA_FAST
    /* NOT IN USE: in the emulator the timer underflowed and its
     * interrupt never came (IPRA read 0 here and the write put the
     * tick's own priority at 0 for a while); the 193's interrupt
     * controller is another block as well (0xff804000, rnse's
     * docs/hardware-193.md), with a mask of its own for each source.
     * Nothing for a unit until that is known. */
    (void)on;
    (void)sr;
    (void)t;
    return;
#else
    if (!t || (on != 0) == (fast_runs != 0))
        return;
    sr = sr_get();
    sr_set(sr | 0xf0);
    REG8(TSTR) = REG8(TSTR) & ~2;
    if (on) {
        fast_old = t[FAST_SLOT];
        fast_old_mask = REG8(FAST_MASKS + FAST_SLOT);
        t[FAST_SLOT] = (u32)aa_fast_entry;
        REG8(FAST_MASKS + FAST_SLOT) = 0xf0;
        REG32(TCOR1) = 1249;
        REG32(TCNT1) = 1249;
        REG16(TCR1) = 0x0020;
        REG16(IPRA) = (u16)((REG16(IPRA) & ~0x0f00) | 0x0500);
        REG8(TSTR) = REG8(TSTR) | 2;
        fast_runs = 1;
    } else {
        REG16(TCR1) = 0;
        REG16(IPRA) = (u16)(REG16(IPRA) & ~0x0f00);
        t[FAST_SLOT] = fast_old;
        REG8(FAST_MASKS + FAST_SLOT) = fast_old_mask;
        fast_runs = 0;
    }
    sr_set(sr);
    box_event(18, (u32)on << 16 | REG16(IPRA));     /* the black box: on or off, and the priorities as they are */
#endif
}

/* From the tick, every millisecond. */
void beside_tick(void)
{
    u32 v;
    if (!front || !plane_set)
        return;
    v = REG32(DPPR);
    if ((v & 15) != (8 | (OURS - 1))) {
        REG32(DPPR) = priority(v, 1);
        put_back++;                 /* for the black box (beside_task says it) */
        put_back_from = v;
    }
    /* And our plane as it is to be.  On a bench 193 the stock software
     * set every plane's registers anew, ours to nothing, and the order
     * with them, every five seconds or so while Android Auto was in
     * front (2026-11-29): with the plane put right only by the task,
     * 20 ms later, its own screens showed for a frame now and then. */
    v = yuv_at;
    if (REG32(PLANE(OURS) + 0x00) != (v ? yuv_mode : MODE) && v == yuv_at) {
        set_again_mode = REG32(PLANE(OURS) + 0x00);
        set_again++;
        plane_setup();
    }
}

/* From the viewer: its picture is in the buffer at `at` (physical),
 * to be shown with that mode; or, `at` 0, the surface again.  The
 * buffer changes with every picture (the viewer has two): then only
 * the plane's three words for it are written. */
void beside_yuv(u32 at, u32 mode, u32 word_4c)
{
    u32 was = yuv_at;
    yuv_mode = mode;
    yuv_4c = word_4c;
    yuv_at = at;
    if (plane_set && at && was && REG32(PLANE(OURS) + 0x00) == mode) {
        REG32(PLANE(OURS) + 0x20) = at;
        REG32(PLANE(OURS) + 0x24) = at;
        REG32(PLANE(OURS) + 0x28) = at;
    } else if (plane_set && at != was) {
        plane_setup();
    }
    if (at)
        beside_picture();
}

/* For whoever draws into the surface (shim.c): it is drawn to through
 * the processor's cache, which the display unit does not see; the task
 * writes it back (beside_task). */
static volatile u32 surface_drawn;

u16 *beside_surface(void)
{
    surface_drawn = 1;
    return surface;
}

/* The viewer has drawn one of the phone's pictures.  The first of a
 * session brings Android Auto in front by itself (the task does it:
 * beside_task). */
void beside_picture(void)
{
    picture = 1;
}

/* From the housekeeping task, every 20 ms.  The stock software sets
 * every plane's registers when it starts its display (ours to nothing):
 * a plane that is no longer as plane_setup left it is set up again. */
void beside_task(void)
{
    {
        u32 yuv = yuv_at;
        if (front && (REG32(PLANE(OURS) + 0x00) != (yuv ? yuv_mode : MODE) || REG32(PLANE(OURS) + 0x20) != (yuv ? yuv : PHYS(surface))
                      || REG32(PLANE(OURS) + 0x10) != 800) && yuv == yuv_at) {
            set_again_mode = REG32(PLANE(OURS) + 0x00);
            set_again++;
            plane_setup();
        }
    }
    /* The black box (events 13 and 14, once a second at most): how
     * often the stock software put its own planes in front and what it
     * wrote, and how often it changed our plane. */
    {
        static u32 said_back, said_again, n;
        if (++n % 50 == 0) {
            if (put_back != said_back) {
                said_back = put_back;
                box_event(13, put_back_from);
                box_event(15, said_back);
            }
            if (set_again != said_again) {
                said_again = set_again;
                box_event(14, set_again_mode);
                box_event(16, said_again);
            }
        }
    }
    /* A bridge that was read and has gone silent (its power, its
     * cable): the last picture would stand there for good.  The stock
     * screens come back, and the next picture brings Android Auto in
     * front again. */
    if (aa_bridge_lost(LOST_MS)) {
        picture = picture_seen = 0;
        if (front) {
            say("aastock: nothing from the bridge for %u ms\n", LOST_MS, 0);
            beside_show(0);
        }
    }
    aa_sound_task();
    if (surface_drawn) {
        u32 line = (u32)surface & ~31u, end = (u32)surface + sizeof surface;
        surface_drawn = 0;
        for (; line < end; line += 32)
            __asm__ volatile("ocbwb @%0" : : "r"(line));
    }
    if (gone) {
        gone = 0;
        picture = picture_seen = 0;
        if (front)
            beside_show(0);
    }
    if (picture && !picture_seen) {
        picture_seen = 1;
        if (!front)
            beside_show(1);
    }
}

/* From the viewer, whenever it has read the bridge's state: a phone
 * in the session, or none.  A phone that leaves takes Android Auto
 * from the front, and the next one's first picture brings it back;
 * within one session it comes in front by itself once, so that whoever
 * sent it away with MEDIA held keeps the stock screens. */
void aa_phone(int there)
{
    static int was = -1;
    if (there == was)
        return;
    was = there;
    say("aastock: %s\n", (u32)(there ? "a phone at the bridge" : "no phone at the bridge"), 0);
    if (!there)
        gone = 1;                   /* the task's to do */
}

/* How often the stock software has set our plane anew while Android
 * Auto was in front (main.c's park_task). */
u32 beside_resets(void)
{
    return set_again;
}

int beside_front(void)
{
    return front;
}

/* Android Auto in front, or the stock software's screens. */
void beside_show(int on)
{
    if (on && !plane_set)
        plane_setup();
    front = on;
    fast(on);
    if (!on)
        REG32(DPPR) = priority(REG32(DPPR), 0);
    aa_sound(on);
    say(on ? "aastock: Android Auto in front (priority %08x)\n" : "aastock: the stock screens in front (priority %08x)\n", REG32(DPPR), 0);
}
