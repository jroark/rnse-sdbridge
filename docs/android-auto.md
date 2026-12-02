# Android Auto on the 192 (and the 193): what has been found out

The question: can the 192 be an Android Auto head unit with its own
processor, display and sound, so that no more powerful computer is put
between the phone and the screen?  This file keeps what has been
measured apart from what is assumed, as `docs/custom-firmware.md` does.

## What Android Auto asks of a head unit, and what the 192 has

| Android Auto wants | The 192 has | So |
|---|---|---|
| A link to the phone: USB, with the head unit as host (Android Open Accessory), or wireless (5 GHz Wi-Fi, started over Bluetooth) | No USB, no Wi-Fi, no Bluetooth for data.  CAN, the drive's ATAPI bus, two SD slots behind their own processors, two unused serial channels (2 and 4) whose pins are not known | Something has to be added, and it has to carry bytes only (below) |
| H.264 video, constrained baseline, at 800x480 at least, 30 or 60 frames a second.  The head unit acknowledges frames and can hold the phone back by acknowledging slowly | SH7750R at 235 MHz, 16 KiB instruction and 32 KiB data cache, 64 MiB of RAM, no video hardware | The deciding question: see "Decoding" |
| A picture | Coral LQ (MB86293), a 400x240 panel (235 lines shown) | 800x480 is twice 400x240 each way: every other pixel of every other line, with its own chroma sample |
| Sound as PCM: media at 48 kHz stereo, guidance and system sounds at 16 kHz | Sound comes out of a card processor's converter at 44.1 kHz (22.5792 MHz crystal) and goes through the radio board's SAA7709H | A program of our own for a card processor, and 48 to 44.1 kHz on the main processor.  Not started |
| TLS 1.2, the head unit with a certificate signed by Google | The main processor | Its cost is to be measured.  The certificate can only come from a commercial head unit: like firmware, it is never committed |
| Input: a rotary controller and keys are enough (touch is optional) | The MMI knob and keys, through the faceplate controller | A good fit |
| Night mode, driving status, position (optional) | CAN, and the GPS on the board | Available |

### The link

An Eye-Fi card will not do: it is a closed card with 2.4 GHz Wi-Fi that
sends pictures from the card to a server (a service that ended in
2016), with no USB host and no Bluetooth, and to the unit it is only
storage.  No off-the-shelf board in the shape of an SD card has a USB
host either.  The plan is a small microcontroller (RP2040 or RP2350)
that is the USB host for the phone and answers as an SD card in one of
the slots, speaking a protocol of our own to a program of our own on
that slot's card processor.  It carries the phone's bytes and nothing
else: decoding, picture and sound stay on the unit.  On a bench it
would sit at the end of an SD extension cable; in a car it would be
soldered to one slot's contacts on the card board, which leaves the
other slot free.  The first step of it is built, untried on a unit: an
RP2040 that answers as a read-only card for `linkbench`
([sdbridge.md](sdbridge.md)).  Its phone side has run: on a Raspberry
Pi Pico as USB host, a phone went into accessory mode and its Android
Auto answered the version request (2026-11-17).

### How fast a slot is: `linkbench`

The stock way into a slot, the installed software's card processor
program with a message for every sector, gave 297 KB/s on the unit
(below).  Android Auto's video at the 10 to 15 frames a second the 192
can decode, and its sound as PCM (1.5 Mbit/s for media), want some 3 to
4 Mbit/s.  `sdk/examples/linkbench` measures what a slot gives without
the stock program: it loads a program of its own into the slot's card
processor (written out by hand in its source, as `examples/report`'s
is) that runs every card command itself, the card's start included,
and moves sectors without a message each:

* CMD17, a command a sector, through the processor's buffer transfer
  unit;
* CMD18 in runs of 64 sectors, two buffers in turn, with a count of the
  blocks whose words had begun to arrive before their buffer was ready
  ("late": the host not keeping up);
* the host port alone, both ways: a count from the processor, words to
  it added up;
* on the main processor's side each word with the "nothing to read" pin
  looked at first (polled), or a block's first word so and the other 255
  read without looking (burst);
* the card interface's clock at the stock setting (the processor's
  clock / 4: 16.9 MHz at the assumed 67.7 MHz), / 3 (22.6 MHz) and / 2
  (33.9 MHz, over the 25 MHz of a card's default speed).

The card should have `LINKTEST.BIN` (`tools/linktest.py`, on a freshly
formatted card so that it lies in one run of clusters): every word of it
is a function of its place, and every word read is checked against it.
With the stock program (V222 0371) the program first copies the card
processor's port pins from it, since what pins 0 and 1 drive is not
known, and times the stock way over the same sectors.  Results on the
screen and on CAN 0x7F8 (records 0x5f-0x6a, in the source).  Nothing is
written to the card.  A burst that goes wrong leaves the processor out
of step with the host; the program notices, loads its program again,
starts the card again and goes on with the next test.

`tests/linkbench.rs` runs it in the emulator without firmware (no stock
program, so no pins and no stock time), every word checked:

| test | KB/s |
|---|---|
| host port, from the processor / to it | 12950 / 12050 |
| CMD17, / 4 | 1742 |
| CMD18, / 4, / 3, / 2 | 2091, 2786, 4170 |
| the same, burst | 2094, 2792, 4184 |

These say only that the protocol is no longer what limits: CMD18 runs
at the card interface's rate as the model has it, one data line (8
clocks a byte) at the divided clock, which a unit's interface may or may
not match.  The emulator gives a read of the host port one cycle of the
CPU (4 ns), so its host port figures mean nothing, and an unpaced burst
would outrun the card processor.  Since the run on the unit of
2026-11-17 the card processor polls its status before each word it
writes (a repeated move into the host port through a pointer lost
words there), about 120 ns a word, and a burst read is paced to match
(`BURST_PACE`, a pause of 20 turns of a loop before each read); what a
burst still saves is the status read before each word.

