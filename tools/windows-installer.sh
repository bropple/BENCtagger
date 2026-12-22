#!/bin/sh
#
# Compile the Windows installer from the zip tools/package.sh made.
#
#   tools/windows-installer.sh VERSION
#
# Needs makensis, which is happy to do this on Linux too.

set -eu
cd "$(dirname "$0")/.."
VERSION=${1:?usage: tools/windows-installer.sh VERSION}
ZIP="dist/benctagger-$VERSION-windows-x86_64.zip"
[ -f "$ZIP" ] || { echo "no $ZIP - run tools/package.sh first" >&2; exit 1; }

# makensis works from the script's folder, so everything it is told is
# absolute - and in Windows' own form when it is a Windows program.
native() {
    if command -v cygpath >/dev/null 2>&1; then cygpath -w "$PWD/$1"; else echo "$PWD/$1"; fi
}

STAGE=dist/stage
rm -rf "$STAGE"
mkdir -p "$STAGE"
unzip -qo "$ZIP" -d "$STAGE"

num() { sed -n "s/^#define TG_VERSION_$1 *\([0-9][0-9]*\).*/\1/p" src/core/tg_version.h; }

makensis -V2 -WX \
    "-DVERSION=$VERSION" \
    "-DVIVERSION=$(num MAJOR).$(num MINOR).$(num PATCH).0" \
    "-DSRCDIR=$(native "$STAGE/benctagger-$VERSION-windows-x86_64")" \
    "-DICONFILE=$(native "assets/icon/benctagger.ico")" \
    "-DARTDIR=$(native "assets/brand")" \
    "-DOUTFILE=$(native "dist/benctagger-$VERSION-windows-setup.exe")" \
    tools/windows-installer.nsi
rm -rf "$STAGE"
ls -l dist/
