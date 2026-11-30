/* aastock, milestone 2: the kit under the viewer, on the stock OS.
 *
 * ../aaviewer is a program of rnse-sdk's: it brings the unit up itself
 * and has it to itself.  Here it runs as a task among the stock
 * software's (main.c), and this file is what it gets in the place of
 * the kit's hardware layer: the bridge through the kit's SD code in
 * turns with the stock driver (below), its picture
 * on our plane (beside.c), keys and the select knob as main.c takes
 * them from the faceplate driver while Android Auto is in front, time
 * from the stock tick.  What the stock software keeps for itself is
 * answered as absent: the CD drive, CAN, the display's motor, the
 * loader.  Sound is not there yet (the viewer goes on without an
 * output).  The kit's files that touch no hardware are linked as they
 * are (common.c, heap.c, sd.c for its FAT code, libgcc.S). */
#include <rnse.h>
#include "aastock.h"

const int screen_width = 800, screen_height = 480;
void (*display_idle)(void);
void (*loader_leave)(void);
void (*loader_return_via)(int status);
int panel_return_to_loader;
int radio_answered;
void (*car_other)(u16 id, const u8 *data, int len);

void board_init(void) {}
void cache_setup(u32 ccr) { (void)ccr; }

/* Time. */
u32 millis(void) { return aa_millis(); }
u32 micros(void) { return aa_millis() * 1000; }
void cpu_idle(void) { aa_sleep(1); }

/* The console: a line at a time into the stock software's log. */
void console_putc(char c)
{
    static char line[120];
    static u32 n;
    if (c != '\n' && n < sizeof line - 1) {
        line[n++] = c;
        return;
    }
    line[n] = 0;
    n = 0;
    box_text(line);
    say("%s\n", (u32)line, 0);
}

/* The picture: the viewer's 256 colours as the plane's 15 bits. */
static u16 pal555[256];

void screen_palette(int index, u8 r, u8 g, u8 b)
{
    pal555[index & 255] = (u16)((r >> 3) << 10 | (g >> 3) << 5 | b >> 3);
}

void screen_pixel(int x, int y, u8 colour)
{
    if ((unsigned)x < 800 && (unsigned)y < 480)
        beside_surface()[y * BESIDE_STRIDE + x] = pal555[colour];
}

void screen_blit(int x, int y, int w, int h, const u8 *pixels, int pitch)
{
    int i, j;
    if (x < 0 || y < 0 || x + w > 800 || y + h > 480)
        return;
    for (j = 0; j < h; j++) {
        u16 *out = beside_surface() + (y + j) * BESIDE_STRIDE + x;
        const u8 *in = pixels + j * pitch;
        for (i = 0; i < w; i++)
            out[i] = pal555[in[i]];
    }
    if (w >= 400)
        beside_picture();       /* the phone's picture: in front by itself, once */
}

/* The faceplate, as main.c has it while Android Auto is in front. */
void panel_init(void) {}
void panel_attach(void) {}
void (*panel_service_hook)(void);
void panel_service(void)
{
    if (panel_service_hook)
        panel_service_hook();       /* the viewer's look at the car's bus: the steering wheel below */
}
u32 panel_overruns;          /* the stock software's port: none of ours */
int panel_online(void) { return 1; }
int car_wheel(void);
static int wheel_is(int key)
{
    /* The wheel's seek keys (39 04 and 05: the kit's docs/car-bus.md) as
     * the faceplate's NEXT and PREV, as the kit has them. */
    int w = car_wheel();
    return (key == KEY_NEXT && w == 0x04) || (key == KEY_PREV && w == 0x05);
}
int panel_key(int key) { return aa_key(key) || wheel_is(key); }
int panel_pressed(int key)
{
    static u8 was[2];
    int i = key == KEY_NEXT ? 0 : key == KEY_PREV ? 1 : -1, now, edge = 0;
    if (i >= 0) {
        now = wheel_is(key);
        edge = now && !was[i];
        was[i] = (u8)now;
    }
    return aa_key_pressed(key) || edge;
}
int panel_knob(int knob) { return knob == KNOB_SELECT ? aa_knob_take() : 0; }
int panel_return_short(void) { return 0; }
int panel_return_held(void) { return 0; }
void panel_return_due(void) {}
int loader_active(void) { return 0; }
int display_state(void) { return 0; }
int display_position(void) { return 0; }

