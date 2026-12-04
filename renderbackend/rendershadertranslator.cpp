//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: Default HLSL -> GLSL translator slot.
//
//          v1 ships a pass-through that refuses HLSL blobs with an explicit
//          error.  That is deliberate: silently compiling a wrong shader is far
//          worse than dropping one draw, and it keeps the failure visible in the
//          log while the real translator is being wired up.
//
//          How to wire up the real thing (reuse, not rewrite):
//
//          1. togl/linuxwin/dx9asmtogl2.cpp already converts vs_2_0/ps_2_0
//             assembly to GLSL 1.20 text for the GL build of shaderapidx9.
//             Call its entry point ("TranslateShader" in that file) from
//             CDefaultShaderTranslator::Translate and post-process the result:
//               - bump the header to "#version 460 core"
//               - translate
//                   attribute  -> layout(location=N) in
//                   varying    -> in/out
//                   texture2D  -> texture
//                   gl_FragColor -> out vec4 fragColor
//                 and rename uniforms to match the packet's UBO slots.
//          2. Register it on the device:
//                 pDevice->SetShaderTranslator( MyTranslator() );
//             before the first CreateShader() call.
//
//          stdshaders content compiled to vs_3_0/ps_3_0 additionally needs the
//          DX9 instruction set handled by the same translator; anything the
//          translator does not understand must return NULL, never a guess.
//
//===========================================================================//

#include "renderbackend/irendershadertranslator.h"
#include "tier1/strtools.h"
#include "tier0/dbg.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"


class CDefaultShaderTranslator : public IRenderShaderTranslator
{
public:
	virtual bool Init()					{ return true; }
	virtual void Shutdown()				{}

	virtual const char *GetName() const	{ return "passthrough (no HLSL support)"; }
	virtual void SetDebugName( const char *pName )	{ m_pDebugName = pName; }

	virtual const char *Translate(
		RenderShaderStage_t stage,
		const void *pCode,
		uint32 nCodeSize,
		const char *pEntryPoint,
		char *pErrorBuffer,
		int nErrorBufferSize )
	{
		(void)stage;
		(void)pCode;
		(void)nCodeSize;
		(void)pEntryPoint;

		if ( pErrorBuffer && nErrorBufferSize > 0 )
		{
			V_snprintf( pErrorBuffer, nErrorBufferSize,
				"HLSL translation is not installed (shader '%s'); install a translator with "
				"IRenderDevice::SetShaderTranslator() before creating HLSL shaders",
				m_pDebugName ? m_pDebugName : "?" );
		}

		return NULL;
	}

private:
	const char *m_pDebugName = NULL;
};


IRenderShaderTranslator *RenderShaderTranslator_CreateDefault()
{
	// Never returns NULL: the device dereferences it unconditionally when an
	// HLSL shader arrives, and a NULL check there would hide this contract.
	static CDefaultShaderTranslator s_Translator;
	return &s_Translator;
}
