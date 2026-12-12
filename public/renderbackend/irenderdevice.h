//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: API-neutral render device contract.
//
//          The engine records one immutable frame packet (RenderFrame_t) per
//          frame and hands it to IRenderDevice.  The backend is free to
//          reorder draws, cache pipeline objects and record command buffers,
//          because the packet never changes once RenderFrame is called.
//
//          Current backends: OpenGL 4.6 (renderbackend/renderdevicegl.cpp)
//          and a validating null device (renderbackend/renderdevicenull.cpp).
//
//===========================================================================//

#ifndef IRENDERDEVICE_H
#define IRENDERDEVICE_H
#ifdef _WIN32
#pragma once
#endif

#include "tier0/platform.h"
#include "tier0/basetypes.h"
#include "mathlib/vector.h"
#include "mathlib/vmatrix.h"
#include "interface.h"

#include <string.h>

// Bump when the layout of any structure below or the vtable order changes.
#define RENDER_DEVICE_INTERFACE_VERSION		"RenderDevice001"
#define RENDER_DEVICE_FACTORY_VERSION		"RenderDeviceFactory001"

//-----------------------------------------------------------------------------
// Hard limits.  Generous but fixed so the frame packet can live in a pool.
//-----------------------------------------------------------------------------
enum
{
	RD_MAX_COLOR_TARGETS		= 4,
	RD_MAX_VERTEX_BUFFERS		= 4,
	RD_MAX_VERTEX_ELEMENTS		= 16,
	RD_MAX_SHADER_STAGES		= 2,	// vertex, pixel
	RD_MAX_FRAME_PASSES			= 64,
	RD_MAX_FRAME_DRAWS			= 16384,
	RD_MAX_FRAME_BINDINGS		= 65536,
	RD_MAX_FRAME_UPLOADS		= 4096,
	RD_MAX_FRAME_PUSHCONST_BYTES= 4 * 1024 * 1024,
	RD_MAX_TEXTURE_BINDINGS		= 16,	// per stage
};

//-----------------------------------------------------------------------------
// Resource handles.  Generation-tagged so a destroyed handle can never alias a
// freshly created one, and type-tagged so Destroy() cannot release the wrong
// resource when two tables happen to share an index.  A handle with a zero
// generation is always invalid.
//-----------------------------------------------------------------------------
struct RenderHandle_t
{
	uint32	m_nIndex;
	uint32	m_nGeneration;
	uint32	m_nType;			// RenderResourceType_t, or 0xFFFFFFFF when invalid
};

inline bool RenderHandle_IsValid( RenderHandle_t h )	{ return h.m_nGeneration != 0; }
inline bool RenderHandle_Equals( RenderHandle_t a, RenderHandle_t b )
{
	return a.m_nIndex == b.m_nIndex && a.m_nGeneration == b.m_nGeneration && a.m_nType == b.m_nType;
}
inline RenderHandle_t RenderHandle_Invalid()
{
	RenderHandle_t h;
	h.m_nIndex = 0;
	h.m_nGeneration = 0;
	h.m_nType = 0xFFFFFFFF;
	return h;
}

enum RenderResourceType_t
{
	RENDER_RESOURCE_BUFFER = 0,
	RENDER_RESOURCE_TEXTURE,
	RENDER_RESOURCE_SHADER,
	RENDER_RESOURCE_VERTEX_LAYOUT,
	RENDER_RESOURCE_PIPELINE,		// created lazily by the backend from a key
	RENDER_RESOURCE_TYPE_COUNT
};


//-----------------------------------------------------------------------------
// Data formats.  Deliberately mirrors ImageFormat where it matters, but stays
// independent so this header does not drag in the whole bitmap library.
//-----------------------------------------------------------------------------
enum RenderFormat_t
{
	RENDER_FORMAT_UNKNOWN = 0,

	// Vertex / index
	RENDER_FORMAT_R32_FLOAT,
	RENDER_FORMAT_RG32_FLOAT,
	RENDER_FORMAT_RGB32_FLOAT,
	RENDER_FORMAT_RGBA32_FLOAT,
	RENDER_FORMAT_RGBA8_UNORM,
	RENDER_FORMAT_RGBA8_SRGB,
	RENDER_FORMAT_UINT16,
	RENDER_FORMAT_UINT32,

	// Depth
	RENDER_FORMAT_D16,
	RENDER_FORMAT_D24S8,
	RENDER_FORMAT_D32F,