**On the unit, 2026-11-16, against the RP2040 bridge in the first
slot:** the stock way read 1 MB at 393 KB/s (3.1 Mbit/s), every word
right ([sdbridge.md](sdbridge.md), "Seen on hardware").  The program's
own tests did not run: its card processor program lost the words of
the card's answers on the unit (it wrote them by a repeated move into
the host port, which the emulator holds and a unit does not), so the
card's start stopped after CMD0.  It now polls the port's status before
each word (the run with the stock software is `tests/disc.rs`
`link_benchmark_from_the_sd_loader`), and on 2026-11-17 it ran through
against the bridge: **the host port carries 1.5 MB/s polled (12
Mbit/s) and 3.1 MB/s in bursts (25 Mbit/s), CMD17 809 KB/s, every word
right**; CMD18's blocks all came but their words were wrong, cause not
yet known ([sdbridge.md](sdbridge.md), "Seen on hardware").  Even
CMD17 alone carries more than the phone's whole stream measured on the
Pico (up to 660 KB/s).  To run it: `sdk/build.sh 192 linkbench`, the result
on a card as a `.BIN` for `sdboot`, with `LINKTEST.BIN` beside it (or
the bridge in the other slot).  What
to look for: CMD18's rate at each clock (the interface's real width and
clock), whether "late" stays at 0 when polled (whether a host of this
kind is fast enough for a stream), whether burst is clean, and errors in
the status column at / 2.  The main processor's DMA controller could
take the words instead (it does on the stock driver's reads), but the
request selector's setting for reads (at 0x12d00007 / 0x12d00003) is
not known: a trace of the stock driver (`--io-log` with a card) would
give it.

## Decoding

`sdk/examples/h264bench` decodes streams from an SD card with
`third_party/h264bsd` (the H.264 decoder that was in Android, in
portable C, baseline profile only; Apache 2.0 and MIT) and shows them
at half size, timing decoding and showing apart.  The streams come from
`tools/aa-streams.sh`: synthetic pictures, encoded as an Android Auto
phone encodes for a head unit that asks for 800x480 (constrained
baseline, CAVLC, one reference frame, no B frames, 30 frames a second),
five seconds each:

* MAP: a detailed picture panned slowly, as a moving map is (harder
  than most maps: more fine detail);
* LIST: a still screen with a highlight bar moving down a list (easy);
* FULL: motion over the whole picture (the worst case);
* MARGIN: MAP drawn into the top left 400x240 only, the rest black,
  which is what a phone sends when the head unit asks for 800x480 with
  margins that leave 400x240.  Whether phones honour such margins is
  not known yet.

Every decoded frame is checked: the program computes the CRC-32 of the
frames so far and compares it with what ffmpeg's decoder gives
(`NAME.CRC` on the card).  `tests/disc.rs`,
`sdk_decodes_h264_from_a_card`, does that in the emulator with a short
stream (`tests/data/margin.264`), started by the stock software
through `sdboot`, with the caches modelled.

### In the emulator

Every frame of all four streams decodes exactly as ffmpeg decodes it.
Decoding only, in frames a second (milliseconds a frame on average; the
slowest frame, a key frame, in brackets):

| stream | first build | `memset` a word at a time |
|---|---|---|
| FULL | 9.9 (100) | 13.7 (72; 108) |
| LIST | 21.5 (46) | 28.5 (35; 101) |
| MAP | 6.8 (146) | 9.7 (102; 231) |
| MARGIN | 8.6 (115) | 10.7 (92; 115) |

Showing a frame (the table look-up of `show`) costs some 7 ms more.

These count instructions: the emulator takes one instruction for one
cycle at 235 MHz and has no time for cache misses or the bus.  The
SH-4 can issue two instructions in a cycle, and main memory is slow
(95 ns an uncached store, `docs/hardware.md`), so the unit can come
out on either side of these figures.  **Only the unit can say**, and
the program is built to run there unchanged.  It runs every stream
twice, with its memory through P1 and through P0: the stock cache
setting the program finds (CCR 0x80008181) writes through in P1 and
copies back in P0, which the emulator does not time either.

The first build's profile (`--profile`, `tools/profile.py`) had a
third of the decoding time in the kit's `memset`, which went a byte at
a time, for the 2 KiB the decoder clears for each of a frame's 1500
macroblocks; that is what the second column fixed.  What remains is
spread out: interpolation for motion compensation about a third, then
`memcpy` (the decoder's copies of reference rows that cross the
picture's edge, and of coefficient counts, short and unaligned), the
loop filter and CAVLC.  Hand-written SH-4 code for the interpolation
and the loop filter is the obvious next step if the unit comes close.

### On the unit

The bench 192 (North American, software 0371), the program from a
32 MB card through `sdboot`, 2026-11-15, read off its screen.  Every
frame of every stream decoded as ffmpeg decodes it, on the real CPU as
in the emulator.  Frames a second decoding only, then with the picture
shown, then milliseconds a frame on average and the slowest (a key
frame each time):

| stream | memory through P1 (write-through) | through P0 (copy-back) |
|---|---|---|
| FULL | 5.3, 5.1; 186, 351 | 6.7, 6.3; 148, 246 |
| LIST | 10.4, 9.5; 95, 324 | 12.2, 11.0; 81, 221 |
| MAP | 3.9, 3.7; 255, 565 | 5.0, 4.7; 199, 404 |
| MARGIN | 4.9, 4.7; 202, 359 | 5.9, 5.6; 169, 249 |

The program found CCR 0x80008181 and MMUCR 0 (no address translation),
as the emulator has them.  Reading the eight files (twice over, 8272 KB)
from the card took 28.2 s: 293 KB/s, some 2.3 Mbit/s, through the card
processor and the stock software's program for it, a sector at a time.

So:

* The unit decodes at about half the emulator's rate (0.43 to 0.55 of
  it with copy-back): the emulator's one instruction a cycle is too
  kind for this kind of code, which waits for memory.  That ratio is
  worth remembering for any program heavy on memory.
* Copy-back is worth 20 to 28 % against the write-through the stock
  setting gives P1: decoding has to run with its frames in P0.
* With copy-back, typical 800x480 content decodes at 5 to 7 frames a
  second, and the margins case (5.9) is barely better than the whole
  picture of the same content (5.0): the black area is not free.

### The second round on the unit: the caches

The same unit and card, the same day, with `h264bench` 2: the streams
read into memory once, then decoded under five settings, every frame
checked (all 14 runs as ffmpeg decodes them), the results as CAN
records captured with a logic analyser.  Frames a second decoding only,
milliseconds a frame on average, the slowest frame, and the loop
filter's milliseconds a frame:

| setting | FULL | LIST | MAP | MARGIN |
|---|---|---|---|---|
| STOCK: CCR 0x80008181, the decoder as it came | 6.7; 150, 252; 28 | 12.5; 80, 225; 13 | 5.1; 196, 401; 24 | 6.0; 168, 251; 22 |
| COPY: full-pel blocks copied directly | 7.6; 131, 252; 28 | | 5.3; 189, 401; 24 | |
| COPY+CB: and P1 copy-back (0x80008185) | 13.8; 73, 124; 15 | | 8.9; 112, 232; 14 | |
| COPY+NOIX: and no index modes (0x80000101) | 8.2; 122, 238; 26 | | 5.7; 175, 378; 23 | |
| COPY+CB+NOIX (0x80000105) | **15.4**; 65, 112; 13 | **39.2**; 26, 100; 6 | **10.1**; 99, 211; 13 | **11.5**; 87, 113; 11 |

STOCK repeats the first round's copy-back figures (6.7, 12.2, 5.0,
5.9), so the measurement holds.

