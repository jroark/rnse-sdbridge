/* PICOAA.UF2: the bridge whole on a Waveshare RP2350B-Plus-W, with no
 * other chip: an SD card in a slot of the RNS-E (192 or 193) on one side,
 * the phone over Wi-Fi on the other, and wireless Android Auto's start
 * over Bluetooth (src/btstart.h), all on the board's CYW43439.
 *
 * The card's side is SDLINK.UF2's (src/sdlink.c), unchanged: core 0 the
 * card's command line from RAM with no interrupt, core 1 the data side
 * in two interrupts.  The phone's side is the ESP32-S3's (esp32/main/
 * main.c) on lwIP's raw API: the board is an access point (rnse-aa,
 * 192.168.4.1) and the phone, told so over Bluetooth, connects to it on
 * TCP 5288; the session is src/aa_feed.c's.  Core 1's main loop polls
 * the CYW43 (Wi-Fi, lwIP and BTstack: pico_cyw43_arch_lwip_poll), gives
 * the phone's bytes to the feed and runs it.
 *
 *   GP2  CLK (input)      GP3  CMD      GP4  DAT0      (as SDLINK)
 *   GP0  the log, UART0 TX at 115200 baud; and the USB-C port's serial,
 *        run from core 1 (PICOAA_USBLOG)
 *   GP23 the LED: slow while waiting, fast while the session runs, on
 *        while the unit reads pictures
 *   the CYW43439 on GPIO 36-39 (picow/boards/waveshare_rp2350b_plus_w.h)
 *
 * The log is also kept for the unit (-DAA_LOG viewers) and served at
 * http://192.168.4.1/ (picow/plog.h). */
#include <stdio.h>
#include <string.h>
#include <malloc.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/flash.h"
#include "pico/stdio_uart.h"
#include "pico/stdio_usb.h"
#include "pico/cyw43_arch.h"
#include "hardware/pio.h"
#include "hardware/dma.h"
#include "hardware/clocks.h"
#include "hardware/sync.h"
#include "hardware/irq.h"
#include "hardware/vreg.h"
#include "hardware/watchdog.h"
#include "hardware/structs/systick.h"
#include "lwip/tcp.h"
#include "sd.pio.h"
#include "../src/card.h"
#include "../src/volume.h"
#include "../src/aastream.h"
#include "../src/aa_feed.h"
#include "../src/aa_streamsink.h"
#include "../src/btstart.h"
#include "../src/dhcpd.h"
#include "plog.h"
#include "hu_cert.h"
#include "../aaviewer/adpcm.h"

#define CMD_PIN 3
#define DAT0_PIN 4
#ifndef SYS_KHZ
#define SYS_KHZ 250000
#endif
#ifndef AA_MAX_UNACKED
#define AA_MAX_UNACKED 1
#endif
/* The ring of blocks for the unit: 240 KB of the RP2350's 520 (the
 * RP2040's 63 KB dropped the sound whenever a big picture came; the
 * S3 had 512 KB of PSRAM). */
#ifndef LINK_BLOCKS
#define LINK_BLOCKS 480
#endif
/* 0: the phone's full rate (the user's choice, 2026-11-28: the 193's
 * viewer to be made fast enough instead); 70 caps it at some 14 a
 * second. */
#ifndef PICOAA_MIN_ACK_MS
#define PICOAA_MIN_ACK_MS 0
#endif

#if CLK_PIN != 2
#error "CLK_PIN in sd.pio and the wiring here disagree"
#endif

static const PIO pc = pio0, pd = pio1;
static const uint sm_cmd = 0, sm_dat = 0;
static uint off_dat;
static int dma_ch;
static spin_lock_t *lock;
static struct card card;

/* ---- the card's command line (core 0) ------------------------------ */

static volatile uint32_t req_gen, req_sector;
static volatile int req_kind;
static volatile uint32_t slowest, reads;

#define LOGRING 64
static volatile uint32_t logring[LOGRING][2];
static volatile uint32_t log_in, log_out, log_lost;

static void __not_in_flash_func(stop_data)(void)
{
    dma_channel_abort((uint)dma_ch);
    pio_sm_set_enabled(pd, sm_dat, false);
    pio_sm_clear_fifos(pd, sm_dat);
    pio_sm_restart(pd, sm_dat);
    pio_sm_exec(pd, sm_dat, pio_encode_set(pio_pindirs, 0));
    pio_sm_exec(pd, sm_dat, pio_encode_jmp(off_dat + sd_dat_offset_start));
    pio_sm_set_enabled(pd, sm_dat, true);
}

static inline uint32_t __not_in_flash_func(cmd_get)(void)
{
    while (pc->fstat & (1u << (PIO_FSTAT_RXEMPTY_LSB + sm_cmd)))
        ;
    return pc->rxf[sm_cmd];
}

static inline void __not_in_flash_func(cmd_put)(uint32_t w)
{
    while (pc->fstat & (1u << (PIO_FSTAT_TXFULL_LSB + sm_cmd)))
        ;
    pc->txf[sm_cmd] = w;
}

