//========= Copyright Valve Corporation, All rights reserved. ============//

#include "renderbackend_worldgl.h"
#include "renderbackend_bridge.h"
#include "hl2sb_renderbackend_gl.h"
#include "tier1/interface.h"

#include <windows.h>

#include "renderbackend/glad/glad.h"

#include "gl_model_private.h"
#include "disp.h"
#include "host.h"
#include "render.h"
#include "view_shared.h"
#include "filesystem.h"
#include "staticpropmgr.h"
#include "engine/IStaticPropMgr.h"
#include "engine/ICollideable.h"

#include "tier0/platform.h"
#include "tier0/dbg.h"
#include "tier1/convar.h"
#include "tier1/utlvector.h"
#include "tier1/utlbuffer.h"
#include "tier1/strtools.h"
#include "tier1/keyvalues.h"
#include "mathlib/vmatrix.h"

#include "materialsystem/imaterialsystem.h"
#include "materialsystem/imaterial.h"
#include "materialsystem/imaterialvar.h"
#include "materialsystem/itexture.h"
#include "vtf/vtf.h"
#include "bitmap/imageformat.h"

// glad has no extension list, so the S3TC format enums are declared here (they
// are EXT, not core, even in 4.6, but every desktop driver exposes them).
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

// Provided by the engine.
extern IMaterialSystem *materials;


//-----------------------------------------------------------------------------
// ConVars
//-----------------------------------------------------------------------------
static ConVar mat_renderbackend_gl( "mat_renderbackend_gl", "0", 0,
	"Draw the world's real geometry with the OpenGL 4.6 backend and report the result (0/1)." );

static ConVar mat_renderbackend_gl_composite( "mat_renderbackend_gl_composite", "0", 0,
	"Blit the OpenGL world draw over the D3D9 back buffer (0/1).  Requires mat_renderbackend_gl 1." );


//-----------------------------------------------------------------------------
// Limits / state
//-----------------------------------------------------------------------------
enum
{
	RBWGL_TARGET_WIDTH		= 1920,		// offscreen target (matches the window aspect)
	RBWGL_TARGET_HEIGHT		= 1080,
	RBWGL_REPORT_INTERVAL	= 120,		// frames between reports
	RBWGL_MAX_TRIANGLES		= 4000000,
};

struct RBWorldVertex_t
{
	float m_Position[3];
	float m_Normal[3];
	float m_Color[3];		// average colour of the material's $basetexture
	float m_TexCoord[2];	// from mtexinfo_t (brush) or CDispRenderVert::m_vTexCoord
};

// One draw range: all indices sharing the same base texture.
struct RBWorldBatch_t
{
	GLuint	m_nTexture;			// 0 = untextured (falls back to the white 1x1)
	uint32	m_nFirstIndex;
	uint32	m_nIndexCount;
};

struct RBWorldGLContext_t
{
	HWND	m_hWnd;
	HDC		m_hDC;
	HGLRC	m_hRC;
	HMODULE	m_hOpenGL;
};

static RBWorldGLContext_t	s_Context;
static bool					s_bContextAttempted = false;
static bool					s_bReady = false;

static GLuint				s_nVAO;
static GLuint				s_nVBO;
static GLuint				s_nIBO;
static GLuint				s_nProgram;
static GLuint				s_nFBO;
static GLuint				s_nColorTex;
static GLint				s_nMVPLocation;
static uint32				s_nIndexCount;

static const void			*s_pExportedWorld = NULL;	// cache key: worldbrushdata_t
static uint32				s_nExportedSurfaces;
static uint32				s_nExportedDisplacements;
static uint32				s_nFrameCounter;
static double				s_flLastReport;

// Readback target, shared by the coverage report and the compositor.
static unsigned char		s_Pixels[(RBWGL_TARGET_WIDTH * RBWGL_TARGET_HEIGHT) * 4];

// Reused between exports so a map change does not re-grow from zero every time.
static CUtlVector< RBWorldVertex_t >	s_ExportVertices;
static CUtlVector< uint32 >				s_ExportIndices;
static CUtlVector< RBWorldBatch_t >		s_ExportBatches;

// ITexture -> GL texture, so a material's base map is decoded once.
struct RBTextureCacheEntry_t
{
	const ITexture	*m_pTexture;
	GLuint			m_nTexture;
};
static CUtlVector< RBTextureCacheEntry_t >	s_TextureCache;
static GLuint								s_nWhiteTexture;
static uint32								s_nUploadedTextures;
static uint32								s_nFailedTextures;

#define WGL_CONTEXT_MAJOR_VERSION_ARB		0x2091
#define WGL_CONTEXT_MINOR_VERSION_ARB		0x2092
#define WGL_CONTEXT_PROFILE_MASK_ARB		0x9126
#define WGL_CONTEXT_COMPATIBILITY_PROFILE_BIT_ARB	0x00000002

typedef HGLRC (WINAPI *PFN_wglCreateContextAttribsARB_t)( HDC, HGLRC, const int * );

// Link opengl32.lib and use the IMPORTED WGL entry points.  Graphics debuggers
// (RenderDoc et al.) hook the import table; resolving wglGetProcAddress through
// GetProcAddress() would hand out unhooked function pointers and every GL call
// made through them would be invisible to the capture tool.
#pragma comment( lib, "opengl32.lib" )


//-----------------------------------------------------------------------------
// Hidden window + context
//-----------------------------------------------------------------------------
static bool RB_WorldGL_CreateContext( void )
{
	memset( &s_Context, 0, sizeof( s_Context ) );

	WNDCLASSA wc;
	memset( &wc, 0, sizeof( wc ) );
	wc.style			= CS_OWNDC;
	wc.lpfnWndProc		= DefWindowProcA;
	wc.hInstance		= GetModuleHandleA( NULL );
	wc.lpszClassName	= "RenderBackendWorldGL";
	RegisterClassA( &wc );

	s_Context.m_hWnd = CreateWindowExA( 0, wc.lpszClassName, "renderbackend worldgl",
		WS_OVERLAPPEDWINDOW, 0, 0, RBWGL_TARGET_WIDTH, RBWGL_TARGET_HEIGHT,
		NULL, NULL, wc.hInstance, NULL );

	if ( !s_Context.m_hWnd )
		return false;

	s_Context.m_hDC = GetDC( s_Context.m_hWnd );

	PIXELFORMATDESCRIPTOR pfd;
	memset( &pfd, 0, sizeof( pfd ) );
	pfd.nSize		= sizeof( pfd );
	pfd.nVersion	= 1;
	pfd.dwFlags		= PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
	pfd.iPixelType	= PFD_TYPE_RGBA;
	pfd.cColorBits	= 32;
	pfd.cDepthBits	= 24;
	pfd.iLayerType	= PFD_MAIN_PLANE;

	const int nFormat = ChoosePixelFormat( s_Context.m_hDC, &pfd );
	if ( !nFormat || !SetPixelFormat( s_Context.m_hDC, nFormat, &pfd ) )
		return false;

	s_Context.m_hOpenGL = LoadLibraryA( "opengl32.dll" );
	if ( !s_Context.m_hOpenGL )
		return false;

	HGLRC hLegacy = wglCreateContext( s_Context.m_hDC );
	if ( !hLegacy )
		return false;

	wglMakeCurrent( s_Context.m_hDC, hLegacy );

	PFN_wglCreateContextAttribsARB_t pfnCreate = (PFN_wglCreateContextAttribsARB_t)
		wglGetProcAddress( "wglCreateContextAttribsARB" );

	if ( pfnCreate )
	{
		// Compatibility profile: D3DToGL emits GLSL 1.20-era spelling
		// (attribute/varying/gl_FragColor), which a core profile rejects.
		const int attribs[] =
		{
			WGL_CONTEXT_MAJOR_VERSION_ARB, 4,
			WGL_CONTEXT_MINOR_VERSION_ARB, 6,
			WGL_CONTEXT_PROFILE_MASK_ARB, WGL_CONTEXT_COMPATIBILITY_PROFILE_BIT_ARB,
			0
		};

		s_Context.m_hRC = pfnCreate( s_Context.m_hDC, NULL, attribs );
	}

	wglMakeCurrent( NULL, NULL );
	wglDeleteContext( hLegacy );

	if ( !s_Context.m_hRC )
		return false;

	return wglMakeCurrent( s_Context.m_hDC, s_Context.m_hRC ) ? true : false;
}


