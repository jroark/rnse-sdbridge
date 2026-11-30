#!/bin/sh
# apfmwrite for the module APFM of a disc `rnse staged` wrote:
#     aastock/apfmwrite/build.sh DISC.iso [VARIANT]   (or APFM.BIN, the module)
# -> aastock/out/apfmwrite-193.bin, to push to a bench 193's SD loader.
# Needs RNSE (the emulator's command line, for `rnse extract`), RNSE_SDK
# (the kit) and an SH-4 GCC.  payload.h holds the module: stock
# software, never committed.
set -e
disc=${1:?a disc image written by rnse staged}
variant=${2:-V575}
here=$(cd "$(dirname "$0")" && pwd)
sdk=$(cd "${RNSE_SDK:-$here/../../../rnse-sdk}" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
case $disc in
    *.BIN|*.bin) module=$disc ;;        # the module itself, as rnse extract writes it
    *) "${RNSE:-rnse}" extract "$disc" "$tmp" >/dev/null; module=$tmp/$variant/APFM.BIN ;;
esac
python3 - "$module" "$here/payload.h" <<'PY'
import sys
d = open(sys.argv[1], 'rb').read()
d += b'\xff' * (-len(d) % 4)
with open(sys.argv[2], 'w') as f:
    f.write('/* The module APFM to write: stock software, never committed. */\n')
    f.write('static const unsigned char payload[%d] = {\n' % len(d))
    for i in range(0, len(d), 16):
        f.write(' ' + ''.join(' 0x%02x,' % b for b in d[i:i + 16]) + '\n')
    f.write('};\n')
PY
(cd "$sdk" && EXTRA_CFLAGS="-I$here" ./build.sh 193 "$here" >/dev/null)
mkdir -p "$here/../out"
cp "$sdk/out/apfmwrite-193.bin" "$here/../out/apfmwrite-193.bin"
echo "aastock/out/apfmwrite-193.bin: $(wc -c < "$here/../out/apfmwrite-193.bin" | tr -d ' ') bytes, for $(basename "$disc")"
