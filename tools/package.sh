#!/bin/sh
#
# Wrap a built binary into the archive a release publishes.
#
#   tools/package.sh PLATFORM [VERSION]
#   tools/package.sh linux-x86_64 v0.1.0
#
# Windows gets a zip. Everything else gets a tar, because a zip as GitHub
# writes it drops the executable bit.

set -eu
cd "$(dirname "$0")/.."
PLATFORM=${1:?usage: tools/package.sh PLATFORM [VERSION]}
VERSION=${2:-$(git describe --tags --always 2>/dev/null || echo dev)}
BIN=benctagger
case "$PLATFORM" in *windows*) BIN=benctagger.exe ;; esac
[ -f "$BIN" ] || { echo "no $BIN - run make first" >&2; exit 1; }

D="benctagger-$VERSION-$PLATFORM"
rm -rf "$D"
mkdir -p "$D" dist
cp "$BIN" README.md ARCHITECTURE.md LICENSE NOTICE "$D"/
if [ -z "${NOSTRIP:-}" ]; then
    case "$PLATFORM" in *macos*) strip -x "$D/$BIN" ;; *) strip "$D/$BIN" ;; esac
fi
[ -f vendor/deps/CONFIGURE ] && cp vendor/deps/CONFIGURE "$D/ffmpeg-configure.txt"
tools/binary-licence.sh "$PLATFORM" "$VERSION" "$D/BINARY-LICENCE.txt"
case "$PLATFORM" in
    *windows*) zip -qr "dist/$D.zip" "$D" ;;
    *)         tar czf "dist/$D.tar.gz" "$D" ;;
esac
rm -rf "$D"
ls -l dist/
