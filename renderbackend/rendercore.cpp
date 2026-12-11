//========= Copyright Valve Corporation, All rights reserved. ============//

#include "renderbackend/rendercore.h"
#include "tier1/strtools.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"


//-----------------------------------------------------------------------------
// CRenderFramePools
//-----------------------------------------------------------------------------
CRenderFramePools::CRenderFramePools()
	: m_nPushedBytes( 0 )
	, m_nOverflows( 0 )
{
}

CRenderFramePools::~CRenderFramePools()
{
	Shutdown();
}

bool CRenderFramePools::Init( const RenderFramePoolConfig_t &config )
{
	m_Passes.SetCount( config.m_nPasses );
	m_Draws.SetCount( config.m_nDraws );
	m_Bindings.SetCount( config.m_nBindings );
	m_VertexStreams.SetCount( config.m_nVertexStreams );
	m_Uploads.SetCount( config.m_nUploads );
	m_PushConstants.SetCount( config.m_nPushConstantBytes );
	m_nPushedBytes = 0;
	m_nOverflows = 0;

	return m_Passes.Count() > 0 && m_Draws.Count() > 0 && m_Bindings.Count() > 0;
}

void CRenderFramePools::Shutdown()
{
	m_Passes.Purge();
	m_Draws.Purge();
	m_Bindings.Purge();
	m_VertexStreams.Purge();
	m_Uploads.Purge();
	m_PushConstants.Purge();
}

void CRenderFramePools::AttachTo( RenderFrame_t &frame )
{
	frame.m_pPasses			= m_Passes.Base();
	frame.m_nPassCount		= 0;
	frame.m_nPassCapacity	= (uint32)m_Passes.Count();

	frame.m_pDraws			= m_Draws.Base();
	frame.m_nDrawCount		= 0;
	frame.m_nDrawCapacity	= (uint32)m_Draws.Count();

	frame.m_pBindings		= m_Bindings.Base();
	frame.m_nBindingCount	= 0;
	frame.m_nBindingCapacity = (uint32)m_Bindings.Count();

	frame.m_pVertexStreams	= m_VertexStreams.Base();
	frame.m_nVertexStreamCount = 0;
	frame.m_nVertexStreamCapacity = (uint32)m_VertexStreams.Count();

	frame.m_pUploads		= m_Uploads.Base();
	frame.m_nUploadCount	= 0;
	frame.m_nUploadCapacity	= (uint32)m_Uploads.Count();

	frame.m_pPushConstants	= m_PushConstants.Base();
	frame.m_nPushConstantBytes = 0;
	frame.m_nPushConstantCapacity = (uint32)m_PushConstants.Count();
	m_nPushedBytes = 0;
}

uint32 CRenderFramePools::AllocPushConstants( const void *pData, uint32 nBytes )
{
	if ( nBytes == 0 )
		return RD_INVALID_PUSHCONST;

	// Keep every block 16-byte aligned: uniform blocks and vec4 constants both
	// expect it, and it keeps driver-side offsets stable across frames.
	const uint32 nAlign = 16;
	uint32 nOffset = ( m_nPushedBytes + ( nAlign - 1 ) ) & ~( nAlign - 1 );

	if ( !m_PushConstants.Base() || nOffset + nBytes > (uint32)m_PushConstants.Count() )
	{
		m_nOverflows++;
		return RD_INVALID_PUSHCONST;
	}

	V_memcpy( m_PushConstants.Base() + nOffset, pData, nBytes );
	m_nPushedBytes = nOffset + nBytes;
	return nOffset;
}

void CRenderFramePools::ResetPushConstants( RenderFrame_t &frame )
{
	m_nPushedBytes = 0;
	frame.m_nPushConstantBytes = 0;
}


//-----------------------------------------------------------------------------
// Packet validation
//-----------------------------------------------------------------------------
static bool ValidateError( char *pErrorBuffer, int nErrorBufferSize, const char *pMessage )
{
	if ( pErrorBuffer && nErrorBufferSize > 0 )
	{
		V_strncpy( pErrorBuffer, pMessage, nErrorBufferSize );
	}
	return false;
}