* **Stores through P1 written through were most of the unit's
  slowness.**  The decoder keeps its working buffers on the stack,
  which is in P1 like everything the kit's programs own, and the stock
  setting sends every store there to memory.  With P1 copy-back, FULL
  goes from 7.6 to 13.8 frames a second and MAP from 5.3 to 8.9.
* **The index modes cost a further tenth or so**: with IIX and OIX set,
  a program within one 32 MB has half of each cache.
* With both, the unit decodes at 92 to 98 % of the rate the emulator's
  instruction count gives (FULL 15.4 against 16.8, MAP 10.1 against
  10.3, MARGIN 11.5 against 11.2; LIST, almost all copies, 39 against
  53).  So the emulator's figures are now a fair guide, and fewer
  instructions are what makes it faster.
* Memory gives some 190 MB/s read and 89 MB/s copied (2 MB through P0,
  copy-back, under either setting).  The card gave 4136 KB in 13.9 s,
  297 KB/s.

`cache_setup` (`sdk/src/cache.S`) is how a program changes the setting
safely: it writes back and empties the operand cache through its
address array first, as the emulator's cache model now checks
(`--strict`).

### What would count as enough

At least 10 frames a second on typical 800x480 content: viable.  5 to
10: usable for navigation, with lag.  Under 5, even with margins: not
on the 192.

## Where that leaves it

With the caches set up for it, the 192 decodes typical 800x480 content
at 10 to 15 frames a second: at the "viable" line, before TLS, sound
and the link take their share of the processor.  Key frames take 110 to
210 ms, a hitch of a few frames each time one comes (phones send one
every few seconds or on demand).  What could still be gained, now that
instructions are what count: hand-written code for the interpolation
(a third of the instructions) and the loop filter (an eighth), and a
fast path for skipped macroblocks.

## Not yet done

(2026-11-18: the whole path is written: the bridge with the phone's
video in its card, `SDLINK.UF2`, and the viewer on the 192,
`sdk/examples/aaviewer`; tested in the emulator, and on the unit the
same evening it showed Google Maps from a phone at 10-13 pictures a
second, driven by the unit's knob and keys; no sound yet:
docs/sdbridge.md, "The phone's video into the slot".)

If decoding gets fast enough: sound
through a card processor (PCM), TLS's cost, the Android Auto protocol
tried on a Mac against a phone (certificate, cipher, margins, the bit
rate when frames are acknowledged slowly), `linkbench` on the unit and
then the bridge itself (the card side of the link, and writes for the
way back to the phone), and a short trial of Linux in the emulator.

## The 193

(2026-11-21.)  The same viewer, `aaviewer/`, runs on the 193 (8P0/8J0
035 193), started by rnse-sdk's `examples/sdload193` from a card in
slot 1 as `RNSE.BIN`, with the bridge (`SDLINK.UF2`) in slot 2.  On the
bench 193 it shows the phone's Android Auto (Google Maps, the media
card, the app bar) full screen, 800x480, at the phone's own 30 pictures
a second: some 17 ms decoding, 15 ms drawing and 3 ms reading a
picture, the bridge's 364 KB/s, no block read twice.  The 193's SH-4A
decodes about three times as fast as the 192.

