/* The bridge's card, volume and checksums on the host, with no RP2040:
 *
 *   sh sdbridge/tests/run.sh
 *
 * Commands are sent as sdk/src/sd.c and sdk/examples/linkbench send
 * them, as frames of six bytes, and the answers are taken apart as a
 * host takes them. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/card.h"
#include "../src/crc.h"
#include "../src/volume.h"
#include "../src/aap.h"
#include "../src/aastream.h"
#include "../aaviewer/adpcm.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static struct card card;

/* A command frame, CRC7 and end bit included. */
static void frame(uint8_t index, uint32_t arg, uint8_t *b)
{
    b[0] = (uint8_t)(0x40 | index);
    b[1] = (uint8_t)(arg >> 24);
    b[2] = (uint8_t)(arg >> 16);
    b[3] = (uint8_t)(arg >> 8);
    b[4] = (uint8_t)arg;
    b[5] = (uint8_t)(crc7(b, 5) << 1 | 1);
}

/* The response's bytes out of the reply's words; their number. */
static int bytes(const struct reply *r, uint8_t *b)
{
    int n, i;
    if (!r->nwords)
        return 0;
    n = (int)(r->words[0] + 1) / 8;
    for (i = 0; i < n; i++)
        b[i] = (uint8_t)(r->words[1 + i / 4] >> (24 - 8 * (i % 4)));
    return n;
}

/* A command, through the same two words the command state machine
 * pushes; the response's bytes in b, their number returned. */
static int send(uint8_t index, uint32_t arg, struct reply *r, uint8_t *b)
{
    uint8_t f[6], back[6];
    uint64_t bits = 0;
    uint32_t w0, w1;
    int i;
    frame(index, arg, f);
    for (i = 0; i < 6; i++)
        bits = bits << 8 | f[i];
    /* Bits 46-15, and 14-0 at the top of the second word. */
    w0 = (uint32_t)(bits >> 15);
    w1 = (uint32_t)(bits & 0x7fff) << 17;
    card_frame(w0, w1, back);
    CHECK(memcmp(f, back, 6) == 0);
    card_command(&card, back, r);
    return bytes(r, b);
}

static uint32_t r32(const uint8_t *b)
{
    return (uint32_t)b[1] << 24 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 8 | b[4];
}

/* A short response as a host checks it: index, CRC, end bit. */
static int short_ok(const uint8_t *b, int n, uint8_t index, int crc)
{
    if (n != 6 || (b[0] & 0xc0) != 0 || (b[0] & 0x3f) != index || !(b[5] & 1))
        return 0;
    return !crc || crc7(b, 5) == b[5] >> 1;
}

static uint32_t bits_of(const uint8_t *reg, int hi, int lo)
{
    uint32_t v = 0;
    int b;
    for (b = hi; b >= lo; b--)
        v = v << 1 | ((reg[15 - b / 8] >> (b % 8)) & 1);
    return v;
}

static void test_crc(void)
{
    uint8_t f[6];
    uint32_t ones[128];
    int i;
    /* The SD specification's examples. */
    frame(0, 0, f);
    CHECK(f[5] == 0x95);
    frame(8, 0x1aa, f);
    CHECK(f[5] == 0x87);
    frame(17, 0, f);
    CHECK(f[5] == 0x55);
    for (i = 0; i < 128; i++)
        ones[i] = 0xffffffff;
    CHECK(crc16_words(ones, 128) == 0x7fa1);
}

static void test_start(void)
{
    struct reply r;
    uint8_t b[17];
    uint32_t rca, ocr, c_size, mult, len;
    int n, i;
    card_reset(&card);
    n = send(0, 0, &r, b);
    CHECK(n == 0);
    n = send(8, 0x1aa, &r, b);
    CHECK(short_ok(b, n, 8, 1) && (r32(b) & 0xfff) == 0x1aa);
    /* The first ACMD41 busy, the second ready; standard capacity. */
    for (i = 0; i < 2; i++) {
        n = send(55, 0, &r, b);
        CHECK(short_ok(b, n, 55, 1) && (r32(b) & 0x20));
        n = send(41, 0x40ff0000, &r, b);
        CHECK(n == 6 && (b[0] & 0x3f) == 0x3f && b[5] == 0xff);
        ocr = r32(b);
        CHECK(!!(ocr & 0x80000000) == (i == 1));
        CHECK(!(ocr & 0x40000000));
    }
    n = send(2, 0, &r, b);
    CHECK(n == 17 && b[0] == 0x3f && crc7(b + 1, 15) == b[16] >> 1 && (b[16] & 1));
    n = send(3, 0, &r, b);
    CHECK(short_ok(b, n, 3, 1));
    rca = r32(b) >> 16;
    CHECK(rca != 0);
    CHECK(((r32(b) >> 9) & 15) == IDENT);
    n = send(9, rca << 16, &r, b);
    CHECK(n == 17 && crc7(b + 1, 15) == b[16] >> 1);
    c_size = bits_of(b + 1, 73, 62);
    mult = bits_of(b + 1, 49, 47);
    len = bits_of(b + 1, 83, 80);
    CHECK(((c_size + 1) << (mult + 2)) * (1u << len) == VOLUME_SECTORS * 512);
    CHECK(bits_of(b + 1, 127, 126) == 0);
    CHECK(bits_of(b + 1, 12, 12) == 1);
    n = send(10, rca << 16, &r, b);
    CHECK(n == 17 && memcmp(b + 1, card_cid, 16) == 0);
    /* Not this card's address: no answer. */
    n = send(9, (rca + 1) << 16, &r, b);
    CHECK(n == 0);
    n = send(7, rca << 16, &r, b);
    CHECK(short_ok(b, n, 7, 1) && ((r32(b) >> 9) & 15) == STBY);
    CHECK(!(r32(b) & 0xfff80000));
    CHECK(card.state == TRAN);
    n = send(16, 512, &r, b);
    CHECK(short_ok(b, n, 16, 1) && ((r32(b) >> 9) & 15) == TRAN && (r32(b) & 0x100));
    n = send(13, rca << 16, &r, b);
    CHECK(short_ok(b, n, 13, 1) && !(r32(b) & 0xfff80000));
}