/* Cards.  The bridge is wired to the back of the unit's slot 2 with
 * no card in the slot: the stock software sees no card there and sends
 * the slot nothing (a bench 193, 2026-11-23), and with something in the
 * slot it would ask the bridge for four data lines for ever.  So the
 * bridge is the kit's to start and to read (src/hw193.c's sdhi_*, here
 * kit_sdhi_*), on the SD host the stock driver has for a card in the
 * other slot.  The two take turns as the stock driver's own tasks do:
 * it takes a semaphore (its number at STOCK_SD + 0x2ae, 5 s of
 * patience) around every operation and selects its slot in each; we
 * take the same one, put the host's registers as the kit left them,
 * and put the stock driver's back before letting go.  The slot select
 * stays ours: a change takes the host some 20 ms, and the stock driver
 * makes its own each time.  (V57510AA.) */
int kit_sdhi_start(int slot);
int kit_sdhi_read(u32 sector, void *buf);
int kit_sdhi_read_multi(u32 sector, u32 count, void *buf);
#define STOCK_SD S_SD
#define STOCK_SD_LOCK ((int (*)(int, int))S_SD_LOCK)
#define STOCK_SD_UNLOCK ((int (*)(int))S_SD_UNLOCK)
#define SDHI 0xff90a000
static const u8 host_regs[] = { 0x20, 0x22, 0x24, 0x26, 0x28, 0xb2, 0xd8, 0xf0, 0xfc };
static u16 ours[sizeof host_regs], stocks[sizeof host_regs];
static int slot = -1, sem;

static int host_take(int fresh)
{
    u32 i;
    sem = (s16)REG16(STOCK_SD + 0x2ae);
    if (sem <= 0 || STOCK_SD_LOCK(sem, 5000))
        return -1;
    for (i = 0; i < sizeof host_regs; i++)
        stocks[i] = REG16(SDHI + host_regs[i]);
    if (!fresh) {
        for (i = 0; i < sizeof host_regs; i++)
            REG16(SDHI + host_regs[i]) = ours[i];
        if ((REG16(SDHI + 0x02) & 1) != (slot & 1)) {
            REG16(SDHI + 0x02) = (u16)(slot & 1);
            aa_sleep(25);
        }
    }
    return 0;
}

static void host_give(void)
{
    u32 i;
    for (i = 0; i < sizeof host_regs; i++)
        ours[i] = REG16(SDHI + host_regs[i]);
    /* What our commands left in the status registers, before the stock
     * driver's interrupt is let at them again. */
    REG16(SDHI + 0x1c) = (u16)~0x0005;
    REG16(SDHI + 0x1e) = (u16)~0x837f;
    for (i = 0; i < sizeof host_regs; i++)
        REG16(SDHI + host_regs[i]) = stocks[i];
    STOCK_SD_UNLOCK(sem);
}

int sdhi_start(int which)
{
    int r;
    slot = -1;
    if (host_take(1))
        return -3;
    r = kit_sdhi_start(which);
    if (!r)
        slot = which;
    host_give();
    return r;
}

/* When the bridge last gave sectors (0: never, or not since it was
 * given up for lost): main.c puts the stock screens back in front of a
 * bridge that has gone silent. */
static volatile u32 answered_at, failing_since;

/* Silent is a bridge that is asked and does not answer; not one the
 * viewer has not asked for a while, with pictures to decode (on a bench
 * 193 it decoded for nine seconds on end, 2026-11-29, and was taken for
 * lost). */
static void aa_standby_wait(void);    /* below: the unit switched off */

static void answered(int r)
{
    if (!r) {
        answered_at = aa_millis() | 1;
        failing_since = 0;
    } else if (!failing_since) {
        failing_since = aa_millis() | 1;
    }
}

