/* See log.h. */
#ifdef AA_LOG
#include "log.h"

#define NAME "AALOG   TXT"
#define ROOM (256u << 10)
#define CHAIN_MAX 20000u             /* 78 MB of 4 KB clusters */

static char buf[ROOM];
static u32 used;                     /* bytes of buf: the file's from sector `at` on */
static u32 lost;                     /* lines there was no room for */
static struct sd_file file;
static u32 chain[CHAIN_MAX];
static struct sdhi_card card = { -1, 0, 0 };
static u32 at, sectors;              /* the next sector of the file, and how many it has */
static int method, single, failed, verified;

static void put(char c)
{
    if (used < ROOM)
        buf[used++] = c;
}

static void put_u(u32 v, int digits)
{
    char t[10];
    int n = 0;
    do {
        t[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    while (n < digits)
        t[n++] = '0';
    while (n)
        put(t[--n]);
}

static void put_x(u32 v, int digits)
{
    int n = 8;
    while (n > 1 && n > digits && !(v >> (4 * (n - 1))))
        n--;
    while (n)
        put("0123456789abcdef"[(v >> (4 * --n)) & 15]);
}

void alog(const char *fmt, ...)
{
    __builtin_va_list ap;
    u32 now = millis();
    if (used + 400 > ROOM) {
        lost++;
        return;
    }
    if (lost) {
        put_u(now / 1000, 1);
        put('.');
        put_u(now % 1000, 3);
        put(' ');
        put_u(lost, 1);
        for (const char *s = " lines lost: the log's memory was full\n"; *s; s++)
            put(*s);
        lost = 0;
    }
    put_u(now / 1000, 1);
    put('.');
    put_u(now % 1000, 3);
    put(' ');
    __builtin_va_start(ap, fmt);
    {
        u32 start = used;
        for (; *fmt && used - start < 300; fmt++) {
            if (*fmt != '%') {
                put(*fmt);
                continue;
            }
            switch (*++fmt) {
            case 'u':
                put_u(__builtin_va_arg(ap, u32), 1);
                break;
            case 'd': {
                s32 v = __builtin_va_arg(ap, s32);
                if (v < 0) {
                    put('-');
                    v = -v;
                }
                put_u((u32)v, 1);
                break;
            }
            case 'x':
                put_x(__builtin_va_arg(ap, u32), 1);
                break;
            case 'c':
                put((char)__builtin_va_arg(ap, int));
                break;
            case 's': {
                const char *s = __builtin_va_arg(ap, const char *);
                while (*s && used - start < 300) {
                    /* (Text only: a zero or a control character in the
                     * file would end it for the next start.) */
                    put(*s >= ' ' && *s < 127 ? *s : '?');
                    s++;
                }
                break;
            }
            case 'b': {
                const u8 *p = __builtin_va_arg(ap, const u8 *);
                int n = __builtin_va_arg(ap, int), i;
                for (i = 0; i < n && i < 16; i++) {
                    if (i)
                        put(' ');
                    put_x(p[i], 2);
                }
                break;
            }
            case 0:
                fmt--;
                break;
            default:
                put(*fmt);
            }
        }
    }
    __builtin_va_end(ap);
    put('\n');
}

static u32 sector_of(u32 n)
{
    return file.data_start + (file.chain[n / file.per_cluster] - 2) * file.per_cluster + n % file.per_cluster;
}

int alog_select(void)
{
    return card.slot;
}

int alog_method(void)
{
    return method;
}

int alog_open(u32 *first, u32 *of)
{
    static u8 sec[512];
    u32 lo, hi;
    int r = sd_open(NAME, &file, chain, CHAIN_MAX);
    if (r)
        return r;
    sectors = file.size / 512;
    if (!sectors)
        return -3;
    /* The first sector that begins with a zero: what was written begins
     * with text, sector after sector. */
    lo = 0;
    hi = sectors;
    while (lo < hi) {
        u32 mid = lo + (hi - lo) / 2;
        if (sd_read(sector_of(mid), sec))
            return -1;
        if (sec[0])
            lo = mid + 1;
        else
            hi = mid;
    }
    at = lo;
    sdhi_card_get(&card);
    failed = 0;
    *first = at;
    *of = sectors;
    return 0;
}

/* count sectors of the file from n on. */
static int write_run(u32 n, u32 count, const u8 *p)
{
    while (count) {
        u32 first = sector_of(n), run = 1;
        int r;
        while (run < count && run < 64 && sector_of(n + run) == first + run)
            run++;
        if (!single && (r = sdhi_write_multi(first, run, p)) != 0)
            return r;
        if (single) {
            u32 i;
            for (i = 0; i < run; i++)
                if ((r = sdhi_write(first + i, p + 512 * i)) != 0)
                    return r;
        }
        n += run;
        count -= run;
        p += 512 * run;
    }
    return 0;
}

static u8 last[512], check[512];

/* The whole sectors of buf and its last, part-filled one (filled up with
 * blanks and a new line: written again, with more, the next time). */
static int write_all(u32 bytes)
{
    u32 whole = bytes / 512, part = bytes % 512, i;
    int r;
    if (whole > sectors - at)
        whole = sectors - at;
    if (whole && (r = write_run(at, whole, (const u8 *)buf)) != 0)
        return r;
    if (part && at + whole < sectors) {
        for (i = 0; i < 512; i++)
            last[i] = i < part ? (u8)buf[whole * 512 + i] : ' ';
        last[511] = '\n';
        if ((r = write_run(at + whole, 1, last)) != 0)
            return r;
    }
    /* Once: what the card gives back is what was written. */
    if (!verified) {
        const u8 *want = whole ? (const u8 *)buf : last;
        if (sdhi_read(sector_of(at), check))
            return -20;
        for (i = 0; i < 512; i++)
            if (check[i] != want[i])
                return -21;
        verified = 1;
    }
    return 0;
}

int alog_flush(void (*idle)(void), const struct sdhi_card *back)
{
    void (*was)(void) = sd_idle;
    u32 bytes = used, whole, i;
    int r, how = 1;
    if (card.slot < 0 || !bytes)
        return 1;
    if (at >= sectors) { /* full: nothing more is kept either */
        used = 0;
        return 1;
    }
    if (idle)
        sd_idle = idle;
    sdhi_card_set(&card);
    r = write_all(bytes);
    if (r) {
        /* The card as it was left did not take it: started again. */
        int slot = card.slot, first = r;
        how = 2;
        if (sd_init(slot) == 0) {
            sdhi_card_get(&card);
            r = write_all(bytes);
            if (r) {
                how = 3;
                single = 1;
                r = sd_init(slot) ? r : write_all(bytes);
                if (r)
                    single = 0;
            }
        }
        card.slot = slot;
        alog("log: the write went wrong (%d) and was made again by way %u: %d", first, (u32)how, r);
    }
    if (r == 0) {
        method = how;
        failed = 0;
        /* What is whole is done with; the part stays, to be written
         * again with what comes.  (More may have come meanwhile.) */
        whole = bytes / 512;
        if (whole > sectors - at)
            whole = sectors - at;
        at += whole;
        for (i = whole * 512; i < used; i++)
            buf[i - whole * 512] = buf[i];
        used -= whole * 512;
        if (at >= sectors)
            used = 0;
    } else if (++failed >= 3) {
        card.slot = -1;
    }
    if (back && back->slot >= 0)
        sdhi_card_set(back);
    sd_idle = was;
    return r;
}
#endif
