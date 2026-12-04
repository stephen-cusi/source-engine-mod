# Windows DXVK D3D9 build

## Windows ARM64

The WoA build loads `dxvk_d3d9.dll` beside `shaderapidx9.dll` at startup and uses
DXVK without a launch flag. It keeps Win32 window handles and uses DXVK's Win32
Vulkan surface support. The backend requires an ARM64-compatible Windows Vulkan
loader and a GPU driver with the DXVK 3.x features. See the
[upstream driver requirements](https://github.com/doitsujin/dxvk/wiki/Driver-support).

Build from the [WoA DXVK fork](https://github.com/stephen-cusi/dxvk/tree/woa-v3.2)
at commit `0bd7615bd6aa7407d5602a4e8943b8e2f3a0c9d7`, based on upstream DXVK
v3.2. The fork keeps the MSVC x86-only trailing-zero intrinsic on x86 and uses
DXVK's existing portable implementation on ARM64. It uses MSVC's `__yield()`
for ARM64 spin waits. The Windows x64 section below covers a different
DXVK source revision.

Run from the engine repo root in an ARM64 MSVC developer PowerShell with
Python, Meson, Ninja and glslang on `PATH`. The engine profile requires a
Windows ARM64 host for the LuaJIT build tools. To enable the optional browser,
configure with the [native CEF SDK](../../html_cef/README.md). Qt tools are
excluded from this profile. The DXVK build uses the Windows SDK headers and produces an
ARM64 DLL and PDB. Engine installation copies the SDK's ARM64
`Redist/D3D/arm64/d3dcompiler_47.dll` alongside `shaderapidx9.dll`.

```powershell
$ErrorActionPreference = 'Stop'
$env:PYTHONUTF8 = '1'
$env:PYTHONIOENCODING = 'utf-8'
$repo = (Get-Location).Path
$source = Join-Path $repo 'build-woa/dxvk-source'
$output = Join-Path $repo 'build-woa/dxvk'
$cross = Join-Path $source 'build-arm64-msvc.txt'

git clone --branch woa-v3.2 https://github.com/stephen-cusi/dxvk.git $source
if ($LASTEXITCODE) { throw 'Could not clone the WoA DXVK source.' }
git -C $source checkout --detach 0bd7615bd6aa7407d5602a4e8943b8e2f3a0c9d7
if ($LASTEXITCODE) { throw 'Could not check out the pinned WoA DXVK commit.' }
git -C $source submodule update --init --recursive
if ($LASTEXITCODE) { throw 'Could not initialize the pinned DXVK submodules.' }
python -m mesonbuild.mesonmain setup $output $source --cross-file $cross --buildtype=release -Ddebug=true -Denable_d3d8=false -Denable_d3d10=false -Denable_d3d11=false -Denable_dxgi=false
if ($LASTEXITCODE) { throw 'Could not configure DXVK.' }
python -m mesonbuild.mesonmain compile -C $output -j 12
if ($LASTEXITCODE) { throw 'Could not build DXVK.' }

$d3d9 = Join-Path $output 'src/d3d9'
Copy-Item -LiteralPath (Join-Path $d3d9 'd3d9.dll') -Destination (Join-Path $d3d9 'dxvk_d3d9.dll')
Copy-Item -LiteralPath (Join-Path $d3d9 'd3d9.pdb') -Destination (Join-Path $d3d9 'dxvk_d3d9.pdb')
python scripts/prepare_lua_http_curl.py win32-arm64
if ($LASTEXITCODE) { throw 'Could not build libcurl.' }
.\waf-woa.bat configure
if ($LASTEXITCODE) { throw 'Could not configure the WoA engine.' }
.\waf-woa.bat install -j 10
```

If you already have a pristine upstream [DXVK v3.2](https://github.com/doitsujin/dxvk/releases/tag/v3.2)
checkout at `1011dd97474a1c8c2608f3466429e4df45b36b7c` with its pinned
submodules, you can use it offline. Apply
[`msvc-arm64-v3.2.patch`](msvc-arm64-v3.2.patch) in that checkout, point
`$source` to it and `$cross` to [`msvc-arm64.ini`](msvc-arm64.ini), then run the
Meson and Waf steps above.

The WoA install is under `build-woa/install`. To use another native ARM64 DXVK
build, pass `--dxvk-d3d9=PATH` to `waf-woa.bat configure`.

To build the default in-game voice codec, configure with
`--enable-opus --opus-lib=PATH`. Use a static Windows ARM64 Opus library built
with Opus Custom modes enabled, then install `--targets=vaudio_opus`.
The tested library was libopus 1.3.1 with the
[upstream Opus Custom band validation fix](https://chromium.googlesource.com/chromium/deps/opus/+/06a651547f4a197c29b6abc23b530833855ee358%5E%21/)
backported. Stock 1.3.1 with hardening enabled can reject valid custom-mode
band counts at decode time.

The tested toolchain used MSVC 19.44.35228, Windows SDK 10.0.26100, Meson 1.12.1,
ARM64 Ninja 1.13.2 and glslang 16.6.0. The renamed DLL has PE machine type
`AA64`. An ARM64 smoke test enumerated the Adreno X1-85 through both D3D9 APIs
and succeeded at creating a device, clearing the back buffer and presenting.
DXVK logged the Qualcomm Vulkan driver. The older x64 driver patches below
apply to the v1.9.2 source.

### Windows ARM64 crash dumps

Check both the game's `dumps` directory and the Windows Error Reporting
directory `dumps_wer`. Keep the launcher and the engine and game DLLs from the
crashed build with their matching PDBs. Later builds can have different PDB
signatures even if the filenames match.

On Windows ARM64, use the ARM64 CDB from the Windows SDK or ARM64 WinDbg.
For CDB, set the paths to the dump and to the matching build's install tree.
The install tree contains the launcher, `bin`, and `hl2sb/bin`.

```powershell
$cdb = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10/Debuggers/arm64/cdb.exe'
$dump = 'D:/path/to/hl2_launcher.exe.PID.dmp'
$build = 'D:/path/to/matching/install'
$paths = "$build;$build/bin;$build/hl2sb/bin"
& $cdb -lines -y $paths -i $paths -z $dump -c '.effmach; .exr -1; .ecxr; r; k 40; .reload /f lua_shared.dll; lmv m lua_shared; q'
```

Check that `.effmach` reports `arm64`. Check `lmv` for a matching private PDB
before trusting function names and source lines. `export symbols` can label an
address with the nearest export even when the frame belongs to a different
function. Read ARM64 `pc`, `sp`, `fp`, `lr` and `x0` through `x28` when examining
the exception.
For a hang dump without an exception context, use `~* k 20` to inspect all
threads. The local legacy scripts that read `RIP`/`RSP` and walk AMD64 frames
apply to x64 dumps.

If exception-dispatch frames repeat, inspect the earlier exception record and
its context before attributing the crash to the final stack frame. In the
December 2 WoA crash, CDB showed a secondary access violation inside the
Windows unwinder. The earlier record pointed into a LuaJIT-generated ARM64
trace in the dump's memory. That address has no static DLL RVA or PDB entry.

See Microsoft's [ARM64 debugger guide](https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/debugging-arm64)
and [user-mode dump instructions](https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/analyzing-a-user-mode-dump-file).

## Windows x64

The Windows `-vulkan` renderer loads `dxvk_d3d9.dll` beside `shaderapidx9.dll`.
The tested backend was built from [Star1xr/dxvk-native-android](https://github.com/Star1xr/dxvk-native-android), commit `f2c7207b3d8bc848fe3a27cef34ee5e67aeec552` (project version `v1.9.2`). The source is distributed under the included zlib license. This integration modifies that source with `msvc-inline.patch`, which supplies MSVC's spelling of the force-inline attribute while retaining the original attribute for other compilers.

The source archive used for the build came from `https://api.github.com/repos/Star1xr/dxvk-native-android/tarball/f2c7207b3d8bc848fe3a27cef34ee5e67aeec552` and had SHA-256 `23606f947e81bd2319931c99e4a507083d9ef5d0d8ea08df91c1f7ed711ad4db`.

The tested x64 toolchain was MSVC 19.44.35228, Windows SDK 10.0.26100, Meson 1.12.1, Ninja 1.13.2 and glslangValidator 16.6.0. The glslang Windows x64 release archive at `https://github.com/KhronosGroup/glslang/releases/download/16.6.0/glslang-16.6.0-windows-x86_64-release.zip` had SHA-256 `82bf434e69b9bb4829de7e2b4bc2c5e7a7861e53d66cf75e5cc70f5f694a8d9b`.

Extract the source archive and apply `msvc-inline.patch`, `queue-diagnostics.patch`, and `qualcomm-clear-batching.patch` in its root with `git apply`. From an x64 MSVC developer environment, put `glslangValidator.exe` and Ninja on `PATH` and configure the build with the cross file in this directory. The cross file selects an x64 Windows target even when Python and Meson run on an ARM64 host.

```powershell
$env:PYTHONUTF8 = '1'
$env:PYTHONIOENCODING = 'utf-8'
git -C $sourceDir apply $patchFile
git -C $sourceDir apply $queueDiagnosticsPatch
git -C $sourceDir apply $clearBatchingPatch
python -m mesonbuild.mesonmain setup $buildDir $sourceDir --cross-file $crossFile --buildtype=release -Ddebug=true -Denable_d3d10=false -Denable_d3d11=false -Denable_dxgi=false -Denable_tests=false
python -m mesonbuild.mesonmain compile -C $buildDir -j 12
```

Set `$sourceDir` and `$buildDir` to separate source and build directories, and the patch and cross-file variables to the absolute paths of the files in this directory. Meson and Ninja can be installed with `python -m pip install meson==1.12.1 ninja==1.13.2`. The outputs are `$buildDir\src\d3d9\dxvk_d3d9.dll` and its PDB. The tested binary loaded in an isolated x64 process, and both `Direct3DCreate9` and `Direct3DCreate9Ex` enumerated one Vulkan adapter. Its SHA-256 was `e1191e8802ba62794c0a8ef304b7786af3ddcff7a5f9ba163de734509e1671c5`; the matching PDB's SHA-256 was `011b21d7f3b25eefd2a30b429d9a962b921350b7fe6f111da5a6d8c0b0ef8d2d`. Build paths and toolchain differences can change these hashes.

The clear batching patch applies only to native Windows Vulkan on vendor `0x5143`, device `0x36334330`, Qualcomm proprietary driver ID `8`, and Vulkan driver version `0x8037d000` (the tested Adreno X1-85 driver 31.0.178.0). After 128 emitted image clear commands it flushes the existing ordered command stream. The batch size is an experimentally selected workaround, not a documented hardware limit. It can increase the number of submissions and needs performance testing. A driver update or another device does not use this workaround without further verification.

The isolated Viewfinder VHS workload reproduced a graphics queue submission failure without batching. With batching, the unchanged addon loaded, its camera effect was visible, and the isolated map ran for 60 seconds without that failure. The queue diagnostics patch records whether a failed command submission was on the transfer or graphics queue. It does not fix the older DXVK submission error-handling deadlock or establish the underlying Vulkan driver failure.

The user also confirmed that the deployed Windows x64 build loaded without hanging and displayed the other Viewfinder camera presets correctly on the tested Adreno device. Other Windows GPU and driver combinations and Android remain unverified for this workload.