	// Compressed (texture only)
	RENDER_FORMAT_BC1,
	RENDER_FORMAT_BC2,
	RENDER_FORMAT_BC3,
	RENDER_FORMAT_BC6H,
	RENDER_FORMAT_BC7,

	RENDER_FORMAT_COUNT
};

//-----------------------------------------------------------------------------
// Primitive topology
//-----------------------------------------------------------------------------
enum RenderPrimitiveType_t
{
	RENDER_PRIM_POINTS = 0,
	RENDER_PRIM_LINES,
	RENDER_PRIM_LINE_STRIP,
	RENDER_PRIM_TRIANGLES,
	RENDER_PRIM_TRIANGLE_STRIP,
	RENDER_PRIM_TRIANGLE_FAN,

	RENDER_PRIM_COUNT
};

//-----------------------------------------------------------------------------
// Fixed function style state.  Every draw carries a complete key: the recorder
// never emits deltas, because an incomplete key would leak state between draws
// on OpenGL (and could never be turned into a Vulkan pipeline object).
//-----------------------------------------------------------------------------
enum RenderCompareFunc_t
{
	RENDER_CMP_NEVER = 0,
	RENDER_CMP_LESS,
	RENDER_CMP_EQUAL,
	RENDER_CMP_LEQUAL,
	RENDER_CMP_GREATER,
	RENDER_CMP_NOTEQUAL,
	RENDER_CMP_GEQUAL,
	RENDER_CMP_ALWAYS,

	RENDER_CMP_COUNT
};

enum RenderBlendFactor_t
{
	RENDER_BLEND_ZERO = 0,
	RENDER_BLEND_ONE,
	RENDER_BLEND_SRC_COLOR,
	RENDER_BLEND_ONE_MINUS_SRC_COLOR,
	RENDER_BLEND_DST_COLOR,
	RENDER_BLEND_ONE_MINUS_DST_COLOR,
	RENDER_BLEND_SRC_ALPHA,
	RENDER_BLEND_ONE_MINUS_SRC_ALPHA,
	RENDER_BLEND_DST_ALPHA,
	RENDER_BLEND_ONE_MINUS_DST_ALPHA,
	RENDER_BLEND_SRC_ALPHA_SATURATE,

	RENDER_BLEND_COUNT
};

enum RenderBlendOp_t
{
	RENDER_BLENDOP_ADD = 0,
	RENDER_BLENDOP_SUBTRACT,
	RENDER_BLENDOP_REV_SUBTRACT,
	RENDER_BLENDOP_MIN,
	RENDER_BLENDOP_MAX,

	RENDER_BLENDOP_COUNT
};

enum RenderCullMode_t
{
	RENDER_CULL_NONE = 0,
	RENDER_CULL_FRONT,
	RENDER_CULL_BACK,

	RENDER_CULL_COUNT
};

enum RenderFillMode_t
{
	RENDER_FILL_SOLID = 0,
	RENDER_FILL_WIREFRAME,

	RENDER_FILL_COUNT
};

//-----------------------------------------------------------------------------
// Resource binding slots.  Stage + type is the key; the backend maps this to a
// GL binding point or (later) to a Vulkan descriptor set index.
//-----------------------------------------------------------------------------
enum RenderBindingType_t
{
	RENDER_BIND_CONSTANT_BUFFER = 0,	// uniform buffer / ring slice
	RENDER_BIND_TEXTURE,				// sampled image
	RENDER_BIND_SAMPLER,				// sampler state (GL: sampler object)
	RENDER_BIND_STORAGE_BUFFER,			// SSBO / UAV (GL 4.3+)
	RENDER_BIND_VERTEX_BUFFER,

	RENDER_BIND_TYPE_COUNT
};

//-----------------------------------------------------------------------------
// Shader source languages.
//
// RENDER_SHADER_LANG_GLSL_SPIRV: the caller supplies a compiled SPIR-V blob
//   (preferred for new content).
// RENDER_SHADER_LANG_GLSL_SOURCE: the caller supplies GLSL 4.60 text.
// RENDER_SHADER_LANG_HLSL9_BYTECODE: the caller supplies stdshaders output
//   (vs_2_0/ps_2_0..ps_3_0 bytecode or assembly text).  The backend routes it
//   through the registered shader translator, which is how existing
//   materialsystem content is reused instead of rewritten.  See
//   renderbackend/rendershadertranslator.h.
//
// The GL backend can only consume GLSL, so an HLSL blob requires a translator
// to be installed.  Rendering fails loudly (not silently) when it is missing.
//-----------------------------------------------------------------------------
enum RenderShaderLang_t
{
	RENDER_SHADER_LANG_GLSL_SPIRV = 0,
	RENDER_SHADER_LANG_GLSL_SOURCE,
	RENDER_SHADER_LANG_HLSL9_BYTECODE,

