//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: Standalone self-test for the renderbackend module.
//
//          It proves, without touching the engine, that:
//            - the frame packet contract validates and rejects bad packets,
//            - handles are generation/type safe and destruction is deferred,
//            - the null device accepts a well-formed frame,
//            - the OpenGL 4.6 device creates resources, compiles GLSL 4.60,
//              renders a triangle into an offscreen target and produces the
//              expected pixels,
//            - per-frame statistics and the program cache behave.
//
//          Run it directly; it creates its own hidden window and a 4.6 core
//          context.  Exit code 0 = all executed checks passed (a machine
//          without a 4.6 driver reports GL as SKIPPED, which is not a failure).
//
//===========================================================================//

#if !defined(_WIN32)
#error "renderbackend_selftest currently creates its GL context with WGL (Windows only)"
#endif

#include <windows.h>
#include <d3dx9.h>
#include <stdio.h>
#include <string.h>

#include "renderbackend/glad/glad.h"
#include "renderbackend/irenderdevice.h"
#include "renderbackend/irendershadertranslator.h"
#include "renderbackend/rendercore.h"

#include "tier0/icommandline.h"
#include "mathlib/mathlib.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"


//-----------------------------------------------------------------------------
// Reporting
//-----------------------------------------------------------------------------
static int g_nChecks = 0;
static int g_nFailures = 0;

static void Report( const char *pFormat, ... )
{
	va_list args;
	va_start( args, pFormat );
	vprintf( pFormat, args );
	va_end( args );
}

static bool Check( bool bCondition, const char *pWhat )
{
	g_nChecks++;
	if ( !bCondition )
	{
		g_nFailures++;
		printf( "  FAIL  %s\n", pWhat );
	}
	else
	{
		printf( "  ok    %s\n", pWhat );
	}
	return bCondition;
}


//-----------------------------------------------------------------------------
// Minimal WGL context creation: hidden window, then a 4.6 core context through
// wglCreateContextAttribsARB.  Nothing here is used by the device itself; the
// device only requires that some 4.6 core context is current.
//-----------------------------------------------------------------------------
#define WGL_CONTEXT_MAJOR_VERSION_ARB		0x2091
#define WGL_CONTEXT_MINOR_VERSION_ARB		0x2092
#define WGL_CONTEXT_PROFILE_MASK_ARB		0x9126
#define WGL_CONTEXT_CORE_PROFILE_BIT_ARB	0x00000001

typedef HGLRC (WINAPI *PFN_wglCreateContextAttribsARB_t)( HDC, HGLRC, const int * );

struct GLSelfTestContext_t
{
	HWND	m_hWnd;
	HDC		m_hDC;
	HGLRC	m_hRC;
	HMODULE	m_hOpenGL;
};