int sdhi_read(u32 sector, void *buf)
{
    int r;
    aa_standby_wait();
    if (slot < 0 || host_take(0))
        return -1;
    r = kit_sdhi_read(sector, buf);
    host_give();
    answered(r);
    return r;
}

int sdhi_read_multi(u32 sector, u32 count, void *buf)
{
    int r;
    aa_standby_wait();
    if (slot < 0 || host_take(0))
        return -1;
    r = kit_sdhi_read_multi(sector, count, buf);
    host_give();
    answered(r);
    return r;
}

int aa_bridge_lost(u32 ms)
{
    if (!answered_at || !failing_since || aa_millis() - failing_since < ms)
        return 0;
    answered_at = failing_since = 0;
    return 1;
}

/* The stock software's own. */
int cd_command(const u8 *command, void *buf, u32 len) { (void)command; (void)buf; (void)len; return -1; }
int cd_find(const char *name, u32 *sector, u32 *size) { (void)name; (void)sector; (void)size; return -1; }
int cd_read(u32 sector, u32 count, void *buf) { (void)sector; (void)count; (void)buf; return -1; }
void car_init(void) {}
/* No frames of the car's yet: the viewer's own reading of them
 * (car_poll_viewer, its panel_service_hook) finds none. */
/* The steering wheel's keys.  The car says which is held in its
 * message 0x5C3 (39 KK, or 3A KK from the other set of keys; KK 0 for
 * none: the kit's docs/car-bus.md), and the CAN controller is the stock
 * software's, which takes that message itself (its mailbox for 0x500 to
 * 0x5FF, with others).  So nothing is received here: the tick looks at
 * the controller's mailboxes that receive, and where one holds a frame
 * of 0x5C3 (the controller puts the identifier it took there) its two
 * bytes are the wheel's state.  A mailbox of this program's own for the
 * identifier might take the frame from the stock software's instead of
 * beside it.  The viewer gets a change of them as a frame received
 * (can_receive: its car_poll_viewer has the 3A set from that) and the
 * 39 set's key from car_wheel, only while Android Auto is in front.
 * (In the emulator; no car has sent it this yet.) */
#define STOCK_CAN 0xffdf0000u
#define STOCK_CAN_MB(n) (STOCK_CAN + 0x100 + 0x20 * (n))
static volatile u8 wheel_now[2], wheel_given[2], wheel_39;
static volatile u32 wheel_seen;

/* The unit switched off by its knob (standby: the screen dark, the
 * amplifier quiet, the stock software and this program running on).
 * The stock software says how it stands in its status message, 0x661,
 * once a second: the low two bits of its first byte are 3 while the
 * unit is on (83 or a3 on a bench 193 and in the emulator), 0 in
 * standby (80), 1 and 2 on the way.  Read like the wheel's message,
 * from the mailbox it is sent from.  In standby the viewer reads the
 * bridge no more (aa_standby_wait, from its reads below): the bridge
 * then takes the unit for gone, as when it sleeps, and has the phone
 * pause; back on, the reads go on and the phone plays again.  Only once
 * the unit has been seen on, and after two seconds of not being: a
 * unit whose message never says 3 is never taken for off.
 * (NOT YET TRIED: the emulator has no knob to switch the unit off.) */
static volatile u32 unit_on_seen, unit_on_at;

static void standby_look(u32 n, u16 id)
{
    if ((id >> 2 & 0x7ff) != 0x661)
        return;
    if ((REG8(STOCK_CAN_MB(n) + 0x08) & 3) == 3 && (REG8(STOCK_CAN_MB(n) + 0x08) & 3) == 3) {
        unit_on_seen = 1;
        unit_on_at = aa_millis();
    }
}

int aa_standby(void)
{
    return unit_on_seen && aa_millis() - unit_on_at > 3000;
}

static void aa_standby_wait(void)
{
    static int said;
    while (aa_standby()) {
        if (!said) {
            said = 1;
            say("aastock: the unit is off (its status message): the bridge is left unread until it is on\n", 0, 0);
            box_event(19, 0);
        }
        aa_sleep(100);
    }
    if (said) {
        said = 0;
        say("aastock: the unit is on again\n", 0, 0);
        box_event(19, 1);
    }
}

