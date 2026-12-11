#!/usr/bin/env bash
set -euo pipefail

usage() {
    cat <<'USAGE'
Usage: prepare_holi_android.sh --output DIR [--jobs N] [--archive-dir DIR]

Build the static Holi SDK for Android ARM64 (API 29).
Set ANDROID_NDK_HOME or ANDROID_NDK_ROOT to the NDK installation.
Default parallelism is the number of available CPUs, up to 12.
Specify --archive-dir to reuse and retain verified source archives.
USAGE
}

output=
jobs=$(nproc)
jobs=$((jobs > 12 ? 12 : jobs))
archives=
while (( $# > 0 )); do
    case "$1" in
        -h|--help) usage; exit 0 ;;
        --output|--jobs|--archive-dir)
            if (( $# < 2 )) || [[ -z $2 || $2 == --* ]]; then
                usage >&2
                exit 2
            fi
            case "$1" in
                --output) output=$2 ;;
                --jobs) jobs=$2 ;;
                --archive-dir) archives=$2 ;;
            esac
            shift 2 ;;
        *) usage >&2; exit 2 ;;
    esac
done
if [[ -z $output ]]; then
    usage >&2
    exit 2
fi
if [[ ! $jobs =~ ^([1-9]|1[012])$ ]]; then
    printf 'Choose a job count from 1 to 12.\n' >&2
    exit 2
fi

ndk=${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-}}
case "$(uname -s)/$(uname -m)" in
    Linux/aarch64) host=linux-aarch64 ;;
    Linux/x86_64) host=linux-x86_64 ;;
    *) printf 'Run this script on ARM64 or x86-64 Linux.\n' >&2; exit 2 ;;
esac
if [[ -z $ndk ]]; then
    printf 'Set ANDROID_NDK_HOME or ANDROID_NDK_ROOT to the NDK installation.\n' >&2
    exit 2
fi
ndk=$(realpath -- "$ndk")
toolchain="$ndk/toolchains/llvm/prebuilt/$host/bin"
api=29
if [[ ! -x $toolchain/aarch64-linux-android${api}-clang ]]; then
    printf 'Missing Android ARM64 compiler in %s\n' "$toolchain" >&2
    exit 2
fi

