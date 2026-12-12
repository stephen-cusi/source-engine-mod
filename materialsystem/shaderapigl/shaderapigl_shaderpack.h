//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: Shader packs loaded from <game>/addons/<pack>/ at runtime.
//
//          A "shader pack" is a subfolder of the game's addons directory that
//          carries GLSL 4.60 sources for the native OpenGL material programs.
//          This is the Source-side analogue of a Minecraft shader pack: the
//          pack lives next to other addons, is picked up at load time, and
//          replaces the shaders the renderer would otherwise use.
//
//          On-disk layout (either form works):
//
//            addons/<pack>/shaders/material.vert   -- whole-program override
//            addons/<pack>/shaders/material.frag
//            addons/<pack>/shaders/<ShaderName>.vert  -- one material shader
//            addons/<pack>/shaders/<ShaderName>.frag
//
//          <ShaderName> is the name a .vmt asks for, e.g. "VertexLitGeneric" or
//          "LightmappedGeneric" (see IMaterial::GetShaderName()).  A stage a
//          shader has no file for is the default stage of its family.
//
//          Sources must honour the contract of the default programs (see
//          shaderapigl_defaultshaders.h and docs/shaderpacks.md):
//            * vertex inputs at locations 0..4: position, normal, uv, lightUV,
//              color (see NativeVertex in shaderapigl_runtime.cpp),
//            * DrawData UBO at binding 15 with the DrawConstants layout,
//            * the samplers at bindings 0..11, fragment output at location 0,
//            * a "#version" line first: the renderer inserts the "#define"
//              lines of a variant right after it.
//
//          A file that fails to compile is left out of the drawing and the
//          default program stands in; a pack never makes the game unplayable.
//
//===========================================================================//

#ifndef SHADERAPIGL_SHADERPACK_H
#define SHADERAPIGL_SHADERPACK_H
#ifdef _WIN32
#pragma once
#endif

//-----------------------------------------------------------------------------
// One material program: either entry may be NULL, meaning "keep the default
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
// Automatically, a pack that came with an addon is preferred over the
// generated default pack.
// Returns true when a pack with at least one usable source is active.
//-----------------------------------------------------------------------------
bool GL46_ShaderPack_Load( const char *pPackName );

// Drop every loaded source.  Safe to call when nothing is loaded.
void GL46_ShaderPack_Shutdown( void );

// Name of the active pack, or "" when none is active.
const char *GL46_ShaderPack_GetName( void );

// Directory the pack was read from, or "" when none is active.
const char *GL46_ShaderPack_GetPath( void );

// Name of the pack the default programs are generated into.
const char *GL46_ShaderPack_GetDefaultPackName( void );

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

//-----------------------------------------------------------------------------
// Writing the default programs out as a pack
//-----------------------------------------------------------------------------
// Writes <addons>/<pack>/shaders/<ShaderName>.vert and .frag for every
// material shader the renderer knows, or for pShaderName alone: the default
// program of the shader's family.  Files that exist are kept unless
// bOverwrite is set.  Returns the number of files written, or -1 when the
// pack cannot be written at all.
int GL46_ShaderPack_Generate( const char *pPackName, const char *pShaderName, bool bOverwrite );

// The same into the default pack, filling in only what is missing.  Returns
// false when the pack cannot be written at all.
bool GL46_ShaderPack_GenerateDefault( void );

// Prints the packs under <game>/addons and marks the active one.
void GL46_ShaderPack_List( void );

#endif // SHADERAPIGL_SHADERPACK_H
