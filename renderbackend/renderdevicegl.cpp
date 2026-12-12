//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: OpenGL 4.6 implementation of IRenderDevice.
//
//          Design notes
//          ------------
//          * The backend consumes an immutable RenderFrame_t and never talks to
//            the recorder.  All GL state differences are confined to
//            ApplyPipeline() and ExecuteDraw().
//          * State is cached (GLStateCache_t) and only dirty fields are sent to
//            the driver: this is what keeps a 2000-draw frame from issuing
//            20000 redundant glEnable/glDepthFunc calls.
//          * Buffers, vertex arrays and textures use Direct State Access so
//            that bindings carry no hidden global state: every draw is
//            self-contained, which is exactly what the packet format promises.
//          * Deferred destruction runs on a submission counter, so a resource
//            released while a draw is in flight is only deleted many
//            submissions later.
//          * A submission is one draw.  Its vertex, index and constant data is
//            appended to persistently mapped stream rings (GLStreamRing_t) and
//            the rings are fenced a few times per lap, not per submission.
//
//          Shaders: HLSL blobs handed to CreateShader() go through the
//          registered IRenderShaderTranslator (see irendershadertranslator.h),
//          which is how stdshaders content is reused rather than rewritten.
//
//===========================================================================//

#include "renderbackend/irenderdevice.h"
#include "renderbackend/irendershadertranslator.h"
#include "renderbackend/rendercore.h"
#include "renderbackend/glad/glad.h"

#include "tier0/dbg.h"
#include "tier0/platform.h"
#include "tier1/strtools.h"

// glad was generated with an empty extension list, so the S3TC format enums are
// not declared.  S3TC is an EXT (not core) feature even in 4.6, but every
// desktop driver exposes it and all VTF content is DXT-compressed.
#ifndef GL_COMPRESSED_RGB_S3TC_DXT1_EXT
#define GL_COMPRESSED_RGB_S3TC_DXT1_EXT		0x83F0
#endif
#ifndef GL_COMPRESSED_RGBA_S3TC_DXT3_EXT
#define GL_COMPRESSED_RGBA_S3TC_DXT3_EXT	0x83F2
#endif
#ifndef GL_COMPRESSED_RGBA_S3TC_DXT5_EXT
#define GL_COMPRESSED_RGBA_S3TC_DXT5_EXT	0x83F3
#endif

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"


//-----------------------------------------------------------------------------
// Limits
//-----------------------------------------------------------------------------
enum
{
	GL_MAX_UNIFORM_SLOTS	= 16,
	GL_MAX_TEXTURE_SLOTS	= 16,
	// A submission is a single draw, so a released resource is only destroyed
	// once this many newer submissions have completed.  GL defers the actual
	// deletion of an object the GPU still uses, so this only decides when the
	// table slot and the CPU-side record are recycled.
	GL_DELETE_GRACE_SUBMISSIONS = 4096,
	GL_PUSHCONST_ALIGN		= 256,		// GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT minimum
	GL_STREAM_UBO_SIZE		= 4 * 1024 * 1024,
	GL_PUSHCONST_SLOT		= GL_MAX_UNIFORM_SLOTS - 1,
};


//-----------------------------------------------------------------------------
// Resource records
//-----------------------------------------------------------------------------
// Streaming buffers are persistently mapped rings that hold GL_STREAM_SLOTS
// laps.  Submissions append at the write cursor while the GPU may still be
// reading as far back as the completed cursor.
enum { GL_STREAM_SLOTS = 8, GL_STREAM_FENCES = 8 };

// Fence bookkeeping for one ring.  With a submission per draw, a fence per
// submission would be a chain of driver calls all frame, so a fence is only
// inserted after a quarter lap of new writes.  Reclaiming the ring then waits
// on a fence inserted most of a lap earlier, which is normally signalled.
struct GLStreamRing_t
{
	uint8	*m_pMapped;				// persistent mapping of the whole ring, NULL if unsupported
	uint32	m_nSize;				// bytes in one lap, a multiple of m_nAlignment
	uint32	m_nAlignment;			// every write starts at a multiple of this
	uint64	m_nWriteCursor;			// bytes ever written; the next write lands at cursor % m_nSize
	uint64	m_nCompletedCursor;		// the GPU has finished reading everything before here
	uint64	m_nLastFenceCursor;		// write cursor when the newest fence was inserted
	uint32	m_nFrameOffset;			// byte offset of this submission's write
	bool	m_bFramePending;		// this submission wrote to the ring

	GLsync	m_nFence[GL_STREAM_FENCES];
	uint64	m_nFenceCursor[GL_STREAM_FENCES];
	int		m_nFenceHead;			// the live fences are [head, head + count)
	int		m_nFenceCount;
};

struct GLBuffer_t
{
	GLuint				m_nBuffer;
	uint32				m_nSize;
	uint32				m_nStride;
	RenderBufferUsage_t	m_Usage;
	bool				m_bIndex;
	bool				m_bUniform;
	bool				m_bStorage;
	GLStreamRing_t		m_Ring;					// stream buffers only; m_nSize is one lap
};

struct GLTexture_t
{
	GLuint				m_nTexture;
	GLuint				m_nFBO;			// only for render targets
	GLenum				m_nTarget;
	uint32				m_nDepth;
	uint32				m_nWidth;
	uint32				m_nHeight;
	uint32				m_nMipLevels;
	RenderFormat_t		m_Format;
	bool				m_bDepth;
	bool				m_bSRGB;
	bool				m_bCube;
	bool				m_bRenderTarget;
};

// The pass API selects no face or slice. Use face/slice zero for layered
// textures so combinations with ordinary 2D depth targets remain complete.
static void AttachFramebufferTexture( GLuint fbo, GLenum attachment, const GLTexture_t &texture )
{
	if ( texture.m_nTarget == GL_TEXTURE_CUBE_MAP || texture.m_nTarget == GL_TEXTURE_3D )
		glNamedFramebufferTextureLayer( fbo, attachment, texture.m_nTexture, 0, 0 );
	else
		glNamedFramebufferTexture( fbo, attachment, texture.m_nTexture, 0 );
}

//-----------------------------------------------------------------------------
// Stream rings
//-----------------------------------------------------------------------------
static const GLuint64 GL_STREAM_WAIT_NS = 1000000000ull;

static void GLStreamRing_Wait( GLsync fence )
{
	// A wait can time out on a long frame; the caller needs the guarantee.
	while ( glClientWaitSync( fence, GL_SYNC_FLUSH_COMMANDS_BIT, GL_STREAM_WAIT_NS ) == GL_TIMEOUT_EXPIRED )
		;
}

static void GLStreamRing_Init( GLStreamRing_t &ring, uint8 *pMapped, uint32 nSize, uint32 nAlignment )
{
	V_memset( &ring, 0, sizeof( ring ) );
	ring.m_pMapped = pMapped;
	// A lap is a whole number of aligned writes so a wrap leaves every write
	// aligned; a trailing partial block of the buffer stays unused.
	ring.m_nAlignment = nAlignment;
	ring.m_nSize = nSize / nAlignment * nAlignment;
}

static void GLStreamRing_Destroy( GLStreamRing_t &ring )
{
	for ( int i = 0; i < ring.m_nFenceCount; i++ )
		glDeleteSync( ring.m_nFence[( ring.m_nFenceHead + i ) % GL_STREAM_FENCES] );
	ring.m_nFenceHead = 0;
	ring.m_nFenceCount = 0;
}

static void GLStreamRing_PopFence( GLStreamRing_t &ring )
{
	ring.m_nFenceHead = ( ring.m_nFenceHead + 1 ) % GL_STREAM_FENCES;
	ring.m_nFenceCount--;
}

// Makes sure the GPU has finished reading everything written before
// nNeededCursor.
static void GLStreamRing_Advance( GLStreamRing_t &ring, uint64 nNeededCursor )
{
	while ( ring.m_nFenceCount > 0 )
	{
		const int nOldest = ring.m_nFenceHead;
		const GLsync fence = ring.m_nFence[nOldest];
		const uint64 nFenceCursor = ring.m_nFenceCursor[nOldest];
		GLStreamRing_PopFence( ring );

		// Fences are in submission order.  One from before the needed bytes
		// proves nothing here, and the next one covers it as well.
		if ( nFenceCursor < nNeededCursor )
		{
			glDeleteSync( fence );
			continue;
		}

		GLStreamRing_Wait( fence );
		glDeleteSync( fence );
		ring.m_nCompletedCursor = nFenceCursor;
		return;
	}

	// No recorded fence reaches far enough.  One inserted now stands after
	// every command submitted so far, so waiting for it drains the queue.
	const GLsync fence = glFenceSync( GL_SYNC_GPU_COMMANDS_COMPLETE, 0 );
	if ( fence )
	{
		GLStreamRing_Wait( fence );
		glDeleteSync( fence );
	}
	else
	{
		// Out of memory: the blunt guarantee still holds.
		glFinish();
	}
	ring.m_nCompletedCursor = ring.m_nWriteCursor;
}

// Reserves nBytes (at most one lap) at the write cursor and returns the byte
// offset to write to.  The unused tail of a lap is skipped rather than
// splitting a write across the wrap.
static uint32 GLStreamRing_Reserve( GLStreamRing_t &ring, uint32 nBytes )
{
	const uint32 nPadded = ( nBytes + ring.m_nAlignment - 1 ) / ring.m_nAlignment * ring.m_nAlignment;
	const uint32 nPos = (uint32)( ring.m_nWriteCursor % ring.m_nSize );
	const uint64 nStart = nPos + nPadded > ring.m_nSize ? ring.m_nWriteCursor + ( ring.m_nSize - nPos )
														: ring.m_nWriteCursor;

	// The write wraps onto bytes the GPU may still be reading.  This happens
	// about once per lap.
	if ( nStart + nPadded - ring.m_nCompletedCursor > ring.m_nSize )
		GLStreamRing_Advance( ring, nStart + nPadded - ring.m_nSize );

	ring.m_nWriteCursor = nStart + nPadded;
	ring.m_nFrameOffset = (uint32)( nStart % ring.m_nSize );
	ring.m_bFramePending = true;
	return ring.m_nFrameOffset;
}

// Called at the end of a submission that wrote to the ring.  Fences the writes
// so far, unless a recent fence already covers them.
static void GLStreamRing_Fence( GLStreamRing_t &ring )
{
	ring.m_bFramePending = false;
	if ( ring.m_nWriteCursor - ring.m_nLastFenceCursor < ring.m_nSize / 4 )
		return;

	if ( ring.m_nFenceCount == GL_STREAM_FENCES )
	{
		// The quarter-lap stride leaves at most five live fences; this only
		// guards against leaking one if that ever changes.
		glDeleteSync( ring.m_nFence[ring.m_nFenceHead] );
		GLStreamRing_PopFence( ring );
	}

	const int nSlot = ( ring.m_nFenceHead + ring.m_nFenceCount ) % GL_STREAM_FENCES;
	ring.m_nFence[nSlot] = glFenceSync( GL_SYNC_GPU_COMMANDS_COMPLETE, 0 );
	ring.m_nFenceCursor[nSlot] = ring.m_nWriteCursor;
	ring.m_nFenceCount++;
	ring.m_nLastFenceCursor = ring.m_nWriteCursor;
}

struct GLShader_t
{
	GLuint				m_nShader;
	RenderShaderStage_t	m_Stage;
};

struct GLLayout_t
{
	GLuint				m_nVAO;
	uint32				m_nElementCount;
	RenderVertexElement_t m_Elements[RD_MAX_VERTEX_ELEMENTS];
};


//-----------------------------------------------------------------------------
// Cached GL state.  Every member is written through a dirty-check helper so a
// frame with mostly identical state costs almost nothing.
//-----------------------------------------------------------------------------
struct GLStateCache_t
{
	bool				m_bInitialised;

	bool				m_bDepthTest;
	bool				m_bDepthWrite;
	bool				m_bBlend;
	bool				m_bCull;
	bool				m_bScissor;
	bool				m_bSRGBWrite;
	bool				m_bPolyOffsetFill;
	bool				m_bPolyOffsetLine;
	bool				m_bPolyOffsetPoint;
	bool				m_bMultisample;
	bool				m_bAlphaToCoverage;
	bool				m_bColorMask;
	bool				m_bAlphaMask;

	RenderCompareFunc_t	m_DepthFunc;
	RenderCullMode_t	m_CullMode;
	RenderFillMode_t	m_FillMode;
	RenderBlendFactor_t	m_SrcBlend;
	RenderBlendFactor_t	m_DstBlend;
	RenderBlendFactor_t	m_SrcBlendAlpha;
	RenderBlendFactor_t	m_DstBlendAlpha;
	RenderBlendOp_t		m_BlendOp;
	RenderBlendOp_t		m_BlendOpAlpha;

