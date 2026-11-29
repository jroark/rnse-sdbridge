/* src/dhcpd.h: DISCOVER answered with an OFFER, REQUEST with an ACK (or a
 * NAK for an address we did not give), nothing else. */
#include <stdio.h>
#include <string.h>
#include "lwip/udp.h"
#include "lwip/pbuf.h"
#include "dhcpd.h"

#define LEASES 8
#define FIRST 16
#define LEASE_S (24 * 3600)

/* The fixed part of a DHCP message (RFC 2131) and the magic cookie. */
#define OP 0
#define XID 4
#define CIADDR 12
#define YIADDR 16
#define SIADDR 20
#define CHADDR 28
#define COOKIE 236
#define OPTIONS 240

static struct udp_pcb *pcb;
static ip4_addr_t self, netmask;
static uint8_t macs[LEASES][6];

static const uint8_t *option(const uint8_t *m, int n, uint8_t code)
{
    for (int i = OPTIONS; i < n;) {
        uint8_t c = m[i];
        if (c == 255)
            break;
        if (c == 0) {
            i++;
            continue;
        }
        if (i + 1 >= n || i + 2 + m[i + 1] > n)
            break;
        if (c == code)
            return m + i;
        i += 2 + m[i + 1];
    }
    return NULL;
}

/* The lease for this MAC, a new one if there is room: -1 when full. */
static int lease(const uint8_t *mac)
{
    static const uint8_t none[6];
    for (int i = 0; i < LEASES; i++)
        if (!memcmp(macs[i], mac, 6))
            return i;
    for (int i = 0; i < LEASES; i++)
        if (!memcmp(macs[i], none, 6)) {
            memcpy(macs[i], mac, 6);
            return i;
        }
    return -1;
}

static uint8_t *put(uint8_t *o, uint8_t code, const void *v, uint8_t n)
{
    *o++ = code;
    *o++ = n;
    memcpy(o, v, n);
    return o + n;
}

static void reply(const uint8_t *req, uint8_t type, uint32_t yiaddr)
{
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, 300, PBUF_RAM);
    if (!p)
        return;
    uint8_t *m = p->payload;
    memset(m, 0, 300);
    m[OP] = 2;  /* reply */
    m[1] = 1;   /* Ethernet */
    m[2] = 6;
    memcpy(m + XID, req + XID, 4);
    memcpy(m + 10, req + 10, 2); /* flags */
    memcpy(m + YIADDR, &yiaddr, 4);
    memcpy(m + SIADDR, &self.addr, 4);
    memcpy(m + CHADDR, req + CHADDR, 16);
    static const uint8_t cookie[4] = {99, 130, 83, 99};
    memcpy(m + COOKIE, cookie, 4);
    uint8_t *o = m + OPTIONS;
    o = put(o, 53, &type, 1);
    o = put(o, 54, &self.addr, 4);
    if (type != 6) {
        uint8_t t[4] = {LEASE_S >> 24, LEASE_S >> 16 & 255, LEASE_S >> 8 & 255, LEASE_S & 255};
        o = put(o, 51, t, 4);
        o = put(o, 1, &netmask.addr, 4);
        o = put(o, 3, &self.addr, 4);
        o = put(o, 6, &self.addr, 4);
    }
    *o++ = 255;
    pbuf_realloc(p, (u16_t)(o - m < 300 ? 300 : o - m));
    ip_addr_t to;
    IP_ADDR4(&to, 255, 255, 255, 255);
    udp_sendto(pcb, p, &to, 68);
    pbuf_free(p);
}

static void on_packet(void *arg, struct udp_pcb *u, struct pbuf *p, const ip_addr_t *from, u16_t port)
{
    (void)arg, (void)u, (void)from, (void)port;
    uint8_t m[548];
    int n = pbuf_copy_partial(p, m, sizeof m, 0);
    pbuf_free(p);
    if (n < OPTIONS + 3 || m[OP] != 1 || m[1] != 1 || m[2] != 6)
        return;
    const uint8_t *t = option(m, n, 53);
    if (!t || t[1] != 1)
        return;
    int i = lease(m + CHADDR);
    if (i < 0)
        return;
    uint32_t mine = self.addr & netmask.addr;
    ip4_addr_t a;
    IP4_ADDR(&a, 0, 0, 0, FIRST + i);
    uint32_t yi = mine | (a.addr & ~netmask.addr);
    const uint8_t *mac = m + CHADDR;
    if (t[2] == 1) {  /* DISCOVER */
        printf("dhcp: %02x:%02x:%02x:%02x:%02x:%02x asks, offered .%u\n", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], FIRST + i);
        reply(m, 2, yi);
    } else if (t[2] == 3) {  /* REQUEST */
        const uint8_t *r = option(m, n, 50);
        uint32_t want;
        if (r && r[1] == 4)
            memcpy(&want, r + 2, 4);
        else
            memcpy(&want, m + CIADDR, 4);
        printf("dhcp: %02x:%02x:%02x:%02x:%02x:%02x requests, %s\n", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
            want == yi ? "acknowledged" : "refused (not the address it was given)");
        reply(m, want == yi ? 5 : 6, yi);
    }
}

int dhcpd_start(const ip4_addr_t *ip, const ip4_addr_t *mask)
{
    self = *ip;
    netmask = *mask;
    pcb = udp_new();
    if (!pcb)
        return -1;
    ip_set_option(pcb, SOF_BROADCAST);
    if (udp_bind(pcb, IP_ANY_TYPE, 67) != ERR_OK)
        return -1;
    udp_recv(pcb, on_packet, NULL);
    return 0;
}
