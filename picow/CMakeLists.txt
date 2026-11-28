# The RP2350B-Plus-W's firmware (picow/build.sh): Wi-Fi and Bluetooth on
# its CYW43439, the sources shared with the RP2040 bridge in ../src.
cmake_minimum_required(VERSION 3.13)
set(PICO_BOARD waveshare_rp2350b_plus_w)
set(PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/boards)
set(PICO_PLATFORM rp2350-arm-s)
include(${PICO_SDK_PATH}/pico_sdk_init.cmake)
project(picow C CXX ASM)
pico_sdk_init()

if (NOT SYS_KHZ)
    set(SYS_KHZ 200000)
endif()
add_compile_definitions(SYS_KHZ=${SYS_KHZ})
# The CYW43's SPI clock is half the PIO's (sys / div / 2).  Kept at or
# below the SDK's own default, 37.5 MHz (150 MHz / 4): at 200 MHz with
# div 2 it ran at 50 MHz, the chip's limit, and in a slot of the 193,
# 2026-11-28, after 9 min 45 s of a session the bus's headers came back
# wrong ("hdr mismatch") and the chip never answered again.  At 33 MHz
# (div 3) the same two errors came after 3.5 minutes, but the chip went
# on.  At 25 MHz the chip did not start at all ("CLM load failed"): the
# SDK's program, spi_gap01_sample0 ("for high cpu speed"), samples each
# bit as the clock falls, the moment the chip changes it, which holds
# only while the clock is fast (the error rate was a margin, not the
# speed).  spi_gap0_sample1 samples as it rises, half a clock after the
# chip changed the bit: at 25 MHz (div 4 at 200 MHz), some 4 times what a
# session needs, with room to spare.
math(EXPR CYW43_DIV "(${SYS_KHZ} + 49999) / 50000")
add_compile_definitions(CYW43_PIO_CLOCK_DIV_INT=${CYW43_DIV} CYW43_PIO_CLOCK_DIV_FRAC8=0
    CYW43_SPI_PROGRAM_NAME=spi_gap0_sample1)

set(SRC ${CMAKE_CURRENT_LIST_DIR}/../src)