	GLuint				m_nProgram;
	GLuint				m_nVAO;
	GLuint				m_nElementBuffer;		// element buffer of the bound VAO
	GLuint				m_nDrawFBO;

	GLuint				m_nUniformBuffer[GL_MAX_UNIFORM_SLOTS];
	GLuint				m_nTexture[GL_MAX_TEXTURE_SLOTS];
	GLuint				m_nSampler[GL_MAX_TEXTURE_SLOTS];

	int32				m_nViewport[4];
	int32				m_nScissor[4];
	int32				m_nPassHeight;			// target height of the pass in flight (scissor y-flip)

	bool				m_bStencil;
	uint32				m_nStencilFunc;			// ShaderStencilFunc_t / ShaderStencilOp_t codes
	uint32				m_nStencilRef;
	uint32				m_nStencilReadMask;
	uint32				m_nStencilWriteMask;
	uint32				m_nStencilFail;
	uint32				m_nStencilZFail;
	uint32				m_nStencilPass;
	uint16				m_nScissorRect[4];		// applied rectangle, already y-flipped
};


//-----------------------------------------------------------------------------
// Enum mapping.  Kept as switch statements (not tables) so an out-of-range
// value is visible in one place instead of silently indexing past an array.
//-----------------------------------------------------------------------------
struct GLFormatDesc_t
{
	GLenum	m_nInternalFormat;
	GLenum	m_nFormat;
	GLenum	m_nType;
	bool	m_bDepth;
};

static GLFormatDesc_t GetGLFormat( RenderFormat_t format )
{
	GLFormatDesc_t desc;
	desc.m_nInternalFormat	= GL_RGBA8;
	desc.m_nFormat			= GL_RGBA;
	desc.m_nType			= GL_UNSIGNED_BYTE;
	desc.m_bDepth			= false;

	switch ( format )
	{
	case RENDER_FORMAT_R32_FLOAT:
		desc.m_nInternalFormat = GL_R32F;		desc.m_nFormat = GL_RED;	desc.m_nType = GL_FLOAT; break;
	case RENDER_FORMAT_RG32_FLOAT:
		desc.m_nInternalFormat = GL_RG32F;		desc.m_nFormat = GL_RG;		desc.m_nType = GL_FLOAT; break;
	case RENDER_FORMAT_RGB32_FLOAT:
		desc.m_nInternalFormat = GL_RGB32F;		desc.m_nFormat = GL_RGB;	desc.m_nType = GL_FLOAT; break;
	case RENDER_FORMAT_RGBA32_FLOAT:
		desc.m_nInternalFormat = GL_RGBA32F;	desc.m_nFormat = GL_RGBA;	desc.m_nType = GL_FLOAT; break;
	case RENDER_FORMAT_RGBA8_UNORM:
		desc.m_nInternalFormat = GL_RGBA8;		desc.m_nFormat = GL_RGBA;	desc.m_nType = GL_UNSIGNED_BYTE; break;
	case RENDER_FORMAT_RGBA8_SRGB:
		desc.m_nInternalFormat = GL_SRGB8_ALPHA8; desc.m_nFormat = GL_RGBA;	desc.m_nType = GL_UNSIGNED_BYTE; break;
	case RENDER_FORMAT_UINT16:
		desc.m_nInternalFormat = GL_R8;			desc.m_nFormat = GL_RED;	desc.m_nType = GL_UNSIGNED_SHORT; break;
	case RENDER_FORMAT_UINT32:
		desc.m_nInternalFormat = GL_R8;			desc.m_nFormat = GL_RED;	desc.m_nType = GL_UNSIGNED_INT; break;

	case RENDER_FORMAT_D16:
		desc.m_nInternalFormat = GL_DEPTH_COMPONENT16; desc.m_nFormat = GL_DEPTH_COMPONENT; desc.m_nType = GL_UNSIGNED_SHORT; desc.m_bDepth = true; break;
	case RENDER_FORMAT_D24S8:
		desc.m_nInternalFormat = GL_DEPTH24_STENCIL8; desc.m_nFormat = GL_DEPTH_STENCIL; desc.m_nType = GL_UNSIGNED_INT_24_8; desc.m_bDepth = true; break;
	case RENDER_FORMAT_D32F:
		desc.m_nInternalFormat = GL_DEPTH_COMPONENT32F; desc.m_nFormat = GL_DEPTH_COMPONENT; desc.m_nType = GL_FLOAT; desc.m_bDepth = true; break;

	case RENDER_FORMAT_BC1:
		desc.m_nInternalFormat = GL_COMPRESSED_RGB_S3TC_DXT1_EXT; desc.m_nFormat = GL_RGB; desc.m_nType = GL_UNSIGNED_BYTE; break;
	case RENDER_FORMAT_BC2:
		desc.m_nInternalFormat = GL_COMPRESSED_RGBA_S3TC_DXT3_EXT; desc.m_nFormat = GL_RGBA; desc.m_nType = GL_UNSIGNED_BYTE; break;
	case RENDER_FORMAT_BC3:
		desc.m_nInternalFormat = GL_COMPRESSED_RGBA_S3TC_DXT5_EXT; desc.m_nFormat = GL_RGBA; desc.m_nType = GL_UNSIGNED_BYTE; break;
	case RENDER_FORMAT_BC6H:
		desc.m_nInternalFormat = GL_COMPRESSED_RGB_BPTC_SIGNED_FLOAT; desc.m_nFormat = GL_RGB; desc.m_nType = GL_UNSIGNED_BYTE; break;
	case RENDER_FORMAT_BC7:
		desc.m_nInternalFormat = GL_COMPRESSED_RGBA_BPTC_UNORM; desc.m_nFormat = GL_RGBA; desc.m_nType = GL_UNSIGNED_BYTE; break;

	default:
		break;
	}

	return desc;
}

// Vertex attribute layout for a format.  Returns false for formats that cannot
// describe a vertex element (depth/compressed formats).
static bool GetGLVertexAttribFormat( RenderFormat_t format, GLint &nComponents, GLenum &nType, GLboolean &bNormalised )
{
	bNormalised = GL_FALSE;

	switch ( format )
	{
	case RENDER_FORMAT_R32_FLOAT:		nComponents = 1; nType = GL_FLOAT;			return true;
	case RENDER_FORMAT_RG32_FLOAT:		nComponents = 2; nType = GL_FLOAT;			return true;
	case RENDER_FORMAT_RGB32_FLOAT:		nComponents = 3; nType = GL_FLOAT;			return true;
	case RENDER_FORMAT_RGBA32_FLOAT:	nComponents = 4; nType = GL_FLOAT;			return true;
	case RENDER_FORMAT_RGBA8_UNORM:		nComponents = 4; nType = GL_UNSIGNED_BYTE;	bNormalised = GL_TRUE;	return true;
	case RENDER_FORMAT_RGBA8_SRGB:		nComponents = 4; nType = GL_UNSIGNED_BYTE;	bNormalised = GL_TRUE;	return true;
	default:
		nComponents = 0;
		nType = GL_FLOAT;
		return false;
	}
}

static GLenum ToGLCompare( RenderCompareFunc_t func )
{
	switch ( func )
	{
	case RENDER_CMP_NEVER:		return GL_NEVER;
	case RENDER_CMP_LESS:		return GL_LESS;
	case RENDER_CMP_EQUAL:		return GL_EQUAL;
	case RENDER_CMP_LEQUAL:		return GL_LEQUAL;
	case RENDER_CMP_GREATER:	return GL_GREATER;
	case RENDER_CMP_NOTEQUAL:	return GL_NOTEQUAL;
	case RENDER_CMP_GEQUAL:		return GL_GEQUAL;
	default:					return GL_ALWAYS;
	}
}

static GLenum ToGLBlendFactor( RenderBlendFactor_t factor )
{
	switch ( factor )
	{
	case RENDER_BLEND_ZERO:					return GL_ZERO;
	case RENDER_BLEND_ONE:					return GL_ONE;
	case RENDER_BLEND_SRC_COLOR:			return GL_SRC_COLOR;
	case RENDER_BLEND_ONE_MINUS_SRC_COLOR:	return GL_ONE_MINUS_SRC_COLOR;
	case RENDER_BLEND_DST_COLOR:			return GL_DST_COLOR;
	case RENDER_BLEND_ONE_MINUS_DST_COLOR:	return GL_ONE_MINUS_DST_COLOR;
	case RENDER_BLEND_SRC_ALPHA:			return GL_SRC_ALPHA;
	case RENDER_BLEND_ONE_MINUS_SRC_ALPHA:	return GL_ONE_MINUS_SRC_ALPHA;
	case RENDER_BLEND_DST_ALPHA:			return GL_DST_ALPHA;
	case RENDER_BLEND_ONE_MINUS_DST_ALPHA:	return GL_ONE_MINUS_DST_ALPHA;
	case RENDER_BLEND_SRC_ALPHA_SATURATE:	return GL_SRC_ALPHA_SATURATE;
	default:								return GL_ONE;
	}
}

static GLenum ToGLBlendOp( RenderBlendOp_t op )
{
	switch ( op )
	{
	case RENDER_BLENDOP_ADD:			return GL_FUNC_ADD;
	case RENDER_BLENDOP_SUBTRACT:		return GL_FUNC_SUBTRACT;
	case RENDER_BLENDOP_REV_SUBTRACT:	return GL_FUNC_REVERSE_SUBTRACT;
	case RENDER_BLENDOP_MIN:			return GL_MIN;
	case RENDER_BLENDOP_MAX:			return GL_MAX;
	default:							return GL_FUNC_ADD;
	}
}

static GLenum ToGLCullFace( RenderCullMode_t mode )
{
	return ( mode == RENDER_CULL_FRONT ) ? GL_FRONT : GL_BACK;
}

static GLenum ToGLPolygonMode( RenderFillMode_t mode )
{
	return ( mode == RENDER_FILL_WIREFRAME ) ? GL_LINE : GL_FILL;
}

static GLenum ToGLPrimitive( RenderPrimitiveType_t type )
{
	switch ( type )
	{
	case RENDER_PRIM_POINTS:			return GL_POINTS;
	case RENDER_PRIM_LINES:				return GL_LINES;
	case RENDER_PRIM_LINE_STRIP:		return GL_LINE_STRIP;
	case RENDER_PRIM_TRIANGLE_STRIP:	return GL_TRIANGLE_STRIP;
	case RENDER_PRIM_TRIANGLE_FAN:		return GL_TRIANGLE_FAN;
	default:							return GL_TRIANGLES;
	}
}

static GLenum ToGLBufferUsage( RenderBufferUsage_t usage )
{
	switch ( usage )
	{
	case RENDER_BUFFER_USAGE_DYNAMIC:	return GL_DYNAMIC_DRAW;
	case RENDER_BUFFER_USAGE_STREAM:	return GL_STREAM_DRAW;
	default:							return GL_STATIC_DRAW;
	}
}

static GLenum ToGLWrap( uint8 wrap )
{
	switch ( wrap )
	{
	case RENDER_TEXWRAP_CLAMP:			return GL_CLAMP_TO_EDGE;
	case RENDER_TEXWRAP_CLAMP_BORDER:	return GL_CLAMP_TO_BORDER;
	case RENDER_TEXWRAP_MIRROR:			return GL_MIRRORED_REPEAT;
	default:							return GL_REPEAT;
	}
}


//-----------------------------------------------------------------------------
// Program cache entry: a linked GLSL program for one (vs, fs) pair.  This is
// the GL equivalent of a Vulkan pipeline object; the pipeline key's fixed
// function state is applied separately because GL has no immutable pipelines.
//-----------------------------------------------------------------------------
struct GLProgramEntry_t
{
	RenderHandle_t	m_VertexShader;
	RenderHandle_t	m_PixelShader;
	GLuint			m_nProgram;
};


//-----------------------------------------------------------------------------
class CGLOpenGLDevice : public IRenderDevice
{
public:
	CGLOpenGLDevice();
	virtual ~CGLOpenGLDevice();

	// IRenderDevice
	virtual bool			Init( const RenderDeviceInit_t &init );
	virtual void			Shutdown();

	virtual RenderHandle_t	CreateBuffer( const RenderBufferDesc_t &desc );
	virtual RenderHandle_t	CreateTexture( const RenderTextureDesc_t &desc );
	virtual RenderHandle_t	CreateShader( const RenderShaderDesc_t &desc );
	virtual RenderHandle_t	CreateVertexLayout( const RenderVertexElement_t *pElements, uint32 nElements );
	virtual void			Destroy( RenderHandle_t handle );

