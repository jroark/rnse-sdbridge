#define PLOG_OWN
#include "plog.h"
#include <stdarg.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/rand.h"
#include "hardware/sync.h"
#include "hardware/watchdog.h"
#include "lwip/tcp.h"
#include "../src/aalink.h"

/* Fewer pages than AALINK_LOG_PAGES (RAM, the stream's first): older
 * ones read as empty.  16 pages, ~8 KB, some minutes of the log. */
#define KEEP 16u
#define ROOM (KEEP * AALINK_LOG_BYTES)

static uint8_t ring[ROOM];
static volatile uint32_t written;
static uint32_t boot_id;
static int line_start = 1;

static void __not_in_flash_func(keep)(const char *p, uint32_t n)
{
    uint32_t at = written, i;
    for (i = 0; i < n; i++)
        ring[(at + i) % ROOM] = (uint8_t)p[i];
    __asm__ volatile("" ::: "memory");
    written = at + n;
}

static void keep_text(const char *p, int n)
{
    int i, from = 0;
    uint32_t s = save_and_disable_interrupts();
    for (i = 0; i < n; i++) {
        if (line_start) {
            char t[24];
            uint32_t ms = to_ms_since_boot(get_absolute_time()), sec = ms / 1000;
            int k = sizeof t;
            t[--k] = ' ';
            t[--k] = (char)('0' + ms % 10);
            t[--k] = (char)('0' + ms / 10 % 10);
            t[--k] = (char)('0' + ms / 100 % 10);
            t[--k] = '.';
            do {
                t[--k] = (char)('0' + sec % 10);
                sec /= 10;
            } while (sec);
            keep(p + from, (uint32_t)(i - from));
            from = i;
            keep(t + k, (uint32_t)(sizeof t - (size_t)k));
            line_start = 0;
        }
        if (p[i] == '\n')
            line_start = 1;
    }
    keep(p + from, (uint32_t)(n - from));
    restore_interrupts(s);
}

int plog_printf(const char *fmt, ...)
{
    char text[320];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    if (n < 0)
        return n;
    if (n >= (int)sizeof text)
        n = sizeof text - 1;
    fwrite(text, 1, (size_t)n, stdout);
    keep_text(text, n);
    return n;
}

void __not_in_flash_func(plog_sector)(uint32_t what, uint32_t *w)
{
    uint32_t total = written, newest = total / AALINK_LOG_BYTES, behind = (newest - what) % AALINK_LOG_PAGES;
    uint32_t page, used = 0, i, at;
    for (i = 0; i < 128; i++)
        w[i] = 0;
    if (behind > newest || behind >= KEEP) {
        page = behind > newest ? what % AALINK_LOG_PAGES : newest - behind;
    } else {
        page = newest - behind;
        used = page < newest ? AALINK_LOG_BYTES : total % AALINK_LOG_BYTES;
    }
    w[0] = AALINK_LOG_MAGIC;
    w[1] = page;
    w[2] = used;
    w[3] = newest;
    w[4] = boot_id;
    at = (page % KEEP) * AALINK_LOG_BYTES;
    for (i = 0; i < used; i++)
        w[5 + i / 4] |= (uint32_t)ring[at + i] << (24 - 8 * (i % 4));
}

void plog_init(void)
{
    boot_id = get_rand_32() | 1;
    plog_printf("picow %s, built %s %s: started (%s)\n", PICOW_COMMIT, __DATE__, __TIME__,
        watchdog_caused_reboot() ? "after the watchdog" : "power on or reset");
}

/* ---- http://192.168.4.1/: the log whole, oldest first ---------------- */

struct client {
    uint32_t at, end;
    int head_sent;
};
static struct client clients[2];

static void serve_more(struct tcp_pcb *pcb, struct client *c)
{
    static const char head[] = "HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\nConnection: close\r\n\r\n";
    if (!c->head_sent) {
        if (tcp_write(pcb, head, sizeof head - 1, 0) != ERR_OK)
            return;
        c->head_sent = 1;
    }
    while (c->at != c->end && tcp_sndbuf(pcb) > 0) {
        uint8_t buf[512];
        uint32_t n = c->end - c->at, i;
        if (n > sizeof buf)
            n = sizeof buf;
        if (n > tcp_sndbuf(pcb))
            n = tcp_sndbuf(pcb);
        for (i = 0; i < n; i++)
            buf[i] = ring[(c->at + i) % ROOM];
        if (tcp_write(pcb, buf, (u16_t)n, TCP_WRITE_FLAG_COPY) != ERR_OK)
            break;
        c->at += n;
    }
    tcp_output(pcb);
    if (c->at == c->end) {
        tcp_arg(pcb, NULL);
        tcp_sent(pcb, NULL);
        tcp_recv(pcb, NULL);
        c->end = c->at = 0;
        c->head_sent = -1;
        tcp_close(pcb);
    }
}

static err_t on_sent(void *arg, struct tcp_pcb *pcb, u16_t len)
{
    (void)len;
    if (arg)
        serve_more(pcb, arg);
    return ERR_OK;
}

static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    (void)arg, (void)err;
    if (p) {
        tcp_recved(pcb, p->tot_len);
        pbuf_free(p);
    }
    return ERR_OK;
}

static void on_err(void *arg, err_t err)
{
    struct client *c = arg;
    (void)err;
    if (c) {
        c->at = c->end = 0;
        c->head_sent = -1;
    }
}

static err_t on_accept(void *arg, struct tcp_pcb *pcb, err_t err)
{
    (void)arg;
    if (err != ERR_OK || !pcb)
        return ERR_VAL;
    struct client *c = NULL;
    for (unsigned i = 0; i < 2; i++)
        if (clients[i].head_sent <= 0 && clients[i].at == clients[i].end)
            c = &clients[i];
    if (!c) {
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    c->end = written;
    c->at = c->end > ROOM ? c->end - ROOM : 0;
    c->head_sent = 0;
    tcp_arg(pcb, c);
    tcp_sent(pcb, on_sent);
    tcp_recv(pcb, on_recv);
    tcp_err(pcb, on_err);
    serve_more(pcb, c);
    return ERR_OK;
}

void plog_serve(void)
{
    struct tcp_pcb *l = tcp_new_ip_type(IPADDR_TYPE_V4);
    if (!l || tcp_bind(l, IP_ANY_TYPE, 80) != ERR_OK || !(l = tcp_listen_with_backlog(l, 2))) {
        plog_printf("the log's server did not start\n");
        return;
    }
    tcp_accept(l, on_accept);
}
