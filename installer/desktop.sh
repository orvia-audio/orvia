#!/usr/bin/env bash
# Build a native macOS disk image or Ubuntu package from the workspace root.
set -euo pipefail
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p dist target/release
version=$(target/orvia-tools version --notices "$work/THIRD-PARTY-NOTICES.txt")
export BLOOD_CPU=generic

case "$(uname -s)-$(uname -m)" in
    Darwin-arm64|Darwin-x86_64)
        arch=${1:-$(uname -m)}
        if [[ $# -gt 3 || ($# -ge 2 && ${2:-} != --from-ir) || ($# -eq 3 && ${3:-} != --with-test-fallback) ]]; then
            echo "Usage: $0 [arm64|x86_64] [--from-ir [--with-test-fallback]]" >&2
            exit 1
        fi
        case "$arch" in
            arm64) host=aarch64 ;;
            x86_64) host=x86_64 ;;
            *) echo "Unsupported Mac target: $arch" >&2; exit 1 ;;
        esac
        if [[ ${2:-} == --from-ir ]]; then
            target/orvia-tools compile "$arch" "${@:2}"
        else
            target/orvia-tools prepare
            target/orvia-tools compile "$arch"
        fi
        app="$work/image/Orvia.app"
        mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources" "$work/Orvia.iconset"
        install -m755 "target/release/$arch/orvia" "target/release/$arch/orvia-engine" "$app/Contents/MacOS/"
        cp installer/macos/Info.plist "$app/Contents/"
        plutil -replace CFBundleShortVersionString -string "${version%%-*}" "$app/Contents/Info.plist"
        target/orvia-tools icon "$work/orvia-1024.png"
        for size in 16 32 128 256 512; do
            for scale in 1 2; do
                suffix=""; if [[ $scale == 2 ]]; then suffix="@2x"; fi
                pixels=$((size * scale))
                sips -z "$pixels" "$pixels" "$work/orvia-1024.png" --out "$work/Orvia.iconset/icon_${size}x${size}$suffix.png" >/dev/null
            done
        done
        iconutil -c icns "$work/Orvia.iconset" -o "$app/Contents/Resources/Orvia.icns"
        cp "$work/THIRD-PARTY-NOTICES.txt" "$app/Contents/Resources/"
        codesign --force --sign - "$app/Contents/MacOS/orvia-engine"
        codesign --force --sign - "$app"
        codesign --verify --deep --strict "$app"
        ln -s /Applications "$work/image/Applications"
        hdiutil create -quiet -ov -format UDZO -srcfolder "$work/image" -volname Orvia "dist/Orvia-$version-macos-${host}.dmg"
        ;;
    Linux-x86_64)
        target/orvia-tools prepare --wgpu
        source installer/linux/environment.sh
        target/orvia-tools compile linux
        blood --frozen build engine.main --opt 3 -o target/release/orvia-engine
        root="$work/package"
        install -Dm755 target/release/orvia "$root/usr/bin/orvia"
        install -Dm755 target/release/orvia-engine "$root/usr/bin/orvia-engine"
        if readelf -d "$root/usr/bin/orvia" | grep -F libwgpu_native.so; then
            echo "Unexpected dependency on a system WebGPU installation" >&2
            exit 1
        fi
        install -Dm644 assets/orvia.svg "$root/usr/share/icons/hicolor/scalable/apps/orvia.svg"
        install -Dm644 installer/linux/orvia.desktop "$root/usr/share/applications/orvia.desktop"
        install -Dm644 installer/linux/60-orvia.conf "$root/usr/share/pipewire/pipewire-pulse.conf.d/60-orvia.conf"
        install -Dm644 "$work/THIRD-PARTY-NOTICES.txt" "$root/usr/share/doc/orvia/copyright"
        mkdir -p "$root/DEBIAN" "$work/debian"
        cat > "$work/debian/control" <<EOF
Source: orvia
Maintainer: Orvia contributors <sya-ri@users.noreply.github.com>

Package: orvia
Architecture: amd64
Description: Microphone mixer for games and recording
EOF
        libs=$(cd "$work" && dpkg-shlibdeps -O -e"$root/usr/bin/orvia" -e"$root/usr/bin/orvia-engine")
        cat > "$root/DEBIAN/control" <<EOF
Package: orvia
Version: ${version/-/\~}
Architecture: amd64
Maintainer: Orvia contributors <sya-ri@users.noreply.github.com>
Depends: ${libs#shlibs:Depends=}, pipewire-pulse, wireplumber, libvulkan1
Description: Microphone mixer for games and recording
EOF
        dpkg-deb --root-owner-group --build "$root" "dist/Orvia-$version-linux-amd64.deb"
        ;;
    *) echo "Unsupported packaging target: $(uname -sm)" >&2; exit 1 ;;
esac
