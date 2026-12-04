//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: HLSL -> GLSL translator slot.
//
//          The GL backend can only consume GLSL 4.60, but all existing
//          materialsystem content is HLSL (stdshaders, vs_2_0/ps_2_0..ps_3_0
//          bytecode compiled from *.fxc).  Rather than rewriting every shader,
//          IRenderDevice::CreateShader() forwards
//          RENDER_SHADER_LANG_HLSL9_BYTECODE blobs to the registered
//          translator and feeds the returned text to glShaderSource.
//
//          This is the same conversion togl does today for the GL build of
//          shaderapidx9 (togl/linuxwin/dx9asmtogl2.cpp turns vs_2_0/ps_2_0
//          assembly into GLSL 1.20 text).  A GL 4.60 translator is expected to
//          emit "#version 460 core" and modernise the attributes/uniforms.
//
//===========================================================================//

#ifndef IRENDERSHADERTRANSLATOR_H
#define IRENDERSHADERTRANSLATOR_H
#ifdef _WIN32
#pragma once
#endif

#include "tier0/platform.h"
#include "renderbackend/irenderdevice.h"

//-----------------------------------------------------------------------------
// Result lifetime: the returned GLSL text is owned by the translator and stays
// valid until the next Translate call on the same translator.  Render recording
// is single-threaded per device, which keeps this contract simple; a
// multi-threaded recorder must hand the device a translator per thread.
//-----------------------------------------------------------------------------
abstract_class IRenderShaderTranslator
{
public:
	virtual bool			Init() = 0;
	virtual void			Shutdown() = 0;
	virtual const char		*GetName() const = 0;

	// pCode is either vs_/ps_ bytecode (DWORD stream) or assembly text.
	// Returns GLSL source, or NULL on failure with a message in pErrorBuffer.
	// Returning NULL is fatal for that shader only: the device drops the draw
	// and keeps rendering, so a single unsupported variant cannot black-screen
	// the frame.
	virtual const char		*Translate(
								RenderShaderStage_t stage,
								const void *pCode,
								uint32 nCodeSize,
								const char *pEntryPoint,
								char *pErrorBuffer,
								int nErrorBufferSize ) = 0;

	// Optional: lets the translator cache compiled output by name.
	virtual void			SetDebugName( const char *pName ) = 0;
};

// Default translator installed by the backend.  It accepts GLSL sources
// unchanged, and refuses HLSL blobs with an explicit error until a real
// translator (togl-based) is registered.  Never returns NULL.
IRenderShaderTranslator *RenderShaderTranslator_CreateDefault();

// togl-backed translator: consumes vs_/ps_ 2.0/3.0 bytecode through
// D3DToGL and emits GLSL.  Returns NULL never; the object is a singleton.
// Register it on the device with SetShaderTranslator() to reuse stdshaders.
IRenderShaderTranslator *RenderShaderTranslator_CreateDX9Asm();

#endif // IRENDERSHADERTRANSLATOR_H
