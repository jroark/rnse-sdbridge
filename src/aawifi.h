/* Wireless Android Auto's start, the messages (src/btstart.h has the
 * Bluetooth around them): each [payload length, 2 bytes big-endian]
 * [id, 2 bytes big-endian][protobuf], as WirelessAndroidAutoDongle sends
 * them.  Plain C with no SDK (tests/aawifi_host.c). */
#ifndef AAWIFI_H
#define AAWIFI_H
#include <stddef.h>
#include <stdint.h>

enum {
    AAWIFI_START_REQUEST = 1,   /* head unit: ip_address (1), port (2) */
    AAWIFI_INFO_REQUEST = 2,    /* phone */
    AAWIFI_INFO_RESPONSE = 3,   /* head unit: ssid (1), key (2), bssid (3), security_mode (4), access_point_type (5) */
    AAWIFI_VERSION_REQUEST = 4,
    AAWIFI_VERSION_RESPONSE = 5,
    AAWIFI_CONNECT_STATUS = 6,  /* phone */
    AAWIFI_START_RESPONSE = 7,  /* phone */
};
#define AAWIFI_WPA2_PERSONAL 8
#define AAWIFI_AP_DYNAMIC 1

/* A frame made in out (room bytes): its length, or 0 when it does not fit. */
size_t aawifi_start_request(uint8_t *out, size_t room, const char *ip, uint32_t port);
size_t aawifi_info_response(uint8_t *out, size_t room, const char *ssid, const char *key, const char *bssid);

/* The first frame of the n bytes at p: the bytes it takes (its id and
 * protobuf in *id, *body, *body_n), 0 when it is not all there yet. */
size_t aawifi_frame(const uint8_t *p, size_t n, unsigned *id, const uint8_t **body, size_t *body_n);

/* A protobuf's fields as text ("1=5 2='abc'"), for the log. */
void aawifi_describe(const uint8_t *p, size_t n, char *out, size_t room);

#endif
