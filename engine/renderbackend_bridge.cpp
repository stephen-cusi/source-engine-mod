//========= Copyright Valve Corporation, All rights reserved. ============//

#include "renderbackend_bridge.h"

#include "renderbackend/irenderdevice.h"
#include "renderbackend/irendershadertranslator.h"
#include "renderbackend/rendercore.h"

#include "tier0/platform.h"
#include "tier0/dbg.h"
#include "tier1/convar.h"
#include "tier1/utlvector.h"
#include "tier1/strtools.h"

#include "materialsystem/imaterial.h"
#include "materialsystem/imaterialvar.h"
#include "materialsystem/itexture.h"

#include "view_shared.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"


//-----------------------------------------------------------------------------
// ConVars
//-----------------------------------------------------------------------------
static ConVar mat_renderbackend( "mat_renderbackend", "0", FCVAR_ARCHIVE,
	"Record each frame into the API-neutral render packet and submit it to the null device (0/1)." );

static ConVar mat_renderbackend_verbose( "mat_renderbackend_verbose", "0", 0,
	"Print the recorded packet once per second (requires mat_renderbackend 1)." );


//-----------------------------------------------------------------------------
// Recorder state
//-----------------------------------------------------------------------------
enum
{
	RB_MAX_NAMED_RESOURCES	= 512,
	RB_NAME_LENGTH			= 64,
	RB_DUMMY_BUFFER_BYTES	= 64 * 1024,
	RB_DUMMY_STRIDE			= 32,

	// Texture objects are shared across materials: a map's texture set is far
	// smaller than its material count.
	RB_MAX_TEXTURE_OBJECTS	= 256,
	RB_MAX_TEXTURES_PER_MATERIAL = 4,
};

struct RBNamedShaders_t
{
	char			m_szName[RB_NAME_LENGTH];
	RenderHandle_t	m_hVertexShader;
	RenderHandle_t	m_hPixelShader;
};

struct RBTextureEntry_t
{
	const ITexture	*m_pTexture;
	RenderHandle_t	m_hTexture;
};

// A material resolves once: shader pair plus its texture bindings.  Resolving
// per draw would run four string lookups plus texture creation tests thousands
// of times a second.
struct RBMaterialEntry_t
{
	IMaterial		*m_pMaterial;
	RenderHandle_t	m_hVertexShader;
	RenderHandle_t	m_hPixelShader;
	RenderHandle_t	m_Textures[RB_MAX_TEXTURES_PER_MATERIAL];
	uint32			m_nTextureCount;
};

static bool					s_bInitAttempted = false;
static bool					s_bDeviceReady = false;
static IRenderDevice		*s_pDevice = NULL;

static CRenderFramePools	s_Pools;
static RenderFrame_t		s_Frame;
static RenderPassDesc_t		*s_pPass = NULL;

static RenderHandle_t		s_hLayout;
static RenderHandle_t		s_hVertexBuffer;
static RenderHandle_t		s_hIndexBuffer;
static RenderHandle_t		s_hFallbackShader;

static CUtlVector<RBNamedShaders_t> s_NamedShaders;
static CUtlVector<RBTextureEntry_t>	s_Textures;
static CUtlVector<RBMaterialEntry_t> s_Materials;

static uint32				s_nWorldDraws = 0;
static uint32				s_nModelDraws = 0;
static uint32				s_nBlendedDraws = 0;
static uint32				s_nFrames = 0;
static uint32				s_nInvalidFrames = 0;
static uint64				s_nPacketFrame = 0;
static double				s_flLastReport = 0.0;
static bool					s_bWarnedCap = false;
static char					s_szLastError[256] = { 0 };


//-----------------------------------------------------------------------------
// Dummy shader text: the null device never compiles it, it only needs a valid
// blob so the packet describes a real draw.
//-----------------------------------------------------------------------------
static const char *s_pDummyVertexShader =
	"#version 460 core\n"
	"layout(location = 0) in vec3 aPosition;\n"
	"void main() { gl_Position = vec4( aPosition, 1.0 ); }\n";

static const char *s_pDummyPixelShader =
	"#version 460 core\n"
	"out vec4 fragColor;\n"
	"void main() { fragColor = vec4( 1.0 ); }\n";