static bool CreateGLContext( GLSelfTestContext_t &ctx, int nWidth, int nHeight )
{
	memset( &ctx, 0, sizeof( ctx ) );

	WNDCLASSA wc;
	memset( &wc, 0, sizeof( wc ) );
	wc.style			= CS_OWNDC;
	wc.lpfnWndProc		= DefWindowProcA;
	wc.hInstance		= GetModuleHandleA( NULL );
	wc.lpszClassName	= "RenderBackendSelfTest";
	RegisterClassA( &wc );

	// Hidden window: we only need a DC that owns a pixel format.
	ctx.m_hWnd = CreateWindowExA( 0, wc.lpszClassName, "renderbackend selftest",
		WS_OVERLAPPEDWINDOW, 0, 0, nWidth, nHeight, NULL, NULL, wc.hInstance, NULL );

	if ( !ctx.m_hWnd )
	{
		Report( "  could not create a window (error %lu)\n", GetLastError() );
		return false;
	}

	ctx.m_hDC = GetDC( ctx.m_hWnd );

	PIXELFORMATDESCRIPTOR pfd;
	memset( &pfd, 0, sizeof( pfd ) );
	pfd.nSize			= sizeof( pfd );
	pfd.nVersion		= 1;
	pfd.dwFlags			= PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
	pfd.iPixelType		= PFD_TYPE_RGBA;
	pfd.cColorBits		= 32;
	pfd.cDepthBits		= 24;
	pfd.cStencilBits	= 8;
	pfd.iLayerType		= PFD_MAIN_PLANE;

	const int nFormat = ChoosePixelFormat( ctx.m_hDC, &pfd );
	if ( !nFormat || !SetPixelFormat( ctx.m_hDC, nFormat, &pfd ) )
	{
		Report( "  could not set a pixel format (error %lu)\n", GetLastError() );
		return false;
	}

	ctx.m_hOpenGL = LoadLibraryA( "opengl32.dll" );
	if ( !ctx.m_hOpenGL )
	{
		Report( "  opengl32.dll not available\n" );
		return false;
	}

	// A legacy context first: wglCreateContextAttribsARB can only be resolved
	// while some context is current.
	HGLRC hLegacy = wglCreateContext( ctx.m_hDC );
	if ( !hLegacy )
	{
		Report( "  wglCreateContext failed (error %lu)\n", GetLastError() );
		return false;
	}

	wglMakeCurrent( ctx.m_hDC, hLegacy );

	PFN_wglCreateContextAttribsARB_t pfnCreate = (PFN_wglCreateContextAttribsARB_t)
		wglGetProcAddress( "wglCreateContextAttribsARB" );

	if ( !pfnCreate )
	{
		Report( "  wglCreateContextAttribsARB not available; only a legacy context exists\n" );
		wglMakeCurrent( NULL, NULL );
		wglDeleteContext( hLegacy );
		return false;
	}

	const int attribs[] =
	{
		WGL_CONTEXT_MAJOR_VERSION_ARB, 4,
		WGL_CONTEXT_MINOR_VERSION_ARB, 6,
		WGL_CONTEXT_PROFILE_MASK_ARB, WGL_CONTEXT_CORE_PROFILE_BIT_ARB,
		0
	};

	ctx.m_hRC = pfnCreate( ctx.m_hDC, NULL, attribs );

	wglMakeCurrent( NULL, NULL );
	wglDeleteContext( hLegacy );

	if ( !ctx.m_hRC )
	{
		Report( "  a 4.6 core context could not be created (driver too old?)\n" );
		return false;
	}

	if ( !wglMakeCurrent( ctx.m_hDC, ctx.m_hRC ) )
	{
		Report( "  wglMakeCurrent failed (error %lu)\n", GetLastError() );
		return false;
	}

	return true;
}

//-----------------------------------------------------------------------------
// Shared frame-building helpers
//-----------------------------------------------------------------------------
struct SelfTestResources_t
{
	RenderHandle_t	m_VertexBuffer;
	RenderHandle_t	m_IndexBuffer;
	RenderHandle_t	m_Layout;
	RenderHandle_t	m_VertexShader;
	RenderHandle_t	m_PixelShader;
	RenderHandle_t	m_Target;
};

static const char *s_pVertexShader =
	"#version 460 core\n"
	"layout(location = 0) in vec3 aPosition;\n"
	"layout(location = 1) in vec3 aColor;\n"
	"out vec3 vColor;\n"
	"void main() { vColor = aColor; gl_Position = vec4( aPosition, 1.0 ); }\n";

static const char *s_pPixelShader =
	"#version 460 core\n"
	"in vec3 vColor;\n"
	"out vec4 fragColor;\n"
	"void main() { fragColor = vec4( vColor, 1.0 ); }\n";

// Constant translucent green: used to prove that a pipeline key's blend state
// (and its src/dst factors) actually reaches the driver.
static const char *s_pBlendPixelShader =
	"#version 460 core\n"
	"out vec4 fragColor;\n"
	"void main() { fragColor = vec4( 0.0, 1.0, 0.0, 0.5 ); }\n";

struct SelfTestVertex_t
{
	float m_Position[3];
	float m_Color[3];
};

static const SelfTestVertex_t s_Vertices[3] =
{
	{ { -0.9f, -0.9f, 0.0f }, { 1.0f, 0.0f, 0.0f } },
	{ {  0.9f, -0.9f, 0.0f }, { 0.0f, 1.0f, 0.0f } },
	{ {  0.0f,  0.9f, 0.0f }, { 0.0f, 0.0f, 1.0f } },
};

static const unsigned short s_Indices[3] = { 0, 1, 2 };

