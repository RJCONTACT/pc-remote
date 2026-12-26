#!/bin/bash
# Builds dist/PC-Remote-Mac.dmg on a Mac with Xcode's command line tools. Works on Apple silicon and Intel, macOS 13 or later.
set -e
cd "$(dirname "$0")"; B=../build/mac; A="$B/dmg/PC Remote.app"; rm -rf $B; mkdir -p "$A/Contents/MacOS" "$A/Contents/Resources" $B/icon.iconset ../dist
for arch in arm64 x86_64; do swiftc -O -swift-version 5 -parse-as-library -target $arch-apple-macos13.0 PCRemote.swift -o $B/$arch & p="$p $!"; done
for x in $p; do wait $x; done
lipo -create $B/arm64 $B/x86_64 -output "$A/Contents/MacOS/PC Remote"
for s in 16 32 128 256 512; do
  sips -z $s $s icon.png --out $B/icon.iconset/icon_${s}x$s.png >/dev/null
  sips -z $((s*2)) $((s*2)) icon.png --out $B/icon.iconset/icon_${s}x$s@2x.png >/dev/null
done
iconutil -c icns $B/icon.iconset -o "$A/Contents/Resources/icon.icns"
cp Info.plist "$A/Contents/"
codesign --force --sign - "$A"        # no paid Apple certificate, so macOS asks before the first opening (see README)
codesign --verify --strict "$A"
ln -s /Applications $B/dmg/Applications
hdiutil create -quiet -ov -volname "PC Remote" -srcfolder $B/dmg -format UDZO ../dist/PC-Remote-Mac.dmg
ls -l ../dist
