/* The RP2350B-Plus-W's desk probe (PICOPROBE.UF2), before the bridge is
 * ported to it: are its Wi-Fi and its Bluetooth good enough, together?
 *
 *   - an access point, "rnse-aa" (WPA2, key rnsetest1234), the board at
 *     192.168.4.1, with a DHCP server;
 *   - TCP 5001: everything sent to it is counted (the phone's direction);
 *     TCP 5002: sends as fast as it can (the other way): picow/tcptest.py
 *     on a Mac that has joined rnse-aa;
 *   - http://192.168.4.1/: this log;
 *   - Bluetooth Classic, "RNS-E AA": the wireless Android Auto start
 *     (src/btstart.h) to 192.168.4.1:5288; TCP 5288 takes the phone and
 *     counts what it sends (no session: that is the bridge's job);
 *
 * and once a second over USB (the board's USB-C, a serial port) and
 * UART0 (GP0, 115200): KB/s each way, the phone, Bluetooth's state. */
#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "hardware/clocks.h"
#include "hardware/vreg.h"
#include "lwip/tcp.h"
#include "../src/btstart.h"
#include "../src/dhcpd.h"
#include "plog.h"

#define SSID "rnse-aa"
#define KEY "rnsetest1234"
#define AA_PORT 5288

static char bssid[18];
static const struct btstart_wifi wifi = {SSID, KEY, bssid, "192.168.4.1", AA_PORT};

struct counter {
    volatile uint32_t bytes, conns;
    struct tcp_pcb *pcb;
};
static struct counter sink, source, phone;

static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    struct counter *c = arg;
    (void)err;
    if (!p) {
        printf("tcp: %s closed\n", c == &phone ? "the phone" : "the Mac");
        tcp_arg(pcb, NULL);
        tcp_recv(pcb, NULL);
        tcp_close(pcb);
        if (c->pcb == pcb)
            c->pcb = NULL;
        if (c == &phone)
            btstart_session(0);
        return ERR_OK;
    }
    if (c == &phone && c->bytes == 0) {
        uint8_t b[16];
        int n = pbuf_copy_partial(p, b, sizeof b, 0);
        printf("tcp: the phone's first bytes:");
        for (int i = 0; i < n; i++)
            printf(" %02x", b[i]);
        printf("\n");
    }
    c->bytes += p->tot_len;
    tcp_recved(pcb, p->tot_len);
    pbuf_free(p);
    return ERR_OK;
}

static const uint8_t filler[1460];

static void fill(struct tcp_pcb *pcb)
{
    while (tcp_sndbuf(pcb) >= sizeof filler && tcp_sndqueuelen(pcb) < TCP_SND_QUEUELEN - 2)
        if (tcp_write(pcb, filler, sizeof filler, 0) != ERR_OK)
            break;
    tcp_output(pcb);
}

static err_t on_sent(void *arg, struct tcp_pcb *pcb, u16_t len)
{
    struct counter *c = arg;
    c->bytes += len;
    fill(pcb);
    return ERR_OK;
}

static void on_err(void *arg, err_t err)
{
    struct counter *c = arg;
    printf("tcp: %s error %d\n", c == &phone ? "the phone's link" : "the Mac's link", err);
    c->pcb = NULL;
    if (c == &phone)
        btstart_session(0);
}

