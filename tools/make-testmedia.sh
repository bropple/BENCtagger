#!/bin/sh
#
# The files `make test` works on: three seconds of tone in everything the
# ffmpeg command here can write, and one picture in every format.
#
# Anything that cannot be made on this machine is skipped, and the tests skip
# it in turn and say so.

set -eu
cd "$(dirname "$0")/.."
rm -rf media
mkdir -p media
FF="ffmpeg -y -v error"

tone() { # file, encoder arguments...
    out=media/$1; shift
    $FF -f lavfi -i "sine=frequency=440:duration=3:sample_rate=44100" -ac 2 "$@" "$out" \
        2>/dev/null || { rm -f "$out"; echo "  skipped $out"; }
}
tone t.mp3   -c:a libmp3lame -id3v2_version 0
tone v24.mp3 -c:a libmp3lame -id3v2_version 4 -metadata title=Old -metadata TLAN=eng
tone v1.mp3  -c:a libmp3lame -id3v2_version 3 -write_id3v1 1 -metadata title=Old
tone t.m4a   -c:a aac
tone alac.m4a -c:a alac
tone t.aac   -c:a aac
tone t.flac  -c:a flac
tone hi.flac -c:a flac -ar 96000 -sample_fmt s32
tone t.ogg   -c:a libvorbis
tone t.opus  -c:a libopus
tone t.wav   -c:a pcm_s16le
tone t.aiff  -c:a pcm_s16be
tone t.wv    -c:a wavpack
tone t.wma   -c:a wmav2
tone t.mka   -c:a flac -metadata title=Old
tone t.au    -c:a pcm_s16be
tone t.ac3   -c:a ac3
tone mono.wav -ac 1 -ar 22050 -c:a pcm_s16le
tone six.wav -ac 6 -c:a pcm_s16le
$FF -f lavfi -i "testsrc2=s=320x240:d=3" -f lavfi -i "sine=d=3" -c:v mpeg4 -c:a aac media/video.mp4 || true

# ImageMagick 7, or 6 under its old name - which on Windows is a disk tool.
IM=
if command -v magick >/dev/null; then IM=magick
elif convert -version 2>/dev/null | grep -qi imagemagick; then IM=convert; fi

# Red top left, green top right, blue bottom left, white bottom right: enough
# to tell every way of turning a picture from every other.
if [ -n "$IM" ]; then
    m() { $IM "$@" 2>/dev/null || { eval "last=\${$#}"; rm -f "$last"; echo "  skipped $last"; }; }
    $IM -size 200x150 xc:red xc:lime +append media/top.png
    $IM -size 200x150 xc:blue xc:white +append media/bottom.png
    $IM media/top.png media/bottom.png -append -depth 8 PNG24:media/quad.png
    rm media/top.png media/bottom.png
    for e in jpg webp gif bmp tiff avif heic jxl tga jp2; do m media/quad.png -quality 95 "media/quad.$e"; done
    # Each EXIF orientation's pixels, turned so that obeying it gives the quad.
    # The test writes the orientation in.
    i=1
    for how in "-strip" "-flop" "-rotate 180" "-flip" "-transpose" "-rotate 270" "-transverse" "-rotate 90"; do
        # shellcheck disable=SC2086
        m media/quad.png $how +repage -quality 95 "media/turned$i.jpg"
        i=$((i + 1))
    done
    m media/quad.png -colorspace CMYK -quality 95 media/cmyk.jpg
    m media/quad.png -resize 3600x2700! -quality 95 media/big.heic
    m media/quad.png -resize 4000x3000! -quality 90 media/big.jpg
    m -size 300x300 xc:none -fill red -draw "circle 150,150 150,20" media/alpha.webp
fi
# What a phone writes: a grid of tiles that overhang the picture, and in the
# second one a rotation as well.
if [ -n "$IM" ] && command -v heif-enc >/dev/null; then
    $IM media/quad.png -resize 1600x1200! media/tmp.png
    heif-enc --cut-tiles 512 -q 90 media/tmp.png -o media/tiles.heic >/dev/null 2>&1 || rm -f media/tiles.heic
    $IM media/tmp.png -rotate 270 +repage media/tmp.png
    heif-enc --cut-tiles 512 -q 90 --rotate-cw 90 media/tmp.png -o media/tilesrot.heic >/dev/null 2>&1 || rm -f media/tilesrot.heic
    rm -f media/tmp.png
fi
cp assets/brand/benco-roster-star.svg media/star.svg
ls media | tr '\n' ' '; echo