	RENDER_SHADER_LANG_COUNT
};

enum RenderShaderStage_t
{
	RENDER_SHADER_STAGE_VERTEX = 0,
	RENDER_SHADER_STAGE_PIXEL,

	RENDER_SHADER_STAGE_COUNT
};

//-----------------------------------------------------------------------------
// Sampler state.  Kept inline in RenderBinding_t so a draw can be replayed
// without a second lookup.
//-----------------------------------------------------------------------------
enum RenderTexFilter_t
{
	RENDER_TEXFILTER_NEAREST = 0,
	RENDER_TEXFILTER_LINEAR,
	RENDER_TEXFILTER_NEAREST_MIPMAP,
	RENDER_TEXFILTER_LINEAR_MIPMAP,
	RENDER_TEXFILTER_ANISO_MIPMAP,

	RENDER_TEXFILTER_COUNT
};

enum RenderTexWrap_t
{
	RENDER_TEXWRAP_REPEAT = 0,
	RENDER_TEXWRAP_CLAMP,
	RENDER_TEXWRAP_CLAMP_BORDER,
	RENDER_TEXWRAP_MIRROR,

	RENDER_TEXWRAP_COUNT
};

//-----------------------------------------------------------------------------
// Buffer description
//-----------------------------------------------------------------------------
enum RenderBufferUsage_t
{
	RENDER_BUFFER_USAGE_STATIC = 0,		// written once
	RENDER_BUFFER_USAGE_DYNAMIC,		// rewritten per frame (ring slices)
	RENDER_BUFFER_USAGE_STREAM,			// written many times per frame

	RENDER_BUFFER_USAGE_COUNT
};

struct RenderBufferDesc_t
{
	const char			*m_pDebugName;
	uint32				m_nSize;			// bytes
	uint32				m_nStructureStride;	// 0 = raw buffer
	RenderBufferUsage_t	m_Usage;
	bool				m_bIndexBuffer : 1;
	bool				m_bVertexBuffer : 1;
	bool				m_bConstantBuffer : 1;
	bool				m_bStorageBuffer : 1;
	const void			*m_pInitialData;
};

//-----------------------------------------------------------------------------
// Texture description
//-----------------------------------------------------------------------------
enum RenderTextureUsage_t
{
	RENDER_TEXTURE_USAGE_STATIC = 0,	// uploaded once
	RENDER_TEXTURE_USAGE_DYNAMIC,		// uploaded per frame
	RENDER_TEXTURE_USAGE_RENDERTARGET,

	RENDER_TEXTURE_USAGE_COUNT
};

struct RenderTextureDesc_t
{
	const char				*m_pDebugName;
	RenderFormat_t			m_Format;
	uint32					m_nWidth;
	uint32					m_nHeight;
	uint32					m_nDepth;			// 1 for 2D
	uint32					m_nMipLevels;
	uint32					m_nArraySize;
	uint32					m_nSampleCount;		// 1 = no MSAA
	RenderTextureUsage_t	m_Usage;
	bool					m_bCubeMap : 1;
	bool					m_bSRGB : 1;
	bool					m_bDepthStencil : 1;
	bool					m_bRenderTarget : 1;
	bool					m_bGenerateMips : 1;
	const void				*m_pInitialData;
	uint32					m_nInitialDataSize;
};

//-----------------------------------------------------------------------------
// Shader description
//-----------------------------------------------------------------------------
struct RenderShaderDesc_t
{
	const char			*m_pDebugName;		// e.g. "VertexLitGeneric_ps20_dx90"
	const char			*m_pEntryPoint;		// HLSL entry ("main" for GLSL)
	const void			*m_pCode;			// GLSL text, SPIR-V blob, or HLSL bytecode
	uint32				m_nCodeSize;
	RenderShaderLang_t	m_Language;
	RenderShaderStage_t	m_Stage;
};

//-----------------------------------------------------------------------------
// Vertex layout
//-----------------------------------------------------------------------------
struct RenderVertexElement_t
{
	uint32			m_nStream;			// 0..RD_MAX_VERTEX_BUFFERS-1
	uint32			m_nOffset;
	RenderFormat_t	m_Format;
	uint8			m_nSlot;			// shader input location
	uint8			m_nComponentCount;
	bool			m_bPerInstance : 1;
	uint8			m_nInstanceStepRate;
};