What differs from the 192:

- **Reading.** The 193 reads the card through its own SD host (the
  kit's `sdhi_read_multi`, CMD18, 2.9 MB/s from the bridge on the
  unit), not through a card processor.  Its reads gulp the bridge's
  whole backlog each round, so the viewer decodes every waiting picture
  each round and draws the newest; decoding one a round (the 192's way,
  to keep the sound fed) never let the queue fall to one, and nothing
  was ever drawn.
- **The picture.** Shown whole, 800x480, not halved.  The kit draws on
  the 193 through a 16-bit plane (RGB555, as the stock software's
  planes); its earlier 8-bits-through-a-palette plane came out a flat
  light grey on the unit.
- **The board.** The bridge must be the Raspberry Pi Pico build at
  250 MHz (`SYS_KHZ=250000 ./build.sh`, `out/pico/SDLINK.UF2`); the
  RP2040-Zero build at 200 MHz answered the 193's CMD8 but not its
  CMD55.
- **The screen.** On the bench 193, whose software is locked by its
  anti-theft code, the screen stays dark until POWER is pressed, also
  while the viewer runs.
- **Sound.** The 193 plays the phone's sound through its own serial
  sound interface, not a card processor (the kit's `pcm_stream` on the
  193, from v0.4.0). The mix is the 192's, at 44.1 kHz, in blocks of
  2048 frames, twice the 192's length: the 193 takes no interrupt for
  sound, so the ring moves on only when the viewer pumps it. The
  amplifier is set over the 193's radio processor line. Tested in the
  emulator (`viewer_plays_the_phone_s_sound_on_the_193`); not yet heard
  on the unit.
