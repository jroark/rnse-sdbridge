/* src/aawifi.c on the host: the frames byte for byte, as worked out by
 * hand from WirelessAndroidAutoDongle's protos (proto2; ip_address 1,
 * port 2; ssid 1, key 2, bssid 3, security_mode 4 = WPA2_PERSONAL 8,
 * access_point_type 5 = DYNAMIC 1) and framing (payload length, id, both
 * 16 bits big-endian). */
#include <stdio.h>
#include <string.h>
#include "aawifi.h"

static int fails;

static void check(const char *what, const uint8_t *got, size_t n, const uint8_t *want, size_t wn)
{
    if (n == wn && !memcmp(got, want, n)) {
        printf("ok   %s\n", what);
        return;
    }
    fails++;
    printf("FAIL %s: got", what);
    for (size_t i = 0; i < n; i++)
        printf(" %02x", got[i]);
    printf("\n");
}

int main(void)
{
    uint8_t b[256];
    size_t n;

    /* 0a 0b "192.168.4.1" 10 a8 29 (5288 = 0x14a8: a8 29), 16 bytes. */
    static const uint8_t start[] = {0x00, 0x10, 0x00, 0x01, 0x0a, 0x0b, '1', '9', '2', '.', '1', '6', '8', '.', '4', '.', '1',
        0x10, 0xa8, 0x29};
    n = aawifi_start_request(b, sizeof b, "192.168.4.1", 5288);
    check("WifiStartRequest", b, n, start, sizeof start);

    static const uint8_t info[] = {0x00, 0x2e, 0x00, 0x03, /* 9 + 14 + 19 + 4 */
        0x0a, 0x07, 'r', 'n', 's', 'e', '-', 'a', 'a',
        0x12, 0x0c, 'r', 'n', 's', 'e', 't', 'e', 's', 't', '1', '2', '3', '4',
        0x1a, 0x11, '2', '8', ':', 'c', 'd', ':', 'c', '1', ':', '0', '0', ':', '1', '2', ':', '3', '4',
        0x20, 0x08, 0x28, 0x01};
    n = aawifi_info_response(b, sizeof b, "rnse-aa", "rnsetest1234", "28:cd:c1:00:12:34");
    check("WifiInfoResponse", b, n, info, sizeof info);

    if (aawifi_start_request(b, 10, "192.168.4.1", 5288) != 0)
        fails++, printf("FAIL a frame too big for its room was made\n");
    else
        printf("ok   no frame without room\n");

    /* A WifiInfoRequest (empty) and half a WifiConnectStatus (status 0)
     * as the phone might send them in one RFCOMM packet. */
    static const uint8_t in[] = {0x00, 0x00, 0x00, 0x02, 0x00, 0x02, 0x00, 0x06, 0x08};
    unsigned id;
    const uint8_t *body;
    size_t bn, k = aawifi_frame(in, sizeof in, &id, &body, &bn);
    if (k != 4 || id != 2 || bn != 0)
        fails++, printf("FAIL the first frame: %zu bytes, id %u\n", k, id);
    else
        printf("ok   WifiInfoRequest split off\n");
    if (aawifi_frame(in + 4, sizeof in - 4, &id, &body, &bn) != 0)
        fails++, printf("FAIL half a frame was taken\n");
    else
        printf("ok   half a frame waits\n");

    char text[128];
    aawifi_describe(info + 4, sizeof info - 4, text, sizeof text);
    if (strcmp(text, "1='rnse-aa' 2='rnsetest1234' 3='28:cd:c1:00:12:34' 4=8 5=1"))
        fails++, printf("FAIL describe: %s\n", text);
    else
        printf("ok   described: %s\n", text);

    /* The phone's WifiConnectStatus on the desk, 2026-11-28: status -11,
     * an int32 sent as ten bytes. */
    static const uint8_t status[] = {0x08, 0xf5, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x01};
    aawifi_describe(status, sizeof status, text, sizeof text);
    if (strcmp(text, "1=-11"))
        fails++, printf("FAIL a negative status: %s\n", text);
    else
        printf("ok   a negative status: %s\n", text);

    printf("%s\n", fails ? "aawifi: FAILED" : "aawifi: all passed");
    return fails != 0;
}
