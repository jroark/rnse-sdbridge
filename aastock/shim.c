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
void panel_service(void) {}
u32 panel_overruns;          /* the stock software's port: none of ours */
int panel_online(void) { return 1; }
int panel_key(int key) { return aa_key(key); }
int panel_pressed(int key) { return aa_key_pressed(key); }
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
#define STOCK_SD 0x8ead1118
#define STOCK_SD_LOCK ((int (*)(int, int))0x80653b44)
#define STOCK_SD_UNLOCK ((int (*)(int))0x80653b10)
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
void (*panel_service_hook)(void);
int can_receive(u16 *id, u8 *data) { (void)id; (void)data; return -1; }
void car_poll(void) {}
int car_frame(u16 id, const u8 *data, int len) { (void)id; (void)data; (void)len; return 0; }
/* The viewer's way out with the key out (key_off_check, which is not
 * compiled to act here: the stock software sees the key itself). */
void restart(void) { for (;;) aa_sleep(1000); }
int car_ignition(void) { return 1; }
int car_wheel(void) { return 0; }
u32 can_lost(void) { return 0; }
void canload_init(void *buffer, u32 max) { (void)buffer; (void)max; }
int canload_frame(u16 id, const u8 *data, int len) { (void)id; (void)data; (void)len; return 0; }
int radio_source(int source, int volume) { (void)source; (void)volume; return -1; }
int radio_volume(int volume) { (void)volume; return -1; }

/* Sound: none yet. */
int pcm_start(int dsp) { (void)dsp; return -1; }
void pcm_stop(void) {}
int pcm_stream(s16 *buf, u32 frames, u32 blocks) { (void)buf; (void)frames; (void)blocks; return -1; }
s16 *pcm_stream_block(void) { return 0; }
void pcm_stream_ready(void) {}
u32 pcm_gaps;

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
