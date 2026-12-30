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
if [[ ${3:-} == --rosetta ]]; then
    # Translate only the Intel executables. Keep the reference probe native.
    test "$(uname -m)" = arm64
    test "$(/usr/bin/arch -x86_64 /usr/sbin/sysctl -n sysctl.proc_translated)" = 1
fi
for file in "$app/Contents/MacOS/"*; do
    if [[ ${3:-} == --rosetta ]]; then
        test "$(lipo -archs "$file")" = x86_64
    else
        lipo "$file" -verify_arch "$(uname -m)"
    fi
    otool -l "$file" | grep -E 'minos 13\.0$'
done
tools=target/orvia-tools
if [[ ${2:-} == --route ]]; then
    # Restore the executable bit lost in the probe artifact.
    tools="$work/orvia-tools"
    install -m755 target/mac-probes/orvia-tools "$tools"
fi
"$tools" launch "$app/Contents/MacOS/orvia"
if [[ ${2:-} == --route ]]; then
    "$tools" test-route "$app/Contents/MacOS/orvia-engine"
fi
