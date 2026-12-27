#!/bin/bash
# Put Valve32.app together from what `make app` has built, and sign it.
#   scripts/package-app.sh <where the app goes> <version>
set -euo pipefail
app=$1 version=$2
cd "$(dirname "$0")/.."
engine="$app/Contents/Helpers/Valve32 Engine.app"
hub=$(swift build --package-path src/hub -c release --arch arm64 --arch x86_64 --show-bin-path)

rm -rf "$app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources" "$engine/Contents/MacOS/guest" "$engine/Contents/Resources"

cp "$hub/Valve32Hub" "$app/Contents/MacOS/Valve32"
cp config/games.json assets/branding/AppIcon.icns LICENSE NOTICE "$app/Contents/Resources/"
cp third_party/README.md "$app/Contents/Resources/THIRD-PARTY.md"
cp third_party/LICENSE-Steamworks.NET.txt "$app/Contents/Resources/"
cp third_party/arm/LICENSE "$app/Contents/Resources/LICENSE-arm-optimized-routines.txt"

# The engine is an app of its own, so a game has its own icon in the Dock.
cp build/valve32-engine build/libvalve32present.dylib "$engine/Contents/MacOS/"
for library in libvalve32rt libvalve32cxx libvalve32cxx2 libvalve32ios selftest extest; do
	cp "src/guest/$library.dylib" "$engine/Contents/MacOS/guest/"
done
cp -R config/shaders "$engine/Contents/Resources/shaders"
cp assets/branding/AppIcon.icns "$engine/Contents/Resources/"

cp src/hub/Resources/Info.plist "$app/Contents/Info.plist"
cp src/engine/Resources/Info.plist "$engine/Contents/Info.plist"
for plist in "$app/Contents/Info.plist" "$engine/Contents/Info.plist"; do
	plutil -insert CFBundleShortVersionString -string "$version" "$plist"
	plutil -insert CFBundleVersion -string "$version" "$plist"
done

# From the inside out. Only an ad-hoc signature: notarizing needs a paid developer account.
sign() { codesign --force --sign - "$@" 2>&1 | grep -v 'replacing existing signature' >&2 || true; }
sign "$engine"/Contents/MacOS/guest/*.dylib "$engine/Contents/MacOS/libvalve32present.dylib"
sign "$engine"
sign "$app"
codesign --verify --deep --strict "$app"
echo "made $app"
