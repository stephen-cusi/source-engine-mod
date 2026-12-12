//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: Default GLSL material programs of the native OpenGL 4.6 backend.
//          See shaderapigl_defaultshaders.h for the families and variants.
//
//          Every source starts with "#version 460 core" on its first line; the
//          renderer inserts the variant defines right after that line.  The
//          sources are written to be read: they are what an editable
//          shader pack starts from.
//
//===========================================================================//

#include "shaderapigl_defaultshaders.h"

#include "tier1/strtools.h"

#include <string>

//-----------------------------------------------------------------------------
// Variants
//-----------------------------------------------------------------------------
struct GL46Variant_t
{
	uint32		nBit;
	const char *pName;
	const char *pDescription;
};

static const GL46Variant_t s_variants[] =
{
	{ GL46_V_BUMPMAP, "BUMPMAP", "bumpTexture carries $bumpmap" },
	{ GL46_V_ENVMAP, "ENVMAP", "envmapTexture carries $envmap (a cubemap)" },
	{ GL46_V_DETAIL, "DETAIL", "detailTexture carries $detail" },
	{ GL46_V_SELFILLUM, "SELFILLUM", "the material is self-illuminated; selfIllum is its colour" },
	{ GL46_V_SELFILLUM_TEXTURE, "SELFILLUM_TEXTURE", "selfIllumTexture masks the self-illumination" },
	{ GL46_V_MASK, "MASK", "maskTexture carries $envmapmask or $phongexponenttexture" },
	{ GL46_V_PHONG, "PHONG", "Blinn-Phong specular; phong and phongTint hold its parameters" },
	{ GL46_V_HALFLAMBERT, "HALFLAMBERT", "the local lights wrap around the normal" },
	{ GL46_V_FLASHLIGHT, "FLASHLIGHT", "the flashlight lights this draw" },
	{ GL46_V_FOG, "FOG", "the scene is fogged; fogParams and fogColor describe it" },
	{ GL46_V_LIGHTMAP, "LIGHTMAP", "lightmapTexture carries the surface lightmap" },
	{ GL46_V_TEXTURE2, "TEXTURE2", "texture2 carries a second albedo texture" },
	{ GL46_V_TEXTURE2_BLEND, "TEXTURE2_BLEND", "texture2 is blended in by vertex alpha" },
	{ GL46_V_TEXTURE3, "TEXTURE3", "texture3 carries a third texture" },
};

int GL46_GetVariantCount( void )
{
	return ARRAYSIZE( s_variants );
}

uint32 GL46_GetVariantBit( int index )
{
	return ( index >= 0 && index < ARRAYSIZE( s_variants ) ) ? s_variants[index].nBit : 0;
}

const char *GL46_GetVariantName( int index )
{
	return ( index >= 0 && index < ARRAYSIZE( s_variants ) ) ? s_variants[index].pName : "";
}

const char *GL46_GetVariantDescription( int index )
{
	return ( index >= 0 && index < ARRAYSIZE( s_variants ) ) ? s_variants[index].pDescription : "";
}

//-----------------------------------------------------------------------------
// Families
//-----------------------------------------------------------------------------
static const char *const s_familyNames[GL46_FAMILY_COUNT] =
{
	"Generic", "Unlit", "Lightmapped", "VertexLit", "TwoTexture", "Sky", "Particle", "Water",
	"Refract", "Eye", "ScreenSpace",
};

// The program behind each family.  Families that are fed differently but
// shaded the same share a program, and so share one set of files in a pack.
static const GL46ShaderFamily_t s_programFamily[GL46_FAMILY_COUNT] =
{
	GL46_FAMILY_GENERIC,		// GENERIC
	GL46_FAMILY_UNLIT,			// UNLIT
	GL46_FAMILY_LIGHTMAPPED,	// LIGHTMAPPED
	GL46_FAMILY_VERTEXLIT,		// VERTEXLIT
	GL46_FAMILY_TWOTEXTURE,		// TWOTEXTURE
	GL46_FAMILY_UNLIT,			// SKY: the sky box is a cube of unlit faces
	GL46_FAMILY_UNLIT,			// PARTICLE: vertex colour and alpha over a sprite
	GL46_FAMILY_WATER,			// WATER
	GL46_FAMILY_UNLIT,			// REFRACT: without a copy of the screen it draws unlit
	GL46_FAMILY_VERTEXLIT,		// EYE
	GL46_FAMILY_SCREENSPACE,	// SCREENSPACE
};

static const uint32 s_familyMasks[GL46_FAMILY_COUNT] =
{
	0,																	// GENERIC
	GL46_V_FOG,															// UNLIT
	GL46_V_LIGHTMAP | GL46_V_BUMPMAP | GL46_V_ENVMAP | GL46_V_DETAIL |
		GL46_V_SELFILLUM | GL46_V_SELFILLUM_TEXTURE | GL46_V_MASK |
		GL46_V_FLASHLIGHT | GL46_V_FOG,										// LIGHTMAPPED
	GL46_V_BUMPMAP | GL46_V_ENVMAP | GL46_V_DETAIL | GL46_V_SELFILLUM |
		GL46_V_SELFILLUM_TEXTURE | GL46_V_MASK | GL46_V_PHONG | GL46_V_HALFLAMBERT |
		GL46_V_FLASHLIGHT | GL46_V_FOG,										// VERTEXLIT
	GL46_V_LIGHTMAP | GL46_V_FLASHLIGHT | GL46_V_FOG | GL46_V_TEXTURE2 |
		GL46_V_TEXTURE2_BLEND,												// TWOTEXTURE
	0,																	// SKY
	GL46_V_FOG,															// PARTICLE
	GL46_V_BUMPMAP | GL46_V_ENVMAP | GL46_V_FOG,							// WATER
	0,																	// REFRACT
	GL46_V_BUMPMAP | GL46_V_ENVMAP | GL46_V_DETAIL | GL46_V_SELFILLUM |
		GL46_V_SELFILLUM_TEXTURE | GL46_V_MASK | GL46_V_PHONG | GL46_V_HALFLAMBERT |
		GL46_V_FLASHLIGHT | GL46_V_FOG,										// EYE
	GL46_V_TEXTURE2 | GL46_V_TEXTURE3,									// SCREENSPACE
};

// The material shaders the engine compiles, and the family each draws with.
// The first entry of a name decides; the list is also what the default shader
// pack is generated from.
struct GL46DefaultShader_t
{
	const char *pName;
	GL46ShaderFamily_t family;
};

