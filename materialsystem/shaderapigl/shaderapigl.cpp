//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
// $NoKeywords: $
//
//===========================================================================//

#include "utlvector.h"
#include "materialsystem/imaterialsystem.h"
#include "IHardwareConfigInternal.h"
#include "shadersystem.h"
#include "shaderapi/ishaderutil.h"
#include "shaderapi/ishaderapi.h"
#include "materialsystem/imesh.h"
#include "tier0/dbg.h"
#include "materialsystem/idebugtextureinfo.h"
#include "materialsystem/deformations.h"
#include "shaderapigl_textures.h"
#include "shaderapigl_state.h"
#include "shaderapigl_backend.h"
#include "../shaderapidx9/meshbase.h"

extern IShaderUtil* g_pShaderUtil;

//-----------------------------------------------------------------------------
// shaderapigl: the OpenGL 4.6 backend.
//
// This file is derived from shaderapiempty, so every IShaderAPI / IShaderShadow /
// IShaderDevice method has a stub.  What differs is that SetMode creates a real
// GL context on the game window and the clear / viewport / present paths issue
// GL calls.  Material drawing (BeginPass/RenderPass/IMesh) is filled in next.
//-----------------------------------------------------------------------------
#include <windows.h>
#pragma comment( lib, "opengl32.lib" )
#pragma comment( lib, "gdi32.lib" )
#pragma comment( lib, "user32.lib" )
#include "../../renderbackend/glad/glad.h"
#include "shaderapigl_runtime.h"
#include "shaderapigl_textures.h"
#include "itextureinternal.h"
#include "tier1/KeyValues.h"
#include "tier1/convar.h"

// This is Source's material-family compatibility level. Rendering remains GL.
static const int GL46_MAX_MATERIAL_LEVEL = 90;
static int s_nMaterialLevel = GL46_MAX_MATERIAL_LEVEL;
static int GL46_MaterialLevel( int requested )
{
	if ( requested == 0 ) return GL46_MAX_MATERIAL_LEVEL;
	if ( requested < 81 ) return 80;
	return requested < 90 ? 81 : GL46_MAX_MATERIAL_LEVEL;
}

static HWND		s_hGLWindow = NULL;
static HDC		s_hGLDC = NULL;
static HGLRC	s_hGLRC = NULL;

//-----------------------------------------------------------------------------
// Multisample (WGL_ARB_multisample).  MSAA applies to the default framebuffer,
// so it is chosen through the window's pixel format, which can only be set
// once per window.  The driver's offerings are probed once on a throwaway
// window; SupportsMSAAMode reports from that cache and SetMode requests the
// user's mat_antialias level while the real window's format is being picked.
//-----------------------------------------------------------------------------
#define WGL_DRAW_TO_WINDOW_ARB   0x2001
#define WGL_SUPPORT_OPENGL_ARB   0x2010
#define WGL_DOUBLE_BUFFER_ARB    0x2011
#define WGL_PIXEL_TYPE_ARB       0x2013
#define WGL_TYPE_RGBA_ARB        0x202B
#define WGL_COLOR_BITS_ARB       0x2014
#define WGL_DEPTH_BITS_ARB       0x2022
#define WGL_STENCIL_BITS_ARB     0x2023
#define WGL_SAMPLE_BUFFERS_ARB   0x2041
#define WGL_SAMPLES_ARB          0x2042

// One bit per offered sample count: bit0=2x, bit1=4x, bit2=6x, bit3=8x.
static unsigned	s_nMSAAModeMask = 0;
static int		s_nMaxMSAASamples = 0;	// largest offered sample count (0 = none)
static int		s_nCurrentAASamples = 1;	// samples of the live window's pixel format
static bool		s_bMSAAProbed = false;
typedef BOOL( WINAPI * PFN_WGLCHOOSEPIXELFORMATARB )( HDC, const int *, const FLOAT *, UINT, int *, UINT * );
static PFN_WGLCHOOSEPIXELFORMATARB s_pfnChoosePixelFormatARB = NULL;

// Swap interval (WGL_EXT_swap_control).  Without it the driver default rules
// and the engine's mat_vsync flag does nothing.
typedef BOOL( WINAPI * PFN_WGLSWAPINTERVALEXT )( int );
static PFN_WGLSWAPINTERVALEXT s_pfnSwapIntervalEXT = NULL;
static bool	s_bVSync = false;
static bool	s_bVSyncValid = false;	// never applied yet: always write the interval once
static void GL46_ApplySwapInterval( bool bEnable, const char *pReason )
{
	if ( !s_pfnSwapIntervalEXT && s_hGLRC )
		s_pfnSwapIntervalEXT = (PFN_WGLSWAPINTERVALEXT)wglGetProcAddress( "wglSwapIntervalEXT" );
	if ( !s_pfnSwapIntervalEXT )
		return;
	if ( s_bVSyncValid && s_bVSync == bEnable )
		return;
	s_bVSyncValid = true;
	s_bVSync = bEnable;
	if ( s_hGLRC && wglGetCurrentContext() != s_hGLRC && !wglMakeCurrent( s_hGLDC, s_hGLRC ) )
		return;
	s_pfnSwapIntervalEXT( bEnable ? 1 : 0 );
	Msg( "[shaderapigl] vsync %s (%s)\n", bEnable ? "on" : "off", pReason );
}

static bool GL46_TryChooseMSAAFormat( HDC dc, int nSamples, int *pFormat )
{
	const int attribs[] =
	{
		WGL_DRAW_TO_WINDOW_ARB, GL_TRUE,
		WGL_SUPPORT_OPENGL_ARB, GL_TRUE,
		WGL_DOUBLE_BUFFER_ARB, GL_TRUE,
		WGL_PIXEL_TYPE_ARB, WGL_TYPE_RGBA_ARB,
		WGL_COLOR_BITS_ARB, 32,
		WGL_DEPTH_BITS_ARB, 24,
		WGL_STENCIL_BITS_ARB, 8,
		WGL_SAMPLE_BUFFERS_ARB, GL_TRUE,
		WGL_SAMPLES_ARB, nSamples,
		0,
	};
	const float fAttribs[] = { 0.0f };
	UINT numFormats = 0;
	int chosen = 0;
	if ( !s_pfnChoosePixelFormatARB ||
		 !s_pfnChoosePixelFormatARB( dc, attribs, fAttribs, 1, &chosen, &numFormats ) ||
		 numFormats == 0 || !chosen )
	{
		return false;
	}
	*pFormat = chosen;
	return true;
}

static void GL46_ProbeMultisampleFormats()
{
	if ( s_bMSAAProbed )
		return;
	s_bMSAAProbed = true;

	WNDCLASSA wc = {};
	wc.style = CS_OWNDC;
	wc.lpfnWndProc = DefWindowProcA;
	wc.hInstance = GetModuleHandleA( NULL );
	wc.lpszClassName = "GL46MSAAProbe";
	if ( !RegisterClassA( &wc ) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS )
		return;

	HWND hwnd = CreateWindowExA( 0, wc.lpszClassName, "", WS_POPUP, 0, 0, 8, 8, NULL, NULL, wc.hInstance, NULL );
	if ( !hwnd )
		return;

	HDC dc = GetDC( hwnd );
	PIXELFORMATDESCRIPTOR pfd = {};
	pfd.nSize = sizeof( pfd );
	pfd.nVersion = 1;
	pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
	pfd.iPixelType = PFD_TYPE_RGBA;
	pfd.cColorBits = 32;
	pfd.cDepthBits = 24;
	pfd.cStencilBits = 8;
	int format = ChoosePixelFormat( dc, &pfd );
	if ( format && SetPixelFormat( dc, format, &pfd ) )
	{
		HGLRC rc = wglCreateContext( dc );
		if ( rc && wglMakeCurrent( dc, rc ) )
		{
			s_pfnChoosePixelFormatARB = (PFN_WGLCHOOSEPIXELFORMATARB)wglGetProcAddress( "wglChoosePixelFormatARB" );
			if ( s_pfnChoosePixelFormatARB )
			{
				const int candidates[] = { 8, 6, 4, 2 };
				for ( int i = 0; i < ARRAYSIZE( candidates ); ++i )
				{
					int chosen = 0;
					if ( GL46_TryChooseMSAAFormat( dc, candidates[i], &chosen ) )
					{
						s_nMSAAModeMask |= 1u << ( candidates[i] >> 1 );
						s_nMaxMSAASamples = MAX( s_nMaxMSAASamples, candidates[i] );
					}
				}
			}
			wglMakeCurrent( NULL, NULL );
			wglDeleteContext( rc );
		}
	}
	ReleaseDC( hwnd, dc );
	DestroyWindow( hwnd );
}



//-----------------------------------------------------------------------------
// The empty mesh
//-----------------------------------------------------------------------------
class CGLMesh : public IMesh
{
public:
	CGLMesh( bool bIsDynamic );
	virtual ~CGLMesh();

	// FIXME: Make this work! Unsupported methods of IIndexBuffer + IVertexBuffer
	virtual bool Lock( int nMaxIndexCount, bool bAppend, IndexDesc_t& desc );
	virtual void Unlock( int nWrittenIndexCount, IndexDesc_t& desc );
	virtual void ModifyBegin( bool bReadOnly, int nFirstIndex, int nIndexCount, IndexDesc_t& desc );
	virtual void ModifyEnd( IndexDesc_t& desc );
	virtual void Spew( int nIndexCount, const IndexDesc_t & desc );
	virtual void ValidateData( int nIndexCount, const IndexDesc_t &desc );
	virtual bool Lock( int nVertexCount, bool bAppend, VertexDesc_t &desc );
	virtual void Unlock( int nVertexCount, VertexDesc_t &desc );
	virtual void Spew( int nVertexCount, const VertexDesc_t &desc );
	virtual void ValidateData( int nVertexCount, const VertexDesc_t & desc );
	virtual bool IsDynamic() const { return m_bIsDynamic; }
	virtual void BeginCastBuffer( VertexFormat_t format ) { SetFormat( format ); }
	virtual void BeginCastBuffer( MaterialIndexFormat_t format );
	virtual void EndCastBuffer( ) {}
	virtual int GetRoomRemaining() const;
	virtual MaterialIndexFormat_t IndexFormat() const { return MATERIAL_INDEX_FORMAT_16BIT; }
	void SetFormat( VertexFormat_t format );
	void Configure( VertexFormat_t format, IMaterial *material, IMesh *vertices = NULL, IMesh *indices = NULL );
	bool GetData( GL46MeshData &data ) const;

	void LockMesh( int numVerts, int numIndices, MeshDesc_t& desc );
	void UnlockMesh( int numVerts, int numIndices, MeshDesc_t& desc );

	void ModifyBeginEx( bool bReadOnly, int firstVertex, int numVerts, int firstIndex, int numIndices, MeshDesc_t& desc );
	void ModifyBegin( int firstVertex, int numVerts, int firstIndex, int numIndices, MeshDesc_t& desc );
	void ModifyEnd( MeshDesc_t& desc );

	// returns the # of vertices (static meshes only)
	int  VertexCount() const;

	// Sets the primitive type
	void SetPrimitiveType( MaterialPrimitiveType_t type );
	 
	// Draws the entire mesh
	void Draw(int firstIndex, int numIndices);

	void Draw(CPrimList *pPrims, int nPrims);

	// Copy verts and/or indices to a mesh builder. This only works for temp meshes!
	virtual void CopyToMeshBuilder( 
		int iStartVert,		// Which vertices to copy.
		int nVerts, 
		int iStartIndex,	// Which indices to copy.
		int nIndices, 
		int indexOffset,	// This is added to each index.
		CMeshBuilder &builder );

	// Spews the mesh data
	void Spew( int numVerts, int numIndices, const MeshDesc_t & desc );

	void ValidateData( int numVerts, int numIndices, const MeshDesc_t & desc );

	// gets the associated material
	IMaterial* GetMaterial();

	void SetColorMesh( IMesh *pColorMesh, int nVertexOffset )
	{
		if ( nVertexOffset < 0 ) Error( "[shaderapigl] negative color stream byte offset\n" );
		m_pColorMesh = static_cast<CGLMesh *>( pColorMesh );
		m_nColorOffsetInBytes = nVertexOffset;
	}

	virtual int IndexCount() const { return m_nIndexCount; }
	virtual void SetFlexMesh( IMesh *pMesh, int nVertexOffset )
	{
		if ( nVertexOffset < 0 ) Error( "[shaderapigl] negative flex stream byte offset\n" );
		m_pFlexMesh = static_cast<CGLMesh *>( pMesh );
		m_nFlexOffsetInBytes = nVertexOffset;
	}
	virtual void DisableFlexMesh() { m_pFlexMesh = NULL; m_nFlexOffsetInBytes = 0; }
	virtual void MarkAsDrawn() {}
	virtual unsigned ComputeMemoryUsed() { return m_VertexMemory.Count() + m_IndexMemory.Count() * sizeof(unsigned short); }
	virtual VertexFormat_t GetVertexFormat() const { return m_VertexFormat; }

	virtual IMesh *GetMesh()
	{
		return this;
	}

private:
	CUtlVector<unsigned char> m_VertexMemory;
	CUtlVector<unsigned short> m_IndexMemory;
	VertexFormat_t m_VertexFormat;
	MaterialPrimitiveType_t m_PrimitiveType;
	IMaterial *m_pMaterial;
	CGLMesh *m_pVertexOverride;
	CGLMesh *m_pIndexOverride;
	CGLMesh *m_pColorMesh;
	CGLMesh *m_pFlexMesh;
	int m_nColorOffsetInBytes;
	int m_nFlexOffsetInBytes;
	int m_nVertexCount, m_nIndexCount;
	int m_nVertexLockFirst, m_nVertexLockCount;
	int m_nIndexLockFirst, m_nIndexLockCount;
	bool m_bVertexLocked, m_bIndexLocked;
	bool m_bIsDynamic;
};


struct GL46VertexBinding
{
	IVertexBuffer *buffer;
	int offset, firstVertex, vertexCount;
	VertexFormat_t usage;
	GL46VertexBinding() : buffer(NULL), offset(0), firstVertex(0), vertexCount(0), usage(0) {}
};

struct GL46BufferBindings
{
	GL46VertexBinding streams[4];
	IIndexBuffer *indices;
	int indexOffset;
	GL46BufferBindings() : indices(NULL), indexOffset(0) {}
};

static bool GL46_SliceVertexBinding( const GL46VertexBinding &binding, GL46MeshData &data );

//-----------------------------------------------------------------------------
// The empty shader shadow
//-----------------------------------------------------------------------------
class CShaderShadowGL : public IShaderShadow
{
public:
	CShaderShadowGL();
	virtual ~CShaderShadowGL();

	// Sets the default *shadow* state
	void SetDefaultState();

	// Methods related to depth buffering
	void DepthFunc( ShaderDepthFunc_t depthFunc );
	void EnableDepthWrites( bool bEnable );
	void EnableDepthTest( bool bEnable );
	void EnablePolyOffset( PolygonOffsetMode_t nOffsetMode );

	// Suppresses/activates color writing 
	void EnableColorWrites( bool bEnable );
	void EnableAlphaWrites( bool bEnable );

	// Methods related to alpha blending
	void EnableBlending( bool bEnable );
	void BlendFunc( ShaderBlendFactor_t srcFactor, ShaderBlendFactor_t dstFactor );

	// Alpha testing
	void EnableAlphaTest( bool bEnable );
	void AlphaFunc( ShaderAlphaFunc_t alphaFunc, float alphaRef /* [0-1] */ );

	// Wireframe/filled polygons
	void PolyMode( ShaderPolyModeFace_t face, ShaderPolyMode_t polyMode );

	// Back face culling
	void EnableCulling( bool bEnable );
	
	// constant color + transparency
	void EnableConstantColor( bool bEnable );

	// Indicates the vertex format for use with a vertex shader
	// The flags to pass in here come from the VertexFormatFlags_t enum
	// If pTexCoordDimensions is *not* specified, we assume all coordinates
	// are 2-dimensional
	void VertexShaderVertexFormat( unsigned int nFlags, 
		int nTexCoordCount, int* pTexCoordDimensions, int nUserDataSize );
	
	// Indicates we're going to light the model
	void EnableLighting( bool bEnable );
	void EnableSpecular( bool bEnable );

	// vertex blending
	void EnableVertexBlend( bool bEnable );

	// per texture unit stuff
	void OverbrightValue( TextureStage_t stage, float value );
	void EnableTexture( Sampler_t stage, bool bEnable );
	void EnableTexGen( TextureStage_t stage, bool bEnable );
	void TexGen( TextureStage_t stage, ShaderTexGenParam_t param );

	// alternate method of specifying per-texture unit stuff, more flexible and more complicated
	// Can be used to specify different operation per channel (alpha/color)...
	void EnableCustomPixelPipe( bool bEnable );
	void CustomTextureStages( int stageCount );
	void CustomTextureOperation( TextureStage_t stage, ShaderTexChannel_t channel, 
		ShaderTexOp_t op, ShaderTexArg_t arg1, ShaderTexArg_t arg2 );

	// indicates what per-vertex data we're providing
	void DrawFlags( unsigned int drawFlags );

	// A simpler method of dealing with alpha modulation
	void EnableAlphaPipe( bool bEnable );
	void EnableConstantAlpha( bool bEnable );
	void EnableVertexAlpha( bool bEnable );
	void EnableTextureAlpha( TextureStage_t stage, bool bEnable );

	// GR - Separate alpha blending
	void EnableBlendingSeparateAlpha( bool bEnable );
	void BlendFuncSeparateAlpha( ShaderBlendFactor_t srcFactor, ShaderBlendFactor_t dstFactor );

	// Sets the vertex and pixel shaders
	void SetVertexShader( const char *pFileName, int vshIndex );
	void SetPixelShader( const char *pFileName, int pshIndex );

	// Convert from linear to gamma color space on writes to frame buffer.
	void EnableSRGBWrite( bool bEnable )
	{
		GL46_GetState().shadowPipeline.srgbWrite = bEnable;
	}

	void EnableSRGBRead( Sampler_t stage, bool bEnable )
	{
		if ( (unsigned)stage < 16 ) GL46_GetState().shadowPipeline.samplers[stage].srgbRead = bEnable;
	}

	virtual void FogMode( ShaderFogMode_t fogMode )
	{
		GL46_GetState().shadowPipeline.fogMode = fogMode;
	}

	virtual void DisableFogGammaCorrection( bool bDisable )
	{
		GL46_GetState().shadowPipeline.disableFogGammaCorrection = bDisable;
	}

	virtual void SetDiffuseMaterialSource( ShaderMaterialSource_t materialSource )
	{
		GL46_GetState().shadowPipeline.diffuseMaterialSource = materialSource;
	}

	virtual void SetMorphFormat( MorphFormat_t flags )
	{
		GL46_GetState().shadowPipeline.morphFormat = flags;
	}

	virtual void EnableStencil( bool bEnable )
	{
		GL46_GetState().shadowPipeline.stencil = bEnable;
	}
	virtual void StencilFunc( ShaderStencilFunc_t stencilFunc )
	{
		GL46_GetState().shadowPipeline.stencilFunc = stencilFunc;
	}
	virtual void StencilPassOp( ShaderStencilOp_t stencilOp )
	{
		GL46_GetState().shadowPipeline.stencilPass = stencilOp;
	}
	virtual void StencilFailOp( ShaderStencilOp_t stencilOp )
	{
		GL46_GetState().shadowPipeline.stencilFail = stencilOp;
	}
	virtual void StencilDepthFailOp( ShaderStencilOp_t stencilOp )
	{
		GL46_GetState().shadowPipeline.stencilDepthFail = stencilOp;
	}
	virtual void StencilReference( int nReference )
	{
		GL46_GetState().shadowPipeline.stencilReference = nReference;
	}
	virtual void StencilMask( int nMask )
	{
		GL46_GetState().shadowPipeline.stencilMask = nMask;
	}
	virtual void StencilWriteMask( int nMask )
	{
		GL46_GetState().shadowPipeline.stencilWriteMask = nMask;
	}

	virtual void ExecuteCommandBuffer( uint8 *pBuf ) 
	{
	}
	// Alpha to coverage
	void EnableAlphaToCoverage( bool bEnable );
	
	virtual void SetShadowDepthFiltering( Sampler_t stage )
	{
		if ( (unsigned)stage < 16 ) GL46_GetState().shadowPipeline.samplers[stage].shadowDepthFiltering = true;
	}

	virtual void BlendOp( ShaderBlendOp_t blendOp ) {
		GL46_GetState().shadowPipeline.blendOp = blendOp;
	}
	virtual void BlendOpSeparateAlpha( ShaderBlendOp_t blendOp ) {
		GL46_GetState().shadowPipeline.alphaBlendOp = blendOp;
	}


};


//-----------------------------------------------------------------------------
// The DX8 implementation of the shader device
//-----------------------------------------------------------------------------
class CShaderDeviceGL : public IShaderDevice
{
public:
	CShaderDeviceGL() : m_DynamicMesh( true ), m_Mesh( false ) {}

