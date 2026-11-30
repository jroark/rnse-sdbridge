# The bridge on a Waveshare RP2350B-Plus-W

One board does all of the bridge, with no ESP32: it is the SD card in the unit's slot, the phone's Wi-Fi access point, and wireless Android Auto's start over Bluetooth. An ESP32-S3 can't do that start because it has only Bluetooth LE, so it needed the phone's developer-only "head unit server". The board is an RP2350B (two Cortex-M33 cores, 520 KB of RAM, three PIO blocks) and a CYW43439 (2.4 GHz Wi-Fi 4 and Bluetooth 5.2, Classic included).

| File | What it is |
|---|---|
| `picow/probe.c` → `PICOPROBE.UF2` | The desk probe: Wi-Fi + Bluetooth + TCP throughput, no card, no certificate |
| `picow/aabridge.c` → `PICOAADESK.UF2` | `PICOAA` with its log also on the USB-C serial port. Never in a slot: USB serial puts interrupts on the card's core |
| `picow/aabridge.c` → `PICOAA.UF2` | The bridge whole: the card as in `src/sdlink.c`, the phone over Wi-Fi as `esp32/main/main.c` did it |
| `src/btstart.c`, `src/aawifi.c` | The Bluetooth start (BTstack Classic) and its messages (host-tested: `tests/aawifi_host.c`) |
| `src/dhcpd.c` | The access point's DHCP server (lwIP raw UDP, 8 leases) |
| `picow/plog.c` | The log: UART0, the unit's log pages (`-DAA_LOG` viewers), and http://192.168.4.1/ |
| `picow/boards/waveshare_rp2350b_plus_w.h` | The board for the pico-sdk: the CYW43 on GPIO 36-39 |

## How the phone finds it

This is what WirelessAndroidAutoDongle does, read from its source:

1. The board is discoverable as **"RNS-E AA xx:xx:xx:xx:xx:xx"**, a car-audio device. Pairing needs no PIN (Secure Simple Pairing, "just works"). It registers two Bluetooth records: a headset (HSP HS, RFCOMM channel 2), and "AA Wireless", UUID `4de17a00-52cb-11e6-bdf4-0800200c9a66` on RFCOMM channel 8.
2. Every 20 s, until a phone is on TCP, the board connects as a headset to the first phone it is paired with. That is what makes the phone look for the head unit's AA service.
3. The phone opens channel 8. The board sends **WifiStartRequest** (192.168.4.1, port 5288). The phone asks with **WifiInfoRequest**, and the board answers with **WifiInfoResponse**: `rnse-aa`, the key, the access point's BSSID, WPA2-Personal, dynamic. The phone's WifiStartResponse and WifiConnectStatus are logged.
   - Each message is `[payload length: 16 bits big-endian][id: 16 bits][protobuf]`.
4. The phone joins `rnse-aa`, gets 192.168.4.16 or later by DHCP, and connects to **192.168.4.1:5288**. The board, as the head unit, starts the session: the version request, then TLS with the head unit's certificate. From there it is the same session as SDLINK's and the S3's (`src/aa_feed.c`).

A new connection from the phone replaces the old one. A connection with nothing from the phone for 6 s is given up.

## Wiring

The card's three lines are the same GPIOs as the RP2040's (`docs/sdbridge.md`, "Wiring"), on the board's header:

| SD card contact | Signal | RP2350B-Plus-W |
|---|---|---|
| 5 | CLK | GP2, through 100 ohms |
| 2 | CMD | GP3, through 100 ohms |
| 7 | DAT0 | GP4, through 100 ohms |
| 3, 6 | VSS | GND |
| 4 | VDD | see below |

- GP0 is the log, UART0 TX at 115200 baud: a USB-serial adapter's RX and GND.
- `PICOAA.UF2` also logs on the USB-C port's serial. Its USB, and the default alarm pool USB needs, are started on core 1 (`PICOAA_USBLOG`; the start-up's pool is skipped), so core 0 still takes no interrupt. The 1200-baud reset into the RP2350 drive works with it too.
- GP23 is the LED:
  - a slow blink while waiting;
  - a fast blink while the session runs;
  - steady on while the unit reads pictures.