static const GL46DefaultShader_t s_defaultShaders[] =
{
	// Unlit
	{ "UnlitGeneric", GL46_FAMILY_UNLIT },
	{ "Wireframe_DX9", GL46_FAMILY_UNLIT },
	{ "DecalModulate_dx9", GL46_FAMILY_UNLIT },
	{ "Shadow", GL46_FAMILY_UNLIT },
	{ "ShadowBuild_DX9", GL46_FAMILY_UNLIT },
	{ "ShadowModel_DX9", GL46_FAMILY_UNLIT },
	{ "WriteZ_DX9", GL46_FAMILY_UNLIT },
	{ "WriteStencil_DX9", GL46_FAMILY_UNLIT },
	{ "BufferClearObeyStencil_DX9", GL46_FAMILY_UNLIT },
	{ "DepthWrite", GL46_FAMILY_UNLIT },
	{ "DebugMRTTexture", GL46_FAMILY_UNLIT },
	{ "DebugTextureView_dx9", GL46_FAMILY_UNLIT },
	{ "Modulate_DX9", GL46_FAMILY_UNLIT },
	{ "Bik", GL46_FAMILY_UNLIT },
	{ "Cloud_dx9", GL46_FAMILY_UNLIT },
	{ "TreeLeaf", GL46_FAMILY_UNLIT },		// the lighting of a leaf is baked into its vertices
	// Lightmapped world surfaces
	{ "LightmappedGeneric", GL46_FAMILY_LIGHTMAPPED },
	{ "LightmappedReflective_DX90", GL46_FAMILY_LIGHTMAPPED },
	{ "WorldVertexAlpha", GL46_FAMILY_LIGHTMAPPED },
	{ "DecalBaseTimesLightmapAlphaBlendSelfIllum_DX9", GL46_FAMILY_LIGHTMAPPED },
	// Vertex lit models
	{ "VertexLitGeneric", GL46_FAMILY_VERTEXLIT },
	{ "Teeth_DX9", GL46_FAMILY_VERTEXLIT },
	{ "Cable_DX9", GL46_FAMILY_VERTEXLIT },
	{ "PBR", GL46_FAMILY_VERTEXLIT },
	// Two textures
	{ "UnlitTwoTexture_DX9", GL46_FAMILY_TWOTEXTURE },
	{ "LightmappedTwoTexture", GL46_FAMILY_TWOTEXTURE },
	{ "WorldVertexTransition_DX9", GL46_FAMILY_TWOTEXTURE },
	{ "WorldTwoTextureBlend", GL46_FAMILY_TWOTEXTURE },
	// Sky, particles, water, refraction, eyes
	{ "Sky_DX9", GL46_FAMILY_SKY },
	{ "Sky_HDR_DX9", GL46_FAMILY_SKY },
	{ "Spritecard", GL46_FAMILY_PARTICLE },
	{ "Spritecard_DX8", GL46_FAMILY_PARTICLE },
	{ "Sprite_DX9", GL46_FAMILY_PARTICLE },
	{ "ParticleLitGeneric_DX9", GL46_FAMILY_PARTICLE },
	{ "ParticleSphere_DX9", GL46_FAMILY_PARTICLE },
	{ "VolumeClouds_dx9", GL46_FAMILY_PARTICLE },
	{ "Water_DX90", GL46_FAMILY_WATER },
	{ "Water_DX9_HDR", GL46_FAMILY_WATER },
	{ "Refract_DX90", GL46_FAMILY_REFRACT },
	{ "PortalRefract_dx9", GL46_FAMILY_REFRACT },
	{ "Portal_DX90", GL46_FAMILY_REFRACT },
	{ "MonitorScreen_dx9", GL46_FAMILY_REFRACT },
	{ "WindowImposter_DX90", GL46_FAMILY_REFRACT },
	{ "Cloak_DX90", GL46_FAMILY_REFRACT },
	{ "EyeRefract_dx9", GL46_FAMILY_EYE },
	{ "Eyes_dx9", GL46_FAMILY_EYE },
	{ "Eyeball", GL46_FAMILY_EYE },
	{ "EyeGlint_dx9", GL46_FAMILY_EYE },
	// Screen space materials
	{ "screenspace_general_dx9", GL46_FAMILY_SCREENSPACE },
	{ "screenspace_general_8tex", GL46_FAMILY_SCREENSPACE },
	{ "gmodscreenspace", GL46_FAMILY_SCREENSPACE },
	// Engine effects.  Each reads one or more render targets and combines
	// them in its own way; the generic program passes its base texture through.
	{ "Aftershock_dx9", GL46_FAMILY_GENERIC },
	{ "Bloom", GL46_FAMILY_GENERIC },
	{ "BlurFilterX", GL46_FAMILY_GENERIC },
	{ "BlurFilterY", GL46_FAMILY_GENERIC },
	{ "ColorCorrection", GL46_FAMILY_GENERIC },
	{ "Compositor", GL46_FAMILY_GENERIC },
	{ "Core_DX90", GL46_FAMILY_GENERIC },
	{ "Engine_Post_dx9", GL46_FAMILY_GENERIC },
	{ "FilmDust_dx8", GL46_FAMILY_GENERIC },
	{ "FilmDust_dx9", GL46_FAMILY_GENERIC },
	{ "FilmGrain_dx8", GL46_FAMILY_GENERIC },
	{ "FilmGrain_dx9", GL46_FAMILY_GENERIC },
	{ "HDRCombineTo16Bit", GL46_FAMILY_GENERIC },
	{ "HDRSelectRange", GL46_FAMILY_GENERIC },
	{ "HSV", GL46_FAMILY_GENERIC },
	{ "IntroScreenSpaceEffect", GL46_FAMILY_GENERIC },
	{ "MotionBlur_dx9", GL46_FAMILY_GENERIC },
	{ "Occlusion_DX9", GL46_FAMILY_GENERIC },
	{ "PortalStaticOverlay", GL46_FAMILY_GENERIC },
	{ "Sample4x4", GL46_FAMILY_GENERIC },
	{ "Sample4x4_Blend", GL46_FAMILY_GENERIC },
	{ "Sobel", GL46_FAMILY_GENERIC },
	{ "ShatteredGlass", GL46_FAMILY_GENERIC },
	{ "VortWarp_DX9", GL46_FAMILY_GENERIC },
	{ "warp", GL46_FAMILY_GENERIC },
	{ "accumbuff4sample", GL46_FAMILY_GENERIC },
	{ "accumbuff5sample", GL46_FAMILY_GENERIC },
	{ "color_projection", GL46_FAMILY_GENERIC },
	{ "floatcombine", GL46_FAMILY_GENERIC },
	{ "floatcombine_autoexpose", GL46_FAMILY_GENERIC },
	{ "floattoscreen", GL46_FAMILY_GENERIC },
	{ "floattoscreen_vanilla", GL46_FAMILY_GENERIC },
	{ "g_bloom", GL46_FAMILY_GENERIC },
	{ "g_blurx", GL46_FAMILY_GENERIC },
	{ "g_blury", GL46_FAMILY_GENERIC },
	{ "g_bokehblur", GL46_FAMILY_GENERIC },
	{ "g_colourmodify", GL46_FAMILY_GENERIC },
	{ "g_downsample", GL46_FAMILY_GENERIC },
	{ "g_premultiplied", GL46_FAMILY_GENERIC },
	{ "g_refract", GL46_FAMILY_GENERIC },
	{ "g_sharpen", GL46_FAMILY_GENERIC },
	{ "g_sky", GL46_FAMILY_GENERIC },
	{ "g_sunbeams", GL46_FAMILY_GENERIC },
	{ "g_texturize", GL46_FAMILY_GENERIC },
	{ "hsl_filmgrain_pass1", GL46_FAMILY_GENERIC },
	{ "hsl_filmgrain_pass2", GL46_FAMILY_GENERIC },
	{ "pyro_vision", GL46_FAMILY_GENERIC },
	{ "sfm_blurfilterx_shader", GL46_FAMILY_GENERIC },
	{ "sfm_blurfiltery_shader", GL46_FAMILY_GENERIC },
	{ "sfm_downsample_shader", GL46_FAMILY_GENERIC },
	{ "sfm_integercombine_shader", GL46_FAMILY_GENERIC },
	{ "showz", GL46_FAMILY_GENERIC },
	{ "vr_distort_hud", GL46_FAMILY_GENERIC },
	{ "vr_distort_texture", GL46_FAMILY_GENERIC },
};