	// Methods of IShaderDevice
	virtual int GetCurrentAdapter() const { return 0; }
	virtual bool IsUsingGraphics() const { return s_hGLRC != NULL; }
	virtual void SpewDriverInfo() const;
	virtual ImageFormat GetBackBufferFormat() const { return IMAGE_FORMAT_RGB888; }
	virtual void GetBackBufferDimensions( int& width, int& height ) const;
	virtual int  StencilBufferBits() const { return 8; }
	virtual bool IsAAEnabled() const { return s_nCurrentAASamples > 1; }
	virtual void Present( )
	{
		GL46_PresentFrame();
		if ( s_hGLDC )
		{
			SwapBuffers( s_hGLDC );
			// Draws are submitted one by one, so this is the only place GL
			// errors are polled: once per frame, at a point that is synced
			// anyway.
			RenderDeviceGL_CheckErrors( GL46_GetDevice(), "Present" );
		}
	}
	virtual void GetWindowSize( int &width, int &height ) const;
	virtual bool AddView( void* hwnd );
	virtual void RemoveView( void* hwnd );
	virtual void SetView( void* hwnd );
	virtual void ReleaseResources();
	virtual void ReacquireResources();
	virtual IMesh* CreateStaticMesh( VertexFormat_t fmt, const char *pTextureBudgetGroup, IMaterial * pMaterial = NULL );
	virtual void DestroyStaticMesh( IMesh* mesh );
	virtual IShaderBuffer* CompileShader( const char *pProgram, size_t nBufLen, const char *pShaderVersion ) { return NULL; }
	virtual VertexShaderHandle_t CreateVertexShader( IShaderBuffer* pShaderBuffer ) { return VERTEX_SHADER_HANDLE_INVALID; }
	virtual void DestroyVertexShader( VertexShaderHandle_t hShader ) {}
	virtual GeometryShaderHandle_t CreateGeometryShader( IShaderBuffer* pShaderBuffer ) { return GEOMETRY_SHADER_HANDLE_INVALID; }
	virtual void DestroyGeometryShader( GeometryShaderHandle_t hShader ) {}
	virtual PixelShaderHandle_t CreatePixelShader( IShaderBuffer* pShaderBuffer ) { return PIXEL_SHADER_HANDLE_INVALID; }
	virtual void DestroyPixelShader( PixelShaderHandle_t hShader ) {}
	virtual IVertexBuffer *CreateVertexBuffer( ShaderBufferType_t type, VertexFormat_t fmt, int nVertexCount, const char *pBudgetGroup );
	virtual void DestroyVertexBuffer( IVertexBuffer *pVertexBuffer );
	virtual IIndexBuffer *CreateIndexBuffer( ShaderBufferType_t bufferType, MaterialIndexFormat_t fmt, int nIndexCount, const char *pBudgetGroup );
	virtual void DestroyIndexBuffer( IIndexBuffer *pIndexBuffer );
	virtual IVertexBuffer *GetDynamicVertexBuffer( int streamID, VertexFormat_t vertexFormat, bool bBuffered );
	virtual IIndexBuffer *GetDynamicIndexBuffer( MaterialIndexFormat_t fmt, bool bBuffered );
	virtual void SetHardwareGammaRamp( float fGamma, float fGammaTVRangeMin, float fGammaTVRangeMax, float fGammaTVExponent, bool bTVEnabled ) {}
	virtual void EnableNonInteractiveMode( MaterialNonInteractiveMode_t mode, ShaderNonInteractiveInfo_t *pInfo ) {}
	virtual void RefreshFrontBufferNonInteractive( ) {}
	virtual void HandleThreadEvent( uint32 threadEvent ) {}

#ifdef DX_TO_GL_ABSTRACTION
	virtual void DoStartupShaderPreloading( void ) {}
#endif

	virtual char *GetDisplayDeviceName() OVERRIDE { return ""; }

private:
	CGLMesh m_Mesh;
	CGLMesh m_DynamicMesh;
};

static CShaderDeviceGL s_ShaderDeviceGL;

// FIXME: Remove; it's for backward compat with the materialsystem only for now
EXPOSE_SINGLE_INTERFACE_GLOBALVAR( CShaderDeviceGL, IShaderDevice, 
								  SHADER_DEVICE_INTERFACE_VERSION, s_ShaderDeviceGL )


//-----------------------------------------------------------------------------
// The DX8 implementation of the shader device
//-----------------------------------------------------------------------------
class CShaderDeviceMgrGL : public IShaderDeviceMgr
{
public:
	// Methods of IAppSystem
	virtual bool Connect( CreateInterfaceFn factory );
	virtual void Disconnect();
	virtual void *QueryInterface( const char *pInterfaceName );
	virtual InitReturnVal_t Init();
	virtual void Shutdown();

public:
	// Methods of IShaderDeviceMgr
	virtual int	 GetAdapterCount() const;
	virtual void GetAdapterInfo( int adapter, MaterialAdapterInfo_t& info ) const;
	virtual bool GetRecommendedConfigurationInfo( int nAdapter, int nDXLevel, KeyValues *pKeyValues );
	virtual int	 GetModeCount( int adapter ) const;
	virtual void GetModeInfo( ShaderDisplayMode_t *pInfo, int nAdapter, int mode ) const;
	virtual void GetCurrentModeInfo( ShaderDisplayMode_t* pInfo, int nAdapter ) const;
	virtual bool SetAdapter( int nAdapter, int nFlags );
	virtual CreateInterfaceFn SetMode( void *hWnd, int nAdapter, const ShaderDeviceInfo_t& mode );
	virtual void AddModeChangeCallback( ShaderModeChangeCallbackFunc_t func );
	virtual void RemoveModeChangeCallback( ShaderModeChangeCallbackFunc_t func );

	// Runs the registered callbacks.  The shader API does this once the back
	// buffer has taken the new video mode, as the other backends do.
	static void InvokeModeChangeCallbacks();
};

static CUtlVector< ShaderModeChangeCallbackFunc_t > s_ModeChangeCallbacks;

static CShaderDeviceMgrGL s_ShaderDeviceMgrGL;

EXPOSE_SINGLE_INTERFACE_GLOBALVAR( CShaderDeviceMgrGL, IShaderDeviceMgr, 
								  SHADER_DEVICE_MGR_INTERFACE_VERSION, s_ShaderDeviceMgrGL )


//-----------------------------------------------------------------------------
// The DX8 implementation of the shader API
//-----------------------------------------------------------------------------
class CShaderAPIGL : public IShaderAPI, public IHardwareConfigInternal, public IDebugTextureInfo
{
public:
	// constructor, destructor
	CShaderAPIGL( );
	virtual ~CShaderAPIGL();

	// IDebugTextureInfo implementation.
public:

	virtual bool IsDebugTextureListFresh( int numFramesAllowed = 1 ) { return false; }
	virtual bool SetDebugTextureRendering( bool bEnable ) { return false; }
	virtual void EnableDebugTextureList( bool bEnable ) {}
	virtual void EnableGetAllTextures( bool bEnable ) {}
	virtual KeyValues* GetDebugTextureList() { return NULL; }
	virtual int GetTextureMemoryUsed( TextureMemoryType eTextureMemory ) { return 0; }

	// Methods of IShaderDynamicAPI
	virtual void GetBackBufferDimensions( int& width, int& height ) const
	{
		s_ShaderDeviceGL.GetBackBufferDimensions( width, height );
	}
	virtual void GetCurrentColorCorrection( ShaderColorCorrectionInfo_t* pInfo )
	{
		pInfo->m_bIsEnabled = false;
		pInfo->m_nLookupCount = 0;
		pInfo->m_flDefaultWeight = 0.0f;
	}


	// Methods of IShaderAPI
public:
	virtual void SetViewports( int nCount, const ShaderViewport_t* pViewports );
	virtual int GetViewports( ShaderViewport_t* pViewports, int nMax ) const;
	virtual void ClearBuffers( bool bClearColor, bool bClearDepth, bool bClearStencil, int renderTargetWidth, int renderTargetHeight );
	virtual void ClearColor3ub( unsigned char r, unsigned char g, unsigned char b );
	virtual void ClearColor4ub( unsigned char r, unsigned char g, unsigned char b, unsigned char a );
	virtual void BindVertexShader( VertexShaderHandle_t hVertexShader ) {}
	virtual void BindGeometryShader( GeometryShaderHandle_t hGeometryShader ) {}
	virtual void BindPixelShader( PixelShaderHandle_t hPixelShader ) {}
	virtual void SetRasterState( const ShaderRasterState_t& state ) {}
	virtual void MarkUnusedVertexFields( unsigned int nFlags, int nTexCoordCount, bool *pUnusedTexCoords ) {}
	virtual bool OwnGPUResources( bool bEnable ) { return false; }

	virtual bool DoRenderTargetsNeedSeparateDepthBuffer() const;

	// Used to clear the transition table when we know it's become invalid.
	void ClearSnapshots();

	// Sets the mode...
	bool SetMode( void* hwnd, int nAdapter, const ShaderDeviceInfo_t &info )
	{
		return s_ShaderDeviceMgrGL.SetMode( hwnd, nAdapter, info ) != NULL;
	}

	void ChangeVideoMode( const ShaderDeviceInfo_t &info )
	{
		// The swap interval can change without recreating the window/pixel
		// format; everything else needs a restart and stays with SetMode.
		GL46_ApplySwapInterval( info.m_bWaitForVSync != 0, "config change" );

		// A mode change is a back buffer resize.  The window class is CS_OWNDC,
		// so the context and its pixel format survive it and the default
		// framebuffer simply follows the new size.  The callbacks then restyle
		// and resize the window and let the engine and the client rebuild what
		// depends on the size.
		const int w = info.m_DisplayMode.m_nWidth, h = info.m_DisplayMode.m_nHeight;
		if ( !s_hGLRC || w <= 0 || h <= 0 )
			return;
		GL46_SetBackBufferSize( w, h );
		CShaderDeviceMgrGL::InvokeModeChangeCallbacks();
	}

	// Called when the dx support level has changed
	virtual void DXSupportLevelChanged()
	{
		if ( g_pShaderUtil ) s_nMaterialLevel = GL46_MaterialLevel( g_pShaderUtil->GetConfig().dxSupportLevel );
	}

	virtual void EnableUserClipTransformOverride( bool bEnable ) {}
	virtual void UserClipTransform( const VMatrix &worldToView ) {}

	// Sets the default *dynamic* state
	void SetDefaultState( );

	// Returns the snapshot id for the shader state
	StateSnapshot_t	 TakeSnapshot( );

	// Returns true if the state snapshot is transparent
	bool IsTranslucent( StateSnapshot_t id ) const;
	bool IsAlphaTested( StateSnapshot_t id ) const;
	bool UsesVertexAndPixelShaders( StateSnapshot_t id ) const;
	virtual bool IsDepthWriteEnabled( StateSnapshot_t id ) const;

	// Gets the vertex format for a set of snapshot ids
	VertexFormat_t ComputeVertexFormat( int numSnapshots, StateSnapshot_t* pIds ) const;

	// Gets the vertex format for a set of snapshot ids
	VertexFormat_t ComputeVertexUsage( int numSnapshots, StateSnapshot_t* pIds ) const;

	// Begins a rendering pass that uses a state snapshot
	void BeginPass( StateSnapshot_t snapshot  );

	// Uses a state snapshot
	void UseSnapshot( StateSnapshot_t snapshot );

	// Use this to get the mesh builder that allows us to modify vertex data
	CMeshBuilder* GetVertexModifyBuilder();

	// Sets the color to modulate by
	void Color3f( float r, float g, float b );
	void Color3fv( float const* pColor );
	void Color4f( float r, float g, float b, float a );
	void Color4fv( float const* pColor );

	// Faster versions of color
	void Color3ub( unsigned char r, unsigned char g, unsigned char b );
	void Color3ubv( unsigned char const* rgb );
	void Color4ub( unsigned char r, unsigned char g, unsigned char b, unsigned char a );
	void Color4ubv( unsigned char const* rgba );

	// Sets the lights
	void SetLight( int lightNum, const LightDesc_t& desc );
	void SetLightingOrigin( Vector vLightingOrigin );
	void SetAmbientLight( float r, float g, float b );
	void SetAmbientLightCube( Vector4D cube[6] );

	// Get the lights
	int GetMaxLights( void ) const;
	const LightDesc_t& GetLight( int lightNum ) const;

	// Render state for the ambient light cube (vertex shaders)
	void SetVertexShaderStateAmbientLightCube();
	void SetPixelShaderStateAmbientLightCube( int pshReg, bool bForceToBlack = false )
	{
	}

	float GetAmbientLightCubeLuminance(void)
	{
		return 0.0f;
	}

	void SetSkinningMatrices();

	// Lightmap texture binding
	void BindLightmap( TextureStage_t stage );
	void BindLightmapAlpha( TextureStage_t stage )
	{
	BindStandardTexture( (Sampler_t)stage, TEXTURE_LIGHTMAP );
}
	void BindBumpLightmap( TextureStage_t stage );
	void BindFullbrightLightmap( TextureStage_t stage );
	void BindWhite( TextureStage_t stage );
	void BindBlack( TextureStage_t stage );
	void BindGrey( TextureStage_t stage );
	void BindFBTexture( TextureStage_t stage, int textureIdex );
	void CopyRenderTargetToTexture( ShaderAPITextureHandle_t texID )
	{
	GL46_CopyRenderTarget( 0, texID, NULL, NULL, true );
}

	void CopyRenderTargetToTextureEx( ShaderAPITextureHandle_t texID, int nRenderTargetID, Rect_t *pSrcRect, Rect_t *pDstRect )
	{
	GL46_CopyRenderTarget( nRenderTargetID, texID, pSrcRect, pDstRect, true );
}

	void CopyTextureToRenderTargetEx( int nRenderTargetID, ShaderAPITextureHandle_t textureHandle, Rect_t *pSrcRect, Rect_t *pDstRect )
	{
	GL46_CopyRenderTarget( nRenderTargetID, textureHandle, pSrcRect, pDstRect, false );
}

	// Special system flat normal map binding.
	void BindFlatNormalMap( TextureStage_t stage );
	void BindNormalizationCubeMap( TextureStage_t stage );
	void BindSignedNormalizationCubeMap( TextureStage_t stage );

	// Set the number of bone weights
	void SetNumBoneWeights( int numBones );
	void EnableHWMorphing( bool bEnable );

	// Flushes any primitives that are buffered
	void FlushBufferedPrimitives();

	// Gets the dynamic mesh; note that you've got to render the mesh
	// before calling this function a second time. Clients should *not*
	// call DestroyStaticMesh on the mesh returned by this call.
	IMesh* GetDynamicMesh( IMaterial* pMaterial, int nHWSkinBoneCount, bool buffered, IMesh* pVertexOverride, IMesh* pIndexOverride );
	IMesh* GetDynamicMeshEx( IMaterial* pMaterial, VertexFormat_t fmt, int nHWSkinBoneCount, bool buffered, IMesh* pVertexOverride, IMesh* pIndexOverride );

	IMesh* GetFlexMesh();

	// Renders a single pass of a material
	void RenderPass( int nPass, int nPassCount );

	// stuff related to matrix stacks
	void MatrixMode( MaterialMatrixMode_t matrixMode );
	void PushMatrix();
	void PopMatrix();
	void LoadMatrix( float *m );
	void LoadBoneMatrix( int boneIndex, const float *m )
	{
		if ( !m || (unsigned)boneIndex >= 128 ) return;
		GL46State &s = GL46_GetState();
		memcpy(s.boneMatrices[boneIndex].Base(), m, sizeof(float)*12);
		s.numBones = Max(s.numBones, boneIndex + 1);
		if ( boneIndex == 0 )
		{
			s.matrices[MATERIAL_MODEL].Tail().Init(s.boneMatrices[0]);
			s.UpdateMVP();
		}
	}
	void MultMatrix( float *m );
	void MultMatrixLocal( float *m );
	void GetMatrix( MaterialMatrixMode_t matrixMode, float *dst );
	void LoadIdentity( void );
	void LoadCameraToWorld( void );
	void Ortho( double left, double top, double right, double bottom, double zNear, double zFar );
	void PerspectiveX( double fovx, double aspect, double zNear, double zFar );
	void PerspectiveOffCenterX( double fovx, double aspect, double zNear, double zFar, double bottom, double top, double left, double right );
	void PickMatrix( int x, int y, int width, int height );
	void Rotate( float angle, float x, float y, float z );
	void Translate( float x, float y, float z );
	void Scale( float x, float y, float z );
	void ScaleXY( float x, float y );

	// Fog methods...
	void FogMode( MaterialFogMode_t fogMode );
	void FogStart( float fStart );
	void FogEnd( float fEnd );
	void SetFogZ( float fogZ );
	void FogMaxDensity( float flMaxDensity );
	void GetFogDistances( float *fStart, float *fEnd, float *fFogZ );
	void FogColor3f( float r, float g, float b );
	void FogColor3fv( float const* rgb );
	void FogColor3ub( unsigned char r, unsigned char g, unsigned char b );
	void FogColor3ubv( unsigned char const* rgb );

	virtual void SceneFogColor3ub( unsigned char r, unsigned char g, unsigned char b );
	virtual void SceneFogMode( MaterialFogMode_t fogMode );
	virtual void GetSceneFogColor( unsigned char *rgb );
	virtual MaterialFogMode_t GetSceneFogMode( );
	virtual int GetPixelFogCombo( );

	void SetHeightClipZ( float z ); 
	void SetHeightClipMode( enum MaterialHeightClipMode_t heightClipMode ); 

	void SetClipPlane( int index, const float *pPlane );
	void EnableClipPlane( int index, bool bEnable );

	void SetFastClipPlane( const float *pPlane );
	void EnableFastClip( bool bEnable );
	
	// We use smaller dynamic VBs during level transitions, to free up memory
	virtual int  GetCurrentDynamicVBSize( void );
	virtual void DestroyVertexBuffers( bool bExitingLevel = false );

	// Sets the vertex and pixel shaders
	void SetVertexShaderIndex( int vshIndex );
	void SetPixelShaderIndex( int pshIndex );

	// Sets the constant register for vertex and pixel shaders
	void SetVertexShaderConstant( int var, float const* pVec, int numConst = 1, bool bForce = false );
	void SetBooleanVertexShaderConstant( int var, BOOL const* pVec, int numConst = 1, bool bForce = false );
	void SetIntegerVertexShaderConstant( int var, int const* pVec, int numConst = 1, bool bForce = false );
	void SetPixelShaderConstant( int var, float const* pVec, int numConst = 1, bool bForce = false );
	void SetBooleanPixelShaderConstant( int var, BOOL const* pVec, int numBools = 1, bool bForce = false );
	void SetIntegerPixelShaderConstant( int var, int const* pVec, int numIntVecs = 1, bool bForce = false );

	void InvalidateDelayedShaderConstants( void );

	// Gamma<->Linear conversions according to the video hardware we're running on
	float GammaToLinear_HardwareSpecific( float fGamma ) const;
	float LinearToGamma_HardwareSpecific( float fLinear ) const;

	//Set's the linear->gamma conversion textures to use for this hardware for both srgb writes enabled and disabled(identity)
	void SetLinearToGammaConversionTextures( ShaderAPITextureHandle_t hSRGBWriteEnabledTexture, ShaderAPITextureHandle_t hIdentityTexture );

	// Cull mode
	void CullMode( MaterialCullMode_t cullMode );

	// Force writes only when z matches. . . useful for stenciling things out
	// by rendering the desired Z values ahead of time.
	void ForceDepthFuncEquals( bool bEnable );

	// Forces Z buffering on or off
	void OverrideDepthEnable( bool bEnable, bool bDepthEnable );
	void OverrideAlphaWriteEnable( bool bOverrideEnable, bool bAlphaWriteEnable );
	void OverrideColorWriteEnable( bool bOverrideEnable, bool bColorWriteEnable );

	// Sets the shade mode
	void ShadeMode( ShaderShadeMode_t mode );

	// Binds a particular material to render with
	void Bind( IMaterial* pMaterial );

	// Returns the nearest supported format
	ImageFormat GetNearestSupportedFormat( ImageFormat fmt, bool bFilteringRequired = true ) const;
 	ImageFormat GetNearestRenderTargetFormat( ImageFormat fmt ) const;

	// Sets the texture state
	void BindTexture( Sampler_t stage, ShaderAPITextureHandle_t textureHandle );

	void SetRenderTarget( ShaderAPITextureHandle_t colorTextureHandle, ShaderAPITextureHandle_t depthTextureHandle )
	{
	GL46_SetRenderTarget( 0, colorTextureHandle, depthTextureHandle );
}

	void SetRenderTargetEx( int nRenderTargetID, ShaderAPITextureHandle_t colorTextureHandle, ShaderAPITextureHandle_t depthTextureHandle )
	{
	GL46_SetRenderTarget( nRenderTargetID, colorTextureHandle, depthTextureHandle );
}

	// Indicates we're going to be modifying this texture
	// TexImage2D, TexSubImage2D, TexWrap, TexMinFilter, and TexMagFilter
	// all use the texture specified by this function.
	void ModifyTexture( ShaderAPITextureHandle_t textureHandle );

	// Texture management methods
	void TexImage2D( int level, int cubeFace, ImageFormat dstFormat, int zOffset, int width, int height, 
							 ImageFormat srcFormat, bool bSrcIsTiled, void *imageData );
	void TexSubImage2D( int level, int cubeFace, int xOffset, int yOffset, int zOffset, int width, int height,
							 ImageFormat srcFormat, int srcStride, bool bSrcIsTiled, void *imageData );

	void TexImageFromVTF( IVTFTexture *pVTF, int iVTFFrame );

	bool TexLock( int level, int cubeFaceID, int xOffset, int yOffset, 
									int width, int height, CPixelWriter& writer );
	void TexUnlock( );
	
	// These are bound to the texture, not the texture environment
	void TexMinFilter( ShaderTexFilterMode_t texFilterMode );
	void TexMagFilter( ShaderTexFilterMode_t texFilterMode );
	void TexWrap( ShaderTexCoordComponent_t coord, ShaderTexWrapMode_t wrapMode );
	void TexSetPriority( int priority );	