**Power**

- **On the desk:** use the USB-C port, with the slot's VDD **not connected**, as with the RP2040.
- **From the slot:** the slot's 3.3 V (contact 4) into the board's **3V3(OUT)**, pin 36, with **3V3_EN**, pin 37, tied to GND, pin 38, beside it, so that the board's own regulator is off. The board then runs only while the unit powers the slot. USB may stay plugged in, carrying the log and the flashing alone, both only with the unit on. To run the board on the desk again, take the tie off. (Without the tie, the slot and USB must never both be connected: two supplies tied together fight.)
  - Done on the bench 193, 2026-11-29: two sessions of six minutes, the picture at 24 to 31 a second with sound, the board never starting again, no card errors and no fault of the radio.
  - **Not measured:** the current, and what the slot can give. The CYW43's transmit peaks are a few hundred mA; a capacitor of 100 µF or more across 3V3 and GND at the board is a cheap guard. The feeding of 3V3(OUT) with the regulator off is the Pico's usual way; this board's schematic was not read.
  - A unit that loses its power asks for its PIN when it is back, and keeps the amplifier quiet until it has it: no sound in Android Auto until then.

## Building and flashing

```sh
picow/build.sh                                       # out/picow/PICOPROBE.UF2
AA_CERT=~/rnse-hu-cert/headunit.crt AA_KEY=~/rnse-hu-cert/headunit.key picow/build.sh   # + PICOAA.UF2
```

- The SDK is `work/pico-sdk`, as `build.sh` pins it. `picow/build.sh` initialises its `cyw43-driver`, `lwip` and `btstack` submodules if they are empty.
- `SYS_KHZ` defaults to 200000. The CYW43's SPI is kept at or below the SDK's default of 37.5 MHz: 33 MHz at 200 MHz. At 50 MHz, the chip's limit, the bus failed after ~10 minutes in a slot (see "First run in a slot").
- `AA_MAX_UNACKED` works as in `build.sh`.
- To flash: hold BOOT while plugging in the USB-C, then copy the UF2 onto the **RP2350** drive.

## On the desk, in this order

**1. The probe (`PICOPROBE.UF2`).**

1. Open the USB serial port (`/dev/cu.usbmodem…`, 115200) or GP0.
2. Join the Mac to `rnse-aa` (key `rnsetest1234`).
3. Run:

   ```sh
   python3 -I picow/tcptest.py send 20     # Mac -> board, the phone's direction (port 5001)
   python3 -I picow/tcptest.py recv 20     # board -> Mac (port 5002)
   ```

The bridge needs ≥ 800 KB/s in the "send" direction while Bluetooth is on. Video peaks were ~635 KB/s on the S3, and the 193's 70 ms pacing needs less.

Then pair the phone with "RNS-E AA" and turn on wireless Android Auto in its settings. The probe does the whole Bluetooth start, and the log shows:

```
bt: the phone … opens the AA channel
bt: -> WifiStartRequest 192.168.4.1:5288
bt: <- 2 …   bt: -> WifiInfoResponse …
tcp: the phone connected to 5288
tcp: the phone's first bytes: …
```

The probe has no session, so the phone gives up after a while. That is expected. Its log is also at http://192.168.4.1/.

**2. The bridge (`PICOAA.UF2`), no unit:** the same start, then the session: "the phone connected from 192.168.4.x", "the session runs", and a line a second with video fps and TCP KB/s.

**3. The bridge in a slot:** as SDLINK or the S3: the viewer from the slot-1 card (AACAR.BIN), the board's card in the other slot.

## Desk results, 2026-11-28 (Pixel 11 Pro XL)