	virtual void			BeginFrame( RenderFrame_t &frame );
	virtual void			RenderFrame( const RenderFrame_t &frame );
	virtual void			EndFrame( RenderFrame_t &frame );

	virtual void			ResizeBackBuffer( int32 nWidth, int32 nHeight );
	virtual void			WaitIdle();

	virtual const RenderDeviceCaps_t &GetCaps() const	{ return m_Caps; }
	virtual const RenderStats_t &GetStats() const		{ return m_Stats; }

	virtual void			SetShaderTranslator( IRenderShaderTranslator *pTranslator )	{ m_pTranslator = pTranslator; }
	virtual IRenderShaderTranslator *GetShaderTranslator() const						{ return m_pTranslator; }
	GLuint GetNativeTexture( RenderHandle_t handle )
	{
		const GLTexture_t *texture = m_Textures.Get( handle );
		return texture ? texture->m_nTexture : 0;
	}
	// A submission is one draw and glGetError costs more than a draw on some
	// drivers, so errors are not polled per submission; the owner of the
	// device polls at a point where the pipeline is synced anyway.
	void CheckErrors( const char *pWhere )	{ CheckGLError( pWhere ); }
	// Links the pair if that has not happened yet, and says whether it links
	// at all.  It is what a draw with the pair would use.
	bool LinkProgram( RenderHandle_t vertexShader, RenderHandle_t pixelShader )
	{
		return GetOrCreateProgram( vertexShader, pixelShader ) != 0;
	}
	// A program is worth no more than its stages: when one goes, the programs
	// linking it go too, or every reload of a shader pack would leak them.
	void DeleteProgramsOfShader( RenderHandle_t shader );

private:
	// Creation helpers
	RenderHandle_t	CreateTextureInternal( const RenderTextureDesc_t &desc, bool bFramebuffer );
	GLuint			CompileShaderStage( const RenderShaderDesc_t &desc, char *pError, int nErrorBytes );
	GLuint			GetOrCreateProgram( RenderHandle_t vs, RenderHandle_t fs );
	GLuint			GetOrCreatePassFBO( const RenderPassDesc_t &pass );

	// Frame helpers
	void			ApplyUploads( const RenderFrame_t &frame );
	void			ApplyPass( const RenderPassDesc_t &pass );
	void			ApplyPipeline( const RenderPipelineKey_t &key );
	void			ApplyVertexStreams( const RenderFrame_t &frame, const RenderDrawItem_t &draw );
	void			ApplyBindings( const RenderFrame_t &frame, const RenderDrawItem_t &draw );
	void			ExecuteDraw( const RenderFrame_t &frame, const RenderDrawItem_t &draw );
	void			ResetStateCache( void );

	// Dirty-checked state setters
	void			SetDepthTest( bool bEnable );
	void			SetDepthWrite( bool bEnable );
	void			SetDepthFunc( RenderCompareFunc_t func );
	void			SetCull( bool bEnable, RenderCullMode_t mode );
	void			SetBlend( bool bEnable, const RenderPipelineKey_t &key );
	void			SetFillMode( RenderFillMode_t mode );
	void			SetScissor( bool bEnable );
	void			SetScissorRect( const RenderPipelineKey_t &key );
	void			SetStencil( const RenderPipelineKey_t &key );
	void			SetSRGBWrite( bool bEnable );

	uint32			FrameUploadConstants( const void *pData, uint32 nBytes );

	void			CheckGLError( const char *pWhere );
	const char *	GetProgramError( void ) const { return m_ProgramError; }

private:
	CRenderHandleTable< GLBuffer_t >	m_Buffers;
	CRenderHandleTable< GLTexture_t >	m_Textures;
	CRenderHandleTable< GLShader_t >	m_Shaders;
	CRenderHandleTable< GLLayout_t >	m_Layouts;

	CUtlVector< GLProgramEntry_t >		m_Programs;

	// Combined framebuffer per (color, depth) pair.  A render target texture
	// owns a single-attachment FBO, but a pass that writes colour *and* tests
	// depth needs both attachments in one object.
	struct GLPassFBOEntry_t
	{
		RenderHandle_t	m_Color;
		RenderHandle_t	m_Depth;
		GLuint			m_nFBO;
	};
	CUtlVector< GLPassFBOEntry_t >		m_PassFBOs;
	CUtlVector< RenderHandle_t >		m_FrameStreamWrites;

	GLStateCache_t		m_State;
	RenderDeviceCaps_t	m_Caps;
	RenderStats_t		m_Stats;
	IRenderShaderTranslator *m_pTranslator;

	GLuint				m_nStreamUBO;
	uint32				m_nUBOAlignment;
	GLuint				m_nFrameUBO;
	uint32				m_nFrameUBOSize;
	// Push-constant arena, one shared stream ring; m_nSize is one lap.
	GLStreamRing_t		m_StreamUBORing;

	int32				m_nWidth;
	int32				m_nHeight;

	uint64				m_nFrameNumber;
	uint64				m_nCompletedFrame;

	bool				m_bInitialized;
	bool				m_bInFrame;
	bool				m_bWarnedPushConstants;
	bool				m_bWarnedSamplerAniso;
	bool				m_bWarnedNoTranslator;

	char				m_ProgramError[512];
};


//-----------------------------------------------------------------------------
// Deferred-destroy callbacks.  These run from CRenderHandleTable::CollectGarbage
// once the resource is certainly no longer in flight.
//-----------------------------------------------------------------------------
static void GLBuffer_Destroy( GLBuffer_t &buffer )
{
	GLStreamRing_Destroy( buffer.m_Ring );
	if ( buffer.m_Ring.m_pMapped && buffer.m_nBuffer )
	{
		glUnmapNamedBuffer( buffer.m_nBuffer );
		buffer.m_Ring.m_pMapped = NULL;
	}
	if ( buffer.m_nBuffer )
	{
		glDeleteBuffers( 1, &buffer.m_nBuffer );
		buffer.m_nBuffer = 0;
	}
}

static void GLTexture_Destroy( GLTexture_t &texture )
{
	if ( texture.m_nFBO )
	{
		glDeleteFramebuffers( 1, &texture.m_nFBO );
		texture.m_nFBO = 0;
	}
	if ( texture.m_nTexture )
	{
		glDeleteTextures( 1, &texture.m_nTexture );
		texture.m_nTexture = 0;
	}
}

static void GLShader_Destroy( GLShader_t &shader )
{
	if ( shader.m_nShader )
	{
		glDeleteShader( shader.m_nShader );
		shader.m_nShader = 0;
	}
}

static void GLLayout_Destroy( GLLayout_t &layout )
{
	if ( layout.m_nVAO )
	{
		glDeleteVertexArrays( 1, &layout.m_nVAO );
		layout.m_nVAO = 0;
	}
}


//-----------------------------------------------------------------------------
// Construction / teardown
//-----------------------------------------------------------------------------
CGLOpenGLDevice::CGLOpenGLDevice()
	: m_pTranslator( NULL )
	, m_nStreamUBO( 0 )
	, m_nUBOAlignment( GL_PUSHCONST_ALIGN )
	, m_nFrameUBO( 0 )
	, m_nFrameUBOSize( 0 )
	, m_nWidth( 0 )
	, m_nHeight( 0 )
	, m_nFrameNumber( 0 )
	, m_nCompletedFrame( 0 )
	, m_bInitialized( false )
	, m_bInFrame( false )
	, m_bWarnedPushConstants( false )
	, m_bWarnedSamplerAniso( false )
	, m_bWarnedNoTranslator( false )
{
	V_memset( &m_Caps, 0, sizeof( m_Caps ) );
	V_memset( &m_Stats, 0, sizeof( m_Stats ) );
	V_memset( &m_State, 0, sizeof( m_State ) );
	V_memset( &m_StreamUBORing, 0, sizeof( m_StreamUBORing ) );
	m_ProgramError[0] = '\0';

	m_Buffers.SetDestroyFunc( NULL );
	m_Textures.SetDestroyFunc( NULL );
	m_Shaders.SetDestroyFunc( NULL );
	m_Layouts.SetDestroyFunc( NULL );
}

CGLOpenGLDevice::~CGLOpenGLDevice()
{
	Shutdown();
}


bool CGLOpenGLDevice::Init( const RenderDeviceInit_t &init )
{
	if ( m_bInitialized )
		return true;

	// The caller must have made a GL context current on this thread before
	// calling Init: glad resolves entry points from the current context.
	if ( !gladLoadGL() )
	{
		Warning( "[renderbackend] gl: gladLoadGL() failed -- is a GL context current?\n" );
		return false;
	}

	if ( !GLAD_GL_VERSION_4_6 )
	{
		Warning( "[renderbackend] gl: OpenGL 4.6 core is required, got '%s'\n",
			(const char *)glGetString( GL_VERSION ) );
		return false;
	}

	m_Caps.m_pRendererName	= (const char *)glGetString( GL_RENDERER );
	m_Caps.m_pVendorName	= (const char *)glGetString( GL_VENDOR );
	m_Caps.m_pVersionString	= (const char *)glGetString( GL_VERSION );
	m_Caps.m_nGLMajor		= 4;
	m_Caps.m_nGLMinor		= 6;

	GLint value = 0;
	glGetIntegerv( GL_MAX_TEXTURE_SIZE, &value );					m_Caps.m_nMaxTextureSize = value;
	glGetIntegerv( GL_MAX_TEXTURE_IMAGE_UNITS, &value );			m_Caps.m_nMaxTextureUnits = value;
	glGetIntegerv( GL_MAX_UNIFORM_BUFFER_BINDINGS, &value );		m_Caps.m_nMaxUniformBufferBindings = value;
	glGetIntegerv( GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS, &value );	m_Caps.m_nMaxSSBOBindings = value;
	glGetIntegerv( GL_MAX_VERTEX_ATTRIBS, &value );					m_Caps.m_nMaxVertexAttributes = value;
	glGetIntegerv( GL_MAX_SAMPLES, &value );						m_Caps.m_nMaxSamples = value;
	glGetIntegerv( GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &value );
	m_nUBOAlignment = ( value > 0 ) ? (uint32)value : (uint32)GL_PUSHCONST_ALIGN;

	m_Caps.m_bComputeShaders			= true;		// core in 4.3
	m_Caps.m_bSSBO						= true;		// core in 4.3
	m_Caps.m_bDirectStateAccess			= true;		// core in 4.5
	m_Caps.m_bSamplerObjects			= true;		// core in 3.3
	m_Caps.m_bSPIRV						= false;	// needs ARB_gl_spirv, not core
	m_Caps.m_bTextureCompressionBC		= true;		// core in 4.2 for BPTC; S3TC is ubiquitous
	m_Caps.m_bSamplerAnisotropy			= true;
	m_Caps.m_bMultiDrawIndirect			= true;

	m_nWidth  = init.m_nWidth > 0 ? init.m_nWidth : 1280;
	m_nHeight = init.m_nHeight > 0 ? init.m_nHeight : 720;

	// Push-constant arena: every submission's constants are appended to this
	// ring and each draw binds its own aligned range.
	GLStreamRing_Init( m_StreamUBORing, NULL, GL_STREAM_UBO_SIZE, m_nUBOAlignment );
	glCreateBuffers( 1, &m_nStreamUBO );
	{
		const GLbitfield nMapFlags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
		glNamedBufferStorage( m_nStreamUBO, (GLsizeiptr)m_StreamUBORing.m_nSize * GL_STREAM_SLOTS, NULL,
			nMapFlags | GL_DYNAMIC_STORAGE_BIT );
		m_StreamUBORing.m_pMapped = (uint8 *)glMapNamedBufferRange( m_nStreamUBO, 0,
			(GLsizeiptr)m_StreamUBORing.m_nSize * GL_STREAM_SLOTS, nMapFlags );
	}
	if ( !m_StreamUBORing.m_pMapped )
		glNamedBufferData( m_nStreamUBO, m_StreamUBORing.m_nSize, NULL, GL_STREAM_DRAW );

	// Frame constants (camera, fog, toggles) live in their own small block so a
	// recorder that forgets them cannot shift the push-constant offsets.
	m_nFrameUBOSize = 1024;
	glCreateBuffers( 1, &m_nFrameUBO );
	glNamedBufferData( m_nFrameUBO, m_nFrameUBOSize, NULL, GL_STREAM_DRAW );

	// Sensible defaults for the pieces of state the packet does not carry.
	glPixelStorei( GL_UNPACK_ALIGNMENT, 1 );
	glFrontFace( GL_CCW );

	m_Buffers.SetDestroyFunc( GLBuffer_Destroy );
	m_Textures.SetDestroyFunc( GLTexture_Destroy );
	m_Shaders.SetDestroyFunc( GLShader_Destroy );
	m_Layouts.SetDestroyFunc( GLLayout_Destroy );

	m_Buffers.SetTypeTag( RENDER_RESOURCE_BUFFER );
	m_Textures.SetTypeTag( RENDER_RESOURCE_TEXTURE );
	m_Shaders.SetTypeTag( RENDER_RESOURCE_SHADER );
	m_Layouts.SetTypeTag( RENDER_RESOURCE_VERTEX_LAYOUT );

	ResetStateCache();

	m_bInitialized = true;

	Msg( "[renderbackend] gl: %s | %s | %dx%d | ubo-align=%u\n",
		m_Caps.m_pRendererName ? m_Caps.m_pRendererName : "?",
		m_Caps.m_pVersionString ? m_Caps.m_pVersionString : "?",
		m_nWidth, m_nHeight, m_nUBOAlignment );

	CheckGLError( "Init" );
	return true;
}