static void __attribute__((noinline)) __not_in_flash_func(command_loop)(void)
{
    struct reply r;
    uint8_t cmd[6];
    int i;
    systick_hw->rvr = 0x00ffffff;
    systick_hw->cvr = 0;
    systick_hw->csr = 5;
    for (;;) {
        uint32_t w0 = cmd_get();
        uint32_t w1 = cmd_get();
        uint32_t t0 = systick_hw->cvr, t;
        card_frame(w0, w1, cmd);
        card_command(&card, cmd, &r);
        if (r.nwords)
            for (i = 0; i < r.nwords; i++)
                cmd_put(r.words[i]);
        else
            cmd_put(0);
        t = (t0 - systick_hw->cvr) & 0x00ffffff;
        if (t > slowest)
            slowest = t;
        if (r.read) {
            uint32_t s = spin_lock_blocking(lock);
            stop_data();
            req_kind = r.read > 0 ? r.read : 0;
            req_sector = r.sector;
            req_gen++;
            spin_unlock(lock, s);
            /* Core 1's data side, told (its FIFO interrupt); a full FIFO
             * has told it already. */
            if (sio_hw->fifo_st & SIO_FIFO_ST_RDY_BITS)
                sio_hw->fifo_wr = req_gen;
        }
        if (r.index != 17 && r.index != 18 && r.index != 12 && r.index != 13) {
            uint32_t n = log_in;
            if (n - log_out < LOGRING) {
                logring[n % LOGRING][0] = (uint32_t)r.index | (r.nwords ? 0x100u : 0) | (card.app ? 0x200u : 0);
                logring[n % LOGRING][1] = (uint32_t)cmd[1] << 24 | (uint32_t)cmd[2] << 16 | (uint32_t)cmd[3] << 8 | cmd[4];
                log_in = n + 1;
            } else {
                log_lost++;
            }
        }
    }
}

/* ---- the card's data side (core 1, interrupts) --------------------- */

static uint8_t ring[LINK_BLOCKS][512] __attribute__((aligned(4)));
static struct aastream stream;
static uint32_t link_sector;          /* AALINK.BIN's first sector */

static void __not_in_flash_func(link_sector_words)(uint32_t index, uint32_t *w)
{
    /* A page of this firmware's log (aalink.h; picow/plog.c). */
    if (index >= AALINK_INPUT_FIRST && index < AALINK_FILE_SECTORS
        && AALINK_IN_KIND(index - AALINK_INPUT_FIRST) == AALINK_IN_LOG) {
        plog_sector((index - AALINK_INPUT_FIRST) & 0xff, w);
        return;
    }
    aastream_sector(&stream, index, w);
}

static uint32_t sector_words[128];
static uint32_t blocks[2][CARD_BLOCK_WORDS];
static uint32_t cur_gen = 0xffffffff;
static int cur_kind;
static uint32_t cur_next;             /* the next sector to make */
static int in_dma = -1;               /* the buffer going out, -1 none */
static uint32_t in_dma_sector;
static int ready_buf = -1;            /* the buffer made and waiting, -1 none */
static uint32_t ready_sector;
static volatile uint32_t blocks_sent;
/* When the 192 last started a read of the window (time_us_32). */
static volatile uint32_t last_window_read;
/* Whether a unit has read AALINK.BIN at all since the board started:
 * until then the phone's messages are dropped (picow's "no unit" sink). */
static volatile int unit_seen;

/* A read of the window (not of AALINK.BIN's control or input sectors,
 * whose reads are no place in the stream: with the input counted in, on
 * a unit, 2026-11-18, a turn of the knob let go of pictures not yet read
 * and set acknowledgements free; the 192 then asked for a key frame and
 * the phone's video began anew). */
static int __not_in_flash_func(window_index)(uint32_t sector, uint32_t *index)
{
    return sector >= link_sector && aastream_in_window(sector - link_sector, index);
}

static void __not_in_flash_func(make)(int b, uint32_t sector)
{
    volume_sector(sector, sector_words);
    card_block(sector_words, blocks[b]);
}

/* The block to the data state machine, unless its read has been stopped
 * or replaced meanwhile. */
static int __not_in_flash_func(start)(uint32_t gen, int b)
{
    uint32_t s = spin_lock_blocking(lock);
    int ok = req_gen == gen;
    if (ok)
        dma_channel_transfer_from_buffer_now((uint)dma_ch, blocks[b], CARD_BLOCK_WORDS);
    spin_unlock(lock, s);
    return ok;
}

/* The next block of a multiple read made, while the last goes out. */
static void __not_in_flash_func(make_next)(void)
{
    if (cur_kind != 2 || ready_buf >= 0 || cur_next >= VOLUME_SECTORS)
        return;
    ready_buf = in_dma == 0 ? 1 : 0;
    ready_sector = cur_next++;
    make(ready_buf, ready_sector);
}

static void __not_in_flash_func(send_ready)(void)
{
    if (ready_buf < 0 || in_dma >= 0)
        return;
    if (!start(cur_gen, ready_buf)) {
        ready_buf = -1;
        cur_kind = 0;
        return;
    }
    in_dma = ready_buf;
    in_dma_sector = ready_sector;
    ready_buf = -1;
    make_next();
}

/* A new read (or a stop) from core 0. */
static void __not_in_flash_func(on_request)(void)
{
    uint32_t s, gen, sector, index;
    int kind;
    while (multicore_fifo_rvalid())
        (void)sio_hw->fifo_rd;
    multicore_fifo_clear_irq();
    s = spin_lock_blocking(lock);
    gen = req_gen;
    kind = req_kind;
    sector = req_sector;
    spin_unlock(lock, s);
    if (gen == cur_gen)
        return;
    cur_gen = gen;
    cur_kind = kind;
    in_dma = ready_buf = -1;
    dma_hw->ints0 = 1u << dma_ch;
    if (!kind)
        return;
    reads++;
    /* A read of AALINK.BIN's input or key sector: its event, here where
     * the 192 asked for it (not where a sector is made, which may be
     * ahead of any asking). */
    if (sector >= link_sector) {
        unit_seen = 1;
        aastream_request(&stream, sector - link_sector);
    }
    /* A read of the window: the 192 has what came before. */
    if (window_index(sector, &index)) {
        aastream_consumed(&stream, index);
        last_window_read = time_us_32();
    }
    ready_buf = 0;
    ready_sector = sector;
    cur_next = sector + 1;
    make(0, sector);
    send_ready();
}