static RenderHandle_t CreateDummyShader( const char *pName, RenderShaderStage_t stage )
{
	RenderShaderDesc_t desc;
	memset( &desc, 0, sizeof( desc ) );
	desc.m_pDebugName	= pName;
	desc.m_Stage		= stage;
	desc.m_Language		= RENDER_SHADER_LANG_GLSL_SOURCE;
	desc.m_pCode		= ( stage == RENDER_SHADER_STAGE_VERTEX ) ? s_pDummyVertexShader : s_pDummyPixelShader;
	desc.m_nCodeSize	= (uint32)V_strlen( (const char *)desc.m_pCode );

	return s_pDevice->CreateShader( desc );
}


static bool RB_EnsureDevice( void )
{
	if ( s_bInitAttempted )
		return s_bDeviceReady;

	s_bInitAttempted = true;

	s_pDevice = RenderDevice_CreateNull( "null" );
	if ( !s_pDevice )
	{
		Warning( "[renderbackend] bridge: the null device is unavailable\n" );
		return false;
	}

	RenderDeviceInit_t init;
	memset( &init, 0, sizeof( init ) );
	init.m_nWidth		= 1920;
	init.m_nHeight		= 1080;
	init.m_nMSAASamples	= 1;

	if ( !s_pDevice->Init( init ) )
	{
		Warning( "[renderbackend] bridge: null device Init() failed\n" );
		s_pDevice = NULL;
		return false;
	}

	s_pDevice->SetShaderTranslator( RenderShaderTranslator_CreateDefault() );

	RenderFramePoolConfig_t poolConfig;
	if ( !s_Pools.Init( poolConfig ) )
	{
		Warning( "[renderbackend] bridge: frame pools could not be allocated\n" );
		return false;
	}

	memset( &s_Frame, 0, sizeof( s_Frame ) );
	s_hLayout			= RenderHandle_Invalid();
	s_hVertexBuffer		= RenderHandle_Invalid();
	s_hIndexBuffer		= RenderHandle_Invalid();
	s_hFallbackShader	= RenderHandle_Invalid();

	// One dummy vertex/index buffer and one dummy layout serve every recorded
	// draw: the packet's structure is what we validate, not the data.
	RenderBufferDesc_t vb;
	memset( &vb, 0, sizeof( vb ) );
	vb.m_pDebugName		= "bridge.dummy.vb";
	vb.m_nSize			= RB_DUMMY_BUFFER_BYTES;
	vb.m_bVertexBuffer	= true;
	vb.m_Usage			= RENDER_BUFFER_USAGE_DYNAMIC;
	s_hVertexBuffer = s_pDevice->CreateBuffer( vb );

	RenderBufferDesc_t ib;
	memset( &ib, 0, sizeof( ib ) );
	ib.m_pDebugName			= "bridge.dummy.ib";
	ib.m_nSize				= RB_DUMMY_BUFFER_BYTES;
	ib.m_bIndexBuffer		= true;
	ib.m_nStructureStride	= 2;
	ib.m_Usage				= RENDER_BUFFER_USAGE_DYNAMIC;
	s_hIndexBuffer = s_pDevice->CreateBuffer( ib );

	RenderVertexElement_t element;
	memset( &element, 0, sizeof( element ) );
	element.m_nStream			= 0;
	element.m_nOffset			= 0;
	element.m_Format			= RENDER_FORMAT_RGB32_FLOAT;
	element.m_nSlot				= 0;
	element.m_nComponentCount	= 3;
	s_hLayout = s_pDevice->CreateVertexLayout( &element, 1 );

	RenderHandle_t hVS = CreateDummyShader( "bridge.dummy.vs", RENDER_SHADER_STAGE_VERTEX );
	RenderHandle_t hPS = CreateDummyShader( "bridge.dummy.ps", RENDER_SHADER_STAGE_PIXEL );

	s_hFallbackShader = RenderHandle_IsValid( hVS ) ? hVS : hPS;

	s_bDeviceReady = RenderHandle_IsValid( s_hLayout ) &&
					 RenderHandle_IsValid( s_hVertexBuffer ) &&
					 RenderHandle_IsValid( s_hIndexBuffer ) &&
					 RenderHandle_IsValid( s_hFallbackShader );

	if ( !s_bDeviceReady )
	{
		Warning( "[renderbackend] bridge: dummy resources could not be created\n" );
	}

	s_flLastReport = Plat_FloatTime();
	return s_bDeviceReady;
}


