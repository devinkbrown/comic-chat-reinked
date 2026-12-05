#!/bin/sh
# Build the app icon from the remastered artwork: make-icns.sh source.png out.icns
set -eu
source=$1
output=$2
set_dir="${output%.icns}.iconset"
rm -rf "$set_dir"
mkdir -p "$set_dir"
for size in 16 32 128 256 512; do
    sips -z "$size" "$size" "$source" --out "$set_dir/icon_${size}x${size}.png" >/dev/null
    double=$((size * 2))
    sips -z "$double" "$double" "$source" --out "$set_dir/icon_${size}x${size}@2x.png" >/dev/null
done
iconutil -c icns "$set_dir" -o "$output"
rm -rf "$set_dir"