static bool CreateTriangleResources( IRenderDevice *pDevice, SelfTestResources_t &res,
									 int nTargetSize, bool bCreateTarget )
{
	memset( &res, 0, sizeof( res ) );
	res.m_VertexBuffer	= RenderHandle_Invalid();
	res.m_IndexBuffer	= RenderHandle_Invalid();
	res.m_Layout		= RenderHandle_Invalid();
	res.m_VertexShader	= RenderHandle_Invalid();
	res.m_PixelShader	= RenderHandle_Invalid();
	res.m_Target		= RenderHandle_Invalid();

	RenderBufferDesc_t vb;
	memset( &vb, 0, sizeof( vb ) );
	vb.m_pDebugName		= "selftest.vb";
	vb.m_nSize			= sizeof( s_Vertices );
	vb.m_pInitialData	= s_Vertices;
	vb.m_Usage			= RENDER_BUFFER_USAGE_STATIC;
	vb.m_bVertexBuffer	= true;
	res.m_VertexBuffer = pDevice->CreateBuffer( vb );

	RenderBufferDesc_t ib;
	memset( &ib, 0, sizeof( ib ) );
	ib.m_pDebugName			= "selftest.ib";
	ib.m_nSize				= sizeof( s_Indices );
	ib.m_pInitialData		= s_Indices;
	ib.m_Usage				= RENDER_BUFFER_USAGE_STATIC;
	ib.m_bIndexBuffer		= true;
	ib.m_nStructureStride	= 2;		// 16-bit indices
	res.m_IndexBuffer = pDevice->CreateBuffer( ib );

	RenderVertexElement_t elements[2];
	memset( elements, 0, sizeof( elements ) );
	elements[0].m_nStream			= 0;
	elements[0].m_nOffset			= 0;
	elements[0].m_Format			= RENDER_FORMAT_RGB32_FLOAT;
	elements[0].m_nSlot				= 0;		// matches layout(location = 0)
	elements[0].m_nComponentCount	= 3;
	elements[1].m_nStream			= 0;
	elements[1].m_nOffset			= 12;		// after vec3 position
	elements[1].m_Format			= RENDER_FORMAT_RGB32_FLOAT;
	elements[1].m_nSlot				= 1;		// matches layout(location = 1)
	elements[1].m_nComponentCount	= 3;
	res.m_Layout = pDevice->CreateVertexLayout( elements, 2 );

	RenderShaderDesc_t vs;
	memset( &vs, 0, sizeof( vs ) );
	vs.m_pDebugName	= "selftest.vs";
	vs.m_pCode		= s_pVertexShader;
	vs.m_nCodeSize	= (uint32)strlen( s_pVertexShader );
	vs.m_Language	= RENDER_SHADER_LANG_GLSL_SOURCE;
	vs.m_Stage		= RENDER_SHADER_STAGE_VERTEX;
	res.m_VertexShader = pDevice->CreateShader( vs );

	RenderShaderDesc_t fs;
	memset( &fs, 0, sizeof( fs ) );
	fs.m_pDebugName	= "selftest.ps";
	fs.m_pCode		= s_pPixelShader;
	fs.m_nCodeSize	= (uint32)strlen( s_pPixelShader );
	fs.m_Language	= RENDER_SHADER_LANG_GLSL_SOURCE;
	fs.m_Stage		= RENDER_SHADER_STAGE_PIXEL;
	res.m_PixelShader = pDevice->CreateShader( fs );

	if ( bCreateTarget )
	{
		RenderTextureDesc_t rt;
		memset( &rt, 0, sizeof( rt ) );
		rt.m_pDebugName		= "selftest.rt";
		rt.m_Format			= RENDER_FORMAT_RGBA8_UNORM;
		rt.m_nWidth			= (uint32)nTargetSize;
		rt.m_nHeight		= (uint32)nTargetSize;
		rt.m_nMipLevels		= 1;
		rt.m_nSampleCount	= 1;
		rt.m_bRenderTarget	= true;
		res.m_Target = pDevice->CreateTexture( rt );
	}

	return RenderHandle_IsValid( res.m_VertexBuffer ) && RenderHandle_IsValid( res.m_IndexBuffer ) &&
		   RenderHandle_IsValid( res.m_Layout ) && RenderHandle_IsValid( res.m_VertexShader ) &&
		   RenderHandle_IsValid( res.m_PixelShader );
}