//-----------------------------------------------------------------------------
// Base texture upload.
//
// The public ITexture cannot hand out pixels, so the .vtf is read straight from
// the game filesystem and decoded with the vtf library.  Formats GL takes
// natively (BGR/RGB/BGRA/RGBA 8888 and DXT1/3/5) are uploaded as-is; anything
// else falls back to the material's average colour (texture 0).
//-----------------------------------------------------------------------------
static bool RB_WorldGL_LoadVTF( const char *pName, GLuint *pOutTexture )
{
	if ( !g_pFullFileSystem || !pName || !pName[0] )
		return false;

	char szPath[MAX_PATH];
	V_snprintf( szPath, sizeof( szPath ), "materials/%s.vtf", pName );

	CUtlBuffer buf( 0, 0, CUtlBuffer::READ_ONLY );
	if ( !g_pFullFileSystem->ReadFile( szPath, "GAME", buf ) )
	{
		if ( s_nFailedTextures < 8 )
		{
			Warning( "[renderbackend] worldgl: vtf not found: %s\n", szPath );
		}
		s_nFailedTextures++;
		return false;
	}

	IVTFTexture *pVTF = CreateVTFTexture();
	if ( !pVTF )
		return false;

	if ( !UnserializeVTFTextureFromFile( *pVTF, buf, buf.TellPut(), false, 0, 0 ) )
	{
		if ( s_nFailedTextures < 8 )
		{
			Warning( "[renderbackend] worldgl: vtf parse failed (%d bytes): %s\n", buf.TellPut(), szPath );
		}
		DestroyVTFTexture( pVTF );
		s_nFailedTextures++;
		return false;
	}

	const int nWidth	= pVTF->Width();
	const int nHeight	= pVTF->Height();
	const int nMipCount	= (int)pVTF->MipCount();
	const unsigned char *pData = pVTF->ImageData( 0, 0, 0 );
	const ImageFormat fmt = pVTF->Format();

	if ( !pData || nWidth <= 0 || nHeight <= 0 )
	{
		if ( s_nFailedTextures < 8 )
		{
			Warning( "[renderbackend] worldgl: vtf has no mip0 data (%dx%d fmt=%d): %s\n",
				nWidth, nHeight, (int)fmt, szPath );
		}
		DestroyVTFTexture( pVTF );
		s_nFailedTextures++;
		return false;
	}

	// Derive the upload format from the VTF format.  DXT is block-compressed
	// (4x4 blocks), the uncompressed variants are linear.
	GLenum nInternalFormat = 0;
	GLenum nPixFormat = 0;
	GLenum nPixType = 0;
	bool bCompressed = false;
	int nBlockBytes = 0;

	switch ( fmt )
	{
	case IMAGE_FORMAT_BGRA8888:
	case IMAGE_FORMAT_BGRX8888:
		nInternalFormat = GL_RGBA8; nPixFormat = GL_BGRA; nPixType = GL_UNSIGNED_BYTE; break;

	case IMAGE_FORMAT_RGBA8888:
		nInternalFormat = GL_RGBA8; nPixFormat = GL_RGBA; nPixType = GL_UNSIGNED_BYTE; break;

	case IMAGE_FORMAT_BGR888:
		nInternalFormat = GL_RGB8; nPixFormat = GL_BGR; nPixType = GL_UNSIGNED_BYTE; break;

	case IMAGE_FORMAT_RGB888:
		nInternalFormat = GL_RGB8; nPixFormat = GL_RGB; nPixType = GL_UNSIGNED_BYTE; break;

	case IMAGE_FORMAT_DXT1:
		nInternalFormat = GL_COMPRESSED_RGB_S3TC_DXT1_EXT; bCompressed = true; nBlockBytes = 8; break;

	case IMAGE_FORMAT_DXT3:
		nInternalFormat = GL_COMPRESSED_RGBA_S3TC_DXT3_EXT; bCompressed = true; nBlockBytes = 16; break;

	case IMAGE_FORMAT_DXT5:
		nInternalFormat = GL_COMPRESSED_RGBA_S3TC_DXT5_EXT; bCompressed = true; nBlockBytes = 16; break;

	default:
		break;
	}

	if ( !nInternalFormat )
	{
		if ( s_nFailedTextures < 8 )
		{
			Warning( "[renderbackend] worldgl: unsupported vtf format %d (%dx%d): %s\n",
				(int)fmt, nWidth, nHeight, szPath );
		}
		DestroyVTFTexture( pVTF );
		s_nFailedTextures++;
		return false;
	}

	GLuint nTexture = 0;
	glCreateTextures( GL_TEXTURE_2D, 1, &nTexture );
	if ( !nTexture )
	{
		DestroyVTFTexture( pVTF );
		return false;
	}

	// Allocate the full mip chain and upload every level the VTF provides.  A
	// partially defined chain makes the sampler read garbage (usually black).
	const GLsizei nLevels = (GLsizei)( ( nMipCount > 0 ) ? nMipCount : 1 );

	glTextureStorage2D( nTexture, nLevels, nInternalFormat, nWidth, nHeight );

	for ( GLsizei nLevel = 0; nLevel < nLevels; nLevel++ )
	{
		const int nLevelWidth	= ( nWidth  >> nLevel ) > 0 ? ( nWidth  >> nLevel ) : 1;
		const int nLevelHeight	= ( nHeight >> nLevel ) > 0 ? ( nHeight >> nLevel ) : 1;
		const unsigned char *pLevelData = pVTF->ImageData( 0, 0, nLevel );
		if ( !pLevelData )
			break;

		if ( bCompressed )
		{
			const int nLevelBlocksX = ( nLevelWidth  + 3 ) / 4;
			const int nLevelBlocksY = ( nLevelHeight + 3 ) / 4;
			const int nLevelBytes = nLevelBlocksX * nLevelBlocksY * nBlockBytes;

			glCompressedTextureSubImage2D( nTexture, (GLint)nLevel, 0, 0,
				nLevelWidth, nLevelHeight, nInternalFormat, nLevelBytes, pLevelData );
		}
		else
		{
			glTextureSubImage2D( nTexture, (GLint)nLevel, 0, 0,
				nLevelWidth, nLevelHeight, nPixFormat, nPixType, pLevelData );
		}
	}

	glTextureParameteri( nTexture, GL_TEXTURE_MIN_FILTER, ( nLevels > 1 ) ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR );
	glTextureParameteri( nTexture, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
	glTextureParameteri( nTexture, GL_TEXTURE_WRAP_S, GL_REPEAT );
	glTextureParameteri( nTexture, GL_TEXTURE_WRAP_T, GL_REPEAT );
	glTextureParameteri( nTexture, GL_TEXTURE_BASE_LEVEL, 0 );
	glTextureParameteri( nTexture, GL_TEXTURE_MAX_LEVEL, nLevels - 1 );

	DestroyVTFTexture( pVTF );

	*pOutTexture = nTexture;
	return true;
}

static GLuint RB_WorldGL_GetOrCreateTexture( ITexture *pTexture )
{
	if ( !pTexture )
		return 0;

	for ( int i = 0; i < s_TextureCache.Count(); i++ )
	{
		if ( s_TextureCache[i].m_pTexture == pTexture )
			return s_TextureCache[i].m_nTexture;
	}

	GLuint nTexture = 0;
	if ( RB_WorldGL_LoadVTF( pTexture->GetName(), &nTexture ) )
	{
		s_nUploadedTextures++;
	}

	RBTextureCacheEntry_t entry;
	entry.m_pTexture = pTexture;
	entry.m_nTexture = nTexture;
	s_TextureCache.AddToTail( entry );

	return nTexture;
}

// TesselateDisplacement() fills m_Verts (positions + normals) from the stored
// height data; it runs once per map load, which is exactly when this export runs.
//-----------------------------------------------------------------------------
static uint32 RB_WorldGL_ExportDisplacement( SurfaceHandle_t surfID, const float *pColor, GLuint nTexture )
{
	IDispInfo *pDispInfo = surfID->pDispInfo;
	if ( !pDispInfo )
		return 0;

	CDispInfo *pDisp = static_cast< CDispInfo * >( pDispInfo );

	pDisp->TesselateDisplacement();

	const int nVerts = pDisp->NumVerts();
	const int nSide = pDisp->GetPowerInfo()->GetSideLength();
	if ( nVerts < 4 || nSide < 2 || nSide * nSide > nVerts )
		return 0;

	const uint32 nBase = (uint32)s_ExportVertices.Count();
	const uint32 nFirstIndex = (uint32)s_ExportIndices.Count();

	for ( int i = 0; i < nVerts; i++ )
	{
		const CDispRenderVert *pVert = pDisp->GetVertex( i );

		RBWorldVertex_t vertex;
		vertex.m_Position[0] = pVert->m_vPos.x;
		vertex.m_Position[1] = pVert->m_vPos.y;
		vertex.m_Position[2] = pVert->m_vPos.z;

		// Displacements carry their own normal and texture coordinates.
		vertex.m_Normal[0] = pVert->m_vNormal.x;
		vertex.m_Normal[1] = pVert->m_vNormal.y;
		vertex.m_Normal[2] = pVert->m_vNormal.z;

		vertex.m_Color[0] = pColor[0];
		vertex.m_Color[1] = pColor[1];
		vertex.m_Color[2] = pColor[2];

		vertex.m_TexCoord[0] = pVert->m_vTexCoord.x;
		vertex.m_TexCoord[1] = pVert->m_vTexCoord.y;

		s_ExportVertices.AddToTail( vertex );
	}

	uint32 nTriangles = 0;
	for ( int y = 0; y + 1 < nSide; y++ )
	{
		for ( int x = 0; x + 1 < nSide; x++ )
		{
			if ( s_ExportIndices.Count() >= RBWGL_MAX_TRIANGLES * 3 )
				break;

			const uint32 i0 = nBase + (uint32)( y * nSide + x );
			const uint32 i1 = i0 + 1;
			const uint32 i2 = i0 + (uint32)nSide;
			const uint32 i3 = i2 + 1;

			s_ExportIndices.AddToTail( i0 );
			s_ExportIndices.AddToTail( i1 );
			s_ExportIndices.AddToTail( i2 );

			s_ExportIndices.AddToTail( i1 );
			s_ExportIndices.AddToTail( i3 );
			s_ExportIndices.AddToTail( i2 );

			nTriangles += 2;
		}
	}

	const uint32 nCount = (uint32)s_ExportIndices.Count() - nFirstIndex;
	if ( nCount > 0 )
	{
		RBWorldBatch_t batch;
		batch.m_nTexture		= nTexture;
		batch.m_nFirstIndex		= nFirstIndex;
		batch.m_nIndexCount		= nCount;
		s_ExportBatches.AddToTail( batch );
	}

	return nTriangles;
}


//-----------------------------------------------------------------------------
// Static props: bounding boxes as placeholders.
//
// IStaticPropMgrClient::GetAllStaticProps() is the only enumeration the engine
// exposes.  Real studio geometry would need studiorender's skinning path, so the
// world-space trigger bounds are emitted as a box: correct placement and size,
// not the model silhouette.
//-----------------------------------------------------------------------------
static uint32			s_nExportedStaticProps;

static void RB_WorldGL_ExportStaticProps( void )
{
	// staticpropmgr.cpp exports this through the engine's own factory
	// (EXPOSE_SINGLE_INTERFACE_GLOBALVAR), so no cross-module plumbing is needed.
	IStaticPropMgrClient *pMgr = (IStaticPropMgrClient *)Sys_GetFactoryThis()(
		INTERFACEVERSION_STATICPROPMGR_CLIENT, NULL );
	if ( !pMgr )
		return;

	CUtlVector< ICollideable * > props;
	pMgr->GetAllStaticProps( &props );

	static const uint32 s_nBoxIndices[36] =
	{
		0, 1, 2,  0, 2, 3,		// z-
		4, 6, 5,  4, 7, 6,		// z+
		0, 4, 5,  0, 5, 1,		// y-
		3, 2, 6,  3, 6, 7,		// y+
		0, 3, 7,  0, 7, 4,		// x-
		1, 5, 6,  1, 6, 2,		// x+
	};

	for ( int i = 0; i < props.Count(); i++ )
	{
		Vector mins, maxs;
		props[i]->WorldSpaceTriggerBounds( &mins, &maxs );

		RBWorldVertex_t corners[8];
		const float flPositions[8][3] =
		{
			{ mins.x, mins.y, mins.z }, { maxs.x, mins.y, mins.z },
			{ maxs.x, maxs.y, mins.z }, { mins.x, maxs.y, mins.z },
			{ mins.x, mins.y, maxs.z }, { maxs.x, mins.y, maxs.z },
			{ maxs.x, maxs.y, maxs.z }, { mins.x, maxs.y, maxs.z },
		};

		for ( int c = 0; c < 8; c++ )
		{
			memset( &corners[c], 0, sizeof( corners[c] ) );
			corners[c].m_Position[0] = flPositions[c][0];
			corners[c].m_Position[1] = flPositions[c][1];
			corners[c].m_Position[2] = flPositions[c][2];
			corners[c].m_Normal[2] = 1.0f;
			corners[c].m_Color[0] = 0.70f;
			corners[c].m_Color[1] = 0.68f;
			corners[c].m_Color[2] = 0.60f;
		}

		const uint32 nBase = (uint32)s_ExportVertices.Count();
		const uint32 nFirstIndex = (uint32)s_ExportIndices.Count();

		for ( int c = 0; c < 8; c++ )
		{
			s_ExportVertices.AddToTail( corners[c] );
		}

		for ( int t = 0; t < 36; t++ )
		{
			s_ExportIndices.AddToTail( nBase + s_nBoxIndices[t] );
		}

		RBWorldBatch_t batch;
		batch.m_nTexture		= 0;
		batch.m_nFirstIndex		= nFirstIndex;
		batch.m_nIndexCount		= 36;
		s_ExportBatches.AddToTail( batch );
	}

	s_nExportedStaticProps = (uint32)props.Count();
}


// glad's own gladLoadGL() patches in the GL 1.1 entry points itself; with a
// custom loader we must do that fallback here.  wglGetProcAddress is still used
// first so graphics debuggers see the calls they can hook.
static void *RB_GLGetProcAddress( const char *pName )
{
	PROC pProc = wglGetProcAddress( pName );
	if ( !pProc )
	{
		static HMODULE s_hOpenGL = NULL;
		if ( !s_hOpenGL )
			s_hOpenGL = GetModuleHandleA( "opengl32.dll" );
		if ( s_hOpenGL )
			pProc = GetProcAddress( s_hOpenGL, pName );
	}

	return (void *)pProc;
}


//-----------------------------------------------------------------------------
// World geometry export: straight out of worldbrushdata_t, one triangle list
// for the whole BSP.  Brush faces plus tessellated displacements; primitives and
// studio models are still skipped.
//-----------------------------------------------------------------------------
static uint32 RB_WorldGL_ExportGeometry( void )
{
	worldbrushdata_t *pWorld = host_state.worldbrush;
	if ( !pWorld || !pWorld->vertexes || !pWorld->vertindices || !pWorld->surfaces2 )
		return 0;

	s_ExportVertices.RemoveAll();
	s_ExportIndices.RemoveAll();
	s_ExportBatches.RemoveAll();
	s_nExportedDisplacements = 0;
	s_nExportedStaticProps = 0;

	if ( pWorld->numvertindices > 0 )
	{
		s_ExportVertices.EnsureCapacity( pWorld->numvertindices );
		s_ExportIndices.EnsureCapacity( pWorld->numvertindices );
	}

	for ( int i = 0; i < pWorld->numsurfaces; i++ )
	{
		SurfaceHandle_t surfID = &pWorld->surfaces2[i];

		// Material tint + base texture: the average colour of $basetexture keeps
		// even untextured surfaces readable, and the texture itself is decoded
		// from its .vtf the first time the material shows up.
		float flColor[3] = { 1.0f, 1.0f, 1.0f };
		GLuint nTexture = 0;
		int nTextureWidth = 1, nTextureHeight = 1;

		IMaterial *pMaterial = MSurf_TexInfo( surfID )->material;
		if ( pMaterial )
		{
			IMaterialVar *pVar = pMaterial->FindVar( "$basetexture", NULL, false );
			if ( pVar && pVar->IsTexture() )
			{
				ITexture *pBaseTexture = pVar->GetTextureValue();
				if ( pBaseTexture )
				{
					pBaseTexture->GetLowResColorSample( 0.5f, 0.5f, flColor );
					for ( int c = 0; c < 3; c++ )
					{
						flColor[c] = 0.25f + 0.75f * flColor[c];
					}

					nTexture = RB_WorldGL_GetOrCreateTexture( pBaseTexture );

					nTextureWidth	= pBaseTexture->GetMappingWidth();
					nTextureHeight	= pBaseTexture->GetMappingHeight();
					if ( nTextureWidth <= 0 )	nTextureWidth = 1;
					if ( nTextureHeight <= 0 )	nTextureHeight = 1;
				}
			}
		}

		// Sky faces are huge quads meant for the engine's skybox path; drawn here
		// they become an orange smear with radial UV stretch.  Skip them.
		if ( pMaterial )
		{
			const char *pMaterialName = pMaterial->GetName();
			if ( pMaterialName &&
				 ( V_stristr( pMaterialName, "toolsskybox" ) || V_stristr( pMaterialName, "skybox/" ) ) )
			{
				continue;
			}
		}

		// A displacement owns a tessellated grid; its base quad is not drawn.
		if ( surfID->pDispInfo )
		{
			RB_WorldGL_ExportDisplacement( surfID, flColor, nTexture );
			s_nExportedDisplacements++;
			continue;
		}

		const int nVerts = MSurf_VertCount( surfID );
		if ( nVerts < 3 )
			continue;

		const int nFirstVert = MSurf_FirstVertIndex( surfID );
		if ( nFirstVert < 0 || nFirstVert + nVerts > pWorld->numvertindices )
			continue;

		const Vector &normal = surfID->plane ? surfID->plane->normal : Vector( 0.0f, 0.0f, 1.0f );

		// Texture space -> UV: mtexinfo_t holds texels-per-world-unit vectors.
		const mtexinfo_t *pTexInfo = MSurf_TexInfo( surfID );
		const Vector4D sVec = pTexInfo->textureVecsTexelsPerWorldUnits[0];
		const Vector4D tVec = pTexInfo->textureVecsTexelsPerWorldUnits[1];

		const uint32 nBase = (uint32)s_ExportVertices.Count();
		const uint32 nFirstIndex = (uint32)s_ExportIndices.Count();

		for ( int v = 0; v < nVerts; v++ )
		{
			const int nVertexIndex = pWorld->vertindices[nFirstVert + v];
			if ( nVertexIndex < 0 || nVertexIndex >= pWorld->numvertexes )
				continue;

			const Vector &position = pWorld->vertexes[nVertexIndex].position;

			RBWorldVertex_t vertex;
			vertex.m_Position[0] = position.x;
			vertex.m_Position[1] = position.y;
			vertex.m_Position[2] = position.z;
			vertex.m_Normal[0] = normal.x;
			vertex.m_Normal[1] = normal.y;
			vertex.m_Normal[2] = normal.z;
			vertex.m_Color[0] = flColor[0];
			vertex.m_Color[1] = flColor[1];
			vertex.m_Color[2] = flColor[2];

			const float flS = position.x * sVec.x + position.y * sVec.y + position.z * sVec.z + sVec.w;
			const float flT = position.x * tVec.x + position.y * tVec.y + position.z * tVec.z + tVec.w;
			vertex.m_TexCoord[0] = flS / (float)nTextureWidth;
			vertex.m_TexCoord[1] = flT / (float)nTextureHeight;

			s_ExportVertices.AddToTail( vertex );
		}

		// Fan-triangulate: correct for the convex faces the BSP compiler emits.
		const uint32 nVertsAdded = (uint32)s_ExportVertices.Count() - nBase;
		for ( uint32 v = 1; v + 1 < nVertsAdded; v++ )
		{
			if ( s_ExportIndices.Count() >= RBWGL_MAX_TRIANGLES * 3 )
				break;

			s_ExportIndices.AddToTail( nBase );
			s_ExportIndices.AddToTail( nBase + v );
			s_ExportIndices.AddToTail( nBase + v + 1 );
		}

		const uint32 nCount = (uint32)s_ExportIndices.Count() - nFirstIndex;
		if ( nCount > 0 )
		{
			RBWorldBatch_t batch;
			batch.m_nTexture		= nTexture;
			batch.m_nFirstIndex		= nFirstIndex;
			batch.m_nIndexCount		= nCount;
			s_ExportBatches.AddToTail( batch );
		}
	}

	// Static props are not part of worldbrushdata_t: they come from the engine's
	// static prop manager and are drawn as bounding boxes for now.
	RB_WorldGL_ExportStaticProps();

	s_nExportedSurfaces = (uint32)pWorld->numsurfaces;
	return (uint32)s_ExportIndices.Count();
}


//-----------------------------------------------------------------------------
// Shaders.  Deliberately minimal: a headlight-style directional term so the
// geometry is readable, no materials yet.
//-----------------------------------------------------------------------------
static const char *s_pWorldVertexShader =
	"#version 460 core\n"
	"layout(location = 0) in vec3 aPosition;\n"
	"layout(location = 1) in vec3 aNormal;\n"
	"layout(location = 2) in vec3 aColor;\n"
	"layout(location = 3) in vec2 aTexCoord;\n"
	"uniform mat4 uMVP;\n"
	"out vec3 vNormal;\n"
	"out vec3 vWorldPos;\n"
	"out vec3 vColor;\n"
	"out vec2 vTexCoord;\n"
	"void main()\n"
	"{\n"
	"    vNormal = aNormal;\n"
	"    vWorldPos = aPosition;\n"
	"    vColor = aColor;\n"
	"    vTexCoord = aTexCoord;\n"
	"    gl_Position = uMVP * vec4( aPosition, 1.0 );\n"
	"}\n";

static const char *s_pWorldPixelShader =
	"#version 460 core\n"
	"in vec3 vNormal;\n"
	"in vec3 vWorldPos;\n"
	"in vec3 vColor;\n"
	"in vec2 vTexCoord;\n"
	"uniform sampler2D uBase;\n"
	"out vec4 fragColor;\n"
	"void main()\n"
	"{\n"
	"    vec3 n = normalize( vNormal );\n"
	"    float d = max( dot( n, normalize( vec3( 0.35, 0.65, 0.45 ) ) ), 0.0 );\n"
	"    float band = 0.9 + 0.1 * fract( vWorldPos.z * 0.05 );\n"
	"    vec3 albedo = texture( uBase, vTexCoord ).rgb * vColor;\n"
	"    // Ambient keeps back faces readable; the directional term adds shape.\n"
	"    vec3 light = vec3( 0.55 ) + vec3( 0.55 ) * d;\n"
	"    fragColor = vec4( albedo * band * light, 1.0 );\n"
	"}\n";

static GLuint RB_WorldGL_CompileShader( GLenum stage, const char *pSource, const char *pLabel )
{
	GLuint nShader = glCreateShader( stage );
	glShaderSource( nShader, 1, &pSource, NULL );
	glCompileShader( nShader );

	GLint nStatus = 0;
	glGetShaderiv( nShader, GL_COMPILE_STATUS, &nStatus );
	if ( !nStatus )
	{
		char logBuffer[512] = { 0 };
		glGetShaderInfoLog( nShader, sizeof( logBuffer ) - 1, NULL, logBuffer );
		Warning( "[renderbackend] worldgl: %s failed to compile: %s\n", pLabel, logBuffer );
		glDeleteShader( nShader );
		return 0;
	}

	return nShader;
}


//-----------------------------------------------------------------------------
// GL objects
//-----------------------------------------------------------------------------
static bool RB_WorldGL_CreateResources( void )
{
	// Source's projection matrices put z in [0,1] (D3D convention).  GL's default
	// clip space is [-1,1], which would squeeze every fragment into the back half
	// of the depth range and cause visible z-fighting.  Clip control makes GL use
	// the same [0,1] convention, so the engine's matrices are correct as-is.
	glClipControl( GL_LOWER_LEFT, GL_ZERO_TO_ONE );

	GLuint nVS = RB_WorldGL_CompileShader( GL_VERTEX_SHADER, s_pWorldVertexShader, "world.vs" );
	GLuint nPS = RB_WorldGL_CompileShader( GL_FRAGMENT_SHADER, s_pWorldPixelShader, "world.ps" );
	if ( !nVS || !nPS )
	{
		if ( nVS )	glDeleteShader( nVS );
		if ( nPS )	glDeleteShader( nPS );
		return false;
	}

	s_nProgram = glCreateProgram();
	glAttachShader( s_nProgram, nVS );
	glAttachShader( s_nProgram, nPS );
	glLinkProgram( s_nProgram );
	glDeleteShader( nVS );
	glDeleteShader( nPS );

	GLint nLinked = 0;
	glGetProgramiv( s_nProgram, GL_LINK_STATUS, &nLinked );
	if ( !nLinked )
	{
		char logBuffer[512] = { 0 };
		glGetProgramInfoLog( s_nProgram, sizeof( logBuffer ) - 1, NULL, logBuffer );
		Warning( "[renderbackend] worldgl: program link failed: %s\n", logBuffer );
		return false;
	}

	s_nMVPLocation = glGetUniformLocation( s_nProgram, "uMVP" );

	glCreateVertexArrays( 1, &s_nVAO );
	glCreateBuffers( 1, &s_nVBO );
	glCreateBuffers( 1, &s_nIBO );

	glEnableVertexArrayAttrib( s_nVAO, 0 );
	glVertexArrayAttribFormat( s_nVAO, 0, 3, GL_FLOAT, GL_FALSE, 0 );
	glVertexArrayAttribBinding( s_nVAO, 0, 0 );

	glEnableVertexArrayAttrib( s_nVAO, 1 );
	glVertexArrayAttribFormat( s_nVAO, 1, 3, GL_FLOAT, GL_FALSE, 12 );
	glVertexArrayAttribBinding( s_nVAO, 1, 1 );

	glEnableVertexArrayAttrib( s_nVAO, 2 );
	glVertexArrayAttribFormat( s_nVAO, 2, 3, GL_FLOAT, GL_FALSE, 24 );
	glVertexArrayAttribBinding( s_nVAO, 2, 2 );

	glEnableVertexArrayAttrib( s_nVAO, 3 );
	glVertexArrayAttribFormat( s_nVAO, 3, 2, GL_FLOAT, GL_FALSE, 36 );
	glVertexArrayAttribBinding( s_nVAO, 3, 3 );

	glCreateTextures( GL_TEXTURE_2D, 1, &s_nColorTex );
	glTextureStorage2D( s_nColorTex, 1, GL_RGBA8, RBWGL_TARGET_WIDTH, RBWGL_TARGET_HEIGHT );
	glTextureParameteri( s_nColorTex, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
	glTextureParameteri( s_nColorTex, GL_TEXTURE_MAG_FILTER, GL_NEAREST );

	GLuint nDepthTex = 0;
	glCreateTextures( GL_TEXTURE_2D, 1, &nDepthTex );
	glTextureStorage2D( nDepthTex, 1, GL_DEPTH_COMPONENT24, RBWGL_TARGET_WIDTH, RBWGL_TARGET_HEIGHT );

	glGenFramebuffers( 1, &s_nFBO );
	glBindFramebuffer( GL_FRAMEBUFFER, s_nFBO );
	glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s_nColorTex, 0 );
	glFramebufferTexture2D( GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, nDepthTex, 0 );

	const GLenum nStatus = glCheckFramebufferStatus( GL_FRAMEBUFFER );
	glBindFramebuffer( GL_FRAMEBUFFER, 0 );

	// 1x1 white fallback for batches whose material had no usable texture.
	const unsigned char white[4] = { 255, 255, 255, 255 };
	glCreateTextures( GL_TEXTURE_2D, 1, &s_nWhiteTexture );
	glTextureStorage2D( s_nWhiteTexture, 1, GL_RGBA8, 1, 1 );
	glTextureSubImage2D( s_nWhiteTexture, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, white );
	glTextureParameteri( s_nWhiteTexture, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
	glTextureParameteri( s_nWhiteTexture, GL_TEXTURE_MAG_FILTER, GL_NEAREST );

	return nStatus == GL_FRAMEBUFFER_COMPLETE;
}

static void RB_WorldGL_UploadGeometry( void )
{
	if ( s_ExportVertices.Count() == 0 || s_ExportIndices.Count() == 0 )
	{
		s_nIndexCount = 0;
		return;
	}

	glNamedBufferData( s_nVBO, (GLsizeiptr)( s_ExportVertices.Count() * sizeof( RBWorldVertex_t ) ),
		s_ExportVertices.Base(), GL_STATIC_DRAW );
	glNamedBufferData( s_nIBO, (GLsizeiptr)( s_ExportIndices.Count() * sizeof( uint32 ) ),
		s_ExportIndices.Base(), GL_STATIC_DRAW );

	glVertexArrayVertexBuffer( s_nVAO, 0, s_nVBO, 0, sizeof( RBWorldVertex_t ) );
	glVertexArrayVertexBuffer( s_nVAO, 1, s_nVBO, 0, sizeof( RBWorldVertex_t ) );
	glVertexArrayVertexBuffer( s_nVAO, 2, s_nVBO, 0, sizeof( RBWorldVertex_t ) );
	glVertexArrayVertexBuffer( s_nVAO, 3, s_nVBO, 0, sizeof( RBWorldVertex_t ) );
	glVertexArrayElementBuffer( s_nVAO, s_nIBO );

	s_nIndexCount = (uint32)s_ExportIndices.Count();
}


//-----------------------------------------------------------------------------
// Draw + report
//-----------------------------------------------------------------------------
static void RB_WorldGL_Draw( const VMatrix &worldToProjection )
{
	// Source matrices are row-vector (v * M); GL wants column-vector (M * v),
	// which is the transpose of the same matrix.
	float mvp[16];
	for ( int r = 0; r < 4; r++ )
	{
		for ( int c = 0; c < 4; c++ )
		{
			mvp[c * 4 + r] = worldToProjection[r][c];
		}
	}

	glBindFramebuffer( GL_FRAMEBUFFER, s_nFBO );
	glViewport( 0, 0, RBWGL_TARGET_WIDTH, RBWGL_TARGET_HEIGHT );

	glDisable( GL_SCISSOR_TEST );
	glDisable( GL_BLEND );
	glDisable( GL_CULL_FACE );		// winding is not guaranteed for exported faces
	glEnable( GL_DEPTH_TEST );
	glDepthFunc( GL_LEQUAL );
	glDepthMask( GL_TRUE );

	glClearColor( 0.05f, 0.07f, 0.10f, 1.0f );
	glClear( GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT );

	glUseProgram( s_nProgram );
	glUniformMatrix4fv( s_nMVPLocation, 1, GL_FALSE, mvp );
	glBindVertexArray( s_nVAO );

	// One draw per texture batch: consecutive surfaces sharing a material share a
	// batch, so this is far fewer calls than one per surface.
	GLuint nBoundTexture = (GLuint)-1;
	for ( int i = 0; i < s_ExportBatches.Count(); i++ )
	{
		const RBWorldBatch_t &batch = s_ExportBatches[i];
		const GLuint nTexture = batch.m_nTexture ? batch.m_nTexture : s_nWhiteTexture;

		if ( nTexture != nBoundTexture )
		{
			glBindTextureUnit( 0, nTexture );
			nBoundTexture = nTexture;
		}

		glDrawElements( GL_TRIANGLES, (GLsizei)batch.m_nIndexCount, GL_UNSIGNED_INT,
			(const void *)(uintp)( batch.m_nFirstIndex * sizeof( uint32 ) ) );
	}

	glBindVertexArray( 0 );
}

static void RB_WorldGL_Readback( void )
{
	// Double-buffered PBO readback: the current frame is queued into one buffer
	// while the previous frame's pixels (already transferred) are mapped.  That
	// gives the GPU a full frame to finish the DMA instead of stalling here.
	static GLuint s_nReadbackPBO[2];
	static uint32 s_nReadbackCount = 0;

	if ( !s_nReadbackPBO[0] )
	{
		glGenBuffers( 2, s_nReadbackPBO );
		for ( int i = 0; i < 2; i++ )
		{
			glBindBuffer( GL_PIXEL_PACK_BUFFER, s_nReadbackPBO[i] );
			glBufferData( GL_PIXEL_PACK_BUFFER, (RBWGL_TARGET_WIDTH * RBWGL_TARGET_HEIGHT) * 4, NULL, GL_STREAM_READ );
			glBindBuffer( GL_PIXEL_PACK_BUFFER, 0 );
		}
	}

	// 1. Fetch the frame queued two reads ago (its transfer has had a full frame).
	if ( s_nReadbackCount >= 2 )
	{
		const int nPrev = (int)( ( s_nReadbackCount - 2 ) & 1 );

		glBindBuffer( GL_PIXEL_PACK_BUFFER, s_nReadbackPBO[nPrev] );
		void *pMapped = glMapBufferRange( GL_PIXEL_PACK_BUFFER, 0,
			(RBWGL_TARGET_WIDTH * RBWGL_TARGET_HEIGHT) * 4, GL_MAP_READ_BIT );

		if ( pMapped )
		{
			V_memcpy( s_Pixels, pMapped, (RBWGL_TARGET_WIDTH * RBWGL_TARGET_HEIGHT) * 4 );
			glUnmapBuffer( GL_PIXEL_PACK_BUFFER );
		}

		glBindBuffer( GL_PIXEL_PACK_BUFFER, 0 );
	}

	// 2. Queue this frame.
	const int nCurrent = (int)( s_nReadbackCount & 1 );

	glBindBuffer( GL_PIXEL_PACK_BUFFER, s_nReadbackPBO[nCurrent] );
	glBindFramebuffer( GL_READ_FRAMEBUFFER, s_nFBO );
	glReadPixels( 0, 0, RBWGL_TARGET_WIDTH, RBWGL_TARGET_HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, (void *)0 );
	glBindFramebuffer( GL_READ_FRAMEBUFFER, 0 );
	glBindBuffer( GL_PIXEL_PACK_BUFFER, 0 );

	s_nReadbackCount++;
}

static void RB_WorldGL_Report( void )
{
	// The clear colour is (13,18,26) in 8-bit; anything meaningfully brighter
	// than that is geometry that reached the rasteriser.
	uint32 nCovered = 0;
	double flLuma = 0.0;
	const uint32 nPixels = (RBWGL_TARGET_WIDTH * RBWGL_TARGET_HEIGHT);

	for ( uint32 i = 0; i < nPixels; i++ )
	{
		const unsigned char *p = &s_Pixels[i * 4];

		int dr = (int)p[0] - 13; if ( dr < 0 ) dr = -dr;
		int dg = (int)p[1] - 18; if ( dg < 0 ) dg = -dg;
		int db = (int)p[2] - 26; if ( db < 0 ) db = -db;

		if ( dr + dg + db > 12 )
		{
			nCovered++;
			flLuma += ( p[0] + p[1] + p[2] ) / 3.0;
		}
	}

	Msg( "[renderbackend] worldgl: %u triangles / %u surfaces -> coverage %.1f%%, mean luma %.1f\n",
		s_nIndexCount / 3, s_nExportedSurfaces,
		100.0 * nCovered / nPixels, nCovered ? ( flLuma / nCovered ) : 0.0 );
}


//-----------------------------------------------------------------------------
// Composition: hand the GL pixels to the material system so D3D9 puts them on
// screen.
//
// The public ITexture has no Lock(), but procedural textures can be
// regenerated: SetTextureRegenerator() + Download() runs RegenerateTextureBits()
// where the pixels are written into the VTF surface.  That is the supported
// upload path and needs no ABI changes.
//-----------------------------------------------------------------------------
class CRBWorldGLRegenerator : public ITextureRegenerator
{
public:
	virtual void RegenerateTextureBits( ITexture *pTexture, IVTFTexture *pVTFTexture, Rect_t *pRect )
	{
		(void)pTexture;
		(void)pRect;

		if ( !pVTFTexture )
			return;

		const int nWidth	= pVTFTexture->Width();
		const int nHeight	= pVTFTexture->Height();
		if ( nWidth != RBWGL_TARGET_WIDTH || nHeight != RBWGL_TARGET_HEIGHT )
			return;

		unsigned char *pDstBase = pVTFTexture->ImageData( 0, 0, 0 );
		const int nDstStride = pVTFTexture->RowSizeInBytes( 0 );
		if ( !pDstBase || nDstStride <= 0 )
			return;

		// glReadPixels is bottom-up and RGBA; VTF rows are top-down and BGRA.
		for ( int y = 0; y < nHeight; y++ )
		{
			const unsigned char *pSrc = &s_Pixels[( nHeight - 1 - y ) * nWidth * 4];
			unsigned char *pDst = pDstBase + y * nDstStride;

			for ( int x = 0; x < nWidth; x++ )
			{
				pDst[x * 4 + 0] = pSrc[x * 4 + 2];	// B
				pDst[x * 4 + 1] = pSrc[x * 4 + 1];	// G
				pDst[x * 4 + 2] = pSrc[x * 4 + 0];	// R
				pDst[x * 4 + 3] = 255;				// opaque
			}
		}
	}

	virtual void Release() {}
};

static ITexture					*s_pCompositeTexture = NULL;
static IMaterial				*s_pCompositeMaterial = NULL;
static CRBWorldGLRegenerator	s_CompositeRegenerator;
static bool						s_bCompositeAttempted = false;
static uint32					s_nCompositeFrames = 0;

static bool RB_WorldGL_CreateComposite( void )
{
	if ( s_bCompositeAttempted )
		return s_pCompositeMaterial != NULL;

	s_bCompositeAttempted = true;

	if ( !materials )
	{
		Warning( "[renderbackend] worldgl: no material system, cannot composite\n" );
		return false;
	}

	s_pCompositeTexture = materials->CreateProceduralTexture(
		"_rt_RenderBackendGL", TEXTURE_GROUP_OTHER,
		RBWGL_TARGET_WIDTH, RBWGL_TARGET_HEIGHT, IMAGE_FORMAT_BGRA8888,
		TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT | TEXTUREFLAGS_NOMIP | TEXTUREFLAGS_EIGHTBITALPHA );

	if ( !s_pCompositeTexture )
	{
		Warning( "[renderbackend] worldgl: could not create the composite texture\n" );
		return false;
	}

	s_pCompositeTexture->SetTextureRegenerator( &s_CompositeRegenerator );

	KeyValues *pVMT = new KeyValues( "UnlitGeneric" );
	pVMT->SetString( "$basetexture", "_rt_RenderBackendGL" );
	pVMT->SetInt( "$vertexcolor", 1 );
	pVMT->SetInt( "$nocull", 1 );
	pVMT->SetInt( "$ignorez", 1 );
	pVMT->SetInt( "$translucent", 0 );

	s_pCompositeMaterial = materials->CreateMaterial( "hl2sb_renderbackend_composite", pVMT );
	if ( !s_pCompositeMaterial )
	{
		Warning( "[renderbackend] worldgl: could not create the composite material\n" );
		return false;
	}

	Msg( "[renderbackend] worldgl: composition ready (%dx%d)\n", RBWGL_TARGET_WIDTH, RBWGL_TARGET_HEIGHT );
	return true;
}

static void RB_WorldGL_Composite( void )
{
	if ( !RB_WorldGL_CreateComposite() )
		return;

	// Re-runs the regenerator (pixels -> VTF surface) and re-uploads to D3D9.
	s_pCompositeTexture->Download();

	CMatRenderContextPtr pRenderContext( materials );

	int nViewportX = 0, nViewportY = 0;
	int nScreenWidth = 0, nScreenHeight = 0;
	pRenderContext->GetViewport( nViewportX, nViewportY, nScreenWidth, nScreenHeight );
	if ( nScreenWidth <= 0 || nScreenHeight <= 0 )
		return;

	pRenderContext->DrawScreenSpaceRectangle(
		s_pCompositeMaterial,
		0, 0, nScreenWidth, nScreenHeight,
		0.0f, 0.0f,
		(float)( RBWGL_TARGET_WIDTH - 1 ), (float)( RBWGL_TARGET_HEIGHT - 1 ),
		RBWGL_TARGET_WIDTH, RBWGL_TARGET_HEIGHT );

	if ( ( ++s_nCompositeFrames % 60 ) == 0 )
	{
		Msg( "[renderbackend] worldgl: composited %u frames at %dx%d\n",
			s_nCompositeFrames, nScreenWidth, nScreenHeight );
	}
}


//-----------------------------------------------------------------------------
// Public entry points
//-----------------------------------------------------------------------------
bool RB_WorldGL_Enabled( void )
{
#if defined( RENDERBACKEND_OPENGL46 )
	return false;
#else
	return mat_renderbackend_gl.GetInt() != 0;
#endif
}

void RB_WorldGL_RenderOnce( void )
{
	if ( !RB_WorldGL_Enabled() )
		return;

	// Lazy init: the first call creates the context, program and FBO.
	if ( !s_bContextAttempted )
	{
		s_bContextAttempted = true;

		if ( !RB_WorldGL_CreateContext() )
		{
			Warning( "[renderbackend] worldgl: could not create a 4.6 GL context\n" );
			return;
		}

		// The imported wglGetProcAddress goes through the same import table a
		// graphics debugger hooks; the loader falls back to opengl32's exports for
		// the GL 1.1 entry points that wglGetProcAddress does not return.
		if ( !gladLoadGLLoader( (GLADloadproc)RB_GLGetProcAddress ) || !GLAD_GL_VERSION_4_6 )
		{
			Warning( "[renderbackend] worldgl: gladLoadGLLoader() failed or GL < 4.6\n" );
			return;
		}

		if ( !RB_WorldGL_CreateResources() )
		{
			Warning( "[renderbackend] worldgl: GL resources could not be created\n" );
			return;
		}

		s_bReady = true;
		Msg( "[renderbackend] worldgl: %s | %s\n",
			(const char *)glGetString( GL_RENDERER ), (const char *)glGetString( GL_VERSION ) );
	}

	if ( !s_bReady )
		return;

	// Map change: re-export.  worldbrushdata_t is replaced wholesale, so the
	// pointer is a sufficient key.
	if ( s_pExportedWorld != (const void *)host_state.worldbrush )
	{
		const uint32 nIndices = RB_WorldGL_ExportGeometry();
		RB_WorldGL_UploadGeometry();
		s_pExportedWorld = (const void *)host_state.worldbrush;

		Msg( "[renderbackend] worldgl: exported %u vertices / %u indices from %u surfaces "
			 "(%u displacements, %u static props, %u batches, %u/%u textures uploaded/failed)\n",
			(uint32)s_ExportVertices.Count(), nIndices, s_nExportedSurfaces,
			s_nExportedDisplacements, s_nExportedStaticProps, (uint32)s_ExportBatches.Count(),
			s_nUploadedTextures, s_nFailedTextures );
	}

	if ( s_nIndexCount == 0 )
		return;

	// Composition needs fresh pixels every frame; without it the expensive
	// readback only runs on report frames.
	++s_nFrameCounter;

	const bool bComposite = ( mat_renderbackend_gl_composite.GetInt() != 0 );
	const bool bReport = ( ( s_nFrameCounter % RBWGL_REPORT_INTERVAL ) == 0 );

	if ( !bComposite && !bReport )
		return;

	extern void ComputeViewMatrix( VMatrix *pViewMatrix, const Vector &origin, const QAngle &angles );

	// ViewGetCurrent() is already popped by the time the frame ends, so the
	// recorder hands over the view captured in Push3DView.
	CViewSetup view;
	if ( !RB_Bridge_GetStoredView( view ) )
		return;

	static bool s_bReportedView = false;
	if ( !s_bReportedView )
	{
		s_bReportedView = true;
		Msg( "[renderbackend] worldgl: camera origin (%g %g %g) angles (%g %g %g) fov %g near %g far %g\n",
			view.origin.x, view.origin.y, view.origin.z,
			view.angles.x, view.angles.y, view.angles.z,
			view.fov, view.zNear, view.zFar );
	}

	VMatrix worldToView, viewToProjection, worldToProjection;
	ComputeViewMatrix( &worldToView, view.origin, view.angles );

	// The projection must match the OFFSCREEN TARGET's aspect, not the window's.
	// A square target with a wide (window-aspect) projection is exactly what made
	// the FOV look stretched.
	const float flAspect = (float)RBWGL_TARGET_WIDTH / (float)RBWGL_TARGET_HEIGHT;
	const float flNear = ( view.zNear > 1.0f ) ? view.zNear : 1.0f;
	MatrixBuildPerspectiveX( viewToProjection, view.fov, flAspect, flNear, view.zFar );

	MatrixMultiply( viewToProjection, worldToView, worldToProjection );

	RB_WorldGL_Draw( worldToProjection );
	RB_WorldGL_Readback();

	// Composition happens from the client (see IHL2SBRenderBackendGL) so the
	// image lands after the 3D scene but before the HUD.
	if ( bReport )
	{
		RB_WorldGL_Report();
	}
}

void RB_WorldGL_Shutdown( void )
{
	if ( s_Context.m_hRC )
	{
		// GL objects are only valid while the context is current.
		for ( int i = 0; i < s_TextureCache.Count(); i++ )
		{
			if ( s_TextureCache[i].m_nTexture )
				glDeleteTextures( 1, &s_TextureCache[i].m_nTexture );
		}
		s_TextureCache.Purge();

		if ( s_nWhiteTexture )
		{
			glDeleteTextures( 1, &s_nWhiteTexture );
			s_nWhiteTexture = 0;
		}

		wglMakeCurrent( NULL, NULL );
		wglDeleteContext( s_Context.m_hRC );
		s_Context.m_hRC = NULL;
	}

	if ( s_Context.m_hDC && s_Context.m_hWnd )
	{
		ReleaseDC( s_Context.m_hWnd, s_Context.m_hDC );
		s_Context.m_hDC = NULL;
	}

	if ( s_Context.m_hWnd )
	{
		DestroyWindow( s_Context.m_hWnd );
		s_Context.m_hWnd = NULL;
	}

	if ( s_Context.m_hOpenGL )
	{
		FreeLibrary( s_Context.m_hOpenGL );
		s_Context.m_hOpenGL = NULL;
	}

	s_bReady = false;
	s_bContextAttempted = false;
	s_pExportedWorld = NULL;
	s_nIndexCount = 0;
}


//-----------------------------------------------------------------------------
// Interface exposed to the client: it decides WHEN the image lands, the engine
// decides what the image is.
//-----------------------------------------------------------------------------
class CRenderBackendGL : public IHL2SBRenderBackendGL
{
public:
	virtual bool IsActive( void )
	{
		return RB_WorldGL_Enabled() && ( mat_renderbackend_gl_composite.GetInt() != 0 );
	}

	virtual bool CompositeWorld( void )
	{
		if ( !IsActive() || !s_bReady || s_nIndexCount == 0 )
			return false;

		RB_WorldGL_Composite();
		return true;
	}
};

static CRenderBackendGL s_RenderBackendGL;

EXPOSE_SINGLE_INTERFACE_GLOBALVAR( CRenderBackendGL, IHL2SBRenderBackendGL,
	HL2SB_RENDERBACKEND_GL_VERSION, s_RenderBackendGL );