GL46ShaderFamily_t GL46_GetProgramFamily( GL46ShaderFamily_t family )
{
	return ( family >= 0 && family < GL46_FAMILY_COUNT ) ? s_programFamily[family] : GL46_FAMILY_GENERIC;
}

uint32 GL46_GetFamilyVariantMask( GL46ShaderFamily_t family )
{
	return ( family >= 0 && family < GL46_FAMILY_COUNT ) ? s_familyMasks[family] : 0;
}

const char *GL46_GetShaderFamilyName( GL46ShaderFamily_t family )
{
	return ( family >= 0 && family < GL46_FAMILY_COUNT ) ? s_familyNames[family] : s_familyNames[GL46_FAMILY_GENERIC];
}

GL46ShaderFamily_t GL46_GetShaderFamily( const char *pShaderName )
{
	if ( !pShaderName || !pShaderName[0] )
		return GL46_FAMILY_GENERIC;
	for ( int i = 0; i < ARRAYSIZE( s_defaultShaders ); ++i )
	{
		if ( !V_stricmp( s_defaultShaders[i].pName, pShaderName ) )
			return s_defaultShaders[i].family;
	}

	// A shader the table does not know (a mod's own, or a newer one): go by
	// what it is called, and otherwise leave it to the generic program.
	if ( V_stristr( pShaderName, "lightmapped" ) )
		return GL46_FAMILY_LIGHTMAPPED;
	if ( V_stristr( pShaderName, "vertexlit" ) || V_stristr( pShaderName, "skin" ) )
		return GL46_FAMILY_VERTEXLIT;
	if ( V_stristr( pShaderName, "twotexture" ) || V_stristr( pShaderName, "vertextransition" ) )
		return GL46_FAMILY_TWOTEXTURE;
	if ( V_stristr( pShaderName, "unlit" ) )
		return GL46_FAMILY_UNLIT;
	if ( !V_strnicmp( pShaderName, "sky", 3 ) )
		return GL46_FAMILY_SKY;
	if ( V_stristr( pShaderName, "sprite" ) || V_stristr( pShaderName, "particle" ) )
		return GL46_FAMILY_PARTICLE;
	if ( !V_strnicmp( pShaderName, "water", 5 ) )
		return GL46_FAMILY_WATER;
	if ( V_stristr( pShaderName, "refract" ) )
		return GL46_FAMILY_REFRACT;
	if ( !V_strnicmp( pShaderName, "eye", 3 ) )
		return GL46_FAMILY_EYE;
	if ( V_stristr( pShaderName, "screenspace" ) )
		return GL46_FAMILY_SCREENSPACE;
	return GL46_FAMILY_GENERIC;
}

int GL46_GetDefaultShaderCount( void )
{
	return ARRAYSIZE( s_defaultShaders );
}

const char *GL46_GetDefaultShaderName( int index )
{
	return ( index >= 0 && index < ARRAYSIZE( s_defaultShaders ) ) ? s_defaultShaders[index].pName : "";
}

GL46ShaderFamily_t GL46_GetDefaultShaderFamily( int index )
{
	return ( index >= 0 && index < ARRAYSIZE( s_defaultShaders ) ) ? s_defaultShaders[index].family : GL46_FAMILY_GENERIC;
}

uint32 GL46_GetSourceVariantMask( const char *pSource )
{
	// Only preprocessor tests count: a variant that a source merely mentions
	// in a comment, or whose uniform it shares a name with, costs nothing.
	static const char *const prefixes[] = { "#ifdef", "#ifndef" };
	const size_t nLength = pSource ? strlen( pSource ) : 0;
	uint32 nMask = 0;
	for ( int i = 0; i < ARRAYSIZE( s_variants ); ++i )
	{
		const size_t nNameLength = strlen( s_variants[i].pName );
		const char *p = pSource;
		while ( p && (size_t)( p - pSource ) < nLength )
		{
			p = strchr( p, s_variants[i].pName[0] );
			if ( !p )
				break;
			const size_t nOffset = (size_t)( p - pSource );
			if ( nOffset + nNameLength > nLength || V_strnicmp( p, s_variants[i].pName, nNameLength ) != 0 )
			{
				++p;
				continue;
			}
			const char cAfter = p[nNameLength];
			const bool bWordEnd = cAfter == 0 || cAfter == ' ' || cAfter == '\t' || cAfter == '\r' || cAfter == '\n' ||
								  cAfter == ')' || cAfter == '(' || cAfter == '&';
			if ( !bWordEnd )
			{
				++p;
				continue;
			}
			const char *pBefore = p;
			while ( pBefore > pSource && ( pBefore[-1] == ' ' || pBefore[-1] == '\t' ) )
				--pBefore;
			bool bTest = false;
			for ( int j = 0; j < ARRAYSIZE( prefixes ) && !bTest; ++j )
			{
				const size_t nPrefixLength = strlen( prefixes[j] );
				if ( (size_t)( pBefore - pSource ) >= nPrefixLength &&
					 V_strnicmp( pBefore - nPrefixLength, prefixes[j], nPrefixLength ) == 0 )
					bTest = true;
			}
			// "#if defined( NAME )" and its "#elif" form.
			if ( !bTest && pBefore > pSource && pBefore[-1] == '(' )
			{
				const char *pOpen = pBefore - 1;
				while ( pOpen > pSource && ( pOpen[-1] == ' ' || pOpen[-1] == '\t' ) )
					--pOpen;
				bTest = (size_t)( pOpen - pSource ) >= 7 && V_strnicmp( pOpen - 7, "defined", 7 ) == 0;
			}
			if ( bTest )
			{
				nMask |= s_variants[i].nBit;
				break;
			}
			++p;
		}
	}
	return nMask;
}