void aa_wheel_tick(void)
{
    u32 n;
    for (n = 0; n < 32; n++) {
        u16 id = REG16(STOCK_CAN_MB(n)), ctl = REG16(STOCK_CAN_MB(n) + 0x10);
        u8 a, b;
        standby_look(n, id);
        if ((id >> 2 & 0x7ff) != 0x5c3 || (ctl >> 8 & 7) < 2 || (ctl >> 8 & 7) > 3 || (ctl & 15) < 2)
            continue;
        a = REG8(STOCK_CAN_MB(n) + 0x08);
        b = REG8(STOCK_CAN_MB(n) + 0x09);
        /* (The same twice running, and still that identifier: not a
         * frame half taken.) */
        if (a != REG8(STOCK_CAN_MB(n) + 0x08) || b != REG8(STOCK_CAN_MB(n) + 0x09) || (REG16(STOCK_CAN_MB(n)) >> 2 & 0x7ff) != 0x5c3)
            continue;
        wheel_now[0] = a;
        wheel_now[1] = b;
        wheel_seen = aa_millis() | 1;
        return;
    }
    /* Not seen for two seconds with a key held: let go. */
    if (wheel_now[1] && wheel_seen && aa_millis() - wheel_seen > 2000)
        wheel_now[1] = 0;
}

int can_receive(u16 *id, u8 *data)
{
    u8 a = wheel_now[0], b = wheel_now[1];
    if (!beside_front())
        b = 0;
    if (!wheel_seen || (a == wheel_given[0] && b == wheel_given[1]))
        return -1;
    wheel_given[0] = a;
    wheel_given[1] = b;
    *id = 0x5c3;
    data[0] = a;
    data[1] = b;
    return 2;
}

void car_poll(void) {}

int car_frame(u16 id, const u8 *data, int len)
{
    if (id != 0x5c3 || len < 2)
        return 0;
    wheel_39 = data[0] == 0x39 ? data[1] : 0;
    return 1;
}
/* The viewer's way out with the key out (key_off_check, which is not
 * compiled to act here: the stock software sees the key itself). */
void restart(void) { for (;;) aa_sleep(1000); }
int car_ignition(void) { return 1; }
int car_wheel(void) { return beside_front() ? wheel_39 : 0; }
u32 can_lost(void) { return 0; }
void canload_init(void *buffer, u32 max) { (void)buffer; (void)max; }
int canload_frame(u16 id, const u8 *data, int len) { (void)id; (void)data; (void)len; return 0; }

/* Sound.  The phone's goes out as it does from the loader's viewer,
 * through the chip's serial sound interface and its DMA channel 3 (the
 * kit's src/pcm.c, linked as it is: the stock software uses them only
 * while it plays a file from a card itself).  What the amplifier
 * plays is the radio processor's to say, and the line to it is the
 * stock software's: the two messages the kit's radio_source sends (the
 * source, 81 [08 source volume 0 0 0 0 01 03], and for the chip's
 * sound the amplifier's input, 81 [0a 0d]; 81 [0a 02] for the tuner's)
 * go through the stock software's own routine for a message on that
 * line, STOCK_RADIO_SEND (line 0, the message from its command on with
 * the length in two bytes, a time), which its own tasks call the same
 * way.  The source and the volume as the stock software has them are
 * the first two bytes at STOCK_AMP.  Both V575 10AA and 1050, found in
 * the emulator (the stock software playing a file from a card);
 * NOT YET HEARD ON A UNIT.
 *
 * The phone's sound has the amplifier while Android Auto is in front
 * and the viewer has asked for it; the stock software's source is put
 * back when its screens are (beside.c calls aa_sound).  It is left
 * alone while the stock software plays from a card itself (source 4). */
