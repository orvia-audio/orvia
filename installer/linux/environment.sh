# Source from the workspace root after target/orvia-tools prepare --wgpu.
# Blood restricts includes in external packages to system header directories.
# Use the archive for both native test processes and the installed desktop.
for header in webgpu.h wgpu.h; do
    cmp "target/wgpu/include/webgpu/$header" "/usr/local/include/webgpu/$header" || {
        echo "Install the staged webgpu headers in /usr/local/include/webgpu first." >&2
        return 1
    }
done
test -f target/wgpu/static/lib/libwgpu_native.a || return 1
export LIBRARY_PATH="$PWD/target/wgpu/static/lib${LIBRARY_PATH:+:$LIBRARY_PATH}"
export BLOOD_CC=${BLOOD_CC:-clang-20}
