#!/bin/sh
#
# Build static ffmpeg and TagLib into vendor/deps, so `make` produces a binary
# that needs nothing installed to run.
#
#   tools/build-deps.sh
#   tools/build-deps.sh --jobs 4
#   tools/build-deps.sh --no-asm      no nasm on this machine; slower decoding
#
# Needs git, a C and C++ compiler, make, cmake, ninja, meson (or python3, to
# fetch it), pkg-config, perl, tar and curl. Nothing it downloads leaves
# vendor/, which is gitignored.
#
# What is in it, and why each one is there:
#
#   TagLib      reads and writes the tags
#   ffmpeg      decodes everything, and encodes AAC, FLAC and WAV by itself
#   LAME        MP3, which ffmpeg cannot write alone
#   opus        Opus, likewise
#   ogg/vorbis  Ogg Vorbis. ffmpeg has its own encoder and it is not good
#   dav1d       AVIF pictures. ffmpeg's own AV1 decoder needs a graphics card
#
# No GPL component is enabled, so unlike BENCsnip's release build this one
# stays under the LGPL's terms: ffmpeg and LAME are LGPL, TagLib is LGPL or
# MPL at your choice, and the rest are BSD. See NOTICE.

set -eu

ASM=1
JOBS=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)
FFMPEG_VERSION=${FFMPEG_VERSION:-n8.1.4}
TAGLIB_VERSION=${TAGLIB_VERSION:-v2.3.2}
DAV1D_VERSION=${DAV1D_VERSION:-1.5.1}
OPUS_VERSION=${OPUS_VERSION:-1.6.1}
OGG_VERSION=${OGG_VERSION:-1.3.6}
VORBIS_VERSION=${VORBIS_VERSION:-1.3.7}
LAME_VERSION=${LAME_VERSION:-3.100}

while [ $# -gt 0 ]; do
    case "$1" in
        --no-asm) ASM=0 ;;
        --jobs) JOBS=$2; shift ;;
        --jobs=*) JOBS=${1#--jobs=} ;;
        -h|--help) sed -n '2,28p' "$0"; exit 0 ;;
        *) echo "unknown option $1" >&2; exit 2 ;;
    esac
    shift
done

cd "$(dirname "$0")/.."
ROOT=$(pwd)
PREFIX=${DEPS_PREFIX:-$ROOT/vendor/deps}
SRC=${DEPS_SRC:-$ROOT/vendor/src}

# Every configure script here assumes paths without whitespace and fails in
# ways that look like something else entirely.
case "$PREFIX$SRC" in
    *[[:space:]]*)
        echo "The path contains a space: $ROOT" >&2
        echo "Set DEPS_PREFIX and DEPS_SRC to somewhere without one, then" >&2
        echo "build with  make DEPS=\$DEPS_PREFIX" >&2
        exit 1 ;;
esac

for tool in git make cmake pkg-config perl tar curl; do
    command -v "$tool" >/dev/null || { echo "need $tool" >&2; exit 1; }
done
if [ "$ASM" = 1 ] && [ "$(uname -m)" = x86_64 ] && ! command -v nasm >/dev/null; then
    echo "need nasm, or pass --no-asm" >&2
    exit 1
fi

mkdir -p "$SRC" "$PREFIX"
export PKG_CONFIG_PATH="$PREFIX/lib/pkgconfig"

# LAME is from 2017 and does not compile as C23, which recent compilers
# default to.
OLDC="-O2 -std=gnu17 -fPIC"
case "$(uname -s)" in MINGW*|MSYS*) OLDC="-O2 -std=gnu17" ;; esac

fetch() { # url directory
    [ -d "$SRC/$2" ] && return 0
    curl -fsSL "$1" -o "$SRC/$2.tar.gz"
    tar xzf "$SRC/$2.tar.gz" -C "$SRC"
    rm -f "$SRC/$2.tar.gz"
}

# --- opus -------------------------------------------------------------
fetch "https://downloads.xiph.org/releases/opus/opus-$OPUS_VERSION.tar.gz" "opus-$OPUS_VERSION"
(
    cd "$SRC/opus-$OPUS_VERSION"
    ./configure --prefix="$PREFIX" --libdir="$PREFIX/lib" --enable-static --disable-shared \
        --with-pic --disable-doc --disable-extra-programs
    make -j"$JOBS"
    make install
)

# --- ogg, vorbis ------------------------------------------------------
fetch "https://downloads.xiph.org/releases/ogg/libogg-$OGG_VERSION.tar.gz" "libogg-$OGG_VERSION"
(
    cd "$SRC/libogg-$OGG_VERSION"
    ./configure --prefix="$PREFIX" --libdir="$PREFIX/lib" --enable-static --disable-shared --with-pic
    make -j"$JOBS"
    make install
)
fetch "https://downloads.xiph.org/releases/vorbis/libvorbis-$VORBIS_VERSION.tar.gz" "libvorbis-$VORBIS_VERSION"
(
    cd "$SRC/libvorbis-$VORBIS_VERSION"
    # A PowerPC flag that current Apple compilers refuse outright.
    sed 's/-force_cpusubtype_ALL//g' configure > configure.new
    cat configure.new > configure
    rm -f configure.new
    ./configure --prefix="$PREFIX" --libdir="$PREFIX/lib" --enable-static --disable-shared \
        --with-pic --disable-oggtest --disable-examples --disable-docs --with-ogg="$PREFIX"
    make -j"$JOBS"
    make install
)

