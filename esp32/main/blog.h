/* The bridge's log kept for the unit to read (aalink.h, "The bridge's
 * log"): everything printf says in this firmware (the build includes
 * this file before every source) and what ESP-IDF's own log says goes to
 * the console as before and into a ring of pages, which the card serves
 * to a viewer that asks and a small HTTP server gives whole
 * (http://192.168.4.1/, on the bridge's own network). */
#ifndef BLOG_H
#define BLOG_H
#include <stdio.h>
#include <stdint.h>
#include "esp_attr.h"   /* (for every source, as the build had it) */

/* The ring, the start's line (which start this is, counted in the
 * flash, and why the chip started) and the server.  Before the card's
 * loop takes its core: it writes the flash. */
void blog_init(void);
void blog_serve(void);
int blog_printf(const char *fmt, ...) __attribute__((format(__printf__, 1, 2)));
/* The sector of the page whose number's low bits are `what`, as the
 * card's words.  From the card's loop. */
void blog_sector(uint32_t what, uint32_t *w);

#ifndef BLOG_OWN
/* (With arguments: `printf` in a format attribute stays as it is.) */
#define printf(...) blog_printf(__VA_ARGS__)
#endif
#endif