//-----------------------------------------------------------------------------
// The GLSL
//
// A fragment source is put together from what its family can do: the samplers
// and the helpers of a feature are only in the files of the families that use
// it, so that a source tests exactly the features its draws can ask for.
//-----------------------------------------------------------------------------
static const char *const s_uniforms = R"GLSL(
// Per-draw constants, the DrawConstants layout of shaderapigl_runtime.cpp.
layout(std140,binding=15) uniform DrawData
{
	mat4 mvp;
	mat4 model;
	vec4 modulation;	// color and alpha modulation of the draw
	vec4 parameters;	// x: alpha test reference (-1 = off), y: use the vertex color, z: lightmapped, w: use the vertex alpha
	vec4 uvS;			// base texture transform, first row
	vec4 uvT;			// base texture transform, second row
	vec4 lighting;		// x: lightmap scale, y: encode the output as sRGB, z: the base texture is a render target (flip V)
	vec4 extra;			// y: the vertex color is static lighting
	vec4 toneMapping;	// x: linear tone-map scale, y: HDR is active
	mat4 worldToShadow;	// flashlight shadow projection
	vec4 flashlightPos;
	vec4 flashlightColor;
	vec4 flashlightAtten;
	vec4 flashlightFlags;
	vec4 flashlightNoise;
	vec4 ambient[6];	// ambient cube: +X -X +Y -Y +Z -Z
	vec4 lights[20];	// four local lights, five rows each
	vec4 selfIllum;		// rgb: self-illumination color, a: multiply it by the base texture
	vec4 detail;		// x: detail scale, y: detail blend mode, z: detail blend factor, w: bump scale
	vec4 envmap;		// rgb: envmap tint, a: 0 = even reflection, 1 = grazing angles only
	vec4 phong;			// x: exponent, y: boost, z: fresnel range start, w: fresnel range end
	vec4 phongTint;		// rgb: specular tint, a: specular amount when the surface faces the viewer
	vec4 fogParams;		// x: start, y: end, z: maximum density, w: 1 = range fog, 2 = below the fog plane
	vec4 fogColor;		// rgb: fog color, a: height of the fog plane
	vec4 cameraPos;		// xyz: the eye, in world space, w: the projection is perspective
};
)GLSL";

static std::string MakeHeader( GL46ShaderFamily_t family, const char *pStage )
{
	std::string text = "#version 460 core\n";
	text += "// ---------------------------------------------------------------------------\n";
	text += "// HL2SB default shader pack: the ";
	text += GL46_GetShaderFamilyName( family );
	text += " program, ";
	text += pStage;
	text += " stage.\n";
	text += "//\n";
	text += "// The renderer inserts one \"#define <FEATURE> 1\" line after the #version\n";
	text += "// line for every feature a draw uses.  ";
	const bool bVertex = !V_stricmp( pStage, "vertex" );
	if ( bVertex )
	{
		// The vertex stage hands the same inputs on whatever the variant.
		text += "This stage tests none of them: it is\n// the same for every variant.\n";
	}
	else
	{
		text += "This program tests:\n";
		const uint32 nMask = GL46_GetFamilyVariantMask( family );
		bool bAny = false;
		for ( int i = 0; i < GL46_GetVariantCount(); ++i )
		{
			if ( nMask & GL46_GetVariantBit( i ) )
			{
				text += "//   ";
				text += GL46_GetVariantName( i );
				text += "  -- ";
				text += GL46_GetVariantDescription( i );
				text += "\n";
				bAny = true;
			}
		}
		if ( !bAny )
			text += "//   (none: the uniforms alone say what to do)\n";
	}
	text += "// Everything else (alpha test, tone mapping, texture transforms, ...) is a\n";
	text += "// uniform and changes without a new program.\n";
	text += "// ---------------------------------------------------------------------------\n";
	return text;
}

// The vertex stage of every family but Generic: it only places the vertex and
// hands the interpolated inputs on, so that lighting can be done per pixel.
static const char *const s_vertexBody = R"GLSL(
layout(location=0) in vec3 position;
layout(location=1) in vec3 normal;
layout(location=2) in vec2 uv;
layout(location=3) in vec2 lightUV;
layout(location=4) in vec4 color;

out vec2 texUV;
out vec2 lmUV;
out vec4 vertexColor;
out vec3 worldPosW;
out vec3 worldNormalW;

void main()
{
	gl_Position = mvp * vec4(position, 1.0);
	texUV = vec2(dot(vec4(uv, 0.0, 1.0), uvS), dot(vec4(uv, 0.0, 1.0), uvT));
	lmUV = lightUV;
	vertexColor = color;
	// Skinned vertices arrive in world space already; the model matrix is
	// identity for them.
	worldPosW = (model * vec4(position, 1.0)).xyz;
	worldNormalW = mat3(model) * normal;
}
)GLSL";

static const char *const s_fragmentStart = R"GLSL(
layout(location=0) out vec4 fragment;

in vec2 texUV;
in vec2 lmUV;
in vec4 vertexColor;
in vec3 worldPosW;
in vec3 worldNormalW;

layout(binding=0) uniform sampler2D baseTexture;
)GLSL";

// The samplers a feature adds, and the variant that makes a program declare
// them.  baseTexture at binding 0 is always there.
static const struct
{
	uint32 nBit;
	const char *pType;
	const char *pName;
	int nBinding;
} s_samplers[] =
{
	{ GL46_V_LIGHTMAP, "sampler2D", "lightmapTexture", 1 },
	{ GL46_V_FLASHLIGHT, "sampler2D", "flashlightTexture", 2 },
	{ GL46_V_FLASHLIGHT, "sampler2D", "shadowDepthTexture", 3 },
	{ GL46_V_FLASHLIGHT, "sampler2D", "shadowNoiseTexture", 4 },
	{ GL46_V_BUMPMAP, "sampler2D", "bumpTexture", 5 },
	{ GL46_V_DETAIL, "sampler2D", "detailTexture", 6 },
	{ GL46_V_ENVMAP, "samplerCube", "envmapTexture", 7 },
	{ GL46_V_SELFILLUM_TEXTURE, "sampler2D", "selfIllumTexture", 8 },
	{ GL46_V_MASK, "sampler2D", "maskTexture", 9 },
	{ GL46_V_TEXTURE2, "sampler2D", "texture2", 10 },
	{ GL46_V_TEXTURE3, "sampler2D", "texture3", 11 },
};

static void AddSamplers( std::string &fragment, uint32 nMask )
{
	char line[160];
	for ( int i = 0; i < ARRAYSIZE( s_samplers ); ++i )
	{
		if ( !( nMask & s_samplers[i].nBit ) )
			continue;
		// The variant name of a sampler is the feature it belongs to.
		int nVariant = 0;
		while ( GL46_GetVariantBit( nVariant ) != s_samplers[i].nBit )
			++nVariant;
		V_snprintf( line, sizeof( line ), "#ifdef %s\nlayout(binding=%d) uniform %s %s;\n#endif\n",
					GL46_GetVariantName( nVariant ), s_samplers[i].nBinding, s_samplers[i].pType, s_samplers[i].pName );
		fragment += line;
	}
}

static const char *const s_fragmentEnd = R"GLSL(
vec3 encodeSRGB(vec3 linearColor)
{
	vec3 x = max(linearColor, vec3(0.0));
	return mix(12.92 * x, 1.055 * pow(x, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), x));
}

vec2 BaseUV()
{
	// GL renders targets bottom-up; flip V when sampling one so the engine's
	// top-left texture convention still holds.
	return lighting.z > 0.5 ? vec2(texUV.x, 1.0 - texUV.y) : texUV;
}
)GLSL";

static const char *const s_fog = R"GLSL(
#ifdef FOG
// The fog of the DX9 shaders.  Range fog squares its factor, which brings the
// middle of the range closer to what the hardware fog did, and the fog below a
// plane (under water) takes the share of the view ray that is under the plane.
// A perspective projection gives the eye depth from the interpolated
// clip-space w; an orthographic one makes it 1, which is before any fog start.
float FogFactor()
{
	float depth = 1.0 / gl_FragCoord.w;
	if (fogParams.w > 1.5)
	{
		float under = clamp((fogColor.a - worldPosW.z) / max(cameraPos.z - worldPosW.z, 1e-5), 0.0, 1.0);
		return clamp(under * depth / max(fogParams.y - fogParams.x, 1e-5), 0.0, 1.0);
	}
	float factor = clamp(min(fogParams.z, (depth - fogParams.x) / max(fogParams.y - fogParams.x, 1e-5)), 0.0, 1.0);
	return factor * factor;
}