# --- lame -------------------------------------------------------------
fetch "https://downloads.sourceforge.net/project/lame/lame/$LAME_VERSION/lame-$LAME_VERSION.tar.gz" \
      "lame-$LAME_VERSION"
(
    cd "$SRC/lame-$LAME_VERSION"
    # Its own idea of what machines exist predates ARM Macs.
    cp "$SRC/opus-$OPUS_VERSION/config.guess" "$SRC/opus-$OPUS_VERSION/config.sub" .
    CFLAGS="$OLDC" ./configure --prefix="$PREFIX" --libdir="$PREFIX/lib" \
        --enable-static --disable-shared --disable-frontend --disable-decoder \
        --disable-gtktest
    make -j"$JOBS"
    make install
)

# --- dav1d ------------------------------------------------------------
if [ ! -d "$SRC/dav1d" ]; then
    git clone --depth 1 --branch "$DAV1D_VERSION" \
        https://code.videolan.org/videolan/dav1d.git "$SRC/dav1d"
fi
if ! command -v meson >/dev/null || ! command -v ninja >/dev/null; then
    python3 -m venv "$SRC/meson-venv"
    "$SRC/meson-venv/bin/pip" install -q meson ninja
    PATH="$SRC/meson-venv/bin:$PATH"
fi
(
    cd "$SRC/dav1d"
    rm -rf build
    asm=true; [ "$ASM" = 1 ] || asm=false
    meson setup build --prefix="$PREFIX" --libdir=lib --buildtype=release \
        --default-library=static -Denable_asm=$asm -Denable_tools=false -Denable_tests=false
    ninja -C build install
)

# --- TagLib -----------------------------------------------------------
if [ ! -d "$SRC/taglib" ]; then
    git clone --depth 1 --recurse-submodules --shallow-submodules \
        --branch "$TAGLIB_VERSION" https://github.com/taglib/taglib.git "$SRC/taglib"
fi
gen=
case "$(uname -s)" in MINGW*|MSYS*) gen="-G Ninja" ;; esac
# zlib off: it is only for compressed ID3 frames, which nothing writes, and
# with it on the library's users have to know to link zlib too.
# shellcheck disable=SC2086
cmake $gen -S "$SRC/taglib" -B "$SRC/taglib/build" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$PREFIX" -DCMAKE_INSTALL_LIBDIR=lib \
    -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTING=OFF -DBUILD_BINDINGS=OFF -DWITH_ZLIB=OFF \
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON
cmake --build "$SRC/taglib/build" -j"$JOBS"
cmake --install "$SRC/taglib/build"

# --- ffmpeg -----------------------------------------------------------
#
# Every demuxer, decoder and parser stays: they decide what a file *is*. The
# encoders are named one by one, because this program writes six kinds of
# sound and two kinds of picture. The autodetected extras are off by hand -
# configure finds them on the build machine, links them, and the
# "self-contained" binary then refuses to start without libva.so.2.
#
# 8.0 or later: before that, the rotation of a HEIC made of tiles - a phone
# photograph - is dropped, and the cover comes out on its side.
if [ ! -d "$SRC/ffmpeg-$FFMPEG_VERSION" ]; then
    git clone --depth 1 --branch "$FFMPEG_VERSION" \
        https://github.com/FFmpeg/FFmpeg.git "$SRC/ffmpeg-$FFMPEG_VERSION"
fi
set -- --prefix="$PREFIX" \
    --disable-shared --enable-static --enable-pic \
    --disable-programs --disable-doc \
    --disable-avdevice --disable-avfilter \
    --disable-network --disable-debug --disable-autodetect --enable-zlib \
    --disable-encoders --disable-muxers --disable-hwaccels \
    --enable-libmp3lame --enable-libopus --enable-libvorbis --enable-libdav1d \
    --disable-decoder=libopus,libvorbis \
    --enable-encoder=libmp3lame,libopus,libvorbis,aac,flac,pcm_s16le,pcm_s24le,mjpeg,png \
    --enable-muxer=mp3,ipod,flac,wav,ogg,opus \
    --extra-cflags="-I$PREFIX/include" --extra-ldflags="-L$PREFIX/lib" \
    --pkg-config-flags=--static
if [ "$ASM" = 0 ]; then set -- "$@" --disable-x86asm; fi
(
    cd "$SRC/ffmpeg-$FFMPEG_VERSION"
    ./configure "$@"
    make -j"$JOBS"
    make install
)

{
    echo "# Written by tools/build-deps.sh"
    echo "# ffmpeg $FFMPEG_VERSION (LGPL: no GPL component enabled)"
    echo "# taglib $TAGLIB_VERSION (LGPL or MPL)"
    echo "# lame $LAME_VERSION (LGPL)"
    echo "# opus $OPUS_VERSION, ogg $OGG_VERSION, vorbis $VORBIS_VERSION, dav1d $DAV1D_VERSION (BSD)"
    printf 'configure'
    for arg in "$@"; do printf ' %s' "$arg"; done
    echo
} > "$PREFIX/CONFIGURE"

echo
echo "built into $PREFIX"
echo "now:  make clean && make && make info"
