#!/bin/sh
#
# Write the BINARY-LICENCE.txt that travels with a built binary. Used by both
# tools/package.sh and tools/macos-app.sh, so there is one copy of the text.
#
#   tools/binary-licence.sh PLATFORM VERSION OUTFILE

set -eu
cat > "${3:?usage: tools/binary-licence.sh PLATFORM VERSION OUTFILE}" <<EOF
BENCtagger $2 - $1

BENCtagger's own source is under the MIT licence; LICENSE is that licence and
NOTICE lists everything else in here.

This binary contains FFmpeg and LAME, both under the LGPL, version 2.1 or later
and version 2 or later. No GPL component is enabled. Whoever redistributes it
must let its recipients relink it against their own copies of those: the source
is this repository at the version above, and tools/build-deps.sh followed by
make reproduces the link. ffmpeg-configure.txt, if it is here, has the exact
versions and configure line.

FFmpeg is copyright (c) 2000-2026 the FFmpeg developers.
LAME is copyright (c) 1999-2017 The LAME Project.
TagLib is copyright (c) 2002-2026 Scott Wheeler and contributors, used under
the Mozilla Public License 1.1.
Opus, libogg and libvorbis are copyright (c) Xiph.Org and contributors, BSD.
dav1d is copyright (c) 2018-2026 VideoLAN and dav1d authors, BSD 2-clause.
raylib is copyright (c) 2013-2026 Ramon Santamaria, under zlib/libpng.
Terminus (TTF) is bundled unmodified under the SIL Open Font License; the
licence text is in the program's about window.
EOF