# Which firmware this is, said at the start, in the status lines, at
# http://192.168.4.1/ and to the viewer (the state sector): the commit,
# "+" after it when the tree has changes not committed.  (Taken when
# picow/build.sh runs cmake, which it does every time.)
execute_process(COMMAND git rev-parse --short=7 HEAD WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
    OUTPUT_VARIABLE PICOW_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
execute_process(COMMAND git status --porcelain --untracked-files=no WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
    OUTPUT_VARIABLE PICOW_DIRTY OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if (NOT PICOW_COMMIT)
    set(PICOW_COMMIT unknown)
endif()
if (PICOW_DIRTY)
    set(PICOW_COMMIT "${PICOW_COMMIT}+")
endif()
add_compile_definitions(PICOW_COMMIT="${PICOW_COMMIT}")
message(STATUS "picow firmware commit ${PICOW_COMMIT}")

add_executable(picoprobe probe.c plog.c ${SRC}/btstart.c ${SRC}/aawifi.c ${SRC}/dhcpd.c)
set_source_files_properties(probe.c PROPERTIES COMPILE_OPTIONS "-include;${CMAKE_CURRENT_LIST_DIR}/plog.h")
target_include_directories(picoprobe PRIVATE ${CMAKE_CURRENT_LIST_DIR})
target_compile_options(picoprobe PRIVATE -Wall -Wextra -O2)
target_compile_definitions(picoprobe PRIVATE PICO_STDIO_USB_STDOUT_TIMEOUT_US=1000)
target_link_libraries(picoprobe pico_stdlib hardware_vreg
    pico_cyw43_arch_lwip_threadsafe_background pico_btstack_classic pico_btstack_cyw43)
pico_enable_stdio_usb(picoprobe 1)
pico_enable_stdio_uart(picoprobe 1)
pico_add_extra_outputs(picoprobe)

# The bridge whole (picow/aabridge.c): PICOAA.UF2, only when the build has
# a certificate and key (AA_CERT_HEADER, made by pem2c.py under work/).
# The card's side as SDLINK's: in RAM (BRIDGE_RAM, no jump tables or
# library calls in its loops); the default alarm pool and USB serial are
# started on core 1 (aabridge.c, PICOAA_USBLOG), so that no interrupt is
# ever core 0's, the command line's.  The log is on the USB-C port's
# serial, UART0 (GP0) and at http://192.168.4.1/.
if (NOT AA_MAX_UNACKED)
    set(AA_MAX_UNACKED 1)
endif()
if (AA_CERT_HEADER)
    get_filename_component(AA_CERT_DIR ${AA_CERT_HEADER} DIRECTORY)
    # (mbedTLS's settings from ../src, found by name, without the rest of
    # ../src, whose tusb_config.h is a USB host's.)
    configure_file(${SRC}/mbedtls_config.h ${CMAKE_CURRENT_BINARY_DIR}/mbedtls/mbedtls_config.h COPYONLY)
    set(AA_OWN ${CMAKE_CURRENT_LIST_DIR}/aabridge.c ${CMAKE_CURRENT_LIST_DIR}/plog.c ${SRC}/card.c ${SRC}/volume.c ${SRC}/crc.c ${SRC}/aastream.c
        ${SRC}/aa_feed.c ${SRC}/aa_streamsink.c ${SRC}/aa_session.c ${SRC}/aa_tls.c ${SRC}/aa_hu.c ${SRC}/aap.c
        ${SRC}/btstart.c ${SRC}/aawifi.c ${SRC}/dhcpd.c)
    add_executable(picoaa ${AA_OWN})
    pico_generate_pio_header(picoaa ${SRC}/sd.pio OUTPUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/aa)
    target_include_directories(picoaa PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${AA_CERT_DIR} ${CMAKE_CURRENT_BINARY_DIR}/mbedtls)
    target_compile_options(picoaa PRIVATE -Wall -Wextra -O2)
    set_source_files_properties(${AA_OWN} PROPERTIES COMPILE_OPTIONS "-include;${CMAKE_CURRENT_LIST_DIR}/plog.h")
    set_source_files_properties(${SRC}/card.c ${SRC}/volume.c ${SRC}/crc.c ${SRC}/aastream.c
        PROPERTIES COMPILE_OPTIONS "-include;${CMAKE_CURRENT_LIST_DIR}/plog.h;-fno-jump-tables;-fno-tree-loop-distribute-patterns")
    target_compile_definitions(picoaa PRIVATE AAP_MESSAGE_MAX=8192 AA_TLS_OUT_BUF=4096 MBEDTLS_SSL_OUT_CONTENT_LEN=4096
        AA_MAX_UNACKED=${AA_MAX_UNACKED} VOLUME_PROGRAM_ROOM=512
        "BRIDGE_RAM=__attribute__((section(\".time_critical.bridge\")))"
        PICO_RUNTIME_SKIP_INIT_DEFAULT_ALARM_POOL=1 PICOAA_USBLOG=1 PICO_STDIO_USB_STDOUT_TIMEOUT_US=1000
        CYW43_LWIP=1)
    target_link_libraries(picoaa pico_stdlib pico_multicore pico_flash pico_rand hardware_pio hardware_dma hardware_vreg
        pico_mbedtls pico_cyw43_arch_lwip_poll pico_btstack_classic pico_btstack_cyw43)
    pico_enable_stdio_usb(picoaa 1)
    pico_enable_stdio_uart(picoaa 1)
    pico_add_extra_outputs(picoaa)
endif()

# The same on the desk (PICOAADESK.UF2): the log on the USB-C port's
# serial too, with the default alarm pool.
# USB serial's interrupts are on core 0 then, the card's command line:
# never in a slot.
if (AA_CERT_HEADER)
    add_executable(picoaadesk ${AA_OWN})
    pico_generate_pio_header(picoaadesk ${SRC}/sd.pio OUTPUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/aadesk)
    target_include_directories(picoaadesk PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${AA_CERT_DIR} ${CMAKE_CURRENT_BINARY_DIR}/mbedtls)
    target_compile_options(picoaadesk PRIVATE -Wall -Wextra -O2)
    target_compile_definitions(picoaadesk PRIVATE AAP_MESSAGE_MAX=8192 AA_TLS_OUT_BUF=4096 MBEDTLS_SSL_OUT_CONTENT_LEN=4096
        AA_MAX_UNACKED=${AA_MAX_UNACKED} VOLUME_PROGRAM_ROOM=512
        "BRIDGE_RAM=__attribute__((section(\".time_critical.bridge\")))"
        CYW43_LWIP=1 PICOAA_DESK=1 PICO_STDIO_USB_STDOUT_TIMEOUT_US=1000)
    target_link_libraries(picoaadesk pico_stdlib pico_multicore pico_flash pico_rand hardware_pio hardware_dma hardware_vreg
        pico_mbedtls pico_cyw43_arch_lwip_poll pico_btstack_classic pico_btstack_cyw43)
    pico_enable_stdio_usb(picoaadesk 1)
    pico_enable_stdio_uart(picoaadesk 1)
    pico_add_extra_outputs(picoaadesk)
endif()