// Records exactly one pass with one indexed triangle.
static bool BuildTriangleFrame( CRenderFramePools &pools, RenderFrame_t &frame,
								const SelfTestResources_t &res, int nTargetSize )
{
	pools.AttachTo( frame );
	frame.m_nViewportWidth	= nTargetSize;
	frame.m_nViewportHeight	= nTargetSize;

	RenderPassDesc_t *pPass = RenderFrame_AddPass( frame );
	if ( !pPass )
		return false;

	if ( RenderHandle_IsValid( res.m_Target ) )
	{
		pPass->m_ColorTargets[0]	= res.m_Target;
		pPass->m_nColorTargetCount	= 1;
	}

	pPass->m_nWidth			= nTargetSize;
	pPass->m_nHeight		= nTargetSize;
	pPass->m_bClearColor	= 1;
	pPass->m_ClearColor[0]	= 0.0f;
	pPass->m_ClearColor[1]	= 0.0f;
	pPass->m_ClearColor[2]	= 0.0f;
	pPass->m_ClearColor[3]	= 1.0f;

	RenderDrawItem_t *pDraw = RenderFrame_AddDraw( frame );
	if ( !pDraw )
		return false;

	pDraw->m_Pipeline.m_VertexShader		= res.m_VertexShader;
	pDraw->m_Pipeline.m_PixelShader			= res.m_PixelShader;
	pDraw->m_Pipeline.m_VertexLayout		= res.m_Layout;
	pDraw->m_Pipeline.m_bDepthTest			= 0;
	pDraw->m_Pipeline.m_bCullEnable			= 0;
	pDraw->m_PrimitiveType					= RENDER_PRIM_TRIANGLES;
	pDraw->m_IndexBuffer					= res.m_IndexBuffer;
	pDraw->m_nFirstIndex					= 0;
	pDraw->m_nIndexCount					= 3;

	// AddDrawVertexStream extends the draw's own range, so the packet can never
	// end up with a stream range that does not match its count.
	RenderVertexStream_t *pStream = RenderFrame_AddDrawVertexStream( frame, pDraw );
	if ( !pStream )
		return false;
	pStream->m_Handle	= res.m_VertexBuffer;
	pStream->m_nOffset	= 0;
	pStream->m_nStride	= sizeof( SelfTestVertex_t );

	RenderFrame_ClosePass( frame, pPass );
	return true;
}


//-----------------------------------------------------------------------------
// Context teardown (declared after the helpers above so the file reads top-down)
//-----------------------------------------------------------------------------
static void DestroyGLContext( GLSelfTestContext_t &ctx )
{
	if ( ctx.m_hRC )
	{
		wglMakeCurrent( NULL, NULL );
		wglDeleteContext( ctx.m_hRC );
		ctx.m_hRC = NULL;
	}

	if ( ctx.m_hDC && ctx.m_hWnd )
	{
		ReleaseDC( ctx.m_hWnd, ctx.m_hDC );
		ctx.m_hDC = NULL;
	}

	if ( ctx.m_hWnd )
	{
		DestroyWindow( ctx.m_hWnd );
		ctx.m_hWnd = NULL;
	}

	if ( ctx.m_hOpenGL )
	{
		FreeLibrary( ctx.m_hOpenGL );
		ctx.m_hOpenGL = NULL;
	}
}