- **Probe:** the phone was already paired. It took the headset link, opened the AA channel and got the Wi-Fi details; its WifiStartResponse is status 0.
  - The first runs failed. The phone joined `rnse-aa`, waited ~10 s, and left with WifiConnectStatus **−11**.
  - Cause: with `LWIP_DHCP 0`, lwIP drops every packet from 0.0.0.0, so the DHCP server never heard the phone. `picow/lwipopts.h` now has `LWIP_DHCP 1`.
  - After the fix: DHCP gave .16, WifiConnectStatus was 0, and the phone connected to 5288.
- **`PICOAADESK.UF2`:**
  - The phone came back by itself after the flash: headset, start, Wi-Fi, TCP.
  - Version 1.7, then TLS ECDHE-RSA-AES128-GCM (the RSA step took 737 ms), then every channel open.
  - Over 70 s: video 22–30 fps (30 most of the time), TCP up to 500 KB/s, decrypting ≤ 33 %, sound 184–208 KB/s, nothing dropped, no reconnects. That is the S3's desk figures (28–31 fps, up to 635 KB/s).
  - Logs are in `work/picow-logs/` (not committed).
- **Before the desk sink:** the stream filled, because pictures wait for the unit. The bridge held the phone back, and the old "nothing for 6 s" rule then closed the link. That rule now ignores silence while the phone's bytes wait for room. A dead link is found by TCP keepalive (3 s idle, 3 probes 1 s apart).

**No unit yet.** Until a unit has read any of AALINK.BIN since the board started (the desk, or the car before the viewer has begun), the phone's messages are counted and dropped, and each picture is acknowledged as soon as it ends. Without this the pictures wait for a reader that never comes, and the phone gives up, as it did with `PICOAA.UF2` on the desk. After the first read, the stream is the only path, as in SDLINK and the S3, and the viewer's first key-frame request starts its pictures. The status line says "no unit yet: pictures dropped" until then.

Wiring, drawn: the "Pico W bridge wiring" page (claude.ai artifact), from the tables above.

## First run in a slot, 2026-11-28 (bench 193, AA disc, AACAR.BIN viewer, CANable acking)

`PICOAA.UF2` with its USB log, board on its own USB-C power:
- The unit read the board as a card: 445–594 KB/s out, slowest answer 42 host clocks, no bad CRC.
- Video 11–26 pictures/s (mean 18.7 over the first 27 s), TCP up to 552 KB/s, decrypting ≤ 38 %, sound 176–238 KB/s with nothing dropped, 0 pauses, the unit at most one picture behind.
- Logs: `work/picow-logs/slot-2026-11-28.log`, CAN `work/picow-logs/can-slot-2026-11-28.log`.
- **After 9 min 45 s at 25–33 fps, the CYW43's bus failed:** two `[CYW43] error: hdr mismatch`, then `STALL … timeout` / `send_ethernet failed` on every send. Wi-Fi was dead for good while Bluetooth and the card kept working. The phone then showed "To continue select Android Auto on your vehicle screen" (Bluetooth start, no Wi-Fi), and the user saw the unit lock up.
  - Its SPI was at 50 MHz (200 MHz / div 2 / 2), the chip's limit. It is now div 3, 33 MHz (commit after c078469).
  - After the reflash, the phone and the unit both came back by themselves.
- At 33 MHz the same two errors came after 3.5 minutes, but the chip went on. At 25 MHz the chip didn't start at all ("CLM load failed").
  - The cause: the SDK's `spi_gap01_sample0` samples each bit as the clock falls, the moment the chip changes it, so it only works while the clock is fast.
  - Now `spi_gap0_sample1`, which samples on the rising edge, at 25 MHz (`13e8163`). The chip starts and runs clean, with up to 384 KB/s of TCP seen.