	ShaderAPITextureHandle_t CreateTexture( 
		int width, 
		int height,
		int depth,
		ImageFormat dstImageFormat, 
		int numMipLevels, 
		int numCopies, 
		int flags, 
		const char *pDebugName,
		const char *pTextureGroupName );
	// Create a multi-frame texture (equivalent to calling "CreateTexture" multiple times, but more efficient)
	void CreateTextures( 
		ShaderAPITextureHandle_t *pHandles,
		int count,
		int width, 
		int height,
		int depth,
		ImageFormat dstImageFormat, 
		int numMipLevels, 
		int numCopies, 
		int flags, 
		const char *pDebugName,
		const char *pTextureGroupName );
	ShaderAPITextureHandle_t CreateDepthTexture( ImageFormat renderFormat, int width, int height, const char *pDebugName, bool bTexture );
	void DeleteTexture( ShaderAPITextureHandle_t textureHandle );
	bool IsTexture( ShaderAPITextureHandle_t textureHandle );
	bool IsTextureResident( ShaderAPITextureHandle_t textureHandle );

	// stuff that isn't to be used from within a shader
	void ClearBuffersObeyStencil( bool bClearColor, bool bClearDepth );
	void ClearBuffersObeyStencilEx( bool bClearColor, bool bClearAlpha, bool bClearDepth );
	void PerformFullScreenStencilOperation( void );
	void ReadPixels( int x, int y, int width, int height, unsigned char *data, ImageFormat dstFormat );
	virtual void ReadPixels( Rect_t *pSrcRect, Rect_t *pDstRect, unsigned char *data, ImageFormat dstFormat, int nDstStride );

	// Selection mode methods
	int SelectionMode( bool selectionMode );
	void SelectionBuffer( unsigned int* pBuffer, int size );
	void ClearSelectionNames( );
	void LoadSelectionName( int name );
	void PushSelectionName( int name );
	void PopSelectionName();

	void FlushHardware();
	void ResetRenderState( bool bFullReset = true );

	void SetScissorRect( const int nLeft, const int nTop, const int nRight, const int nBottom, const bool bEnableScissor );

	// Can we download textures?
	virtual bool CanDownloadTextures() const;

	// Board-independent calls, here to unify how shaders set state
	// Implementations should chain back to IShaderUtil->BindTexture(), etc.

	// Use this to begin and end the frame
	void BeginFrame();
	void EndFrame();

	// returns current time
	double CurrentTime() const;

	// Get the current camera position in world space.
	void GetWorldSpaceCameraPosition( float * pPos ) const;

	// Members of IMaterialSystemHardwareConfig
	bool HasDestAlphaBuffer() const;
	bool HasStencilBuffer() const;
	virtual int  MaxViewports() const;
	virtual void OverrideStreamOffsetSupport( bool bOverrideEnabled, bool bEnableSupport ) {}
	virtual int  GetShadowFilterMode() const;
	int  StencilBufferBits() const;
	int	 GetFrameBufferColorDepth() const;
	int  GetSamplerCount() const;
	bool HasSetDeviceGammaRamp() const;
	bool SupportsCompressedTextures() const;
	VertexCompressionType_t SupportsCompressedVertices() const;
	bool SupportsVertexAndPixelShaders() const;
	bool SupportsPixelShaders_1_4() const;
	bool SupportsPixelShaders_2_0() const;
	bool SupportsPixelShaders_2_b() const;
	bool ActuallySupportsPixelShaders_2_b() const;
	bool SupportsStaticControlFlow() const;
	bool SupportsVertexShaders_2_0() const;
	bool SupportsShaderModel_3_0() const;
	int  MaximumAnisotropicLevel() const;
	int  MaxTextureWidth() const;
	int  MaxTextureHeight() const;
	int  MaxTextureAspectRatio() const;
	int  GetDXSupportLevel() const;
	const char *GetShaderDLLName() const
	{
		return "shaderapigl";
	}
	int	 TextureMemorySize() const;
	bool SupportsOverbright() const;
	bool SupportsCubeMaps() const;
	bool SupportsMipmappedCubemaps() const;
	bool SupportsNonPow2Textures() const;
	int  GetTextureStageCount() const;
	int	 NumVertexShaderConstants() const;
	int	 NumBooleanVertexShaderConstants() const;
	int	 NumIntegerVertexShaderConstants() const;
	int	 NumPixelShaderConstants() const;
	int	 MaxNumLights() const;
	bool SupportsHardwareLighting() const;
	int	 MaxBlendMatrices() const;
	int	 MaxBlendMatrixIndices() const;
	int	 MaxVertexShaderBlendMatrices() const;
	int	 MaxUserClipPlanes() const;
	bool UseFastClipping() const
	{
		return false;
	}
	bool SpecifiesFogColorInLinearSpace() const;
	virtual bool SupportsSRGB() const;
	virtual bool FakeSRGBWrite() const;
	virtual bool CanDoSRGBReadFromRTs() const;
	virtual bool SupportsGLMixedSizeTargets() const;

	const char *GetHWSpecificShaderDLLName() const;
	bool NeedsAAClamp() const
	{
		return false;
	}
	bool SupportsSpheremapping() const;
	virtual int MaxHWMorphBatchCount() const { return 0; }

	// This is the max dx support level supported by the card
	virtual int	 GetMaxDXSupportLevel() const;

	bool ReadPixelsFromFrontBuffer() const;
	bool PreferDynamicTextures() const;
	virtual bool PreferReducedFillrate() const;
	bool HasProjectedBumpEnv() const;
	void ForceHardwareSync( void );
	
	int GetCurrentNumBones( void ) const;
	bool IsHWMorphingEnabled( void ) const;
	int GetCurrentLightCombo( void ) const;
	void GetDX9LightState( LightState_t *state ) const;
	MaterialFogMode_t GetCurrentFogType( void ) const;

	void RecordString( const char *pStr );

	void EvictManagedResources();

	void SetTextureTransformDimension( TextureStage_t textureStage, int dimension, bool projected );
	void DisableTextureTransform( TextureStage_t textureStage )
	{
	}
	void SetBumpEnvMatrix( TextureStage_t textureStage, float m00, float m01, float m10, float m11 );

	// Gets the lightmap dimensions
	virtual void GetLightmapDimensions( int *w, int *h );

	virtual void SyncToken( const char *pToken );

	// Setup standard vertex shader constants (that don't change)
	// This needs to be called anytime that overbright changes.
	virtual void SetStandardVertexShaderConstants( float fOverbright )
	{
	}
	
	// Level of anisotropic filtering
	virtual void SetAnisotropicLevel( int nAnisotropyLevel );

	// The GL46 backend implements integer HDR: UNORM16 lightmaps with the L/16
	// encoding plus the engine-driven linear tone-map scale.  SupportsHDR is the
	// deprecated always-false query, mirroring the DX9 backend.
	bool SupportsHDR() const
	{
		return false;
	}
	HDRType_t GetHDRType() const
	{
		static ConVarRef mat_hdr_level( "mat_hdr_level" );
		bool enabled = ( !mat_hdr_level.IsValid() || mat_hdr_level.GetInt() >= 2 ) && m_bHDREnabled;
		if ( !enabled || GetDXSupportLevel() < 90 )
			return HDR_TYPE_NONE;
		return HDR_TYPE_INTEGER;
	}
	HDRType_t GetHardwareHDRType() const
	{
		return HDR_TYPE_INTEGER;
	}
	virtual bool NeedsATICentroidHack() const
	{
		return false;
	}
	virtual bool SupportsColorOnSecondStream() const
	{
		return false;
	}
	virtual bool SupportsStaticPlusDynamicLighting() const
	{
		return false;
	}
	virtual bool SupportsStreamOffset() const
	{
		return false;
	}
	void SetDefaultDynamicState()
	{
	}
	virtual void CommitPixelShaderLighting( int pshReg )
	{
	}

	ShaderAPIOcclusionQuery_t CreateOcclusionQueryObject( void )
	{
		return INVALID_SHADERAPI_OCCLUSION_QUERY_HANDLE;
	}

	void DestroyOcclusionQueryObject( ShaderAPIOcclusionQuery_t handle )
	{
	}

	void BeginOcclusionQueryDrawing( ShaderAPIOcclusionQuery_t handle )
	{
	}

	void EndOcclusionQueryDrawing( ShaderAPIOcclusionQuery_t handle )
	{
	}

	int OcclusionQuery_GetNumPixelsRendered( ShaderAPIOcclusionQuery_t handle, bool bFlush )
	{
		return 0;
	}

	virtual void AcquireThreadOwnership() { if(s_hGLRC && !wglMakeCurrent(s_hGLDC,s_hGLRC))Error("[shaderapigl] GL context ownership failed\n"); }
	virtual void ReleaseThreadOwnership() { if(wglGetCurrentContext()==s_hGLRC)wglMakeCurrent(NULL,NULL); }

	virtual bool SupportsBorderColor() const { return false; }
	virtual bool SupportsFetch4() const { return false; }
	virtual bool CanStretchRectFromTextures( void ) const { return false; }
	virtual void EnableBuffer2FramesAhead( bool bEnable ) {}

	virtual void SetPSNearAndFarZ( int pshReg ) { }

	virtual void SetDepthFeatheringPixelShaderConstant( int iConstant, float fDepthBlendScale ) {}

	void SetPixelShaderFogParams( int reg )
	{
	}

	virtual bool InFlashlightMode() const
	{
		return m_bFlashlightActive;
	}

	virtual bool InEditorMode() const
	{
		return false;
	}

	// What fields in the morph do we actually use?
	virtual MorphFormat_t ComputeMorphFormat( int numSnapshots, StateSnapshot_t* pIds ) const
	{
		return 0;
	}

	// Gets the bound morph's vertex format; returns 0 if no morph is bound
	virtual MorphFormat_t GetBoundMorphFormat()
	{
		return 0;
	}

	// Binds a standard texture
	virtual void BindStandardTexture( Sampler_t stage, StandardTextureId_t id )
	{
	ShaderAPITextureHandle_t handle = GL46_GetStandardTexture( id );
	if ( GL46_IsTexture( handle ) ) GL46_BindTexture( (int)stage, handle );
	else if ( g_pShaderUtil ) g_pShaderUtil->BindStandardTexture( stage, id );
}

	virtual void BindStandardVertexTexture( VertexTextureSampler_t stage, StandardTextureId_t id )
	{
	if ( g_pShaderUtil ) g_pShaderUtil->BindStandardVertexTexture( stage, id );
}

	virtual void GetStandardTextureDimensions( int *pWidth, int *pHeight, StandardTextureId_t id )
	{
	ShaderAPITextureHandle_t handle = GL46_GetStandardTexture( id );
	if ( GL46_IsTexture( handle ) ) GL46_GetTextureSize( handle, pWidth, pHeight );
	else if ( g_pShaderUtil ) g_pShaderUtil->GetStandardTextureDimensions( pWidth, pHeight, id );
	else { if ( pWidth ) *pWidth = 0; if ( pHeight ) *pHeight = 0; }
}


	virtual void SetFlashlightState( const FlashlightState_t &state, const VMatrix &worldToTexture )
	{
		SetFlashlightStateEx( state, worldToTexture, NULL );
	}

	virtual void SetFlashlightStateEx( const FlashlightState_t &state, const VMatrix &worldToTexture, ITexture *pFlashlightDepthTexture )
	{
		m_FlashlightState = state;
		m_FlashlightWorldToTexture = worldToTexture;
		m_pFlashlightDepthTexture = pFlashlightDepthTexture;
		m_bFlashlightActive = true;

		// Mirror the state into the draw path: projection matrix in
		// column-major order plus the constants the built-in GLSL consumes
		// (same formulas as CBaseVSShader::SetFlashlightVertexShaderConstants
		// and the common_flashlight_fxc.h shadow path).
		GL46FlashlightState_t gl;
		gl.m_bEnable = true;
		gl.m_bEnableShadows = state.m_bEnableShadows && m_pFlashlightDepthTexture != NULL;
		for ( int r = 0; r < 4; ++r )
			for ( int c = 0; c < 4; ++c )
				gl.m_flWorldToShadow[c * 4 + r] = worldToTexture[r][c];
		gl.m_vecLightOrigin[0] = state.m_vecLightOrigin[0];
		gl.m_vecLightOrigin[1] = state.m_vecLightOrigin[1];
		gl.m_vecLightOrigin[2] = state.m_vecLightOrigin[2];
		gl.m_vecColor[0] = state.m_Color[0];
		gl.m_vecColor[1] = state.m_Color[1];
		gl.m_vecColor[2] = state.m_Color[2];
		gl.m_flConstantAtten = state.m_fConstantAtten;
		gl.m_flLinearAtten = state.m_fLinearAtten;
		gl.m_flQuadraticAtten = state.m_fQuadraticAtten;
		gl.m_flFarZ = state.m_FarZ;
		gl.m_flFilterScale = state.m_flShadowFilterSize / MAX( 1.0f, state.m_flShadowMapResolution );
		gl.m_flShadowAtten = state.m_flShadowAtten;
		int nSeed = (int)( fmod( state.m_flShadowJitterSeed, 1.0f ) * 32 * 32 );
		gl.m_flNoiseU = ( nSeed / 32 ) / 32.0f;
		gl.m_flNoiseV = ( nSeed % 32 ) / 32.0f;
		gl.m_flDepthBias = m_flShadowDepthBias;
		if ( state.m_pSpotlightTexture )
			gl.m_hSpotTexture = static_cast< ITextureInternal * >( state.m_pSpotlightTexture )->GetTextureHandle( state.m_nSpotlightTextureFrame );
		if ( m_pFlashlightDepthTexture )
			gl.m_hDepthTexture = static_cast< ITextureInternal * >( m_pFlashlightDepthTexture )->GetTextureHandle( 0 );
		GL46_SetFlashlightState( gl );
	}

	virtual const FlashlightState_t &GetFlashlightState( VMatrix &worldToTexture ) const
	{
		worldToTexture = m_FlashlightWorldToTexture;
		return m_FlashlightState;
	}

	virtual const FlashlightState_t &GetFlashlightStateEx( VMatrix &worldToTexture, ITexture **pFlashlightDepthTexture ) const
	{
		worldToTexture = m_FlashlightWorldToTexture;
		*pFlashlightDepthTexture = m_pFlashlightDepthTexture;
		return m_FlashlightState;
	}

	virtual void ClearVertexAndPixelShaderRefCounts()
	{
	}

	virtual void PurgeUnusedVertexAndPixelShaders()
	{
	}

	virtual bool IsAAEnabled() const
	{
		return s_nCurrentAASamples > 1;
	}

	virtual int GetVertexTextureCount() const
	{
		return 0;
	}

	virtual int GetMaxVertexTextureDimension() const
	{
		return 0;
	}

	virtual int  MaxTextureDepth() const
	{
		return 0;
	}

	// Binds a vertex texture to a particular texture stage in the vertex pipe
	virtual void BindVertexTexture( VertexTextureSampler_t nSampler, ShaderAPITextureHandle_t hTexture )
	{
	GL46_BindTexture( (int)nSampler, hTexture );
}

	// Sets morph target factors
	virtual void SetFlexWeights( int nFirstWeight, int nCount, const MorphWeight_t* pWeights )
	{
	}

	// NOTE: Stuff after this is added after shipping HL2.
	ITexture *GetRenderTargetEx( int nRenderTargetID )
	{
		return NULL;
	}

	void SetToneMappingScaleLinear( const Vector &scale )
	{
		m_ToneMappingScaleLinear = scale;
		GL46_SetHDRState( m_bHDREnabled, scale.x );
	}

	const Vector &GetToneMappingScaleLinear( void ) const
	{
		return m_ToneMappingScaleLinear;
	}

	virtual float GetLightMapScaleFactor( void ) const
	{
		return 1.0;
	}


	// For dealing with device lost in cases where SwapBuffers isn't called all the time (Hammer)
	virtual void HandleDeviceLost()
	{
	}

	virtual void EnableLinearColorSpaceFrameBuffer( bool bEnable )
	{
	}

	// Lets the shader know about the full-screen texture so it can 
	virtual void SetFullScreenTextureHandle( ShaderAPITextureHandle_t h )
	{
	}

	void SetFloatRenderingParameter(int parm_number, float value)
	{
	}

	void SetIntRenderingParameter(int parm_number, int value)
	{
	}
	void SetVectorRenderingParameter(int parm_number, Vector const &value)
	{
	}

	float GetFloatRenderingParameter(int parm_number) const
	{
		return 0;
	}

	int GetIntRenderingParameter(int parm_number) const
	{
		return 0;
	}

	Vector GetVectorRenderingParameter(int parm_number) const
	{
		return Vector(0,0,0);
	}

	// Methods related to stencil
	void SetStencilEnable(bool onoff)
	{
		GL46State &state = GL46_GetState();
		state.pipeline.stencil = state.stencilOverride.enabled = onoff;
		state.stencilOverride.fields |= GL46StencilOverride::ENABLE;
	}

	void SetStencilFailOperation(StencilOperation_t op)
	{
		// Material stencil enums begin at one; shader shadow enums begin at zero.
		GL46State &state = GL46_GetState();
		state.pipeline.stencilFail = state.stencilOverride.fail = (op >= STENCILOPERATION_KEEP && op <= STENCILOPERATION_DECR)
			? static_cast<ShaderStencilOp_t>(static_cast<int>(op) - 1) : SHADER_STENCILOP_KEEP;
		state.stencilOverride.fields |= GL46StencilOverride::FAIL;
	}

	void SetStencilZFailOperation(StencilOperation_t op)
	{
		GL46State &state = GL46_GetState();
		state.pipeline.stencilDepthFail = state.stencilOverride.depthFail = (op >= STENCILOPERATION_KEEP && op <= STENCILOPERATION_DECR)
			? static_cast<ShaderStencilOp_t>(static_cast<int>(op) - 1) : SHADER_STENCILOP_KEEP;
		state.stencilOverride.fields |= GL46StencilOverride::DEPTH_FAIL;
	}

	void SetStencilPassOperation(StencilOperation_t op)
	{
		GL46State &state = GL46_GetState();
		state.pipeline.stencilPass = state.stencilOverride.pass = (op >= STENCILOPERATION_KEEP && op <= STENCILOPERATION_DECR)
			? static_cast<ShaderStencilOp_t>(static_cast<int>(op) - 1) : SHADER_STENCILOP_KEEP;
		state.stencilOverride.fields |= GL46StencilOverride::PASS;
	}

	void SetStencilCompareFunction(StencilComparisonFunction_t cmpfn)
	{
		GL46State &state = GL46_GetState();
		state.pipeline.stencilFunc = state.stencilOverride.function = (cmpfn >= STENCILCOMPARISONFUNCTION_NEVER && cmpfn <= STENCILCOMPARISONFUNCTION_ALWAYS)
			? static_cast<ShaderStencilFunc_t>(static_cast<int>(cmpfn) - 1) : SHADER_STENCILFUNC_ALWAYS;
		state.stencilOverride.fields |= GL46StencilOverride::FUNCTION;
	}

	void SetStencilReferenceValue(int ref)
	{
		GL46State &state = GL46_GetState();
		state.pipeline.stencilReference = state.stencilOverride.reference = ref;
		state.stencilOverride.fields |= GL46StencilOverride::REFERENCE;
	}

	void SetStencilTestMask(uint32 msk)
	{
		GL46State &state = GL46_GetState();
		state.pipeline.stencilMask = state.stencilOverride.testMask = msk;
		state.stencilOverride.fields |= GL46StencilOverride::TEST_MASK;
	}

	void SetStencilWriteMask(uint32 msk)
	{
		GL46State &state = GL46_GetState();
		state.pipeline.stencilWriteMask = state.stencilOverride.writeMask = msk;
		state.stencilOverride.fields |= GL46StencilOverride::WRITE_MASK;
	}

	void ClearStencilBufferRectangle( int xmin, int ymin, int xmax, int ymax,int value)
	{
		GL46_ClearStencilRectangle( xmin, ymin, xmax, ymax, value );
	}

	virtual void GetDXLevelDefaults(uint &max_dxlevel,uint &recommended_dxlevel)
	{
		max_dxlevel = recommended_dxlevel = GL46_MAX_MATERIAL_LEVEL;
	}

	virtual void GetMaxToRender( IMesh *pMesh, bool bMaxUntilFlush, int *pMaxVerts, int *pMaxIndices )
	{
		*pMaxVerts = 32768;
		*pMaxIndices = 32768;
	}

	// Returns the max possible vertices + indices to render in a single draw call
	virtual int GetMaxVerticesToRender( IMaterial *pMaterial )
	{
		return 32768;
	}

	virtual int GetMaxIndicesToRender( )
	{
		return 32768;
	}
	virtual int CompareSnapshots( StateSnapshot_t snapshot0, StateSnapshot_t snapshot1 ) { return 0; }

	virtual void DisableAllLocalLights()
	{
		GL46State &state = GL46_GetState();
		for ( int light = 0; light < 4; ++light ) state.lights[light].m_Type = MATERIAL_LIGHT_DISABLE;
		state.lightCount = 0;
	}

	// MSAA is offered through the default framebuffer's pixel format; report the
	// sample counts the driver actually offered during the one-time probe.
	virtual bool SupportsMSAAMode( int nMSAAMode )
	{
		if ( nMSAAMode < 2 || nMSAAMode > 8 )
			return false;
		return ( s_nMSAAModeMask & ( 1u << ( nMSAAMode >> 1 ) ) ) != 0;
	}

	virtual bool SupportsCSAAMode( int nNumSamples, int nQualityLevel ) { return false; }

	// Hooks for firing PIX events from outside the Material System...
	virtual void BeginPIXEvent( unsigned long color, const char *szName ) {}
	virtual void EndPIXEvent() {}
	virtual void SetPIXMarker( unsigned long color, const char *szName ) {}