// Named shader per material/model so the packet distinguishes them.  The null
// device does not compile, so this costs a few hundred bytes per distinct name.
static bool RB_GetNamedShaders( const char *pName, RenderHandle_t &hVS, RenderHandle_t &hPS )
{
	char szName[RB_NAME_LENGTH];
	V_strncpy( szName, ( pName && pName[0] ) ? pName : "unnamed", sizeof( szName ) );

	for ( int i = 0; i < s_NamedShaders.Count(); i++ )
	{
		if ( !V_stricmp( s_NamedShaders[i].m_szName, szName ) )
		{
			hVS = s_NamedShaders[i].m_hVertexShader;
			hPS = s_NamedShaders[i].m_hPixelShader;
			return true;
		}
	}

	if ( s_NamedShaders.Count() >= RB_MAX_NAMED_RESOURCES )
	{
		if ( !s_bWarnedCap )
		{
			Warning( "[renderbackend] bridge: %d distinct names reached; later names share the fallback shader\n",
				(int)RB_MAX_NAMED_RESOURCES );
			s_bWarnedCap = true;
		}

		hVS = hPS = s_hFallbackShader;
		return true;
	}

	RBNamedShaders_t entry;
	V_strncpy( entry.m_szName, szName, sizeof( entry.m_szName ) );
	entry.m_hVertexShader	= CreateDummyShader( szName, RENDER_SHADER_STAGE_VERTEX );
	entry.m_hPixelShader	= CreateDummyShader( szName, RENDER_SHADER_STAGE_PIXEL );

	if ( !RenderHandle_IsValid( entry.m_hVertexShader ) && !RenderHandle_IsValid( entry.m_hPixelShader ) )
	{
		hVS = hPS = s_hFallbackShader;
		return true;
	}

	s_NamedShaders.AddToTail( entry );

	hVS = entry.m_hVertexShader;
	hPS = entry.m_hPixelShader;
	return true;
}


// One dummy texture object per engine texture: the packet records *which* maps a
// draw binds (and their dimensions), which is what the future GL path needs to
// know what to upload.  The null device does not allocate anything.
static RenderHandle_t RB_GetOrCreateTexture( const ITexture *pTexture )
{
	if ( !pTexture )
		return RenderHandle_Invalid();

	for ( int i = 0; i < s_Textures.Count(); i++ )
	{
		if ( s_Textures[i].m_pTexture == pTexture )
			return s_Textures[i].m_hTexture;
	}

	if ( s_Textures.Count() >= RB_MAX_TEXTURE_OBJECTS )
		return RenderHandle_Invalid();

	int nWidth	= pTexture->GetActualWidth();
	int nHeight	= pTexture->GetActualHeight();
	if ( nWidth <= 0 || nHeight <= 0 )
	{
		nWidth = nHeight = 16;
	}
	if ( nWidth > 4096 )	nWidth = 4096;
	if ( nHeight > 4096 )	nHeight = 4096;

	RenderTextureDesc_t desc;
	memset( &desc, 0, sizeof( desc ) );
	desc.m_pDebugName	= "bridge.dummy.tex";
	desc.m_Format		= RENDER_FORMAT_RGBA8_UNORM;
	desc.m_nWidth		= (uint32)nWidth;
	desc.m_nHeight		= (uint32)nHeight;
	desc.m_nMipLevels	= 1;
	desc.m_nSampleCount	= 1;
	desc.m_Usage		= RENDER_TEXTURE_USAGE_STATIC;

	const RenderHandle_t hTexture = s_pDevice->CreateTexture( desc );
	if ( !RenderHandle_IsValid( hTexture ) )
		return RenderHandle_Invalid();

	RBTextureEntry_t entry;
	entry.m_pTexture = pTexture;
	entry.m_hTexture = hTexture;
	s_Textures.AddToTail( entry );

	return hTexture;
}

