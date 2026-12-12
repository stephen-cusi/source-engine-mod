# Shader families and addon shader packs (native OpenGL)

The native OpenGL 4.6 renderer (`materialsystem/shaderapigl`) gives every
material shader a program by **family**, and compiles each family's program
once per **variant**: the features a draw actually uses. A **shader pack** lets
content under the game's `addons` folder replace those programs at runtime, in
the same spirit as a Minecraft shader pack — and when no addon ships GLSL, the
renderer writes its own default programs out as a pack to start from.

## Shader families

A material's family follows from its shader name (`IMaterial::GetShaderName()`,
the shader a `.vmt` asks for). The table in `shaderapigl_defaultshaders.cpp`
lists every shader compiled into `stdshader_dx9`; a name it does not know is
matched by what it is called (`...Lightmapped...`, `...VertexLit...`/`...Skin...`,
`Unlit...`, `Sky...`, `Sprite`/`Particle...`, `Water...`, `...Refract...`,
`Eye...`, `screenspace...`, `TwoTexture`/`VertexTransition`), and anything
else is Generic.

| Family | Material shaders | Program |
| --- | --- | --- |
| Generic | the `g_*`, `sfm_*`, bloom/blur/downsample and other engine effects, unknown names | The one program every material drew with before families existed. It decides by uniforms what to do, so a material this set knows nothing about still draws. |
| Unlit | `UnlitGeneric`, `Wireframe_DX9`, `DecalModulate_dx9`, depth/stencil writers, `TreeLeaf`, `Bik`, `Cloud_dx9` | base texture × modulation × vertex color/alpha |
| Lightmapped | `LightmappedGeneric`, `LightmappedReflective_DX90`, `WorldVertexAlpha`, `DecalBaseTimesLightmapAlphaBlendSelfIllum_DX9` | world surface: base × lightmap, with envmap, detail, self-illum and the flashlight |
| VertexLit | `VertexLitGeneric`, `Teeth_DX9`, `Cable_DX9`, `PBR` | model: per-pixel ambient cube + four local lights, with bumpmap, envmap, detail, self-illum, phong and the flashlight |
| TwoTexture | `UnlitTwoTexture_DX9`, `LightmappedTwoTexture`, `WorldVertexTransition_DX9`, `WorldTwoTextureBlend` | two albedo textures: multiplied, or picked by vertex alpha for a material transition |
| Sky | `Sky_DX9`, `Sky_HDR_DX9` | the Unlit program: the sky box is a cube of unlit faces |
| Particle | `Spritecard`, `Spritecard_DX8`, `Sprite_DX9`, `ParticleLitGeneric_DX9`, `ParticleSphere_DX9`, `VolumeClouds_dx9` | the Unlit program: vertex color and alpha over a sprite |
| Water | `Water_DX90`, `Water_DX9_HDR` | base texture, and an envmap reflection that grows with the view angle |
| Refract | `Refract_DX90`, `PortalRefract_dx9`, `Portal_DX90`, `MonitorScreen_dx9`, `WindowImposter_DX90`, `Cloak_DX90` | the Unlit program: there is no copy of the screen to refract |
| Eye | `Eyes_dx9`, `Eyeball`, `EyeGlint_dx9`, `EyeRefract_dx9` | the VertexLit program |
| ScreenSpace | `screenspace_general_dx9`, `screenspace_general_8tex`, `gmodscreenspace` | passes the base texture through, adding a second and third texture weighted by `$c1_*` and `$c2_*` |

Families that are fed the same way share one program, and so one pair of files
in a pack.

Vertex-lit models are now lit per pixel. Before, the single program lit them in
the vertex stage, and only materials whose shader name contained `VertexLit` or
`Skin` at all; `Teeth`, `Cable` and the others drew unlit.

## Variants

The renderer works out which features a draw uses and compiles the family's
program with a `#define` line per feature. A program therefore never carries a
case that no draw asks for, and a material without `$bumpmap` costs nothing for
bump mapping.