/* A block's words all taken by the data state machine. */
static void __not_in_flash_func(on_dma)(void)
{
    uint32_t index;
    dma_hw->ints0 = 1u << dma_ch;
    /* (An aborted transfer can still raise the interrupt, after the next
     * has begun: not done while the channel is busy.) */
    if (in_dma < 0 || dma_channel_is_busy((uint)dma_ch))
        return;
    blocks_sent++;
    if (window_index(in_dma_sector, &index))
        aastream_went_out(&stream, aastream_seq(&stream, index));
    in_dma = -1;
    if (cur_kind == 1) {
        cur_kind = 0;
        return;
    }
    send_ready();
}

/* ---- the phone over Wi-Fi (core 1, main loop) ------------------------ */

#define SSID "rnse-aa"
#ifndef AP_KEY
#define AP_KEY "rnsetest1234"
#endif
#define AA_PORT 5288
#define LED_PIN 23

static struct aa_feed feed;
static struct aa_streamsink streamsink;
static char bssid[18];
static const struct btstart_wifi wifi = {SSID, AP_KEY, bssid, "192.168.4.1", AA_PORT};

/* The phone's connection: lwIP's callbacks only note things here (they
 * run inside cyw43_arch_poll, which link_send calls too); the main loop
 * acts on them. */
static struct tcp_pcb *link_pcb, *fresh_pcb;
static volatile int link_dead, fresh_dead;
#define QN 64
static struct pbuf *q[QN];            /* the phone's bytes, as lwIP gave them */
static unsigned qh, qt;
static struct pbuf *seg;              /* the piece of q[qt] given to the feed */
static uint64_t link_bytes, heard_us;
/* For the status line: the phone's bytes refused (the queue full), the
 * main loop's longest turn this second (a turn too long and the CYW43's
 * own buffer can run over), and lost segments seen (out-of-order data
 * waiting in lwIP). */
static volatile uint32_t refused, loop_max_us, ooseq_seen;

static uint32_t ms(void)
{
    return to_ms_since_boot(get_absolute_time());
}

static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    (void)arg, (void)err;
    if (pcb != link_pcb && pcb != fresh_pcb) {
        if (p)
            pbuf_free(p);
        return ERR_OK;
    }
    if (!p) {
        if (pcb == link_pcb)
            link_dead = 1;
        else
            fresh_dead = 1;
        return ERR_OK;
    }
    /* (A new connection's bytes wait in lwIP until it is the link: the
     * queue is the old one's until then.) */
    if (pcb != link_pcb || qh - qt == QN) {
        if (pcb == link_pcb)
            refused++;
        return ERR_MEM; /* (lwIP keeps it and offers it again) */
    }
    q[qh++ % QN] = p;
    heard_us = time_us_64();
    return ERR_OK;
}

static void on_err(void *arg, err_t err)
{
    (void)err;
    /* (The pcb is freed already.) */
    if (arg == &link_pcb) {
        link_pcb = NULL;
        link_dead = 1;
    } else {
        fresh_pcb = NULL;
        fresh_dead = 1;
    }
}

