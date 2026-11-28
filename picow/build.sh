#!/bin/sh
# The RP2350B-Plus-W's firmware, into out/picow/:
#
#   picow/build.sh
#
# PICOPROBE.UF2, the desk probe (picow/probe.c); with AA_CERT=CERT.pem
# AA_KEY=KEY.pem (both outside the repository) also PICOAA.UF2, the
# bridge whole (picow/aabridge.c), and PICOAADESK.UF2, the same with its
# log on the USB-C port's serial too (the desk only, never in a slot).  Copy a UF2 onto the
# board's USB drive (hold BOOT while plugging it in: RP2350).  The SDK is
# the one sdbridge's build.sh checks out (work/pico-sdk), with its
# cyw43-driver, lwip and btstack submodules; SYS_KHZ=N as there (200 MHz).
set -e
here=$(cd "$(dirname "$0")" && pwd)
top=$here/..
work=$top/work
out=$top/out/picow
: "${PICO_SDK_PATH:=$work/pico-sdk}"
for m in cyw43-driver lwip btstack; do
    [ -n "$(ls -A "$PICO_SDK_PATH/lib/$m" 2>/dev/null)" ] ||
        git -C "$PICO_SDK_PATH" submodule update -q --init --depth 1 "lib/$m"
done
mkdir -p "$out"
# The bridge only with the head unit's certificate and key, from outside
# the repository; the header made of them (work/picow-cert/) and the UF2
# hold the key.
cert_cmake=-UAA_CERT_HEADER
if [ -n "$AA_CERT" ] || [ -n "$AA_KEY" ]; then
    [ -n "$AA_CERT" ] && [ -n "$AA_KEY" ] || { echo "AA_CERT and AA_KEY go together" >&2; exit 1; }
    mkdir -p "$work/picow-cert"
    python3 -I "$top/pem2c.py" "$AA_CERT" "$AA_KEY" "$work/picow-cert/hu_cert.h" >/dev/null
    cert_cmake=-DAA_CERT_HEADER=$work/picow-cert/hu_cert.h
fi
cmake -S "$here" -B "$work/build-picow" -DPICO_SDK_PATH="$PICO_SDK_PATH" -DCMAKE_BUILD_TYPE=Release \
    -DSYS_KHZ=${SYS_KHZ:-200000} -DAA_MAX_UNACKED=${AA_MAX_UNACKED:-1} $cert_cmake >/dev/null
cmake --build "$work/build-picow" -j8
cp "$work/build-picow/picoprobe.uf2" "$out/PICOPROBE.UF2"
cp "$work/build-picow/picoprobe.elf" "$out/picoprobe.elf"
commit=$(git -C "$here" rev-parse --short=7 HEAD)
[ -z "$(git -C "$here" status --porcelain --untracked-files=no)" ] || commit="$commit+"
# Every UF2 built, kept by its commit, and a line for it in
# out/picow/versions.txt (what is on a board is then known by its sha256).
keep() {
    cp "$1" "$out/$2-$commit.UF2"
    printf '%s  %s  %s-%s.UF2  %s\n' "$(date '+%Y-%m-%d %H:%M')" "$(shasum -a 256 "$1" | cut -c1-16)" "$2" "$commit" \
        "SYS_KHZ=${SYS_KHZ:-200000}" >> "$out/versions.txt"
}
keep "$work/build-picow/picoprobe.uf2" PICOPROBE
if [ -n "$AA_CERT" ]; then
    keep "$work/build-picow/picoaa.uf2" PICOAA
    keep "$work/build-picow/picoaadesk.uf2" PICOAADESK
    cp "$work/build-picow/picoaa.uf2" "$out/PICOAA.UF2"
    cp "$work/build-picow/picoaa.elf" "$out/picoaa.elf"
    cp "$work/build-picow/picoaadesk.uf2" "$out/PICOAADESK.UF2"
    arm-none-eabi-size "$work/build-picow/picoprobe.elf" "$work/build-picow/picoaa.elf" | sed "s|$work/build-picow/||"
else
    rm -f "$out/PICOAA.UF2" "$out/picoaa.elf" "$out/PICOAADESK.UF2"
    arm-none-eabi-size "$work/build-picow/picoprobe.elf" | sed "s|$work/build-picow/||"
fi
ls -l "$out"/*.UF2
