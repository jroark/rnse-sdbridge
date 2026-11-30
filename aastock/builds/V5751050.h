/* The stock software V575 1050 (North America, index 0230) and the
 * same places in V575 10AA: where it has what aastock uses of it
 * (aastock/find/find.py finds them in another build's OS module from
 * these). */
#define S_OS "V5751050"
#define S_OS_ALSO "V57510AA"
#define S_PRINTF 0x8067b886         /* its printf */
#define S_SD_READ 0x80653598        /* int (drive, sector, buffer, count) */
#define S_SD_LOCK 0x80653b44        /* the SD driver's lock, */
#define S_SD_UNLOCK 0x80653b10
#define S_SD 0x8ead1118             /* and its state */
#define S_KEY_REPORT 0x805fb0cc     /* the faceplate driver's routines for a report of the keys */
#define S_KNOB_REPORT 0x805fb148    /* and of the knobs, */
#define S_KEY_TABLE 0x8054ea10      /* and their words in its table */
#define S_RADIO_SEND 0x805fd6fc     /* int (line, message, time): a message on a serial line; 0 the radio processor's */
#define S_AMP 0x8e9f08cc            /* the amplifier's source and volume as asked; the source wanted 8 bytes before */