| Macro | Set when | What it adds |
| --- | --- | --- |
| `LIGHTMAP` | the mesh has lightmap coordinates and a lightmap is bound | `lightmapTexture` |
| `FLASHLIGHT` | the flashlight is on and the family is lit by it | `flashlightTexture`, `shadowDepthTexture`, `shadowNoiseTexture` |
| `FOG` | the scene is fogged and the material's shader fades into it | `fogParams`, `fogColor`, `cameraPos` |
| `BUMPMAP` | `$bumpmap` is set | `bumpTexture`; the normal is rebuilt per pixel from screen-space derivatives, so no tangent is needed in the vertex format |
| `ENVMAP` | `$envmap` is set and is a cubemap | `envmapTexture` |
| `DETAIL` | `$detail` is set | `detailTexture` |
| `SELFILLUM` | the material is flagged self-illuminated, which `"$selfillum" "1"` in the VMT does, or has `$selfillummask` | `$selfillumtint` times the base texture |
| `SELFILLUM_TEXTURE` | `$selfillummask` is set | `selfIllumTexture` (its red channel masks the self-illumination) |
| `MASK` | `$envmapmask`, `$phongexponenttexture`, or the `basealphaenvmapmask` / `normalalphaenvmapmask` flags | `maskTexture`; one mask texture serves both the reflection and the highlight |
| `PHONG` | `$phong` is set | Blinn-Phong highlight from the local lights |
| `HALFLAMBERT` | `$halflambert` is set | the local lights wrap around the normal |
| `TEXTURE2` | `$texture2` or `$basetexture2` is set | `texture2` |
| `TEXTURE2_BLEND` | a material transition (`WorldVertexTransition`) | the vertex alpha picks between the two textures |
| `TEXTURE3` | `$texture3` is set | `texture3` |

Which features a family can use at all is fixed per family (see
`GL46_GetFamilyVariantMask`): the Unlit program only knows fog, the VertexLit
program has no lightmap, and so on.

A material's features come from its vars being **set** (`IsDefined()`), not
from their defaults: many of them have a sample texture as default. A value
changes in place and is read on every draw, so `material:SetFloat`,
`SetTexture` and friends in Lua take effect without a reload; a feature that
switches on compiles its variant on the first draw that needs it.

The variants every scene meets — none, the flashlight, the lightmap, and both —
are compiled when the programs are loaded. Fog arrives with a map and is
compiled the first time a fogged surface is drawn. `mat_shaderpack_trace 1`
logs every variant as it is built, and the periodic `[shaderapigl]` statistics
line ends with the number of programs in use.

## The default pack

Nothing in `addons` ships GLSL until someone writes it. So, when the engine
starts and finds no pack (and `mat_shaderpack` is empty), the renderer writes
its default programs out as files:

```
addons/shaderpack_default/shaders/<ShaderName>.vert
addons/shaderpack_default/shaders/<ShaderName>.frag
```

one pair for each of the 105 material shaders. Each file is the complete,
commented source of the shader's family, with only the code that family can
use, ready to be edited. The log says so:

```
[shaderapigl] no addon ships GLSL: 210 file(s) of the default programs written to addons/shaderpack_default/shaders
[shaderapigl] shader pack 'shaderpack_default' loaded from ... (generated from the default programs): 105 material shader(s), 0 program(s) built in 0ms
```

- Only missing files are written; an edited file is never overwritten. To bring
  files back to the default, use `mat_shaderpack_regenerate`.
- An unedited default pack costs nothing: its files are the built-in sources
  again, and identical sources share their compiled stages and programs (hence
  `0 program(s) built` above). Editing a file makes it its own program.
- The files are written into whatever the game's `addons` folder really is. If
  that is a link to another folder (a Steam Workshop content folder, say),
  that is where they end up.
- When the folder cannot be written, the log says why and the built-in default
  programs are used instead; the game is not affected.
- A pack that came with an addon is preferred over the default pack. Note that
  a pack whose files are copies of the old single program (the earlier
  `shaderpack_example`) puts every material back on that program.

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
  replace both stages for every material. A missing stage is the Generic one.
- `<ShaderName>.vert` / `<ShaderName>.frag` replace the stages for materials
  whose shader name matches, case-insensitively. A missing stage is the default
  stage of that shader's family, so a pack can change the fragment of a shader
  and keep its vertex stage.

Per-shader files win over the whole-program files; wherever the pack has
nothing to say, the default program of the family draws.

