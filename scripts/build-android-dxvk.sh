#!/usr/bin/env bash
# Build the native Android arm64 D3D9 runtime against the engine SDL ABI.
set -euo pipefail

if (( $# != 3 )); then
    printf 'Usage: %s DXVK_SOURCE BUILD_DIR OUTPUT_DIR\n' "$0" >&2
    exit 2
fi

engine_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
source_dir=$(realpath "$1")
build_dir=$(realpath -m "$2")
output_dir=$(realpath -m "$3")
: "${ANDROID_NDK_HOME:?Set ANDROID_NDK_HOME to Android NDK r27b}"
case "$(uname -m)" in
    x86_64) ndk_host=linux-x86_64 ;;
    aarch64|arm64) ndk_host=linux-aarch64 ;;
    *) printf 'Unsupported Android build host\n' >&2; exit 2 ;;
esac
ndk_bin="$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/$ndk_host/bin"
compiler="$ndk_bin/aarch64-linux-android29"
test -x "$compiler-clang++"
command -v glslangValidator >/dev/null

# Start from the pinned fork checkout and require both device fixes. The reverse
# check also lets a developer repeat the build in the same source checkout.
for patch in reuse-partial-clear-framebuffers limit-adreno-partial-clear-submissions; do
    patch_file="$engine_root/tools/dxvk/$patch.patch"
    if ! git -C "$source_dir" apply --reverse --check "$patch_file" 2>/dev/null; then
        git -C "$source_dir" apply --check "$patch_file"
        git -C "$source_dir" apply "$patch_file"
    fi
    git -C "$source_dir" apply --reverse --check "$patch_file"
done

mkdir -p "$build_dir/sdl2" "$output_dir"
sdl="$build_dir/sdl2/libSDL2.so"
install -m 0644 "$engine_root/lib/android/aarch64/libSDL2.so" "$sdl"
# Meson finds SDL by absolute file path. Without an SONAME the NDK linker
# would copy that temporary path into DXVK's DT_NEEDED entry.
if ! "$ndk_bin/llvm-readelf" -d "$sdl" | grep -F '(SONAME)' | grep -Fq '[libSDL2.so]'; then
    patchelf --set-soname libSDL2.so "$sdl"
fi

cat > "$build_dir/android-arm64.ini" <<CROSS
[binaries]
c = '$compiler-clang'
cpp = '$compiler-clang++'
ar = '$ndk_bin/llvm-ar'
strip = '$ndk_bin/llvm-strip'
ranlib = '$ndk_bin/llvm-ranlib'

[built-in options]
c_link_args = ['-static-libstdc++', '-Wl,--no-undefined', '-Wl,-z,max-page-size=16384']
cpp_link_args = ['-static-libstdc++', '-Wl,--no-undefined', '-Wl,-z,max-page-size=16384']

[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'armv8-a'
endian = 'little'
CROSS

meson setup "$build_dir/meson" "$source_dir" \
    --cross-file "$build_dir/android-arm64.ini" \
    --buildtype=release \
    -Ddxvk_native_force=true -Ddxvk_native_wsi=sdl2 \
    -Denable_dxgi=false -Denable_d3d10=false -Denable_d3d11=false -Denable_d3d9=true \
    -Ddxvk_android_sdl2_include_dir="$engine_root/thirdparty/SDL-src/include" \
    -Ddxvk_android_sdl2_lib_dir="$build_dir/sdl2"
ninja -C "$build_dir/meson" src/d3d9/libdxvk_d3d9.so

install -m 0644 "$build_dir/meson/src/d3d9/libdxvk_d3d9.so" "$sdl" "$output_dir"
dxvk="$output_dir/libdxvk_d3d9.so"
"$ndk_bin/llvm-strip" --strip-unneeded "$dxvk"
patchelf --remove-rpath "$dxvk"