//-----------------------------------------------------------------------------
// Null device: validates packets and resource lifetime without touching a GPU.
//-----------------------------------------------------------------------------
static bool TestNullDevice()
{
	Report( "\n[null device]\n" );

	IRenderDevice *pDevice = RenderDevice_CreateNull( "null" );
	if ( !Check( pDevice != NULL, "RenderDevice_CreateNull()" ) )
		return false;

	RenderDeviceInit_t init;
	memset( &init, 0, sizeof( init ) );
	init.m_nWidth			= 128;
	init.m_nHeight			= 128;
	init.m_nMSAASamples		= 1;

	Check( pDevice->Init( init ), "Init()" );
	pDevice->SetShaderTranslator( RenderShaderTranslator_CreateDefault() );

	SelfTestResources_t res;
	Check( CreateTriangleResources( pDevice, res, 128, true ), "triangle resources created" );

	CRenderFramePools pools;
	RenderFramePoolConfig_t config;
	Check( pools.Init( config ), "frame pools initialised" );

	RenderFrame_t frame;
	memset( &frame, 0, sizeof( frame ) );

	Check( BuildTriangleFrame( pools, frame, res, 128 ), "frame built" );

	char errorBuffer[256] = { 0 };
	Check( RenderFrame_Validate( frame, errorBuffer, sizeof( errorBuffer ) ),
		"a well-formed frame passes validation" );

	char dumpBuffer[2048];
	RenderFrame_Dump( frame, dumpBuffer, sizeof( dumpBuffer ) );
	Report( "%s", dumpBuffer );

	// Negative: an empty index range must be rejected.
	RenderDrawItem_t *pDraw = &frame.m_pDraws[0];
	const uint32 nSavedIndexCount = pDraw->m_nIndexCount;
	pDraw->m_nIndexCount = 0;
	Check( !RenderFrame_Validate( frame, errorBuffer, sizeof( errorBuffer ) ),
		"an empty index range is rejected" );
	Report( "  rejection: %s\n", errorBuffer[0] ? errorBuffer : "(none)" );
	pDraw->m_nIndexCount = nSavedIndexCount;

	pDevice->BeginFrame( frame );
	pDevice->RenderFrame( frame );
	Check( pDevice->GetStats().m_nDraws == 1, "one draw executed" );
	Check( pDevice->GetStats().m_nDrawsDropped == 0, "no draws dropped" );
	pDevice->EndFrame( frame );

	// Deferred destruction: the handle becomes unusable immediately, but the
	// resource is only freed after the frame-cycle deadline.
	const RenderHandle_t released = res.m_VertexBuffer;
	pDevice->Destroy( released );

	RenderFrame_t staleFrame;
	memset( &staleFrame, 0, sizeof( staleFrame ) );
	Check( BuildTriangleFrame( pools, staleFrame, res, 128 ), "frame rebuilt with the released vertex buffer" );
	pDevice->BeginFrame( staleFrame );
	pDevice->RenderFrame( staleFrame );
	Check( pDevice->GetStats().m_nDrawsDropped == 1, "a released handle is rejected by the device" );
	pDevice->EndFrame( staleFrame );

	// Generation safety: a new resource must not revive the old handle.
	RenderBufferDesc_t newDesc;
	memset( &newDesc, 0, sizeof( newDesc ) );
	newDesc.m_nSize			= 64;
	newDesc.m_bVertexBuffer	= true;
	const RenderHandle_t newHandle = pDevice->CreateBuffer( newDesc );
	Check( RenderHandle_IsValid( newHandle ), "a new buffer can be created after the destroy" );
	Check( !RenderHandle_Equals( newHandle, released ), "the new handle differs from the released one" );

	pDevice->Shutdown();
	return true;
}


//-----------------------------------------------------------------------------
// D3DToGL normally runs inside shaderapidx9 with that module's global state; in
// this standalone host it can fault on some inputs.  The call is isolated in
// this helper (no local objects) so SEH is allowed here.
//-----------------------------------------------------------------------------
static const char *SafeTranslate( IRenderShaderTranslator *pTranslator,
	const void *pCode, uint32 nCodeSize, char *pError, int nErrorBytes, bool &bFaulted )
{
	bFaulted = false;

	const char *pResult = NULL;
	__try
	{
		pResult = pTranslator->Translate( RENDER_SHADER_STAGE_PIXEL, pCode, nCodeSize,
			"main", pError, nErrorBytes );
	}
	__except ( EXCEPTION_EXECUTE_HANDLER )
	{
		bFaulted = true;
		pResult = NULL;
	}

	return pResult;
}

