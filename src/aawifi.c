/* src/aawifi.h. */
#include <stdio.h>
#include <string.h>
#include "aawifi.h"

static uint8_t *varint(uint8_t *p, uint32_t v)
{
    while (v >= 0x80) {
        *p++ = (uint8_t)(v | 0x80);
        v >>= 7;
    }
    *p++ = (uint8_t)v;
    return p;
}

static uint8_t *pb_string(uint8_t *p, unsigned field, const char *s)
{
    size_t n = strlen(s);
    p = varint(p, field << 3 | 2);
    p = varint(p, (uint32_t)n);
    memcpy(p, s, n);
    return p + n;
}

static uint8_t *pb_uint(uint8_t *p, unsigned field, uint32_t v)
{
    return varint(varint(p, field << 3), v);
}

/* The header in front of the protobuf at out + 4 .. end. */
static size_t frame(uint8_t *out, unsigned id, const uint8_t *end)
{
    size_t n = (size_t)(end - out) - 4;
    out[0] = (uint8_t)(n >> 8);
    out[1] = (uint8_t)n;
    out[2] = (uint8_t)(id >> 8);
    out[3] = (uint8_t)id;
    return n + 4;
}

size_t aawifi_start_request(uint8_t *out, size_t room, const char *ip, uint32_t port)
{
    if (room < 4 + 2 + strlen(ip) + 6 || strlen(ip) > 127)
        return 0;
    uint8_t *p = out + 4;
    p = pb_string(p, 1, ip);
    p = pb_uint(p, 2, port);
    return frame(out, AAWIFI_START_REQUEST, p);
}

size_t aawifi_info_response(uint8_t *out, size_t room, const char *ssid, const char *key, const char *bssid)
{
    size_t a = strlen(ssid), b = strlen(key), c = strlen(bssid);
    if (a > 127 || b > 127 || c > 127 || room < 4 + 3 * 2 + a + b + c + 4)
        return 0;
    uint8_t *p = out + 4;
    p = pb_string(p, 1, ssid);
    p = pb_string(p, 2, key);
    p = pb_string(p, 3, bssid);
    p = pb_uint(p, 4, AAWIFI_WPA2_PERSONAL);
    p = pb_uint(p, 5, AAWIFI_AP_DYNAMIC);
    return frame(out, AAWIFI_INFO_RESPONSE, p);
}

size_t aawifi_frame(const uint8_t *p, size_t n, unsigned *id, const uint8_t **body, size_t *body_n)
{
    if (n < 4)
        return 0;
    size_t len = (size_t)p[0] << 8 | p[1];
    if (n < len + 4)
        return 0;
    *id = (unsigned)p[2] << 8 | p[3];
    *body = p + 4;
    *body_n = len;
    return len + 4;
}

/* (Up to 10 bytes: a negative int32 is sent as 64 bits.) */
static int get_varint(const uint8_t **pp, const uint8_t *e, uint64_t *v)
{
    const uint8_t *p = *pp;
    uint64_t x = 0;
    int s = 0;
    while (p < e && s < 70) {
        uint8_t b = *p++;
        x |= (uint64_t)(b & 0x7f) << s;
        s += 7;
        if (!(b & 0x80)) {
            *v = x;
            *pp = p;
            return 0;
        }
    }
    return -1;
}

void aawifi_describe(const uint8_t *p, size_t n, char *out, size_t room)
{
    const uint8_t *e = p + n;
    size_t at = 0;
    if (room)
        out[0] = 0;
    while (p < e && at + 1 < room) {
        uint64_t key, v;
        int k;
        if (get_varint(&p, e, &key))
            break;
        if ((key & 7) == 0) {
            if (get_varint(&p, e, &v))
                break;
            if (v >> 31) /* an int32 below 0 */
                k = snprintf(out + at, room - at, "%s%lu=%ld", at ? " " : "", (unsigned long)(key >> 3), (long)(int32_t)(uint32_t)v);
            else
                k = snprintf(out + at, room - at, "%s%lu=%lu", at ? " " : "", (unsigned long)(key >> 3), (unsigned long)v);
        } else if ((key & 7) == 2) {
            if (get_varint(&p, e, &v) || v > (uint64_t)(e - p))
                break;
            k = snprintf(out + at, room - at, "%s%lu='%.*s'", at ? " " : "", (unsigned long)(key >> 3), (int)v, (const char *)p);
            p += v;
        } else {
            k = snprintf(out + at, room - at, "%s(wire type %lu)", at ? " " : "", (unsigned long)(key & 7));
            p = e;
        }
        if (k < 0)
            break;
        at += (size_t)k < room - at ? (size_t)k : room - at - 1;
    }
}
