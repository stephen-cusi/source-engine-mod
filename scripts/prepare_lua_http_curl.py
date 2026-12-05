#!/usr/bin/env python3
"""Build the TLS-enabled libcurl package consumed by Waf on Windows and Android."""

import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
import urllib.request


CURL = (
    "curl-8.23.0",
    "https://curl.se/download/",
    "e3de77cfa6367083c776a26647fc9f633b538c06c3baa73d931a252ac8f72b49",
)
OPENSSL = (
    "openssl-3.5.10",
    "https://github.com/openssl/openssl/releases/download/openssl-3.5.10/",
    "809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03",
)


def fetch_source(cache, release):
    name, base_url, digest = release
    archive = cache / (name + ".tar.gz")
    if not archive.is_file():
        with urllib.request.urlopen(base_url + archive.name, timeout=120) as response:
            data = response.read()
        if hashlib.sha256(data).hexdigest() != digest:
            raise RuntimeError("SHA-256 mismatch for " + archive.name)
        archive.write_bytes(data)
    if hashlib.sha256(archive.read_bytes()).hexdigest() != digest:
        raise RuntimeError("SHA-256 mismatch for " + str(archive))
    source = cache / name
    if not source.is_dir():
        with tempfile.TemporaryDirectory(dir=cache) as staging:
            with tarfile.open(archive) as contents:
                if hasattr(tarfile, "data_filter"):
                    contents.extractall(staging, filter="data")
                else:
                    contents.extractall(staging)
            (Path(staging) / name).rename(source)
    return source


def run(*args, **kwargs):
    subprocess.run([str(arg) for arg in args], check=True, **kwargs)


