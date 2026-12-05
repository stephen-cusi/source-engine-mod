#!/usr/bin/env python3
"""Download and unpack the pinned CEF SDK used by the desktop bridge."""

import argparse
import hashlib
from pathlib import Path
import shutil
import tarfile
import tempfile
from urllib.parse import quote
from urllib.request import urlopen


CEF_VERSION = "156.0.26+g8ea0c73+chromium-156.0.8078.88"
CEF_BUILDS = "https://cef-builds.spotifycdn.com/"
# SHA-1 checksums published in the CEF Automated Builds index.
CEF_ARCHIVES = {
    "linux64": (333351579, "cacfbb7d7261fea682fb67c108de7e4347519ff7"),
    "linuxarm64": (431274515, "1e66c55ca1a7e4de7c37b3c056435999c7420ebf"),
    "macosarm64": (134979837, "ca4fafe7a9c52d9f28200bb8713971a9662b891c"),
    "windows32": (153604957, "571bb1d3ef9ded0507061e232ab53753774fce00"),
    "windows64": (175046254, "15d29eea209d857c22dc163706080295aea69b5c"),
    "windowsarm64": (170143761, "846e3bc120ba7b4b731f4be58c169ccd1c0b4de9"),
}


def verify_archive(path, size, checksum):
    with path.open("rb") as stream:
        actual_checksum = hashlib.file_digest(stream, "sha1").hexdigest()
    actual_size = path.stat().st_size
    if actual_size != size or actual_checksum != checksum:
        raise ValueError(
            f"CEF archive {path.name}: got {actual_size} bytes with SHA-1 {actual_checksum}, "
            f"expected {size} bytes with SHA-1 {checksum}"
        )


def prepare_cef(platform, cache):
    size, checksum = CEF_ARCHIVES[platform]
    package = f"cef_binary_{CEF_VERSION}_{platform}_minimal"
    archive = cache / (package + ".tar.bz2")
    cache.mkdir(parents=True, exist_ok=True)
    if not archive.is_file():
        with tempfile.TemporaryDirectory(dir=cache) as staging:
            download = Path(staging) / archive.name
            for attempt in range(2):
                try:
                    with urlopen(CEF_BUILDS + quote(archive.name), timeout=120) as response, download.open("wb") as stream:
                        shutil.copyfileobj(response, stream, 1024 * 1024)
                    verify_archive(download, size, checksum)
                    break
                except (OSError, ValueError):
                    if attempt == 1:
                        raise
            download.rename(archive)
    else:
        verify_archive(archive, size, checksum)

    sdk = cache / package
    if not sdk.is_dir():
        with tempfile.TemporaryDirectory(dir=cache) as staging:
            with tarfile.open(archive) as contents:
                contents.extractall(staging, filter="data")
            (Path(staging) / package).rename(sdk)
    return sdk


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("platform", choices=CEF_ARCHIVES)
    parser.add_argument("--cache", type=Path, default=Path("build-cef"))
    args = parser.parse_args()
    print(prepare_cef(args.platform, args.cache.resolve()))


if __name__ == "__main__":
    main()