work=$(mktemp -d "${TMPDIR:-/tmp}/holi-android.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
archives=${archives:-"$work/archives"}
source="$work/sources"
prefix="$work/install"
sdk="$work/sdk"
logs="$work/logs"
mkdir -p -- "$archives" "$source" "$prefix" "$sdk/lib" "$sdk/licenses" "$logs"
archives=$(realpath -- "$archives")

fetch() {
    local filename=$1 digest=$2 url=$3 temporary
    if [[ ! -f $archives/$filename ]]; then
        temporary="$work/$filename"
        curl --proto '=https' --proto-redir '=https' --fail --silent --show-error --location \
            --retry 2 --output "$temporary" "$url"
        if ! printf '%s  %s\n' "$digest" "$temporary" | sha256sum --check --status; then
            printf 'SHA-256 mismatch for %s\n' "$filename" >&2
            return 1
        fi
        cp -- "$temporary" "$archives/$filename"
    fi
    if ! printf '%s  %s\n' "$digest" "$archives/$filename" | sha256sum --check --status; then
        printf 'SHA-256 mismatch for %s\n' "$archives/$filename" >&2
        return 1
    fi
    printf '%s  %s\n  %s\n' "$digest" "$filename" "$url" >>"$sdk/licenses/SOURCES.txt"
    tar -xf "$archives/$filename" -C "$source"
}

fetch ffmpeg-ffmpeg-n9.1.tar.gz 0ac7c9b9806b58eda00a528dcba316a2f33d291d949438900efa811d04b051bd \
    https://codeload.github.com/FFmpeg/FFmpeg/tar.gz/refs/tags/n9.1
fetch webmproject-libvpx-v1.16.0.tar.gz 7a479a3c66b9f5d5542a4c6a1b7d3768a983b1e5c14c60a9396edc9b649e015c \
    https://codeload.github.com/webmproject/libvpx/tar.gz/refs/tags/v1.16.0
fetch libogg-1.3.6.tar.xz 5c8253428e181840cd20d41f3ca16557a9cc04bad4a3d04cce84808677fa1061 \
    https://downloads.xiph.org/releases/ogg/libogg-1.3.6.tar.xz
fetch libtheora-1.2.0.tar.gz 279327339903b544c28a92aeada7d0dcfd0397b59c2f368cc698ac56f515906e \
    https://downloads.xiph.org/releases/theora/libtheora-1.2.0.tar.gz
fetch libvorbis-1.3.7.tar.xz b33cc4934322bcbf6efcbacf49e3ca01aadbea4114ec9589d1b1e9d20f72954b \
    https://downloads.xiph.org/releases/vorbis/libvorbis-1.3.7.tar.xz

export CC="$toolchain/aarch64-linux-android${api}-clang"
export CXX="$toolchain/aarch64-linux-android${api}-clang++"
export AR="$toolchain/llvm-ar" RANLIB="$toolchain/llvm-ranlib"
export NM="$toolchain/llvm-nm" STRIP="$toolchain/llvm-strip"
export CFLAGS="-O2 -fPIC -ffile-prefix-map=$work=."
export CXXFLAGS="$CFLAGS"
export CPPFLAGS="-I$prefix/include"
export LDFLAGS="-L$prefix/lib -Wl,-z,max-page-size=16384"
export PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig"
unset PKG_CONFIG_PATH

run_component() {
    local name=$1
    shift
    printf 'Building %s\n' "$name"
    if ("$@") >"$logs/$name.log" 2>&1; then
        return 0
    fi
    tail -n 70 "$logs/$name.log" >&2
    return 1
}

autotools() {
    local component=$1
    shift
    cd "$source/$component" || return 1
    ./configure --host=aarch64-linux-android --prefix="$prefix" \
        --disable-shared --enable-static --with-pic "$@" &&
    make -j"$jobs" &&
    make install
}

libvpx() {
    cd "$source/libvpx-1.16.0" || return 1
    export LD="$CC" AS="$CC"
    ./configure --target=arm64-android-gcc --prefix="$prefix" \
        --enable-static --disable-shared --enable-pic \
        --enable-vp8-encoder --disable-vp8-decoder --disable-vp9 \
        --disable-docs --disable-unit-tests --disable-examples --disable-tools &&
    make -j"$jobs" &&
    make install
}

ffmpeg() {
    cd "$source/FFmpeg-n9.1" || return 1
    ./configure --prefix="$prefix" \
        --arch=aarch64 --target-os=android --enable-cross-compile \
        --cc="$CC" --cxx="$CXX" --ld="$CC" --ar="$AR" --ranlib="$RANLIB" --nm="$NM" --strip="$STRIP" \
        --extra-cflags="$CFLAGS $CPPFLAGS" --extra-ldflags="$LDFLAGS" --pkg-config-flags=--static \
        --enable-static --disable-shared --enable-pic \
        --disable-everything --disable-autodetect --disable-programs --disable-doc \
        --disable-avdevice --disable-avfilter --disable-network \
        --enable-avformat --enable-avcodec --enable-avutil --enable-swresample --enable-swscale \
        --enable-libvpx --enable-libtheora --enable-libvorbis \
        --enable-encoder=libvpx_vp8,libtheora,libvorbis --enable-muxer=webm,ogg --enable-protocol=file &&
    make -j"$jobs" &&
    make install
}

run_component libogg autotools libogg-1.3.6
run_component libvorbis autotools libvorbis-1.3.7 --disable-oggtest
run_component libtheora autotools libtheora-1.2.0 --disable-oggtest --disable-vorbistest --disable-examples --disable-doc
run_component libvpx libvpx
run_component ffmpeg ffmpeg

cp -a -- "$prefix/include" "$sdk/"
cp -- "$prefix/lib"/lib{avformat,avcodec,avutil,swscale,swresample,vpx,theoraenc,theoradec,vorbisenc,vorbis,ogg}.a "$sdk/lib/"
"$STRIP" --strip-debug "$sdk"/lib/*.a
notices="$sdk/licenses"
cp -- "$source/FFmpeg-n9.1/COPYING.LGPLv2.1" "$notices/FFmpeg-LGPL-2.1.txt"
cp -- "$source/FFmpeg-n9.1/LICENSE.md" "$notices/FFmpeg-LICENSE.md"
cp -- "$source/libvpx-1.16.0/LICENSE" "$notices/libvpx-LICENSE.txt"
cp -- "$source/libvpx-1.16.0/PATENTS" "$notices/libvpx-PATENTS.txt"
cp -- "$source/libogg-1.3.6/COPYING" "$notices/libogg-COPYING.txt"
cp -- "$source/libtheora-1.2.0/COPYING" "$notices/libtheora-COPYING.txt"
cp -- "$source/libtheora-1.2.0/LICENSE" "$notices/libtheora-LICENSE.txt"
cp -- "$source/libvorbis-1.3.7/COPYING" "$notices/libvorbis-COPYING.txt"

mkdir -p -- "$output"
cp -a -- "$sdk/." "$output/"
printf 'Prepared Holi Android SDK in %s\n' "$output"