// Resolves a material into (shader pair + texture bindings) exactly once.
// Returns the index in s_Materials, or -1 when the table is full.
static int RB_GetOrCreateMaterial( IMaterial *pMaterial )
{
	if ( !pMaterial )
		return -1;

	for ( int i = 0; i < s_Materials.Count(); i++ )
	{
		if ( s_Materials[i].m_pMaterial == pMaterial )
			return i;
	}

	if ( s_Materials.Count() >= RB_MAX_NAMED_RESOURCES )
		return -1;

	RBMaterialEntry_t entry;
	memset( &entry, 0, sizeof( entry ) );
	entry.m_pMaterial = pMaterial;

	RB_GetNamedShaders( pMaterial->GetName(), entry.m_hVertexShader, entry.m_hPixelShader );

	// The same four slots the stdshader families read; anything else is shading
	// detail the packet does not need in order to describe the draw.
	static const char *s_pTextureParameters[RB_MAX_TEXTURES_PER_MATERIAL] =
	{
		"$basetexture",
		"$bumpmap",
		"$detail",
		"$phongexponenttexture",
	};

	for ( int i = 0; i < RB_MAX_TEXTURES_PER_MATERIAL; i++ )
	{
		IMaterialVar *pVar = pMaterial->FindVar( s_pTextureParameters[i], NULL, false );
		if ( !pVar || !pVar->IsTexture() )
			continue;

		const RenderHandle_t hTexture = RB_GetOrCreateTexture( pVar->GetTextureValue() );
		if ( !RenderHandle_IsValid( hTexture ) )
			continue;

		entry.m_Textures[entry.m_nTextureCount++] = hTexture;
	}

	s_Materials.AddToTail( entry );
	return s_Materials.Count() - 1;
}


//-----------------------------------------------------------------------------
// Derives the fixed-function state of a draw from its material.
//
// This is the engine-side stand-in for the materialsystem's StateSnapshot_t:
// the real snapshot lives inside shaderapidx9 and is not reachable from here,
// but the properties below are exactly the ones the stdshader families turn
// into shadow state (translucent blend pair, alpha test, two-sided, decal
// offset), so the recorded key matches what D3D9 actually receives for the
// overwhelming majority of materials.
//-----------------------------------------------------------------------------
static void RB_FillPipelineFromMaterial( RenderPipelineKey_t &key, IMaterial *pMaterial, bool bDepthOnly )
{
	if ( bDepthOnly )
	{
		key.m_bColorWrite = 0;
		key.m_bAlphaWrite = 0;
	}

	if ( !pMaterial )
		return;

	if ( pMaterial->IsTwoSided() )
	{
		key.m_bCullEnable = 0;
	}

	if ( pMaterial->IsTranslucent() )
	{
		key.m_bBlendEnable	= 1;
		key.m_SrcBlend		= RENDER_BLEND_SRC_ALPHA;
		key.m_DstBlend		= RENDER_BLEND_ONE_MINUS_SRC_ALPHA;
		key.m_SrcBlendAlpha	= RENDER_BLEND_ONE;
		key.m_DstBlendAlpha	= RENDER_BLEND_ONE_MINUS_SRC_ALPHA;

		// Translucent surfaces read the depth buffer but do not write it.
		key.m_bDepthWrite	= 0;
	}

	// $additive wins over the translucent pair: additive materials are
	// (ONE, ONE) with depth writes off.
	IMaterialVar *pVar = pMaterial->FindVar( "$additive", NULL, false );
	if ( pVar && pVar->GetIntValue() )
	{
		key.m_bBlendEnable	= 1;
		key.m_SrcBlend		= RENDER_BLEND_ONE;
		key.m_DstBlend		= RENDER_BLEND_ONE;
		key.m_SrcBlendAlpha	= RENDER_BLEND_ONE;
		key.m_DstBlendAlpha	= RENDER_BLEND_ONE;
		key.m_bDepthWrite	= 0;
	}

	if ( pMaterial->IsAlphaTested() )
	{
		key.m_bAlphaTest	= 1;
		key.m_AlphaFunc		= RENDER_CMP_GREATER;
		key.m_AlphaRef		= 0.5f;		// material system default

		pVar = pMaterial->FindVar( "$alphatestreference", NULL, false );
		if ( pVar )
		{
			key.m_AlphaRef = pVar->GetFloatValue();
		}
	}

	// $decal offsets toward the viewer so it wins the depth test against the
	// surface it was projected onto.
	pVar = pMaterial->FindVar( "$decal", NULL, false );
	if ( pVar && pVar->GetIntValue() )
	{
		key.m_bDepthBias = 1;
	}
}




//-----------------------------------------------------------------------------
// Stored 3D view
//-----------------------------------------------------------------------------
static CViewSetup	s_StoredView;
static bool			s_bHasStoredView = false;

void RB_Bridge_StoreView( const CViewSetup &view )
{
	s_StoredView = view;
	s_bHasStoredView = true;
}