vec3 ApplyFog(vec3 color)
{
	return mix(color, fogColor.rgb, FogFactor());
}
#endif
)GLSL";

static const char *const s_flashlight = R"GLSL(
#ifdef FLASHLIGHT
// Poisson disc from common_flashlight_fxc.h; the noise texture supplies a per
// screen-cell rotation so the 8-tap kernel does not band.
const vec2 poisson[8] = vec2[8](vec2(0.3475,0.0042),vec2(0.8806,0.3430),vec2(-0.0041,-0.6197),vec2(0.0472,0.4964),vec2(-0.3730,0.0874),vec2(-0.9217,-0.3177),vec2(-0.6289,0.7388),vec2(0.5744,-0.7741));

float FlashlightShadow(vec3 projCoords)
{
	float objDepth = min(projCoords.z, 0.99999) - flashlightNoise.z;
	vec2 noise = texture(shadowNoiseTexture, gl_FragCoord.xy * (1.0 / 32.0) + flashlightNoise.xy).xy * 2.0 - vec2(1.0);
	float scale = flashlightFlags.z;
	vec2 top = noise * scale;
	vec2 bottom = vec2(-noise.y, noise.x) * scale;
	float accum = 0.0;
	for (int i = 0; i < 8; ++i)
	{
		vec2 tap = vec2(dot(top, poisson[i]), dot(bottom, poisson[i])) + projCoords.xy;
		accum += texture(shadowDepthTexture, tap).r > objDepth ? 1.0 : 0.0;
	}
	return accum / 8.0;
}

// The projected flashlight: spot cookie, distance falloff, Lambert and, with
// shadows on, the filtered depth comparison.
vec3 FlashlightLighting(vec3 worldPos, vec3 worldNormal, vec3 albedo)
{
	if (flashlightFlags.x < 0.5)
		return vec3(0.0);
	vec4 proj = worldToShadow * vec4(worldPos, 1.0);
	vec3 p = proj.xyz / proj.w;
	if (p.x < 0.0 || p.x > 1.0 || p.y < 0.0 || p.y > 1.0 || p.z < 0.0 || p.z > 1.0)
		return vec3(0.0);
	vec3 spot = texture(flashlightTexture, p.xy).rgb;
	vec3 delta = flashlightPos.xyz - worldPos;
	float dist = length(delta);
	vec3 L = delta / max(dist, 1e-5);
	// Fade the light out towards its far plane.
	float endFalloff = clamp((flashlightAtten.w - dist) / (0.4 * flashlightAtten.w + 1e-6), 0.0, 1.0);
	float inv = 1.0 / max(dist, 1e-5);
	float atten = clamp(flashlightAtten.x + flashlightAtten.y * inv + flashlightAtten.z * inv * inv, 0.0, 1.0);
	float lambert = clamp(dot(L, normalize(worldNormal)), 0.0, 1.0);
	float shadow = 1.0;
	if (flashlightFlags.y > 0.5)
	{
		float filtered = FlashlightShadow(p);
		float blended = mix(filtered, 1.0, flashlightFlags.w);
		shadow = clamp(mix(blended, filtered, atten), 0.0, 1.0);
	}
	return albedo * spot * flashlightColor.rgb * (atten * lambert * endFalloff * shadow);
}
#endif
)GLSL";

static const char *const s_bumpmap = R"GLSL(
#ifdef BUMPMAP
// Bump mapping without tangents in the vertex format: the tangent frame is
// rebuilt per pixel from how position and texture coordinates change across
// the screen, which also gets mirrored UVs right.  A Source normal map has
// red pointing along +U and green pointing "up", along -V.
vec3 BumpedNormal(vec3 N, vec2 uv)
{
	vec3 dpdx = dFdx(worldPosW);
	vec3 dpdy = dFdy(worldPosW);
	vec3 r1 = cross(dpdy, N);
	vec3 r2 = cross(N, dpdx);
	float det = dot(dpdx, r1);
	vec2 duvdx = dFdx(uv);
	vec2 duvdy = dFdy(uv);
	vec3 n = texture(bumpTexture, uv).xyz * 2.0 - 1.0;
	vec2 slope = vec2(-n.x, n.y) * detail.w;
	vec2 grad = sign(det) * (slope.x * duvdx + slope.y * duvdy);
	return normalize(abs(det) * N - grad.x * r1 - grad.y * r2);
}
#endif
)GLSL";

static const char *const s_detail = R"GLSL(
#ifdef DETAIL
vec3 ApplyDetail(vec3 color, vec2 uv)
{
	vec4 d = texture(detailTexture, uv);
	float mode = floor(detail.y + 0.5);
	if (mode < 0.5)
		color *= d.rgb * 2.0;										// mod2x
	else if (mode < 1.5)
		color += d.rgb;												// additive
	else if (mode < 2.5)
		color = mix(color, d.rgb * 2.0, d.a);						// the detail covers where its alpha is set
	else
		color *= mix(vec3(1.0), d.rgb * 2.0, clamp(detail.z, 0.0, 1.0));	// mod2x, weighted by the blend factor
	return max(color, vec3(0.0));
}
#endif
)GLSL";

// The reflection, and how much of it is seen.  A family without the mask
// feature has no maskTexture sampler, so that line is only added to a source
// that can declare it.
static const char *const s_envmapStart = R"GLSL(
#ifdef ENVMAP
vec3 EnvmapColor(vec3 N, vec3 V, vec2 uv)
{
	vec3 env = texture(envmapTexture, reflect(-V, N)).rgb;
)GLSL";

static const char *const s_envmapMask = "#ifdef MASK\n\tenv *= texture(maskTexture, uv).a;\n#endif\n";

static const char *const s_envmapEnd = R"GLSL(	return env * envmap.rgb;
}

// How much of the reflection is seen: with envmap.a at 0 it is an even coat,
// at 1 it is only there at grazing angles.
float EnvmapAmount(vec3 N, vec3 V)
{
	return mix(1.0, clamp(1.0 - dot(N, V), 0.0, 1.0), envmap.a);
}
#endif
)GLSL";

static void AddEnvmap( std::string &fragment, uint32 nMask )
{
	fragment += s_envmapStart;
	if ( nMask & GL46_V_MASK )
		fragment += s_envmapMask;
	fragment += s_envmapEnd;
}

// Scene output goes through here: alpha test, fog, tone mapping and the
// output encoding, in that order.
static const char *const s_finish = R"GLSL(
vec4 FinishColor(vec4 c)
{
	if (parameters.x >= 0.0 && c.a < parameters.x)
		discard;
#ifdef FOG
	c.rgb = ApplyFog(c.rgb);
#endif
	if (toneMapping.y > 0.5)
		c.rgb *= toneMapping.x;
	if (lighting.y > 0.5)
		c.rgb = encodeSRGB(c.rgb);
	return c;
}
)GLSL";