	virtual void ComputeVertexDescription( unsigned char* pBuffer, VertexFormat_t vertexFormat, MeshDesc_t& desc ) const
	{
		memset( &desc, 0, sizeof(desc) );
		ComputeVertexDesc( pBuffer, vertexFormat, desc );
	}

	// Depth-compare shadows: the shadow RTs store real depth (see StorageFormat)
	// and the built-in program does the manual compare, so this backend always
	// offers the ATI-vanilla filtering path.
	virtual bool SupportsShadowDepthTextures() { return true; }

	virtual bool SupportsFetch4() { return false; }

	virtual int NeedsShaderSRGBConversion(void) const { return 0; }
	virtual bool UsesSRGBCorrectBlending() const { return false; }

	virtual bool HasFastVertexTextures() const { return false; }

	virtual void SetShadowDepthBiasFactors( float fShadowSlopeScaleDepthBias, float fShadowDepthBias )
	{
		// Applied on the compare side of the built-in shadow filter.
		m_flShadowDepthBias = fShadowDepthBias;
	}

	virtual void SetDisallowAccess( bool ) {}
	virtual void EnableShaderShaderMutex( bool ) {}
	virtual void ShaderLock() {}
	virtual void ShaderUnlock() {}

// ------------ New Vertex/Index Buffer interface ----------------------------
	void BindVertexBuffer( int streamID, IVertexBuffer *pVertexBuffer, int nOffsetInBytes, int nFirstVertex, int nVertexCount, VertexFormat_t fmt, int nRepetitions1 );
	void BindIndexBuffer( IIndexBuffer *pIndexBuffer, int nOffsetInBytes );
	void Draw( MaterialPrimitiveType_t primitiveType, int firstIndex, int numIndices );
// ------------ End ----------------------------

	virtual int  GetVertexBufferCompression( void ) const { return 0; };

	virtual bool ShouldWriteDepthToDestAlpha( void ) const { return false; };
	virtual bool SupportsHDRMode( HDRType_t nHDRMode ) const
	{
		switch ( nHDRMode )
		{
		case HDR_TYPE_NONE:		return true;
		case HDR_TYPE_INTEGER:	return GetDXSupportLevel() >= 90;
		default:				return false;	// floating-point HDR is not implemented
		}
	};
	virtual bool IsDX10Card() const { return false; };

	void PushDeformation( const DeformationBase_t *pDeformation )
	{
	}

	virtual void PopDeformation( )
	{
	}

	int GetNumActiveDeformations( ) const
	{
		return 0;
	}

	// for shaders to set vertex shader constants. returns a packed state which can be used to set the dynamic combo
	int GetPackedDeformationInformation( int nMaskOfUnderstoodDeformations,
										 float *pConstantValuesOut,
										 int nBufferSize,
										 int nMaximumDeformations,
										 int *pNumDefsOut ) const
	{
		*pNumDefsOut = 0;
		return 0;
	}

	void SetStandardTextureHandle(StandardTextureId_t id,ShaderAPITextureHandle_t handle)
	{
	GL46_SetStandardTexture( id, handle );
}

	virtual void ExecuteCommandBuffer( uint8 *pData )
	{
	}
	virtual bool GetHDREnabled( void ) const { return m_bHDREnabled; }
	virtual void SetHDREnabled( bool bEnable )
	{
		if ( m_bHDREnabled == bEnable )
			return;
		m_bHDREnabled = bEnable;
		GL46_SetHDRState( bEnable, m_ToneMappingScaleLinear.x );
	}

	virtual void CopyRenderTargetToScratchTexture( ShaderAPITextureHandle_t srcRt, ShaderAPITextureHandle_t dstTex, Rect_t *pSrcRect = NULL, Rect_t *pDstRect = NULL ) 
	{
	GL46_CopyTexture( srcRt, dstTex, pSrcRect, pDstRect );
}

	// Allows locking and unlocking of very specific surface types.
	virtual void LockRect( void** pOutBits, int* pOutPitch, ShaderAPITextureHandle_t texHandle, int mipmap, int x, int y, int w, int h, bool bWrite, bool bRead ) 
	{
	GL46_LockRect( pOutBits, pOutPitch, texHandle, mipmap, x, y, w, h, bWrite, bRead );
}

	virtual void UnlockRect( ShaderAPITextureHandle_t texHandle, int mipmap )
	{
	GL46_TexUnlock();
}

	virtual void TexLodClamp( int finest ) {
	GL46_SetLod( finest, 0.0f, false );
}

	virtual void TexLodBias( float bias ) {
	GL46_SetLod( 0, bias, true );
}

	virtual void CopyTextureToTexture( ShaderAPITextureHandle_t srcTex, ShaderAPITextureHandle_t dstTex ) {
	GL46_CopyTexture( srcTex, dstTex, NULL, NULL );
}
	
	void PrintfVA( char *fmt, va_list vargs ) {}
	void Printf( const char *fmt, ... ) {}
	float Knob( char *knobname, float *setvalue = NULL ) { return 0.0f; };

private:
	enum
	{
		TRANSLUCENT = 0x1,
		ALPHATESTED = 0x2,
		VERTEX_AND_PIXEL_SHADERS = 0x4,
		DEPTHWRITE = 0x8,
	};

	CGLMesh m_Mesh;
	GL46BufferBindings m_BufferBindings;

	// Integer-HDR state: enabled comes from the engine's EnableHDR/map load,
	// the linear tone-map scale from the HDR histogram each frame.
	bool m_bHDREnabled = false;
	Vector m_ToneMappingScaleLinear = Vector( 1.0f, 1.0f, 1.0f );

	// Flashlight (projected spot) state; the depth texture is non-NULL only
	// when depth shadows are enabled and the backend supports them.
	FlashlightState_t m_FlashlightState;
	VMatrix m_FlashlightWorldToTexture;
	ITexture *m_pFlashlightDepthTexture = nullptr;
	bool m_bFlashlightActive = false;
	float m_flShadowDepthBias = 0.0005f;

	void EnableAlphaToCoverage() {} ;
	void DisableAlphaToCoverage() {} ;

	ImageFormat GetShadowDepthTextureFormat() { return IMAGE_FORMAT_NV_DST24; };
	ImageFormat GetNullTextureFormat() { return IMAGE_FORMAT_ARGB8888; };
};


//-----------------------------------------------------------------------------
// Class Factory
//-----------------------------------------------------------------------------

static CShaderAPIGL g_ShaderAPIGL;
static CShaderShadowGL g_ShaderShadow;

// FIXME: Remove; it's for backward compat with the materialsystem only for now
EXPOSE_SINGLE_INTERFACE_GLOBALVAR( CShaderAPIGL, IShaderAPI, 
									SHADERAPI_INTERFACE_VERSION, g_ShaderAPIGL )

EXPOSE_SINGLE_INTERFACE_GLOBALVAR( CShaderShadowGL, IShaderShadow, 
								SHADERSHADOW_INTERFACE_VERSION, g_ShaderShadow )

EXPOSE_SINGLE_INTERFACE_GLOBALVAR( CShaderAPIGL, IMaterialSystemHardwareConfig, 
				MATERIALSYSTEM_HARDWARECONFIG_INTERFACE_VERSION, g_ShaderAPIGL )

EXPOSE_SINGLE_INTERFACE_GLOBALVAR( CShaderAPIGL, IDebugTextureInfo, 
				DEBUG_TEXTURE_INFO_VERSION, g_ShaderAPIGL )


//-----------------------------------------------------------------------------
// The main GL Shader util interface
//-----------------------------------------------------------------------------
IShaderUtil* g_pShaderUtil;


//-----------------------------------------------------------------------------
// Factory to return from SetMode
//-----------------------------------------------------------------------------
static void* ShaderInterfaceFactory( const char *pInterfaceName, int *pReturnCode )
{
	if ( pReturnCode )
	{
		*pReturnCode = IFACE_OK;
	}
	if ( !Q_stricmp( pInterfaceName, SHADER_DEVICE_INTERFACE_VERSION ) )
		return static_cast< IShaderDevice* >( &s_ShaderDeviceGL );
	if ( !Q_stricmp( pInterfaceName, SHADERAPI_INTERFACE_VERSION ) )
		return static_cast< IShaderAPI* >( &g_ShaderAPIGL );
	if ( !Q_stricmp( pInterfaceName, SHADERSHADOW_INTERFACE_VERSION ) )
		return static_cast< IShaderShadow* >( &g_ShaderShadow );

	if ( pReturnCode )
	{
		*pReturnCode = IFACE_FAILED;
	}
	return NULL;
}


//-----------------------------------------------------------------------------
//
// CShaderDeviceMgrGL
//
//-----------------------------------------------------------------------------
bool CShaderDeviceMgrGL::Connect( CreateInterfaceFn factory )
{
	// So others can access it
	g_pShaderUtil = (IShaderUtil*)factory( SHADER_UTIL_INTERFACE_VERSION, NULL );

	return true;
}

void CShaderDeviceMgrGL::Disconnect()
{
	g_pShaderUtil = NULL;
}

void *CShaderDeviceMgrGL::QueryInterface( const char *pInterfaceName )
{
	if ( !Q_stricmp( pInterfaceName, SHADER_DEVICE_MGR_INTERFACE_VERSION ) )
		return static_cast< IShaderDeviceMgr* >( this );
	if ( !Q_stricmp( pInterfaceName, MATERIALSYSTEM_HARDWARECONFIG_INTERFACE_VERSION ) )
		return static_cast< IMaterialSystemHardwareConfig* >( &g_ShaderAPIGL );
	return NULL;
}

InitReturnVal_t CShaderDeviceMgrGL::Init()
{
	return INIT_OK;
}

void CShaderDeviceMgrGL::Shutdown()
{

 if(s_hGLRC){wglMakeCurrent(s_hGLDC,s_hGLRC);GL46_ShutdownRenderer();wglMakeCurrent(NULL,NULL);wglDeleteContext(s_hGLRC);s_hGLRC=NULL;}
 if(s_hGLDC){ReleaseDC(s_hGLWindow,s_hGLDC);s_hGLDC=NULL;}s_hGLWindow=NULL;
}

// Sets the adapter
bool CShaderDeviceMgrGL::SetAdapter( int nAdapter, int nFlags )
{
	return true;
}

void CShaderDeviceMgrGL::AddModeChangeCallback( ShaderModeChangeCallbackFunc_t func )
{
	if ( !func || s_ModeChangeCallbacks.Find( func ) != -1 )
		return;
	s_ModeChangeCallbacks.AddToTail( func );
}

void CShaderDeviceMgrGL::RemoveModeChangeCallback( ShaderModeChangeCallbackFunc_t func )
{
	s_ModeChangeCallbacks.FindAndRemove( func );
}

void CShaderDeviceMgrGL::InvokeModeChangeCallbacks()
{
	// The count is read up front, so a callback that registers another one
	// does not run the new one in the same pass.
	const int nCount = s_ModeChangeCallbacks.Count();
	for ( int i = 0; i < nCount; ++i )
		s_ModeChangeCallbacks[i]();
}

// FIXME: Is this a public interface? Might only need to be private to shaderapi
CreateInterfaceFn CShaderDeviceMgrGL::SetMode( void *hWnd, int nAdapter, const ShaderDeviceInfo_t& mode ) 
{
 static bool rendererReady = false;
 // Every failed initialization leaves the same empty state as a fresh start.
 // Renderer resources must be released while their owning context is current.
 const auto cleanup = [&]()
 {
  rendererReady = false;
  if(s_hGLRC)
  {
   if(GL46_GetDevice() && wglMakeCurrent(s_hGLDC,s_hGLRC)) GL46_ShutdownRenderer();
   if(wglGetCurrentContext()==s_hGLRC) wglMakeCurrent(NULL,NULL);
   wglDeleteContext(s_hGLRC);
   s_hGLRC=NULL;
  }
  if(s_hGLDC){ReleaseDC(s_hGLWindow,s_hGLDC);s_hGLDC=NULL;}
  s_hGLWindow=NULL;
 };
 const int w=MAX(1,mode.m_DisplayMode.m_nWidth),h=MAX(1,mode.m_DisplayMode.m_nHeight);
 if(rendererReady && s_hGLRC && GL46_GetDevice() && s_hGLWindow==(HWND)hWnd)
 {
  if(!wglMakeCurrent(s_hGLDC,s_hGLRC)){cleanup();return NULL;}
  GL46_SetBackBufferSize(w,h);
  s_nMaterialLevel=GL46_MaterialLevel(mode.m_nDXLevel);
  return ShaderInterfaceFactory;
 }
 cleanup();
 s_hGLWindow=(HWND)hWnd;
 if(!s_hGLWindow)return NULL;
 s_hGLDC=GetDC(s_hGLWindow);
 if(!s_hGLDC){cleanup();return NULL;}
 PIXELFORMATDESCRIPTOR pfd={};pfd.nSize=sizeof(pfd);pfd.nVersion=1;pfd.dwFlags=PFD_DRAW_TO_WINDOW|PFD_SUPPORT_OPENGL|PFD_DOUBLEBUFFER;pfd.iPixelType=PFD_TYPE_RGBA;pfd.cColorBits=32;pfd.cDepthBits=24;pfd.cStencilBits=8;
 GL46_ProbeMultisampleFormats();
 int nAA=MAX(0,MIN(mode.m_nAASamples,s_nMaxMSAASamples));
 if(!GetPixelFormat(s_hGLDC))
 {
  // A pixel format can only be set once per window, so the AA request must be
  // folded in here; without it (or on any failure) fall back to the plain
  // descriptor.  MSAA then applies to the whole default framebuffer.
  bool bSet=false;
  if(nAA>1)
  {
   int chosen=0;
   if(GL46_TryChooseMSAAFormat(s_hGLDC,nAA,&chosen) && SetPixelFormat(s_hGLDC,chosen,&pfd))
   {
    s_nCurrentAASamples=nAA;
    Msg("[shaderapigl] MSAA %dx enabled (pixel format %d)\n",nAA,chosen);
    bSet=true;
   }
  }
  if(!bSet)
  {
   s_nCurrentAASamples=1;
   int format=ChoosePixelFormat(s_hGLDC,&pfd);
   if(!format || !SetPixelFormat(s_hGLDC,format,&pfd)){cleanup();return NULL;}
   if(nAA>1) Msg("[shaderapigl] MSAA %dx unavailable on this pixel format; running single-sampled\n",nAA);
  }
 }
 s_hGLRC=wglCreateContext(s_hGLDC);
 if(!s_hGLRC || !wglMakeCurrent(s_hGLDC,s_hGLRC)){cleanup();return NULL;}
 typedef HGLRC(WINAPI *CreateContextAttribs)(HDC,HGLRC,const int*);
 PROC entry=wglGetProcAddress("wglCreateContextAttribsARB");
 CreateContextAttribs create=(entry && entry!=(PROC)1 && entry!=(PROC)2 && entry!=(PROC)3 && entry!=(PROC)-1)?(CreateContextAttribs)entry:NULL;
 const int attrs[]={0x2091,4,0x2092,6,0x9126,1,0}; // OpenGL 4.6 core
 HGLRC context=create?create(s_hGLDC,NULL,attrs):NULL;
 wglMakeCurrent(NULL,NULL);wglDeleteContext(s_hGLRC);s_hGLRC=context;
 if(!s_hGLRC || !wglMakeCurrent(s_hGLDC,s_hGLRC))
 {
  Warning("[shaderapigl] A native OpenGL 4.6 core context is required\n");
  cleanup();return NULL;
 }
 if(!gladLoadGLLoader([](const char *name)->void*{PROC proc=wglGetProcAddress(name);if(proc && proc!=(PROC)1 && proc!=(PROC)2 && proc!=(PROC)3 && proc!=(PROC)-1)return (void*)proc;return (void*)GetProcAddress(GetModuleHandleA("opengl32.dll"),name);}) || !GLAD_GL_VERSION_4_6)
 {
  Warning("[shaderapigl] OpenGL 4.6 entry points unavailable\n");
  cleanup();return NULL;
 }
 glClipControl(GL_LOWER_LEFT,GL_ZERO_TO_ONE);
 GL46_ApplySwapInterval(mode.m_bWaitForVSync!=0,"mode change");
 if(!GL46_InitRenderer(w,h))
 {
  Warning("[shaderapigl] Native renderer resource initialization failed\n");
  cleanup();return NULL;
 }
 rendererReady=true;
 s_nMaterialLevel=GL46_MaterialLevel(mode.m_nDXLevel);
 Msg("[shaderapigl] Native OpenGL 4.6: %s | %s | %dx%d; no D3D9/ToGL\n",glGetString(GL_RENDERER),glGetString(GL_VERSION),w,h);
 return ShaderInterfaceFactory;
}

// Gets the number of adapters...
int	 CShaderDeviceMgrGL::GetAdapterCount() const
{
 return 1;
}

bool CShaderDeviceMgrGL::GetRecommendedConfigurationInfo( int nAdapter, int nDXLevel, KeyValues *pKeyValues ) 
{

	if ( nAdapter != 0 || !pKeyValues ) return false;
	// The only material families implemented by this backend are 80/81/90.
	// MSAA runs through the default framebuffer's pixel format (probed at
	// startup, user-selected, off by default); integer HDR and flashlight
	// depth shadows are supported at material family 90.  CSAA is not.
	if ( nDXLevel != 0 && nDXLevel != 80 && nDXLevel != 81 && nDXLevel != 90 ) return false;
	pKeyValues->SetInt( "ConVar.mat_dxlevel", GL46_MaterialLevel( nDXLevel ) );
	pKeyValues->SetInt( "DefaultRes", 1280 );
	pKeyValues->SetInt( "ConVar.mat_picmip", 0 );
	pKeyValues->SetInt( "ConVar.r_rootlod", 0 );
	pKeyValues->SetInt( "ConVar.mat_reducefillrate", 0 );
	pKeyValues->SetInt( "ConVar.mat_trilinear", 1 );
	pKeyValues->SetInt( "ConVar.mat_forceaniso", 1 );
	pKeyValues->SetInt( "ConVar.mat_softwarelighting", 0 );
	pKeyValues->SetInt( "ConVar.mat_forcehardwaresync", 0 );
	pKeyValues->SetInt( "ConVar.mat_antialias", 0 );
	pKeyValues->SetInt( "ConVar.mat_aaquality", 0 );
	pKeyValues->SetInt( "ConVar.mat_hdr_level", 2 );
	pKeyValues->SetInt( "ConVar.mat_bumpmap", 0 );
	pKeyValues->SetInt( "ConVar.mat_specular", 0 );
	pKeyValues->SetInt( "ConVar.mat_phong", 0 );
	pKeyValues->SetInt( "ConVar.mat_parallaxmap", 0 );
	pKeyValues->SetInt( "ConVar.mat_colorcorrection", 0 );
	pKeyValues->SetInt( "ConVar.mat_motion_blur_enabled", 0 );
	pKeyValues->SetInt( "ConVar.r_flashlightdepthtexture", 1 );
	pKeyValues->SetInt( "ConVar.mat_disablehwmorph", 1 );
	pKeyValues->SetInt( "ConVar.r_waterforceexpensive", 0 );
	pKeyValues->SetInt( "ConVar.r_waterforcereflectentities", 0 );
	return true;
}

// Returns info about each adapter
void CShaderDeviceMgrGL::GetAdapterInfo( int adapter, MaterialAdapterInfo_t& info ) const
{

	memset( &info, 0, sizeof(info) );
	if ( adapter != 0 ) return;
	info.m_nDXSupportLevel = GL46_MAX_MATERIAL_LEVEL;
	info.m_nMaxDXSupportLevel = GL46_MAX_MATERIAL_LEVEL;
	Q_strncpy( info.m_pDriverName, "Native OpenGL 4.6 (Source material compatibility 90)", sizeof(info.m_pDriverName) );
}

// Returns the number of modes
int	 CShaderDeviceMgrGL::GetModeCount( int nAdapter ) const
{
 DEVMODE dm={};dm.dmSize=sizeof(dm);int count=0;while(EnumDisplaySettings(NULL,count,&dm))++count;return count;
}

// Returns mode information..
void CShaderDeviceMgrGL::GetModeInfo( ShaderDisplayMode_t *pInfo, int nAdapter, int nMode ) const
{
 DEVMODE dm={};dm.dmSize=sizeof(dm);memset(pInfo,0,sizeof(*pInfo));if(EnumDisplaySettings(NULL,nMode,&dm)){pInfo->m_nWidth=dm.dmPelsWidth;pInfo->m_nHeight=dm.dmPelsHeight;pInfo->m_Format=IMAGE_FORMAT_BGRX8888;pInfo->m_nRefreshRateNumerator=dm.dmDisplayFrequency;pInfo->m_nRefreshRateDenominator=1;}
}

void CShaderDeviceMgrGL::GetCurrentModeInfo( ShaderDisplayMode_t* pInfo, int nAdapter ) const
{
 DEVMODE dm={};dm.dmSize=sizeof(dm);memset(pInfo,0,sizeof(*pInfo));if(EnumDisplaySettings(NULL,ENUM_CURRENT_SETTINGS,&dm)){pInfo->m_nWidth=dm.dmPelsWidth;pInfo->m_nHeight=dm.dmPelsHeight;pInfo->m_Format=IMAGE_FORMAT_BGRX8888;pInfo->m_nRefreshRateNumerator=dm.dmDisplayFrequency;pInfo->m_nRefreshRateDenominator=1;}
}


//-----------------------------------------------------------------------------
//
// Shader device empty
//
//-----------------------------------------------------------------------------
void CShaderDeviceGL::GetWindowSize( int &width, int &height ) const
{
 RECT rect={};if(s_hGLWindow && GetClientRect(s_hGLWindow,&rect)){width=rect.right;height=rect.bottom;}else GL46_GetBackBufferSize(width,height);
}

