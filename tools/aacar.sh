#!/bin/sh
# The 193's car viewer as AACAR.BIN for the card in slot 1, with its
# versions built in (aaviewer/main.c: on the screen at the start and on
# CAN, record 0xdc):
#
#     tools/aacar.sh NAME [FLAG...]
#     tools/aacar.sh nolog -DAA_KEYOFF_S=10 -DAA_LIGHT -DAA_CAMERA
#
# Kept as out/aa-car/AACAR-<commit>-NAME.bin, and a line for it (date,
# sha256, file, the viewer's and the kit's commits, the flags) in
# out/aa-car/AACAR-versions.txt: what is on a card is then known by its
# sha256 (shasum -a 256 /Volumes/<card>/AACAR.BIN).  The kit is
# RNSE_SDK (default ../rnse-sdk-car, the one with the car's lighting);
# the SH-4 GCC is the kit's tools/sh4-docker unless one is on the PATH.
set -e
[ $# -ge 1 ] || { echo "usage: tools/aacar.sh NAME [FLAG...]" >&2; exit 1; }
name=$1
shift
here=$(cd "$(dirname "$0")/.." && pwd)
: "${RNSE_SDK:=$here/../rnse-sdk-car}"
RNSE_SDK=$(cd "$RNSE_SDK" && pwd)
command -v sh4-linux-gnu-gcc >/dev/null 2>&1 || PATH=$RNSE_SDK/tools/sh4-docker:$PATH

# A commit as text ("890B3E6", "+" after changes not committed) and
# as a number.
version() {
    c=$(git -C "$1" rev-parse --short=7 HEAD)
    d=0
    # shellcheck disable=SC2086
    [ -z "$(git -C "$1" status --porcelain --untracked-files=no -- $2)" ] || d=1
    echo "$c $d"
}
flags="$*"
read -r commit dirty <<EOF
$(version "$here" "aaviewer third_party")
EOF
read -r kit kit_dirty <<EOF
$(version "$RNSE_SDK" .)
EOF
upper() { echo "$1" | tr '[:lower:]' '[:upper:]'; }
text=$(upper "$commit")
[ "$dirty" = 1 ] && text="$text+"
kit_text=$(upper "$kit")
[ "$kit_dirty" = 1 ] && kit_text="$kit_text+"
# The flags for the screen: without -D, joined by commas (no spaces: the
# kit's build splits EXTRA_CFLAGS at them).
flags_text=$(upper "$(echo "$flags" | sed 's/-D//g; s/AA_//g; s/ /,/g')")
[ -n "$flags_text" ] || flags_text=NONE

EXTRA_CFLAGS="$flags -DAA_VERSION=\"$text\" -DAA_KIT_VERSION=\"$kit_text\" -DAA_COMMIT=0x$commit -DAA_KIT_COMMIT=0x$kit \
-DAA_DIRTY=$dirty -DAA_KIT_DIRTY=$kit_dirty -DAA_FLAGS_TEXT=\"$flags_text\""
export EXTRA_CFLAGS
sh "$RNSE_SDK/build.sh" 193 "$here/aaviewer"

out=$here/out/aa-car
mkdir -p "$out"
file=AACAR-$(echo "$text" | tr '+' 'x' | tr '[:upper:]' '[:lower:]')-$name.bin
cp "$RNSE_SDK/out/aaviewer-193.bin" "$out/$file"
sha=$(shasum -a 256 "$out/$file" | cut -c1-16)
printf '%s  %s  %s  viewer %s  kit %s  %s\n' "$(date '+%Y-%m-%d %H:%M')" "$sha" "$file" "$text" "$kit_text" \
    "${flags:-no flags}" >> "$out/AACAR-versions.txt"
echo "$out/$file  sha256 $sha  (viewer $text, kit $kit_text, $flags_text)"
