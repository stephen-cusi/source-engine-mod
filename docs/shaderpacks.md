# Addon shader packs (native OpenGL)

The native OpenGL 4.6 renderer (`materialsystem/shaderapigl`) draws every
material with one program pair. A **shader pack** lets content under the game's
`addons` folder replace that program at runtime, in the same spirit as a
Minecraft shader pack: drop a folder in, launch, and the renderer picks it up.

## Where packs live

Packs are subfolders of the addons directory of the *game the engine is
running*, i.e. `-game <dir>` when given, otherwise `./hl2sb`, `./`, or the
directories next to the executable:

```
<game>/addons/<pack>/shaders/material.vert
<game>/addons/<pack>/shaders/material.frag
<game>/addons/<pack>/shaders/<ShaderName>.vert
<game>/addons/<pack>/shaders/<ShaderName>.frag
```

A flat layout without the `shaders/` level is accepted as well.

- `material.vert` / `material.frag` (aliases: `world.vert`, `world.frag`)
  replace the whole-program stages. Either file may be omitted; the missing
  stage keeps the built-in source.
- `<ShaderName>.vert` / `<ShaderName>.frag` override the program only for
  materials whose shader name matches, case-insensitively. `<ShaderName>` is
  what the `.vmt` asks for, for example `VertexLitGeneric`,
  `LightmappedGeneric` or `UnlitGeneric`. A `.vert` without a matching `.frag`
  is allowed.

Per-material entries win over the whole-program files; the built-in program
stays in use wherever the pack has nothing to say.

## Selecting a pack

| ConVar / command | Meaning |
| --- | --- |
| `mat_shaderpack ""` | Automatic: the first pack folder (alphabetical) that has usable sources. This is the default. |
| `mat_shaderpack <name>` | Use `addons/<name>` only. |
| `mat_shaderpack off` | Never load a pack. |
| `mat_shaderpack_autoreload 1` | Reload automatically when the pack's GLSL files change (default `1`). |
| `mat_shaderpack_reload` | Reload immediately, without waiting for a change. |

Because `mat_shaderpack` is `FCVAR_ARCHIVE`, a choice persists in `config.cfg`.

## Live editing (hot reload)

Edit a `.vert`/`.frag` in a pack, save it, and the game picks it up on the next
frame — no restart, no console command.

How it works: `GL46_PresentFrame` (the frame boundary, after pending draws are
flushed and GL commands submitted) polls the pack at most twice a second. Each
poll re-hashes the contents of the pack's `.vert`/`.frag` files and compares
against the hash of what is currently loaded; a difference triggers a full
reload of the pack and recompilation of the programs.

Details worth knowing:

- The check is on **content**, not timestamps, so two saves inside the same
  second, or an edit that keeps the file length, are still detected.
- Reload destroys the old shader objects and rebuilds the pack's programs, then
  clears the per-material program cache. Draws are flushed first, so nothing is
  in flight; the rebuild costs one frame of shader compilation.
- If the edited file no longer compiles, the error is logged, that stage falls
  back to the built-in program, and the rest of the game keeps rendering. Fix
  the file and save again — the next poll retries.
- Changing `mat_shaderpack` at runtime also reloads, even with
  `mat_shaderpack_autoreload 0`.
- Costs: hashing a handful of small files twice a second is negligible next to a
  frame, but it is disk I/O on the render thread; set
  `mat_shaderpack_autoreload 0` if you want it completely out of the way and use
  `mat_shaderpack_reload` instead.

The log confirms each step:

```
[shaderapigl] shader pack 'shaderpack_example' loaded from ... (material.vert + material.frag, ...)
[shaderapigl] shader pack 'shaderpack_example' hot-reloaded from disk
```

Note: a pack file must not be read-only if you intend to keep editing it — the
game can still load it, but a later save would fail at the OS level.

## Example pack

`addons/shaderpack_example/shaders/` ships one `<ShaderName>.vert` + `.frag`
pair for every shader compiled into `stdshader_dx9` in this build (105 names,
from `VertexLitGeneric` and `LightmappedGeneric` to the screen-space and
`g_*` post-process shaders). Each pair is a **byte-identical copy of the built-in
program**, so the pack renders exactly like the stock renderer and doubles as a
starting template: rename nothing, just edit the file for the shader you care
about.

Because the copies are identical, the renderer de-duplicates stages by source
text: all 105 overrides resolve to a single vertex + fragment shader, one GL
program, and therefore the same batching as before. Editing one file makes it
unique, and only that shader gets its own program — which is what you want.

The startup log shows the outcome:

```
[shaderapigl] shader pack 'shaderpack_example' loaded from ... (material.vert + material.frag, 105 material override(s))
[shaderapigl] shader pack 'shaderpack_example': 105 material override(s) resolved into 2 distinct stage source(s)
```

Delete the pairs you do not intend to touch if you prefer a smaller pack; the
loader only compiles what is present.

## Shader contract

Pack sources are compiled as GLSL 4.60 exactly like the built-in ones, so they
must match the interface the renderer feeds:

**Vertex inputs** (locations match `NativeVertex`, 56 bytes per vertex):

| location | type | meaning |
| --- | --- | --- |
| 0 | `vec3` | position |
| 1 | `vec3` | normal |
| 2 | `vec2` | base texture UV |
| 3 | `vec2` | lightmap UV |
| 4 | `vec4` | vertex color / alpha |

**Uniforms**

- `layout(std140, binding = 15) uniform DrawData { ... }` with the exact
  `DrawConstants` layout from `shaderapigl_runtime.cpp`:
  `mat4 mvp; mat4 model; vec4 modulation; vec4 parameters; vec4 uvS; vec4 uvT;
  vec4 lighting; vec4 extra; vec4 toneMapping; mat4 worldToShadow;
  vec4 flashlightPos; vec4 flashlightColor; vec4 flashlightAtten;
  vec4 flashlightFlags; vec4 flashlightNoise; vec4 ambient[6]; vec4 lights[20];`
  (`toneMapping.x` is the integer-HDR linear tone-map scale and
  `toneMapping.y > 0.5` means HDR is active; the `flashlight*` fields carry the
  projected flashlight state — see `shaderapigl_runtime.cpp` for per-field
  meanings.)
- `layout(binding = 0) uniform sampler2D baseTexture;`
- `layout(binding = 1) uniform sampler2D lightmapTexture;`
- `layout(binding = 2) uniform sampler2D flashlightTexture;` (spot projection)
- `layout(binding = 3) uniform sampler2D shadowDepthTexture;` (flashlight shadow map)
- `layout(binding = 4) uniform sampler2D shadowNoiseTexture;` (random-rotation noise)

**Outputs**: the fragment stage writes `layout(location = 0) out vec4`.

The built-in sources in `shaderapigl_runtime.cpp` (`GL46_InitRenderer`) are the
reference implementation; a pack that keeps their structure and only changes
the body is safe. `ComputeLighting` and `encodeSRGB` in those sources show how
`extra`, `lighting` and `parameters` are meant to be consumed.

## Failure behaviour

A pack is never required for the game to run:

- a stage that fails to compile logs the GLSL error and that stage falls back
  to the built-in program;
- if `material.vert` and `material.frag` both fail, the message
  `shader pack '<name>' failed to compile; using built-in shaders` is printed
  and packs are effectively inert;
- per-material overrides resolve lazily on first use, and a failed override is
  cached so a broken file does not retry a compile per draw.

## Interaction with draw batching

The shader handles are part of `RenderPipelineKey_t`, so draws that end up on
different programs are never merged by the batch path, and reloading a pack
flushes pending draws first. Nothing else in the batching logic needs to change.
