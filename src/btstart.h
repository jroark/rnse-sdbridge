/* Wireless Android Auto's start over Bluetooth Classic, on the CYW43439
 * with BTstack (the RP2350B-Plus-W): the bridge is a headset (HSP HS)
 * and has the "AA Wireless" RFCOMM service (UUID
 * 4de17a00-52cb-11e6-bdf4-0800200c9a66, channel 8).  Until the phone is
 * on the Wi-Fi it connects to each phone it is paired with as a headset
 * every 20 s; the phone then opens the AA channel and is told where the
 * head unit is:
 *
 *   bridge  WifiStartRequest  (1) ip, port
 *   phone   WifiInfoRequest   (2)
 *   bridge  WifiInfoResponse  (3) ssid, key, bssid, WPA2-Personal, dynamic
 *   phone   WifiStartResponse (7), WifiConnectStatus (6)    (logged)
 *
 * each as [payload length, 2 bytes big-endian][id, 2 bytes][protobuf],
 * as WirelessAndroidAutoDongle does it; the phone then joins the access
 * point and connects to ip:port over TCP.
 *
 * Runs in the CYW43's async context (BTstack's run loop): call from
 * there, after cyw43_arch_init. */
#ifndef BTSTART_H
#define BTSTART_H
#include <stdint.h>

struct btstart_wifi {
    const char *ssid, *key;
    const char *bssid;   /* "aa:bb:cc:dd:ee:ff", the access point's MAC */
    const char *ip;      /* the bridge on that network */
    uint16_t port;       /* where it listens for the phone */
};

/* Start: the name the phone shows ("... 00:00:00:00:00:00" gets the
 * board's address), the Wi-Fi the phone is to be sent to (kept, not
 * copied). */
void btstart_init(const char *name, const struct btstart_wifi *wifi);

/* The phone's session is up (1) or gone (0): no headset calls while
 * it is up. */
void btstart_session(int up);
/* The Bluetooth radio off (0) or on (1): btstart.c. */
void btstart_radio(int on);

/* For a status line: phones paired, AA starts done, the last message. */
struct btstart_stats {
    int paired, starts, hsp_up, aa_up;
    unsigned last_id;
};
void btstart_stats(struct btstart_stats *s);

#endif