void CShaderDeviceGL::GetBackBufferDimensions( int& width, int& height ) const
{
 GL46_GetBackBufferSize(width,height);
}

// Use this to spew information about the 3D layer 
void CShaderDeviceGL::SpewDriverInfo() const
{
 Msg("Native OpenGL 4.6 renderbackend\n");
}

// Creates/ destroys a child window
bool CShaderDeviceGL::AddView( void* hwnd )
{
	return true;
}

void CShaderDeviceGL::RemoveView( void* hwnd )
{
}

// Activates a view
void CShaderDeviceGL::SetView( void* hwnd )
{
}

void CShaderDeviceGL::ReleaseResources()
{
}

void CShaderDeviceGL::ReacquireResources()
{
}

// Creates/destroys Mesh
IMesh* CShaderDeviceGL::CreateStaticMesh( VertexFormat_t fmt, const char *pTextureBudgetGroup, IMaterial * pMaterial )
{
	CGLMesh *mesh = new CGLMesh( false );
	mesh->Configure( fmt, pMaterial );
	return mesh;
}

void CShaderDeviceGL::DestroyStaticMesh( IMesh* mesh )
{
	if ( mesh && mesh != &m_Mesh && mesh != &m_DynamicMesh ) delete static_cast<CGLMesh *>(mesh);
}

IVertexBuffer *CShaderDeviceGL::CreateVertexBuffer( ShaderBufferType_t type, VertexFormat_t fmt, int nVertexCount, const char *pTextureBudgetGroup )
{
	CGLMesh *mesh = new CGLMesh( type == SHADER_BUFFER_TYPE_DYNAMIC || type == SHADER_BUFFER_TYPE_DYNAMIC_TEMP );
	mesh->SetFormat( fmt );
	return mesh;
}

void CShaderDeviceGL::DestroyVertexBuffer( IVertexBuffer *pVertexBuffer )
{
	if ( pVertexBuffer && pVertexBuffer != &m_Mesh && pVertexBuffer != &m_DynamicMesh ) delete pVertexBuffer;
}

IIndexBuffer *CShaderDeviceGL::CreateIndexBuffer( ShaderBufferType_t bufferType, MaterialIndexFormat_t fmt, int nIndexCount, const char *pTextureBudgetGroup )
{
	CGLMesh *mesh = new CGLMesh( bufferType == SHADER_BUFFER_TYPE_DYNAMIC || bufferType == SHADER_BUFFER_TYPE_DYNAMIC_TEMP );
	mesh->BeginCastBuffer( fmt );
	return mesh;
}

void CShaderDeviceGL::DestroyIndexBuffer( IIndexBuffer *pIndexBuffer )
{
	if ( pIndexBuffer && pIndexBuffer != &m_Mesh && pIndexBuffer != &m_DynamicMesh ) delete static_cast<CGLMesh *>(pIndexBuffer);
}

IVertexBuffer *CShaderDeviceGL::GetDynamicVertexBuffer( int streamID, VertexFormat_t vertexFormat, bool bBuffered )
{
	m_DynamicMesh.SetFormat( vertexFormat );
	return &m_DynamicMesh;
}

IIndexBuffer *CShaderDeviceGL::GetDynamicIndexBuffer( MaterialIndexFormat_t fmt, bool bBuffered )
{
	m_DynamicMesh.BeginCastBuffer( fmt );
	return &m_DynamicMesh;
}



//-----------------------------------------------------------------------------
//
// The empty mesh...
//
//-----------------------------------------------------------------------------
CGLMesh::CGLMesh( bool bIsDynamic ) : m_bIsDynamic( bIsDynamic )
{
	m_VertexFormat = VERTEX_POSITION;
	m_PrimitiveType = MATERIAL_TRIANGLES;
	m_pMaterial = NULL;
	m_pVertexOverride = m_pIndexOverride = m_pColorMesh = m_pFlexMesh = NULL;
	m_nColorOffsetInBytes = m_nFlexOffsetInBytes = 0;
	m_nVertexCount = m_nIndexCount = 0;
	m_nVertexLockFirst = m_nVertexLockCount = m_nIndexLockFirst = m_nIndexLockCount = 0;
	m_bVertexLocked = m_bIndexLocked = false;
}

CGLMesh::~CGLMesh()
{
}

void CGLMesh::SetFormat( VertexFormat_t format )
{
	if ( !format ) format = VERTEX_POSITION;
	if ( m_VertexFormat == format ) return;
	if ( m_bVertexLocked )
		Error( "[shaderapigl] changing a locked mesh vertex format\n" );
	m_VertexFormat = format;
	m_nVertexCount = 0;
	m_VertexMemory.RemoveAll();
}

void CGLMesh::Configure( VertexFormat_t format, IMaterial *material, IMesh *vertices, IMesh *indices )
{
	SetFormat( format );
	m_pMaterial = material;
	m_pVertexOverride = static_cast<CGLMesh *>( vertices );
	m_pIndexOverride = static_cast<CGLMesh *>( indices );
	m_pColorMesh = m_pFlexMesh = NULL;
	m_nColorOffsetInBytes = m_nFlexOffsetInBytes = 0;
}

void CGLMesh::BeginCastBuffer( MaterialIndexFormat_t format )
{
	if ( format != MATERIAL_INDEX_FORMAT_16BIT && format != MATERIAL_INDEX_FORMAT_UNKNOWN )
		Error( "[shaderapigl] unsupported mesh index format %d\n", (int)format );
}

int CGLMesh::GetRoomRemaining() const
{
	return Max( 0, 65535 - m_nVertexCount );
}

bool CGLMesh::Lock( int nMaxIndexCount, bool bAppend, IndexDesc_t& desc )
{
	memset( &desc, 0, sizeof(desc) );
	if ( m_bIndexLocked || nMaxIndexCount < 0 || nMaxIndexCount > 16 * 1024 * 1024 ) return false;
	m_nIndexLockFirst = bAppend ? m_nIndexCount : 0;
	m_nIndexLockCount = nMaxIndexCount;
	int required = m_nIndexLockFirst + nMaxIndexCount;
	if ( required < m_nIndexLockFirst || required > 16 * 1024 * 1024 ) return false;
	if ( m_IndexMemory.Count() < Max( required, 1 ) ) m_IndexMemory.SetCount( Max( required, 1 ) );
	if ( !bAppend ) m_nIndexCount = 0;
	m_bIndexLocked = true;
	desc.m_pIndices = m_IndexMemory.Base() + m_nIndexLockFirst;
	desc.m_nIndexSize = 1;
	desc.m_nFirstIndex = m_nIndexLockFirst;
	desc.m_nOffset = m_nIndexLockFirst * sizeof(unsigned short);
	return true;
}

void CGLMesh::Unlock( int nWrittenIndexCount, IndexDesc_t& desc )
{
	if ( !m_bIndexLocked ) return;
	if ( nWrittenIndexCount < 0 || nWrittenIndexCount > m_nIndexLockCount )
		Error( "[shaderapigl] index unlock exceeds locked range\n" );
	m_nIndexCount = Max( m_nIndexCount, m_nIndexLockFirst + nWrittenIndexCount );
	m_bIndexLocked = false;
}

void CGLMesh::ModifyBegin( bool bReadOnly, int nFirstIndex, int nIndexCount, IndexDesc_t& desc )
{
	memset( &desc, 0, sizeof(desc) );
	if ( m_bIndexLocked || nFirstIndex < 0 || nIndexCount < 0 || nFirstIndex > m_nIndexCount - nIndexCount )
		Error( "[shaderapigl] index modify range outside mesh\n" );
	m_bIndexLocked = true;
	m_nIndexLockFirst = nFirstIndex;
	m_nIndexLockCount = nIndexCount;
	desc.m_pIndices = m_IndexMemory.Base() + nFirstIndex;
	desc.m_nIndexSize = 1;
	desc.m_nFirstIndex = nFirstIndex;
	desc.m_nOffset = nFirstIndex * sizeof(unsigned short);
}

void CGLMesh::ModifyEnd( IndexDesc_t& desc )
{
	m_bIndexLocked = false;
}

void CGLMesh::Spew( int nIndexCount, const IndexDesc_t & desc )
{
	Msg( "[shaderapigl] mesh %p: %d indices, %d vertices\n", this, m_nIndexCount, m_nVertexCount );
}

void CGLMesh::ValidateData( int nIndexCount, const IndexDesc_t &desc )
{
	Assert( nIndexCount >= 0 && desc.m_pIndices && desc.m_nIndexSize == 1 );
}

bool CGLMesh::Lock( int nVertexCount, bool bAppend, VertexDesc_t &desc )
{
	memset( &desc, 0, sizeof(desc) );
	if ( m_bVertexLocked || nVertexCount < 0 || nVertexCount > 65535 ) return false;
	ComputeVertexDesc( NULL, m_VertexFormat, desc );
	const int stride = desc.m_ActualVertexSize;
	m_nVertexLockFirst = bAppend ? m_nVertexCount : 0;
	m_nVertexLockCount = nVertexCount;
	int required = m_nVertexLockFirst + nVertexCount;
	if ( required > 65535 || stride <= 0 || stride > 4096 ) return false;
	if ( m_VertexMemory.Count() < Max( required, 1 ) * stride )
		m_VertexMemory.SetCount( Max( required, 1 ) * stride );
	if ( !bAppend ) m_nVertexCount = 0;
	ComputeVertexDesc( m_VertexMemory.Base() + m_nVertexLockFirst * stride, m_VertexFormat, desc );
	desc.m_nFirstVertex = m_nVertexLockFirst;
	desc.m_nOffset = m_nVertexLockFirst * stride;
	m_bVertexLocked = true;
	return true;
}

void CGLMesh::Unlock( int nVertexCount, VertexDesc_t &desc )
{
	if ( !m_bVertexLocked ) return;
	if ( nVertexCount < 0 || nVertexCount > m_nVertexLockCount )
		Error( "[shaderapigl] vertex unlock exceeds locked range\n" );
	m_nVertexCount = Max( m_nVertexCount, m_nVertexLockFirst + nVertexCount );
	m_bVertexLocked = false;
}

void CGLMesh::Spew( int nVertexCount, const VertexDesc_t &desc )
{
	Msg( "[shaderapigl] mesh %p: stride %d, %d vertices\n", this, desc.m_ActualVertexSize, m_nVertexCount );
}

void CGLMesh::ValidateData( int nVertexCount, const VertexDesc_t & desc )
{
	Assert( nVertexCount >= 0 && desc.m_ActualVertexSize > 0 );
}

void CGLMesh::LockMesh( int numVerts, int numIndices, MeshDesc_t& desc )
{
	if ( !Lock( numVerts, false, static_cast<VertexDesc_t&>(desc) ) )
		Error( "[shaderapigl] failed to lock %d mesh vertices\n", numVerts );
	if ( numIndices >= 0 )
	{
		if ( !Lock( numIndices, false, static_cast<IndexDesc_t&>(desc) ) )
			Error( "[shaderapigl] failed to lock %d mesh indices\n", numIndices );
	}
	else
	{
		memset( static_cast<IndexDesc_t *>(&desc), 0, sizeof(IndexDesc_t) );
	}
}

void CGLMesh::UnlockMesh( int numVerts, int numIndices, MeshDesc_t& desc )
{
	Unlock( numVerts, static_cast<VertexDesc_t&>(desc) );
	Unlock( numIndices, static_cast<IndexDesc_t&>(desc) );
}

void CGLMesh::ModifyBeginEx( bool bReadOnly, int firstVertex, int numVerts, int firstIndex, int numIndices, MeshDesc_t& desc )
{
	if ( numVerts == -1 ) numVerts = m_nVertexCount - firstVertex;
	if ( m_bVertexLocked || firstVertex < 0 || numVerts < 0 || firstVertex > m_nVertexCount - numVerts )
		Error( "[shaderapigl] vertex modify range outside mesh\n" );
	VertexDesc_t &vertex = static_cast<VertexDesc_t&>(desc);
	memset( &vertex, 0, sizeof(vertex) );
	ComputeVertexDesc( m_VertexMemory.Base(), m_VertexFormat, vertex );
	const int stride = vertex.m_ActualVertexSize;
	ComputeVertexDesc( m_VertexMemory.Base() + firstVertex * stride, m_VertexFormat, vertex );
	vertex.m_nFirstVertex = firstVertex;
	vertex.m_nOffset = firstVertex * stride;
	m_nVertexLockFirst = firstVertex;
	m_nVertexLockCount = numVerts;
	m_bVertexLocked = true;
	ModifyBegin( bReadOnly, firstIndex, numIndices, static_cast<IndexDesc_t&>(desc) );
}

void CGLMesh::ModifyBegin( int firstVertex, int numVerts, int firstIndex, int numIndices, MeshDesc_t& desc )
{
	ModifyBeginEx( false, firstVertex, numVerts, firstIndex, numIndices, desc );
}

void CGLMesh::ModifyEnd( MeshDesc_t& desc )
{
	m_bVertexLocked = m_bIndexLocked = false;
}

int CGLMesh::VertexCount() const
{
	return m_nVertexCount;
}

void CGLMesh::SetPrimitiveType( MaterialPrimitiveType_t type )
{
	if ( g_pShaderUtil && !g_pShaderUtil->OnSetPrimitiveType( this, type ) ) return;
	m_PrimitiveType = type;
}

bool CGLMesh::GetData( GL46MeshData &data ) const
{
	memset( &data, 0, sizeof(data) );
	const CGLMesh *vertices = m_pVertexOverride ? m_pVertexOverride : this;
	const CGLMesh *indices = m_pIndexOverride ? m_pIndexOverride : this;
	if ( vertices->m_bVertexLocked || indices->m_bIndexLocked ||
		(vertices->m_nVertexCount <= 0 && indices->m_nIndexCount <= 0) ) return false;
	data.m_pMesh = const_cast<CGLMesh *>(this);
	data.m_pMaterial = m_pMaterial;
	data.m_VertexFormat = vertices->m_VertexFormat;
	data.m_PrimitiveType = m_PrimitiveType;
	data.m_pVertices = vertices->m_VertexMemory.Base();
	data.m_nVertexCount = vertices->m_nVertexCount;
	ComputeVertexDesc( const_cast<unsigned char *>(data.m_pVertices), data.m_VertexFormat, data.m_VertexDesc );
	data.m_nVertexStride = data.m_VertexDesc.m_ActualVertexSize;
	data.m_nIndexCount = indices->m_nIndexCount;
	data.m_pIndices = indices->m_nIndexCount ? indices->m_IndexMemory.Base() : NULL;
	if ( m_pColorMesh && m_pColorMesh->m_nVertexCount > 0 )
	{
		data.m_pColorVertices = m_pColorMesh->m_VertexMemory.Base();
		ComputeVertexDesc( const_cast<unsigned char *>(data.m_pColorVertices), m_pColorMesh->m_VertexFormat, data.m_ColorDesc );
		const int colorStride = data.m_ColorDesc.m_ActualVertexSize;
		if ( colorStride <= 0 || m_nColorOffsetInBytes % colorStride != 0 )
			Error( "[shaderapigl] unaligned color stream byte offset\n" );
		data.m_nColorVertexOffset = m_nColorOffsetInBytes / colorStride;
		data.m_nColorVertexCount = m_pColorMesh->m_nVertexCount;
	}
	if ( m_pFlexMesh && m_pFlexMesh->m_nVertexCount > 0 && !m_pFlexMesh->m_bVertexLocked )
	{
		data.m_pFlexVertices = m_pFlexMesh->m_VertexMemory.Base();
		ComputeVertexDesc( const_cast<unsigned char *>(data.m_pFlexVertices), m_pFlexMesh->m_VertexFormat, data.m_FlexDesc );
		data.m_nFlexOffsetInBytes = m_nFlexOffsetInBytes;
		data.m_nFlexVertexCount = m_pFlexMesh->m_nVertexCount;
	}
	return true;
}

bool GL46_GetMeshData( IMesh *mesh, GL46MeshData &data )
{
	return mesh && static_cast<CGLMesh *>(mesh)->GetData( data );
}

bool GL46_RunMeshSelfTest()
{
	const VertexFormat_t format = VERTEX_POSITION | VERTEX_NORMAL | VERTEX_COLOR |
		VERTEX_TEXCOORD_SIZE( 0, 2 ) | VERTEX_TEXCOORD_SIZE( 1, 2 );
	CGLMesh first( false ), second( false );
	first.SetFormat( format );
	second.SetFormat( format );
	MeshDesc_t a, b;
	first.LockMesh( 3, 3, a );
	second.LockMesh( 3, 3, b );
	bool passed = a.m_ActualVertexSize > 0 && a.m_pPosition != a.m_pNormal &&
		a.m_pPosition != a.m_pTexCoord[0] && a.m_pTexCoord[0] != a.m_pTexCoord[1] &&
		a.m_pPosition != b.m_pPosition && a.m_pIndices != b.m_pIndices && a.m_nIndexSize == 1;
	a.m_pPosition[0] = 17.0f;
	a.m_pNormal[0] = 0.5f;
	a.m_pColor[0] = 128;
	a.m_pTexCoord[0][0] = 0.25f;
	a.m_pTexCoord[1][0] = 0.75f;
	for ( int i = 0; i < 3; ++i ) a.m_pIndices[i] = i;
	first.UnlockMesh( 3, 3, a );
	second.UnlockMesh( 3, 3, b );
	VertexDesc_t appended;
	passed = first.Lock( 1, true, appended ) && passed;
	passed = appended.m_nFirstVertex == 3 && appended.m_nOffset == 3 * a.m_ActualVertexSize && passed;
	appended.m_pPosition[0] = 31.0f;
	first.Unlock( 1, appended );
	IndexDesc_t appendedIndices;
	passed = first.Lock( 1, true, appendedIndices ) && passed;
	passed = appendedIndices.m_nFirstIndex == 3 && appendedIndices.m_nOffset == 6 && passed;
	appendedIndices.m_pIndices[0] = 3;
	first.Unlock( 1, appendedIndices );
	MeshDesc_t modified;
	first.ModifyBeginEx( false, 1, 1, 1, 1, modified );
	passed = modified.m_nFirstVertex == 1 && modified.VertexDesc_t::m_nOffset == (unsigned)a.m_ActualVertexSize && passed;
	modified.m_pPosition[0] = 23.0f;
	modified.m_pIndices[0] = 2;
	first.ModifyEnd( modified );
	GL46MeshData data;
	passed = first.GetData( data ) && passed;
	passed = data.m_nVertexCount == 4 && data.m_nIndexCount == 4 &&
		data.m_VertexDesc.m_pPosition[0] == 17.0f && data.m_VertexDesc.m_pNormal[0] == 0.5f &&
		data.m_VertexDesc.m_pColor[0] == 128 && data.m_VertexDesc.m_pTexCoord[0][0] == 0.25f &&
		data.m_VertexDesc.m_pTexCoord[1][0] == 0.75f && data.m_pIndices[1] == 2 && data.m_pIndices[3] == 3 && passed;
	passed = *(const float *)(data.m_pVertices + data.m_nVertexStride) == 23.0f &&
		*(const float *)(data.m_pVertices + data.m_nVertexStride * 3) == 31.0f && passed;
	GL46VertexBinding slice;
	slice.buffer = &first;
	slice.offset = data.m_nVertexStride;
	slice.firstVertex = 1;
	slice.vertexCount = 2;
	GL46MeshData sliced;
	passed = GL46_SliceVertexBinding( slice, sliced ) && passed;
	passed = sliced.m_pVertices == data.m_pVertices + 2 * data.m_nVertexStride &&
		sliced.m_VertexDesc.m_pPosition == (float *)sliced.m_pVertices && sliced.m_nVertexCount == 2 && passed;
	CGLMesh indexOnly( false );
	IndexDesc_t indexDesc;
	passed = indexOnly.Lock( 3, false, indexDesc ) && passed;
	indexDesc.m_pIndices[0] = 0; indexDesc.m_pIndices[1] = 1; indexDesc.m_pIndices[2] = 2;
	indexOnly.Unlock( 3, indexDesc );
	GL46MeshData indexData;
	passed = indexOnly.GetData( indexData ) && indexData.m_nVertexCount == 0 && indexData.m_nIndexCount == 3 && passed;
	CGLMesh flex( true );
	flex.SetFormat( VERTEX_POSITION | VERTEX_WRINKLE | VERTEX_NORMAL );
	MeshDesc_t flexDesc;
	flex.LockMesh( 4, 0, flexDesc );
	flexDesc.m_pPosition[0] = 0.5f;
	const int flexStride = flexDesc.m_ActualVertexSize;
	flex.UnlockMesh( 4, 0, flexDesc );
	first.SetFlexMesh( &flex, flexStride );
	passed = first.GetData( data ) && data.m_pFlexVertices != NULL &&
		data.m_nFlexOffsetInBytes == flexStride && data.m_nFlexVertexCount == 4 && passed;
	first.DisableFlexMesh();
	passed = first.GetData( data ) && !data.m_pFlexVertices && passed;
	Msg( "[shaderapigl] CPU mesh storage self-test: %s\n", passed ? "PASSED" : "FAILED" );
	return passed;
}