void CGLOpenGLDevice::Shutdown()
{
	if ( !m_bInitialized )
		return;

	WaitIdle();

	m_Buffers.ReleaseAll();
	m_Textures.ReleaseAll();
	m_Shaders.ReleaseAll();
	m_Layouts.ReleaseAll();

	for ( int i = 0; i < m_Programs.Count(); i++ )
	{
		if ( m_Programs[i].m_nProgram )
			glDeleteProgram( m_Programs[i].m_nProgram );
	}
	m_Programs.RemoveAll();

	for ( int i = 0; i < m_PassFBOs.Count(); i++ )
	{
		if ( m_PassFBOs[i].m_nFBO )
			glDeleteFramebuffers( 1, &m_PassFBOs[i].m_nFBO );
	}
	m_PassFBOs.RemoveAll();

	if ( m_nStreamUBO )
	{
		if ( m_StreamUBORing.m_pMapped )
		{
			glUnmapNamedBuffer( m_nStreamUBO );
			m_StreamUBORing.m_pMapped = NULL;
		}
		GLStreamRing_Destroy( m_StreamUBORing );
		glDeleteBuffers( 1, &m_nStreamUBO );
		m_nStreamUBO = 0;
	}

	if ( m_nFrameUBO )
	{
		glDeleteBuffers( 1, &m_nFrameUBO );
		m_nFrameUBO = 0;
	}

	m_bInitialized = false;
}

void CGLOpenGLDevice::ResizeBackBuffer( int32 nWidth, int32 nHeight )
{
	m_nWidth = nWidth;
	m_nHeight = nHeight;
	glViewport( 0, 0, nWidth, nHeight );
	m_State.m_nViewport[0] = 0;
	m_State.m_nViewport[1] = 0;
	m_State.m_nViewport[2] = nWidth;
	m_State.m_nViewport[3] = nHeight;
}

void CGLOpenGLDevice::WaitIdle()
{
	if ( m_bInitialized )
		glFinish();
}

void CGLOpenGLDevice::CheckGLError( const char *pWhere )
{
	if ( !m_bInitialized || !glGetError )
		return;

	for ( int i = 0; i < 16; i++ )
	{
		GLenum error = glGetError();
		if ( error == GL_NO_ERROR )
			return;

		Warning( "[renderbackend] gl error 0x%04X after %s\n", (unsigned)error, pWhere );
	}
}


//-----------------------------------------------------------------------------
// Resource creation
//-----------------------------------------------------------------------------
RenderHandle_t CGLOpenGLDevice::CreateBuffer( const RenderBufferDesc_t &desc )
{
	if ( !m_bInitialized || desc.m_nSize == 0 )
		return RenderHandle_Invalid();

	GLBuffer_t buffer;
	V_memset( &buffer, 0, sizeof( buffer ) );

	glCreateBuffers( 1, &buffer.m_nBuffer );
	if ( !buffer.m_nBuffer )
		return RenderHandle_Invalid();

	GLenum usage = ToGLBufferUsage( desc.m_Usage );
	buffer.m_nSize		= desc.m_nSize;
	buffer.m_nStride	= desc.m_nStructureStride;
	buffer.m_Usage		= desc.m_Usage;
	buffer.m_bIndex		= desc.m_bIndexBuffer;
	buffer.m_bUniform	= desc.m_bConstantBuffer;
	buffer.m_bStorage	= desc.m_bStorageBuffer;
	// desc.m_nSize is one lap of the stream ring.  Constant buffers need every
	// aligned range to stay aligned after a wrap.
	GLStreamRing_Init( buffer.m_Ring, NULL, desc.m_nSize, desc.m_bConstantBuffer ? m_nUBOAlignment : 4 );

	if ( desc.m_Usage == RENDER_BUFFER_USAGE_STREAM && !desc.m_pInitialData )
	{
		const GLbitfield nMapFlags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
		glNamedBufferStorage( buffer.m_nBuffer, (GLsizeiptr)desc.m_nSize * GL_STREAM_SLOTS, NULL,
			nMapFlags | GL_DYNAMIC_STORAGE_BIT );
		buffer.m_Ring.m_pMapped = (uint8 *)glMapNamedBufferRange( buffer.m_nBuffer, 0,
			(GLsizeiptr)desc.m_nSize * GL_STREAM_SLOTS, nMapFlags );
	}

	if ( !buffer.m_Ring.m_pMapped )
		glNamedBufferData( buffer.m_nBuffer, (GLsizeiptr)desc.m_nSize, desc.m_pInitialData, usage );

	RenderHandle_t handle = m_Buffers.Insert( buffer );
	if ( !RenderHandle_IsValid( handle ) )
	{
		glDeleteBuffers( 1, &buffer.m_nBuffer );
		Warning( "[renderbackend] gl: buffer table exhausted ('%s')\n", desc.m_pDebugName ? desc.m_pDebugName : "?" );
	}

	return handle;
}

