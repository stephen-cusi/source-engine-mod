# Optional holi recording module

The client loads `holi` at runtime. Builds without a runtime package or
codec SDK still build the client; recording reports that the module is unavailable.

## Windows prebuilt packages

Place the matching `holi.dll` at:

| Target | Package directory |
| --- | --- |
| Windows x64 | `thirdparty/holi/win32-x64/bin` |
| Windows ARM64 | `thirdparty/holi/win32-arm64/bin` |

Regular Waf builds, including `install --targets=client`, stage the DLL
in the output and install it into the engine's `bin` directory.
No FFmpeg SDK or separate Holi build is needed when using the prebuilt package.
To require Holi and fail early on a missing or wrong-architecture DLL, add
`--enable-holi` to your existing configure options:

```bat
waf-woa.bat configure --enable-holi
python waf configure --build-games=hl2sb --enable-holi
```

Use the first command for ARM64 and the second for an x64 configuration.
Both select the DLL from the table automatically, and the requirement is saved
in the Waf configuration. With `--enable-holi`, the prebuilt package takes
priority over `HL2SB_HOLI_FFMPEG_ROOT`.

Optional notice files from the package's `licenses/*.txt` are installed to
`bin/holi-licenses`.
For clean checkouts or CI jobs, supply the prebuilt package before running Waf.
Debug symbols stay in local build output.

## Rebuilding the module

On Windows x64, a static MSVC dynamic-CRT SDK can be built with vcpkg using
`ffmpeg[core,avcodec,avformat,swscale,swresample,theora,vorbis,vpx]` and the
`x64-windows-static-md` triplet. Set `HL2SB_HOLI_FFMPEG_ROOT` to that SDK
prefix when invoking the existing Waf build, and include `holi` in the target
list. Without `--enable-holi`, this SDK option selects a source build even if a
Windows prebuilt package is available. The SDK must include the libvpx,
libtheora, libvorbis and libogg headers
and static libraries. Keep the SDK outside the source tree and do not commit
its binaries. Other platforms require an appropriate static SDK and remain
subject to their own build and runtime verification.

## Android (arm64-v8a)

Place the Android ARM64 module at
`thirdparty/holi/android-aarch64/bin/libholi.so`. A full Waf install and
`waf install --targets=client` stage it alongside the client libraries.
Use `waf install --targets=holi` to install only the recording module.
Any license notices in the package's `licenses/` directory are installed
under `holi-licenses/`. Include `libholi.so` in the APK's `lib/arm64-v8a/`
directory. The codec libraries are already linked into the module, so
regular builds and installs do not require a codec SDK. If the module is
absent, the client can still build and run without recording.

To rebuild the module from source, run
`scripts/prepare_holi_android.sh --output /path/to/sdk` with
`ANDROID_NDK_HOME` set, then set `HL2SB_HOLI_FFMPEG_ROOT` to that SDK and
build Waf target `holi`. This explicit setting selects the source build.
Stage the resulting Android API 29 library and codec notices as the
prebuilt package. The build-time SDK can stay outside the checkout.

The available combinations are WebM with VP8/Vorbis and Ogg with
Theora/Vorbis. Both use the existing Lua recording interface for resolution,
frame rate, frame rate locking, bitrate and game audio capture. The current
encoder does not use the Lua `quality` setting.

## Licensing

FFmpeg and its codec libraries have their own licenses. Distributors must
provide applicable notices and satisfy the relevant source and relinking
requirements for their precise build configuration; a license text alone is
not sufficient for every static-link distribution.