static void GL46_SubmitMesh( GL46MeshData data )
{
	if ( data.m_nVertexCount <= 0 || data.m_nDrawIndexCount <= 0 ) return;
	CUtlVector<unsigned short> sequentialIndices;
	if ( !data.m_pIndices )
	{
		if ( data.m_nFirstIndex < 0 || data.m_nFirstIndex > data.m_nVertexCount - data.m_nDrawIndexCount )
			Error( "[shaderapigl] nonindexed draw exceeds vertex range\n" );
		sequentialIndices.SetCount( data.m_nDrawIndexCount );
		for ( int i = 0; i < data.m_nDrawIndexCount; ++i ) sequentialIndices[i] = data.m_nFirstIndex + i;
		data.m_pIndices = sequentialIndices.Base();
		data.m_nIndexCount = data.m_nDrawIndexCount;
		data.m_nFirstIndex = 0;
	}
	else if ( data.m_nFirstIndex < 0 || data.m_nFirstIndex > data.m_nIndexCount - data.m_nDrawIndexCount )
	{
		Error( "[shaderapigl] draw exceeds index range\n" );
	}
	for ( int i = 0; i < data.m_nDrawIndexCount; ++i )
	{
		if ( data.m_pIndices[data.m_nFirstIndex + i] >= data.m_nVertexCount )
			Error( "[shaderapigl] draw index references a vertex outside the mesh\n" );
	}
	GL46_GetState().staticLightVertex = data.m_pColorVertices != NULL;
	GL46_DrawMesh( data );
}

void CGLMesh::Draw( int firstIndex, int numIndices )
{
	if ( g_pShaderUtil && !g_pShaderUtil->OnDrawMesh( this, firstIndex, numIndices ) ) return;
	GL46MeshData data;
	if ( !GetData( data ) ) return;
	if ( firstIndex == -1 || numIndices == 0 )
	{
		firstIndex = 0;
		numIndices = data.m_pIndices ? data.m_nIndexCount : data.m_nVertexCount;
	}
	int available = data.m_pIndices ? data.m_nIndexCount : data.m_nVertexCount;
	if ( firstIndex < 0 || numIndices < 0 || firstIndex > available - numIndices )
		Error( "[shaderapigl] draw range outside mesh\n" );
	data.m_nFirstIndex = firstIndex;
	data.m_nDrawIndexCount = numIndices;
	if ( numIndices ) GL46_SubmitMesh( data );
}

void CGLMesh::Draw( CPrimList *pPrims, int nPrims )
{
	if ( !pPrims || nPrims <= 0 ) return;
	if ( g_pShaderUtil && !g_pShaderUtil->OnDrawMesh( this, pPrims, nPrims ) ) return;
	GL46MeshData data;
	if ( !GetData( data ) ) return;
	int available = data.m_pIndices ? data.m_nIndexCount : data.m_nVertexCount;
	for ( int i = 0; i < nPrims; ++i )
	{
		if ( pPrims[i].m_FirstIndex < 0 || pPrims[i].m_NumIndices < 0 || pPrims[i].m_FirstIndex > available - pPrims[i].m_NumIndices )
			Error( "[shaderapigl] primitive list outside mesh\n" );
		data.m_nFirstIndex = pPrims[i].m_FirstIndex;
		data.m_nDrawIndexCount = pPrims[i].m_NumIndices;
		if ( data.m_nDrawIndexCount ) GL46_SubmitMesh( data );
	}
}

void CShaderAPIGL::BindVertexBuffer( int streamID, IVertexBuffer *pVertexBuffer, int nOffsetInBytes, int nFirstVertex, int nVertexCount, VertexFormat_t fmt, int nRepetitions1 )
{
	if ( streamID < 0 || streamID >= 4 ) Error( "[shaderapigl] invalid vertex stream %d\n", streamID );
	GL46VertexBinding &binding = m_BufferBindings.streams[streamID];
	binding = GL46VertexBinding();
	if ( !pVertexBuffer ) return;
	if ( nOffsetInBytes < 0 || nFirstVertex < 0 || nVertexCount < 0 )
		Error( "[shaderapigl] negative vertex binding range\n" );
	if ( nRepetitions1 != 1 ) Error( "[shaderapigl] instanced vertex bindings are not supported\n" );
	binding.buffer = pVertexBuffer;
	binding.offset = nOffsetInBytes;
	binding.firstVertex = nFirstVertex;
	binding.vertexCount = nVertexCount;
	binding.usage = fmt;
}

void CShaderAPIGL::BindIndexBuffer( IIndexBuffer *pIndexBuffer, int nOffsetInBytes )
{
	if ( nOffsetInBytes < 0 || (nOffsetInBytes % sizeof(unsigned short)) != 0 )
		Error( "[shaderapigl] invalid index buffer byte offset\n" );
	if ( pIndexBuffer && pIndexBuffer->IndexFormat() != MATERIAL_INDEX_FORMAT_16BIT )
		Error( "[shaderapigl] native buffer drawing requires 16-bit indices\n" );
	m_BufferBindings.indices = pIndexBuffer;
	m_BufferBindings.indexOffset = nOffsetInBytes;
}

static bool GL46_SliceVertexBinding( const GL46VertexBinding &binding, GL46MeshData &data )
{
	if ( !binding.buffer || !GL46_GetMeshData( static_cast<IMesh *>(binding.buffer), data ) ) return false;
	if ( data.m_nVertexStride <= 0 || binding.offset % data.m_nVertexStride != 0 )
		Error( "[shaderapigl] vertex byte offset is not aligned to its layout\n" );
	const int baseVertex = binding.offset / data.m_nVertexStride;
	if ( baseVertex > data.m_nVertexCount || binding.firstVertex > data.m_nVertexCount - baseVertex ||
		binding.vertexCount > data.m_nVertexCount - baseVertex - binding.firstVertex )
		Error( "[shaderapigl] vertex binding exceeds uploaded buffer\n" );
	data.m_pVertices += (baseVertex + binding.firstVertex) * data.m_nVertexStride;
	data.m_nVertexCount = binding.vertexCount;
	// Usage can omit fields, but must never change the physical storage layout.
	ComputeVertexDesc( const_cast<unsigned char *>(data.m_pVertices), data.m_VertexFormat, data.m_VertexDesc );
	data.m_nColorVertexOffset += baseVertex + binding.firstVertex;
	data.m_nFlexOffsetInBytes += (baseVertex + binding.firstVertex) * data.m_FlexDesc.m_ActualVertexSize;
	return true;
}

void CShaderAPIGL::Draw( MaterialPrimitiveType_t primitiveType, int firstIndex, int numIndices )
{
	if ( numIndices <= 0 ) return;
	if ( firstIndex < 0 ) Error( "[shaderapigl] negative buffer draw index\n" );
	const GL46VertexBinding &primary = m_BufferBindings.streams[0];
	GL46MeshData data;
	if ( !GL46_SliceVertexBinding( primary, data ) || data.m_nVertexCount <= 0 ) return;
	data.m_pMaterial = GL46_GetState().boundMaterial;
	data.m_PrimitiveType = primitiveType;
	for ( int stream = 1; stream < 4; ++stream )
	{
		const GL46VertexBinding &binding = m_BufferBindings.streams[stream];
		if ( !binding.buffer ) continue;
		GL46MeshData auxiliary;
		if ( !GL46_SliceVertexBinding( binding, auxiliary ) ) continue;
		const int relativeFirst = primary.firstVertex - binding.firstVertex;
		if ( relativeFirst < 0 || relativeFirst > auxiliary.m_nVertexCount - data.m_nVertexCount )
			Error( "[shaderapigl] auxiliary vertex stream does not cover draw vertices\n" );
		unsigned char *base = const_cast<unsigned char *>(auxiliary.m_pVertices) + relativeFirst * auxiliary.m_nVertexStride;
		VertexDesc_t desc;
		memset( &desc, 0, sizeof(desc) );
		ComputeVertexDesc( base, auxiliary.m_VertexFormat, desc );
		const VertexFormat_t usage = binding.usage ? binding.usage : auxiliary.m_VertexFormat;
		if ( usage & VERTEX_COLOR )
		{
			if ( !(auxiliary.m_VertexFormat & VERTEX_COLOR) ) Error( "[shaderapigl] color stream has no color attribute\n" );
			data.m_pColorVertices = base;
			data.m_ColorDesc = desc;
			data.m_nColorVertexOffset = 0;
			data.m_nColorVertexCount = data.m_nVertexCount;
		}
		else if ( usage & (VERTEX_POSITION | VERTEX_NORMAL) )
		{
			data.m_pFlexVertices = base;
			data.m_FlexDesc = desc;
			data.m_nFlexOffsetInBytes = 0;
			data.m_nFlexVertexCount = data.m_nVertexCount;
		}
		else Error( "[shaderapigl] unsupported auxiliary vertex stream layout\n" );
	}
	CUtlVector<unsigned short> rebasedIndices;
	data.m_pIndices = NULL;
	data.m_nIndexCount = 0;
	data.m_nFirstIndex = firstIndex;
	data.m_nDrawIndexCount = numIndices;
	if ( m_BufferBindings.indices )
	{
		GL46MeshData indices;
		if ( !GL46_GetMeshData( static_cast<IMesh *>(m_BufferBindings.indices), indices ) ) return;
		const int first = m_BufferBindings.indexOffset / sizeof(unsigned short);
		if ( first > indices.m_nIndexCount || firstIndex > indices.m_nIndexCount - first ||
			numIndices > indices.m_nIndexCount - first - firstIndex )
			Error( "[shaderapigl] buffer draw exceeds bound index buffer\n" );
		rebasedIndices.SetCount( numIndices );
		for ( int i = 0; i < numIndices; ++i )
		{
			const int index = indices.m_pIndices[first + firstIndex + i];
			if ( index < primary.firstVertex || index - primary.firstVertex >= primary.vertexCount )
				Error( "[shaderapigl] buffer draw index lies outside bound vertex range\n" );
			rebasedIndices[i] = index - primary.firstVertex;
		}
		data.m_pIndices = rebasedIndices.Base();
		data.m_nIndexCount = numIndices;
		data.m_nFirstIndex = 0;
	}
	GL46_SubmitMesh( data );
}

// Copy verts and/or indices to a mesh builder. This only works for temp meshes!
void CGLMesh::CopyToMeshBuilder( 
	int iStartVert,		// Which vertices to copy.
	int nVerts, 
	int iStartIndex,	// Which indices to copy.
	int nIndices, 
	int indexOffset,	// This is added to each index.
	CMeshBuilder &builder )
{
	GL46MeshData data;
	if ( !GetData( data ) ) return;
	if ( iStartVert < 0 || nVerts < 0 || iStartVert > data.m_nVertexCount - nVerts ||
		iStartIndex < 0 || nIndices < 0 || iStartIndex > data.m_nIndexCount - nIndices )
		Error( "[shaderapigl] mesh copy range outside mesh\n" );
	if ( nVerts )
	{
		if ( builder.VertexSize() != data.m_nVertexStride )
			Error( "[shaderapigl] mesh copy requires matching vertex layouts\n" );
		memcpy( (void *)builder.Position(), data.m_pVertices + iStartVert * data.m_nVertexStride, nVerts * data.m_nVertexStride );
		builder.AdvanceVertices( nVerts );
	}
	for ( int i = 0; i < nIndices; ++i )
	{
		const int index = data.m_pIndices[iStartIndex + i] + indexOffset;
		if ( index < 0 || index > 65535 ) Error( "[shaderapigl] mesh copy index overflow\n" );
		builder.Index( index );
		builder.AdvanceIndex();
	}
}

void CGLMesh::Spew( int numVerts, int numIndices, const MeshDesc_t & desc )
{
	Spew( numVerts, static_cast<const VertexDesc_t&>(desc) );
	Spew( numIndices, static_cast<const IndexDesc_t&>(desc) );
}

void CGLMesh::ValidateData( int numVerts, int numIndices, const MeshDesc_t & desc )
{
	ValidateData( numVerts, static_cast<const VertexDesc_t&>(desc) );
	ValidateData( numIndices, static_cast<const IndexDesc_t&>(desc) );
}

IMaterial* CGLMesh::GetMaterial()
{
	return m_pMaterial;
}

//-----------------------------------------------------------------------------
// The shader shadow interface
//-----------------------------------------------------------------------------
CShaderShadowGL::CShaderShadowGL()
{
	SetDefaultState();
}

CShaderShadowGL::~CShaderShadowGL()
{
}

// Sets the default *shadow* state
void CShaderShadowGL::SetDefaultState()
{
	GL46_GetState().shadowPipeline = RenderPipelineKey();
}

// Methods related to depth buffering
void CShaderShadowGL::DepthFunc( ShaderDepthFunc_t depthFunc )
{
	GL46_GetState().shadowPipeline.depthFunc = depthFunc;
}

void CShaderShadowGL::EnableDepthWrites( bool bEnable )
{
	GL46_GetState().shadowPipeline.depthWrite = bEnable;
}

void CShaderShadowGL::EnableDepthTest( bool bEnable )
{
	GL46_GetState().shadowPipeline.depthTest = bEnable;
}

void CShaderShadowGL::EnablePolyOffset( PolygonOffsetMode_t nOffsetMode )
{
	GL46_GetState().shadowPipeline.polygonOffset = nOffsetMode;
}

// Suppresses/activates color writing 
void CShaderShadowGL::EnableColorWrites( bool bEnable )
{
	GL46_GetState().shadowPipeline.colorWrite = bEnable;
}

// Suppresses/activates alpha writing 
void CShaderShadowGL::EnableAlphaWrites( bool bEnable )
{
	GL46_GetState().shadowPipeline.alphaWrite = bEnable;
}

// Methods related to alpha blending
void CShaderShadowGL::EnableBlending( bool bEnable )
{
	GL46_GetState().shadowPipeline.blend = bEnable;
}

void CShaderShadowGL::BlendFunc( ShaderBlendFactor_t srcFactor, ShaderBlendFactor_t dstFactor )
{
	GL46_GetState().shadowPipeline.srcBlend = srcFactor;
	GL46_GetState().shadowPipeline.dstBlend = dstFactor;
}

// A simpler method of dealing with alpha modulation
void CShaderShadowGL::EnableAlphaPipe( bool bEnable )
{
	GL46_GetState().shadowPipeline.alphaPipe = bEnable;
}

void CShaderShadowGL::EnableConstantAlpha( bool bEnable )
{
	GL46_GetState().shadowPipeline.constantAlpha = bEnable;
}

void CShaderShadowGL::EnableVertexAlpha( bool bEnable )
{
	GL46_GetState().shadowPipeline.vertexAlpha = bEnable;
}

void CShaderShadowGL::EnableTextureAlpha( TextureStage_t stage, bool bEnable )
{
	if ( (unsigned)stage < 16 ) GL46_GetState().shadowPipeline.samplers[stage].textureAlpha = bEnable;
}


// Alpha testing
void CShaderShadowGL::EnableAlphaTest( bool bEnable )
{
	GL46_GetState().shadowPipeline.alphaTest = bEnable;
}

void CShaderShadowGL::AlphaFunc( ShaderAlphaFunc_t alphaFunc, float alphaRef /* [0-1] */ )
{
	GL46_GetState().shadowPipeline.alphaFunc = alphaFunc;
	GL46_GetState().shadowPipeline.alphaRef = clamp( alphaRef, 0.0f, 1.0f );
}


// Wireframe/filled polygons
void CShaderShadowGL::PolyMode( ShaderPolyModeFace_t face, ShaderPolyMode_t polyMode )
{
	if ( face != SHADER_POLYMODEFACE_BACK ) GL46_GetState().shadowPipeline.polygonMode[0] = polyMode;
	if ( face != SHADER_POLYMODEFACE_FRONT ) GL46_GetState().shadowPipeline.polygonMode[1] = polyMode;
}


// Back face culling
void CShaderShadowGL::EnableCulling( bool bEnable )
{
	GL46_GetState().shadowPipeline.cull = bEnable;
}


// Alpha to coverage
void CShaderShadowGL::EnableAlphaToCoverage( bool bEnable )
{
	GL46_GetState().shadowPipeline.alphaToCoverage = bEnable;
}


// constant color + transparency
void CShaderShadowGL::EnableConstantColor( bool bEnable )
{
	GL46_GetState().shadowPipeline.constantColor = bEnable;
}

// Indicates the vertex format for use with a vertex shader
// The flags to pass in here come from the VertexFormatFlags_t enum
// If pTexCoordDimensions is *not* specified, we assume all coordinates
// are 2-dimensional
void CShaderShadowGL::VertexShaderVertexFormat( unsigned int nFlags, 
												   int nTexCoordCount,
												   int* pTexCoordDimensions,
												   int nUserDataSize )
{
	VertexFormat_t format = (nFlags & ~(VERTEX_BONE_INDEX | VERTEX_FORMAT_COMPRESSED)) |
		VERTEX_POSITION | VERTEX_FORMAT_VERTEX_SHADER | VERTEX_USERDATA_SIZE( clamp(nUserDataSize, 0, 4) );
	for ( int i = 0; i < nTexCoordCount && i < 8; ++i )
		format |= VERTEX_TEXCOORD_SIZE( i, pTexCoordDimensions ? clamp(pTexCoordDimensions[i], 0, 4) : 2 );
	GL46_GetState().shadowPipeline.vertexFormat = format;
}

// Indicates we're going to light the model
void CShaderShadowGL::EnableLighting( bool bEnable )
{
	GL46_GetState().shadowPipeline.lighting = bEnable;
}

void CShaderShadowGL::EnableSpecular( bool bEnable )
{
	GL46_GetState().shadowPipeline.specular = bEnable;
}

// Activate/deactivate skinning
void CShaderShadowGL::EnableVertexBlend( bool bEnable )
{
	GL46_GetState().shadowPipeline.vertexBlend = bEnable;
}

// per texture unit stuff
void CShaderShadowGL::OverbrightValue( TextureStage_t stage, float value )
{
	if ( (unsigned)stage < 16 ) GL46_GetState().shadowPipeline.samplers[stage].overbright = value;
}

void CShaderShadowGL::EnableTexture( Sampler_t stage, bool bEnable )
{
	if ( (unsigned)stage < 16 ) GL46_GetState().shadowPipeline.samplers[stage].enabled = bEnable;
}

void CShaderShadowGL::EnableCustomPixelPipe( bool bEnable )
{
	GL46_GetState().shadowPipeline.customPixelPipe = bEnable;
}

void CShaderShadowGL::CustomTextureStages( int stageCount )
{
	GL46_GetState().shadowPipeline.customTextureStages = stageCount;
}

void CShaderShadowGL::CustomTextureOperation( TextureStage_t stage, ShaderTexChannel_t channel, 
	ShaderTexOp_t op, ShaderTexArg_t arg1, ShaderTexArg_t arg2 )
{
	if ( (unsigned)stage >= 16 || (unsigned)channel >= 2 ) return;
	GL46TextureStage &s = GL46_GetState().shadowPipeline.samplers[stage];
	s.operation[channel] = op;
	s.argument1[channel] = arg1;
	s.argument2[channel] = arg2;
}

void CShaderShadowGL::EnableTexGen( TextureStage_t stage, bool bEnable )
{
	if ( (unsigned)stage < 16 ) GL46_GetState().shadowPipeline.samplers[stage].texGen = bEnable;
}

void CShaderShadowGL::TexGen( TextureStage_t stage, ShaderTexGenParam_t param )
{
	if ( (unsigned)stage < 16 ) GL46_GetState().shadowPipeline.samplers[stage].texGenParam = param;
}

// Sets the vertex and pixel shaders
void CShaderShadowGL::SetVertexShader( const char *pShaderName, int vshIndex )
{
	RenderPipelineKey &p = GL46_GetState().shadowPipeline;
	V_strncpy( p.vertexShader, pShaderName ? pShaderName : "", sizeof(p.vertexShader) );
	p.vertexShaderIndex = vshIndex;
}

void CShaderShadowGL::EnableBlendingSeparateAlpha( bool bEnable )
{
	GL46_GetState().shadowPipeline.separateAlphaBlend = bEnable;
}
void CShaderShadowGL::SetPixelShader( const char *pShaderName, int pshIndex )
{
	RenderPipelineKey &p = GL46_GetState().shadowPipeline;
	V_strncpy( p.pixelShader, pShaderName ? pShaderName : "", sizeof(p.pixelShader) );
	p.pixelShaderIndex = pshIndex;
}

void CShaderShadowGL::BlendFuncSeparateAlpha( ShaderBlendFactor_t srcFactor, ShaderBlendFactor_t dstFactor )
{
	GL46_GetState().shadowPipeline.srcAlphaBlend = srcFactor;
	GL46_GetState().shadowPipeline.dstAlphaBlend = dstFactor;
}
// indicates what per-vertex data we're providing
void CShaderShadowGL::DrawFlags( unsigned int drawFlags )
{
	GL46_GetState().shadowPipeline.drawFlags = drawFlags;
}



//-----------------------------------------------------------------------------
//
// Shader API Empty
//
//-----------------------------------------------------------------------------

//-----------------------------------------------------------------------------
// Constructor, destructor
//-----------------------------------------------------------------------------

CShaderAPIGL::CShaderAPIGL()  : m_Mesh( true )
{
}

CShaderAPIGL::~CShaderAPIGL()
{
}


bool CShaderAPIGL::DoRenderTargetsNeedSeparateDepthBuffer() const
{
	return false;
}

// Can we download textures?
bool CShaderAPIGL::CanDownloadTextures() const
{
 return true;
}

// Used to clear the transition table when we know it's become invalid.
void CShaderAPIGL::ClearSnapshots()
{
	GL46_GetState().snapshots.RemoveAll();
	GL46_GetState().currentSnapshot = (StateSnapshot_t)-1;
}

// Members of IMaterialSystemHardwareConfig
bool CShaderAPIGL::HasDestAlphaBuffer() const
{
 return true;
}

bool CShaderAPIGL::HasStencilBuffer() const
{
 return true;
}

int CShaderAPIGL::MaxViewports() const
{
	return 1;
}

int CShaderAPIGL::GetShadowFilterMode() const
{
	// ATI_NOPCF: the built-in shadow filter does the compare manually, so the
	// shader combo selects the non-hardware-PCF tap path.
	return 1;
}

int CShaderAPIGL::StencilBufferBits() const
{
 return 8;
}