bool RenderFrame_Validate( const RenderFrame_t &frame, char *pErrorBuffer, int nErrorBufferSize )
{
	if ( pErrorBuffer && nErrorBufferSize > 0 )
	{
		pErrorBuffer[0] = '\0';
	}

	if ( !frame.m_pPasses || !frame.m_pDraws || !frame.m_pBindings )
		return ValidateError( pErrorBuffer, nErrorBufferSize, "frame pools are not attached" );

	if ( frame.m_nPassCount > frame.m_nPassCapacity )
		return ValidateError( pErrorBuffer, nErrorBufferSize, "pass count exceeds capacity" );
	if ( frame.m_nDrawCount > frame.m_nDrawCapacity )
		return ValidateError( pErrorBuffer, nErrorBufferSize, "draw count exceeds capacity" );
	if ( frame.m_nBindingCount > frame.m_nBindingCapacity )
		return ValidateError( pErrorBuffer, nErrorBufferSize, "binding count exceeds capacity" );
	if ( frame.m_nVertexStreamCount > frame.m_nVertexStreamCapacity )
		return ValidateError( pErrorBuffer, nErrorBufferSize, "vertex stream count exceeds capacity" );
	if ( frame.m_nUploadCount > frame.m_nUploadCapacity )
		return ValidateError( pErrorBuffer, nErrorBufferSize, "upload count exceeds capacity" );
	if ( frame.m_nPushConstantBytes > frame.m_nPushConstantCapacity )
		return ValidateError( pErrorBuffer, nErrorBufferSize, "push constant bytes exceed capacity" );

	// Passes
	for ( uint32 i = 0; i < frame.m_nPassCount; i++ )
	{
		const RenderPassDesc_t &pass = frame.m_pPasses[i];

		if ( pass.m_nColorTargetCount > RD_MAX_COLOR_TARGETS )
			return ValidateError( pErrorBuffer, nErrorBufferSize, "pass has too many color targets" );

		// A pass with no attachments at all renders to the default framebuffer
		// (the window back buffer), which is the normal case for the main pass.
		if ( pass.m_nColorTargetCount > 0 && !RenderHandle_IsValid( pass.m_ColorTargets[0] ) )
			return ValidateError( pErrorBuffer, nErrorBufferSize, "pass color target 0 is invalid" );
		if ( pass.m_nFirstDraw > frame.m_nDrawCount )
			return ValidateError( pErrorBuffer, nErrorBufferSize, "pass draw range starts past the draw pool" );
		if ( pass.m_nFirstDraw + pass.m_nDrawCount > frame.m_nDrawCount )
			return ValidateError( pErrorBuffer, nErrorBufferSize, "pass draw range runs past the draw pool" );
		if ( pass.m_nWidth < 0 || pass.m_nHeight < 0 )
			return ValidateError( pErrorBuffer, nErrorBufferSize, "pass has a negative viewport" );
	}

	// Draws
	for ( uint32 i = 0; i < frame.m_nDrawCount; i++ )
	{
		const RenderDrawItem_t &draw = frame.m_pDraws[i];

		if ( (uint32)draw.m_PrimitiveType >= (uint32)RENDER_PRIM_COUNT )
			return ValidateError( pErrorBuffer, nErrorBufferSize, "draw has an invalid primitive type" );
		if ( draw.m_nIndexCount == 0 )
			return ValidateError( pErrorBuffer, nErrorBufferSize, "draw has an empty index range" );

		if ( draw.m_nFirstBinding > frame.m_nBindingCount ||
			 draw.m_nFirstBinding + draw.m_nBindingCount > frame.m_nBindingCount )
		{
			char temp[128];
			snprintf( temp, sizeof( temp ),
				"draw binding range is out of bounds (first=%u count=%u frame=%u)",
				(unsigned)draw.m_nFirstBinding, (unsigned)draw.m_nBindingCount, (unsigned)frame.m_nBindingCount );
			return ValidateError( pErrorBuffer, nErrorBufferSize, temp );
		}

		if ( draw.m_nFirstVertexStream > frame.m_nVertexStreamCount ||
			 draw.m_nFirstVertexStream + draw.m_nVertexStreamCount > frame.m_nVertexStreamCount )
			return ValidateError( pErrorBuffer, nErrorBufferSize, "draw vertex stream range is out of bounds" );

		if ( draw.m_nVertexStreamCount > RD_MAX_VERTEX_BUFFERS )
			return ValidateError( pErrorBuffer, nErrorBufferSize, "draw binds too many vertex streams" );

		if ( draw.m_nFirstPushConstant > frame.m_nPushConstantBytes ||
			 draw.m_nFirstPushConstant + draw.m_nPushConstantBytes > frame.m_nPushConstantBytes )
			return ValidateError( pErrorBuffer, nErrorBufferSize, "draw push constant range is out of bounds" );

		if ( !RenderHandle_IsValid( draw.m_Pipeline.m_VertexShader ) &&
			 !RenderHandle_IsValid( draw.m_Pipeline.m_PixelShader ) )
			return ValidateError( pErrorBuffer, nErrorBufferSize, "draw has no shaders" );

		if ( draw.m_nVertexStreamCount == 0 )
			return ValidateError( pErrorBuffer, nErrorBufferSize, "draw has no vertex stream" );
	}

	// Bindings
	for ( uint32 i = 0; i < frame.m_nBindingCount; i++ )
	{
		const RenderBinding_t &binding = frame.m_pBindings[i];

		if ( (uint32)binding.m_Type >= (uint32)RENDER_BIND_TYPE_COUNT )
			return ValidateError( pErrorBuffer, nErrorBufferSize, "binding has an invalid type" );
		if ( !RenderHandle_IsValid( binding.m_Handle ) )
			return ValidateError( pErrorBuffer, nErrorBufferSize, "binding has an invalid handle" );
	}

	// Uploads
	for ( uint32 i = 0; i < frame.m_nUploadCount; i++ )
	{
		const RenderUpload_t &upload = frame.m_pUploads[i];

		if ( !RenderHandle_IsValid( upload.m_Target ) || !upload.m_pData || upload.m_nDataSize == 0 )
			return ValidateError( pErrorBuffer, nErrorBufferSize, "upload is incomplete" );
	}

	return true;
}