//-----------------------------------------------------------------------------
// Pipeline key.  This is the whole graphics state for one draw, and nothing
// else.  It is compared with memcmp by the GL backend and hashed (later) into
// VkPipeline objects, so:
//   - keep it POD with no padding surprises (build it zeroed, always),
//   - never add a field that is not bindable state,
//   - treat it as immutable once the draw is in the packet.
//-----------------------------------------------------------------------------
struct RenderPipelineKey_t
{
	RenderHandle_t		m_VertexShader;		// RENDER_RESOURCE_SHADER
	RenderHandle_t		m_PixelShader;		// RENDER_RESOURCE_SHADER
	RenderHandle_t		m_VertexLayout;		// RENDER_RESOURCE_VERTEX_LAYOUT

	RenderCompareFunc_t	m_DepthFunc;
	RenderCompareFunc_t	m_AlphaFunc;
	RenderBlendFactor_t	m_SrcBlend;
	RenderBlendFactor_t	m_DstBlend;
	RenderBlendFactor_t	m_SrcBlendAlpha;
	RenderBlendFactor_t	m_DstBlendAlpha;
	RenderBlendOp_t		m_BlendOp;
	RenderBlendOp_t		m_BlendOpAlpha;
	RenderCullMode_t	m_CullMode;
	RenderFillMode_t	m_FillMode;

	float				m_AlphaRef;

	// Bit fields: 0/1 booleans, packed so the key stays small and memcmp-safe.
	uint32				m_bDepthTest : 1;
	uint32				m_bDepthWrite : 1;
	uint32				m_bDepthBias : 1;
	uint32				m_bStencilEnable : 1;

	uint32				m_bBlendEnable : 1;
	uint32				m_bSeparateAlphaBlend : 1;

	uint32				m_bAlphaTest : 1;
	uint32				m_bCullEnable : 1;
	uint32				m_bPolyOffsetLine : 1;
	uint32				m_bPolyOffsetPoint : 1;

	uint32				m_bColorWrite : 1;
	uint32				m_bAlphaWrite : 1;
	uint32				m_bSRGBWrite : 1;
	uint32				m_bAlphaToCoverage : 1;

	uint32				m_bScissorEnable : 1;
	uint32				m_bMultisampleEnable : 1;
	uint32				m_bIndependentBlend : 1;
	uint32				m_nReservedBits : 15;

	// Immediate raster state that travels with the draw so a change never
	// forces a new submission.  The scissor rectangle is stored top-left and
	// the backend flips it against the pass target height.  The stencil codes
	// match ShaderStencilFunc_t / ShaderStencilOp_t; they are only applied
	// while m_bStencilEnable is set.
	uint16				m_nScissorX, m_nScissorY, m_nScissorW, m_nScissorH;
	uint8				m_nStencilFunc;
	uint8				m_nStencilRef;
	uint8				m_nStencilReadMask;
	uint8				m_nStencilWriteMask;
	uint8				m_nStencilFail;
	uint8				m_nStencilZFail;
	uint8				m_nStencilPass;
	uint8				m_nReserved8;
};

//-----------------------------------------------------------------------------
// One bound resource.  Sampler state travels with the binding: on GL it is a
// sampler object bound next to the texture, on Vulkan it is a descriptor entry.
//-----------------------------------------------------------------------------
struct RenderBinding_t
{
	RenderHandle_t		m_Handle;			// texture / buffer
	uint32				m_nOffset;			// buffer byte offset (constant/storage)
	uint32				m_nSize;			// buffer byte range, 0 = whole

	uint8				m_nSlot;			// sampler index / UBO index / SSBO index
	uint8				m_StageMask;		// 1<<RENDER_SHADER_STAGE_*
	uint8				m_Type;				// RenderBindingType_t

	uint8				m_nFilter;			// RenderTexFilter_t
	uint8				m_nWrapU;			// RenderTexWrap_t
	uint8				m_nWrapV;
	uint8				m_nWrapW;
	uint8				m_nAniso;			// 0 or 1..16
	float				m_flLodBias;
	float				m_flBorderColor[4];
};

//-----------------------------------------------------------------------------
// Vertex buffer binding (separate pool keeps draws small)
//-----------------------------------------------------------------------------
struct RenderVertexStream_t
{
	RenderHandle_t		m_Handle;
	uint32				m_nOffset;
	uint32				m_nStride;
};