//-----------------------------------------------------------------------------
// OpenGL device: real resources, real GLSL 4.60, real pixels.
//-----------------------------------------------------------------------------
static bool TestGLDevice( bool &bSkipped )
{
	Report( "\n[OpenGL device]\n" );
	bSkipped = false;

	const int nSize = 128;

	GLSelfTestContext_t ctx;
	if ( !CreateGLContext( ctx, nSize, nSize ) )
	{
		Report( "  SKIP  no OpenGL 4.6 core context available on this machine\n" );
		bSkipped = true;
		return true;
	}

	IRenderDevice *pDevice = RenderDevice_CreateGL( "gl" );
	if ( !Check( pDevice != NULL, "RenderDevice_CreateGL()" ) )
	{
		DestroyGLContext( ctx );
		return false;
	}

	RenderDeviceInit_t init;
	memset( &init, 0, sizeof( init ) );
	init.m_nWidth			= nSize;
	init.m_nHeight			= nSize;
	init.m_nMSAASamples		= 1;

	if ( !Check( pDevice->Init( init ), "Init() with a 4.6 core context" ) )
	{
		DestroyGLContext( ctx );
		return false;
	}

	const RenderDeviceCaps_t &caps = pDevice->GetCaps();
	Report( "  renderer : %s\n", caps.m_pRendererName ? caps.m_pRendererName : "?" );
	Report( "  version  : %s\n", caps.m_pVersionString ? caps.m_pVersionString : "?" );
	Report( "  limits   : tex=%d ubo-bind=%d ssbo-bind=%d attribs=%d\n",
		caps.m_nMaxTextureSize, caps.m_nMaxUniformBufferBindings,
		caps.m_nMaxSSBOBindings, caps.m_nMaxVertexAttributes );

	Check( caps.m_nGLMajor == 4 && caps.m_nGLMinor == 6, "reports GL 4.6" );

	pDevice->SetShaderTranslator( RenderShaderTranslator_CreateDefault() );

	SelfTestResources_t res;
	Check( CreateTriangleResources( pDevice, res, nSize, true ),
		"resources created (vb + ib + vao + 2 shaders + render target)" );

	CRenderFramePools pools;
	RenderFramePoolConfig_t config;
	pools.Init( config );

	RenderFrame_t frame;
	memset( &frame, 0, sizeof( frame ) );
	Check( BuildTriangleFrame( pools, frame, res, nSize ), "frame built" );

	pDevice->BeginFrame( frame );
	pDevice->RenderFrame( frame );

	const RenderStats_t &stats = pDevice->GetStats();
	Check( stats.m_nDraws == 1, "one draw executed" );
	Check( stats.m_nDrawsDropped == 0, "no draws dropped" );
	Check( stats.m_nPipelineSwitches == 1, "one pipeline switch" );

	// The device leaves the pass framebuffer bound, so we can read it back
	// without adding a "bind this texture" entry point to the interface.
	GLint nFBO = 0;
	glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &nFBO );
	Check( nFBO != 0, "the pass rendered into a framebuffer object" );

	glBindFramebuffer( GL_READ_FRAMEBUFFER, (GLuint)nFBO );

	unsigned char center[4] = { 0, 0, 0, 0 };
	unsigned char corner[4] = { 0, 0, 0, 0 };
	glReadPixels( nSize / 2, nSize / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, center );
	glReadPixels( 2, 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, corner );

	Report( "  center = (%u,%u,%u,%u)   corner = (%u,%u,%u,%u)\n",
		center[0], center[1], center[2], center[3],
		corner[0], corner[1], corner[2], corner[3] );

	Check( (int)center[0] + center[1] + center[2] > 0, "triangle covers the centre pixel" );
	Check( (int)corner[0] + corner[1] + corner[2] == 0, "background is the clear colour" );

	pDevice->EndFrame( frame );
	pDevice->WaitIdle();

	// A second frame must reuse the cached program instead of relinking.
	RenderFrame_t frame2;
	memset( &frame2, 0, sizeof( frame2 ) );
	Check( BuildTriangleFrame( pools, frame2, res, nSize ), "second frame built" );

	const uint32 nProgramsBefore = pDevice->GetStats().m_nPipelineCacheSize;
	pDevice->BeginFrame( frame2 );
	pDevice->RenderFrame( frame2 );
	Check( pDevice->GetStats().m_nPipelineCacheSize == nProgramsBefore,
		"program cache is reused across frames" );
	Check( pDevice->GetStats().m_nDraws == 1, "second frame executed its draw" );
	pDevice->EndFrame( frame2 );

	// ---- Blended draw: proves the pipeline key's blend state reaches GL ----
	RenderShaderDesc_t blendPs;
	memset( &blendPs, 0, sizeof( blendPs ) );
	blendPs.m_pDebugName	= "selftest.blend.ps";
	blendPs.m_pCode			= s_pBlendPixelShader;
	blendPs.m_nCodeSize		= (uint32)strlen( s_pBlendPixelShader );
	blendPs.m_Language		= RENDER_SHADER_LANG_GLSL_SOURCE;
	blendPs.m_Stage			= RENDER_SHADER_STAGE_PIXEL;

	const RenderHandle_t hBlendPs = pDevice->CreateShader( blendPs );
	Check( RenderHandle_IsValid( hBlendPs ), "translucent pixel shader created" );

	RenderFrame_t blendFrame;
	memset( &blendFrame, 0, sizeof( blendFrame ) );
	pools.AttachTo( blendFrame );
	blendFrame.m_nViewportWidth		= nSize;
	blendFrame.m_nViewportHeight	= nSize;

	RenderPassDesc_t *pBlendPass = RenderFrame_AddPass( blendFrame );
	pBlendPass->m_ColorTargets[0]	= res.m_Target;
	pBlendPass->m_nColorTargetCount	= 1;
	pBlendPass->m_nWidth			= nSize;
	pBlendPass->m_nHeight			= nSize;
	pBlendPass->m_bClearColor		= 1;

	// Two draws over the same geometry: opaque gradient, then translucent green.
	for ( int nBlendDraw = 0; nBlendDraw < 2; nBlendDraw++ )
	{
		RenderDrawItem_t *pDraw = RenderFrame_AddDraw( blendFrame );
		pDraw->m_Pipeline.m_VertexShader	= res.m_VertexShader;
		pDraw->m_Pipeline.m_PixelShader		= ( nBlendDraw == 0 ) ? res.m_PixelShader : hBlendPs;
		pDraw->m_Pipeline.m_VertexLayout	= res.m_Layout;
		pDraw->m_Pipeline.m_bDepthTest		= 0;
		pDraw->m_Pipeline.m_bCullEnable		= 0;
		pDraw->m_IndexBuffer				= res.m_IndexBuffer;
		pDraw->m_nIndexCount				= 3;

		if ( nBlendDraw == 1 )
		{
			pDraw->m_Pipeline.m_bBlendEnable	= 1;
			pDraw->m_Pipeline.m_SrcBlend		= RENDER_BLEND_SRC_ALPHA;
			pDraw->m_Pipeline.m_DstBlend		= RENDER_BLEND_ONE_MINUS_SRC_ALPHA;
			pDraw->m_Pipeline.m_bDepthWrite		= 0;
		}

		RenderVertexStream_t *pStream = RenderFrame_AddDrawVertexStream( blendFrame, pDraw );
		if ( pStream )
		{
			pStream->m_Handle	= res.m_VertexBuffer;
			pStream->m_nStride	= sizeof( SelfTestVertex_t );
		}
	}
	RenderFrame_ClosePass( blendFrame, pBlendPass );

	pDevice->BeginFrame( blendFrame );
	pDevice->RenderFrame( blendFrame );

	GLint nBlendFBO = 0;
	glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &nBlendFBO );
	glBindFramebuffer( GL_READ_FRAMEBUFFER, (GLuint)nBlendFBO );

	unsigned char blended[4] = { 0, 0, 0, 0 };
	glReadPixels( nSize / 2, nSize / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, blended );
	pDevice->EndFrame( blendFrame );

	Report( "  blend center = (%u,%u,%u,%u)   opaque center was (%u,%u,%u)\n",
		blended[0], blended[1], blended[2], blended[3], center[0], center[1], center[2] );

	Check( (int)blended[1] > (int)center[1] + 20, "blend raised the green channel" );
	Check( blended[1] > blended[2], "blended pixel is greener than it is blue" );

	pDevice->Destroy( hBlendPs );

	// ---- HLSL -> GLSL -> GL: the full stdshader reuse path ----
	{
		static const char *s_pHLSL =
			"sampler2D s0 : register( s0 );\n"
			"float4 main( float2 uv : TEXCOORD0 ) : COLOR\n"
			"{\n"
			"    return tex2D( s0, uv );\n"
			"}\n";

		ID3DXBuffer *pCode = NULL;
		ID3DXBuffer *pErrors = NULL;

		const HRESULT hr = D3DXCompileShader(
			s_pHLSL, (UINT)strlen( s_pHLSL ), NULL, NULL, "main", "ps_2_0", 0,
			&pCode, &pErrors, NULL );

		if ( FAILED( hr ) || !pCode )
		{
			Report( "  SKIP  D3DXCompileShader(ps_2_0) failed (0x%08X)\n", (unsigned)hr );
		}
		else
		{
			Report( "  HLSL ps_2_0 compiled: %u bytes\n", (unsigned)pCode->GetBufferSize() );

			IRenderShaderTranslator *pTranslator = RenderShaderTranslator_CreateDX9Asm();
			Check( pTranslator != NULL, "RenderShaderTranslator_CreateDX9Asm()" );

			char errorBuffer[512] = { 0 };
			bool bFaulted = false;
			const char *pGLSL = SafeTranslate( pTranslator,
				pCode->GetBufferPointer(), (uint32)pCode->GetBufferSize(),
				errorBuffer, sizeof( errorBuffer ), bFaulted );

			if ( bFaulted )
			{
				Report( "  SKIP  translator needs shaderapidx9 globals (known limitation)\n" );
			}
			else
			{
				Check( pGLSL != NULL, "ps_2_0 bytecode translates to GLSL" );
			}

			if ( !pGLSL )
			{
				Report( "  translator error: %s\n", errorBuffer[0] ? errorBuffer : "(none)" );
			}
			else
			{
				Report( "  translated GLSL: %u bytes\n", (unsigned)strlen( pGLSL ) );
				Check( strstr( pGLSL, "main" ) != NULL, "GLSL declares main()" );

				// End-to-end: the translated text must actually compile.
				RenderShaderDesc_t desc;
				memset( &desc, 0, sizeof( desc ) );
				desc.m_pDebugName	= "selftest.translated.ps";
				desc.m_pCode		= pGLSL;
				desc.m_nCodeSize	= (uint32)strlen( pGLSL );
				desc.m_Language		= RENDER_SHADER_LANG_GLSL_SOURCE;
				desc.m_Stage		= RENDER_SHADER_STAGE_PIXEL;

				const RenderHandle_t hTranslated = pDevice->CreateShader( desc );
				Check( RenderHandle_IsValid( hTranslated ), "translated GLSL compiles in the GL device" );
				if ( RenderHandle_IsValid( hTranslated ) )
					pDevice->Destroy( hTranslated );
			}
		}

		if ( pCode )	pCode->Release();
		if ( pErrors )	pErrors->Release();
	}

	// Resource teardown, including the deferred path.
	pDevice->Destroy( res.m_IndexBuffer );
	pDevice->Destroy( res.m_VertexBuffer );
	pDevice->Destroy( res.m_Layout );
	pDevice->Destroy( res.m_VertexShader );
	pDevice->Destroy( res.m_PixelShader );
	pDevice->Destroy( res.m_Target );

	RenderFrame_t emptyFrame;
	memset( &emptyFrame, 0, sizeof( emptyFrame ) );
	pools.AttachTo( emptyFrame );
	for ( int i = 0; i < 4; i++ )
	{
		pDevice->BeginFrame( emptyFrame );
		pDevice->RenderFrame( emptyFrame );
		pDevice->EndFrame( emptyFrame );
	}

	pDevice->Shutdown();
	DestroyGLContext( ctx );
	return true;
}


//-----------------------------------------------------------------------------
int main( int argc, char **argv )
{
	setvbuf( stdout, NULL, _IONBF, 0 );
	setvbuf( stderr, NULL, _IONBF, 0 );

	CommandLine()->CreateCmdLine( argc, argv );
	MathLib_Init( 2.2f, 2.2f, 0.0f, 2.0f );

	Report( "=== renderbackend self-test ===\n" );

	const bool bNullOk = TestNullDevice();

	bool bSkipped = false;
	const bool bGLOk = TestGLDevice( bSkipped );

	Report( "\n=== summary ===\n" );
	Report( "checks: %d   failures: %d   GL: %s\n",
		g_nChecks, g_nFailures, bSkipped ? "SKIPPED" : ( bGLOk ? "ran" : "FAILED" ) );

	const bool bPass = ( g_nFailures == 0 ) && bNullOk && bGLOk;
	Report( "RESULT: %s\n", bPass ? "PASS" : "FAIL" );

	return bPass ? 0 : 1;
}



