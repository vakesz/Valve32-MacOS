#!/bin/bash
# Draw assets/branding/AppIcon.icns from AppIcon.svg. Run it after changing the drawing.
set -e
cd "$(dirname "$0")/../assets/branding"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/AppIcon.iconset"
for size in 16 32 128 256 512; do
	sips -s format png -z $size $size AppIcon.svg --out "$work/AppIcon.iconset/icon_${size}x$size.png" > /dev/null
	sips -s format png -z $((size * 2)) $((size * 2)) AppIcon.svg --out "$work/AppIcon.iconset/icon_${size}x$size@2x.png" > /dev/null
done
iconutil -c icns "$work/AppIcon.iconset" -o AppIcon.icns