## Selecting a pack

| ConVar / command | Meaning |
| --- | --- |
| `mat_shaderpack ""` | Automatic: the first pack folder (alphabetical) that has usable sources, a pack that came with an addon before the default pack. This is the default. |
| `mat_shaderpack <name>` | Use `addons/<name>` only. |
| `mat_shaderpack off` | Never load a pack; the built-in default programs are used and nothing is generated. |
| `mat_shaderpack_generate 1` | Write the default pack when no addon ships GLSL (default `1`). |
| `mat_shaderpack_autoreload 1` | Reload automatically when the pack's GLSL files change (default `1`). |
| `mat_shaderpack_reload` | Reload immediately, without waiting for a change. |
| `mat_shaderpack_list` | Print the packs under `addons` and mark the active one. |
| `mat_shaderpack_regenerate <pack\|all> [shader]` | Overwrite a pack's files (or one shader's pair) with the default programs, then reload. Without a pack the active one is meant, else the default pack. |
| `mat_shaderpack_trace 1` | Log every material program variant as it is built. |

Because `mat_shaderpack` and `mat_shaderpack_generate` are `FCVAR_ARCHIVE`, the
choices persist in `config.cfg`.

## Live editing (hot reload)

Edit a `.vert`/`.frag` in a pack, save it, and the game picks it up on the next
frame — no restart, no console command.

How it works: `GL46_PresentFrame` (the frame boundary, after every draw of the
frame has been submitted) polls the pack at most twice a second. Each poll
compares the directory listing of the pack's `.vert`/`.frag` files, and when
that moved re-hashes their contents, against what is currently loaded; a
difference triggers a full reload of the pack and recompilation of its programs.
The built-in programs are kept, so a reload only rebuilds what the pack
changed.

Details worth knowing:

- The check is on **content**, not timestamps, so two saves inside the same
  second, or an edit that keeps the file length, are still detected.
- Reload drops the old shader objects and the programs that linked them, and
  rebuilds the pack's programs. Draws are submitted one by one, so no draw is
  waiting on the old programs; the rebuild costs a frame of shader compilation.
- If an edited file no longer compiles, the error is logged with the shader
  name and the variant, that variant falls back to the default program of the
  family, and the rest of the game keeps rendering. Fix the file and save
  again — the next poll retries.
- Changing `mat_shaderpack` at runtime also reloads, even with
  `mat_shaderpack_autoreload 0`.
- Costs: the directory scan twice a second is negligible next to a frame, but
  it is disk I/O on the render thread; set `mat_shaderpack_autoreload 0` if you
  want it completely out of the way and use `mat_shaderpack_reload` instead.

The log confirms each step:

```
[shaderapigl] shader pack 'shaderpack_default' loaded from ...: 105 material shader(s), 1 program(s) built in 38ms
[shaderapigl] shader pack 'shaderpack_default' hot-reloaded from disk
```

Note: a pack file must not be read-only if you intend to keep editing it — the
game can still load it, but a later save would fail at the OS level.

## Shader contract

Pack sources are compiled as GLSL 4.60. A `#version` line has to come first
(the renderer adds one if it is missing); the `#define` lines of the variant go
right after it, in both stages. A file that tests none of the feature macros is
fed like the old single program (see `extra` and `parameters` below), so a pack
written for that program still works.

**Vertex inputs** (locations match `NativeVertex`, 56 bytes per vertex):

| location | type | meaning |
| --- | --- | --- |
| 0 | `vec3` | position |
| 1 | `vec3` | normal (`0 0 1` when the format has none) |
| 2 | `vec2` | base texture UV |
| 3 | `vec2` | lightmap UV |
| 4 | `vec4` | vertex color / alpha |

**Samplers**