int	 CShaderAPIGL::GetFrameBufferColorDepth() const
{
 return 32;
}

int  CShaderAPIGL::GetSamplerCount() const
{
 return 16;
}

bool CShaderAPIGL::HasSetDeviceGammaRamp() const
{
	return false;
}

bool CShaderAPIGL::SupportsCompressedTextures() const
{
 return false; // Convert VTF to RGBA in the native texture upload path.
}

VertexCompressionType_t CShaderAPIGL::SupportsCompressedVertices() const
{
	return VERTEX_COMPRESSION_NONE;
}

bool CShaderAPIGL::SupportsVertexAndPixelShaders() const
{
	return GetDXSupportLevel() >= 80;
}

bool CShaderAPIGL::SupportsPixelShaders_1_4() const
{
	return GetDXSupportLevel() >= 81;
}

bool CShaderAPIGL::SupportsPixelShaders_2_0() const
{
	return GetDXSupportLevel() >= 90;
}

bool CShaderAPIGL::SupportsPixelShaders_2_b() const
{
	return GetDXSupportLevel() >= 90;
}

bool CShaderAPIGL::ActuallySupportsPixelShaders_2_b() const
{
	return true;
}

bool CShaderAPIGL::SupportsShaderModel_3_0() const
{
	return false; // Native material compatibility stops at 90, not SM3/95.
}

bool CShaderAPIGL::SupportsStaticControlFlow() const
{
	if ( IsOpenGL() )
		return false;

	return SupportsVertexShaders_2_0();
}

bool CShaderAPIGL::SupportsVertexShaders_2_0() const
{
	return GetDXSupportLevel() >= 90;
}

int  CShaderAPIGL::MaximumAnisotropicLevel() const
{
 return 16;
}

void CShaderAPIGL::SetAnisotropicLevel( int nAnisotropyLevel )
{
}

int  CShaderAPIGL::MaxTextureWidth() const
{
	// Should be big enough to cover all cases
	return 16384;
}

int  CShaderAPIGL::MaxTextureHeight() const
{
	// Should be big enough to cover all cases
	return 16384;
}

int  CShaderAPIGL::MaxTextureAspectRatio() const
{
	// Should be big enough to cover all cases
	return 16384;
}


int	 CShaderAPIGL::TextureMemorySize() const
{
	// fake it
	return 64 * 1024 * 1024;
}

int  CShaderAPIGL::GetDXSupportLevel() const 
{
	return s_nMaterialLevel;
}

bool CShaderAPIGL::SupportsOverbright() const
{
	return true; // Native lightmap/static vertex-light decoding restores Source overbright.
}

bool CShaderAPIGL::SupportsCubeMaps() const
{
	if ((ShaderUtil()->GetConfig().dxSupportLevel > 0) &&
	    (ShaderUtil()->GetConfig().dxSupportLevel < 70))
		return false;

	return true;
}

bool CShaderAPIGL::SupportsNonPow2Textures() const
{
	return true;
}

bool CShaderAPIGL::SupportsMipmappedCubemaps() const
{
	if ((ShaderUtil()->GetConfig().dxSupportLevel > 0) &&
	    (ShaderUtil()->GetConfig().dxSupportLevel < 70))
		return false;

	return true;
}

int  CShaderAPIGL::GetTextureStageCount() const
{
 return 16;
}

int	 CShaderAPIGL::NumVertexShaderConstants() const
{
	return 128;
}

int	 CShaderAPIGL::NumBooleanVertexShaderConstants() const
{
	return 0;
}

int	 CShaderAPIGL::NumIntegerVertexShaderConstants() const
{
	return 0;
}

int	 CShaderAPIGL::NumPixelShaderConstants() const
{
	return 8;
}

int	 CShaderAPIGL::MaxNumLights() const
{
	return 4;
}

bool CShaderAPIGL::SupportsSpheremapping() const
{
	return false;
}


// This is the max dx support level supported by the card
int	CShaderAPIGL::GetMaxDXSupportLevel() const
{
	return GL46_MAX_MATERIAL_LEVEL;
}

bool CShaderAPIGL::SupportsHardwareLighting() const
{
	if ((ShaderUtil()->GetConfig().dxSupportLevel > 0) &&
	    (ShaderUtil()->GetConfig().dxSupportLevel < 70))
		return false;

	return true;
}

int	 CShaderAPIGL::MaxBlendMatrices() const
{
 return 128;
}

int	 CShaderAPIGL::MaxBlendMatrixIndices() const
{
 return 128;
}

int	 CShaderAPIGL::MaxVertexShaderBlendMatrices() const
{
 return 128;
}

int	CShaderAPIGL::MaxUserClipPlanes() const
{
	return 0;
}

bool CShaderAPIGL::SpecifiesFogColorInLinearSpace() const
{
	return false;
}

bool CShaderAPIGL::SupportsSRGB() const
{
	return true; // sRGB textures plus one explicit native output encoding.
}

bool CShaderAPIGL::FakeSRGBWrite() const
{
	return false;
}

bool CShaderAPIGL::CanDoSRGBReadFromRTs() const
{
	return true;
}

bool CShaderAPIGL::SupportsGLMixedSizeTargets() const
{
	return false;
}

const char *CShaderAPIGL::GetHWSpecificShaderDLLName() const
{
	return 0;
}

// Sets the default *dynamic* state
void CShaderAPIGL::SetDefaultState()
{
	GL46_GetState().ResetDynamic();
}


// Returns the snapshot id for the shader state
StateSnapshot_t	 CShaderAPIGL::TakeSnapshot( )
{
	GL46State &s = GL46_GetState();
	if ( s.snapshots.Count() >= 32767 ) { Warning("GL46: snapshot limit reached\n"); return (StateSnapshot_t)-1; }
	return (StateSnapshot_t)s.snapshots.AddToTail( s.shadowPipeline );
}

// Returns true if the state snapshot is transparent
bool CShaderAPIGL::IsTranslucent( StateSnapshot_t id ) const
{
	const RenderPipelineKey *p = GL46_GetState().Snapshot(id);
	return p && p->blend;
}

bool CShaderAPIGL::IsAlphaTested( StateSnapshot_t id ) const
{
	const RenderPipelineKey *p = GL46_GetState().Snapshot(id);
	return p && p->alphaTest;
}

bool CShaderAPIGL::IsDepthWriteEnabled( StateSnapshot_t id ) const
{
	const RenderPipelineKey *p = GL46_GetState().Snapshot(id);
	return p && p->depthWrite;
}

bool CShaderAPIGL::UsesVertexAndPixelShaders( StateSnapshot_t id ) const
{
	const RenderPipelineKey *p = GL46_GetState().Snapshot(id);
	return p && p->vertexShader[0] && p->pixelShader[0];
}

// Gets the vertex format for a set of snapshot ids
VertexFormat_t CShaderAPIGL::ComputeVertexFormat( int numSnapshots, StateSnapshot_t* pIds ) const
{
	VertexFormat_t format = 0;
	for ( int i = 0; pIds && i < numSnapshots; ++i )
	{
		const RenderPipelineKey *p = GL46_GetState().Snapshot(pIds[i]);
		if ( !p ) continue;
		format |= VertexFlags(p->vertexFormat);
		const int weights = Max(NumBoneWeights(format), NumBoneWeights(p->vertexFormat));
		const int userData = Max(UserDataSize(format), UserDataSize(p->vertexFormat));
		format = (format & ~(VertexFormat_t)(VERTEX_BONE_WEIGHT_MASK | USER_DATA_SIZE_MASK)) |
			VERTEX_BONEWEIGHT(weights) | VERTEX_USERDATA_SIZE(userData);
		for ( int coord = 0; coord < 8; ++coord )
		{
			const int dimension = Max(TexCoordSize(coord, format), TexCoordSize(coord, p->vertexFormat));
			format = (format & ~VERTEX_TEXCOORD_MASK(coord)) | VERTEX_TEXCOORD_SIZE(coord, dimension);
		}
	}
	return format;
}

// Gets the vertex format for a set of snapshot ids
VertexFormat_t CShaderAPIGL::ComputeVertexUsage( int numSnapshots, StateSnapshot_t* pIds ) const
{
	return ComputeVertexFormat( numSnapshots, pIds );
}

// Uses a state snapshot
void CShaderAPIGL::UseSnapshot( StateSnapshot_t snapshot )
{
	GL46State &s = GL46_GetState();
	const RenderPipelineKey *p = s.Snapshot(snapshot);
	if ( !p ) { Warning("GL46: invalid snapshot %d\n", (int)snapshot); return; }
	s.pipeline = *p;
	const GL46StencilOverride &stencil = s.stencilOverride;
	if ( stencil.fields & GL46StencilOverride::ENABLE ) s.pipeline.stencil = stencil.enabled;
	if ( stencil.fields & GL46StencilOverride::FAIL ) s.pipeline.stencilFail = stencil.fail;
	if ( stencil.fields & GL46StencilOverride::DEPTH_FAIL ) s.pipeline.stencilDepthFail = stencil.depthFail;
	if ( stencil.fields & GL46StencilOverride::PASS ) s.pipeline.stencilPass = stencil.pass;
	if ( stencil.fields & GL46StencilOverride::FUNCTION ) s.pipeline.stencilFunc = stencil.function;
	if ( stencil.fields & GL46StencilOverride::REFERENCE ) s.pipeline.stencilReference = stencil.reference;
	if ( stencil.fields & GL46StencilOverride::TEST_MASK ) s.pipeline.stencilMask = stencil.testMask;
	if ( stencil.fields & GL46StencilOverride::WRITE_MASK ) s.pipeline.stencilWriteMask = stencil.writeMask;
	s.currentSnapshot = snapshot;
}

// Sets the color to modulate by
void CShaderAPIGL::Color3f( float r, float g, float b )
{
	float *c = GL46_GetState().color;
	c[0]=r; c[1]=g; c[2]=b;
}

void CShaderAPIGL::Color3fv( float const* pColor )
{
	if ( pColor ) Color3f(pColor[0],pColor[1],pColor[2]);
}

void CShaderAPIGL::Color4f( float r, float g, float b, float a )
{
	Color3f(r,g,b);
	GL46_GetState().color[3]=a;
}

void CShaderAPIGL::Color4fv( float const* pColor )
{
	if ( pColor ) Color4f(pColor[0],pColor[1],pColor[2],pColor[3]);
}

// Faster versions of color
void CShaderAPIGL::Color3ub( unsigned char r, unsigned char g, unsigned char b )
{
	Color3f(r/255.0f,g/255.0f,b/255.0f);
}

void CShaderAPIGL::Color3ubv( unsigned char const* rgb )
{
	if ( rgb ) Color3ub(rgb[0],rgb[1],rgb[2]);
}

void CShaderAPIGL::Color4ub( unsigned char r, unsigned char g, unsigned char b, unsigned char a )
{
	Color4f(r/255.0f,g/255.0f,b/255.0f,a/255.0f);
}

void CShaderAPIGL::Color4ubv( unsigned char const* rgba )
{
	if ( rgba ) Color4ub(rgba[0],rgba[1],rgba[2],rgba[3]);
}

// The shade mode
void CShaderAPIGL::ShadeMode( ShaderShadeMode_t mode )
{
}

// Binds a particular material to render with
void CShaderAPIGL::Bind( IMaterial* pMaterial )
{
	GL46_GetState().boundMaterial = pMaterial;
}

// Cull mode
void CShaderAPIGL::CullMode( MaterialCullMode_t cullMode )
{
	GL46_GetState().cullMode = cullMode;
}

void CShaderAPIGL::ForceDepthFuncEquals( bool bEnable )
{
	GL46_GetState().forceDepthEquals = bEnable;
}

// Forces Z buffering on or off
void CShaderAPIGL::OverrideDepthEnable( bool bEnable, bool bDepthEnable )
{
	GL46_GetState().overrideDepth = bEnable;
	GL46_GetState().overriddenDepthWrite = bDepthEnable;
}

void CShaderAPIGL::OverrideAlphaWriteEnable( bool bOverrideEnable, bool bAlphaWriteEnable )
{
	GL46_GetState().overrideAlphaWrite = bOverrideEnable;
	GL46_GetState().overriddenAlphaWrite = bAlphaWriteEnable;
}

void CShaderAPIGL::OverrideColorWriteEnable( bool bOverrideEnable, bool bColorWriteEnable )
{
	GL46_GetState().overrideColorWrite = bOverrideEnable;
	GL46_GetState().overriddenColorWrite = bColorWriteEnable;
}

//legacy fast clipping linkage
void CShaderAPIGL::SetHeightClipZ( float z )
{
}

void CShaderAPIGL::SetHeightClipMode( enum MaterialHeightClipMode_t heightClipMode )
{
}

// Sets the lights
void CShaderAPIGL::SetLight( int lightNum, const LightDesc_t& desc )
{
	if ( lightNum < 0 || lightNum >= 4 )
	{
		Warning( "[shaderapigl] invalid local light slot %d\n", lightNum );
		return;
	}
	GL46State &state = GL46_GetState();
	state.lights[lightNum] = desc;
	if ( desc.m_Type != MATERIAL_LIGHT_DISABLE ) state.lights[lightNum].RecalculateDerivedValues();
	state.lightCount = 0;
	for ( int i = 0; i < 4; ++i )
		if ( state.lights[i].m_Type != MATERIAL_LIGHT_DISABLE ) state.lightCount = i + 1;
}

// Sets lighting origin for the current model
void CShaderAPIGL::SetLightingOrigin( Vector vLightingOrigin )
{
}

// The fixed-function ambient light of DX9 (D3DRS_AMBIENT).  It is *not* the
// ambient cube that lights a vertex-lit model: the DX9 backend keeps the two
// apart, and StudioSetupLighting clears this one immediately after
// SetAmbientLightColors has filled the cube ("hardware lighting" only needs the
// cube).  Writing the cube here as well threw that light away, so every model
// that took that path - static props in particular - shaded from a black cube.
void CShaderAPIGL::SetAmbientLight( float r, float g, float b )
{
	GL46State &state = GL46_GetState();
	state.ambientLight[0] = r;
	state.ambientLight[1] = g;
	state.ambientLight[2] = b;
}

void CShaderAPIGL::SetAmbientLightCube( Vector4D cube[6] )
{
	if ( cube ) memcpy( GL46_GetState().ambientCube, cube, sizeof(GL46_GetState().ambientCube) );
}

int CShaderAPIGL::GetMaxLights( void ) const
{
	return 4;
}

const LightDesc_t& CShaderAPIGL::GetLight( int lightNum ) const
{
	if ( lightNum >= 0 && lightNum < 4 ) return GL46_GetState().lights[lightNum];
	Warning( "[shaderapigl] invalid queried local light slot %d\n", lightNum );
	static LightDesc_t disabled;
	return disabled;
}

// Render state for the ambient light cube (vertex shaders)
void CShaderAPIGL::SetVertexShaderStateAmbientLightCube()
{
}

void CShaderAPIGL::SetSkinningMatrices()
{
}

// Lightmap texture binding
void CShaderAPIGL::BindLightmap( TextureStage_t stage )
{
	BindStandardTexture( (Sampler_t)stage, TEXTURE_LIGHTMAP );
}

void CShaderAPIGL::BindBumpLightmap( TextureStage_t stage )
{
	BindStandardTexture( (Sampler_t)stage, TEXTURE_LIGHTMAP_BUMPED );
}

void CShaderAPIGL::BindFullbrightLightmap( TextureStage_t stage )
{
	BindStandardTexture( (Sampler_t)stage, TEXTURE_LIGHTMAP_FULLBRIGHT );
}

void CShaderAPIGL::BindWhite( TextureStage_t stage )
{
	BindStandardTexture( (Sampler_t)stage, TEXTURE_WHITE );
}

void CShaderAPIGL::BindBlack( TextureStage_t stage )
{
	BindStandardTexture( (Sampler_t)stage, TEXTURE_BLACK );
}

void CShaderAPIGL::BindGrey( TextureStage_t stage )
{
	BindStandardTexture( (Sampler_t)stage, TEXTURE_GREY );
}

// Gets the lightmap dimensions
void CShaderAPIGL::GetLightmapDimensions( int *w, int *h )
{
	g_pShaderUtil->GetLightmapDimensions( w, h );
}

// Special system flat normal map binding.
void CShaderAPIGL::BindFlatNormalMap( TextureStage_t stage )
{
	BindStandardTexture( (Sampler_t)stage, TEXTURE_NORMALMAP_FLAT );
}

void CShaderAPIGL::BindNormalizationCubeMap( TextureStage_t stage )
{
	BindStandardTexture( (Sampler_t)stage, TEXTURE_NORMALIZATION_CUBEMAP );
}

void CShaderAPIGL::BindSignedNormalizationCubeMap( TextureStage_t stage )
{
	BindStandardTexture( (Sampler_t)stage, TEXTURE_NORMALIZATION_CUBEMAP_SIGNED );
}

void CShaderAPIGL::BindFBTexture( TextureStage_t stage, int textureIndex )
{
	BindStandardTexture( (Sampler_t)stage, textureIndex == 1 ? TEXTURE_FRAME_BUFFER_FULL_TEXTURE_1 : TEXTURE_FRAME_BUFFER_FULL_TEXTURE_0 );
}

// Flushes any primitives that are buffered
void CShaderAPIGL::FlushBufferedPrimitives()
{
}

// Gets the dynamic mesh; note that you've got to render the mesh
// before calling this function a second time. Clients should *not*
// call DestroyStaticMesh on the mesh returned by this call.
IMesh* CShaderAPIGL::GetDynamicMesh( IMaterial* pMaterial, int nHWSkinBoneCount, bool buffered, IMesh* pVertexOverride, IMesh* pIndexOverride )
{
	m_Mesh.Configure( pMaterial ? pMaterial->GetVertexFormat() : VERTEX_POSITION, pMaterial, pVertexOverride, pIndexOverride );
	return &m_Mesh;
}

IMesh* CShaderAPIGL::GetDynamicMeshEx( IMaterial* pMaterial, VertexFormat_t fmt, int nHWSkinBoneCount, bool buffered, IMesh* pVertexOverride, IMesh* pIndexOverride )
{
	m_Mesh.Configure( fmt ? fmt : (pMaterial ? pMaterial->GetVertexFormat() : VERTEX_POSITION), pMaterial, pVertexOverride, pIndexOverride );
	return &m_Mesh;
}

IMesh* CShaderAPIGL::GetFlexMesh()
{
	// Flex deltas use a separate allocation so locking them cannot overwrite the draw mesh.
	static CGLMesh flexMesh( true );
	flexMesh.SetFormat( VERTEX_POSITION | VERTEX_WRINKLE | VERTEX_NORMAL );
	return &flexMesh;
}

// Begins a rendering pass that uses a state snapshot
void CShaderAPIGL::BeginPass( StateSnapshot_t snapshot  )
{
	UseSnapshot( snapshot );
	GL46_GetState().passActive = GL46_GetState().Snapshot(snapshot) != NULL;
	GL46_GetState().UpdateMVP();
}

// Renders a single pass of a material
void CShaderAPIGL::RenderPass( int nPass, int nPassCount )
{
	GL46_GetState().pass = nPass;
	GL46_GetState().passCount = nPassCount;
	GL46_GetState().UpdateMVP();
}

// stuff related to matrix stacks
void CShaderAPIGL::MatrixMode( MaterialMatrixMode_t matrixMode )
{
	if ( (unsigned)matrixMode < NUM_MATRIX_MODES ) GL46_GetState().matrixMode = matrixMode;
}

void CShaderAPIGL::PushMatrix()
{
	GL46State &s = GL46_GetState();
	const VMatrix top = s.CurrentMatrix();
	s.matrices[s.matrixMode].AddToTail(top);
}

void CShaderAPIGL::PopMatrix()
{
	GL46State &s = GL46_GetState();
	if ( s.matrices[s.matrixMode].Count() > 1 ) s.matrices[s.matrixMode].RemoveMultipleFromTail(1);
	s.UpdateMVP();
}

void CShaderAPIGL::LoadMatrix( float *m )
{
	if ( !m ) return;
	VMatrix input;
	memcpy( input.Base(), m, sizeof(float)*16 );
	MatrixTranspose( input, GL46_GetState().CurrentMatrix() );
	GL46_GetState().UpdateMVP();
}

void CShaderAPIGL::MultMatrix( float *m )
{
	if ( !m ) return;
	VMatrix input, transposed, result;
	memcpy(input.Base(), m, sizeof(float)*16);
	MatrixTranspose(input, transposed);
	MatrixMultiply(transposed, GL46_GetState().CurrentMatrix(), result);
	GL46_GetState().CurrentMatrix() = result;
	GL46_GetState().UpdateMVP();
}

void CShaderAPIGL::MultMatrixLocal( float *m )
{
	if ( !m ) return;
	VMatrix input, transposed, result;
	memcpy(input.Base(), m, sizeof(float)*16);
	MatrixTranspose(input, transposed);
	MatrixMultiply(GL46_GetState().CurrentMatrix(), transposed, result);
	GL46_GetState().CurrentMatrix() = result;
	GL46_GetState().UpdateMVP();
}

void CShaderAPIGL::GetMatrix( MaterialMatrixMode_t matrixMode, float *dst )
{
	if ( !dst || (unsigned)matrixMode >= NUM_MATRIX_MODES ) return;
	VMatrix output;
	MatrixTranspose( GL46_GetState().matrices[matrixMode].Tail(), output );
	memcpy( dst, output.Base(), sizeof(float)*16 );
}

void CShaderAPIGL::LoadIdentity( void )
{
	GL46_GetState().CurrentMatrix().Identity();
	GL46_GetState().UpdateMVP();
}