bool RB_Bridge_GetStoredView( CViewSetup &outView )
{
	if ( !s_bHasStoredView )
		return false;

	outView = s_StoredView;
	return true;
}


//-----------------------------------------------------------------------------
// Frame boundary
//-----------------------------------------------------------------------------
bool RB_Bridge_IsActive( void )
{
	return mat_renderbackend.GetInt() != 0;
}

void RB_Bridge_BeginFrame( void )
{
	s_pPass = NULL;

	if ( !RB_Bridge_IsActive() )
		return;

	if ( !RB_EnsureDevice() )
		return;

	s_nWorldDraws = 0;
	s_nModelDraws = 0;
	s_nBlendedDraws = 0;

	s_Pools.AttachTo( s_Frame );
	s_Frame.m_nFrameNumber		= s_nPacketFrame;
	s_Frame.m_nViewportWidth	= 1920;
	s_Frame.m_nViewportHeight	= 1080;
	s_Frame.m_flTime			= Plat_FloatTime();
}

void RB_Bridge_EndFrame( void )
{
	if ( !RB_Bridge_IsActive() || !s_bDeviceReady )
		return;

	// A pass left open by a missed PopView still belongs to this frame.
	if ( s_pPass )
	{
		RB_Bridge_EndPass();
	}

	char szError[256] = { 0 };
	if ( !RenderFrame_Validate( s_Frame, szError, sizeof( szError ) ) )
	{
		s_nInvalidFrames++;

		// Report each distinct problem once: a broken packet repeats every frame
		// and would otherwise flood the log at 300 lines/second.
		if ( V_strcmp( szError, s_szLastError ) != 0 )
		{
			Warning( "[renderbackend] bridge: frame %llu rejected: %s\n",
				(unsigned long long)s_nPacketFrame, szError );
			V_strncpy( s_szLastError, szError, sizeof( s_szLastError ) );
		}

		s_nPacketFrame++;
		return;
	}

	s_szLastError[0] = '\0';

	s_pDevice->BeginFrame( s_Frame );
	s_pDevice->RenderFrame( s_Frame );
	s_pDevice->EndFrame( s_Frame );

	s_nFrames++;
	s_nPacketFrame++;

	// One line per second: enough to see the packet grow/shrink without
	// touching frame time.
	const double flNow = Plat_FloatTime();
	if ( flNow - s_flLastReport >= 1.0 )
	{
		const RenderStats_t &stats = s_pDevice->GetStats();
		const double flElapsed = flNow - s_flLastReport;

		Msg( "[renderbackend] %.1fs: last-frame passes=%u draws=%u (world=%u models=%u blended=%u) "
			 "bindings=%u textures=%u dropped=%u pipelineSwitches=%u invalidFrames=%u\n",
			flElapsed,
			s_Frame.m_nPassCount, stats.m_nDraws, s_nWorldDraws, s_nModelDraws, s_nBlendedDraws,
			s_Frame.m_nBindingCount, (uint32)s_Textures.Count(),
			stats.m_nDrawsDropped, stats.m_nPipelineSwitches, s_nInvalidFrames );

		if ( mat_renderbackend_verbose.GetBool() )
		{
			char szDump[2048];
			RenderFrame_Dump( s_Frame, szDump, sizeof( szDump ) );
			Msg( "%s", szDump );
		}

		s_flLastReport = flNow;
	}
}


//-----------------------------------------------------------------------------
// Pass boundary
//-----------------------------------------------------------------------------
void RB_Bridge_BeginPass( int nWidth, int nHeight )
{
	if ( !RB_Bridge_IsActive() || !s_bDeviceReady )
		return;

	// A Push without a matching Pop happens for overlay views, so close the
	// previous pass instead of leaking it into the new one.
	if ( s_pPass )
	{
		RB_Bridge_EndPass();
	}

	s_pPass = RenderFrame_AddPass( s_Frame );
	if ( !s_pPass )
		return;

	s_pPass->m_nWidth	= ( nWidth  > 0 ) ? nWidth  : s_Frame.m_nViewportWidth;
	s_pPass->m_nHeight	= ( nHeight > 0 ) ? nHeight : s_Frame.m_nViewportHeight;
}

void RB_Bridge_EndPass( void )
{
	if ( !s_pPass )
		return;

	RenderFrame_ClosePass( s_Frame, s_pPass );
	s_pPass = NULL;
}