//-----------------------------------------------------------------------------
// Packet dump
//-----------------------------------------------------------------------------
void RenderFrame_Dump( const RenderFrame_t &frame, char *pOutBuffer, int nOutBufferSize )
{
	if ( !pOutBuffer || nOutBufferSize <= 0 )
		return;

	int nLen = V_snprintf( pOutBuffer, nOutBufferSize,
		"frame %llu t=%.3f passes=%u draws=%u bindings=%u streams=%u uploads=%u pushbytes=%u\n",
		(unsigned long long)frame.m_nFrameNumber, frame.m_flTime,
		frame.m_nPassCount, frame.m_nDrawCount, frame.m_nBindingCount,
		frame.m_nVertexStreamCount, frame.m_nUploadCount, frame.m_nPushConstantBytes );

	if ( nLen < 0 || nLen >= nOutBufferSize )
		return;

	for ( uint32 i = 0; i < frame.m_nPassCount; i++ )
	{
		const RenderPassDesc_t &pass = frame.m_pPasses[i];
		nLen += V_snprintf( pOutBuffer + nLen, nOutBufferSize - nLen,
			"  pass %u: rt=%u depth=%d viewport=%dx%d draws=[%u,+%u) clear(c=%d d=%d)\n",
			i, (uint32)pass.m_nColorTargetCount,
			RenderHandle_IsValid( pass.m_DepthTarget ) ? 1 : 0,
			pass.m_nWidth, pass.m_nHeight,
			pass.m_nFirstDraw, pass.m_nDrawCount,
			(int)pass.m_bClearColor, (int)pass.m_bClearDepth );

		if ( nLen < 0 || nLen >= nOutBufferSize )
			return;
	}

	const uint32 nDumpDraws = frame.m_nDrawCount < 16 ? frame.m_nDrawCount : 16;
	for ( uint32 i = 0; i < nDumpDraws; i++ )
	{
		const RenderDrawItem_t &draw = frame.m_pDraws[i];
		nLen += V_snprintf( pOutBuffer + nLen, nOutBufferSize - nLen,
			"  draw %u: prim=%u indices=%u bindings=%u streams=%u depth(test=%d write=%d func=%u) blend=%d cull=%d\n",
			i, (uint32)draw.m_PrimitiveType, draw.m_nIndexCount,
			draw.m_nBindingCount, draw.m_nVertexStreamCount,
			(int)draw.m_Pipeline.m_bDepthTest, (int)draw.m_Pipeline.m_bDepthWrite,
			(uint32)draw.m_Pipeline.m_DepthFunc, (int)draw.m_Pipeline.m_bBlendEnable,
			(uint32)draw.m_Pipeline.m_CullMode );

		if ( nLen < 0 || nLen >= nOutBufferSize )
			return;
	}

	if ( frame.m_nDrawCount > nDumpDraws )
	{
		V_snprintf( pOutBuffer + nLen, nOutBufferSize - nLen,
			"  ... %u more draws\n", frame.m_nDrawCount - nDumpDraws );
	}
}