static void test_reads(void)
{
    struct reply r;
    uint8_t b[17];
    int n;
    n = send(17, 1234 * 512, &r, b);
    CHECK(short_ok(b, n, 17, 1) && r.read == 1 && r.sector == 1234);
    CHECK(card.state == TRAN);
    n = send(18, 77 * 512, &r, b);
    CHECK(short_ok(b, n, 18, 1) && r.read == 2 && r.sector == 77);
    CHECK(card.state == DATA);
    n = send(13, (uint32_t)card.rca << 16, &r, b);
    CHECK(((r32(b) >> 9) & 15) == DATA);
    n = send(12, 0, &r, b);
    CHECK(short_ok(b, n, 12, 1) && r.read == -1 && card.state == TRAN);
    /* Out of the card, or not on a sector: no data. */
    n = send(17, VOLUME_SECTORS * 512, &r, b);
    CHECK(short_ok(b, n, 17, 1) && r.read == 0 && (r32(b) & 0x80000000u));
    n = send(17, 100, &r, b);
    CHECK(short_ok(b, n, 17, 1) && r.read == 0 && (r32(b) & 0x40000000u));
    /* Writes: write-protected. */
    n = send(24, 0, &r, b);
    CHECK(short_ok(b, n, 24, 1) && (r32(b) & (1u << 26)) && card.state == TRAN);
    n = send(25, 0, &r, b);
    CHECK(short_ok(b, n, 25, 1) && (r32(b) & (1u << 26)));
}

static void test_damaged(void)
{
    struct reply r;
    uint8_t f[6], b[17];
    int n;
    frame(13, (uint32_t)card.rca << 16, f);
    f[5] ^= 2;
    card_command(&card, f, &r);
    CHECK(r.nwords == 0 && card.bad_crc == 1);
    n = send(13, (uint32_t)card.rca << 16, &r, b);
    CHECK(short_ok(b, n, 13, 1) && (r32(b) & (1u << 23)));
    /* A response's own bits (transmission bit 0) are no command. */
    frame(13, 0, f);
    f[0] &= 0x3f;
    f[5] = (uint8_t)(crc7(f, 5) << 1 | 1);
    card_command(&card, f, &r);
    CHECK(r.nwords == 0);
    /* An unknown command: refused, said with the next. */
    n = send(5, 0, &r, b);
    CHECK(n == 0);
    n = send(13, (uint32_t)card.rca << 16, &r, b);
    CHECK(r32(b) & (1u << 22));
}

static void test_block(void)
{
    uint32_t s[128], out[CARD_BLOCK_WORDS];
    uint16_t c = 0;
    int i, k;
    volume_sector(volume_file_sector() + 3, s);
    card_block(s, out);
    CHECK(out[0] == 4111);
    CHECK(memcmp(out + 1, s, 512) == 0);
    CHECK((out[129] & 0xffff) == 0);
    /* The CRC16 bit by bit. */
    for (i = 0; i < 128; i++)
        for (k = 31; k >= 0; k--) {
            int in = (int)(s[i] >> k) & 1;
            int top = (c >> 15) & 1;
            c = (uint16_t)(c << 1);
            if (in ^ top)
                c ^= 0x1021;
        }
    CHECK(out[129] >> 16 == c);
}