//-----------------------------------------------------------------------------
// Draw recording
//-----------------------------------------------------------------------------
static void RB_RecordDraw( RenderHandle_t hVS, RenderHandle_t hPS,
						   const RenderHandle_t *pTextures, uint32 nTextureCount,
						   IMaterial *pMaterial, int nIndexCount, bool bModel )
{
	if ( !RB_Bridge_IsActive() || !s_bDeviceReady )
		return;

	// Draws issued outside a view (2D overlays, tool rendering) get their own
	// pass so the packet stays legal instead of dropping them.
	if ( !s_pPass )
	{
		RB_Bridge_BeginPass( s_Frame.m_nViewportWidth, s_Frame.m_nViewportHeight );
		if ( !s_pPass )
			return;
	}

	RenderDrawItem_t *pDraw = RenderFrame_AddDraw( s_Frame );
	if ( !pDraw )
		return;

	pDraw->m_Pipeline.m_VertexShader		= hVS;
	pDraw->m_Pipeline.m_PixelShader			= hPS;
	pDraw->m_Pipeline.m_VertexLayout		= s_hLayout;
	pDraw->m_IndexBuffer					= s_hIndexBuffer;
	pDraw->m_nFirstIndex					= 0;
	pDraw->m_nIndexCount					= ( nIndexCount > 0 ) ? (uint32)nIndexCount : 1u;
	pDraw->m_PrimitiveType					= RENDER_PRIM_TRIANGLES;

	RB_FillPipelineFromMaterial( pDraw->m_Pipeline, pMaterial, false );
	if ( pDraw->m_Pipeline.m_bBlendEnable )
	{
		s_nBlendedDraws++;
	}

	RenderVertexStream_t *pStream = RenderFrame_AddDrawVertexStream( s_Frame, pDraw );
	if ( pStream )
	{
		pStream->m_Handle	= s_hVertexBuffer;
		pStream->m_nOffset	= 0;
		pStream->m_nStride	= RB_DUMMY_STRIDE;
	}

	// Texture bindings.  Slot order matches the $parameter order used when the
	// material was resolved, so a future GL path can bind them without having
	// to re-derive anything from the material.
	for ( uint32 i = 0; i < nTextureCount; i++ )
	{
		RenderBinding_t *pBinding = RenderFrame_AddDrawBinding( s_Frame, pDraw );
		if ( !pBinding )
			break;

		pBinding->m_Type		= RENDER_BIND_TEXTURE;
		pBinding->m_nSlot		= (uint8)i;
		pBinding->m_Handle		= pTextures[i];
		pBinding->m_StageMask	= 1 << RENDER_SHADER_STAGE_PIXEL;
	}

	if ( bModel )	s_nModelDraws++;
	else			s_nWorldDraws++;
}

void RB_Bridge_RecordWorldDraw( IMaterial *pMaterial, int nIndexCount )
{
	if ( !RB_Bridge_IsActive() || !s_bDeviceReady )
		return;

	const int nMaterial = RB_GetOrCreateMaterial( pMaterial );
	if ( nMaterial < 0 )
	{
		// Surface without a resolved material, or the material table is full.
		// The draw still happened, so it must still appear in the packet.
		RenderHandle_t hVS, hPS;
		RB_GetNamedShaders( pMaterial ? pMaterial->GetName() : "world_unmaterialed", hVS, hPS );
		RB_RecordDraw( hVS, hPS, NULL, 0, pMaterial, nIndexCount, false );
		return;
	}

	const RBMaterialEntry_t &entry = s_Materials[nMaterial];
	RB_RecordDraw( entry.m_hVertexShader, entry.m_hPixelShader,
		entry.m_Textures, entry.m_nTextureCount, pMaterial, nIndexCount, false );
}

void RB_Bridge_RecordModelDraw( const char *pModelName, int nIndexCount )
{
	if ( !RB_Bridge_IsActive() || !s_bDeviceReady )
		return;

	RenderHandle_t hVS, hPS;
	RB_GetNamedShaders( pModelName, hVS, hPS );
	RB_RecordDraw( hVS, hPS, NULL, 0, NULL, nIndexCount, true );
}


void RB_Bridge_Shutdown( void )
{
	if ( s_pDevice )
	{
		s_pDevice->Shutdown();
		s_pDevice = NULL;
	}

	s_bDeviceReady = false;
	s_Pools.Shutdown();
	s_NamedShaders.Purge();
	s_Textures.Purge();
	s_Materials.Purge();
}



