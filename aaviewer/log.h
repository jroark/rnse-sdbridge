/* The viewer's log on a card (a 193, built with -DAA_LOG: for finding
 * out what goes wrong in a car, where nothing can listen on CAN): text,
 * a line an event with the viewer's clock in front, appended to a file
 * AALOG.TXT made beforehand on a FAT card (zeros, a few megabytes; see
 * docs/android-auto.md, "A log on a card") in the slot the bridge is
 * not in.  Only the file's own sectors are written, never the card's
 * tables: a card is no worse for a write that goes wrong than this file.
 * Each start of the viewer goes on at the first sector that is still
 * zeros; a full file takes no more.
 *
 * The one SD host serves both slots: the log's card is started once,
 * and for each write the host is switched to it and back to the bridge
 * (the kit's sdhi_card_set), some 100 ms and the write, with nothing
 * read from the bridge meanwhile. */
#ifndef AAVIEWER_LOG_H
#define AAVIEWER_LOG_H
#ifdef AA_LOG
#include "rnse.h"

/* A line: %u %d %x %s %c, and %b for n bytes in hex (a pointer, then the
 * count).  Kept in RAM until the next write; from the program only (not
 * an interrupt). */
void alog(const char *fmt, ...);
/* The card started just now (sd_init) looked at: 0 when it has the file,
 * which is then the log's (first, of: the sector it goes on at and the
 * file's sectors); -2 no such file, others as sd_open's. */
int alog_open(u32 *first, u32 *of);
/* The slot select of the log's card, or -1 without one. */
int alog_select(void);
/* What is kept written out; `idle` called while it waits; then the host
 * back at `back` (0, or a card of slot -1: left at the log's).  0, 1
 * nothing to do, negative when the write failed (after three in a row
 * the card is given up).  alog_method says how the last write was made:
 * 0 not yet, 1 CMD25, 2 CMD25 after the card was started again, 3
 * single sectors (CMD24). */
int alog_flush(void (*idle)(void), const struct sdhi_card *back);
int alog_method(void);
#else
#define alog(...) ((void)0)
#endif
#endif