//-----------------------------------------------------------------------------
// One draw call
//-----------------------------------------------------------------------------
struct RenderDrawItem_t
{
	RenderPipelineKey_t	m_Pipeline;
	RenderPrimitiveType_t m_PrimitiveType;

	uint32				m_nFirstBinding;	// index into RenderFrame_t::m_pBindings
	uint32				m_nBindingCount;

	uint32				m_nFirstVertexStream;	// index into m_pVertexStreams
	uint32				m_nVertexStreamCount;

	RenderHandle_t		m_IndexBuffer;		// invalid = non-indexed draw
	uint32				m_nFirstIndex;
	uint32				m_nIndexCount;
	int32				m_nBaseVertex;

	uint32				m_nFirstPushConstant;	// byte offset into m_pPushConstants
	uint32				m_nPushConstantBytes;

	uint32				m_nSortKey;			// backend hint (material/state id)
	uint32				m_nUserData;		// material index / debug name index
};

//-----------------------------------------------------------------------------
// One render pass: render targets + viewport + clear + a slice of the draw list
//-----------------------------------------------------------------------------
struct RenderPassDesc_t
{
	RenderHandle_t		m_ColorTargets[RD_MAX_COLOR_TARGETS];
	RenderHandle_t		m_DepthTarget;
	uint8				m_nColorTargetCount;

	int32				m_nX, m_nY;
	int32				m_nWidth, m_nHeight;	// 0 = derive from the first color target

	float				m_ClearColor[4];
	float				m_flClearDepth;
	uint8				m_nClearStencil;

	uint32				m_bClearColor : 1;
	uint32				m_bClearDepth : 1;
	uint32				m_bClearStencil : 1;
	uint32				m_bNoDraw : 1;		// clear-only pass
	uint32				m_nPassFlags : 28;

	uint32				m_nFirstDraw;		// index into m_pDraws
	uint32				m_nDrawCount;
};

enum
{
	// Passes may be reordered / merged by the backend (no read-after-write
	// hazards between them).
	RENDER_PASS_FLAG_INDEPENDENT = 0x0001,
	// This pass only writes depth (shadow depth, prepass).
	RENDER_PASS_FLAG_DEPTH_ONLY = 0x0002,
};

//-----------------------------------------------------------------------------
// Deferred upload.  Applied in BeginFrame so nothing stalls mid-frame.
//-----------------------------------------------------------------------------
struct RenderUpload_t
{
	RenderHandle_t		m_Target;			// buffer or texture
	uint32				m_nOffset;			// byte offset (buffer) or row index
	uint32				m_nMipLevel;
	uint32				m_nArraySlice;
	uint32				m_nX, m_nY, m_nZ;
	uint32				m_nWidth, m_nHeight, m_nDepth;
	const void			*m_pData;
	uint32				m_nDataSize;
	uint32				m_nRowPitch;		// 0 = tightly packed
	bool				m_bTexture : 1;
};

//-----------------------------------------------------------------------------
// The frame packet.  One instance per frame, owned by the recorder, filled
// before BeginFrame and read-only afterwards.
//-----------------------------------------------------------------------------
struct RenderFrame_t
{
	uint64				m_nFrameNumber;
	double				m_flTime;

	// Frame constants: camera, fog, toggles.  Uploaded once in BeginFrame.
	VMatrix				m_matView;
	VMatrix				m_matProjection;
	VMatrix				m_matViewProjection;
	Vector				m_vecCameraPos;
	Vector				m_vecFogColor;
	float				m_flFogStart;
	float				m_flFogEnd;
	int32				m_nViewportWidth;
	int32				m_nViewportHeight;
	const void			*m_pFrameConstants;		// optional extra block
	uint32				m_nFrameConstantsBytes;
	uint32				m_nFrameConstantBinding;	// UBO slot for m_pFrameConstants

	// Pools.  Allocated by the recorder, sized by the *_Capacity fields.
	RenderPassDesc_t	*m_pPasses;
	uint32				m_nPassCount;
	uint32				m_nPassCapacity;

	RenderDrawItem_t	*m_pDraws;
	uint32				m_nDrawCount;
	uint32				m_nDrawCapacity;

	RenderBinding_t		*m_pBindings;
	uint32				m_nBindingCount;
	uint32				m_nBindingCapacity;

	RenderVertexStream_t *m_pVertexStreams;
	uint32				m_nVertexStreamCount;
	uint32				m_nVertexStreamCapacity;

	RenderUpload_t		*m_pUploads;
	uint32				m_nUploadCount;
	uint32				m_nUploadCapacity;

