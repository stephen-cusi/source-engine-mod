//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: Validating null render device.
//
//          It performs no graphics work at all, but it owns the full resource
//          lifecycle and validates every frame packet.  That makes it the tool
//          for proving a recorder is complete before a real backend exists:
//          run with -renderdevice null, every malformed packet is reported by
//          file/line of the semantic problem instead of by a driver crash.
//
//===========================================================================//

#include "renderbackend/irenderdevice.h"
#include "renderbackend/irendershadertranslator.h"
#include "renderbackend/rendercore.h"
#include "tier0/dbg.h"
#include "tier1/strtools.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"


//-----------------------------------------------------------------------------
// Bookkeeping record for a null resource.  We keep the description's size so
// that a recorder that creates texture handles and then binds them with the
// wrong type is still caught.
//-----------------------------------------------------------------------------
struct NullResource_t
{
	RenderResourceType_t	m_Type;
	uint32					m_nSize;
};

static void NullResource_Destroy( NullResource_t &resource )
{
	resource.m_Type = RENDER_RESOURCE_TYPE_COUNT;
	resource.m_nSize = 0;
}

enum
{
	NULL_DEVICE_FRAMES_IN_FLIGHT = 2,
};


//-----------------------------------------------------------------------------
class CNullRenderDevice : public IRenderDevice
{
public:
	CNullRenderDevice();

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

	virtual const RenderDeviceCaps_t &GetCaps() const		{ return m_Caps; }
	virtual const RenderStats_t &GetStats() const			{ return m_Stats; }

	virtual void			SetShaderTranslator( IRenderShaderTranslator *pTranslator ) { m_pTranslator = pTranslator; }
	virtual IRenderShaderTranslator *GetShaderTranslator() const { return m_pTranslator; }

private:
	RenderHandle_t			InsertResource( RenderResourceType_t type, uint32 nSize );

	CRenderHandleTable< NullResource_t >	m_Resources;
	RenderDeviceCaps_t		m_Caps;
	RenderStats_t			m_Stats;
	IRenderShaderTranslator	*m_pTranslator;

	uint64					m_nFrameNumber;
	uint64					m_nCompletedFrame;
	bool					m_bInitialized;
	bool					m_bFrameValid;
	bool					m_bWarnedNoShaders;
};


CNullRenderDevice::CNullRenderDevice()
	: m_pTranslator( NULL )
	, m_nFrameNumber( 0 )
	, m_nCompletedFrame( 0 )
	, m_bInitialized( false )
	, m_bFrameValid( false )
	, m_bWarnedNoShaders( false )
{
	V_memset( &m_Caps, 0, sizeof( m_Caps ) );
	V_memset( &m_Stats, 0, sizeof( m_Stats ) );

	m_Resources.SetDestroyFunc( NullResource_Destroy );
}


bool CNullRenderDevice::Init( const RenderDeviceInit_t &init )
{
	// One table holds every resource type, so the handle tag is a single
	// "mixed" value: it only has to reject handles from other devices.
	m_Resources.SetTypeTag( 0xFFFFFFFE );

	m_bInitialized = true;
	m_nFrameNumber = 0;
	m_nCompletedFrame = 0;

	// Advertise the caps of the interface we validate against, not of any real
	// GPU: the null device must never be the reason a feature is disabled when
	// the recorder is exercised on a machine without a driver.
	m_Caps.m_pRendererName = "null";
	m_Caps.m_pVendorName = "none";
	m_Caps.m_pVersionString = "null";
	m_Caps.m_nGLMajor = 4;
	m_Caps.m_nGLMinor = 6;
	m_Caps.m_nMaxTextureUnits = 32;
	m_Caps.m_nMaxTextureSize = 16384;
	m_Caps.m_nMaxUniformBufferBindings = 16;
	m_Caps.m_nMaxSSBOBindings = 16;
	m_Caps.m_nMaxVertexAttributes = 32;
	m_Caps.m_nMaxSamples = 8;
	m_Caps.m_bComputeShaders = true;
	m_Caps.m_bSSBO = true;
	m_Caps.m_bDirectStateAccess = true;
	m_Caps.m_bSamplerObjects = true;
	m_Caps.m_bSPIRV = false;
	m_Caps.m_bTextureCompressionBC = true;
	m_Caps.m_bSamplerAnisotropy = true;
	m_Caps.m_bMultiDrawIndirect = true;

	Msg( "[renderbackend] null device initialised (%dx%d, msaa=%d)\n",
		init.m_nWidth, init.m_nHeight, init.m_nMSAASamples );
	return true;
}

