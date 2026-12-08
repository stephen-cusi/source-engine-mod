//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: Shader packs loaded from <game>/addons/<pack>/ at runtime.
//
//          A "shader pack" is a subfolder of the game's addons directory that
//          carries GLSL 4.60 sources for the native OpenGL material program.
//          This is the Source-side analogue of a Minecraft shader pack: the
//          pack lives next to other addons, is picked up at load time, and
//          replaces the shader the renderer would otherwise use.
//
//          On-disk layout (either form works):
//
//            addons/<pack>/shaders/material.vert   -- whole-program override
//            addons/<pack>/shaders/material.frag
//            addons/<pack>/shaders/<ShaderName>.vert  -- per-material override
//            addons/<pack>/shaders/<ShaderName>.frag
//
//          <ShaderName> is the name a .vmt asks for, e.g. "VertexLitGeneric" or
//          "LightmappedGeneric" (see IMaterial::GetShaderName()).
//
//          Sources must honour the contract the built-in program uses:
//            * vertex inputs at locations 0..4: position, normal, uv, lightUV,
//              color (see NativeVertex in shaderapigl_runtime.cpp),
//            * DrawData UBO at binding 15 with the DrawConstants layout,
//            * samplers baseTexture at binding 0 and lightmapTexture at
//              binding 1, fragment output at location 0.
//
//          A pack that fails to compile is rejected by the renderer and the
//          built-in program stays in use; a pack never makes the game unplayable.
//
//===========================================================================//

#ifndef SHADERAPIGL_SHADERPACK_H
#define SHADERAPIGL_SHADERPACK_H
#ifdef _WIN32
#pragma once
#endif

//-----------------------------------------------------------------------------
// One material program: either entry may be NULL, meaning "keep the built-in
// stage for this draw".
//-----------------------------------------------------------------------------
struct GL46ShaderPackProgram_t
{
	const char *m_pVertex;
	const char *m_pFragment;
};

//-----------------------------------------------------------------------------
// Scan <game>/addons (honouring -game, then the working directory, then the
// executable directory).  pPackName may be NULL/"" for automatic selection,
// or a pack folder name, or "off"/"none" to disable packs entirely.
// Returns true when a pack with at least one usable source is active.
//-----------------------------------------------------------------------------
bool GL46_ShaderPack_Load( const char *pPackName );

// Drop every loaded source.  Safe to call when nothing is loaded.
void GL46_ShaderPack_Shutdown( void );

// Name of the active pack, or "" when none is active.
const char *GL46_ShaderPack_GetName( void );

// Directory the pack was read from, or "" when none is active.
const char *GL46_ShaderPack_GetPath( void );

// True when the sources on disk no longer match what was loaded, i.e. a file was
// edited, added or removed.  Cheap enough to call a few times per second: it
// hashes the pack's .vert/.frag contents.
bool GL46_ShaderPack_PollChanged( void );

// Whole-program override.  Returns false when the pack defines neither stage.
bool GL46_ShaderPack_GetGlobalProgram( GL46ShaderPackProgram_t &program );

// Per-material override.  pShaderName is matched case-insensitively against
// <ShaderName>.vert/.frag in the pack.  Returns false when the pack has no
// entry for this material shader.
bool GL46_ShaderPack_GetMaterialProgram( const char *pShaderName, GL46ShaderPackProgram_t &program );

// Number of per-material entries and their names, so the renderer can resolve
// them eagerly at load time (identical sources then collapse to one program).
int GL46_ShaderPack_GetMaterialCount( void );
const char *GL46_ShaderPack_GetMaterialName( int index );

#endif // SHADERAPIGL_SHADERPACK_H