static err_t on_accept(void *arg, struct tcp_pcb *pcb, err_t err)
{
    (void)arg;
    if (err != ERR_OK || !pcb)
        return ERR_VAL;
    if (fresh_pcb) {
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    fresh_pcb = pcb;
    fresh_dead = 0;
    tcp_arg(pcb, &fresh_pcb);
    tcp_err(pcb, on_err);
    tcp_recv(pcb, on_recv);
    tcp_nagle_disable(pcb);
    /* (The phone sends something every second or so; this finds one
     * that has gone without a word.) */
    ip_set_option(pcb, SOF_KEEPALIVE);
    pcb->keep_idle = 3000;
    pcb->keep_intvl = 1000;
    pcb->keep_cnt = 3;
    return ERR_OK;
}

static void drop_queue(void)
{
    while (qt != qh)
        pbuf_free(q[qt++ % QN]);
    seg = NULL;
}

static void link_down(const char *why)
{
    if (!link_pcb && !link_dead)
        return;
    printf("%s\n", why);
    aa_feed_close(&feed);
    drop_queue();
    if (link_pcb) {
        tcp_arg(link_pcb, NULL);
        tcp_recv(link_pcb, NULL);
        tcp_err(link_pcb, NULL);
        if (tcp_close(link_pcb) != ERR_OK)
            tcp_abort(link_pcb);
    }
    link_pcb = NULL;
    link_dead = 0;
    btstart_session(0);
}

/* A new connection from the phone takes the place of the old (the phone
 * comes back on a new one after it lost the Wi-Fi). */
static void take_fresh(void)
{
    if (!fresh_pcb && !fresh_dead)
        return;
    if (fresh_dead) {
        if (fresh_pcb) {
            tcp_arg(fresh_pcb, NULL);
            tcp_recv(fresh_pcb, NULL);
            tcp_err(fresh_pcb, NULL);
            tcp_abort(fresh_pcb);
        }
        fresh_pcb = NULL;
        fresh_dead = 0;
        return;
    }
    if (link_pcb || link_dead)
        link_down("a new connection from the phone: the old one is given up");
    link_pcb = fresh_pcb;
    fresh_pcb = NULL;
    tcp_arg(link_pcb, &link_pcb);
    link_bytes = 0;
    heard_us = time_us_64();
    printf("the phone connected from %s\n", ipaddr_ntoa(&link_pcb->remote_ip));
    btstart_session(1);
    if (aa_feed_open(&feed))
        link_down("the session did not start");
}

/* The next piece of the phone's bytes to the feed, once it has taken the
 * last; lwIP's window opened by each pbuf when it is all taken. */
static void phone_bytes(void)
{
    if (!link_pcb || feed.ses.state == AA_S_FAILED || !aa_feed_idle(&feed))
        return;
    for (;;) {
        if (seg) {
            seg = seg->next;
            if (!seg) {
                struct pbuf *p = q[qt++ % QN];
                tcp_recved(link_pcb, p->tot_len);
                pbuf_free(p);
            }
        }
        if (!seg) {
            if (qt == qh)
                return;
            seg = q[qt % QN];
        }
        if (seg->len) {
            link_bytes += seg->len;
            aa_feed_give(&feed, seg->payload, seg->len);
            return;
        }
    }
}

static int link_send(void *ctx, const uint8_t *p, uint32_t n)
{
    (void)ctx;
    uint64_t since = time_us_64();
    while (n) {
        if (!link_pcb || link_dead)
            return -1;
        uint32_t room = tcp_sndbuf(link_pcb), k = n < room ? n : room;
        if (k > 0xffff)
            k = 0xffff;
        if (k && tcp_sndqueuelen(link_pcb) < TCP_SND_QUEUELEN - 1) {
            err_t e = tcp_write(link_pcb, p, (u16_t)k, TCP_WRITE_FLAG_COPY | (k < n ? TCP_WRITE_FLAG_MORE : 0));
            if (e == ERR_OK) {
                p += k;
                n -= k;
                since = time_us_64();
                continue;
            }
            if (e != ERR_MEM) {
                printf("send to the phone: lwIP error %d\n", e);
                return -1;
            }
        }
        /* No room: what is queued goes out, the phone's acknowledgements
         * come in (lwIP runs in the poll), three seconds at most. */
        tcp_output(link_pcb);
        if (time_us_64() - since > 3000000) {
            printf("send to the phone: no room for 3 s\n");
            return -1;
        }
        cyw43_arch_poll();
    }
    tcp_output(link_pcb);
    return 0;
}

static uint64_t link_us(void *ctx)
{
    (void)ctx;
    return time_us_64();
}

static int reading(void *ctx)
{
    (void)ctx;
    return time_us_32() - last_window_read < 1000000;
}

/* The sink: the stream, but while no unit has read AALINK.BIN since the
 * board started (the desk, or the car before the viewer has begun), the
 * phone's messages are counted and dropped, each picture "out" as soon
 * as it ends.  Otherwise the phone's pictures wait for a reader that
 * never comes, its acknowledgements with them, and it gives up.  The
 * choice is made at each message's start, and once a unit has read, the
 * stream is all there is (as SDLINK and the S3 had it): the viewer's
 * first key-frame request starts its pictures. */
static int dropping[AA_FEED_CHANNELS];
static uint32_t dropped_videos, dropped_bytes;
/* Once a unit reads: a key frame asked of the phone (key_asked one up,
 * which src/aa_feed.c passes on), and pictures dropped until it comes.
 * The viewer, started before any picture was in the stream, asks for
 * none itself (bench 193, 2026-11-28: it decoded 30 pictures a second
 * and showed nothing). */
static int key_wanted = 1;
static uint32_t keys_asked;
/* The sound as IMA ADPCM (aaviewer/adpcm.h, aalink.h's *_ADPCM types)
 * while the viewer says it takes it (AALINK_IN_ADPCM, every 2 s; heard
 * within the last 10): a quarter of the 192 KB/s the phone's media sound
 * is, and of the card's blocks the unit reads for it.  The state goes on
 * from message to message; each message starts with it. */
#define ADPCM_HEARD_MS 10000
static uint32_t adpcm_heard;           /* ms | 1, 0 never */
static int adpcm_on[AA_FEED_CHANNELS]; /* this message of the channel is ADPCM */
static struct adpcm adpcm_state[AA_FEED_CHANNELS][2];
static uint8_t adpcm_part[AA_FEED_CHANNELS][4]; /* a sample frame begun */
static uint32_t adpcm_part_len[AA_FEED_CHANNELS];
static int adpcm_nibble[AA_FEED_CHANNELS];      /* mono: a code waiting for its pair, -1 none */
static uint32_t adpcm_in, adpcm_out;           /* bytes, for the log */

static int adpcm_wanted(void)
{
    return adpcm_heard && ms() - adpcm_heard < ADPCM_HEARD_MS;
}

static uint32_t ns_room(void *ctx)
{
    return unit_seen ? aa_streamsink_room(ctx) : 1u << 20;
}
static void ns_begin(void *ctx, int ch, int type, int key)
{
    /* The codec's configuration always goes in: it comes once, at the
     * video's start, and nothing decodes without it. */
    if (type == AALINK_CONFIG)
        dropping[ch] = 0;
    else if (ch == 0 && type == AALINK_PICTURE && key_wanted)
        dropping[ch] = !(unit_seen && key);
    else
        dropping[ch] = !unit_seen;
    if (ch == 0 && type == AALINK_PICTURE && unit_seen && key)
        key_wanted = 0;
    adpcm_on[ch] = 0;
    if (dropping[ch])
        return;
    if (ch > 0 && type >= AALINK_SOUND_MEDIA && type <= AALINK_SOUND_SYSTEM && adpcm_wanted()) {
        uint8_t h[2 * ADPCM_HEADER];
        int c, channels = type == AALINK_SOUND_MEDIA ? 2 : 1;
        aa_streamsink_begin(ctx, ch, type + (AALINK_SOUND_MEDIA_ADPCM - AALINK_SOUND_MEDIA), key);
        for (c = 0; c < channels; c++)
            adpcm_put_header(&adpcm_state[ch][c], h + ADPCM_HEADER * c);
        (void)aa_streamsink_add(ctx, ch, h, (uint32_t)(ADPCM_HEADER * channels));
        adpcm_on[ch] = channels;
        adpcm_part_len[ch] = 0;
        adpcm_nibble[ch] = -1;
        return;
    }
    aa_streamsink_begin(ctx, ch, type, key);
}

/* The phone's samples (16 bits, little-endian, interleaved) of a
 * message as codes, put in the stream; what does not make a whole frame
 * kept for the next piece. */
static uint32_t adpcm_add(void *ctx, int ch, const uint8_t *p, uint32_t n)
{
    uint8_t out[256];
    uint32_t o = 0, i, fb = 2u * (uint32_t)adpcm_on[ch];
    adpcm_in += n;
    for (i = 0; i < n; i++) {
        adpcm_part[ch][adpcm_part_len[ch]++] = p[i];
        if (adpcm_part_len[ch] < fb)
            continue;
        adpcm_part_len[ch] = 0;
        {
            const uint8_t *f = adpcm_part[ch];
            int l = adpcm_encode(&adpcm_state[ch][0], (int16_t)(f[0] | f[1] << 8));
            if (adpcm_on[ch] == 2) {
                int r = adpcm_encode(&adpcm_state[ch][1], (int16_t)(f[2] | f[3] << 8));
                out[o++] = (uint8_t)(l | r << 4);
            } else if (adpcm_nibble[ch] < 0) {
                adpcm_nibble[ch] = l;
            } else {
                out[o++] = (uint8_t)(adpcm_nibble[ch] | l << 4);
                adpcm_nibble[ch] = -1;
            }
        }
        if (o == sizeof out) {
            (void)aa_streamsink_add(ctx, ch, out, o);
            adpcm_out += o;
            o = 0;
        }
    }
    if (o) {
        (void)aa_streamsink_add(ctx, ch, out, o);
        adpcm_out += o;
    }
    return n;
}
static uint32_t ns_add(void *ctx, int ch, const uint8_t *p, uint32_t n)
{
    if (!dropping[ch] && adpcm_on[ch])
        return adpcm_add(ctx, ch, p, n);
    if (!dropping[ch])
        return aa_streamsink_add(ctx, ch, p, n);
    dropped_bytes += n;
    return n;
}
static void ns_end(void *ctx, int ch)
{
    if (!dropping[ch] && adpcm_on[ch] == 1 && adpcm_nibble[ch] >= 0) {
        /* (An odd number of samples: the last byte's second code is no
         * sample's.) */
        uint8_t last = (uint8_t)adpcm_nibble[ch];
        (void)aa_streamsink_add(ctx, ch, &last, 1);
        adpcm_nibble[ch] = -1;
    }
    adpcm_on[ch] = 0;
    if (!dropping[ch])
        aa_streamsink_end(ctx, ch);
    else if (ch == 0)
        dropped_videos++;
    dropping[ch] = 0;
}
static uint32_t ns_videos_out(void *ctx)
{
    return aa_streamsink_videos_out(ctx) + dropped_videos;
}
/* The viewer's inputs, but its "I take ADPCM" kept here. */
static int ns_input_take(void *ctx, uint16_t *code)
{
    while (aa_streamsink_input_take(ctx, code)) {
        if (AALINK_IN_KIND(*code) == 0 && (*code & 0xff) == AALINK_IN_ADPCM) {
            if (!adpcm_heard)
                printf("the viewer takes ADPCM sound: sound sent as ADPCM from now on\n");
            adpcm_heard = ms() | 1;
            continue;
        }
        return 1;
    }
    return 0;
}

static int asked;            /* the key frame for a unit that reads has been asked for */
static uint32_t ns_key_asked(void *ctx)
{
    if (unit_seen && key_wanted && !asked) {
        asked = 1;
        keys_asked++;
        printf("a unit reads: a key frame asked of the phone, pictures dropped until it comes\n");
    }
    return aa_streamsink_key_asked(ctx) + keys_asked;
}
static void ns_phone(void *ctx, int up, int w, int h)
{
    for (int ch = 0; ch < AA_FEED_CHANNELS; ch++)
        dropping[ch] = 0;
    dropped_videos = 0;
    /* (A new session's video starts with its configuration and a key
     * frame of its own.) */
    if (up && unit_seen)
        key_wanted = 0;
    aa_streamsink_phone(ctx, up, w, h);
}

static void on_event(void *ctx, int event)
{
    (void)ctx;
    if (event == AA_S_AUTHED) {
        /* (How much of the heap the handshake took, of what there is.) */
        extern char __end__, __HeapLimit;
        struct mallinfo m = mallinfo();
        printf("the session runs; heap: %lu KB taken from the system, %lu KB in use, %lu KB there\n",
            (unsigned long)(m.arena / 1024), (unsigned long)(m.uordblks / 1024),
            (unsigned long)((&__HeapLimit - &__end__) / 1024));
    }
    else if (event == AA_S_FAILED)
        printf("the session failed\n");
}

static const char *const state_names[] = { "idle", "ready", "ident", "stby", "tran", "data" };

/* The LED: slow waiting, fast with a session, steady while the unit
 * reads pictures (the last second). */
static int pictures;
static void led(void)
{
    uint32_t now = ms();
    int on = link_pcb && feed.ses.state == AA_S_AUTHED ? (pictures || (now / 125) & 1) : (now / 1000) & 1;
    gpio_put(LED_PIN, on);
}

/* The card's commands (but the reads) and once a second the counts. */
static void stats(void)
{
    static uint32_t t_last, last_blocks, last_messages, last_reads, last_videos;
    static uint64_t last_link, last_decrypt, last_audio;
    static unsigned quiet;
    uint32_t now = ms(), dt;
    while (log_out != log_in) {
        uint32_t k = log_out % LOGRING;
        uint32_t what = logring[k][0], arg = logring[k][1];
        log_out++;
        printf("%sCMD%lu %08lx%s\n", what & 0x200 ? "A" : "", (unsigned long)(what & 0x3f), (unsigned long)arg,
            what & 0x100 ? "" : "  (no response)");
    }
    dt = now - t_last;
    if (dt < 1000)
        return;
    uint32_t b = blocks_sent, mhz = clock_get_hz(clk_sys) / 1000000;
    struct btstart_stats bt;
    btstart_stats(&bt);
    if (link_pcb && feed.ses.state == AA_S_AUTHED && quiet++ % 60 == 0)
        printf("picoaa %s, built %s %s\n", PICOW_COMMIT, __DATE__, __TIME__);
    if (link_pcb && feed.ses.state == AA_S_AUTHED) {
        printf("%4lus: video %lu fps; TCP %lu KB/s; decrypting %lu%%; %lu acks; stream %lu of %u blocks, %lu pauses, "
               "sound %lu KB/s, %lu dropped; card %s, %lu reads, %lu KB/s out (slowest %lu clocks, bad CRC %lu)%s; "
               "unit behind %lu%s%s; loop max %lu ms, refused %lu, lost %lu; adpcm %lu%%\n",
            (unsigned long)((link_us(NULL) - feed.ses.t_auth) / 1000000), (unsigned long)((feed.videos_in - last_videos) * 1000 / dt),
            (unsigned long)((link_bytes - last_link) * 1000 / 1024 / dt),
            (unsigned long)((feed.ses.decrypt_us - last_decrypt) / 10 / dt), (unsigned long)feed.ses.hu.v.acks,
            (unsigned long)(stream.head - stream.tail), (unsigned)LINK_BLOCKS, (unsigned long)feed.pauses,
            (unsigned long)((feed.ses.hu.audio_bytes - last_audio) * 1000 / 1024 / dt), (unsigned long)feed.sound_dropped,
            state_names[card.state], (unsigned long)(reads - last_reads), (unsigned long)((b - last_blocks) * 512 / 1024 * 1000 / dt),
            (unsigned long)(slowest * 169 / (mhz * 10) + 1), (unsigned long)card.bad_crc, log_lost ? " (log lost some)" : "",
            (unsigned long)feed.backlog, feed.dropped_bytes ? " (bytes dropped!)" : "",
            unit_seen ? "" : "; no unit yet: pictures dropped", (unsigned long)(loop_max_us / 1000), (unsigned long)refused,
            (unsigned long)ooseq_seen, (unsigned long)(adpcm_in ? adpcm_out * 100 / adpcm_in : 0));
        loop_max_us = 0;
        (void)last_messages;
    } else if (quiet++ % 10 == 0) {
        printf("picoaa %s: no session (%s); bluetooth: %d paired, headset %s, AA channel %s, %d starts; card %s, %lu reads\n",
            PICOW_COMMIT, link_pcb ? "TCP open" : "no phone", bt.paired, bt.hsp_up ? "up" : "down", bt.aa_up ? "open" : "closed", bt.starts,
            state_names[card.state], (unsigned long)(reads - last_reads));
    }
    pictures = b != last_blocks;
    last_blocks = b;
    last_reads = reads;
    last_messages = stream.messages;
    last_link = link_bytes;
    last_decrypt = feed.ses.decrypt_us;
    last_audio = feed.ses.hu.audio_bytes;
    last_videos = feed.videos_in;
    t_last = now;
}

/* Flash written (BTstack's pairing keys) with core 0 left running: it is
 * in RAM for good (command_loop and what it calls are __not_in_flash and
 * BRIDGE_RAM; checked in the ELF, docs/picow.md), and must not be stopped,
 * which is what pico_flash's default would do.  This core's interrupts
 * (the card's data side) are off meanwhile: a pairing costs the unit a
 * stalled read, which is why it is done before the session. */
static uint32_t flash_irq;
static bool fl_init(bool init)
{
    (void)init;
    return true;
}
static int fl_enter(uint32_t t)
{
    (void)t;
    flash_irq = save_and_disable_interrupts();
    return PICO_OK;
}
static int fl_exit(uint32_t t)
{
    (void)t;
    restore_interrupts(flash_irq);
    return PICO_OK;
}
static flash_safety_helper_t flash_helper = { fl_init, fl_enter, fl_exit };
flash_safety_helper_t *get_flash_safety_helper(void)
{
    return &flash_helper;
}

/* The CYW43 that stops answering: on the bench 193 its bus took a
 * header wrong ("hdr mismatch") after 3 to 10 minutes, at 50, 33 and
 * 25 MHz and either way of sampling, and from then on every send stalled
 * for good (its transmit credits lost: "STALL ... timeout", "send_ethernet
 * failed").  The driver has no way back from that.  The sends are
 * watched here; after 3 s of nothing but failures the board starts
 * again (the watchdog): the card is gone for some 2 s, the viewer finds
 * it again, the phone comes back over Bluetooth. */
static netif_linkoutput_fn cyw43_out;
static volatile uint32_t out_fail_since, out_fails;
static err_t watched_out(struct netif *n, struct pbuf *p)
{
    err_t e = cyw43_out(n, p);
    if (e == ERR_OK) {
        out_fail_since = 0;
    } else {
        out_fails++;
        if (!out_fail_since)
            out_fail_since = ms() | 1;
    }
    return e;
}

/* (With picow/patches/cyw43-spi-resync.patch the driver counts the
 * headers that were none.  On the bench 193, 2026-11-29, six came in a
 * second after 19 minutes of a session, each with a length the chip's
 * status gave twice over, and dropping the frame as the patch does
 * brought nothing back: the phone could no longer join the access
 * point, and no send failed, so the board stood there.  The next time
 * it was one header, and the chip gave nothing after it either.  So
 * the first of them starts the board again, once its lines are out.) */
extern volatile uint32_t cyw43_hdr_mismatches;

static void watch_cyw43(void)
{
    if (cyw43_hdr_mismatches >= 1) {
        printf("the CYW43's bus has lost its place (%lu headers that were none): the board starts again\n", (unsigned long)cyw43_hdr_mismatches);
        busy_wait_ms(200); /* (the lines out) */
        watchdog_reboot(0, 0, 0);
        for (;;)
            tight_loop_contents();
    }
    if (!out_fail_since || ms() - out_fail_since < 3000)
        return;
    printf("the CYW43 has stopped answering (%lu sends failed): the board starts again\n", (unsigned long)out_fails);
    busy_wait_ms(100); /* (the line out) */
    watchdog_reboot(0, 0, 0);
    for (;;)
        tight_loop_contents();
}

/* The unit that stops reading: gone to sleep with the key out, or
 * switched off.  The phone's session was held where it stood then, its
 * pictures waiting for a reader, and on a bench 193 (2026-11-29, a
 * quarter of an hour of sleep) the phone closed it when the unit came
 * back and did not start another.  So a unit that has read nothing for
 * UNIT_GONE_MS is no unit, as before the first read: the phone's
 * messages are counted and dropped and its pictures acknowledged as
 * they end, and its session goes on; the unit's next read asks the
 * phone for a key frame as its first did.  (Any read of the card
 * counts: `reads` is all core 0 gives of the time.) */
#define UNIT_GONE_MS 3000
static void watch_unit(void)
{
    static uint32_t last_reads, read_at, heard_at;
    static uint64_t heard;
    static int told_gone, playing, paused, heard_once;
    uint32_t now = ms();
    /* Whether the phone plays: its sound came in within the last ten
     * seconds.  (Not the last one: a unit that stops reading holds the
     * phone's sound back before it is taken for gone, and on a bench
     * 193 the sound was at nothing in the second the unit was, so no
     * pause was asked for, 2026-11-29.) */
    if (feed.ses.hu.audio_bytes != heard) {
        heard = feed.ses.hu.audio_bytes;
        heard_at = now;
        heard_once = 1;
    }
    playing = heard_once && now - heard_at < 10000;
    /* Back: said to the phone here, on this core, once the card's core
     * has seen the read. */
    if (unit_seen && told_gone) {
        told_gone = 0;
        if (link_pcb && feed.ses.state == AA_S_AUTHED) {
            aa_hu_unit(&feed.ses.hu, time_us_64(), 1, paused);
            aa_session_flush(&feed.ses);
        }
        paused = 0;
    }
    if (reads != last_reads || !unit_seen) {
        last_reads = reads;
        read_at = now;
        return;
    }
    if (now - read_at < UNIT_GONE_MS)
        return;
    unit_seen = 0;
    key_wanted = 1;
    asked = 0;
    read_at = now;
    printf("the unit has read nothing for %u s: no unit, the phone's pictures are dropped until it reads again\n", UNIT_GONE_MS / 1000);
    if (link_pcb && feed.ses.state == AA_S_AUTHED) {
        paused = playing;
        aa_hu_unit(&feed.ses.hu, time_us_64(), 0, paused);
        aa_session_flush(&feed.ses);
        told_gone = 1;
    }
}

static int listen_on(uint16_t port)
{
    struct tcp_pcb *l = tcp_new_ip_type(IPADDR_TYPE_V4);
    if (!l || tcp_bind(l, IP_ANY_TYPE, port) != ERR_OK)
        return -1;
    l = tcp_listen_with_backlog(l, 2);
    if (!l)
        return -1;
    tcp_accept(l, on_accept);
    return 0;
}

static void wireless_start(void)
{
    if (cyw43_arch_init()) {
        printf("the CYW43 did not start: no Wi-Fi, no Bluetooth\n");
        return;
    }
    cyw43_arch_enable_ap_mode(SSID, AP_KEY, CYW43_AUTH_WPA2_AES_PSK);
    uint8_t mac[6];
    cyw43_wifi_get_mac(&cyw43_state, CYW43_ITF_AP, mac);
    snprintf(bssid, sizeof bssid, "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    struct netif *n = &cyw43_state.netif[CYW43_ITF_AP];
    ip4_addr_t ip, mask;
    IP4_ADDR(&ip, 192, 168, 4, 1);
    IP4_ADDR(&mask, 255, 255, 255, 0);
    netif_set_addr(n, &ip, &mask, &ip);
    cyw43_out = n->linkoutput;
    n->linkoutput = watched_out;
    if (dhcpd_start(&ip, &mask) || listen_on(AA_PORT))
        printf("lwip: a server did not start\n");
    plog_serve();
    btstart_init("RNS-E AA 00:00:00:00:00:00", &wifi);
    printf("wifi: access point %s, BSSID %s, the phone to 192.168.4.1:%u; bluetooth \"RNS-E AA\"\n", SSID, bssid, AA_PORT);
}

static void core1(void)
{
#if PICOAA_USBLOG
    /* The default alarm pool and USB serial here, so that their
     * interrupts are this core's and never core 0's (the card's command
     * line): the start-up skipped the pool (PICO_RUNTIME_SKIP_INIT_
     * DEFAULT_ALARM_POOL), and stdio_usb_init wants the pool's core. */
    alarm_pool_init_default();
    stdio_usb_init();
#endif
    /* The data side's interrupts, on this core, first. */
    multicore_fifo_clear_irq();
    irq_set_exclusive_handler(SIO_IRQ_FIFO, on_request);
    irq_set_priority(SIO_IRQ_FIFO, 0x40);
    irq_set_enabled(SIO_IRQ_FIFO, true);
    dma_channel_set_irq0_enabled((uint)dma_ch, true);
    irq_set_exclusive_handler(DMA_IRQ_0, on_dma);
    irq_set_priority(DMA_IRQ_0, 0x40);
    irq_set_enabled(DMA_IRQ_0, true);
    wireless_start();
    uint32_t turn = time_us_32();
    for (;;) {
        uint32_t now_us = time_us_32();
        if (now_us - turn > loop_max_us)
            loop_max_us = now_us - turn;
        turn = now_us;
        cyw43_arch_poll();
        if (link_pcb && link_pcb->ooseq)
            ooseq_seen++;
        take_fresh();
        if (link_pcb || link_dead) {
            if (link_dead)
                link_down("the phone closed the connection");
            else if (feed.ses.state == AA_S_FAILED)
                link_down("the session failed: the connection is closed");
            /* (Not while its bytes wait for room in the stream: then the
             * phone is held back, by us.) */
            else if (qt == qh && aa_feed_idle(&feed) && time_us_64() - heard_us > 6000000)
                link_down("nothing from the phone for 6 s: the connection is given up");
        }
        phone_bytes();
        if (link_pcb)
            aa_feed_run(&feed);
        stats();
        watch_cyw43();
        watch_unit();
#ifndef PICOAA_BT_STAYS
        /* (The experiment of btstart_radio: off once a session has run
         * for fifteen seconds.) */
        if (link_pcb && feed.ses.state == AA_S_AUTHED && link_us(NULL) - feed.ses.t_auth > 15000000)
            btstart_radio(0);
#endif
        led();
    }
}

static uint32_t core1_stack[16384 / 4];

/* ---- set-up ---------------------------------------------------------- */

static void setup_pio(void)
{
    uint off_cmd = pio_add_program(pc, &sd_cmd_program);
    pio_sm_config c;
    gpio_init(CLK_PIN);
    gpio_set_dir(CLK_PIN, GPIO_IN);
    gpio_disable_pulls(CLK_PIN);
    for (uint p = DAT0_PIN + 1; p <= DAT0_PIN + 3; p++) {
        gpio_init(p);
        gpio_set_dir(p, GPIO_IN);
        gpio_disable_pulls(p);
    }
    pio_gpio_init(pc, CMD_PIN);
    gpio_disable_pulls(CMD_PIN);
    pio_sm_set_consecutive_pindirs(pc, sm_cmd, CMD_PIN, 1, false);
    c = sd_cmd_program_get_default_config(off_cmd);
    sm_config_set_in_pins(&c, CMD_PIN);
    sm_config_set_out_pins(&c, CMD_PIN, 1);
    sm_config_set_set_pins(&c, CMD_PIN, 1);
    sm_config_set_jmp_pin(&c, CMD_PIN);
    sm_config_set_in_shift(&c, false, true, 32);
    sm_config_set_out_shift(&c, false, true, 32);
    pio_sm_init(pc, sm_cmd, off_cmd + sd_cmd_offset_start, &c);

    off_dat = pio_add_program(pd, &sd_dat_program);
    pio_gpio_init(pd, DAT0_PIN);
    gpio_disable_pulls(DAT0_PIN);
    pio_sm_set_consecutive_pindirs(pd, sm_dat, DAT0_PIN, 1, false);
    c = sd_dat_program_get_default_config(off_dat);
    sm_config_set_out_pins(&c, DAT0_PIN, 1);
    sm_config_set_set_pins(&c, DAT0_PIN, 1);
    sm_config_set_out_shift(&c, false, true, 32);
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
    pio_sm_init(pd, sm_dat, off_dat + sd_dat_offset_start, &c);

    dma_ch = dma_claim_unused_channel(true);
    {
        dma_channel_config d = dma_channel_get_default_config((uint)dma_ch);
        channel_config_set_transfer_data_size(&d, DMA_SIZE_32);
        channel_config_set_read_increment(&d, true);
        channel_config_set_write_increment(&d, false);
        channel_config_set_dreq(&d, pio_get_dreq(pd, sm_dat, true));
        dma_channel_configure((uint)dma_ch, &d, &pd->txf[sm_dat], blocks[0], CARD_BLOCK_WORDS, false);
    }
    pio_sm_set_enabled(pd, sm_dat, true);
    pio_sm_set_enabled(pc, sm_cmd, true);
}


int main(void)
{
    vreg_set_voltage(VREG_VOLTAGE_1_15);
    busy_wait_ms(2);
    set_sys_clock_khz(SYS_KHZ, true);
#if PICOAA_USBLOG
    stdio_uart_init(); /* (USB serial: core 1's, once it runs) */
#else
    stdio_init_all();
#endif
#if PICOAA_DESK
    sleep_ms(1500); /* (time to open the USB serial port) */
#endif
    gpio_init(LED_PIN);
    gpio_set_dir(LED_PIN, GPIO_OUT);
    plog_init();
    lock = spin_lock_init((uint)spin_lock_claim_unused(true));
    aastream_init(&stream, ring, LINK_BLOCKS);
    aastream_set_version(&stream, "picoaa " PICOW_COMMIT);
    {
        struct aa_session_cert cert = { hu_cert_pem, sizeof hu_cert_pem, HU_CERT_WIRE ? hu_cert_wire : NULL,
                                        HU_CERT_WIRE ? sizeof hu_cert_wire : 0, hu_key_pem, sizeof hu_key_pem };
        struct aa_sink sink;
        aa_streamsink_init(&streamsink, &stream, reading, NULL);
        aa_streamsink_sink(&streamsink, &sink);
        sink.room = ns_room;
        sink.begin = ns_begin;
        sink.add = ns_add;
        sink.end = ns_end;
        sink.videos_out = ns_videos_out;
        sink.key_asked = ns_key_asked;
        sink.input_take = ns_input_take;
        sink.phone = ns_phone;
        feed.event = on_event;
        aa_feed_init(&feed, link_send, link_us, NULL, &cert, AA_MAX_UNACKED, &sink);
        /* PICOAA_MIN_ACK_MS 70: a picture every 70 ms at most, some 14 a
         * second.  The 193 had decoded all 30 a phone sent (26 ms each
         * and 7 to show it), with no time left for its sound and keys
         * (bench, 2026-11-28; that was the disc's older viewer, which does
         * not pace the phone itself). */
        feed.min_ack_ms = PICOAA_MIN_ACK_MS;
    }
    link_sector = volume_link_sector();
    volume_link = link_sector_words;
    card_reset(&card);
    /* The card's PIOs (pio0, pio1) and DMA before the CYW43's (pio2). */
    setup_pio();
    printf("picoaa %s, built %s %s: an SD card of %u MiB with AALINK.BIN (%u blocks of RAM), %lu MHz\n", PICOW_COMMIT,
        __DATE__, __TIME__, VOLUME_SECTORS / 2048, (unsigned)LINK_BLOCKS, (unsigned long)(clock_get_hz(clk_sys) / 1000000));
    multicore_launch_core1_with_stack(core1, core1_stack, sizeof core1_stack);
    command_loop();
}