| binding | type | name | declared under |
| --- | --- | --- | --- |
| 0 | `sampler2D` | `baseTexture` | always |
| 1 | `sampler2D` | `lightmapTexture` | `LIGHTMAP` |
| 2 | `sampler2D` | `flashlightTexture` | `FLASHLIGHT` |
| 3 | `sampler2D` | `shadowDepthTexture` | `FLASHLIGHT` |
| 4 | `sampler2D` | `shadowNoiseTexture` | `FLASHLIGHT` |
| 5 | `sampler2D` | `bumpTexture` | `BUMPMAP` |
| 6 | `sampler2D` | `detailTexture` | `DETAIL` |
| 7 | `samplerCube` | `envmapTexture` | `ENVMAP` |
| 8 | `sampler2D` | `selfIllumTexture` | `SELFILLUM_TEXTURE` |
| 9 | `sampler2D` | `maskTexture` | `MASK` |
| 10 | `sampler2D` | `texture2` | `TEXTURE2` |
| 11 | `sampler2D` | `texture3` | `TEXTURE3` |

A texture that is missing is the white one, so a sampler is never incomplete.

**Uniforms**: `layout(std140, binding = 15) uniform DrawData { ... }` with the
`DrawConstants` layout from `shaderapigl_runtime.cpp`, in this order:

```
mat4 mvp; mat4 model; vec4 modulation; vec4 parameters; vec4 uvS; vec4 uvT;
vec4 lighting; vec4 extra; vec4 toneMapping; mat4 worldToShadow;
vec4 flashlightPos; vec4 flashlightColor; vec4 flashlightAtten;
vec4 flashlightFlags; vec4 flashlightNoise; vec4 ambient[6]; vec4 lights[20];
vec4 selfIllum; vec4 detail; vec4 envmap; vec4 phong; vec4 phongTint;
vec4 fogParams; vec4 fogColor; vec4 cameraPos;
```

The first 17 members are what the old single program reads. The rest carry the
features:

| member | meaning |
| --- | --- |
| `selfIllum` | rgb: `$selfillumtint` (default `1 1 1`), in linear space on a lit draw; a: always 1, the base texture is multiplied in |
| `detail` | x: `$detailscale`, y: `$detailblendmode`, z: `$detailblendfactor`, w: `$bumpmapscale` |
| `envmap` | rgb: `$envmaptint`; a: `$fresnelreflection` for `LightmappedGeneric`, `$envmapfresnel` for the model shaders — 0 is an even reflection, 1 only at grazing angles |
| `phong` | x: `$phongexponent`, y: `$phongboost`, z / w: start and end of `$phongfresnelranges` |
| `phongTint` | rgb: `$phongtint`; a: the third value of `$phongfresnelranges`, the highlight left on a surface that faces the viewer |
| `fogParams` | x: `FogStart`, y: `FogEnd`, z: `FogMaxDensity`, w: 1 = range fog, 2 = fog below the fog plane |
| `fogColor` | rgb: the color the material fades to, a: the fog plane (`SetFogZ`) |
| `cameraPos` | xyz: the eye in world space, w: the projection is perspective |

The ScreenSpace program reuses two of them as the weights of its extra
textures: `selfIllum` is `$c1_x .. $c1_w` and `phongTint` is `$c2_x .. $c2_w`.

Fog follows the DX9 shaders: the factor is clamped to `FogMaxDensity`, squared
for range fog, and for fog below a plane it is the share of the view ray under
the plane times the range. Which color a material fades to is its shader's
decision, recorded in the fog mode of its state snapshot: the scene fog color,
black for additive materials, grey for mod2x decals, white for multiplicative
ones. A snapshot that disables fog (the sky, screen space effects) keeps the
material clear of it. The color is converted to linear space for a draw that
encodes its output as sRGB.

**Outputs**: the fragment stage writes `layout(location = 0) out vec4`.

The default sources in `shaderapigl_defaultshaders.cpp` — or the generated
default pack, which is the same text — are the reference implementation; a pack
that keeps their structure and only changes the body is safe.

## Failure behaviour

A pack is never required for the game to run:

- a stage that fails to compile logs the GLSL error, and that variant of the
  material shader falls back to the default program of its family; if that
  one does not build either, the Generic program draws;
- a variant that does not build is compiled once and never submitted, so a
  broken file does not retry a compile per draw;
- the `[shaderapigl]` statistics line reports the variants that are standing
  in for as long as there are any.

## Interaction with draw submission

There is no draw batching: each draw is handed to the device on its own, so it
always runs on the program that was current when it was drawn, and a pack
reloaded at the frame boundary cannot affect draws that are already made.