#define STOCK_RADIO_SEND ((int (*)(int, const u8 *, int))S_RADIO_SEND)
#define STOCK_AMP ((volatile u8 *)S_AMP)
#define STOCK_WANTS ((volatile u8 *)(S_AMP - 8))  /* the source it wants: 3 the tuner, 1 the CD, 4 a card's file */
#define SOURCE_TUNER 3
#define SOURCE_CHIP 4
#define SOUND_AFTER_MS 15000
static int sound_wanted, sound_ours;
static u8 sound_was;

static void amp(u8 source, u8 volume)
{
    static u8 f[12], r[5];
    /* The stock software's own word for the source first: it looks at
     * what the radio processor reports every four seconds and asks for
     * its own again when that is another (in the emulator, whose
     * stand-in reports what it was last asked for). */
    STOCK_AMP[0] = source;
    STOCK_WANTS[0] = source;
    f[0] = 0x81; f[1] = 0; f[2] = 9;
    f[3] = 0x08; f[4] = source; f[5] = volume; f[6] = f[7] = f[8] = f[9] = 0; f[10] = 0x01; f[11] = 0x03;
    STOCK_RADIO_SEND(0, f, 100);
    if (source == SOURCE_CHIP || source == SOURCE_TUNER) {
        r[0] = 0x81; r[1] = 0; r[2] = 2;
        r[3] = 0x0a; r[4] = source == SOURCE_CHIP ? 0x0d : 0x02;
        aa_sleep(300);
        STOCK_RADIO_SEND(0, r, 30);
    }
}

void aa_sound(int on)
{
    u8 source = STOCK_AMP[0], volume = STOCK_AMP[1];
    if (on && sound_wanted && !sound_ours) {
        /* Not while the stock software starts: it asks for its own
         * source and the tuner's input some six and eight seconds
         * after the unit's start, whatever is there (aa_sound_task
         * comes back to it). */
        if (source == SOURCE_CHIP || aa_millis() < SOUND_AFTER_MS)
            return;
        sound_was = source;
        sound_ours = 1;
        amp(SOURCE_CHIP, volume);
        say("aastock: the phone's sound has the amplifier (it had source %d, volume %d)\n", source, volume);
    } else if (!on && sound_ours) {
        sound_ours = 0;
        amp(sound_was, volume);
        say("aastock: the amplifier back at source %d\n", sound_was, 0);
    }
}

/* From the task, every 20 ms.  The stock software asks the radio
 * processor for its own source when it starts (some six seconds after
 * the unit does: a phone that is there already has the amplifier by
 * then) and whenever it sees fit; while Android Auto is in front and
 * its sound has the amplifier, a source that is the stock software's
 * again for a second is asked back. */
void aa_sound_task(void)
{
    static u32 since;
    if (sound_wanted && !sound_ours && beside_front() && aa_millis() >= SOUND_AFTER_MS)
        aa_sound(1);
    if (!sound_ours || !beside_front() || STOCK_AMP[0] == SOURCE_CHIP) {
        since = 0;
        return;
    }
    if (!since)
        since = aa_millis() | 1;
    if (aa_millis() - since < 1000)
        return;
    since = 0;
    say("aastock: the amplifier asked back for the phone's sound (the stock software had asked for source %d)\n", STOCK_AMP[0], 0);
    amp(SOURCE_CHIP, STOCK_AMP[1]);
}

/* From the viewer: its sound is running and wants the amplifier (or,
 * another source, no longer).  The volume is the stock software's. */
int radio_source(int source, int volume)
{
    (void)volume;
    sound_wanted = source == SOURCE_CHIP;
    aa_sound(sound_wanted && beside_front());
    return 0;
}

int radio_volume(int volume) { (void)volume; return 0; }

/* The sound interface itself is the stock software's whenever it plays
 * a file from a card (with its own screens in front: the keys are its
 * own then).  So the kit's routines for it (build.sh gives them the
 * names kit_pcm_...) run only while the phone's sound has the
 * amplifier: what the viewer starts is kept for then, and it is told
 * "no block to fill" meanwhile, as when the output is stalled.  The
 * change is made here, from the viewer's own task. */
