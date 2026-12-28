#!/usr/bin/env bash
# Mount the image read-only, run a copy and detach even if validation fails.
set -euo pipefail
work=$(mktemp -d)
volume="$work/volume"
mounted=0
cleanup() {
    if [[ $mounted == 1 ]]; then diskutil eject "$volume"; fi
    rm -rf "$work"
}
trap cleanup EXIT
hdiutil attach -quiet -readonly -nobrowse -mountpoint "$volume" "$1"
mounted=1
app="$work/Orvia.app"
ditto "$volume/Orvia.app" "$app"
diskutil eject "$volume"
mounted=0
codesign --verify --deep --strict "$app"
for file in "$app/Contents/MacOS/"*; do
    lipo "$file" -verify_arch "$(uname -m)"
    otool -l "$file" | grep -E 'minos 13\.0$'
done
python3 tests/launch.py "$app/Contents/MacOS/orvia"
if [[ ${2:-} == --route ]]; then
    python3 installer/macos/test-route.py "$app/Contents/MacOS/orvia-engine"
fi
