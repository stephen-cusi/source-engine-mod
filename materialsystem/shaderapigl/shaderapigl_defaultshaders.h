//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: Default GLSL material programs of the native OpenGL 4.6 backend.
//
//          A material shader belongs to a family (GL46ShaderFamily_t) and a
//          family has one vertex and one fragment program.  A program is
//          compiled once per variant: the renderer inserts a "#define" line
//          after "#version" for every feature a draw uses
//          (GL46VariantBits_t), so a feature costs nothing when no draw needs
//          it and no program has to carry every case for every material.
//
//          The sources here are also what is written into
//          addons/shaderpack_default when no addon ships GLSL.
//
//===========================================================================//

#ifndef SHADERAPIGL_DEFAULTSHADERS_H
#define SHADERAPIGL_DEFAULTSHADERS_H
#ifdef _WIN32
#pragma once
#endif

#include "tier0/platform.h"

//-----------------------------------------------------------------------------
// Shader families
//-----------------------------------------------------------------------------
enum GL46ShaderFamily_t
{
	GL46_FAMILY_GENERIC = 0,		// the one program every material drew with before families existed
	GL46_FAMILY_UNLIT,				// UnlitGeneric, decals, TreeLeaf, HUD and tool materials
	GL46_FAMILY_LIGHTMAPPED,		// LightmappedGeneric and the other world surface shaders
	GL46_FAMILY_VERTEXLIT,			// VertexLitGeneric, Skin, Teeth, Cable, PBR
	GL46_FAMILY_TWOTEXTURE,			// UnlitTwoTexture, WorldVertexTransition, ...
	GL46_FAMILY_SKY,				// Sky_DX9, Sky_HDR_DX9
	GL46_FAMILY_PARTICLE,			// Spritecard, ParticleLitGeneric, ...
	GL46_FAMILY_WATER,				// Water_DX90
	GL46_FAMILY_REFRACT,			// Refract_DX90, PortalRefract_dx9, MonitorScreen_dx9
	GL46_FAMILY_EYE,				// Eyes_dx9, Eyeball, EyeGlint_dx9, EyeRefract_dx9
	GL46_FAMILY_SCREENSPACE,		// screenspace_general_dx9, gmodscreenspace
	GL46_FAMILY_COUNT
};

//-----------------------------------------------------------------------------
// Variant bits.  Each set bit becomes "#define <name> 1" in the program.
//-----------------------------------------------------------------------------
enum GL46VariantBits_t
{
	GL46_V_BUMPMAP			= 1 << 0,	// BUMPMAP: $bumpmap
	GL46_V_ENVMAP			= 1 << 1,	// ENVMAP: $envmap, a cubemap
	GL46_V_DETAIL			= 1 << 2,	// DETAIL: $detail
	GL46_V_SELFILLUM		= 1 << 3,	// SELFILLUM: the material is self-illuminated
	GL46_V_SELFILLUM_TEXTURE = 1 << 4,	// SELFILLUM_TEXTURE: $selfillummask
	GL46_V_MASK				= 1 << 5,	// MASK: $envmapmask or $phongexponenttexture
	GL46_V_PHONG			= 1 << 6,	// PHONG: $phong
	GL46_V_HALFLAMBERT		= 1 << 7,	// HALFLAMBERT: $halflambert
	GL46_V_FLASHLIGHT		= 1 << 8,	// FLASHLIGHT: the flashlight lights this draw
	GL46_V_FOG				= 1 << 9,	// FOG: the scene is fogged
	GL46_V_LIGHTMAP			= 1 << 10,	// LIGHTMAP: the mesh carries lightmap coordinates
	GL46_V_TEXTURE2			= 1 << 11,	// TEXTURE2: a second albedo texture
	GL46_V_TEXTURE2_BLEND	= 1 << 12,	// TEXTURE2_BLEND: ... blended by vertex alpha
	GL46_V_TEXTURE3			= 1 << 13,	// TEXTURE3: a third texture
	GL46_V_COUNT_VARIANTS	= 14,
	GL46_V_ALL				= (1 << GL46_V_COUNT_VARIANTS) - 1,

	// Features that need a real surface normal from the vertex format.
	GL46_V_NEEDS_NORMAL		= GL46_V_BUMPMAP | GL46_V_ENVMAP | GL46_V_PHONG | GL46_V_FLASHLIGHT,
};

// The program behind a family.  Several families share one: their shaders then
// differ only in what the renderer feeds the program.
GL46ShaderFamily_t GL46_GetProgramFamily( GL46ShaderFamily_t family );

// Family of a material shader name.  Names the table does not know are matched
// by what they are called; anything else is GL46_FAMILY_GENERIC.
GL46ShaderFamily_t GL46_GetShaderFamily( const char *pShaderName );

// The features a family's programs act on.  Other bits are never set for it.
uint32 GL46_GetFamilyVariantMask( GL46ShaderFamily_t family );

const char *GL46_GetShaderFamilyName( GL46ShaderFamily_t family );

// Default program of a family.  "#version" is its first line.  Never NULL.
const char *GL46_GetFamilySource( GL46ShaderFamily_t family, bool bVertex );

// The variants: their bits, the macro a program tests, and a short description.
int GL46_GetVariantCount( void );
uint32 GL46_GetVariantBit( int index );
const char *GL46_GetVariantName( int index );
const char *GL46_GetVariantDescription( int index );

// The features a source text acts on: the variants it tests with the
// preprocessor, so that unrelated variants do not multiply its programs.
uint32 GL46_GetSourceVariantMask( const char *pSource );

// The material shader names the default program set is generated for.
int GL46_GetDefaultShaderCount( void );
const char *GL46_GetDefaultShaderName( int index );
GL46ShaderFamily_t GL46_GetDefaultShaderFamily( int index );

#endif // SHADERAPIGL_DEFAULTSHADERS_H