static const char *const s_unlitFragment = R"GLSL(
void main()
{
	vec4 c = texture(baseTexture, BaseUV()) * modulation;
	c.rgb *= mix(vec3(1.0), vertexColor.rgb, parameters.y);
	c.a *= mix(1.0, vertexColor.a, parameters.w);
	fragment = FinishColor(c);
}
)GLSL";

static const char *const s_lightmappedFragment = R"GLSL(
void main()
{
	vec2 baseUV = BaseUV();
	vec4 c = texture(baseTexture, baseUV) * modulation;
	c.rgb *= mix(vec3(1.0), vertexColor.rgb, parameters.y);
	c.a *= mix(1.0, vertexColor.a, parameters.w);
	vec3 albedo = c.rgb;
#ifdef LIGHTMAP
	// Without lightmap coordinates the surface has no lightmap to be lit by.
	c.rgb *= texture(lightmapTexture, lmUV).rgb * lighting.x;
#endif
#ifdef DETAIL
	c.rgb = ApplyDetail(c.rgb, baseUV * detail.x);
#endif
#ifdef SELFILLUM
	{
		float mask = 1.0;
#ifdef SELFILLUM_TEXTURE
		mask = texture(selfIllumTexture, baseUV).r;
#endif
		c.rgb = mix(c.rgb, selfIllum.rgb * mix(vec3(1.0), albedo, selfIllum.a), mask);
	}
#endif
#if defined(ENVMAP) || defined(FLASHLIGHT)
	vec3 N = normalize(worldNormalW);
	vec3 V = normalize(cameraPos.xyz - worldPosW);
#ifdef BUMPMAP
	N = BumpedNormal(N, baseUV);
#endif
#endif
#ifdef ENVMAP
	c.rgb = mix(c.rgb, EnvmapColor(N, V, baseUV), EnvmapAmount(N, V));
#endif
#ifdef FLASHLIGHT
	c.rgb += FlashlightLighting(worldPosW, N, albedo);
#endif
	fragment = FinishColor(c);
}
)GLSL";

static const char *const s_vertexlitHelpers = R"GLSL(
// The ambient cube and the four local lights, in linear space.  The local
// lights also add their specular term when the material has phong.
vec3 s_phongExponent;

vec3 LocalLighting(vec3 N, vec3 worldPos, vec3 V, out vec3 specular)
{
	vec3 result = vec3(0.0);
	specular = vec3(0.0);
	for (int axis = 0; axis < 3; ++axis)
	{
		int face = axis * 2 + (N[axis] < 0.0 ? 1 : 0);
		result += ambient[face].rgb * N[axis] * N[axis];
	}
	// Static lighting arrives in the vertex color stream and replaces the
	// ambient term.
	if (extra.y > 0.5)
		result = pow(max(vertexColor.rgb * 2.0, vec3(0.0)), vec3(2.2));
	for (int i = 0; i < 4; ++i)
	{
		vec4 a = lights[i * 5 + 0];
		if (a.x < 0.5)
			continue;
		vec4 b = lights[i * 5 + 1];
		vec4 c = lights[i * 5 + 2];
		vec4 d = lights[i * 5 + 3];
		vec4 e = lights[i * 5 + 4];
		bool directional = (a.x > 1.5 && a.x < 2.5);
		vec3 direction = directional ? -c.xyz : (b.xyz - worldPos);
		float dist = length(direction);
		if (dist > 0.0)
			direction /= dist;
		float atten = 1.0;
		if (!directional)
		{
			if (a.y > 0.0 && dist > a.y)
				continue;
			float divisor = c.w + d.w * dist + e.w * dist * dist;
			atten = divisor > 0.0 ? 1.0 / divisor : 1.0;
		}
		if (a.x > 2.5)
		{
			float cone = -dot(direction, c.xyz);
			if (cone <= a.w)
				continue;
			float scale = max(0.0001, a.z - a.w);
			atten *= pow(clamp((cone - a.w) / scale, 0.0, 1.0), max(0.0, b.w));
		}
#ifdef HALFLAMBERT
		float diffuse = dot(direction, N) * 0.5 + 0.5;
		diffuse *= diffuse;
#else
		float diffuse = max(0.0, dot(direction, N));
#endif
		result += d.rgb * diffuse * atten;
#ifdef PHONG
		float nDotH = max(dot(N, normalize(direction + V)), 0.0);
#ifdef MASK
		vec3 amount = pow(vec3(nDotH), s_phongExponent) * d.rgb;
#else
		vec3 amount = vec3(pow(nDotH, max(phong.x, 1.0))) * d.rgb;
#endif
		specular += amount * (atten * diffuse * phong.y);
#endif
	}
	return result;
}
)GLSL";

static const char *const s_vertexlitFragment = R"GLSL(
void main()
{
	vec2 baseUV = BaseUV();
	vec4 base = texture(baseTexture, baseUV);
	vec3 albedo = base.rgb * modulation.rgb;
	// The vertex color is static lighting for some models and a tint for
	// the rest; it can only be the one or the other.
	if (extra.y < 0.5)
		albedo *= mix(vec3(1.0), vertexColor.rgb, parameters.y);
	vec4 c = vec4(albedo, base.a * modulation.a);
	c.a *= mix(1.0, vertexColor.a, parameters.w);
#ifdef DETAIL
	c.rgb = ApplyDetail(c.rgb, baseUV * detail.x);
#endif
	vec3 N = normalize(worldNormalW);
#ifdef BUMPMAP
	N = BumpedNormal(N, baseUV);
#endif
	vec3 V = normalize(cameraPos.xyz - worldPosW);
	float mask = 1.0;
#ifdef MASK
	mask = texture(maskTexture, baseUV).a;
#ifdef PHONG
	// The exponent texture gives the highlight its size (red), and its alpha
	// says where there is a highlight at all.
	s_phongExponent = exp2(2.0 + texture(maskTexture, baseUV).rgb * phong.x);
#endif
#endif
	vec3 specular;
	c.rgb *= LocalLighting(N, worldPosW, V, specular);
#ifdef PHONG
	{
		// The highlight fades where the surface faces the viewer, between the
		// two ends of the fresnel range.
		float nDotV = clamp(dot(N, V), 0.0, 1.0);
		float facing = smoothstep(phong.z, max(phong.w, phong.z + 1e-4), nDotV);
		c.rgb += specular * phongTint.rgb * (mask * mix(1.0, phongTint.a, facing));
	}
#endif
#ifdef ENVMAP
	c.rgb = mix(c.rgb, EnvmapColor(N, V, baseUV), EnvmapAmount(N, V));
#endif
#ifdef SELFILLUM
	{
		float selfIllumMask = 1.0;
#ifdef SELFILLUM_TEXTURE
		selfIllumMask = texture(selfIllumTexture, baseUV).r;
#endif
		c.rgb = mix(c.rgb, selfIllum.rgb * mix(vec3(1.0), albedo, selfIllum.a), selfIllumMask);
	}
#endif
#ifdef FLASHLIGHT
	c.rgb += FlashlightLighting(worldPosW, N, albedo);
#endif
	fragment = FinishColor(c);
}
)GLSL";