- **The steering wheel.** As on the 192 (the kit's car driver).
  Since kit v0.4.0 the driver takes the CAN controller as the stock
  software left it (`can_attach`). Tested in the emulator
  (`viewer_follows_the_steering_wheel_on_the_193`); not yet on the unit.
- **Keys.** The knob and keys go to the phone as on the 192, and CD
  EJECT ejects; the display key opens and closes the display (kit v0.4.0,
  its motor lines read off the stock software; tested in the emulator,
  `viewer_keys_on_the_193`, not yet on a unit); RETURN held says
  there is no loader to return to (the 193's loader is on the disc).
- **Times.** Until kit v0.4.0 the kit's clock ran twice too fast on a
  real 193 (its tick handler was entered twice for each tick: rnse's
  `docs/hardware-193.md`, "Timer interrupts").  A viewer built on an
  earlier kit kept all its times at half the world's: its time-outs,
  its pacing of the sound, and the milliseconds in its reports, which
  are half of what a picture really took.  The figures measured on the
  unit before that have not been taken again.
- **Reports.** The bench has no console, so the viewer reports on CAN
  0x7F8 (records 0xd0-0xd7, in `aaviewer/main.c`; 0xd6 the sound,
  0xd7 the car).

### In a car: the viewer as the disc's own program

(2026-11-25.)  For a unit that goes back into a car the viewer is the
program of a disc of its own: no loader, no card with a program,
nothing pushed over CAN.  The bridge is on a ribbon behind slot 2 (the
slot itself empty, so the stock software, which looks at the slot's
card switch, leaves it alone).

    sh $RNSE_SDK/build.sh 193 $PWD/aaviewer
    rnse custom stock.iso V575 $RNSE_SDK/out/aaviewer-193.bin aa193.iso --index 0990

The stock software takes the disc for an update at every start (index
0990: above any installed one) and starts the viewer, about as long
after the start as it takes it to read a disc.

- **Nothing acknowledging on CAN (bench 193, beside the stock
  software, 2026-11-29).** A unit started with no other node on its bus
  (the CAN adapter's logger had stopped) read nothing from the bridge
  for 4 to 5 s about every 20 s, picture and sound standing still, for
  some twelve minutes; then it settled, and sent nothing on CAN any
  more. Started again with the adapter acknowledging: no such gaps in
  six minutes, and the unit on CAN as usual. One run each way: taken to
  be the stock software trying its bus again and again, not shown. A
  car's bus always acknowledges. On a bench, have the adapter open and
  acknowledging before the unit is switched on. (The Pico W bridge
  answered each gap by asking the phone to pause and to play again,
  which made the sound worse: a gap of 3 s is enough for it.)
- **Switched off by the knob (beside the stock software).** Standby
  leaves the stock software and the viewer running and reading the
  bridge, so the bridge does not take the unit for gone. The resident
  reads the stock software's status message, 0x661, from the mailbox it
  is sent from (first byte's low two bits: 3 on, 0 standby), and three
  seconds into standby the viewer sends the phone the play key if its
  sound was coming: on the bench 193 the track paused (2026-11-29). The
  unit sends nothing on CAN after such a standby, switched on again or
  not, so "on again" is never seen there: nothing waits for it (a first
  version did, and Android Auto stood still until a restart), the
  player is started again by hand, and a second standby is not seen.
  Not tried: a standby with the player already paused, and a car, whose
  bus stays up.
- **The key out.**  Nothing in the viewer puts a unit to sleep.  Once
  the lock's message has come at all, the key out of the lock (0x271 bit
  0 clear, or the message gone) for ten seconds without a break ends
  the viewer: the sound stopped, record 0xda on CAN, and a restart into
  the stock software, which sleeps with the car (`key_off_check`;
  `-DAA_KEYOFF_S=n`, 0 leaves it out).  A bus that never showed an
  ignition (a unit alone on a bench) changes nothing.
- **Back to the stock software:** CD EJECT, then the key out (or the
  power off and on).  While the disc is in, the unit is Android Auto
  only.
- Tested in the emulator: `android_auto_viewer_from_its_own_disc_on_the_193`
  (`tests/disc.rs`: the stock software starts it, also the software of
  another index with `RNSE_UNIT_DISC`; pictures, the display key, CD
  EJECT, the key out) and `viewer_hands_back_to_stock_at_key_off_on_the_193`.
  On a bench 193 (2026-11-25, the viewer pushed over CAN): the record
  9.5 s after the key went out, the restart, and the stock software up
  again; on a bench supply, which never goes away, it then starts the
  disc again some 77 s later, and the viewer hands back again.  Not yet
  in a car.

Needs rnse-sdk v0.4.0 or later (sound and CAN on the 193; v0.3.0 for the 193's SD host, its 16-bit
picture, `build.sh` building an example with a `place` file for the
193).

### A log on a card

The first drive (2026-11-25, the ESP32-S3 fed from slot 2's 3.3 V): the
connection came and went, the sound stuttered, the steering wheel's seek
keys did nothing and the viewer did not end with the key out.  In a car
nothing listens on CAN and the ESP32's console is not connected, so the
viewer can keep a log on a card instead: built with `-DAA_LOG`
(`aaviewer/log.c`), it appends text to a file `AALOG.TXT` on a FAT16 or
FAT32 card (not exFAT) in the slot the bridge is not in.

The file is made beforehand, full of zeros (16 MB is hours):

```sh
dd if=/dev/zero of=/Volumes/CARD/AALOG.TXT bs=1m count=16
sync; diskutil eject diskN
```

Only that file's own sectors are ever written, never the card's tables.
Each start of the viewer goes on at the first sector that is still
zeros; a full file takes no more (delete it and make it again).  To
read it: `tr -d '\0' < /Volumes/CARD/AALOG.TXT > aalog.txt`.

At its start the viewer says on the screen, for three seconds, whether
it found the file and whether a first write (read back and compared)
worked: `LOG: AALOG.TXT IN SLOT 1, WRITING WORKS (WAY n)`.  The way is 1
for CMD25 with the card as it was left, 2 after starting the card
again, 3 for single sectors (CMD24); the kit's writes
(`sdhi_write_multi`, `sdhi_write`) had been run on the emulator only
when this was written.

Each line begins with the viewer's clock (seconds since its start):

- `screen:` what the screen said (the slots, the bridge found or lost);
- `video:` and `sound:` every two seconds, the numbers of the CAN
  reports (0xd5-0xd7 above);
- `can:` every identifier on the car's bus at its first frame, the
  changes of the ignition lock's (0x271, 0x2c3) and of 0x5c0-0x5c3 (the
  steering wheel's keys are 0x5c3 in the kit) all, of the others at
  most four in ten seconds each, and every thirty seconds how many
  frames of each have come: which identifier moves when a key of the
  wheel is pressed, and what the lock sends with the key out, can be
  read off it;
- `ignition:`, `wheel:`, `input:`, `display:`, `RETURN held`, `key
  out`: what the viewer made of them;
- `E`: a line of the ESP32-S3's own log, with its clock after the `E`
  (below);
- `link:` the bridge's reads stopped.

The one SD host serves both slots.  The log's card is started once;
for a write the host is switched to it and back to the bridge (the
kit's `sdhi_card_set`: some 100 ms and the write, nothing read from the
bridge meanwhile), every 15 s while pictures come
(`-DAA_LOG_FLUSH_S=n`) and every 3 s without a bridge, and before the
viewer ends.  A power cut loses what came since.  Each write is a short
halt of the picture: a build for finding faults, not for keeping.

**The bridge's log.**  The ESP32-S3's firmware keeps what it prints (the
start's number and its cause, a brownout among them; devices joining
and leaving its network, with the reason; the session; every second
the rates and each device's signal) in a ring of 126 KB as well
(`esp32/main/blog.c`).  The viewer reads it through the link, a page a
sector (`aalink.h`, "The bridge's log": the input sectors of kind 3,
which are no events), and puts its lines into the file.  The same text
is at `http://192.168.4.1/` for a device on the bridge's network.

Tested on the emulator (`viewer_keeps_a_log_on_a_card_on_the_193`: a
card with the file in two runs of clusters, the bridge's card beside
it); not yet on a unit.

### The camera

A rear view camera on the unit's analog RGB input (the TV tuner's) does
not show by itself under the viewer: the stock software puts that
picture on the screen, and only for its own camera controller.  How it
does that was read off the stock software (V575 0350) on the emulator,
2026-11-25:

- It listens to CAN 0x543 (the camera controller's; bit 0 of the first
  byte: the picture is wanted), not to the reverse gear, and acts only
  with adaptation channel 4 at 2 (`adp_RvcActivation`; with 1 or 0
  nothing happens).
- Then: the video input's clock on (`0xffcc0024` bit 16 cleared); the
  input at `0xffc51000` enabled (`+0x00 = 0x10449`) and `0xffc53010 =
  0x11`; four settings over I2C (the master at `0xff908000`, of the
  R-Car kind) to the device at address 0x4c: registers 1, 2, 3 and 0x11
  = 0x3f, 0x50, 0x10, 0x20, which fit an AD9883-type RGB converter (a
  line of 0x3f5 + 1 clocks); the input's window and three buffers of
  832 x 496 x 2 bytes (`+0x30..0x38`), capture without end (`+0x08 =
  2`), `0xffc53010 = 0x2011`, then `0x3011`; the display unit's first
  plane on the same three buffers (mode `0x04004031`) and enabled in
  the priority register.  Off: `+0x08 = 0`, the enable bit cleared,
  `0xffc53010 = 0x11`.

The emulator models neither the converter nor the input (the I2C
transfer was stepped over to see the rest), so this is the order of
the stock software's writes and nothing about what a unit then shows.

`-DAA_CAMERA` (`aaviewer/camera.c`) does the same while the car is in
reverse (CAN 0x351, bit 1 of the first byte), with buffers of its own
and that plane alone on the screen, and puts the viewer's picture back
when no pictures come for a second and a half.  The log says how each
I2C setting went and what the input's status is.  Not yet seen on a
unit.

## In the stock software of the 193 (`aastock/`)

(2026-11-23, in the emulator; on a bench 193 since 2026-11-29, "On a
bench 193" below, which says what of this section a unit has shown and
what it put right.  It is an installation in flash.)  The aim: the stock software with
Android Auto in it, no disc, the bridge soldered to the back of the
unit's slot 2.  `aastock/` is a program that `rnse staged` (rnse's
`docs/firmware-format.md`, "A program behind a module") packs behind
the stock module `APFM` on a copy of the North American update disc
(V575: software 1050 of the disc of index 0230, the last one of Audi's,
or 10AA of 0320); the disc's own loader installs it, and the stock
software calls it at the second stage of its start.

    sh ../rnse-sdk/build.sh 193 $PWD/aaviewer                 # the viewer, and the kit's objects
    BESIDE=1 aastock/build.sh                                 # out/aastock.bin: Android Auto beside the stock software
    aastock/build.sh ../rnse-sdk/out/aaviewer-193.bin         # or: the take-over build
    rnse staged NA_FW_0320_0350.iso V575 aastock/out/aastock.bin out.iso
    rnse boot out.iso --variant V575 --ignition --sd-card bridge.img --key MEDIA@30000+1700 ...

Two builds:

* **Take-over** (the first milestone).  The viewer's image lies in
  flash behind the program.  MEDIA held for 1.5 s, or a phone reported
  by the bridge, stops the stock software and starts the viewer as a
  loader disc does today; its way out is a restart of the unit.
* **Beside** (`BESIDE=1`).  The viewer runs as a task among the stock
  software's, which goes on with radio, CAN, keys and its screens.  The
  phone's first picture comes in front by itself; MEDIA held switches
  between Android Auto and the stock screens.  A short MEDIA is the
  stock software's key as before.

What it uses of the stock software, found in the emulator for OS
V57510AA and at the same addresses in V5751050, the software of the
disc of index 0230 (`aastock/find/find.py` finds them in a build's OS
module by the routines' first instructions; `aastock/main.c`,
`start.S`; a disc of another build is refused when packed, by the words
the patches expect):

| | |
|---|---|
| memory | 10 MiB (6 in the take-over build) claimed at stage 2 from the boot ROM's pool, where and as the stock modules claim theirs (TRAPA #62, services 4 and 5), behind `APFM`'s own claim; it comes out of what becomes the OS's heap.  Not at stage 1: on a unit a claim made there does not hold (below) |
| a task | TRAPA #32 with 30 in r2 and a description in r4 (id, entry, priority, stack, size), at stage 2, as `APFM` does for its own task; delay: 10 in r2, milliseconds in r4.  Ids 0x5d and 0x5e, the viewer at priority 60 |
| time | the stock tick's handler, in the table the interrupt entry uses (as rnse-sdk's `examples/side193`), put there by the task once the stock software runs: the third stage, where it was done at first, is not called on a unit |
| cards | beside: the kit's own SD code (`src/hw193.c` of rnse-sdk) on the host the stock driver has, in turns with it: under the stock driver's semaphore (taken with `0x80653b44`, given back with `0x80653b10`, its number at 0x8ead1118 + 0x2ae), with the host's registers put back before it is given back.  The take-over build's look for a phone still goes through the stock driver (`0x80653598(drive, sector, buffer, count)`), which only works for a card the stock driver has started |
| keys | the faceplate driver's routines for a report of the keys and for one of the knobs, in its table of messages (the words at 0x8054ea10 and 0x8054ea14): ours in their place change the report and call them |
| picture | plane 4 of the display unit, which the stock software leaves out of use, with a surface of our own, put in front through the priority register; the tick puts it back within a millisecond of the stock software writing that register |

`aastock/shim.c` is what the viewer gets in the place of the kit's
hardware layer; the viewer's source is the one of the loader disc
(`-DAA_STOCK` only keeps it off the CAN controller).

Tested (`tests/aastock.rs`, with `RNSE_DISC`): the take-over on MEDIA
held and on a phone's arrival, each frame's CRC as ffmpeg's; two
minutes of keys without a bridge with every screen as the stock
software's; beside, the twelve pictures of the test stream decoded
with the stock software running (38 ms a picture to decode there, by
the emulator's count of instructions), in front by themselves, the
stock screen untouched by keys pressed meanwhile, its own keys back
after MEDIA held, and the display's key its own throughout; an MP3
file played by the stock software from a card in one slot, both tones
right and no gap, while the viewer reads the bridge in the other
(the slots the other way round from a unit: the emulated stock
software does not get a card in the emulator's second slot started,
with or without this program).

Not done, and what stands in the way of a unit:

* **On a bench 193** (2026-11-23, index 0320, OS V57510AA: its OS
  header and the start of `APFM` are the disc's, read over CAN by
  rnse-sdk's `dump193`): with the bridge (an ESP32-S3) wired to slot 2
  and nothing in the slot, the SD host says "no card" (+0x1c = 0x0720
  for both slots) and the stock software sends the slot no clock and
  no command, three starts of 78 s; the kit's driver reaches the bridge
  all the same.  With an empty card adapter in the slot the stock
  driver starts the bridge and goes round for ever, some 80 commands
  and 6 refusals a second (it asks for four data lines; the bridge has
  one), never reading a sector.  So the slot stays empty, the bridge is
  ours to start, and the stock software never knows of it: that is what
  the beside build does, and the emulator has the same switch
  (`--sd-undetected`).  The modified software itself has not been on
  the unit.
* Sound (the stock software's own path to the amplifier), the
  steering wheel's keys (the stock software has the CAN controller),
  the phone's picture in more than the viewer's 256 colours.
* The key that opens and closes the display is the stock software's
  with Android Auto in front, and tested so (the motor runs, the
  display moves and comes back).  CD EJECT is passed on the same way
  and is not tested: there is no disc in these runs.
* What 8 MiB less heap does to navigation; whether the display unit of
  a real 193 shows plane 4 as the emulator does; the stock driver's
  speed with the bridge (it reads a sector a command).
* The emulator's bridge is a card image: a bridge that makes its
  sectors up as the phone sends is not modelled.
* Every address above is of one build.  A bench unit on software 0310
  has OS V57510A0.

### On a bench 193 (2026-11-29)

V575, software 1050 (the disc of index 0230), a Pico W bridge
(`PICOAA` db1b5a4) on slot 2, the unit on a bench with a CANable.  The
first image was installed from a disc; every one after it went in over
CAN (`apfmwrite`, below).  What the unit showed, in the order it did:

* **`rts` with `ldc r4, sr` in its delay slot** is a slot illegal
  instruction (EXPEVT 0x1a0) on the processor, and the stock software's
  answer to that is a restart half a second later: ten of them, then
  the boot ROM's "Set Original CD-ROM".  It was the first thing the
  program's task did.  The emulator ran it; it has the exception now
  (and for PC-relative moves in a delay slot).  Found by halves over
  CAN: the program with nothing in it, with one task, with a task that
  waits three seconds first.
* **The black box** (`BOX=1`, `aastock/box.c`): records on CAN 0x7F8
  from mailbox 7 while the stock software runs: where the tick
  interrupted it every 20 ms (a profile), events, the processor's
  exceptions through the stock software's own table of handlers, the
  viewer's console and its reports.  Everything below was read from it.
* **The key routines at pinned addresses** (`aa_key_pin`, `aa_knob_pin`
  in `start.S`, `link.ld`): the two words of the stock software that
  are changed name them, so another build of the program goes behind
  `APFM` with the stock words as they are, over CAN.
* **The caches.**  The stock software has CCR at 0x101 (read on the
  unit): the caches on, P1 written through, P0 with copy-back, MMUCR
  0.  The program is linked for P0 (0x0cb00000), where the stock
  software's own application runs, and all of it but the start is
  copied to RAM at stage 2 (written back from the cache before it is
  run).  What hardware reads past the cache is written back: the sound
  blocks (the kit does), the surface.
* **The picture.**  Plane 4 with a transparent colour of 0x8000 let the
  stock screens through its black: the A bit of a 1555 pixel does not
  count for the transparent colour either.  Mode bit 14 (no
  transparent colour) ended it.  The viewer's YCbCr pictures
  (`-DAA_YUV=1 -DAA_YUV_SQ`) go to the same plane 4, which takes that
  format as plane 2 does; the store queues a line at a time with
  interrupts held off and QACR0/1 put back, since the stock navigation
  uses a store queue too.  The program takes 10 MiB for it.
* **The stock software sets the planes anew** behind Android Auto:
  DPPR to its own order and plane 4's mode to 0.  Now and then for a
  change of its screen; every five seconds for as long as its
  navigation is the mode it is in with no disc of its own in the drive
  (the same in the emulator, `rnse boot ... --no-disc --key NAV@...`).
  The tick puts both right within a millisecond, and the display still
  catches some.  So the program takes the stock software out of that
  mode when it sees the pattern: a CAR key of its own making (CAR, TEL,
  MEDIA and RADIO end it; SETUP, INFO and NAME are shown over the
  navigation, which goes on), and NAV again when MEDIA held brings the
  stock screens back.  With that the flashing stopped.
* **Sound.**  The kit's sound output as it is (the chip's sound
  interface and DMA channel 3), while the phone's sound has the
  amplifier: asked through the stock software's own routine for a
  message on a serial line (`S_RADIO_SEND(0, message, time)`: the radio
  processor's is line 0; the message from its command on, the length
  in two bytes), with 81 [08 04 volume 0 0 0 0 01 03] and 81 [0a 0d] as
  the kit's `radio_source`, and the tuner back with [08 03 ...] and
  [0a 02].  The stock software's own word for the source it wants (8
  bytes before `S_AMP`, where it has the source and the volume as
  asked) is set to match, or it asks for its own again every four
  seconds (in the emulator); not in the first fifteen seconds, when it
  asks for the tuner whatever is there.  The volume is the stock
  software's knob.  The channel plays two blocks of 46 ms by itself and
  must be given the next in time: from the tick here, since the viewer
  comes to it only between pictures (in six minutes the channel stood
  still for 1 ms).  What is left to hear is the viewer's own buffer
  running empty at the start of a session and when the stock software
  takes the processor for a second.
* **Keys.**  The function keys (RADIO, NAME, TEL, NAV, INFO, CAR,
  SETUP, and a short MEDIA) are the stock software's with Android Auto
  in front: its screens come back with the key's.  MEDIA held brings
  Android Auto in front again.  Display and CD EJECT work with it in
  front (tried).
* **Numbers**: 25 to 30 pictures a second, 21 to 30 ms to decode one,
  2 to 5 to show it, 2 to 3 to read it; a third of the processor idle.
* **The bridge**, not this program: it gave nothing for the first one
  to two minutes of two sessions, and once stopped answering for three
  seconds and came back with no phone (the viewer's "the card processor
  stopped", then "no phone"), which took the picture and the sound
  away for twenty seconds.

In the emulator only, so far: the steering wheel's keys (read from the
stock software's own mailbox for 0x5C3 where the controller leaves the
frame; `the_steering_wheel_s_keys_beside_the_stock_software`).

Other builds.  The stock software's places are in a header a build
(`aastock/builds/`, `STOCK=` for `build.sh`; `aastock/find/find.py`
writes one from a build's OS module).  V574 1040 and VB48 1000 (the
European disc of index 0220 / 0700) have theirs, and do not work yet:
they have two more modules, VRM and DIG, that set the pool to their own
ends behind `APFM`'s stage 2, below this program's RAM, so that the
OS's heap comes to lie over it (VB48 in the emulator: an address error
soon after the start); and `rnse staged` cannot yet pack V574, which is
not the last variant of its disc.  The claim has to be made where the
OS takes the pool for its heap, by a word of the stock software changed
for that.

### The diagnostic resident (`aastock/diag.c`)

A second program for the same place behind `APFM`, to ask a unit that
runs the stock software: rnse-sdk's `examples/side193` (the monitor
that answered on a bench 193 from a disc) started by the stock software
itself at every start.  It changes no word of the stock software, reads
no key and calls nothing of the stock software but the OS's services
for a task; it claims 64 KiB at stage 2, describes a task there, and
the task puts it in front of the tick handler once the stock software
runs; from the tick it answers on CAN (requests 0x7F2, answers 0x7F3, a
block's bytes 0x7F9, records 0x7F8; `mon193`'s protocol, which
rnse-sdk's `tools/bench193.py` speaks).  A frame counts as sent when
the controller acknowledges it.

    DIAG=1 aastock/build.sh                                   # out/aadiag.bin
    rnse staged NA_FW_0230_0260.iso V575 aastock/out/aadiag.bin aadiag.iso --index NNNN

Tested (`tests/aadiag.rs`, arbitrary RAM and the caches modelled, with
the disc of 10AA or of 1050): its answers beside the stock software (a
block of 52 frames with its CRC among them), writes to the flash and
the battery-backed memory refused, the stock software's screens, keys
and own frames as without it, OFF; the display opening and a disc
ejected with it as without it; and the whole way there and back by the
stock software's own update.

**On a bench 193** (H07, software 1050 from the disc of index 0230,
2026-11-28).  Four versions went on the unit, the first three silent;
what each showed (read from its RAM with rnse-sdk's `examples/dump193`
pushed to the SD loader, and at last asked of the program itself):

| version | what it did | what the unit showed |
|---|---|---|
| a program that only returns | nothing | the longer module installs, the software runs as before for as long as it was left, a disc left in at its own index is not taken again |
| 2 | RAM claimed at stage 1, tick hooked at stage 3 | silent.  Its mark was set, and the operating system's pool header stood in the RAM it had claimed: a claim at stage 1 does not hold |
| 3 | RAM claimed at stage 2 | silent.  The claim held, the pool had stood at 0x0caf0fe8 as in the emulator; nothing of stage 3 |
| 4 | stage 3 counted, and a task that hooks the tick | **answers.**  Stage 3 was called 0 times; the task's description was taken (answer 0), the task hooked the tick (table 0x8e8d0400, handler 0x804cc3e4, VBR 0x80400290); 301 clock records in ten minutes without a gap, no frame given up, display and eject as on the stock unit |

So a program behind `APFM` claims its RAM and describes its tasks at
stage 2 and does everything else from a task.  rnse's stand-in for the
boot ROM was changed to fail where the unit did.

The same day showed what does *not* run on that unit: the software of
index 0320 (10AA) with the anti-theft patch for a changed drive
(`drive-swap-0340.iso`), with the unit's own drive back in it,
restarted about 195 s after every start and left one wrong word in the
OS module (0x00401554), after which the boot ROM asked for a disc.
That is that image's doing, not a longer `APFM`'s; the cause was not
looked for.

### Writing `APFM` over CAN (`aastock/apfmwrite/`)

For a bench unit, asked for, and the one program here that writes
flash: pushed to the SD loader (`canbench.py run PORT LOG --push
aastock/out/apfmwrite-193.bin`, the loader disc in the drive), it
erases the one block the module `APFM` lies in (128 KiB at 0x00b00000)
and writes the module it carries, then starts the unit again.  It
checks first that its module is an `APFM` for that address with the
sum in its header, that the flash has one of the same version there and
the directory names it, and that the block is erased behind it; no
command goes to an address outside the block.  The commands are the
stock loader's.  `aastock/apfmwrite/build.sh DISC.iso` makes it from a
disc `rnse staged` wrote.  On the bench unit: erased in 0.52 s, 28 KB
written, every word as written, about 8 s with the push.  No loader,
menu or resident offers it, and it is for one module of one block: a
resident with the viewer in it is longer than that and goes by disc.