void CShaderAPIGL::LoadCameraToWorld( void )
{
	VMatrix inverse;
	if ( !MatrixInverseGeneral(GL46_GetState().matrices[MATERIAL_VIEW].Tail(), inverse) ) inverse.Identity();
	inverse[0][3] = inverse[1][3] = inverse[2][3] = 0.0f;
	GL46_GetState().CurrentMatrix() = inverse;
	GL46_GetState().UpdateMVP();
}

void CShaderAPIGL::Ortho( double left, double top, double right, double bottom, double zNear, double zFar )
{
	if ( left == right || top == bottom || zNear == zFar ) return;
	VMatrix transform, result;
	MatrixBuildOrtho( transform, left, top, right, bottom, zNear, zFar );
	MatrixMultiply(GL46_GetState().CurrentMatrix(), transform, result);
	GL46_GetState().CurrentMatrix() = result;
	GL46_GetState().UpdateMVP();
}

void CShaderAPIGL::PerspectiveX( double fovx, double aspect, double zNear, double zFar )
{
	if ( aspect <= 0 || zNear <= 0 || zNear == zFar ) return;
	VMatrix transform, result;
	MatrixBuildPerspectiveX(transform, fovx, aspect, zNear, zFar);
	MatrixMultiply(GL46_GetState().CurrentMatrix(), transform, result);
	GL46_GetState().CurrentMatrix() = result;
	GL46_GetState().UpdateMVP();
}

void CShaderAPIGL::PerspectiveOffCenterX( double fovx, double aspect, double zNear, double zFar, double bottom, double top, double left, double right )
{
	if ( aspect <= 0 || zNear <= 0 || zNear == zFar || left == right || top == bottom ) return;
	const double width = 2.0 * zNear * tan(fovx * M_PI / 360.0);
	const double height = width / aspect;
	const double l = width * (left - 0.5), r = width * (right - 0.5);
	const double b = height * (bottom - 0.5), t = height * (top - 0.5);
	VMatrix transform, result;
	transform.Init(2*zNear/(r-l),0,(l+r)/(r-l),0,
		0,2*zNear/(t-b),(t+b)/(t-b),0,
		0,0,zFar/(zNear-zFar),zNear*zFar/(zNear-zFar),
		0,0,-1,0);
	MatrixMultiply(GL46_GetState().CurrentMatrix(), transform, result);
	GL46_GetState().CurrentMatrix() = result;
	GL46_GetState().UpdateMVP();
}

void CShaderAPIGL::PickMatrix( int x, int y, int width, int height )
{
	if ( width <= 0 || height <= 0 ) return;
	const ShaderViewport_t &v = GL46_GetState().viewport;
	Translate( (v.m_nWidth - 2.0f * (x-v.m_nTopLeftX)) / width,
		(v.m_nHeight - 2.0f * (y-v.m_nTopLeftY)) / height, 0.0f );
	Scale( (float)v.m_nWidth/width, (float)v.m_nHeight/height, 1.0f );
}

void CShaderAPIGL::Rotate( float angle, float x, float y, float z )
{
	Vector axis(x,y,z);
	if ( axis.NormalizeInPlace() == 0.0f ) return;
	VMatrix transform, result;
	MatrixBuildRotationAboutAxis(transform, axis, angle);
	MatrixMultiply(GL46_GetState().CurrentMatrix(), transform, result);
	GL46_GetState().CurrentMatrix() = result;
	GL46_GetState().UpdateMVP();
}

void CShaderAPIGL::Translate( float x, float y, float z )
{
	VMatrix transform, result;
	MatrixBuildTranslation(transform, x, y, z);
	MatrixMultiply(GL46_GetState().CurrentMatrix(), transform, result);
	GL46_GetState().CurrentMatrix() = result;
	GL46_GetState().UpdateMVP();
}

void CShaderAPIGL::Scale( float x, float y, float z )
{
	VMatrix transform, result;
	MatrixBuildScale(transform, x, y, z);
	MatrixMultiply(GL46_GetState().CurrentMatrix(), transform, result);
	GL46_GetState().CurrentMatrix() = result;
	GL46_GetState().UpdateMVP();
}

void CShaderAPIGL::ScaleXY( float x, float y )
{
	Scale(x, y, 1.0f);
}

// Fog methods...
// The view describes its fog here, and the draw path folds it into the
// constants of every draw whose material fades into it (GL46FogState_t).
void CShaderAPIGL::FogMode( MaterialFogMode_t fogMode )
{
	GL46_GetState().fog.m_Mode = fogMode;
}

void CShaderAPIGL::FogStart( float fStart )
{
	GL46_GetState().fog.m_flStart = fStart;
}

void CShaderAPIGL::FogEnd( float fEnd )
{
	GL46_GetState().fog.m_flEnd = fEnd;
}

void CShaderAPIGL::SetFogZ( float fogZ )
{
	GL46_GetState().fog.m_flFogZ = fogZ;
}

void CShaderAPIGL::FogMaxDensity( float flMaxDensity )
{
	GL46_GetState().fog.m_flMaxDensity = clamp( flMaxDensity, 0.0f, 1.0f );
}

void CShaderAPIGL::GetFogDistances( float *fStart, float *fEnd, float *fFogZ )
{
	const GL46FogState_t &fog = GL46_GetState().fog;
	if ( fStart )
		*fStart = fog.m_flStart;
	if ( fEnd )
		*fEnd = fog.m_flEnd;
	if ( fFogZ )
		*fFogZ = fog.m_flFogZ;
}

void CShaderAPIGL::SceneFogColor3ub( unsigned char r, unsigned char g, unsigned char b )
{
	GL46FogState_t &fog = GL46_GetState().fog;
	fog.m_Color[0] = r;
	fog.m_Color[1] = g;
	fog.m_Color[2] = b;
}

void CShaderAPIGL::SceneFogMode( MaterialFogMode_t fogMode )
{
	GL46_GetState().fog.m_Mode = fogMode;
}

void CShaderAPIGL::GetSceneFogColor( unsigned char *rgb )
{
	const GL46FogState_t &fog = GL46_GetState().fog;
	if ( rgb )
	{
		rgb[0] = fog.m_Color[0];
		rgb[1] = fog.m_Color[1];
		rgb[2] = fog.m_Color[2];
	}
}

MaterialFogMode_t CShaderAPIGL::GetSceneFogMode( )
{
	return GL46_GetState().fog.m_Mode;
}

int CShaderAPIGL::GetPixelFogCombo( )
{
	// As the DX9 shader API numbers them: the PIXELFOGTYPE combos are the fog
	// modes counted down by one, and no fog is combo zero.
	return GetSceneFogMode() != MATERIAL_FOG_NONE ? (int)GetSceneFogMode() - 1 : 0;
}

// The view sets the fog colour through SceneFogColor3ub; these exist for code
// that talks to the shader API directly.
void CShaderAPIGL::FogColor3f( float r, float g, float b )
{
	FogColor3ub( clamp( (int)( r * 255.0f ), 0, 255 ), clamp( (int)( g * 255.0f ), 0, 255 ),
				 clamp( (int)( b * 255.0f ), 0, 255 ) );
}

void CShaderAPIGL::FogColor3fv( float const* rgb )
{
	FogColor3f( rgb[0], rgb[1], rgb[2] );
}

void CShaderAPIGL::FogColor3ub( unsigned char r, unsigned char g, unsigned char b )
{
	SceneFogColor3ub( r, g, b );
}

void CShaderAPIGL::FogColor3ubv( unsigned char const* rgb )
{
	SceneFogColor3ub( rgb[0], rgb[1], rgb[2] );
}

void CShaderAPIGL::SetViewports( int nCount, const ShaderViewport_t* pViewports )
{
	if ( nCount <= 0 || !pViewports ) return;
	GL46State &s = GL46_GetState();
	s.viewport = pViewports[0];
	s.viewportValid = true;
}

int CShaderAPIGL::GetViewports( ShaderViewport_t* pViewports, int nMax ) const
{
	if ( pViewports && nMax > 0 ) pViewports[0] = GL46_GetState().viewport;
	return GL46_GetState().viewportValid ? 1 : 0;
}

// Sets the vertex and pixel shaders
void CShaderAPIGL::SetVertexShaderIndex( int vshIndex )
{
	GL46_GetState().pipeline.vertexShaderIndex = vshIndex;
}

void CShaderAPIGL::SetPixelShaderIndex( int pshIndex )
{
	GL46_GetState().pipeline.pixelShaderIndex = pshIndex;
}

// Sets the constant registers for vertex and pixel shaders
void CShaderAPIGL::SetVertexShaderConstant( int var, float const* pVec, int numConst, bool bForce )
{
}

void CShaderAPIGL::SetBooleanVertexShaderConstant( int var, BOOL const* pVec, int numConst, bool bForce )
{
}

void CShaderAPIGL::SetIntegerVertexShaderConstant( int var, int const* pVec, int numConst, bool bForce )
{
}

void CShaderAPIGL::SetPixelShaderConstant( int var, float const* pVec, int numConst, bool bForce )
{
}

void CShaderAPIGL::SetBooleanPixelShaderConstant( int var, BOOL const* pVec, int numBools, bool bForce )
{
}

void CShaderAPIGL::SetIntegerPixelShaderConstant( int var, int const* pVec, int numIntVecs, bool bForce )
{
}

void CShaderAPIGL::InvalidateDelayedShaderConstants( void )
{
}

float CShaderAPIGL::GammaToLinear_HardwareSpecific( float fGamma ) const
{
 return powf(fGamma,2.2f);
}

float CShaderAPIGL::LinearToGamma_HardwareSpecific( float fLinear ) const
{
 return powf(MAX(0.f,fLinear),1.f/2.2f);
}

void CShaderAPIGL::SetLinearToGammaConversionTextures( ShaderAPITextureHandle_t hSRGBWriteEnabledTexture, ShaderAPITextureHandle_t hIdentityTexture )
{
}


// Returns the nearest supported format
ImageFormat CShaderAPIGL::GetNearestSupportedFormat( ImageFormat fmt, bool bFilteringRequired /* = true */ ) const
{
	return fmt;
}

ImageFormat CShaderAPIGL::GetNearestRenderTargetFormat( ImageFormat fmt ) const
{
	return fmt;
}

// Sets the texture state
void CShaderAPIGL::BindTexture( Sampler_t stage, ShaderAPITextureHandle_t textureHandle )
{
	GL46_BindTexture( (int)stage, textureHandle );
}

void CShaderAPIGL::ClearColor3ub( unsigned char r, unsigned char g, unsigned char b )
{
 GL46_SetClearColor(r,g,b,255);
}

void CShaderAPIGL::ClearColor4ub( unsigned char r, unsigned char g, unsigned char b, unsigned char a )
{
 GL46_SetClearColor(r,g,b,a);
}

// Indicates we're going to be modifying this texture
// TexImage2D, TexSubImage2D, TexWrap, TexMinFilter, and TexMagFilter
// all use the texture specified by this function.
void CShaderAPIGL::ModifyTexture( ShaderAPITextureHandle_t textureHandle )
{
	GL46_ModifyTexture( textureHandle );
}

// Texture management methods
void CShaderAPIGL::TexImage2D( int level, int cubeFace, ImageFormat dstFormat, int zOffset, int width, int height, 
						 ImageFormat srcFormat, bool bSrcIsTiled, void *imageData )
{
	if ( !bSrcIsTiled ) GL46_TexImage( level, cubeFace, 0, 0, zOffset, width, height, srcFormat, 0, imageData );
}

void CShaderAPIGL::TexSubImage2D( int level, int cubeFace, int xOffset, int yOffset, int zOffset, int width, int height,
						 ImageFormat srcFormat, int srcStride, bool bSrcIsTiled, void *imageData )
{
	if ( !bSrcIsTiled ) GL46_TexImage( level, cubeFace, xOffset, yOffset, zOffset, width, height, srcFormat, srcStride, imageData );
}

void CShaderAPIGL::TexImageFromVTF( IVTFTexture *pVTF, int iVTFFrame )
{
	GL46_TexImageFromVTF( pVTF, iVTFFrame );
}

bool CShaderAPIGL::TexLock( int level, int cubeFaceID, int xOffset, int yOffset, 
								int width, int height, CPixelWriter& writer )
{
	return GL46_TexLock( level, cubeFaceID, xOffset, yOffset, width, height, writer );
}

void CShaderAPIGL::TexUnlock( )
{
	GL46_TexUnlock();
}


// These are bound to the texture, not the texture environment
void CShaderAPIGL::TexMinFilter( ShaderTexFilterMode_t texFilterMode )
{
	GL46_SetFilter( texFilterMode, true );
}

void CShaderAPIGL::TexMagFilter( ShaderTexFilterMode_t texFilterMode )
{
	GL46_SetFilter( texFilterMode, false );
}

void CShaderAPIGL::TexWrap( ShaderTexCoordComponent_t coord, ShaderTexWrapMode_t wrapMode )
{
	GL46_SetWrap( coord, wrapMode );
}

void CShaderAPIGL::TexSetPriority( int priority )
{
}

ShaderAPITextureHandle_t CShaderAPIGL::CreateTexture( 
	int width, 
	int height,
	int depth,
	ImageFormat dstImageFormat, 
	int numMipLevels, 
	int numCopies, 
	int flags, 
	const char *pDebugName,
	const char *pTextureGroupName )
{
	return GL46_CreateTexture( width, height, depth, dstImageFormat, numMipLevels, flags, pDebugName );
}

// Create a multi-frame texture (equivalent to calling "CreateTexture" multiple times, but more efficient)
void CShaderAPIGL::CreateTextures( 
							ShaderAPITextureHandle_t *pHandles,
							int count,
							int width, 
							int height,
							int depth,
							ImageFormat dstImageFormat, 
							int numMipLevels, 
							int numCopies, 
							int flags, 
							const char *pDebugName,
							const char *pTextureGroupName )
{
	if ( !pHandles ) return;
	for ( int k = 0; k < count; ++k )
		pHandles[k] = GL46_CreateTexture( width, height, depth, dstImageFormat, numMipLevels, flags, pDebugName );
}


ShaderAPITextureHandle_t CShaderAPIGL::CreateDepthTexture( ImageFormat renderFormat, int width, int height, const char *pDebugName, bool bTexture )
{
	return GL46_CreateTexture( width, height, 1, renderFormat, 1, TEXTURE_CREATE_DEPTHBUFFER | TEXTURE_CREATE_RENDERTARGET, pDebugName );
}

void CShaderAPIGL::DeleteTexture( ShaderAPITextureHandle_t textureHandle )
{
	GL46_DeleteTexture( textureHandle );
}

bool CShaderAPIGL::IsTexture( ShaderAPITextureHandle_t textureHandle )
{
	return GL46_IsTexture( textureHandle );
}

bool CShaderAPIGL::IsTextureResident( ShaderAPITextureHandle_t textureHandle )
{
	return GL46_IsTexture( textureHandle );
}

// stuff that isn't to be used from within a shader
void CShaderAPIGL::ClearBuffers( bool bClearColor, bool bClearDepth, bool bClearStencil, int renderTargetWidth, int renderTargetHeight )
{
 GL46_Clear(bClearColor,bClearDepth,bClearStencil);
}

void CShaderAPIGL::ClearBuffersObeyStencil( bool bClearColor, bool bClearDepth )
{
 GL46_Clear(bClearColor,bClearDepth,false);
}

void CShaderAPIGL::ClearBuffersObeyStencilEx( bool bClearColor, bool bClearAlpha, bool bClearDepth )
{
 GL46_Clear(bClearColor,bClearDepth,false);
}

void CShaderAPIGL::PerformFullScreenStencilOperation( void )
{
}

void CShaderAPIGL::SetScissorRect( const int nLeft, const int nTop, const int nRight, const int nBottom, const bool bEnableScissor )
{
	GL46State &state = GL46_GetState();
	state.scissorEnabled = bEnableScissor;
	state.scissorRect[0] = nLeft;
	state.scissorRect[1] = nTop;
	state.scissorRect[2] = nRight;
	state.scissorRect[3] = nBottom;
}

void CShaderAPIGL::ReadPixels( int x, int y, int width, int height, unsigned char *data, ImageFormat dstFormat )
{
	Rect_t rect; rect.x = x; rect.y = y; rect.width = width; rect.height = height;
	GL46_ReadPixels( &rect, NULL, data, dstFormat, 0 );
}

void CShaderAPIGL::ReadPixels( Rect_t *pSrcRect, Rect_t *pDstRect, unsigned char *data, ImageFormat dstFormat, int nDstStride )
{
	GL46_ReadPixels( pSrcRect, pDstRect, data, dstFormat, nDstStride );
}

void CShaderAPIGL::FlushHardware()
{
 if(glFlush)glFlush();
}

void CShaderAPIGL::ResetRenderState( bool bFullReset )
{
	GL46_GetState().ResetDynamic();
	GL46_GetState().fog.Reset();
	if ( bFullReset ) GL46_GetState().shadowPipeline = RenderPipelineKey();
}

// Set the number of bone weights
void CShaderAPIGL::SetNumBoneWeights( int numBones )
{
	GL46_GetState().numBoneWeights = clamp(numBones, 0, 4);
	if ( numBones == 0 ) GL46_GetState().numBones = 0;
}

void CShaderAPIGL::EnableHWMorphing( bool bEnable )
{
}

// Selection mode methods
int CShaderAPIGL::SelectionMode( bool selectionMode )
{
	return 0;
}

void CShaderAPIGL::SelectionBuffer( unsigned int* pBuffer, int size )
{
}

void CShaderAPIGL::ClearSelectionNames( )
{
}

void CShaderAPIGL::LoadSelectionName( int name )
{
}

void CShaderAPIGL::PushSelectionName( int name )
{
}

void CShaderAPIGL::PopSelectionName()
{
}


// Use this to get the mesh builder that allows us to modify vertex data
CMeshBuilder* CShaderAPIGL::GetVertexModifyBuilder()
{
	return 0;
}

// Board-independent calls, here to unify how shaders set state
// Implementations should chain back to IShaderUtil->BindTexture(), etc.

// Use this to begin and end the frame
void CShaderAPIGL::BeginFrame()
{
 if(s_hGLRC && !wglMakeCurrent(s_hGLDC,s_hGLRC))Error("[shaderapigl] Could not acquire GL context\n");
}

void CShaderAPIGL::EndFrame()
{
 if(glFlush)glFlush();
}

// returns the current time in seconds....
double CShaderAPIGL::CurrentTime() const
{
	return Sys_FloatTime();
}

// Get the current camera position in world space.
void CShaderAPIGL::GetWorldSpaceCameraPosition( float * pPos ) const
{
	if ( !pPos ) return;
	VMatrix inverse;
	if ( !MatrixInverseGeneral(GL46_GetState().matrices[MATERIAL_VIEW].Tail(), inverse) ) inverse.Identity();
	pPos[0] = inverse[0][3]; pPos[1] = inverse[1][3]; pPos[2] = inverse[2][3];
}

void CShaderAPIGL::ForceHardwareSync( void )
{
 if(GL46_GetDevice())GL46_GetDevice()->WaitIdle();
}

void CShaderAPIGL::SetClipPlane( int index, const float *pPlane )
{
}

void CShaderAPIGL::EnableClipPlane( int index, bool bEnable )
{
}

void CShaderAPIGL::SetFastClipPlane( const float *pPlane )
{
}

void CShaderAPIGL::EnableFastClip( bool bEnable )
{
}

int CShaderAPIGL::GetCurrentNumBones( void ) const
{
	return GL46_GetState().numBoneWeights;
}

bool CShaderAPIGL::IsHWMorphingEnabled( void ) const
{
	return false;
}

int CShaderAPIGL::GetCurrentLightCombo( void ) const
{
	return 0;
}

void CShaderAPIGL::GetDX9LightState( LightState_t *state ) const
{
	if ( !state ) return;
	const GL46State &lighting = GL46_GetState();
	state->m_nNumLights = 0;
	for ( int light = 0; light < 4; ++light )
		if ( lighting.lights[light].m_Type != MATERIAL_LIGHT_DISABLE ) ++state->m_nNumLights;
	state->m_bAmbientLight = false;
	for ( int face = 0; face < 6; ++face )
		if ( lighting.ambientCube[face].x != 0 || lighting.ambientCube[face].y != 0 || lighting.ambientCube[face].z != 0 )
			state->m_bAmbientLight = true;
	state->m_bStaticLightVertex = lighting.staticLightVertex;
	state->m_bStaticLightTexel = false;
}

MaterialFogMode_t CShaderAPIGL::GetCurrentFogType( void ) const
{
	return GL46_GetState().fog.m_Mode;
}

void CShaderAPIGL::RecordString( const char *pStr )
{
}

bool CShaderAPIGL::ReadPixelsFromFrontBuffer() const
{
	return false;
}

bool CShaderAPIGL::PreferDynamicTextures() const
{
	return false;
}

bool CShaderAPIGL::PreferReducedFillrate() const
{ 
	return false; 
}

bool CShaderAPIGL::HasProjectedBumpEnv() const
{
	return true;
}

int  CShaderAPIGL::GetCurrentDynamicVBSize( void )
{
	// Must match what a single streamed draw can carry: the material system
	// divides this by a vertex size to size dynamic-mesh batches.  Returning 0
	// made the queued render context compute a zero-particle batch and spin.
	return (int)GL46_GetDynamicVertexBufferSize();
}

void CShaderAPIGL::DestroyVertexBuffers( bool bExitingLevel )
{
}

void CShaderAPIGL::EvictManagedResources()
{
}

void CShaderAPIGL::SetTextureTransformDimension( TextureStage_t textureStage, int dimension, bool projected )
{
}

void CShaderAPIGL::SetBumpEnvMatrix( TextureStage_t textureStage, float m00, float m01, float m10, float m11 )
{
}

void CShaderAPIGL::SyncToken( const char *pToken )
{
}