static err_t on_accept(void *arg, struct tcp_pcb *pcb, err_t err)
{
    struct counter *c = arg;
    if (err != ERR_OK || !pcb)
        return ERR_VAL;
    if (c->pcb) {
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    c->pcb = pcb;
    c->conns++;
    tcp_arg(pcb, c);
    tcp_err(pcb, on_err);
    tcp_nagle_disable(pcb);
    tcp_recv(pcb, on_recv);
    if (c == &source) {
        tcp_sent(pcb, on_sent);
        fill(pcb);
    }
    if (c == &phone) {
        printf("tcp: the phone connected to %u\n", AA_PORT);
        btstart_session(1);
    } else {
        printf("tcp: a connection to %s\n", c == &sink ? "the sink (5001)" : "the source (5002)");
    }
    return ERR_OK;
}

static int listen_on(uint16_t port, struct counter *c)
{
    struct tcp_pcb *l = tcp_new_ip_type(IPADDR_TYPE_V4);
    if (!l || tcp_bind(l, IP_ANY_TYPE, port) != ERR_OK)
        return -1;
    l = tcp_listen_with_backlog(l, 1);
    if (!l)
        return -1;
    tcp_arg(l, c);
    tcp_accept(l, on_accept);
    return 0;
}

int main(void)
{
#if SYS_KHZ > 150000
    vreg_set_voltage(VREG_VOLTAGE_1_20);
    sleep_ms(2);
#endif
    set_sys_clock_khz(SYS_KHZ, true);
    stdio_init_all();
    sleep_ms(1500);
    plog_init();
    printf("\npicoprobe %s: RP2350B-Plus-W, %lu MHz\n", PICOW_COMMIT, (unsigned long)(clock_get_hz(clk_sys) / 1000000));

    if (cyw43_arch_init()) {
        printf("the CYW43 did not start\n");
        for (;;)
            tight_loop_contents();
    }
    cyw43_arch_enable_ap_mode(SSID, KEY, CYW43_AUTH_WPA2_AES_PSK);
    uint8_t mac[6];
    cyw43_wifi_get_mac(&cyw43_state, CYW43_ITF_AP, mac);
    snprintf(bssid, sizeof bssid, "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    printf("wifi: access point %s (key %s), BSSID %s\n", SSID, KEY, bssid);

    cyw43_arch_lwip_begin();
    struct netif *n = &cyw43_state.netif[CYW43_ITF_AP];
    ip4_addr_t ip, mask, gw;
    IP4_ADDR(&ip, 192, 168, 4, 1);
    IP4_ADDR(&mask, 255, 255, 255, 0);
    IP4_ADDR(&gw, 192, 168, 4, 1);
    netif_set_addr(n, &ip, &mask, &gw);
    int bad = dhcpd_start(&ip, &mask) | listen_on(5001, &sink) | listen_on(5002, &source) | listen_on(AA_PORT, &phone);
    plog_serve();
    cyw43_arch_lwip_end();
    if (bad)
        printf("lwip: a server did not start\n");

    btstart_init("RNS-E AA 00:00:00:00:00:00", &wifi);

    uint32_t last_in = 0, last_out = 0, last_phone = 0;
    absolute_time_t next = make_timeout_time_ms(1000);
    for (int t = 1;; t++) {
        sleep_until(next);
        next = delayed_by_ms(next, 1000);
        uint32_t i = sink.bytes, o = source.bytes, ph = phone.bytes;
        struct btstart_stats b;
        static int last_stas = -1;
        uint8_t macs[4 * 6];
        int stas = 4;
        cyw43_arch_lwip_begin();
        btstart_stats(&b);
        cyw43_wifi_ap_get_stas(&cyw43_state, &stas, macs);
        cyw43_arch_lwip_end();
        if (stas != last_stas) {
            printf("wifi: %d device%s on", stas, stas == 1 ? "" : "s");
            for (int k = 0; k < stas && k < 4; k++)
                printf(" %02x:%02x:%02x:%02x:%02x:%02x", macs[6 * k], macs[6 * k + 1], macs[6 * k + 2], macs[6 * k + 3],
                    macs[6 * k + 4], macs[6 * k + 5]);
            printf("\n");
            last_stas = stas;
        }
        printf("t %d: wifi %d on; in %lu KB/s, out %lu KB/s, phone %lu KB/s (%lu in all); bt paired %d hs %d aa %d starts %d last %u\n", t, stas,
            (unsigned long)((i - last_in) / 1024), (unsigned long)((o - last_out) / 1024), (unsigned long)((ph - last_phone) / 1024),
            (unsigned long)ph, b.paired, b.hsp_up, b.aa_up, b.starts, b.last_id);
        last_in = i, last_out = o, last_phone = ph;
        cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, t & 1);
    }
}
