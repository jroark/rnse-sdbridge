/* The RP2350B-Plus-W bridge's log, kept for the unit to read (aalink.h,
 * "The bridge's log") as the ESP32-S3's was (esp32/main/blog.c): what
 * printf says in the bridge's own sources (the build includes this file
 * before each of them) goes to the console as before and into a ring of
 * pages, which the card serves to a viewer that asks (-DAA_LOG) and
 * http://192.168.4.1/ gives whole, on the bridge's own network. */
#ifndef PLOG_H
#define PLOG_H
#include <stdio.h>
#include <stdint.h>

void plog_init(void);
/* The HTTP server on port 80, in lwIP's context (after cyw43_arch_init). */
void plog_serve(void);
int plog_printf(const char *fmt, ...) __attribute__((format(__printf__, 1, 2)));
/* The sector of the page whose number's low bits are `what`, as the
 * card's words: from the card's data side. */
void plog_sector(uint32_t what, uint32_t *w);

#ifndef PLOG_OWN
#define printf(...) plog_printf(__VA_ARGS__)
#endif
#endif