static const char *const s_twotextureFragment = R"GLSL(
void main()
{
	vec2 baseUV = BaseUV();
	vec4 c = texture(baseTexture, baseUV) * modulation;
	c.rgb *= mix(vec3(1.0), vertexColor.rgb, parameters.y);
	c.a *= mix(1.0, vertexColor.a, parameters.w);
	vec3 albedo = c.rgb;
#ifdef TEXTURE2
	vec4 second = texture(texture2, baseUV) * modulation;
	second.rgb *= mix(vec3(1.0), vertexColor.rgb, parameters.y);
#ifdef TEXTURE2_BLEND
	// A transition between two materials: the vertex alpha says which one.
	c = mix(second, c, vertexColor.a);
#else
	c *= second;
#endif
	albedo = c.rgb;
#endif
#ifdef LIGHTMAP
	c.rgb *= texture(lightmapTexture, lmUV).rgb * lighting.x;
#endif
#ifdef FLASHLIGHT
	c.rgb += FlashlightLighting(worldPosW, normalize(worldNormalW), albedo);
#endif
	fragment = FinishColor(c);
}
)GLSL";

static const char *const s_waterFragment = R"GLSL(
// Water without the reflection and refraction views of the original shader:
// the surface is its base texture, and where the material has an environment
// cubemap the view angle blends it in, as water does.
void main()
{
	vec2 baseUV = BaseUV();
	vec4 c = texture(baseTexture, baseUV) * modulation;
	c.rgb *= mix(vec3(1.0), vertexColor.rgb, parameters.y);
	c.a *= mix(1.0, vertexColor.a, parameters.w);
#ifdef ENVMAP
	vec3 N = normalize(worldNormalW);
#ifdef BUMPMAP
	N = BumpedNormal(N, baseUV);
#endif
	vec3 V = normalize(cameraPos.xyz - worldPosW);
	float facing = 1.0 - clamp(dot(N, V), 0.0, 1.0);
	float fresnel = mix(0.2, 1.0, facing * facing * facing * facing * facing);
	c.rgb = mix(c.rgb, EnvmapColor(N, V, baseUV), fresnel);
#endif
	fragment = FinishColor(c);
}
)GLSL";

static const char *const s_screenspaceFragment = R"GLSL(
// A screen-space material writes what it is given as its base texture.  With
// a second or third texture it adds them in, weighted by selfIllum and
// phongTint ($c1_x..$c1_w and $c2_x..$c2_w), as the screen space shaders of
// Garry's Mod do.
void main()
{
	vec4 c = texture(baseTexture, BaseUV()) * modulation;
	c.rgb *= mix(vec3(1.0), vertexColor.rgb, parameters.y);
	c.a *= mix(1.0, vertexColor.a, parameters.w);
#ifdef TEXTURE2
	c += texture(texture2, texUV) * selfIllum;
#endif
#ifdef TEXTURE3
	c += texture(texture3, texUV) * phongTint;
#endif
	if (parameters.x >= 0.0 && c.a < parameters.x)
		discard;
	fragment = c;
}
)GLSL";

// The program every material drew with before there were families.  It still
// backs the Generic family, so a material that fits nowhere draws as before.
static const char *const s_genericVertex = R"GLSL(#version 460 core
// ---------------------------------------------------------------------------
// HL2SB default shader pack: the Generic program, vertex stage.
// One program for every case, so that a material this set knows nothing about
// still draws: the uniforms alone say what to do.
// ---------------------------------------------------------------------------
layout(location=0) in vec3 position; layout(location=1) in vec3 normal;
layout(location=2) in vec2 uv; layout(location=3) in vec2 lightUV; layout(location=4) in vec4 color;
layout(std140,binding=15) uniform DrawData { mat4 mvp; mat4 model; vec4 modulation; vec4 parameters; vec4 uvS; vec4 uvT; vec4 lighting; vec4 extra; vec4 toneMapping; mat4 worldToShadow; vec4 flashlightPos; vec4 flashlightColor; vec4 flashlightAtten; vec4 flashlightFlags; vec4 flashlightNoise; vec4 ambient[6]; vec4 lights[20]; vec4 selfIllum; vec4 detail; vec4 envmap; vec4 phong; vec4 phongTint; vec4 fogParams; vec4 fogColor; vec4 cameraPos; };
out vec2 texUV; out vec2 lmUV; out vec4 vertexColor; out vec3 worldPosW; out vec3 worldNormalW;
vec3 ComputeLighting(vec3 normalIn, vec3 vertexRGB)
{
	vec3 n = mat3(model) * normalIn;
	float len = length(n);
	if (len > 0.0) n /= len;
	vec3 result = vec3(0.0);
	for (int axis = 0; axis < 3; ++axis)
	{
		int face = axis * 2 + (n[axis] < 0.0 ? 1 : 0);
		result += ambient[face].rgb * n[axis] * n[axis];
	}
	if (extra.y > 0.5)
		result = pow(max(vertexRGB * 2.0, vec3(0.0)), vec3(2.2));
	vec3 worldPos = (model * vec4(position, 1.0)).xyz;
	for (int i = 0; i < 4; ++i)
	{
		vec4 a = lights[i * 5 + 0];
		if (a.x < 0.5) continue;
		vec4 b = lights[i * 5 + 1];
		vec4 c = lights[i * 5 + 2];
		vec4 d = lights[i * 5 + 3];
		vec4 e = lights[i * 5 + 4];
		bool directional = (a.x > 1.5 && a.x < 2.5);
		vec3 direction = directional ? -c.xyz : (b.xyz - worldPos);
		float dist = length(direction);
		if (dist > 0.0) direction /= dist;
		float atten = 1.0;
		if (!directional)
		{
			if (a.y > 0.0 && dist > a.y) continue;
			float divisor = c.w + d.w * dist + e.w * dist * dist;
			atten = divisor > 0.0 ? 1.0 / divisor : 1.0;
		}
		if (a.x > 2.5)
		{
			float cone = -dot(direction, c.xyz);
			if (cone <= a.w) continue;
			float scale = max(0.0001, a.z - a.w);
			atten *= pow(clamp((cone - a.w) / scale, 0.0, 1.0), max(0.0, b.w));
		}
		float diffuse = max(0.0, dot(direction, n));
		result += d.rgb * diffuse * atten;
	}
	return result;
}
void main(){ gl_Position=mvp*vec4(position,1); texUV=vec2(dot(vec4(uv,0,1),uvS),dot(vec4(uv,0,1),uvT)); lmUV=lightUV; vec4 c=color; if(extra.x>0.5)c.rgb=ComputeLighting(normal,color.rgb); vertexColor=c; worldPosW=(model*vec4(position,1)).xyz; worldNormalW=mat3(model)*normal; }
)GLSL";