	uint8				*m_pPushConstants;
	uint32				m_nPushConstantBytes;
	uint32				m_nPushConstantCapacity;
};

// Recorder-side helpers.  Cheap enough to call every frame.
inline void RenderFrame_Reset( RenderFrame_t &frame )
{
	frame.m_nPassCount = 0;
	frame.m_nDrawCount = 0;
	frame.m_nBindingCount = 0;
	frame.m_nVertexStreamCount = 0;
	frame.m_nUploadCount = 0;
	frame.m_nPushConstantBytes = 0;
}

inline RenderPassDesc_t *RenderFrame_AddPass( RenderFrame_t &frame )
{
	if ( frame.m_nPassCount >= frame.m_nPassCapacity || !frame.m_pPasses )
		return NULL;

	RenderPassDesc_t *pPass = &frame.m_pPasses[frame.m_nPassCount++];
	memset( pPass, 0, sizeof( *pPass ) );
	pPass->m_nWidth = frame.m_nViewportWidth;
	pPass->m_nHeight = frame.m_nViewportHeight;
	pPass->m_flClearDepth = 1.0f;
	pPass->m_nFirstDraw = frame.m_nDrawCount;
	return pPass;
}

inline RenderDrawItem_t *RenderFrame_AddDraw( RenderFrame_t &frame )
{
	if ( frame.m_nDrawCount >= frame.m_nDrawCapacity || !frame.m_pDraws )
		return NULL;

	RenderDrawItem_t *pDraw = &frame.m_pDraws[frame.m_nDrawCount++];
	memset( pDraw, 0, sizeof( *pDraw ) );

	// A draw always carries a complete state key, so start from the engine's
	// default state rather than from zero (zero means "no depth test").
	RenderPipelineKey_t &key = pDraw->m_Pipeline;
	key.m_DepthFunc		= RENDER_CMP_LEQUAL;
	key.m_AlphaFunc		= RENDER_CMP_GREATER;
	key.m_SrcBlend		= RENDER_BLEND_ONE;
	key.m_DstBlend		= RENDER_BLEND_ZERO;
	key.m_SrcBlendAlpha	= RENDER_BLEND_ONE;
	key.m_DstBlendAlpha	= RENDER_BLEND_ZERO;
	key.m_BlendOp		= RENDER_BLENDOP_ADD;
	key.m_BlendOpAlpha	= RENDER_BLENDOP_ADD;
	key.m_CullMode		= RENDER_CULL_BACK;
	key.m_FillMode		= RENDER_FILL_SOLID;
	key.m_bDepthTest	= 1;
	key.m_bDepthWrite	= 1;
	key.m_bColorWrite	= 1;
	key.m_bAlphaWrite	= 1;
	key.m_bCullEnable	= 1;

	pDraw->m_PrimitiveType	= RENDER_PRIM_TRIANGLES;
	pDraw->m_IndexBuffer	= RenderHandle_Invalid();
	pDraw->m_nFirstBinding	= frame.m_nBindingCount;
	pDraw->m_nFirstVertexStream = frame.m_nVertexStreamCount;
	return pDraw;
}

inline RenderBinding_t *RenderFrame_AddBinding( RenderFrame_t &frame )
{
	if ( frame.m_nBindingCount >= frame.m_nBindingCapacity || !frame.m_pBindings )
		return NULL;

	RenderBinding_t *pBinding = &frame.m_pBindings[frame.m_nBindingCount++];
	memset( pBinding, 0, sizeof( *pBinding ) );
	pBinding->m_Handle = RenderHandle_Invalid();
	pBinding->m_nSlot = 0;
	pBinding->m_StageMask = ( 1 << RENDER_SHADER_STAGE_VERTEX ) | ( 1 << RENDER_SHADER_STAGE_PIXEL );
	pBinding->m_nFilter = RENDER_TEXFILTER_LINEAR_MIPMAP;
	pBinding->m_nWrapU = RENDER_TEXWRAP_REPEAT;
	pBinding->m_nWrapV = RENDER_TEXWRAP_REPEAT;
	pBinding->m_nWrapW = RENDER_TEXWRAP_REPEAT;
	return pBinding;
}

inline RenderVertexStream_t *RenderFrame_AddVertexStream( RenderFrame_t &frame )
{
	if ( frame.m_nVertexStreamCount >= frame.m_nVertexStreamCapacity || !frame.m_pVertexStreams )
		return NULL;

	RenderVertexStream_t *pStream = &frame.m_pVertexStreams[frame.m_nVertexStreamCount++];
	memset( pStream, 0, sizeof( *pStream ) );
	pStream->m_Handle = RenderHandle_Invalid();
	return pStream;
}