int kit_pcm_start(int dsp);
void kit_pcm_stop(void);
int kit_pcm_stream(s16 *buf, u32 frames, u32 blocks);
s16 *kit_pcm_stream_block(void);
void kit_pcm_stream_ready(void);
static s16 *ring;
static u32 ring_frames, ring_blocks;
static int ring_dsp, ring_runs;
static s16 *ring_block;
u32 sr_get(void);
void sr_set(u32 sr);

/* The channel plays two blocks at most by itself, 46 ms each, and the
 * kit's routines put the next behind them only when they are called:
 * "at least once a block" (sdk/src/pcm.c).  The viewer calls them
 * between pictures, and a picture can take longer than that to decode,
 * the more so with the stock software's tasks before it: on a bench 193
 * the phone's sound stuttered (2026-11-29).  So they are also called
 * from the tick, every millisecond, and the ring's quarter of a second
 * is then what the viewer may be late by; the calls from the viewer's
 * task are made with interrupts held off, since the kit's routines are
 * not made to be interrupted by themselves. */
void aa_sound_tick(void)
{
    /* For the black box (event 17, every two seconds while the sound
     * runs): the milliseconds of them in which the channel stood still
     * (its status' bit 0 clear: nothing to play, a gap that is heard)
     * in the value's upper half, and those in which it had no block
     * behind the one it played (bit 1 clear) in the lower. */
    static u32 n, stood, bare;
    u32 status;
    if (!ring_runs)
        return;
    (void)kit_pcm_stream_block();
    status = REG32(0xff8011b4);
    if (!(status & 1))
        stood++;
    else if (!(status & 2))
        bare++;
    if (++n >= 2000) {
        box_event(17, stood << 16 | (bare & 0xffff));
        n = stood = bare = 0;
    }
}

int pcm_start(int dsp)
{
    ring_dsp = dsp;
    return 0;
}

int pcm_stream(s16 *buf, u32 frames, u32 blocks)
{
    ring = buf;
    ring_frames = frames;
    ring_blocks = blocks;
    return 0;
}

void pcm_stop(void)
{
    int ran = ring_runs;
    ring_runs = 0;                  /* the tick's calls first */
    if (ran)
        kit_pcm_stop();
    ring = 0;
}

s16 *pcm_stream_block(void)
{
    u32 sr;
    if (ring && sound_ours && !ring_runs) {
        if (!kit_pcm_start(ring_dsp) && !kit_pcm_stream(ring, ring_frames, ring_blocks))
            ring_runs = 1;
        else
            kit_pcm_stop();
    } else if (ring_runs && !sound_ours) {
        ring_runs = 0;              /* the tick's calls first */
        kit_pcm_stop();
    }
    sr = sr_get();
    sr_set(sr | 0xf0);
    ring_block = ring_runs ? kit_pcm_stream_block() : 0;
    sr_set(sr);
    return ring_block;
}

/* The block the viewer has filled: written back from the processor's
 * cache before the DMA channel, which reads the RAM itself, gets to it.
 * (This program's RAM is cached with copy-back; on a bench 193 the
 * phone's sound stuttered without this, 2026-11-29.) */
void pcm_stream_ready(void)
{
    if (!ring_runs)
        return;
    if (ring_block) {
        u32 line = (u32)ring_block & ~31u, end = (u32)ring_block + ring_frames * 4;
        for (; line < end; line += 32)
            __asm__ volatile("ocbwb @%0" : : "r"(line));
    }
    {
        u32 sr = sr_get();
        sr_set(sr | 0xf0);
        kit_pcm_stream_ready();
        sr_set(sr);
    }
}

/* The decoder's memory: what is left of this program's RAM, whatever
 * the viewer asks for (ld --wrap=heap_init). */
extern u32 _bss_end[], _ram_end[];
void __real_heap_init(void *base, u32 size);
void __wrap_heap_init(void *base, u32 size)
{
    u32 at = ((u32)_bss_end + 31) & ~31u;
    (void)base;
    (void)size;
    __real_heap_init((void *)at, (u32)_ram_end - at);
}