static const char *const s_genericFragment = R"GLSL(#version 460 core
// ---------------------------------------------------------------------------
// HL2SB default shader pack: the Generic program, fragment stage.
// Vertex lighting is decided by extra.x; lightmapping by parameters.z.
// ---------------------------------------------------------------------------
layout(binding=0) uniform sampler2D baseTexture; layout(binding=1) uniform sampler2D lightmapTexture;
layout(binding=2) uniform sampler2D flashlightTexture; layout(binding=3) uniform sampler2D shadowDepthTexture; layout(binding=4) uniform sampler2D shadowNoiseTexture;
layout(std140,binding=15) uniform DrawData { mat4 mvp; mat4 model; vec4 modulation; vec4 parameters; vec4 uvS; vec4 uvT; vec4 lighting; vec4 extra; vec4 toneMapping; mat4 worldToShadow; vec4 flashlightPos; vec4 flashlightColor; vec4 flashlightAtten; vec4 flashlightFlags; vec4 flashlightNoise; vec4 ambient[6]; vec4 lights[20]; vec4 selfIllum; vec4 detail; vec4 envmap; vec4 phong; vec4 phongTint; vec4 fogParams; vec4 fogColor; vec4 cameraPos; };
in vec2 texUV; in vec2 lmUV; in vec4 vertexColor; in vec3 worldPosW; in vec3 worldNormalW; layout(location=0) out vec4 fragment;
vec3 encodeSRGB(vec3 linearColor){ vec3 x=max(linearColor,vec3(0)); return mix(12.92*x,1.055*pow(x,vec3(1.0/2.4))-0.055,step(vec3(0.0031308),x)); }
const vec2 poisson[8] = vec2[8](vec2(0.3475,0.0042),vec2(0.8806,0.3430),vec2(-0.0041,-0.6197),vec2(0.0472,0.4964),vec2(-0.3730,0.0874),vec2(-0.9217,-0.3177),vec2(-0.6289,0.7388),vec2(0.5744,-0.7741));
float FlashlightShadow(vec3 projCoords)
{
	float objDepth = min(projCoords.z, 0.99999) - flashlightNoise.z;
	vec2 noise = texture(shadowNoiseTexture, gl_FragCoord.xy*(1.0/32.0)+flashlightNoise.xy).xy*2.0-vec2(1.0);
	float scale = flashlightFlags.z;
	vec2 top = noise*scale;
	vec2 bottom = vec2(-noise.y,noise.x)*scale;
	float accum = 0.0;
	for (int i = 0; i < 8; ++i)
	{
		vec2 tap = vec2(dot(top,poisson[i]),dot(bottom,poisson[i])) + projCoords.xy;
		accum += texture(shadowDepthTexture,tap).r > objDepth ? 1.0 : 0.0;
	}
	return accum/8.0;
}
vec3 FlashlightLighting(vec3 worldPos, vec3 worldNormal, vec3 albedo)
{
	if (flashlightFlags.x < 0.5) return vec3(0.0);
	vec4 proj = worldToShadow*vec4(worldPos,1.0);
	vec3 p = proj.xyz/proj.w;
	if (p.x<0.0||p.x>1.0||p.y<0.0||p.y>1.0||p.z<0.0||p.z>1.0) return vec3(0.0);
	vec3 spot = texture(flashlightTexture,p.xy).rgb;
	vec3 delta = flashlightPos.xyz-worldPos;
	float dist = length(delta);
	vec3 L = delta/max(dist,1e-5);
	float endFalloff = clamp((flashlightAtten.w-dist)/(0.4*flashlightAtten.w+1e-6),0.0,1.0);
	float inv = 1.0/max(dist,1e-5);
	float atten = clamp(flashlightAtten.x+flashlightAtten.y*inv+flashlightAtten.z*inv*inv,0.0,1.0);
	float lambert = clamp(dot(L,normalize(worldNormal)),0.0,1.0);
	float shadow = 1.0;
	if (flashlightFlags.y > 0.5)
	{
		float filtered = FlashlightShadow(p);
		float blended = mix(filtered,1.0,flashlightFlags.w);
		shadow = clamp(mix(blended,filtered,atten),0.0,1.0);
	}
	return albedo*spot*flashlightColor.rgb*(atten*lambert*endFalloff*shadow);
}
void main(){ vec2 baseUV=texUV; if(lighting.z>0.5)baseUV.y=1.0-baseUV.y; vec4 c=texture(baseTexture,baseUV)*modulation; vec3 albedo=c.rgb; c.rgb*=mix(vec3(1),vertexColor.rgb,parameters.y); c.a*=mix(1.0,vertexColor.a,parameters.w); if(parameters.z>0.5)c.rgb*=texture(lightmapTexture,lmUV).rgb*lighting.x; if(parameters.x>=0 && c.a<parameters.x)discard; if(flashlightFlags.x>0.5 && (parameters.z>0.5 || extra.x>0.5)) c.rgb+=FlashlightLighting(worldPosW,worldNormalW,albedo); if(toneMapping.y>0.5)c.rgb*=toneMapping.x; if(lighting.y>0.5)c.rgb=encodeSRGB(c.rgb); fragment=c; }
)GLSL";

static std::string s_sources[GL46_FAMILY_COUNT][2];
static bool s_bSourcesBuilt = false;

static void BuildSources( void )
{
	if ( s_bSourcesBuilt )
		return;
	s_bSourcesBuilt = true;

	for ( int family = 0; family < GL46_FAMILY_COUNT; ++family )
	{
		// Families that share a program are fed by it the same way.
		const GL46ShaderFamily_t program = GL46_GetProgramFamily( (GL46ShaderFamily_t)family );
		if ( program == GL46_FAMILY_GENERIC )
			continue;	// its sources are fixed above
		const uint32 nMask = GL46_GetFamilyVariantMask( program );
		s_sources[family][0] = MakeHeader( program, "vertex" );
		s_sources[family][0] += s_uniforms;
		s_sources[family][0] += s_vertexBody;

		std::string &fragment = s_sources[family][1];
		fragment = MakeHeader( program, "fragment" );
		fragment += s_uniforms;
		fragment += s_fragmentStart;
		AddSamplers( fragment, nMask );
		fragment += s_fragmentEnd;
		if ( nMask & GL46_V_FOG )
			fragment += s_fog;
		if ( nMask & GL46_V_FLASHLIGHT )
			fragment += s_flashlight;
		if ( nMask & GL46_V_BUMPMAP )
			fragment += s_bumpmap;
		if ( nMask & GL46_V_DETAIL )
			fragment += s_detail;
		if ( nMask & GL46_V_ENVMAP )
			AddEnvmap( fragment, nMask );
		switch ( program )
		{
			case GL46_FAMILY_UNLIT:
				fragment += s_finish;
				fragment += s_unlitFragment;
				break;
			case GL46_FAMILY_LIGHTMAPPED:
				fragment += s_finish;
				fragment += s_lightmappedFragment;
				break;
			case GL46_FAMILY_VERTEXLIT:
				fragment += s_finish;
				fragment += s_vertexlitHelpers;
				fragment += s_vertexlitFragment;
				break;
			case GL46_FAMILY_TWOTEXTURE:
				fragment += s_finish;
				fragment += s_twotextureFragment;
				break;
			case GL46_FAMILY_WATER:
				fragment += s_finish;
				fragment += s_waterFragment;
				break;
			case GL46_FAMILY_SCREENSPACE:
				// No fog, tone mapping or output encoding: what comes in goes out.
				fragment += s_screenspaceFragment;
				break;
			default:
				break;
		}
	}
}

const char *GL46_GetFamilySource( GL46ShaderFamily_t family, bool bVertex )
{
	BuildSources();
	family = GL46_GetProgramFamily( family );
	if ( family == GL46_FAMILY_GENERIC )
		return bVertex ? s_genericVertex : s_genericFragment;
	return s_sources[family][bVertex ? 0 : 1].c_str();
}
