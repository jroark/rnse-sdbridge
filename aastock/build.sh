#!/bin/sh
# Build aastock for the stock software of the 193 and pack it with the
# viewer:   ./build.sh [viewer.bin]
# out/aastock.bin is what `rnse staged <disc.iso> V575 out/aastock.bin
# <out.iso>` takes.  Needs sh4-linux-gnu-gcc (set CROSS for another;
# rnse-sdk's tools/sh4-docker has one in a container).  The viewer is
# ../aaviewer built for the 193 by rnse-sdk's build.sh (default
# $RNSE_SDK/out/aaviewer-193.bin); without one the program is packed
# with an empty one and MEDIA held does nothing but say so.
set -e
cd "$(dirname "$0")"
CROSS=${CROSS:-sh4-linux-gnu-}
LOAD=${LOAD:-0x80b06000}      # behind APFM of V575 0320: rnse's fw::staged_place
# In the address range the stock software has copy-back caching for
# (CCR 0x101 on a unit: P0, not P1), as its own application runs there:
# the decoder was far slower with every store going to memory.
RAM=${RAM:-0x0cb00000}        # above where the boot ROM's pool stands behind APFM's own claim at the second stage (0x0caf0fe8, read on a unit with 1050): main.c's claim checks
RAMSIZE=${RAMSIZE:-0x600000}  # taken from what becomes the stock OS's heap
viewer=${1:-${RNSE_SDK:-../../rnse-sdk}/out/aaviewer-193.bin}
mkdir -p out
# The stock software the program is for: a header of builds/ (STOCK,
# the OS module's version; find/find.py writes one for another build).
STOCK=${STOCK:-V5751050}
[ -f "builds/$STOCK.h" ] || { echo "no builds/$STOCK.h: aastock/find/find.py makes one from the build's OSM.BIN" >&2; exit 1; }
cflags="-g -mb -m4-nofpu -Os -ffreestanding -fno-builtin -fno-pic -fno-stack-protector -ffunction-sections -fdata-sections -Wall -Wextra -include $(pwd)/builds/$STOCK.h $EXTRA_CFLAGS"
if [ -n "$DIAG" ]; then
    # The diagnostic resident alone (diag.c): out/aadiag.bin.
    RAMSIZE=${DIAG_RAMSIZE:-0x10000}
    # Above where the pool stands behind APFM's own claim at the second
    # stage (0x0caf0fe8 in the emulator, 10AA and 1050), with room for a
    # unit's to stand a little higher: diag_stage2 checks.
    RAM=${DIAG_RAM:-0x8cb00000}
    ${CROSS}gcc $cflags -c -o out/diag_start.o diag_start.S
    ${CROSS}gcc $cflags -c -o out/diag.o diag.c
    ${CROSS}ld -EB --no-warn-rwx-segments --gc-sections -T diag.ld --defsym LOAD=$LOAD --defsym RAM=$RAM --defsym RAMSIZE=$RAMSIZE -o out/aadiag.elf out/diag_start.o out/diag.o
    ${CROSS}objcopy -O binary out/aadiag.elf out/aadiag.bin
    echo "out/aadiag.bin: $(wc -c < out/aadiag.bin | tr -d ' ') bytes"
    exit 0
fi
more=""
if [ -n "$BOX" ]; then
    # The black box (box.c): what happens, said on CAN.
    cflags="$cflags -DAA_BOX"
    ${CROSS}gcc $cflags -c -o out/box.o box.c
    more="out/box.o"
fi
if [ -n "$BESIDE" ]; then
    # Android Auto beside the stock software: the viewer itself as a
    # task, on shim.c and the kit's files that touch no hardware, taken
    # as the kit built them for the viewer (./build.sh 193 .../aaviewer
    # there first).
    sdk=$(cd "${RNSE_SDK:-../../rnse-sdk}" && pwd)
    objs=$sdk/out/objects-aaviewer-193
    here=$(pwd)
    cflags="$cflags -DAA_BESIDE"
    vflags="$cflags -I$sdk/include -I$here/../third_party/h264bsd -I$sdk/third_party/libc -DAA_STOCK"
    ${CROSS}gcc $vflags -Dmain=viewer_main -c -o out/viewer.o "$here/../aaviewer/main.c"
    ${CROSS}gcc $vflags -c -o out/shim.o shim.c
    # The kit's SD host code out of its hardware layer: built here
    # without inlining, so that what it calls of its own file (the
    # clock above all, which does not tick here) is called by name;
    # then its three routines under other names (shim.c calls them in
    # turns with the stock driver) and every other name of the file
    # weak, since shim.c has its own.
    ${CROSS}gcc $cflags -fno-inline -I$sdk/include -c -o out/kithw0.o "$sdk/src/hw193.c"
    ${CROSS}objcopy --redefine-sym sdhi_start=kit_sdhi_start --redefine-sym sdhi_read=kit_sdhi_read \
        --redefine-sym sdhi_read_multi=kit_sdhi_read_multi --weaken "$here/out/kithw0.o" "$here/out/kithw.o"
    ${CROSS}objcopy --globalize-symbol=kit_sdhi_start --globalize-symbol=kit_sdhi_read --globalize-symbol=kit_sdhi_read_multi "$here/out/kithw.o"
    # The kit's sound output under names of its own: shim.c lets it
    # run only while the phone's sound has the amplifier.
    ${CROSS}objcopy --redefine-sym pcm_start=kit_pcm_start --redefine-sym pcm_stop=kit_pcm_stop --redefine-sym pcm_stream=kit_pcm_stream \
        --redefine-sym pcm_stream_block=kit_pcm_stream_block --redefine-sym pcm_stream_ready=kit_pcm_stream_ready "$objs/pcm.o" "$here/out/kitpcm.o"
    more="$more out/kithw.o out/viewer.o out/shim.o $(ls "$objs"/h264bsd-*.o | tr '\n' ' ') $objs/common.o $objs/heap.o $objs/libgcc.o $objs/sd.o out/kitpcm.o --wrap=heap_init"
    RAMSIZE=${BESIDE_RAMSIZE:-0xa00000}   # the decoder's pictures and the two YCbCr buffers
    viewer=/nonexistent
fi
${CROSS}gcc $cflags -c -o out/start.o start.S
${CROSS}gcc $cflags -c -o out/main.o main.c
${CROSS}gcc $cflags -c -o out/beside.o beside.c
${CROSS}ld -EB --no-warn-rwx-segments --gc-sections -T link.ld --defsym LOAD=$LOAD --defsym RAM=$RAM --defsym RAMSIZE=$RAMSIZE -o out/aastock.elf out/start.o out/main.o out/beside.o $more
${CROSS}objcopy -O binary out/aastock.elf out/aastock.bin
# The viewer's image behind it: four bytes of length, big-endian, and the image.
n=0
[ -f "$viewer" ] && n=$(wc -c < "$viewer" | tr -d ' ')
printf "$(printf '\\%03o\\%03o\\%03o\\%03o' $((n >> 24 & 255)) $((n >> 16 & 255)) $((n >> 8 & 255)) $((n & 255)))" >> out/aastock.bin
[ -f "$viewer" ] && cat "$viewer" >> out/aastock.bin
echo "out/aastock.bin: $(wc -c < out/aastock.bin | tr -d ' ') bytes, the viewer $n of them"