- **Keys died after a mid-run reflash.** When I reflashed the board while the viewer ran, the viewer found its card again but its keys, volume and display motor stopped. A power cycle of the unit fixed it. Cause not established, so **don't reflash the board while the viewer runs.**
- **Phone stayed on Bluetooth after a session ended.** The phone ended its TCP session but kept the headset link and AA channel open, and never started again. The board now closes both and calls the phone again after 3 s (`560355e`).
- **Black screen after the handover.** With the viewer started while the board was dropping pictures, the viewer decoded 30 fps and showed nothing: the codec configuration had been dropped and no key frame was asked for. Now the configuration is always kept, and a key frame is asked for at the unit's first read (`ef0c0c0`). Video shows on the unit after the handover.
- **Stutter.** Sound stuttered during Maps redraws with the 384-block ring. It is now 480 blocks (`9c46a45`). The handshake's heap peak is 37 KB of the 73 KB there.

## The radio's bus and Bluetooth, 2026-11-29 (bench 193, beside the stock software)

- **The fault.** In the unit's slot, every 46 s to 19 min of a session, one frame from the CYW43 came wrong (`[CYW43] error: hdr mismatch`): its first byte right, some 12 bits right, the rest of the frame noise; the bus's test word still read `feedbead`, and nothing was received afterwards. `watch_cyw43` starts the board again at the first such header (`picow/patches/cyw43-spi-resync.patch` counts and logs them). The phone is back in about half a minute.
- **When.** The four faults with a clock time fell at seconds 18, 43, 43 and 43 of the minute, five apart, across restarts of the board and the unit: something periodic outside both.
- **The experiment.** The CYW43 carries Bluetooth over the same bus as Wi-Fi. `btstart_radio(0)` switches Bluetooth off 15 s into a session and on again when the session ends (`-DPICOAA_BT_STAYS` keeps it on). A Pixel kept its session without Bluetooth, and was called again and came back after one ended. From then no fault in some 45 min over four sessions, where the longest gap before had been 19 min. Not proven: no single long session yet, and the cause within the bus is not known.
- **A unit that goes.** A unit that reads nothing for 3 s is taken for gone (asleep): the session is kept, the pictures dropped, and the phone asked to pause (the key MEDIA_PAUSE) if its sound came within the last 10 s, and to play again when the unit reads again. The last second was not enough: the sound is held back before the unit is taken for gone. Seen: the session kept over 3.5 min of sleep. The pause with the 10 s rule has not yet been seen.

## Things to know

- **Flash writes and core 0.** BTstack writes the pairing keys to the last two sectors of the flash. The pico-sdk's default way to write flash safely stops the other core, and core 0 is the card's command line with no interrupts, so it can't be stopped. `aabridge.c` therefore replaces `get_flash_safety_helper` and only turns off core 1's interrupts.
  - This is safe because core 0 runs from RAM. I checked this in the linked ELF by walking the call graph from `command_loop` and looking for flash addresses in its literal pools.
  - Two functions are still in flash: `crc_init` and `registers` (reached from `card_reset`). They run only once, in `main`, before core 1 starts (`card_reset`'s `done`).
  - While a key is written, the card's data side stops for the erase (tens of ms). **Pair on the desk, not with the unit reading.**
- **The ring is 384 blocks (192 KB)**, against the RP2040's 128 and the S3's 1024; the heap is ~77 KB, against the RP2040's 61 KB. `arm-none-eabi-size` is printed by the build.
- **The log ring keeps 64 pages** (31 KB) of the 256 that `aalink.h` numbers. Older pages read as empty.
- **2.4 GHz only.** The Pixel ran sessions over the S3's 2.4 GHz access point, but some phones may want 5 GHz for wireless AA.
- **Headset links.** If the car has its own Bluetooth phone module, the phone holds two hands-free/headset links.
- **RP2350 erratum E9:** inputs left floating can sit at ~2 V. GP5-GP7 (DAT1-DAT3) are inputs without pulls, as on the RP2040, and nothing reads them.
- **BTstack's licence** (the SDK's `pico_btstack/LICENSE.RP`) covers products that use or are derived from Raspberry Pi's Pico W / Pico 2 W / **RM2**. This board carries the RM2 ("Raspberry Pi Radio Module 2"), so it is covered. Check the licence again before anything is made public.
