//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: HLSL (vs_2_0/ps_2_0..ps_3_0 bytecode) -> GLSL translator.
//
//          Wraps togl's D3DToGL (togl/linuxwin/dx9asmtogl2.cpp), which is the
//          same converter the GL build of shaderapidx9 uses.  It consumes the
//          compiled DWORD stream directly -- no D3DX disassembly step -- and
//          emits GLSL text.
//
//          Compatibility note: D3DToGL emits GLSL 1.20-era code (attribute /
//          varying / gl_FragColor / texture2D).  GLSL 4.60 still accepts that
//          spelling only in the compatibility profile, which is what the glad
//          header and the selftest create, so the output compiles as-is.  A
//          strict core-profile build would need the post-processing pass
//          described in rendershadertranslator.cpp.
//
//===========================================================================//

#include "renderbackend/irendershadertranslator.h"

#include "togl/linuxwin/dx9asmtogl2.h"

#include "tier1/utlbuffer.h"
#include "tier1/utlvector.h"
#include "tier1/strtools.h"
#include "tier0/dbg.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"


//-----------------------------------------------------------------------------
// dx9asmtogl2.cpp reports translation failures through GLMDebugPrintf(), which
// togl normally provides from glmgr.  We compile the converter standalone, so
// the symbol is supplied here and routed to the engine log.
//-----------------------------------------------------------------------------
void GLMDebugPrintf( const char *pMsg, ... )
{
	va_list args;
	va_start( args, pMsg );

	char buffer[1024];
	V_vsnprintf( buffer, sizeof( buffer ), pMsg, args );

	va_end( args );
	Msg( "%s", buffer );
}



class CDX9AsmTranslator : public IRenderShaderTranslator
{
public:
	virtual bool Init()								{ return true; }
	virtual void Shutdown()							{ m_Text.Purge(); }
	virtual const char *GetName() const				{ return "togl D3DToGL (HLSL 2.0/3.0 -> GLSL)"; }
	virtual void SetDebugName( const char *pName )	{ m_pDebugName = pName; }

	virtual const char *Translate(
		RenderShaderStage_t stage,
		const void *pCode,
		uint32 nCodeSize,
		const char *pEntryPoint,
		char *pErrorBuffer,
		int nErrorBufferSize );

private:
	CUtlVector< char >	m_Text;
	const char			*m_pDebugName = NULL;
};


const char *CDX9AsmTranslator::Translate(
	RenderShaderStage_t stage,
	const void *pCode,
	uint32 nCodeSize,
	const char *pEntryPoint,
	char *pErrorBuffer,
	int nErrorBufferSize )
{
	(void)pEntryPoint;

	if ( pErrorBuffer && nErrorBufferSize > 0 )
		pErrorBuffer[0] = '\0';

	if ( !pCode || nCodeSize < 8 )
	{
		if ( pErrorBuffer && nErrorBufferSize > 0 )
			V_snprintf( pErrorBuffer, nErrorBufferSize, "blob is too small to be a shader" );
		return NULL;
	}

	// First token carries the program type and version:
	//   vertex  : 0xFFFE xxxx
	//   pixel   : 0xFFFF xxxx
	const uint32 nVersion = *(const uint32 *)pCode;
	const bool bVertexBlob = ( nVersion & 0xFFFF0000u ) == 0xFFFE0000u;
	const bool bPixelBlob  = ( nVersion & 0xFFFF0000u ) == 0xFFFF0000u;

	if ( !bVertexBlob && !bPixelBlob )
	{
		if ( pErrorBuffer && nErrorBufferSize > 0 )
			V_snprintf( pErrorBuffer, nErrorBufferSize, "unsupported shader blob (version 0x%08X)", nVersion );
		return NULL;
	}

	if ( bVertexBlob != ( stage == RENDER_SHADER_STAGE_VERTEX ) )
	{
		if ( pErrorBuffer && nErrorBufferSize > 0 )
			V_snprintf( pErrorBuffer, nErrorBufferSize, "shader blob stage (%s) does not match request (%s)",
				bVertexBlob ? "vertex" : "pixel",
				( stage == RENDER_SHADER_STAGE_VERTEX ) ? "vertex" : "pixel" );
		return NULL;
	}

	// growSize must be non-zero: D3DToGL writes a lot of text into this buffer.
	CUtlBuffer bufDisassembled( 1024, 0, CUtlBuffer::TEXT_BUFFER );

	D3DToGL translator;
	bool bVertexShader = bVertexBlob;

	// Fixups keep the D3D projection/depth conventions intact once the shader
	// runs through GL; env params match what shaderapidx9 asks for.
	const uint32 options = D3DToGL_OptionUseEnvParams |
						   D3DToGL_OptionDoFixupZ |
						   D3DToGL_OptionDoFixupY;

	const int nResult = translator.TranslateShader(
		(uint32 *)pCode, &bufDisassembled, &bVertexShader, options,
		0,		// no shadow-depth samplers (a -1 mask is not a valid bitfield)
		0,		// no centroid mask
		(char *)m_pDebugName );

	if ( nResult != DISASM_OK || bufDisassembled.TellPut() == 0 )
	{
		if ( pErrorBuffer && nErrorBufferSize > 0 )
			V_snprintf( pErrorBuffer, nErrorBufferSize,
				"D3DToGL rejected '%s' (result %d)", m_pDebugName ? m_pDebugName : "?", nResult );
		return NULL;
	}

	// Own the text: the contract says the pointer stays valid until the next
	// Translate call, and D3DToGL's buffer is a temporary.
	const int nBytes = bufDisassembled.TellPut();
	m_Text.SetCount( nBytes + 1 );
	V_memcpy( m_Text.Base(), bufDisassembled.Base(), nBytes );
	m_Text[nBytes] = '\0';

	return m_Text.Base();
}


IRenderShaderTranslator *RenderShaderTranslator_CreateDX9Asm()
{
	// Never returns NULL: the device stores it unconditionally.
	static CDX9AsmTranslator s_Translator;
	return &s_Translator;
}
