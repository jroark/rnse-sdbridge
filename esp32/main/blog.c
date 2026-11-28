#define BLOG_OWN
#include "blog.h"
#include <stdarg.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "lwip/sockets.h"
#include "aalink.h"

static uint8_t *ring;                 /* AALINK_LOG_PAGES pages of AALINK_LOG_BYTES */
static volatile uint32_t written;     /* bytes since the start */
static uint32_t boot_id;
static int line_start = 1;
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
#define ROOM (AALINK_LOG_PAGES * AALINK_LOG_BYTES)

static void keep(const char *p, uint32_t n)
{
    uint32_t at = written, i;
    if (!ring)
        return;
    for (i = 0; i < n; i++)
        ring[(at + i) % ROOM] = (uint8_t)p[i];
    /* (After the bytes: the card's loop reads up to here.) */
    __asm__ volatile("" ::: "memory");
    written = at + n;
}

/* Each line with the time since the start in front. */
static void keep_text(const char *p, int n)
{
    int i, from = 0;
    portENTER_CRITICAL(&lock);
    for (i = 0; i < n; i++) {
        if (line_start) {
            /* (By hand: nothing of the C library's inside the lock.) */
            char t[24];
            uint32_t ms = (uint32_t)(esp_timer_get_time() / 1000), sec = ms / 1000;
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
    portEXIT_CRITICAL(&lock);
}

static int blog_v(const char *fmt, va_list ap)
{
    char text[320];
    int n = vsnprintf(text, sizeof text, fmt, ap);
    if (n < 0)
        return n;
    if (n >= (int)sizeof text)
        n = sizeof text - 1;
    fwrite(text, 1, (size_t)n, stdout);
    keep_text(text, n);
    return n;
}

int blog_printf(const char *fmt, ...)
{
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = blog_v(fmt, ap);
    va_end(ap);
    return n;
}

void IRAM_ATTR blog_sector(uint32_t what, uint32_t *w)
{
    uint32_t total = written, newest = total / AALINK_LOG_BYTES, behind = (newest - what) % AALINK_LOG_PAGES;
    uint32_t page, used, i, at;
    if (behind > newest) { /* a page not yet begun */
        page = what % AALINK_LOG_PAGES;
        used = 0;
    } else {
        page = newest - behind;
        used = page < newest ? AALINK_LOG_BYTES : total % AALINK_LOG_BYTES;
    }
    for (i = 0; i < 128; i++)
        w[i] = 0;
    w[0] = AALINK_LOG_MAGIC;
    w[1] = page;
    w[2] = used;
    w[3] = newest;
    w[4] = boot_id;
    at = (page % AALINK_LOG_PAGES) * AALINK_LOG_BYTES;
    for (i = 0; i < used && ring; i++)
        w[5 + i / 4] |= (uint32_t)ring[at + i] << (24 - 8 * (i % 4));
}

static const char *why(esp_reset_reason_t r)
{
    switch (r) {
    case ESP_RST_POWERON: return "power on";
    case ESP_RST_BROWNOUT: return "BROWNOUT (the supply fell)";
    case ESP_RST_SW: return "restart by software";
    case ESP_RST_PANIC: return "PANIC (a crash)";
    case ESP_RST_INT_WDT: return "interrupt watchdog";
    case ESP_RST_TASK_WDT: return "task watchdog";
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_EXT: return "reset pin";
    case ESP_RST_USB: return "USB";
    case ESP_RST_JTAG: return "JTAG";
    default: return "other";
    }
}

void blog_init(void)
{
    nvs_handle_t h;
    uint32_t boots = 0, brownouts = 0;
    esp_reset_reason_t r = esp_reset_reason();
    esp_err_t e;
    ring = heap_caps_malloc(ROOM, MALLOC_CAP_SPIRAM);
    boot_id = esp_random() | 1;
    e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    if (nvs_open("blog", NVS_READWRITE, &h) == ESP_OK) {
        nvs_get_u32(h, "boots", &boots);
        nvs_get_u32(h, "brownouts", &brownouts);
        boots++;
        if (r == ESP_RST_BROWNOUT)
            brownouts++;
        nvs_set_u32(h, "boots", boots);
        nvs_set_u32(h, "brownouts", brownouts);
        nvs_commit(h);
        nvs_close(h);
    }
    esp_log_set_vprintf(blog_v);
    blog_printf("s3bridge: start %lu since it was flashed (%lu of them after a brownout); this one: %s (%d)\n",
        (unsigned long)boots, (unsigned long)brownouts, why(r), (int)r);
}

/* The log whole, oldest first, to whoever connects to port 80. */
static void serve_task(void *arg)
{
    struct sockaddr_in a;
    int s = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    static const char head[] = "HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\nConnection: close\r\n\r\n";
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(80);
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (s < 0 || bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 1)) {
        blog_printf("the log's server did not start\n");
        vTaskDelete(NULL);
    }
    for (;;) {
        int c = accept(s, NULL, NULL);
        struct timeval tv = { 3, 0 };
        char buf[512];
        uint32_t end = written, at = end > ROOM ? end - ROOM : 0;
        if (c < 0) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        (void)recv(c, buf, sizeof buf, 0); /* the request, whatever it is */
        if (send(c, head, sizeof head - 1, 0) > 0)
            while (at != end) {
                uint32_t n = end - at > sizeof buf ? sizeof buf : end - at, i;
                for (i = 0; i < n; i++)
                    buf[i] = (char)ring[(at + i) % ROOM];
                if (send(c, buf, n, 0) <= 0)
                    break;
                at += n;
                /* (The phone's link first.) */
                vTaskDelay(1);
            }
        close(c);
    }
}

void blog_serve(void)
{
    if (ring)
        xTaskCreatePinnedToCore(serve_task, "blog", 4096, NULL, 2, NULL, 0);
}
