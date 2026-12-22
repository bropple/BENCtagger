#!/bin/sh
#
# Wrap the binary in a .app bundle.
#
# macOS is the one platform where the window icon cannot come from the program
# itself. Windows reads it from a resource compiled into the executable and X11
# takes it from _NET_WM_ICON, which the binary sets at startup - but GLFW's
# Cocoa backend ignores glfwSetWindowIcon entirely, because a bare Mach-O
# executable has no Finder or Dock identity to attach an icon to. The icon is a
# property of a bundle, so there has to be a bundle.
#
# Everything else the program needs is already inside the binary - the font,
# the licences, ffmpeg in a release build - which is what makes this a wrapper
# and not an install step: Contents/MacOS holds one file.
#
#   tools/macos-app.sh <binary> <output.app>
#
# Run on macOS, for codesign.

set -eu

BIN="$1"
APP="$2"
NAME="$(basename "$APP" .app)"

rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"

cp "$BIN" "$APP/Contents/MacOS/$NAME"
chmod +x "$APP/Contents/MacOS/$NAME"

# The artwork's own .icns, which has the margin macOS expects around an icon.
# The PNGs beside it are trimmed for Windows and Linux, where an icon fills its
# tile, and would come out too big in the Dock.
cp assets/icon/benctagger.icns "$APP/Contents/Resources/$NAME.icns"

# The paperwork goes inside the bundle. A .dmg is opened once and thrown away;
# what a person keeps is the .app they dragged out of it, and the licence that
# binary ships under has to still be attached to it then. The program shows the
# same texts in its own about window, which is what covers someone who never
# looks in here.
for f in README.md ARCHITECTURE.md LICENSE NOTICE; do
    [ -f "$f" ] && cp "$f" "$APP/Contents/Resources/"
done
[ -f vendor/deps/CONFIGURE ] && \
    cp vendor/deps/CONFIGURE "$APP/Contents/Resources/ffmpeg-configure.txt"
tools/binary-licence.sh "macos-$(uname -m)" "${TG_VERSION:-dev}" \
    "$APP/Contents/Resources/BINARY-LICENCE.txt" >/dev/null

cat > "$APP/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN"
  "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleName</key>              <string>$NAME</string>
    <key>CFBundleDisplayName</key>       <string>BENCtagger</string>
    <key>CFBundleExecutable</key>        <string>$NAME</string>
    <key>CFBundleIdentifier</key>        <string>net.ropple.benctagger</string>
    <key>CFBundleIconFile</key>          <string>$NAME</string>
    <key>CFBundlePackageType</key>       <string>APPL</string>
    <key>CFBundleShortVersionString</key><string>${TG_VERSION:-0.0.0}</string>
    <key>CFBundleVersion</key>           <string>${TG_VERSION:-0.0.0}</string>
    <key>LSMinimumSystemVersion</key>    <string>11.0</string>
    <!-- Without this the window is drawn at 1x and scaled up, which on a
         Retina display makes a bitmap font look exactly as bad as it sounds. -->
    <key>NSHighResolutionCapable</key>   <true/>
    <key>NSSupportsAutomaticGraphicsSwitching</key> <true/>
</dict>
</plist>
PLIST

# Ad-hoc sign the assembled bundle.
#
# This is not about trust - an ad-hoc signature identifies nobody - it is about
# the signature being *valid*. The linker ad-hoc signs the executable on its
# own, and that signature covers the executable alone. Once the same file sits
# inside a bundle, macOS validates it against the bundle: Info.plist,
# Resources, the lot. The standalone signature does not cover any of that, so
# validation fails, and Gatekeeper reports a bundle that is perfectly intact as
# "damaged and can't be opened" - with no option to open it anyway, because
# that offer is for software it distrusts, not for software it thinks is
# corrupt.
#
# Signing here, after everything is in place, makes the signature cover what it
# is checked against. Gatekeeper then says what is actually true: unidentified
# developer, open at your own risk.
if command -v codesign >/dev/null 2>&1; then
    codesign --force --sign - --timestamp=none "$APP"
    codesign --verify --deep --strict --verbose=2 "$APP"
    echo "signed (ad-hoc) and verified"
else
    echo "warning: codesign not found - the bundle will be reported as damaged" >&2
fi

echo "built $APP"