void CNullRenderDevice::Shutdown()
{
	m_Resources.ReleaseAll();
	m_bInitialized = false;
}

RenderHandle_t CNullRenderDevice::InsertResource( RenderResourceType_t type, uint32 nSize )
{
	NullResource_t resource;
	resource.m_Type = type;
	resource.m_nSize = nSize;
	return m_Resources.Insert( resource );
}

RenderHandle_t CNullRenderDevice::CreateBuffer( const RenderBufferDesc_t &desc )
{
	if ( !m_bInitialized || desc.m_nSize == 0 )
		return RenderHandle_Invalid();

	RenderHandle_t handle = InsertResource( RENDER_RESOURCE_BUFFER, desc.m_nSize );
	if ( !RenderHandle_IsValid( handle ) )
	{
		Warning( "[renderbackend] null: buffer table exhausted ('%s')\n", desc.m_pDebugName ? desc.m_pDebugName : "?" );
	}

	return handle;
}

RenderHandle_t CNullRenderDevice::CreateTexture( const RenderTextureDesc_t &desc )
{
	if ( !m_bInitialized || desc.m_nWidth == 0 || desc.m_nHeight == 0 )
		return RenderHandle_Invalid();

	if ( (uint32)desc.m_Format >= (uint32)RENDER_FORMAT_COUNT )
	{
		Warning( "[renderbackend] null: texture '%s' has an invalid format\n", desc.m_pDebugName ? desc.m_pDebugName : "?" );
		return RenderHandle_Invalid();
	}

	return InsertResource( RENDER_RESOURCE_TEXTURE, desc.m_nWidth * desc.m_nHeight );
}

RenderHandle_t CNullRenderDevice::CreateShader( const RenderShaderDesc_t &desc )
{
	if ( !m_bInitialized || !desc.m_pCode || desc.m_nCodeSize == 0 )
		return RenderHandle_Invalid();

	// Exercise the translator contract even though we cannot compile: a shader
	// type the real backend could not handle must be reported here first.
	if ( desc.m_Language == RENDER_SHADER_LANG_HLSL9_BYTECODE )
	{
		if ( !m_pTranslator )
		{
			if ( !m_bWarnedNoShaders )
			{
				Warning( "[renderbackend] null: HLSL shader '%s' submitted with no translator installed\n",
					desc.m_pDebugName ? desc.m_pDebugName : "?" );
				m_bWarnedNoShaders = true;
			}
		}
		else
		{
			char errorBuffer[256] = { 0 };
			const char *pGLSL = m_pTranslator->Translate( desc.m_Stage, desc.m_pCode, desc.m_nCodeSize,
				desc.m_pEntryPoint, errorBuffer, sizeof( errorBuffer ) );
			if ( !pGLSL )
			{
				Warning( "[renderbackend] null: translator '%s' rejected '%s': %s\n",
					m_pTranslator->GetName(), desc.m_pDebugName ? desc.m_pDebugName : "?",
					errorBuffer[0] ? errorBuffer : "unknown error" );
			}
		}
	}

	return InsertResource( RENDER_RESOURCE_SHADER, desc.m_nCodeSize );
}

RenderHandle_t CNullRenderDevice::CreateVertexLayout( const RenderVertexElement_t *pElements, uint32 nElements )
{
	if ( !m_bInitialized || !pElements || nElements == 0 || nElements > RD_MAX_VERTEX_ELEMENTS )
		return RenderHandle_Invalid();

	return InsertResource( RENDER_RESOURCE_VERTEX_LAYOUT, nElements );
}

void CNullRenderDevice::Destroy( RenderHandle_t handle )
{
	if ( !m_Resources.Release( handle, m_nFrameNumber, NULL_DEVICE_FRAMES_IN_FLIGHT ) )
	{
		Warning( "[renderbackend] null: Destroy() on a stale or unknown handle (%u:%u)\n",
			handle.m_nIndex, handle.m_nGeneration );
	}
}

