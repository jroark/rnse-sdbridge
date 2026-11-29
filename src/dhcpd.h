/* The smallest DHCP server for the bridge's own access point: it gives
 * each device that asks one of 8 addresses after the bridge's own
 * (192.168.4.16 onwards, by the device's MAC), with the bridge as the
 * router.  lwIP (raw API, NO_SYS), called in lwIP's context. */
#ifndef DHCPD_H
#define DHCPD_H
#include "lwip/ip_addr.h"

/* Serve on port 67: ip is the bridge's address, mask its network's. */
int dhcpd_start(const ip4_addr_t *ip, const ip4_addr_t *mask);

#endif