def android_args(target, cache, root, jobs):
    ndk_root = os.environ.get("ANDROID_NDK_HOME") or os.environ.get("ANDROID_NDK_ROOT")
    if not ndk_root:
        raise RuntimeError("Set ANDROID_NDK_HOME to the Android NDK root.")
    ndk = Path(ndk_root).resolve()
    toolchains = list((ndk / "toolchains/llvm/prebuilt").glob("*/bin"))
    if len(toolchains) != 1:
        raise RuntimeError("Expected one LLVM toolchain in " + str(ndk))
    env = dict(os.environ, ANDROID_NDK_ROOT=str(ndk))
    env["PATH"] = str(toolchains[0]) + os.pathsep + env["PATH"]
    abi, openssl_target, clang_prefix = {
        "android-arm": ("armeabi-v7a", "android-arm", "armv7a-linux-androideabi"),
        "android-aarch64": ("arm64-v8a", "android-arm64", "aarch64-linux-android"),
    }[target]

    openssl = fetch_source(cache, OPENSSL)
    build_dir = cache / ("build-openssl-" + target)
    build_dir.mkdir(exist_ok=True)
    run("perl", openssl / "Configure", openssl_target, "-D__ANDROID_API__=21",
        "--prefix=" + str(root), "--libdir=lib", "no-shared", "no-module", "no-tests",
        "no-apps", cwd=build_dir, env=env)
    run("make", "-j", jobs, "install_dev", cwd=build_dir, env=env)
    shutil.copyfile(openssl / "LICENSE.txt", root / "openssl-license.txt")

    toolchain = ndk / "build/cmake/android.toolchain.cmake"
    if not toolchain.is_file():
        # The native Linux ARM64 NDK package can contain the wrappers and sysroot
        # without the CMake adapter that ships in Google's full SDK archive.
        bin_dir = toolchains[0]
        clang = bin_dir / (clang_prefix + "21-clang")
        if not clang.is_file():
            raise RuntimeError("Missing Android API 21 compiler wrapper: " + str(clang))
        toolchain = cache / (target + "-toolchain.cmake")
        toolchain.write_text(f'''set(CMAKE_SYSTEM_NAME Linux)
set(ANDROID TRUE)
set(CMAKE_SYSTEM_PROCESSOR {clang_prefix.split('-')[0]})
set(CMAKE_C_COMPILER "{clang.as_posix()}")
set(CMAKE_CXX_COMPILER "{clang.as_posix()}++")
set(CMAKE_AR "{(bin_dir / 'llvm-ar').as_posix()}")
set(CMAKE_RANLIB "{(bin_dir / 'llvm-ranlib').as_posix()}")
set(CMAKE_FIND_ROOT_PATH "{(bin_dir.parent / 'sysroot').as_posix()}" "{root.as_posix()}")
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
''', encoding="utf-8")
    return [
        "-DCMAKE_TOOLCHAIN_FILE=" + str(toolchain),
        "-DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=ON",
        "-DANDROID_ABI=" + abi, "-DANDROID_PLATFORM=android-21",
        "-DOPENSSL_ROOT_DIR=" + str(root), "-DOPENSSL_USE_STATIC_LIBS=ON",
        "-DOPENSSL_INCLUDE_DIR=" + str(root / "include"),
        "-DOPENSSL_SSL_LIBRARY=" + str(root / "lib/libssl.a"),
        "-DOPENSSL_CRYPTO_LIBRARY=" + str(root / "lib/libcrypto.a"),
        "-DCURL_USE_OPENSSL=ON", "-DCURL_CA_BUNDLE=none", "-DCURL_CA_PATH=/system/etc/security/cacerts",
    ]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    windows = {"win32-x86": "Win32", "win32-x64": "x64", "win32-arm64": "ARM64"}
    parser.add_argument("target", choices=[*windows, "android-arm", "android-aarch64"])
    parser.add_argument("--root", type=Path, help="destination for headers, libraries and licenses")
    parser.add_argument("--cache", type=Path, help="storage for archives and intermediate build files")
    parser.add_argument("--jobs", type=int, default=min(os.cpu_count() or 1, 8))
    parser.add_argument("--debug", action="store_true", help="build the Windows /MTd library for Waf -T debug")
    parser.add_argument("--msvc-ninja", action="store_true", help="use Ninja from a configured MSVC environment")
    args = parser.parse_args()
    if (args.debug or args.msvc_ninja) and args.target not in windows:
        parser.error("--debug and --msvc-ninja are available for Windows targets")
    config = "Debug" if args.debug else "Release"
    default_dir = Path(__file__).resolve().parent.parent / "thirdparty/lua-http-curl"
    root = (args.root or default_dir / args.target).resolve()
    cache = (args.cache or default_dir / "build").resolve()
    cache.mkdir(parents=True, exist_ok=True)
    root.mkdir(parents=True, exist_ok=True)
    curl = fetch_source(cache, CURL)
    build_name = "build-curl-" + args.target
    if args.msvc_ninja:
        build_name += "-ninja-" + config.lower()
    build_dir = cache / build_name
    options = [
        "-DCMAKE_BUILD_TYPE=" + config, "-DCMAKE_POSITION_INDEPENDENT_CODE=ON",
        "-DCMAKE_INSTALL_PREFIX=" + str(root), "-DCMAKE_INSTALL_LIBDIR=lib",
        "-DBUILD_SHARED_LIBS=OFF", "-DBUILD_STATIC_LIBS=ON",
        "-DBUILD_CURL_EXE=OFF", "-DBUILD_TESTING=OFF",
        "-DBUILD_LIBCURL_DOCS=OFF", "-DBUILD_MISC_DOCS=OFF",
        "-DCURL_USE_LIBPSL=OFF", "-DCURL_BROTLI=OFF", "-DCURL_ZSTD=OFF",
        "-DCURL_ZLIB=OFF", "-DCURL_DISABLE_LDAP=ON", "-DCURL_DISABLE_LDAPS=ON",
    ]
    if args.target in windows:
        if args.msvc_ninja:
            options += ["-G", "Ninja", "-DCMAKE_C_COMPILER=cl"]
        else:
            options += ["-G", "Visual Studio 17 2022", "-A", windows[args.target]]
        options += ["-DCURL_STATIC_CRT=ON", "-DCURL_USE_SCHANNEL=ON", "-DCURL_USE_OPENSSL=OFF"]
    else:
        options += android_args(args.target, cache, root, args.jobs)
    run("cmake", "-S", curl, "-B", build_dir, *options)
    run("cmake", "--build", build_dir, "--config", config, "--parallel", args.jobs)
    run("cmake", "--install", build_dir, "--config", config)
    shutil.copyfile(curl / "COPYING", root / "curl-license.txt")
    print("Libcurl package: " + str(root))


if __name__ == "__main__":
    main()