RenderHandle_t CGLOpenGLDevice::CreateTextureInternal( const RenderTextureDesc_t &desc, bool bFramebuffer )
{
	GLTexture_t texture;
	V_memset( &texture, 0, sizeof( texture ) );

	GLFormatDesc_t format = GetGLFormat( desc.m_Format );
	if ( desc.m_nWidth == 0 || desc.m_nHeight == 0 || format.m_nInternalFormat == 0 )
		return RenderHandle_Invalid();

	GLenum target = desc.m_bCubeMap ? GL_TEXTURE_CUBE_MAP : ( desc.m_nDepth > 1 ? GL_TEXTURE_3D : GL_TEXTURE_2D );
	glCreateTextures( target, 1, &texture.m_nTexture );
	if ( !texture.m_nTexture )
		return RenderHandle_Invalid();

	const GLsizei nLevels = (GLsizei)( desc.m_nMipLevels ? desc.m_nMipLevels : 1 );
	if ( target == GL_TEXTURE_3D )
		glTextureStorage3D( texture.m_nTexture, nLevels, format.m_nInternalFormat,
			(GLsizei)desc.m_nWidth, (GLsizei)desc.m_nHeight, (GLsizei)desc.m_nDepth );
	else
		glTextureStorage2D( texture.m_nTexture, nLevels, format.m_nInternalFormat,
			(GLsizei)desc.m_nWidth, (GLsizei)desc.m_nHeight );

	GLint nMinFilter = ( nLevels > 1 ) ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR;
	glTextureParameteri( texture.m_nTexture, GL_TEXTURE_MIN_FILTER, nMinFilter );
	glTextureParameteri( texture.m_nTexture, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
	glTextureParameteri( texture.m_nTexture, GL_TEXTURE_WRAP_S, GL_REPEAT );
	glTextureParameteri( texture.m_nTexture, GL_TEXTURE_WRAP_T, GL_REPEAT );
	glTextureParameteri( texture.m_nTexture, GL_TEXTURE_WRAP_R, GL_REPEAT );
	glTextureParameteri( texture.m_nTexture, GL_TEXTURE_BASE_LEVEL, 0 );
	glTextureParameteri( texture.m_nTexture, GL_TEXTURE_MAX_LEVEL, nLevels - 1 );

	if ( desc.m_pInitialData && !format.m_bDepth )
	{
		const bool compressed = desc.m_Format == RENDER_FORMAT_BC1 || desc.m_Format == RENDER_FORMAT_BC2 ||
			desc.m_Format == RENDER_FORMAT_BC3 || desc.m_Format == RENDER_FORMAT_BC6H || desc.m_Format == RENDER_FORMAT_BC7;
		const GLsizei depth = target == GL_TEXTURE_CUBE_MAP ? 6 : (target == GL_TEXTURE_3D ? (GLsizei)desc.m_nDepth : 1);
		const uint32 components = format.m_nFormat == GL_RED ? 1 : (format.m_nFormat == GL_RG ? 2 : (format.m_nFormat == GL_RGB ? 3 : 4));
		const uint32 bytesPerComponent = format.m_nType == GL_UNSIGNED_BYTE ? 1 : (format.m_nType == GL_UNSIGNED_SHORT ? 2 : 4);
		const uint64 dataBytes = compressed
			? (uint64)((desc.m_nWidth + 3) / 4) * ((desc.m_nHeight + 3) / 4) * depth * (desc.m_Format == RENDER_FORMAT_BC1 ? 8 : 16)
			: (uint64)desc.m_nWidth * desc.m_nHeight * depth * components * bytesPerComponent;
		if ( dataBytes > 0x7fffffff || (desc.m_nInitialDataSize && desc.m_nInitialDataSize < dataBytes) )
		{
			Warning( "[renderbackend] gl: initial texture data too small or too large ('%s')\n", desc.m_pDebugName ? desc.m_pDebugName : "?" );
			glDeleteTextures( 1, &texture.m_nTexture );
			return RenderHandle_Invalid();
		}

		// Client uploads must not inherit a previous PBO, row stride or slice
		// stride. Restore all unpack state afterwards; DSA preserves bindings.
		const GLenum unpackNames[] = { GL_UNPACK_ALIGNMENT, GL_UNPACK_ROW_LENGTH, GL_UNPACK_IMAGE_HEIGHT,
			GL_UNPACK_SKIP_PIXELS, GL_UNPACK_SKIP_ROWS, GL_UNPACK_SKIP_IMAGES, GL_UNPACK_SWAP_BYTES, GL_UNPACK_LSB_FIRST };
		GLint unpackValues[8], unpackBuffer;
		glGetIntegerv( GL_PIXEL_UNPACK_BUFFER_BINDING, &unpackBuffer );
		glBindBuffer( GL_PIXEL_UNPACK_BUFFER, 0 );
		for ( int i = 0; i < 8; ++i )
		{
			glGetIntegerv( unpackNames[i], &unpackValues[i] );
			glPixelStorei( unpackNames[i], i == 0 ? 1 : 0 );
		}
		if ( compressed )
		{
			if ( target == GL_TEXTURE_2D )
				glCompressedTextureSubImage2D( texture.m_nTexture, 0, 0, 0, desc.m_nWidth, desc.m_nHeight,
					format.m_nInternalFormat, (GLsizei)dataBytes, desc.m_pInitialData );
			else
				glCompressedTextureSubImage3D( texture.m_nTexture, 0, 0, 0, 0, desc.m_nWidth, desc.m_nHeight, depth,
					format.m_nInternalFormat, (GLsizei)dataBytes, desc.m_pInitialData );
		}
		else if ( target == GL_TEXTURE_2D )
			glTextureSubImage2D( texture.m_nTexture, 0, 0, 0, desc.m_nWidth, desc.m_nHeight,
				format.m_nFormat, format.m_nType, desc.m_pInitialData );
		else
			glTextureSubImage3D( texture.m_nTexture, 0, 0, 0, 0, desc.m_nWidth, desc.m_nHeight, depth,
				format.m_nFormat, format.m_nType, desc.m_pInitialData );
		for ( int i = 0; i < 8; ++i ) glPixelStorei( unpackNames[i], unpackValues[i] );
		glBindBuffer( GL_PIXEL_UNPACK_BUFFER, (GLuint)unpackBuffer );
	}

	if ( desc.m_bGenerateMips && nLevels > 1 )
	{
		glGenerateTextureMipmap( texture.m_nTexture );
	}

	texture.m_nTarget			= target;
	texture.m_nDepth				= target == GL_TEXTURE_CUBE_MAP ? 6 : (target == GL_TEXTURE_3D ? desc.m_nDepth : 1);
	texture.m_nWidth			= desc.m_nWidth;
	texture.m_nHeight			= desc.m_nHeight;
	texture.m_nMipLevels		= (uint32)nLevels;
	texture.m_Format			= desc.m_Format;
	texture.m_bDepth			= desc.m_bDepthStencil || format.m_bDepth;
	texture.m_bSRGB				= desc.m_bSRGB;
	texture.m_bCube				= desc.m_bCubeMap;
	texture.m_bRenderTarget		= bFramebuffer || desc.m_bRenderTarget;

	// DSA framebuffer creation leaves both draw and read bindings untouched.
	if ( texture.m_bRenderTarget )
	{
		glCreateFramebuffers( 1, &texture.m_nFBO );
		if ( texture.m_bDepth )
		{
			GLenum attachment = ( desc.m_Format == RENDER_FORMAT_D24S8 ) ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT;
			AttachFramebufferTexture( texture.m_nFBO, attachment, texture );
			glNamedFramebufferDrawBuffer( texture.m_nFBO, GL_NONE );
			glNamedFramebufferReadBuffer( texture.m_nFBO, GL_NONE );
		}
		else
		{
			AttachFramebufferTexture( texture.m_nFBO, GL_COLOR_ATTACHMENT0, texture );
			glNamedFramebufferDrawBuffer( texture.m_nFBO, GL_COLOR_ATTACHMENT0 );
			glNamedFramebufferReadBuffer( texture.m_nFBO, GL_COLOR_ATTACHMENT0 );
		}

		GLenum status = glCheckNamedFramebufferStatus( texture.m_nFBO, GL_FRAMEBUFFER );
		if ( status != GL_FRAMEBUFFER_COMPLETE )
		{
			Warning( "[renderbackend] gl: framebuffer for '%s' incomplete (0x%04X)\n",
				desc.m_pDebugName ? desc.m_pDebugName : "?", (unsigned)status );
			glDeleteFramebuffers( 1, &texture.m_nFBO );
			glDeleteTextures( 1, &texture.m_nTexture );
			return RenderHandle_Invalid();
		}
	}

	RenderHandle_t handle = m_Textures.Insert( texture );
	if ( !RenderHandle_IsValid( handle ) )
	{
		if ( texture.m_nFBO )
			glDeleteFramebuffers( 1, &texture.m_nFBO );
		glDeleteTextures( 1, &texture.m_nTexture );
		Warning( "[renderbackend] gl: texture table exhausted ('%s')\n", desc.m_pDebugName ? desc.m_pDebugName : "?" );
	}

	return handle;
}

RenderHandle_t CGLOpenGLDevice::CreateTexture( const RenderTextureDesc_t &desc )
{
	if ( !m_bInitialized )
		return RenderHandle_Invalid();

	if ( desc.m_nSampleCount > 1 )
	{
		// v1 renders single-sample; the recorder can still request MSAA but gets
		// a non-MSAA target so the frame keeps rendering.
		static bool bWarned = false;
		if ( !bWarned )
		{
			Warning( "[renderbackend] gl: MSAA targets are not implemented in v1, using 1 sample\n" );
			bWarned = true;
		}
	}

	return CreateTextureInternal( desc, desc.m_bRenderTarget || desc.m_bDepthStencil );
}

RenderHandle_t CGLOpenGLDevice::CreateVertexLayout( const RenderVertexElement_t *pElements, uint32 nElements )
{
	if ( !m_bInitialized || !pElements || nElements == 0 || nElements > RD_MAX_VERTEX_ELEMENTS )
		return RenderHandle_Invalid();

	GLLayout_t layout;
	V_memset( &layout, 0, sizeof( layout ) );
	layout.m_nElementCount = nElements;
	V_memcpy( layout.m_Elements, pElements, nElements * sizeof( RenderVertexElement_t ) );

	glCreateVertexArrays( 1, &layout.m_nVAO );
	if ( !layout.m_nVAO )
		return RenderHandle_Invalid();

	for ( uint32 i = 0; i < nElements; i++ )
	{
		const RenderVertexElement_t &element = pElements[i];

		GLint nComponents = 0;
		GLenum nType = GL_FLOAT;
		GLboolean bNormalised = GL_FALSE;
		if ( !GetGLVertexAttribFormat( element.m_Format, nComponents, nType, bNormalised ) )
		{
			Warning( "[renderbackend] gl: vertex element %u uses a non-vertex format (%u)\n",
				i, (uint32)element.m_Format );
			continue;
		}

		if ( element.m_nSlot >= RD_MAX_VERTEX_ELEMENTS )
			continue;

		glEnableVertexArrayAttrib( layout.m_nVAO, element.m_nSlot );
		glVertexArrayAttribFormat( layout.m_nVAO, element.m_nSlot, nComponents, nType,
			bNormalised, element.m_nOffset );
		glVertexArrayAttribBinding( layout.m_nVAO, element.m_nSlot, element.m_nStream );

		if ( element.m_bPerInstance )
		{
			glVertexArrayBindingDivisor( layout.m_nVAO, element.m_nStream,
				element.m_nInstanceStepRate ? element.m_nInstanceStepRate : 1 );
		}
	}

	RenderHandle_t handle = m_Layouts.Insert( layout );
	if ( !RenderHandle_IsValid( handle ) )
	{
		glDeleteVertexArrays( 1, &layout.m_nVAO );
		Warning( "[renderbackend] gl: vertex layout table exhausted\n" );
	}

	return handle;
}

GLuint CGLOpenGLDevice::CompileShaderStage( const RenderShaderDesc_t &desc, char *pError, int nErrorBytes )
{
	const char *pSource = NULL;

	if ( pError && nErrorBytes > 0 )
		pError[0] = '\0';

	switch ( desc.m_Language )
	{
	case RENDER_SHADER_LANG_GLSL_SOURCE:
		pSource = (const char *)desc.m_pCode;
		break;

	case RENDER_SHADER_LANG_HLSL9_BYTECODE:
		// Reused-content path: stdshaders output is run through the translator.
		if ( !m_pTranslator )
		{
			if ( !m_bWarnedNoTranslator )
			{
				Warning( "[renderbackend] gl: HLSL shader '%s' needs a translator; none installed\n",
					desc.m_pDebugName ? desc.m_pDebugName : "?" );
				m_bWarnedNoTranslator = true;
			}
			return 0;
		}

		m_pTranslator->SetDebugName( desc.m_pDebugName );
		pSource = m_pTranslator->Translate( desc.m_Stage, desc.m_pCode, desc.m_nCodeSize,
			desc.m_pEntryPoint, pError, nErrorBytes );
		if ( !pSource )
			return 0;
		break;

	default:
		// SPIR-V requires glShaderBinary + ARB_gl_spirv, which is not core 4.6.
		if ( pError && nErrorBytes > 0 )
		{
			V_snprintf( pError, nErrorBytes, "shader language %u is not supported by the GL backend",
				(uint32)desc.m_Language );
		}
		return 0;
	}

	if ( !pSource )
		return 0;

	GLenum nStage = ( desc.m_Stage == RENDER_SHADER_STAGE_VERTEX ) ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER;
	GLuint nShader = glCreateShader( nStage );
	if ( !nShader )
		return 0;

	glShaderSource( nShader, 1, &pSource, NULL );
	glCompileShader( nShader );

	GLint nStatus = 0;
	glGetShaderiv( nShader, GL_COMPILE_STATUS, &nStatus );
	if ( !nStatus )
	{
		if ( pError && nErrorBytes > 0 )
		{
			GLsizei nLength = 0;
			glGetShaderiv( nShader, GL_INFO_LOG_LENGTH, &nLength );
			if ( nLength > 0 )
			{
				glGetShaderInfoLog( nShader, nErrorBytes - 1, &nLength, pError );
			}
		}

		Warning( "[renderbackend] gl: '%s' failed to compile: %s\n",
			desc.m_pDebugName ? desc.m_pDebugName : "?", pError ? pError : "?" );

		glDeleteShader( nShader );
		return 0;
	}

	return nShader;
}

RenderHandle_t CGLOpenGLDevice::CreateShader( const RenderShaderDesc_t &desc )
{
	if ( !m_bInitialized || !desc.m_pCode || desc.m_nCodeSize == 0 )
		return RenderHandle_Invalid();

	char errorBuffer[512] = { 0 };
	GLuint nShader = CompileShaderStage( desc, errorBuffer, sizeof( errorBuffer ) );
	if ( !nShader )
		return RenderHandle_Invalid();

	GLShader_t shader;
	V_memset( &shader, 0, sizeof( shader ) );
	shader.m_nShader	= nShader;
	shader.m_Stage		= desc.m_Stage;

	RenderHandle_t handle = m_Shaders.Insert( shader );
	if ( !RenderHandle_IsValid( handle ) )
	{
		glDeleteShader( nShader );
		Warning( "[renderbackend] gl: shader table exhausted ('%s')\n", desc.m_pDebugName ? desc.m_pDebugName : "?" );
	}

	return handle;
}

GLuint CGLOpenGLDevice::GetOrCreateProgram( RenderHandle_t vs, RenderHandle_t fs )
{
	// Program cache: the GL stand-in for a pipeline object.  Fixed-function
	// state is applied separately, so (vs, fs) is the whole key.
	for ( int i = 0; i < m_Programs.Count(); i++ )
	{
		const GLProgramEntry_t &entry = m_Programs[i];
		if ( RenderHandle_Equals( entry.m_VertexShader, vs ) && RenderHandle_Equals( entry.m_PixelShader, fs ) )
			return entry.m_nProgram;
	}

	const GLShader_t *pVS = RenderHandle_IsValid( vs ) ? m_Shaders.Get( vs ) : NULL;
	const GLShader_t *pFS = RenderHandle_IsValid( fs ) ? m_Shaders.Get( fs ) : NULL;
	if ( !pVS && !pFS )
		return 0;

	GLuint nProgram = glCreateProgram();
	if ( !nProgram )
		return 0;

	if ( pVS )
		glAttachShader( nProgram, pVS->m_nShader );
	if ( pFS )
		glAttachShader( nProgram, pFS->m_nShader );

	// Attribute locations come from the shader's own "layout(location=N) in ..."
	// declarations, so no glBindAttribLocation pass is needed: the translator
	// and hand-written GLSL both emit locations matching
	// RenderVertexElement_t::m_nSlot.
	glLinkProgram( nProgram );

	GLint nStatus = 0;
	glGetProgramiv( nProgram, GL_LINK_STATUS, &nStatus );
	if ( !nStatus )
	{
		char logBuffer[512] = { 0 };
		GLsizei nLength = 0;
		glGetProgramiv( nProgram, GL_INFO_LOG_LENGTH, &nLength );
		if ( nLength > 0 )
			glGetProgramInfoLog( nProgram, sizeof( logBuffer ) - 1, &nLength, logBuffer );

		V_strncpy( m_ProgramError, logBuffer, sizeof( m_ProgramError ) );
		Warning( "[renderbackend] gl: program link failed: %s\n", logBuffer );

		glDeleteProgram( nProgram );
		return 0;
	}

	GLProgramEntry_t entry;
	entry.m_VertexShader	= vs;
	entry.m_PixelShader		= fs;
	entry.m_nProgram		= nProgram;
	m_Programs.AddToTail( entry );

	m_Stats.m_nPipelineCacheSize = (uint32)m_Programs.Count();
	return nProgram;
}

void CGLOpenGLDevice::DeleteProgramsOfShader( RenderHandle_t shader )
{
	for ( int i = m_Programs.Count(); --i >= 0; )
	{
		if ( RenderHandle_Equals( m_Programs[i].m_VertexShader, shader ) ||
			 RenderHandle_Equals( m_Programs[i].m_PixelShader, shader ) )
		{
			glDeleteProgram( m_Programs[i].m_nProgram );
			m_Programs.Remove( i );
		}
	}
	m_Stats.m_nPipelineCacheSize = (uint32)m_Programs.Count();
}

void CGLOpenGLDevice::Destroy( RenderHandle_t handle )
{
	if ( !m_bInitialized || !RenderHandle_IsValid( handle ) )
		return;

	// The handle carries its resource type, so exactly one table accepts it.
	switch ( handle.m_nType )
	{
	case RENDER_RESOURCE_BUFFER:
		m_Buffers.Release( handle, m_nFrameNumber, GL_DELETE_GRACE_SUBMISSIONS );
		break;

	case RENDER_RESOURCE_TEXTURE:
		m_Textures.Release( handle, m_nFrameNumber, GL_DELETE_GRACE_SUBMISSIONS );
		break;

	case RENDER_RESOURCE_SHADER:
		DeleteProgramsOfShader( handle );
		m_Shaders.Release( handle, m_nFrameNumber, GL_DELETE_GRACE_SUBMISSIONS );
		break;

	case RENDER_RESOURCE_VERTEX_LAYOUT:
		m_Layouts.Release( handle, m_nFrameNumber, GL_DELETE_GRACE_SUBMISSIONS );
		break;

	default:
		Warning( "[renderbackend] gl: Destroy() on handle with unknown type %u\n", handle.m_nType );
		break;
	}
}


//-----------------------------------------------------------------------------
// State cache
//-----------------------------------------------------------------------------
void CGLOpenGLDevice::ResetStateCache( void )
{
	V_memset( &m_State, 0, sizeof( m_State ) );

	m_State.m_bInitialised		= true;
	m_State.m_bDepthWrite		= true;
	m_State.m_bColorMask			= true;
	m_State.m_bAlphaMask			= true;
	m_State.m_DepthFunc			= RENDER_CMP_LEQUAL;
	m_State.m_CullMode			= RENDER_CULL_BACK;
	m_State.m_FillMode			= RENDER_FILL_SOLID;
	m_State.m_SrcBlend			= RENDER_BLEND_ONE;
	m_State.m_DstBlend			= RENDER_BLEND_ZERO;
	m_State.m_SrcBlendAlpha		= RENDER_BLEND_ONE;
	m_State.m_DstBlendAlpha		= RENDER_BLEND_ZERO;
	m_State.m_BlendOp			= RENDER_BLENDOP_ADD;
	m_State.m_BlendOpAlpha		= RENDER_BLENDOP_ADD;

	for ( int i = 0; i < GL_MAX_UNIFORM_SLOTS; i++ )
		m_State.m_nUniformBuffer[i] = 0;
	for ( int i = 0; i < GL_MAX_TEXTURE_SLOTS; i++ )
	{
		m_State.m_nTexture[i] = 0;
		m_State.m_nSampler[i] = 0;
	}

	m_State.m_nViewport[0] = -1;
	m_State.m_nScissor[0] = -1;
	m_State.m_nPassHeight = 0;
	m_State.m_nScissorRect[0] = 0xFFFF;
	m_State.m_bStencil = false;

	// Put the driver into the same state we claim to be in.
	glDisable( GL_DEPTH_TEST );
	glDisable( GL_CULL_FACE );
	glDisable( GL_BLEND );
	glDisable( GL_SCISSOR_TEST );
	glDisable( GL_FRAMEBUFFER_SRGB );
	glDisable( GL_POLYGON_OFFSET_FILL );
	glDisable( GL_POLYGON_OFFSET_LINE );
	glDisable( GL_POLYGON_OFFSET_POINT );
	glDisable( GL_MULTISAMPLE );
	glDisable( GL_SAMPLE_ALPHA_TO_COVERAGE );
	glDepthMask( GL_TRUE );
	glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	glDepthFunc( GL_LEQUAL );
	glCullFace( GL_BACK );
	glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
	glBlendFuncSeparate( GL_ONE, GL_ZERO, GL_ONE, GL_ZERO );
	glBlendEquationSeparate( GL_FUNC_ADD, GL_FUNC_ADD );
	glUseProgram( 0 );
	glBindVertexArray( 0 );
}

void CGLOpenGLDevice::SetDepthTest( bool bEnable )
{
	if ( m_State.m_bDepthTest == bEnable )
	{
		m_Stats.m_nRedundantStateSets++;
		return;
	}

	if ( bEnable )	glEnable( GL_DEPTH_TEST );
	else			glDisable( GL_DEPTH_TEST );

	m_State.m_bDepthTest = bEnable;
}

void CGLOpenGLDevice::SetDepthWrite( bool bEnable )
{
	if ( m_State.m_bDepthWrite == bEnable )
	{
		m_Stats.m_nRedundantStateSets++;
		return;
	}

	glDepthMask( bEnable ? GL_TRUE : GL_FALSE );
	m_State.m_bDepthWrite = bEnable;
}

void CGLOpenGLDevice::SetDepthFunc( RenderCompareFunc_t func )
{
	if ( m_State.m_DepthFunc == func )
		return;

	glDepthFunc( ToGLCompare( func ) );
	m_State.m_DepthFunc = func;
}

void CGLOpenGLDevice::SetCull( bool bEnable, RenderCullMode_t mode )
{
	if ( m_State.m_bCull != bEnable )
	{
		if ( bEnable )	glEnable( GL_CULL_FACE );
		else			glDisable( GL_CULL_FACE );
		m_State.m_bCull = bEnable;
	}

	if ( bEnable && m_State.m_CullMode != mode )
	{
		glCullFace( ToGLCullFace( mode ) );
		m_State.m_CullMode = mode;
	}
}

void CGLOpenGLDevice::SetBlend( bool bEnable, const RenderPipelineKey_t &key )
{
	if ( m_State.m_bBlend != bEnable )
	{
		if ( bEnable )	glEnable( GL_BLEND );
		else			glDisable( GL_BLEND );
		m_State.m_bBlend = bEnable;
	}

	if ( !bEnable )
		return;

	if ( m_State.m_SrcBlend != key.m_SrcBlend || m_State.m_DstBlend != key.m_DstBlend ||
		 m_State.m_SrcBlendAlpha != key.m_SrcBlendAlpha || m_State.m_DstBlendAlpha != key.m_DstBlendAlpha )
	{
		glBlendFuncSeparate(
			ToGLBlendFactor( key.m_SrcBlend ), ToGLBlendFactor( key.m_DstBlend ),
			ToGLBlendFactor( key.m_SrcBlendAlpha ), ToGLBlendFactor( key.m_DstBlendAlpha ) );

		m_State.m_SrcBlend			= key.m_SrcBlend;
		m_State.m_DstBlend			= key.m_DstBlend;
		m_State.m_SrcBlendAlpha		= key.m_SrcBlendAlpha;
		m_State.m_DstBlendAlpha		= key.m_DstBlendAlpha;
	}

	if ( m_State.m_BlendOp != key.m_BlendOp || m_State.m_BlendOpAlpha != key.m_BlendOpAlpha )
	{
		glBlendEquationSeparate( ToGLBlendOp( key.m_BlendOp ), ToGLBlendOp( key.m_BlendOpAlpha ) );
		m_State.m_BlendOp		= key.m_BlendOp;
		m_State.m_BlendOpAlpha	= key.m_BlendOpAlpha;
	}
}

void CGLOpenGLDevice::SetFillMode( RenderFillMode_t mode )
{
	if ( m_State.m_FillMode == mode )
		return;

	glPolygonMode( GL_FRONT_AND_BACK, ToGLPolygonMode( mode ) );
	m_State.m_FillMode = mode;
}

	void CGLOpenGLDevice::SetScissor( bool bEnable )
	{
		if ( m_State.m_bScissor == bEnable )
			return;

		if ( bEnable )	glEnable( GL_SCISSOR_TEST );
		else			glDisable( GL_SCISSOR_TEST );

		m_State.m_bScissor = bEnable;
	}

	void CGLOpenGLDevice::SetScissorRect( const RenderPipelineKey_t &key )
	{
		// Stored top-left; GL wants bottom-left, flipped against the height of
		// the pass target this batch draws into (ApplyPass recorded it).
		const int32 nHeight = m_State.m_nPassHeight;
		const int32 nX = MAX( 0, (int32)key.m_nScissorX );
		const int32 nY = MAX( 0, nHeight - (int32)key.m_nScissorY - (int32)key.m_nScissorH );
		const int32 nW = MAX( 0, (int32)key.m_nScissorW );
		const int32 nH = MAX( 0, (int32)key.m_nScissorH );

		if ( m_State.m_nScissorRect[0] != (uint16)nX || m_State.m_nScissorRect[1] != (uint16)nY ||
			 m_State.m_nScissorRect[2] != (uint16)nW || m_State.m_nScissorRect[3] != (uint16)nH )
		{
			glScissor( nX, nY, nW, nH );
			m_State.m_nScissorRect[0] = (uint16)nX;
			m_State.m_nScissorRect[1] = (uint16)nY;
			m_State.m_nScissorRect[2] = (uint16)nW;
			m_State.m_nScissorRect[3] = (uint16)nH;
		}
	}

	void CGLOpenGLDevice::SetStencil( const RenderPipelineKey_t &key )
	{
		if ( m_State.m_bStencil != (bool)key.m_bStencilEnable )
		{
			if ( key.m_bStencilEnable )	glEnable( GL_STENCIL_TEST );
			else						glDisable( GL_STENCIL_TEST );
			m_State.m_bStencil = key.m_bStencilEnable;
		}

		if ( !key.m_bStencilEnable )
			return;

		// Codes match ShaderStencilFunc_t / ShaderStencilOp_t.
		static const GLenum funcs[] = { GL_NEVER, GL_LESS,	   GL_EQUAL,  GL_LEQUAL,
										GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS };
		static const GLenum ops[]	 = { GL_KEEP, GL_ZERO,	 GL_REPLACE, GL_INCR,
										 GL_DECR, GL_INVERT, GL_INCR_WRAP, GL_DECR_WRAP };

		const GLenum nFunc = funcs[clamp( (uint32)key.m_nStencilFunc, 0u, 7u )];
		if ( m_State.m_nStencilFunc != key.m_nStencilFunc || m_State.m_nStencilRef != key.m_nStencilRef ||
			 m_State.m_nStencilReadMask != key.m_nStencilReadMask )
		{
			glStencilFunc( nFunc, (GLint)key.m_nStencilRef, (GLuint)key.m_nStencilReadMask );
			m_State.m_nStencilFunc = key.m_nStencilFunc;
			m_State.m_nStencilRef = key.m_nStencilRef;
			m_State.m_nStencilReadMask = key.m_nStencilReadMask;
		}

		if ( m_State.m_nStencilFail != key.m_nStencilFail || m_State.m_nStencilZFail != key.m_nStencilZFail ||
			 m_State.m_nStencilPass != key.m_nStencilPass )
		{
			glStencilOp( ops[clamp( (uint32)key.m_nStencilFail, 0u, 7u )],
						 ops[clamp( (uint32)key.m_nStencilZFail, 0u, 7u )],
						 ops[clamp( (uint32)key.m_nStencilPass, 0u, 7u )] );
			m_State.m_nStencilFail = key.m_nStencilFail;
			m_State.m_nStencilZFail = key.m_nStencilZFail;
			m_State.m_nStencilPass = key.m_nStencilPass;
		}

		if ( m_State.m_nStencilWriteMask != key.m_nStencilWriteMask )
		{
			glStencilMask( (GLuint)key.m_nStencilWriteMask );
			m_State.m_nStencilWriteMask = key.m_nStencilWriteMask;
		}
	}

void CGLOpenGLDevice::SetSRGBWrite( bool bEnable )
{
	if ( m_State.m_bSRGBWrite == bEnable )
		return;

	if ( bEnable )	glEnable( GL_FRAMEBUFFER_SRGB );
	else			glDisable( GL_FRAMEBUFFER_SRGB );

	m_State.m_bSRGBWrite = bEnable;
}


//-----------------------------------------------------------------------------
// Frame execution
//-----------------------------------------------------------------------------
uint32 CGLOpenGLDevice::FrameUploadConstants( const void *pData, uint32 nBytes )
{
	if ( !pData || nBytes == 0 )
		return RD_INVALID_PUSHCONST;

	const uint32 nPadded = ( nBytes + m_nUBOAlignment - 1 ) & ~( m_nUBOAlignment - 1 );
	if ( nPadded > m_nFrameUBOSize )
	{
		Warning( "[renderbackend] gl: frame constants (%u bytes) exceed the %u byte block\n",
			nBytes, m_nFrameUBOSize );
		return RD_INVALID_PUSHCONST;
	}

	glNamedBufferSubData( m_nFrameUBO, 0, (GLsizeiptr)nBytes, pData );
	return 0;
}

void CGLOpenGLDevice::ApplyUploads( const RenderFrame_t &frame )
{
	for ( uint32 i = 0; i < frame.m_nUploadCount; i++ )
	{
		const RenderUpload_t &upload = frame.m_pUploads[i];

		if ( upload.m_bTexture )
		{
			GLTexture_t *pTexture = m_Textures.Get( upload.m_Target );
			if ( !pTexture )
			{
				m_Stats.m_nDrawsDropped++;
				continue;
			}

			GLFormatDesc_t format = GetGLFormat( pTexture->m_Format );

			// v1 assumes tightly packed rows; m_nRowPitch is honoured by the
			// recorder only through UNPACK_ROW_LENGTH, which is added when a
			// caller actually needs sub-rectangle uploads.
			glTextureSubImage2D( pTexture->m_nTexture, (GLint)upload.m_nMipLevel,
				(GLint)upload.m_nX, (GLint)upload.m_nY,
				(GLsizei)upload.m_nWidth, (GLsizei)upload.m_nHeight,
				format.m_nFormat, format.m_nType, upload.m_pData );

			m_Stats.m_nUploadTextures++;
		}
		else
		{
			GLBuffer_t *pBuffer = m_Buffers.Get( upload.m_Target );
			if ( !pBuffer )
			{
				m_Stats.m_nDrawsDropped++;
				continue;
			}

			if ( upload.m_nOffset + upload.m_nDataSize > pBuffer->m_nSize )
			{
				Warning( "[renderbackend] gl: buffer upload out of range (%u+%u > %u)\n",
					upload.m_nOffset, upload.m_nDataSize, pBuffer->m_nSize );
				m_Stats.m_nDrawsDropped++;
				continue;
			}

			if ( pBuffer->m_Ring.m_pMapped && pBuffer->m_Usage == RENDER_BUFFER_USAGE_STREAM &&
				 upload.m_nOffset == 0 && upload.m_nDataSize <= pBuffer->m_Ring.m_nSize )
			{
				// Append at the ring's write cursor.  The draw reads the range
				// through m_nFrameOffset, so the CPU can keep running ahead of
				// the GPU until the ring wraps around.
				const uint32 nOffset = GLStreamRing_Reserve( pBuffer->m_Ring, upload.m_nDataSize );
				memcpy( pBuffer->m_Ring.m_pMapped + nOffset, upload.m_pData, upload.m_nDataSize );
				bool bTracked = false;
				for ( int write = 0; write < m_FrameStreamWrites.Count(); write++ )
					if ( RenderHandle_Equals( m_FrameStreamWrites[write], upload.m_Target ) )
						bTracked = true;
				if ( !bTracked )
					m_FrameStreamWrites.AddToTail( upload.m_Target );
			}
			else
			{
				// Orphaning is only legal for buffers without immutable storage.
				if (!pBuffer->m_Ring.m_pMapped && pBuffer->m_Usage == RENDER_BUFFER_USAGE_STREAM && upload.m_nOffset == 0)
					glNamedBufferData(pBuffer->m_nBuffer, (GLsizeiptr)pBuffer->m_nSize, NULL, GL_STREAM_DRAW);
				glNamedBufferSubData( pBuffer->m_nBuffer, (GLintptr)upload.m_nOffset,
					(GLsizeiptr)upload.m_nDataSize, upload.m_pData );
			}

			m_Stats.m_nUploadBuffers++;
		}

		m_Stats.m_nUploadBytes += upload.m_nDataSize;
	}
}

void CGLOpenGLDevice::BeginFrame( RenderFrame_t &frame )
{
	if ( !m_bInitialized )
		return;

	double flStart = Plat_FloatTime();

	V_memset( &m_Stats, 0, sizeof( m_Stats ) );
	m_Stats.m_nPipelineCacheSize = (uint32)m_Programs.Count();
	m_FrameStreamWrites.RemoveAll();

	frame.m_nFrameNumber = m_nFrameNumber;

	char errorBuffer[256] = { 0 };
	if ( !RenderFrame_Validate( frame, errorBuffer, sizeof( errorBuffer ) ) )
	{
		Warning( "[renderbackend] gl: invalid frame %llu: %s\n",
			(unsigned long long)m_nFrameNumber, errorBuffer );
		m_bInFrame = false;
		return;
	}

	// Frame constants: one small block, replaced wholesale every frame.
	if ( frame.m_pFrameConstants && frame.m_nFrameConstantsBytes )
	{
		if ( FrameUploadConstants( frame.m_pFrameConstants, frame.m_nFrameConstantsBytes ) != RD_INVALID_PUSHCONST )
		{
			glBindBufferRange( GL_UNIFORM_BUFFER, frame.m_nFrameConstantBinding,
				m_nFrameUBO, 0, (GLsizeiptr)frame.m_nFrameConstantsBytes );
			m_Stats.m_nUploadBytes += frame.m_nFrameConstantsBytes;
		}
	}

	// Push constants: the caller laid its draw constants out with the UBO
	// alignment, so one append serves the submission and each draw just
	// re-binds an aligned range inside it.
	if ( frame.m_nPushConstantBytes > 0 && frame.m_pPushConstants )
	{
		uint32 nBytes = frame.m_nPushConstantBytes;
		if ( nBytes > m_StreamUBORing.m_nSize )
		{
			Warning( "[renderbackend] gl: push constant arena (%u bytes) exceeds the %u byte stream buffer\n",
				nBytes, m_StreamUBORing.m_nSize );
			nBytes = m_StreamUBORing.m_nSize;
		}

		if ( nBytes > 0 )
		{
			if ( m_StreamUBORing.m_pMapped )
			{
				const uint32 nOffset = GLStreamRing_Reserve( m_StreamUBORing, nBytes );
				memcpy( m_StreamUBORing.m_pMapped + nOffset, frame.m_pPushConstants, nBytes );
			}
			else
			{
				glNamedBufferData(m_nStreamUBO, (GLsizeiptr)m_StreamUBORing.m_nSize, NULL, GL_STREAM_DRAW);
				glNamedBufferSubData( m_nStreamUBO, 0, (GLsizeiptr)nBytes, frame.m_pPushConstants );
				m_StreamUBORing.m_nFrameOffset = 0;
			}
			m_Stats.m_nUploadBytes += nBytes;
		}
	}

	ApplyUploads( frame );

	m_bInFrame = true;
	m_Stats.m_flCpuRecordMs = ( Plat_FloatTime() - flStart ) * 1000.0;
}

void CGLOpenGLDevice::RenderFrame( const RenderFrame_t &frame )
{
	if ( !m_bInitialized || !m_bInFrame )
		return;

	double flStart = Plat_FloatTime();

	m_Stats.m_nPasses		= frame.m_nPassCount;
	m_Stats.m_nBindings		= frame.m_nBindingCount;
	// m_nDraws is counted by ExecuteDraw so it reflects what actually ran, not
	// what was submitted (a dropped draw must not be counted as executed).

	for ( uint32 nPass = 0; nPass < frame.m_nPassCount; nPass++ )
	{
		const RenderPassDesc_t &pass = frame.m_pPasses[nPass];
		ApplyPass( pass );

		if ( pass.m_bNoDraw )
			continue;

		for ( uint32 nDraw = 0; nDraw < pass.m_nDrawCount; nDraw++ )
		{
			const uint32 nIndex = pass.m_nFirstDraw + nDraw;
			if ( nIndex >= frame.m_nDrawCount )
				break;

			ExecuteDraw( frame, frame.m_pDraws[nIndex] );
		}
	}

	m_Stats.m_flCpuRecordMs += ( Plat_FloatTime() - flStart ) * 1000.0;
}

void CGLOpenGLDevice::EndFrame( RenderFrame_t &frame )
{
	if ( !m_bInitialized )
		return;

	m_bInFrame = false;

	// Fence the persistently mapped stream rings this submission wrote, so a
	// later submission can tell when the GPU is done reading them.
	for ( int i = 0; i < m_FrameStreamWrites.Count(); i++ )
	{
		GLBuffer_t *pBuffer = m_Buffers.Get( m_FrameStreamWrites[i] );
		if ( pBuffer && pBuffer->m_Ring.m_bFramePending )
			GLStreamRing_Fence( pBuffer->m_Ring );
	}

	if ( m_StreamUBORing.m_bFramePending )
		GLStreamRing_Fence( m_StreamUBORing );

	// Submissions may be recorded several times per engine frame.  The caller
	// owns presentation and flushes once at the end, so a flush per submission
	// would only add driver round trips in the middle of a frame.
	m_nCompletedFrame = m_nFrameNumber;
	m_nFrameNumber++;

	m_Buffers.CollectGarbage( m_nCompletedFrame );
	m_Textures.CollectGarbage( m_nCompletedFrame );
	m_Shaders.CollectGarbage( m_nCompletedFrame );
	m_Layouts.CollectGarbage( m_nCompletedFrame );
}

GLuint CGLOpenGLDevice::GetOrCreatePassFBO( const RenderPassDesc_t &pass )
{
	RenderHandle_t color = RenderHandle_Invalid();
	RenderHandle_t depth = pass.m_DepthTarget;

	if ( pass.m_nColorTargetCount > 0 )
		color = pass.m_ColorTargets[0];

	// No attachments: the pass targets the default framebuffer (back buffer).
	if ( !RenderHandle_IsValid( color ) && !RenderHandle_IsValid( depth ) )
		return 0;

	// Single attachment: the texture's own FBO already describes the pass.
	if ( pass.m_nColorTargetCount <= 1 && !RenderHandle_IsValid( depth ) )
	{
		const GLTexture_t *pColor = RenderHandle_IsValid( color ) ? m_Textures.Get( color ) : NULL;
		return pColor ? pColor->m_nFBO : 0;
	}

	if ( !RenderHandle_IsValid( color ) && RenderHandle_IsValid( depth ) )
	{
		const GLTexture_t *pDepth = m_Textures.Get( depth );
		return pDepth ? pDepth->m_nFBO : 0;
	}

	// Colour + depth: a combined FBO, cached by the handle pair.
	for ( int i = 0; i < m_PassFBOs.Count(); i++ )
	{
		if ( RenderHandle_Equals( m_PassFBOs[i].m_Color, color ) &&
			 RenderHandle_Equals( m_PassFBOs[i].m_Depth, depth ) )
		{
			return m_PassFBOs[i].m_nFBO;
		}
	}

	const GLTexture_t *pColor = RenderHandle_IsValid( color ) ? m_Textures.Get( color ) : NULL;
	const GLTexture_t *pDepth = RenderHandle_IsValid( depth ) ? m_Textures.Get( depth ) : NULL;
	if ( !pColor )
		return 0;

	GLuint nFBO = 0;
	glCreateFramebuffers( 1, &nFBO );
	AttachFramebufferTexture( nFBO, GL_COLOR_ATTACHMENT0, *pColor );
	glNamedFramebufferDrawBuffer( nFBO, GL_COLOR_ATTACHMENT0 );
	glNamedFramebufferReadBuffer( nFBO, GL_COLOR_ATTACHMENT0 );

	if ( pDepth )
	{
		GLenum attachment = ( pDepth->m_Format == RENDER_FORMAT_D24S8 )
			? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT;
		AttachFramebufferTexture( nFBO, attachment, *pDepth );
	}

	GLenum nStatus = glCheckNamedFramebufferStatus( nFBO, GL_FRAMEBUFFER );

	if ( nStatus != GL_FRAMEBUFFER_COMPLETE )
	{
		Warning( "[renderbackend] gl: combined pass framebuffer incomplete (0x%04X)\n", (unsigned)nStatus );
		glDeleteFramebuffers( 1, &nFBO );
		return 0;
	}

	GLPassFBOEntry_t entry;
	entry.m_Color	= color;
	entry.m_Depth	= depth;
	entry.m_nFBO	= nFBO;
	m_PassFBOs.AddToTail( entry );

	return nFBO;
}

void CGLOpenGLDevice::ApplyPass( const RenderPassDesc_t &pass )
{
	GLuint nFBO = GetOrCreatePassFBO( pass );
	if ( m_State.m_nDrawFBO != nFBO )
	{
		glBindFramebuffer( GL_FRAMEBUFFER, nFBO );
		m_State.m_nDrawFBO = nFBO;
	}

	const int32 nWidth  = ( pass.m_nWidth  > 0 ) ? pass.m_nWidth  : m_nWidth;
	const int32 nHeight = ( pass.m_nHeight > 0 ) ? pass.m_nHeight : m_nHeight;
	m_State.m_nPassHeight = nHeight;

	if ( m_State.m_nViewport[0] != pass.m_nX || m_State.m_nViewport[1] != pass.m_nY ||
		 m_State.m_nViewport[2] != nWidth || m_State.m_nViewport[3] != nHeight )
	{
		glViewport( pass.m_nX, pass.m_nY, nWidth, nHeight );
		m_State.m_nViewport[0] = pass.m_nX;
		m_State.m_nViewport[1] = pass.m_nY;
		m_State.m_nViewport[2] = nWidth;
		m_State.m_nViewport[3] = nHeight;
	}

	GLbitfield nMask = 0;
	if ( pass.m_bClearColor ) nMask |= GL_COLOR_BUFFER_BIT;
	if ( pass.m_bClearDepth ) nMask |= GL_DEPTH_BUFFER_BIT;
	if ( pass.m_bClearStencil ) nMask |= GL_STENCIL_BUFFER_BIT;
	if ( !nMask ) return;

	// A pass clear covers its attachment, regardless of the preceding draw's
	// write masks or scissor. Temporary overrides never change cached values.
	const bool restoreColorMask = pass.m_bClearColor && (!m_State.m_bColorMask || !m_State.m_bAlphaMask);
	const bool restoreDepthMask = pass.m_bClearDepth && !m_State.m_bDepthWrite;
	const bool restoreScissor = m_State.m_bScissor;
	GLint stencilMaskFront = 0, stencilMaskBack = 0;
	if ( restoreColorMask ) glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	if ( restoreDepthMask ) glDepthMask( GL_TRUE );
	if ( restoreScissor ) glDisable( GL_SCISSOR_TEST );
	if ( pass.m_bClearStencil )
	{
		glGetIntegerv( GL_STENCIL_WRITEMASK, &stencilMaskFront );
		glGetIntegerv( GL_STENCIL_BACK_WRITEMASK, &stencilMaskBack );
		glStencilMaskSeparate( GL_FRONT, ~0u );
		glStencilMaskSeparate( GL_BACK, ~0u );
		glClearStencil( (GLint)pass.m_nClearStencil );
	}
	if ( pass.m_bClearColor )
		glClearColor( pass.m_ClearColor[0], pass.m_ClearColor[1], pass.m_ClearColor[2], pass.m_ClearColor[3] );
	if ( pass.m_bClearDepth ) glClearDepth( (GLdouble)pass.m_flClearDepth );
	glClear( nMask );
	if ( restoreColorMask )
	{
		const GLboolean rgb = m_State.m_bColorMask ? GL_TRUE : GL_FALSE;
		glColorMask( rgb, rgb, rgb, m_State.m_bAlphaMask ? GL_TRUE : GL_FALSE );
	}
	if ( restoreDepthMask ) glDepthMask( GL_FALSE );
	if ( restoreScissor ) glEnable( GL_SCISSOR_TEST );
	if ( pass.m_bClearStencil )
	{
		glStencilMaskSeparate( GL_FRONT, (GLuint)stencilMaskFront );
		glStencilMaskSeparate( GL_BACK, (GLuint)stencilMaskBack );
	}
}

void CGLOpenGLDevice::ApplyPipeline( const RenderPipelineKey_t &key )
{
	GLuint nProgram = GetOrCreateProgram( key.m_VertexShader, key.m_PixelShader );
	if ( nProgram && m_State.m_nProgram != nProgram )
	{
		glUseProgram( nProgram );
		m_State.m_nProgram = nProgram;
		m_Stats.m_nPipelineSwitches++;
	}

	SetDepthTest( key.m_bDepthTest );
	if ( key.m_bDepthTest )
		SetDepthFunc( key.m_DepthFunc );

	SetDepthWrite( key.m_bDepthWrite );
	SetCull( key.m_bCullEnable, key.m_CullMode );
	SetBlend( key.m_bBlendEnable, key );
	SetFillMode( key.m_FillMode );
	SetSRGBWrite( key.m_bSRGBWrite );
	SetScissor( key.m_bScissorEnable );
	SetScissorRect( key );
	SetStencil( key );

	if ( m_State.m_bColorMask != (bool)key.m_bColorWrite ||
		m_State.m_bAlphaMask != (bool)key.m_bAlphaWrite )
	{
		const GLboolean rgb = key.m_bColorWrite ? GL_TRUE : GL_FALSE;
		glColorMask( rgb, rgb, rgb, key.m_bAlphaWrite ? GL_TRUE : GL_FALSE );
		m_State.m_bColorMask = key.m_bColorWrite;
		m_State.m_bAlphaMask = key.m_bAlphaWrite;
	}

	if ( m_State.m_bPolyOffsetFill != key.m_bDepthBias )
	{
		if ( key.m_bDepthBias )
		{
			glEnable( GL_POLYGON_OFFSET_FILL );
			// The packet carries a boolean, not a slope/unit pair; shadow and
			// decal passes in Source use these values, so they are the default.
			glPolygonOffset( -1.0f, -1.0f );
		}
		else
		{
			glDisable( GL_POLYGON_OFFSET_FILL );
		}

		m_State.m_bPolyOffsetFill = key.m_bDepthBias;
	}

	if ( m_State.m_bAlphaToCoverage != (bool)key.m_bAlphaToCoverage )
	{
		if ( key.m_bAlphaToCoverage )	glEnable( GL_SAMPLE_ALPHA_TO_COVERAGE );
		else							glDisable( GL_SAMPLE_ALPHA_TO_COVERAGE );

		m_State.m_bAlphaToCoverage = key.m_bAlphaToCoverage;
	}
}

void CGLOpenGLDevice::ApplyVertexStreams( const RenderFrame_t &frame, const RenderDrawItem_t &draw )
{
	const GLLayout_t *pLayout = m_Layouts.Get( draw.m_Pipeline.m_VertexLayout );
	if ( !pLayout )
	{
		m_Stats.m_nDrawsDropped++;
		return;
	}

	if ( m_State.m_nVAO != pLayout->m_nVAO )
	{
		glBindVertexArray( pLayout->m_nVAO );
		m_State.m_nVAO = pLayout->m_nVAO;
		// The element buffer belongs to the VAO; the new one's is unknown.
		m_State.m_nElementBuffer = 0xFFFFFFFF;
	}

	for ( uint32 i = 0; i < draw.m_nVertexStreamCount && i < RD_MAX_VERTEX_BUFFERS; i++ )
	{
		const RenderVertexStream_t &stream = frame.m_pVertexStreams[draw.m_nFirstVertexStream + i];
		const GLBuffer_t *pBuffer = m_Buffers.Get( stream.m_Handle );
		if ( !pBuffer )
			continue;

		// BindVertexBuffer only changes the current VAO's binding point, so a
		// draw never inherits a neighbour's vertex buffer.  Stream buffers add
		// the ring offset this submission wrote at.
		glBindVertexBuffer( (GLuint)i, pBuffer->m_nBuffer,
			(GLintptr)( stream.m_nOffset + pBuffer->m_Ring.m_nFrameOffset ), (GLsizei)stream.m_nStride );
		m_Stats.m_nBufferBinds++;
	}

	GLuint nElementBuffer = 0;
	if ( RenderHandle_IsValid( draw.m_IndexBuffer ) )
	{
		const GLBuffer_t *pIndex = m_Buffers.Get( draw.m_IndexBuffer );
		nElementBuffer = pIndex ? pIndex->m_nBuffer : 0;
	}
	if ( m_State.m_nElementBuffer != nElementBuffer )
	{
		glVertexArrayElementBuffer( pLayout->m_nVAO, nElementBuffer );
		m_State.m_nElementBuffer = nElementBuffer;
	}
}

void CGLOpenGLDevice::ApplyBindings( const RenderFrame_t &frame, const RenderDrawItem_t &draw )
{
	for ( uint32 i = 0; i < draw.m_nBindingCount; i++ )
	{
		const RenderBinding_t &binding = frame.m_pBindings[draw.m_nFirstBinding + i];

		switch ( binding.m_Type )
		{
		case RENDER_BIND_CONSTANT_BUFFER:
		{
			const GLBuffer_t *pBuffer = m_Buffers.Get( binding.m_Handle );
			if ( !pBuffer )
				break;

			const uint32 nSize = binding.m_nSize ? binding.m_nSize : ( pBuffer->m_nSize - binding.m_nOffset );
			glBindBufferRange( GL_UNIFORM_BUFFER, binding.m_nSlot, pBuffer->m_nBuffer,
				(GLintptr)binding.m_nOffset, (GLsizeiptr)nSize );
			m_Stats.m_nBufferBinds++;
			break;
		}

		case RENDER_BIND_STORAGE_BUFFER:
		{
			const GLBuffer_t *pBuffer = m_Buffers.Get( binding.m_Handle );
			if ( !pBuffer )
				break;

			const uint32 nSize = binding.m_nSize ? binding.m_nSize : ( pBuffer->m_nSize - binding.m_nOffset );
			glBindBufferRange( GL_SHADER_STORAGE_BUFFER, binding.m_nSlot, pBuffer->m_nBuffer,
				(GLintptr)binding.m_nOffset, (GLsizeiptr)nSize );
			m_Stats.m_nBufferBinds++;
			break;
		}

		case RENDER_BIND_TEXTURE:
		{
			const GLTexture_t *pTexture = m_Textures.Get( binding.m_Handle );
			if ( !pTexture )
				break;

			const GLuint nUnit = binding.m_nSlot;
			if ( nUnit >= GL_MAX_TEXTURE_SLOTS )
				break;

			if ( m_State.m_nTexture[nUnit] != pTexture->m_nTexture )
			{
				glBindTextureUnit( nUnit, pTexture->m_nTexture );
				m_State.m_nTexture[nUnit] = pTexture->m_nTexture;
			}

			m_Stats.m_nTextureBinds++;
			break;
		}

		case RENDER_BIND_SAMPLER:
			// Sampler state is carried inline on the texture binding; a
			// standalone sampler binding has nothing left to apply in v1.
			break;

		default:
			break;
		}
	}
}

void CGLOpenGLDevice::ExecuteDraw( const RenderFrame_t &frame, const RenderDrawItem_t &draw )
{
	ApplyPipeline( draw.m_Pipeline );
	ApplyVertexStreams( frame, draw );
	ApplyBindings( frame, draw );

	// Per-draw constants: the block was appended to the stream ring in
	// BeginFrame, so this is only a range bind.
	if ( draw.m_nPushConstantBytes > 0 )
	{
		glBindBufferRange( GL_UNIFORM_BUFFER, GL_PUSHCONST_SLOT, m_nStreamUBO,
			(GLintptr)( m_StreamUBORing.m_nFrameOffset + draw.m_nFirstPushConstant ),
			(GLsizeiptr)draw.m_nPushConstantBytes );
	}

	const GLenum nMode = ToGLPrimitive( draw.m_PrimitiveType );

	if ( RenderHandle_IsValid( draw.m_IndexBuffer ) )
	{
		const GLBuffer_t *pIndex = m_Buffers.Get( draw.m_IndexBuffer );
		if ( !pIndex )
		{
			m_Stats.m_nDrawsDropped++;
			return;
		}

		// Convention: an index buffer stores its element size (2 or 4) in
		// m_nStructureStride, set by the recorder from MaterialIndexFormat_t.
		const bool b32Bit = ( pIndex->m_nStride == 4 );
		const GLenum nType = b32Bit ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT;
		const uint32 nStride = b32Bit ? 4u : 2u;
		const void *pOffset = (const void *)(uintp)( draw.m_nFirstIndex * nStride + pIndex->m_Ring.m_nFrameOffset );

		if ( draw.m_nBaseVertex != 0 )
		{
			glDrawElementsBaseVertex( nMode, (GLsizei)draw.m_nIndexCount, nType, pOffset,
				(GLint)draw.m_nBaseVertex );
		}
		else
		{
			glDrawElements( nMode, (GLsizei)draw.m_nIndexCount, nType, pOffset );
		}
	}
	else
	{
		glDrawArrays( nMode, (GLint)draw.m_nBaseVertex, (GLsizei)draw.m_nIndexCount );
	}

	m_Stats.m_nDraws++;
}


//-----------------------------------------------------------------------------
// Accessor used by the factory and by tests
//-----------------------------------------------------------------------------
static CGLOpenGLDevice s_GLOpenGLDevice;

unsigned int RenderDeviceGL_GetNativeTexture( IRenderDevice *pDevice, RenderHandle_t handle )
{
	return pDevice == &s_GLOpenGLDevice ? s_GLOpenGLDevice.GetNativeTexture( handle ) : 0;
}

void RenderDeviceGL_CheckErrors( IRenderDevice *pDevice, const char *pWhere )
{
	if ( pDevice == &s_GLOpenGLDevice )
		s_GLOpenGLDevice.CheckErrors( pWhere );
}

bool RenderDeviceGL_LinkProgram( IRenderDevice *pDevice, RenderHandle_t vertexShader, RenderHandle_t pixelShader )
{
	return pDevice == &s_GLOpenGLDevice ? s_GLOpenGLDevice.LinkProgram( vertexShader, pixelShader ) : false;
}

IRenderDevice *RenderDevice_CreateGL( const char *pDeviceName )
{
	if ( pDeviceName && pDeviceName[0] &&
		 V_stricmp( pDeviceName, "gl" ) != 0 &&
		 V_stricmp( pDeviceName, "opengl" ) != 0 )
	{
		return NULL;
	}

	return &s_GLOpenGLDevice;
}