/* The volume, read as sdk/src/sd.c reads one. */
static uint8_t sec[512];
static void read_sector(uint32_t n)
{
    uint32_t w[128];
    int i;
    volume_sector(n, w);
    for (i = 0; i < 512; i++)
        sec[i] = (uint8_t)(w[i / 4] >> (24 - 8 * (i % 4)));
}
static uint32_t le16(const uint8_t *p) { return (uint32_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return le16(p) | le16(p + 2) << 16; }

static void test_volume(void)
{
    uint32_t first, fat_start, root_start, data_start, per_cluster, clusters, c, size = 0, cluster = 0, i, j;
    int e, found = 0;
    read_sector(0);
    CHECK(sec[510] == 0x55 && sec[511] == 0xaa && sec[446 + 4] == 6);
    first = le32(sec + 446 + 8);
    CHECK(first + le32(sec + 446 + 12) == VOLUME_SECTORS);
    read_sector(first);
    CHECK(sec[0] == 0xeb && le16(sec + 11) == 512 && sec[510] == 0x55 && sec[511] == 0xaa);
    per_cluster = sec[13];
    fat_start = first + le16(sec + 14);
    root_start = fat_start + sec[16] * le16(sec + 22);
    data_start = root_start + (le16(sec + 17) * 32 + 511) / 512;
    clusters = (le32(sec + 32) - (data_start - first)) / per_cluster;
    CHECK(clusters >= 4085 && clusters < 65525);
    CHECK((clusters + 2) * 2 <= le16(sec + 22) * 512u);
    CHECK(data_start == volume_file_sector());
    read_sector(root_start);
    for (e = 0; e < 512; e += 32)
        if (memcmp(sec + e, "LINKTESTBIN", 11) == 0 && !(sec[e + 11] & 0x18)) {
            cluster = le16(sec + e + 26);
            size = le32(sec + e + 28);
            found = 1;
        }
    CHECK(found && size == VOLUME_FILE_BYTES && cluster == 2);
    /* The chain: contiguous, and as long as the file. */
    for (c = cluster, i = 1;; i++) {
        uint32_t next;
        read_sector(fat_start + c * 2 / 512);
        next = le16(sec + (c * 2) % 512);
        if (next >= 0xfff8)
            break;
        CHECK(next == c + 1);
        c = next;
        if (i > 100000)
            break;
    }
    CHECK(i * per_cluster * 512 == VOLUME_FILE_BYTES);
    /* Both FATs alike. */
    for (i = 0; i < le16(sec + 22); i++) {
        uint32_t a[128], b[128];
        volume_sector(fat_start + i, a);
        volume_sector(fat_start + 64 + i, b);
        CHECK(memcmp(a, b, 512) == 0);
    }
    /* The file's words, and nothing after it. */
    for (j = 0; j < VOLUME_FILE_BYTES / 512; j += 517) {
        uint32_t w[128];
        volume_sector(data_start + j, w);
        CHECK(w[0] == volume_pattern(j * 128) && w[127] == volume_pattern(j * 128 + 127));
    }
    {
        uint32_t w[128];
        volume_sector(data_start + VOLUME_FILE_BYTES / 512, w);
        CHECK(w[0] == 0 && w[127] == 0);
    }
}

/* LINKBENC.BIN: absent until one is sent, then in the directory with a
 * chain of its own, its bytes as they were sent. */
static int find_program(uint32_t root_start, uint32_t *cluster, uint32_t *size)
{
    int e;
    read_sector(root_start);
    for (e = 0; e < 512; e += 32)
        if (memcmp(sec + e, "LINKBENCBIN", 11) == 0) {
            *cluster = le16(sec + e + 26);
            *size = le32(sec + e + 28);
            return 1;
        }
    return 0;
}

static void test_program_file(void)
{
    const uint32_t fat_start = 33, root_start = 33 + 128;
    uint32_t cluster = 0, size = 0, c, i, n = 9000;
    CHECK(!find_program(root_start, &cluster, &size));
    for (i = 0; i < n; i++)
        volume_program[i] = (uint8_t)(i * 7 + 3);
    volume_program_bytes = n;
    CHECK(find_program(root_start, &cluster, &size) && size == n);
    for (c = cluster, i = 1;; i++) {
        uint32_t next;
        read_sector(fat_start + c * 2 / 512);
        next = le16(sec + (c * 2) % 512);
        if (next >= 0xfff8)
            break;
        CHECK(next == c + 1);
        c = next;
        if (i > 100)
            break;
    }
    CHECK(i == 3);                          /* 9000 bytes: 3 clusters of 4 KiB */
    CHECK(volume_file_sector() + (cluster - 2) * 8 == volume_program_sector());
    for (i = 0; i < n; i += 512) {
        uint32_t k;
        read_sector(volume_program_sector() + i / 512);
        for (k = 0; k < 512 && i + k < n; k++)
            CHECK(sec[k] == (uint8_t)((i + k) * 7 + 3));
    }
    volume_program_bytes = 0;
    memset(volume_program, 0, n);
    CHECK(!find_program(root_start, &cluster, &size));
}

static void test_aap(void)
{
    static struct aap_reader r;
    struct aap_frame f;
    uint8_t req[16], stream[64];
    uint16_t major = 0, minor = 0, status = 1;
    int n, i;
    static const uint8_t want[] = { 0, 3, 0, 6, 0, 1, 0, 1, 0, 1 };
    n = aap_version_request(req);
    CHECK(n == 10 && memcmp(req, want, 10) == 0);
    /* A version response, then a frame of another channel, fed a byte
     * at a time as USB might cut them. */
    static const uint8_t resp[] = { 0, 3, 0, 8, 0, 2, 0, 1, 0, 6, 0, 0,  5, 3, 0, 2, 0xab, 0xcd };
    aap_reader_init(&r);
    n = 0;
    for (i = 0; i < (int)sizeof resp; i++) {
        CHECK(aap_feed(&r, resp + i, 1) == 0);
        while (aap_next(&r, &f)) {
            if (n == 0) {
                CHECK(i == 11);
                CHECK(aap_version_response(&f, &major, &minor, &status) == 0);
                CHECK(major == 1 && minor == 6 && status == 0);
            } else {
                CHECK(i == 17 && f.channel == 5 && f.length == 2 && f.payload[0] == 0xab && f.payload[1] == 0xcd);
                CHECK(aap_version_response(&f, &major, &minor, &status) == -1);
            }
            n++;
        }
    }
    CHECK(n == 2);
    /* A first frame of several has four bytes more of header. */
    static const uint8_t first[] = { 7, AAP_FIRST, 0, 2, 0, 0, 0x10, 0, 0x11, 0x22 };
    aap_reader_init(&r);
    CHECK(aap_feed(&r, first, sizeof first) == 0);
    CHECK(aap_next(&r, &f) == 1 && f.channel == 7 && f.length == 2 && f.payload[0] == 0x11);
    CHECK(aap_next(&r, &f) == 0);
    /* Too much without a frame's end. */
    aap_reader_init(&r);
    memset(stream, 0, sizeof stream);
    stream[2] = 0xff;
    stream[3] = 0xff;
    for (i = 0; i < (int)sizeof r.buf; i++)
        CHECK(aap_feed(&r, stream + (i < 4 ? i : 4), 1) == 0);
    CHECK(aap_next(&r, &f) == 0);
    CHECK(aap_feed(&r, stream, 1) == -1);
    /* The longest encrypted frame (16 KiB of video in an AES-GCM record:
     * 29 bytes more), a frame after it, in pieces as large as the
     * firmware feeds them, the frames taken out between pieces. */
    {
        static uint8_t big[8 + 16384 + 29 + 6];
        uint32_t len = 16384 + 29, at;
        int got = 0;
        big[0] = 3;
        big[1] = AAP_FIRST | AAP_ENCRYPTED;
        big[2] = (uint8_t)(len >> 8);
        big[3] = (uint8_t)len;
        big[4] = 0;
        big[5] = 1;
        for (at = 0; at < len; at++)
            big[8 + at] = (uint8_t)(at * 7);
        big[8 + len] = 3;
        big[8 + len + 1] = AAP_LAST | AAP_ENCRYPTED;
        big[8 + len + 3] = 2;
        aap_reader_init(&r);
        for (at = 0; at < sizeof big; at += AAP_FEED_MAX) {
            uint32_t k = sizeof big - at < AAP_FEED_MAX ? sizeof big - at : AAP_FEED_MAX;
            CHECK(aap_feed(&r, big + at, k) == 0);
            while (aap_next(&r, &f)) {
                if (got == 0)
                    CHECK(f.length == len && f.payload[0] == 0 && f.payload[len - 1] == (uint8_t)((len - 1) * 7));
                else
                    CHECK(f.length == 2 && (f.flags & AAP_LAST));
                got++;
            }
        }
        CHECK(got == 2);
    }
    /* The protocol buffer writer, read back by the reader. */
    {
        uint8_t buf[64], inner[16];
        struct aap_pb b, in;
        struct aap_pb_field fl;
        uint32_t at = 2;
        aap_pb_init(&in, inner, sizeof inner);
        aap_pb_varint(&in, 1, 800);
        aap_pb_init(&b, buf, sizeof buf);
        aap_pb_id(&b, AAP_SERVICE_DISCOVERY_RESPONSE);
        aap_pb_varint(&b, 1, 3);
        aap_pb_bytes(&b, 4, inner, in.len);
        aap_pb_string(&b, 2, "RNS-E");
        aap_pb_varint(&b, 13, 0x123456789ull);
        CHECK(!b.err && buf[0] == 0 && buf[1] == 6);
        CHECK(aap_pb_next(buf, b.len, &at, &fl) == 1 && fl.number == 1 && fl.type == 0 && fl.value == 3);
        CHECK(aap_pb_next(buf, b.len, &at, &fl) == 1 && fl.number == 4 && fl.type == 2 && fl.len == 3);
        CHECK(fl.bytes[0] == 0x08 && fl.bytes[1] == 0xa0 && fl.bytes[2] == 0x06);
        CHECK(aap_pb_next(buf, b.len, &at, &fl) == 1 && fl.number == 2 && fl.len == 5 && memcmp(fl.bytes, "RNS-E", 5) == 0);
        CHECK(aap_pb_next(buf, b.len, &at, &fl) == 1 && fl.number == 13 && fl.value == 0x123456789ull);
        CHECK(aap_pb_next(buf, b.len, &at, &fl) == 0);
        aap_pb_init(&b, buf, 4);
        aap_pb_string(&b, 2, "too long");
        CHECK(b.err && b.len == 4);
    }
}


/* ---- the phone's video for the 192 (src/aastream.c, src/aalink.h) ---- */

static uint32_t g32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint32_t g16(const uint8_t *p)
{
    return (uint32_t)p[0] << 8 | p[1];
}

/* A read the 192 starts at sector `index`, as the bridge's data side
 * takes it: its event first, then the sector. */
static void link_read(struct aastream *st, uint32_t index, uint8_t *b);

/* Window sector `seq` of a stream, as bytes. */
static void link_sector(struct aastream *st, uint32_t index, uint8_t *b)
{
    uint32_t w[128];
    int i;
    aastream_sector(st, index, w);
    for (i = 0; i < 512; i++)
        b[i] = (uint8_t)(w[i / 4] >> (24 - 8 * (i % 4)));
}

static void link_read(struct aastream *st, uint32_t index, uint8_t *b)
{
    aastream_request(st, index);
    link_sector(st, index, b);
}

/* A block read as the 192 reads it: its header checked, its payload
 * appended to msg.  The flags, or -1 when the block is wrong. */
static int take_block(struct aastream *st, uint32_t seq, uint8_t *msg, uint32_t *len)
{
    uint8_t b[512];
    uint32_t sum = 0, i, used, flags;
    link_sector(st, AALINK_CTL_SECTORS + seq % AALINK_WINDOW, b);
    if (g32(b) != AALINK_BLOCK_MAGIC || g32(b + 4) != seq)
        return -1;
    flags = g16(b + 12);
    if (!(flags & AALINK_READY))
        return 0;
    used = g16(b + 14);
    for (i = 0; i < AALINK_PAYLOAD; i += 4)
        sum += g32(b + AALINK_HEADER + i);
    if (used > AALINK_PAYLOAD || sum != g32(b + 16))
        return -1;
    for (i = 0; i < used; i++)
        msg[(*len)++] = b[AALINK_HEADER + i];
    return (int)flags;
}

static uint8_t link_ring[16][512];

static void test_aastream(void)
{
    static struct aastream st;
    static uint8_t big[20000], got[20000];
    uint8_t b[512];
    const uint8_t config[] = { 0, 0, 0, 1, 0x67, 0x42, 0xc0, 0x1f, 0, 0, 0, 1, 0x68, 0xce, 0x3c, 0x80 };
    uint32_t i, len, seq, room, taken, first;
    int f;

    aastream_init(&st, link_ring, 16);
    CHECK(aastream_room(&st) == 16 * AALINK_PAYLOAD);
    /* Nothing yet: block 0 is "not ready", and says where head is. */
    len = 0;
    CHECK(take_block(&st, 0, got, &len) == 0 && len == 0);

    /* The configuration: one block, kept in the state sector too. */
    CHECK(!aastream_is_key(config, sizeof config));
    aastream_begin(&st, 0, AALINK_CONFIG, 0);
    CHECK(aastream_add(&st, 0, config, sizeof config) == sizeof config);
    CHECK(aastream_end(&st, 0) == 0);
    len = 0;
    f = take_block(&st, 0, got, &len);
    CHECK(f == (AALINK_READY | AALINK_START | AALINK_END | AALINK_CONFIG << 8));
    CHECK(len == sizeof config && memcmp(got, config, len) == 0);
    link_sector(&st, AALINK_CTL_STATE, b);
    CHECK(g32(b) == AALINK_CTL_MAGIC && g32(b + AALINK_CTL_O_VERSION) == AALINK_VERSION);
    CHECK(g32(b + AALINK_CTL_O_HEAD) == 1 && g32(b + AALINK_CTL_O_TAIL) == 0);
    CHECK(g32(b + AALINK_CTL_O_KEY) == AALINK_NONE);
    CHECK(g16(b + AALINK_CTL_O_CONFIG_LEN) == sizeof config && memcmp(b + AALINK_CTL_CONFIG, config, sizeof config) == 0);
    CHECK(g16(b + AALINK_CTL_O_FLAGS) & AALINK_VIDEO);

    /* A key frame over three blocks, the last one not full. */
    for (i = 0; i < 1200; i++)
        big[i] = (uint8_t)(i * 13 + 1);
    big[0] = big[1] = big[2] = 0, big[3] = 1, big[4] = 0x65;
    CHECK(aastream_is_key(big, 64));
    aastream_begin(&st, 0, AALINK_PICTURE, 1);
    CHECK(aastream_add(&st, 0, big, 700) == 700 && aastream_add(&st, 0, big + 700, 500) == 500);
    /* Until its end, the last block is not out: two of three are. */
    CHECK(st.head == 3);
    CHECK(aastream_end(&st, 0) == 3);
    len = 0;
    f = take_block(&st, 1, got, &len);
    CHECK(f == (AALINK_READY | AALINK_START | AALINK_KEY | AALINK_PICTURE << 8));
    CHECK(take_block(&st, 2, got, &len) == (AALINK_READY | AALINK_PICTURE << 8));
    CHECK(take_block(&st, 3, got, &len) == (AALINK_READY | AALINK_END | AALINK_PICTURE << 8));
    CHECK(len == 1200 && memcmp(got, big, 1200) == 0);
    len = 0;
    CHECK(take_block(&st, 4, got, &len) == 0);
    link_sector(&st, AALINK_CTL_STATE, b);
    CHECK(g32(b + AALINK_CTL_O_KEY) == 1 && g32(b + AALINK_CTL_O_MESSAGES) == 1);
    /* A block's header says where head is when it is read. */
    link_sector(&st, AALINK_CTL_SECTORS + 2, b);
    CHECK(g32(b + 8) == 4);

    /* Exactly a block's worth: one block, END on it. */
    aastream_begin(&st, 0, AALINK_PICTURE, 0);
    CHECK(aastream_add(&st, 0, big, AALINK_PAYLOAD) == AALINK_PAYLOAD);
    CHECK(aastream_end(&st, 0) == 4);
    len = 0;
    CHECK(take_block(&st, 4, got, &len) == (AALINK_READY | AALINK_START | AALINK_END | AALINK_PICTURE << 8));
    CHECK(len == AALINK_PAYLOAD);

    /* The ring fills: a long picture takes what there is room for. */
    room = aastream_room(&st);
    CHECK(room == (16 - 5) * AALINK_PAYLOAD);
    for (i = 0; i < sizeof big; i++)
        big[i] = (uint8_t)(i * 7 + i / 300);
    aastream_begin(&st, 0, AALINK_PICTURE, 0);
    first = st.head;
    taken = aastream_add(&st, 0, big, sizeof big);
    CHECK(taken == room && aastream_room(&st) == 0);
    /* The 192 reads blocks 0-6 and starts its next read at 7: they go. */
    aastream_consumed(&st, 7);
    CHECK(st.tail == 7 && aastream_room(&st) == 7 * AALINK_PAYLOAD);
    /* What went is "not ready" now; what is kept reads the same. */
    len = 0;
    CHECK(take_block(&st, 6, got, &len) == 0);
    /* A read starting further back lets nothing come back. */
    aastream_consumed(&st, 3);
    CHECK(st.tail == 7);
    while (taken < sizeof big) {
        uint32_t k = aastream_add(&st, 0, big + taken, sizeof big - taken);
        taken += k;
        if (taken < sizeof big) {
            CHECK(k > 0 || st.head > st.tail);
            aastream_consumed(&st, st.head);
        }
    }
    seq = aastream_end(&st, 0);
    /* Read back from its first block, as far as it is still kept: here
     * only the tail end, so read what is there and check its place. */
    CHECK(seq == first + (sizeof big + AALINK_PAYLOAD - 1) / AALINK_PAYLOAD - 1);
    len = 0;
    for (i = st.tail; i <= seq; i++)
        CHECK(take_block(&st, i, got, &len) & AALINK_READY);
    CHECK(len == sizeof big - (st.tail - first) * AALINK_PAYLOAD);
    CHECK(memcmp(got, big + (st.tail - first) * AALINK_PAYLOAD, len) == 0);

    /* Sectors and numbers: the one nearest tail. */
    st.tail = AALINK_WINDOW - 3;
    CHECK(aastream_seq(&st, AALINK_WINDOW - 1) == AALINK_WINDOW - 1);
    CHECK(aastream_seq(&st, 2) == AALINK_WINDOW + 2);
    st.tail = 2 * AALINK_WINDOW + 5;
    CHECK(aastream_seq(&st, 9) == 2 * AALINK_WINDOW + 9);
    CHECK(aastream_seq(&st, AALINK_WINDOW - 2) == 2 * AALINK_WINDOW - 2);

    /* Asking for a key frame: by reading the second control sector. */
    aastream_init(&st, link_ring, 16);
    link_sector(&st, AALINK_CTL_STATE, b);
    CHECK(st.key_asked == 0);
    link_read(&st, AALINK_CTL_KEY, b);
    CHECK(st.key_asked == 1 && g32(b) == AALINK_CTL_MAGIC);
    /* Made without being asked for (ahead, in a multiple read): no
     * key frame asked. */
    link_sector(&st, AALINK_CTL_KEY, b);
    CHECK(st.key_asked == 1);
    /* Which sectors are the window's: not the control sectors, not the
     * input sectors after it (a knob's read is no place in the stream). */
    {
        uint32_t wi = 12345;
        CHECK(!aastream_in_window(0, &wi) && !aastream_in_window(AALINK_CTL_SECTORS - 1, &wi));
        CHECK(aastream_in_window(AALINK_CTL_SECTORS, &wi) && wi == 0);
        CHECK(aastream_in_window(AALINK_INPUT_FIRST - 1, &wi) && wi == AALINK_WINDOW - 1);
        CHECK(!aastream_in_window(AALINK_INPUT_FIRST, &wi) && !aastream_in_window(AALINK_FILE_SECTORS - 1, &wi));
    }
    /* Input: a read of an input sector is an event, once; the same read
     * again (same sequence number) is not; the next one is. */
    {
        uint16_t code;
        uint32_t base = AALINK_INPUT_FIRST;
        CHECK(!aastream_input_take(&st, &code));
        link_read(&st, base + AALINK_IN_CODE(1, AALINK_KEY_ENTER << 1 | 1), b);
        CHECK(g32(b) == AALINK_CTL_MAGIC);
        link_read(&st, base + AALINK_IN_CODE(1, AALINK_KEY_ENTER << 1 | 1), b);
        link_read(&st, base + AALINK_IN_CODE(2, AALINK_KEY_ENTER << 1), b);
        link_read(&st, base + AALINK_IN_CODE(3, AALINK_IN_KNOB | (uint8_t)-3), b);
        CHECK(g32(b + AALINK_CTL_O_INPUTS) == 3);
        CHECK(aastream_input_take(&st, &code) && code == AALINK_IN_CODE(1, AALINK_KEY_ENTER << 1 | 1));
        CHECK(aastream_input_take(&st, &code) && code == AALINK_IN_CODE(2, AALINK_KEY_ENTER << 1));
        CHECK(aastream_input_take(&st, &code) && (code & AALINK_IN_KNOB) && (int8_t)(code & 0xff) == -3);
        CHECK(!aastream_input_take(&st, &code));
        /* More than the queue holds: the rest dropped, nothing broken. */
        for (i = 0; i < 40; i++)
            link_read(&st, base + AALINK_IN_CODE(i, AALINK_IN_KNOB | 1), b);
        for (i = 0; aastream_input_take(&st, &code); i++)
            ;
        CHECK(i == AASTREAM_INPUTS);
        /* An input sector made ahead, not asked for (a multiple read
         * that ended at the window's end): no event. */
        link_sector(&st, base + 0, b);
        link_sector(&st, base + 1, b);
        CHECK(!aastream_input_take(&st, &code));
    }
    /* Gone out: one past the last block sent whole. */
    aastream_went_out(&st, 4);
    aastream_went_out(&st, 2);
    CHECK(st.sent == 5);
}

/* Video and sound interleaved, as the phone's frames come: a picture
 * under way with sound messages between its pieces, each gathered back
 * whole by its type, START and END per message. */
static uint8_t mix_ring[64][512];

static void test_interleaved(void)
{
    static struct aastream st;
    static uint8_t pic[3000], snd[2][1000], got_pic[4000], got_snd[4000];
    uint32_t i, seq, np = 0, ns = 0, starts = 0, ends = 0;
    for (i = 0; i < sizeof pic; i++)
        pic[i] = (uint8_t)(i * 3 + 1);
    for (i = 0; i < sizeof snd[0]; i++) {
        snd[0][i] = (uint8_t)(i * 5 + 2);
        snd[1][i] = (uint8_t)(i * 7 + 3);
    }
    aastream_init(&st, mix_ring, 64);
    aastream_begin(&st, 0, AALINK_PICTURE, 1);
    CHECK(aastream_add(&st, 0, pic, 1000) == 1000);
    aastream_begin(&st, 1, AALINK_SOUND_MEDIA, 0);
    CHECK(aastream_add(&st, 1, snd[0], 1000) == 1000);
    aastream_end(&st, 1);
    CHECK(aastream_add(&st, 0, pic + 1000, 1500) == 1500);
    aastream_begin(&st, 1, AALINK_SOUND_MEDIA, 0);
    CHECK(aastream_add(&st, 1, snd[1], 600) == 600);
    CHECK(aastream_add(&st, 0, pic + 2500, 500) == 500);
    CHECK(aastream_add(&st, 1, snd[1] + 600, 400) == 400);
    aastream_end(&st, 1);
    aastream_end(&st, 0);
    CHECK(st.key == 0);
    for (seq = 0; seq < st.head; seq++) {
        uint8_t b[512];
        uint32_t flags, used, k;
        link_sector(&st, AALINK_CTL_SECTORS + seq, b);
        CHECK(g32(b) == AALINK_BLOCK_MAGIC && g32(b + 4) == seq);
        flags = g16(b + 12);
        used = g16(b + 14);
        CHECK(flags & AALINK_READY);
        if (flags & AALINK_START)
            starts++;
        if (flags & AALINK_END)
            ends++;
        for (k = 0; k < used; k++) {
            if (AALINK_TYPE(flags) == AALINK_PICTURE)
                got_pic[np++] = b[AALINK_HEADER + k];
            else if (AALINK_TYPE(flags) == AALINK_SOUND_MEDIA)
                got_snd[ns++] = b[AALINK_HEADER + k];
            else
                CHECK(0);
        }
        if (seq == 0)
            CHECK((flags & (AALINK_START | AALINK_KEY)) == (AALINK_START | AALINK_KEY) && AALINK_TYPE(flags) == AALINK_PICTURE);
    }
    CHECK(np == sizeof pic && memcmp(got_pic, pic, sizeof pic) == 0);
    CHECK(ns == 2000 && memcmp(got_snd, snd[0], 1000) == 0 && memcmp(got_snd + 1000, snd[1], 1000) == 0);
    CHECK(starts == 3 && ends == 3);
}

/* AALINK.BIN in the volume: in the directory when there is a stream, one
 * run of clusters, its sectors the stream's. */
static struct aastream vol_stream;
static void vol_link(uint32_t index, uint32_t *w)
{
    aastream_sector(&vol_stream, index, w);
}

static void test_link_file(void)
{
    const uint32_t fat_start = 33, root_start = 33 + 128;
    uint32_t cluster = 0, size = 0, c, i;
    int e, found = 0;
    aastream_init(&vol_stream, link_ring, 16);
    read_sector(root_start);
    for (e = 0; e < 512; e += 32)
        CHECK(memcmp(sec + e, AALINK_NAME, 11) != 0);
    volume_link = vol_link;
    read_sector(root_start);
    for (e = 0; e < 512; e += 32)
        if (memcmp(sec + e, AALINK_NAME, 11) == 0) {
            cluster = le16(sec + e + 26);
            size = le32(sec + e + 28);
            found = 1;
        }
    CHECK(found && size == AALINK_FILE_SECTORS * 512u);
    /* With no LINKBENC.BIN, right after LINKTEST.BIN: no empty entry
     * before it, where a directory would end for sdk/src/sd.c. */
    CHECK(memcmp(sec + 64, AALINK_NAME, 11) == 0);
    for (c = cluster, i = 1;; i++) {
        uint32_t next;
        read_sector(fat_start + c * 2 / 512);
        next = le16(sec + (c * 2) % 512);
        if (next >= 0xfff8)
            break;
        CHECK(next == c + 1);
        if (next != c + 1)
            break;
        c = next;
    }
    CHECK(i * 8 >= AALINK_FILE_SECTORS && (i - 1) * 8 < AALINK_FILE_SECTORS);
    CHECK(volume_file_sector() + (cluster - 2) * 8 == volume_link_sector());
    CHECK(volume_link_sector() + AALINK_FILE_SECTORS <= VOLUME_SECTORS);
    /* Its first sector: the state. */
    read_sector(volume_link_sector());
    CHECK(g32(sec) == AALINK_CTL_MAGIC);
    /* Nothing of it overlaps LINKBENC.BIN's room. */
    CHECK(volume_link_sector() >= volume_program_sector() + VOLUME_PROGRAM_MAX / 512);
    volume_link = 0;
}

/* sdbridge/tests/host IMAGE STREAM.264 [MS]: the card with AALINK.BIN whose
 * stream holds the H.264 file as a phone would send it, its parameter
 * sets as a configuration message and each picture as one (for
 * tests/aaviewer.rs): as if the 192 had not yet read any of it. */
/* A 1 kHz tone as the phone's media channel sends sound: 48 kHz,
 * stereo, 16-bit little-endian, the left at half the right's level. */
static uint32_t tone_at;

static void tone(struct aastream *st, uint32_t frames)
{
    static uint8_t buf[4 * 2400];
    uint32_t i;
    if (frames > 2400)
        frames = 2400;
    for (i = 0; i < frames; i++, tone_at++) {
        /* A sine by its quarter: 48 samples a cycle. */
        static const int16_t q[13] = { 0, 2139, 4240, 6270, 8192, 9974, 11585, 12998, 14189, 15137, 15826, 16244, 16384 };
        uint32_t k = tone_at % 48;
        int v = k <= 12 ? q[k] : k <= 24 ? q[24 - k] : k <= 36 ? -q[k - 24] : -q[48 - k];
        buf[4 * i] = (uint8_t)(v / 2);
        buf[4 * i + 1] = (uint8_t)((v / 2) >> 8);
        buf[4 * i + 2] = (uint8_t)v;
        buf[4 * i + 3] = (uint8_t)(v >> 8);
    }
    /* (With RNSE_ADPCM set: as IMA ADPCM, as the picow board sends it
     * to a viewer that takes it: aaviewer/adpcm.h.) */
    if (getenv("RNSE_ADPCM")) {
        static struct adpcm state[2];
        static uint8_t code[2 * ADPCM_HEADER + 2400];
        uint32_t o = 0;
        adpcm_put_header(&state[0], code);
        adpcm_put_header(&state[1], code + ADPCM_HEADER);
        o = 2 * ADPCM_HEADER;
        for (i = 0; i < frames; i++) {
            int l = adpcm_encode(&state[0], (int16_t)(buf[4 * i] | buf[4 * i + 1] << 8));
            int r = adpcm_encode(&state[1], (int16_t)(buf[4 * i + 2] | buf[4 * i + 3] << 8));
            code[o++] = (uint8_t)(l | r << 4);
        }
        aastream_begin(st, 1, AALINK_SOUND_MEDIA_ADPCM, 0);
        aastream_add(st, 1, code, o);
        aastream_end(st, 1);
        return;
    }
    aastream_begin(st, 1, AALINK_SOUND_MEDIA, 0);
    aastream_add(st, 1, buf, 4 * frames);
    aastream_end(st, 1);
}

static int write_image(const char *path, const char *h264, uint32_t sound_ms)
{
    static struct aastream st;
    FILE *f = fopen(h264, "rb"), *out;
    uint8_t *data, *ring, b[512];
    long n;
    uint32_t i, k, start, w[128], blocks;
    int in_config = -1;
    if (!f || fseek(f, 0, SEEK_END) || (n = ftell(f)) <= 0 || fseek(f, 0, SEEK_SET))
        return 2;
    data = malloc((size_t)n);
    if (!data || fread(data, 1, (size_t)n, f) != (size_t)n)
        return 2;
    fclose(f);
    /* Room for all of it: nothing is read before the image is written. */
    blocks = (uint32_t)n / AALINK_PAYLOAD + (uint32_t)n / 100 + 64 + sound_ms * 192 / AALINK_PAYLOAD + 2 * sound_ms;
    ring = malloc((size_t)blocks * 512);
    if (!ring)
        return 2;
    aastream_init(&st, ring, blocks);
    st.state = AALINK_PHONE | AALINK_VIDEO;
    st.width = 800;
    st.height = 480;
    /* NAL units by their start codes (three bytes, or four: from the
     * first zero): 7 and 8 make the configuration, a slice (1, 5) ends a
     * picture with whatever came before it. */
    start = 0;
    for (i = 0; i + 3 <= (uint32_t)n;) {
        uint32_t next, type;
        if (!(data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1)) {
            i++;
            continue;
        }
        type = data[i + 3] & 0x1f;
        for (next = i + 3; next + 3 <= (uint32_t)n; next++)
            if (data[next] == 0 && data[next + 1] == 0 && data[next + 2] == 1)
                break;
        if (next + 3 > (uint32_t)n)
            next = (uint32_t)n;
        else if (data[next - 1] == 0)
            next--;
        if (type == 7 || type == 8) {
            if (in_config != 1) {
                aastream_begin(&st, 0, AALINK_CONFIG, 0);
                in_config = 1;
            }
            aastream_add(&st, 0, data + start, next - start);
            start = next;
        } else if (type == 1 || type == 5) {
            if (in_config == 1)
                aastream_end(&st, 0);
            in_config = 0;
            aastream_begin(&st, 0, AALINK_PICTURE, type == 5);
            aastream_add(&st, 0, data + start, next - start);
            aastream_end(&st, 0);
            /* A picture's time of sound after each, at the 192's ten
             * pictures a second, as a phone's (sent as it plays) comes
             * between them. */
            for (k = 0; k < 3 && sound_ms && tone_at < sound_ms * 48; k++)
                tone(&st, 1600);
            start = next;
        }
        i = next;
    }
    /* The rest of the sound after the pictures. */
    while (sound_ms && tone_at < sound_ms * 48)
        tone(&st, sound_ms * 48 - tone_at < 1600 ? sound_ms * 48 - tone_at : 1600);
    vol_stream = st;
    volume_link = vol_link;
    out = fopen(path, "wb");
    if (!out)
        return 2;
    for (i = 0; i < VOLUME_SECTORS; i++) {
        int k;
        volume_sector(i, w);
        for (k = 0; k < 512; k++)
            b[k] = (uint8_t)(w[k / 4] >> (24 - 8 * (k % 4)));
        fwrite(b, 1, 512, out);
    }
    printf("%s: %u blocks, %u pictures, key frame at %u\n", path, (unsigned)st.head, (unsigned)st.messages, (unsigned)st.key);
    return fclose(out) ? 2 : 0;
}

int main(int argc, char **argv)
{
    card_reset(&card);
    if (argc == 3 || argc == 4)
        return write_image(argv[1], argv[2], argc == 4 ? (uint32_t)atoi(argv[3]) : 0);
    /* sdbridge/tests/host IMAGE: the whole card into a file (for
     * tests/linkbench.rs). */
    if (argc == 2) {
        FILE *f = fopen(argv[1], "wb");
        uint32_t n, w[128];
        uint8_t b[512];
        int i;
        if (!f)
            return 2;
        for (n = 0; n < VOLUME_SECTORS; n++) {
            volume_sector(n, w);
            for (i = 0; i < 512; i++)
                b[i] = (uint8_t)(w[i / 4] >> (24 - 8 * (i % 4)));
            fwrite(b, 1, 512, f);
        }
        return fclose(f) ? 2 : 0;
    }
    test_crc();
    test_start();
    test_reads();
    test_damaged();
    test_block();
    test_volume();
    test_program_file();
    test_aap();
    test_aastream();
    test_interleaved();
    test_link_file();
    printf(failures ? "sdbridge host tests: %d FAILED\n" : "sdbridge host tests: all passed\n", failures);
    return failures != 0;
}