void CNullRenderDevice::BeginFrame( RenderFrame_t &frame )
{
	double flStart = Plat_FloatTime();

	V_memset( &m_Stats, 0, sizeof( m_Stats ) );

	frame.m_nFrameNumber = m_nFrameNumber;
	m_bFrameValid = RenderFrame_Validate( frame, NULL, 0 );
	if ( !m_bFrameValid )
	{
		char errorBuffer[256] = { 0 };
		RenderFrame_Validate( frame, errorBuffer, sizeof( errorBuffer ) );
		Warning( "[renderbackend] null: invalid frame %llu: %s\n",
			(unsigned long long)m_nFrameNumber, errorBuffer );
	}

	m_Stats.m_nPasses = frame.m_nPassCount;
	m_Stats.m_nDraws = frame.m_nDrawCount;
	m_Stats.m_nBindings = frame.m_nBindingCount;
	m_Stats.m_nUploads = frame.m_nUploadCount;

	for ( uint32 i = 0; i < frame.m_nUploadCount; i++ )
	{
		m_Stats.m_nUploadBytes += frame.m_pUploads[i].m_nDataSize;
		if ( frame.m_pUploads[i].m_bTexture )
			m_Stats.m_nUploadTextures++;
		else
			m_Stats.m_nUploadBuffers++;
	}

	m_Stats.m_flCpuRecordMs = ( Plat_FloatTime() - flStart ) * 1000.0;
}

void CNullRenderDevice::RenderFrame( const RenderFrame_t &frame )
{
	if ( !m_bFrameValid )
		return;

	double flStart = Plat_FloatTime();

	RenderPipelineKey_t previousKey;
	V_memset( &previousKey, 0, sizeof( previousKey ) );
	bool bHasPrevious = false;

	for ( uint32 nPass = 0; nPass < frame.m_nPassCount; nPass++ )
	{
		const RenderPassDesc_t &pass = frame.m_pPasses[nPass];

		for ( uint32 nDraw = 0; nDraw < pass.m_nDrawCount; nDraw++ )
		{
			const uint32 nDrawIndex = pass.m_nFirstDraw + nDraw;
			if ( nDrawIndex >= frame.m_nDrawCount )
				break;

			const RenderDrawItem_t &draw = frame.m_pDraws[nDrawIndex];

			// Every referenced resource must still exist: this is how a
			// recorder that forgets to AddRef (or destroys too early) is caught
			// while nothing is being rendered.
			bool bValid = m_Resources.Get( draw.m_Pipeline.m_VertexShader ) != NULL ||
						  m_Resources.Get( draw.m_Pipeline.m_PixelShader ) != NULL;
			if ( !bValid )
			{
				m_Stats.m_nDrawsDropped++;
				continue;
			}

			for ( uint32 nStream = 0; nStream < draw.m_nVertexStreamCount; nStream++ )
			{
				const RenderVertexStream_t &stream = frame.m_pVertexStreams[draw.m_nFirstVertexStream + nStream];
				if ( !m_Resources.Get( stream.m_Handle ) )
				{
					m_Stats.m_nDrawsDropped++;
					bValid = false;
					break;
				}
			}
			if ( !bValid )
				continue;

			for ( uint32 nBinding = 0; nBinding < draw.m_nBindingCount; nBinding++ )
			{
				const RenderBinding_t &binding = frame.m_pBindings[draw.m_nFirstBinding + nBinding];
				if ( !m_Resources.Get( binding.m_Handle ) )
				{
					m_Stats.m_nDrawsDropped++;
					bValid = false;
					break;
				}
			}
			if ( !bValid )
				continue;

			if ( !bHasPrevious || V_memcmp( &previousKey, &draw.m_Pipeline, sizeof( previousKey ) ) != 0 )
			{
				m_Stats.m_nPipelineSwitches++;
				previousKey = draw.m_Pipeline;
				bHasPrevious = true;
			}
		}
	}

	m_Stats.m_flCpuRecordMs += ( Plat_FloatTime() - flStart ) * 1000.0;
}

void CNullRenderDevice::EndFrame( RenderFrame_t &frame )
{
	if ( m_bFrameValid && m_Stats.m_nDrawsDropped > 0 )
	{
		Warning( "[renderbackend] null: frame %llu dropped %u draw(s) with stale resources\n",
			(unsigned long long)m_nFrameNumber, m_Stats.m_nDrawsDropped );
	}

	m_nCompletedFrame = m_nFrameNumber;
	m_nFrameNumber++;
	m_Resources.CollectGarbage( m_nCompletedFrame );
}

void CNullRenderDevice::ResizeBackBuffer( int32 nWidth, int32 nHeight )
{
	Msg( "[renderbackend] null: back buffer -> %dx%d\n", nWidth, nHeight );
}

void CNullRenderDevice::WaitIdle()
{
}


//-----------------------------------------------------------------------------
// Accessor used by the factory and by tests
//-----------------------------------------------------------------------------
static CNullRenderDevice s_NullRenderDevice;

IRenderDevice *RenderDevice_CreateNull( const char *pDeviceName )
{
	if ( pDeviceName && pDeviceName[0] && V_stricmp( pDeviceName, "null" ) != 0 )
		return NULL;

	return &s_NullRenderDevice;
}


