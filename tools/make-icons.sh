#!/bin/sh
#
# The program's icon, in every size and format something asks for it in.
#
#   tools/make-icons.sh          the usual way in is `make icons`
#
# To change the icon: put the artwork at assets/icon/benctagger.png (square,
# transparent, 512 pixels or more) or assets/icon/benctagger.svg, run this,
# look at what came out, and commit it. The PNG wins when both are there.
#
# The output is committed so that a build needs neither librsvg nor
# ImageMagick.

set -eu
cd "$(dirname "$0")/.."
OUT=assets/icon
command -v magick >/dev/null || { echo "need ImageMagick" >&2; exit 1; }
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

if [ -f "$OUT/benctagger.png" ]; then
    magick "$OUT/benctagger.png" -trim +repage -resize 984x984 \
        -background none -gravity center -extent 1024x1024 "$TMP/big.png"
else
    command -v rsvg-convert >/dev/null || { echo "need rsvg-convert (librsvg)" >&2; exit 1; }
    rsvg-convert -w 1024 -h 1024 "$OUT/benctagger.svg" -o "$TMP/big.png"
fi

for s in 16 24 32 48 64 128 256 512; do
    magick "$TMP/big.png" -filter Lanczos -resize "${s}x${s}" -strip \
        -define png:color-type=6 "$OUT/icon-$s.png"
done
set --
for s in 16 24 32 48 64 128 256; do set -- "$@" "$OUT/icon-$s.png"; done
magick "$@" "$OUT/benctagger.ico"
tools/check-icons.sh