// Attaches a vertex stream to a specific draw.  Use this instead of pairing
// AddDraw/AddVertexStream by hand: the draw's range is extended in place, so the
// order of the two calls no longer matters (a hand-rolled range is the easiest
// way to produce an out-of-bounds packet).
inline RenderVertexStream_t *RenderFrame_AddDrawVertexStream( RenderFrame_t &frame, RenderDrawItem_t *pDraw )
{
	RenderVertexStream_t *pStream = RenderFrame_AddVertexStream( frame );
	if ( pStream && pDraw )
	{
		if ( pDraw->m_nVertexStreamCount == 0 )
		{
			pDraw->m_nFirstVertexStream = frame.m_nVertexStreamCount - 1;
		}
		pDraw->m_nVertexStreamCount++;
	}
	return pStream;
}

// Same contract for bindings: the draw's binding range grows with each call.
inline RenderBinding_t *RenderFrame_AddDrawBinding( RenderFrame_t &frame, RenderDrawItem_t *pDraw )
{
	RenderBinding_t *pBinding = RenderFrame_AddBinding( frame );
	if ( pBinding && pDraw )
	{
		if ( pDraw->m_nBindingCount == 0 )
		{
			pDraw->m_nFirstBinding = frame.m_nBindingCount - 1;
		}
		pDraw->m_nBindingCount++;
	}
	return pBinding;
}

// Closes a pass: every draw added since AddPass belongs to it.  Pair this with
// RenderFrame_AddPass so a recorder never has to compute draw ranges by hand.
inline void RenderFrame_ClosePass( RenderFrame_t &frame, RenderPassDesc_t *pPass )
{
	if ( pPass )
	{
		pPass->m_nDrawCount = frame.m_nDrawCount - pPass->m_nFirstDraw;
	}
}

inline RenderUpload_t *RenderFrame_AddUpload( RenderFrame_t &frame )
{
	if ( frame.m_nUploadCount >= frame.m_nUploadCapacity || !frame.m_pUploads )
		return NULL;

	RenderUpload_t *pUpload = &frame.m_pUploads[frame.m_nUploadCount++];
	memset( pUpload, 0, sizeof( *pUpload ) );
	pUpload->m_Target = RenderHandle_Invalid();
	return pUpload;
}

//-----------------------------------------------------------------------------
// Device initialisation
//-----------------------------------------------------------------------------
struct RenderDeviceInit_t
{
	void			*m_pWindowHandle;		// HWND / X11 window / ANativeWindow
	void			*m_pDisplayHandle;		// X11 Display* / EGLDisplay
	int32			m_nWidth;
	int32			m_nHeight;
	int32			m_nMSAASamples;			// 1 = off
	bool			m_bVSync : 1;
	bool			m_bOwnWindow : 1;		// device creates and owns its window
	bool			m_bDebugContext : 1;	// GL_KHR_debug + strict error checks
	bool			m_bNoError : 1;
};

//-----------------------------------------------------------------------------
// Device capabilities.  The recorder consults these and degrades instead of
// emitting state the backend cannot honour.
//-----------------------------------------------------------------------------
struct RenderDeviceCaps_t
{
	const char		*m_pRendererName;
	const char		*m_pVendorName;
	const char		*m_pVersionString;
	int32			m_nGLMajor;
	int32			m_nGLMinor;
	int32			m_nMaxTextureUnits;
	int32			m_nMaxTextureSize;
	int32			m_nMaxUniformBufferBindings;
	int32			m_nMaxSSBOBindings;
	int32			m_nMaxVertexAttributes;
	int32			m_nMaxSamples;

	bool			m_bComputeShaders : 1;
	bool			m_bSSBO : 1;
	bool			m_bDirectStateAccess : 1;
	bool			m_bSamplerObjects : 1;
	bool			m_bSPIRV : 1;
	bool			m_bTextureCompressionBC : 1;
	bool			m_bSamplerAnisotropy : 1;
	bool			m_bMultiDrawIndirect : 1;
};

//-----------------------------------------------------------------------------
// Per-frame statistics reported by the backend
//-----------------------------------------------------------------------------
struct RenderStats_t
{
	uint32	m_nPasses;
	uint32	m_nDraws;
	uint32	m_nBindings;
	uint32	m_nDrawsDropped;		// invalid handles / unsupported state
	uint32	m_nPipelineSwitches;
	uint32	m_nRedundantStateSets;
	uint32	m_nUploadBytes;
	uint32	m_nUploads;
	uint32	m_nPipelineCacheSize;
	uint32	m_nTextureBinds;
	uint32	m_nBufferBinds;
	uint32	m_nUploadBuffers;
	uint32	m_nUploadTextures;
	double	m_flCpuRecordMs;
};

class IRenderShaderTranslator;

//-----------------------------------------------------------------------------
// The backend contract.  Eight entry points plus resource management; every
// graphics-API difference is confined to RenderFrame().
//
// Frame protocol:
//   recorder: RenderFrame_Reset -> add passes/draws/bindings/uploads
//   device:   BeginFrame(frame)   uploads, opens command state, binds frame UBO
//             RenderFrame(frame)  applies passes and draws in order
//             EndFrame(frame)     submit, present, recycle deferred deletes
//-----------------------------------------------------------------------------
abstract_class IRenderDevice
{
public:
	virtual bool			Init( const RenderDeviceInit_t &init ) = 0;
	virtual void			Shutdown() = 0;

	// Resource creation.  All of these return an invalid handle on failure.
	virtual RenderHandle_t	CreateBuffer( const RenderBufferDesc_t &desc ) = 0;
	virtual RenderHandle_t	CreateTexture( const RenderTextureDesc_t &desc ) = 0;
	virtual RenderHandle_t	CreateShader( const RenderShaderDesc_t &desc ) = 0;
	virtual RenderHandle_t	CreateVertexLayout( const RenderVertexElement_t *pElements, uint32 nElements ) = 0;

	// Destroy is deferred: the resource is released only after the GPU has
	// finished with it (frame cycle counting lives in the backend).
	virtual void			Destroy( RenderHandle_t handle ) = 0;

	// Frame execution.
	virtual void			BeginFrame( RenderFrame_t &frame ) = 0;
	virtual void			RenderFrame( const RenderFrame_t &frame ) = 0;
	virtual void			EndFrame( RenderFrame_t &frame ) = 0;

	// Presentation / window size changes.
	virtual void			ResizeBackBuffer( int32 nWidth, int32 nHeight ) = 0;
	virtual void			WaitIdle() = 0;

	// Introspection.
	virtual const RenderDeviceCaps_t &GetCaps() const = 0;
	virtual const RenderStats_t &GetStats() const = 0;

	// Optional: HLSL -> GLSL translation for reused stdshaders content.
	// The device does not own the translator.
	virtual void			SetShaderTranslator( IRenderShaderTranslator *pTranslator ) = 0;
	virtual IRenderShaderTranslator *GetShaderTranslator() const = 0;
};

//-----------------------------------------------------------------------------
// Factory.  Backends export this through CreateInterface, so a module can be
// swapped at runtime without relinking.
//
//   IRenderDeviceFactory *pFactory = (IRenderDeviceFactory*)
//       Sys_GetFactory( Sys_LoadModule( "renderbackend_gl" DLL_EXT_STRING ) )
//       ( RENDER_DEVICE_FACTORY_INTERFACE_VERSION, NULL );
//-----------------------------------------------------------------------------
abstract_class IRenderDeviceFactory
{
public:
	// pDeviceName: "gl" / "null".  Returns a singleton per backend.
	virtual IRenderDevice *CreateDevice( const char *pDeviceName ) = 0;
	virtual void		   DestroyDevice( IRenderDevice *pDevice ) = 0;
	virtual int			   GetDeviceCount() = 0;
	virtual const char	  *GetDeviceName( int nIndex ) = 0;
};

// Helper for backends that expose a single device.
IRenderDevice *RenderDevice_CreateGL( const char *pDeviceName );
IRenderDevice *RenderDevice_CreateNull( const char *pDeviceName );
// Native GL interop for copies/readback. Returns zero for stale or foreign handles.
unsigned int RenderDeviceGL_GetNativeTexture( IRenderDevice *pDevice, RenderHandle_t handle );
// Reports pending GL errors once, for callers that own the frame boundary.
void RenderDeviceGL_CheckErrors( IRenderDevice *pDevice, const char *pWhere );
// Links the shader pair (once; the result is cached) and returns whether it links.
bool RenderDeviceGL_LinkProgram( IRenderDevice *pDevice, RenderHandle_t vertexShader, RenderHandle_t pixelShader );

#endif // IRENDERDEVICE_H



