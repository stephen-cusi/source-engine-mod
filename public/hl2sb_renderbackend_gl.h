//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: Engine-side hook for the renderbackend OpenGL world image.
//
//          The engine owns the camera and worldbrushdata_t, so it draws the GL
//          world at the end of the frame.  When the image lands on screen is a
//          client decision: it must happen AFTER the 3D scene and BEFORE the
//          HUD, otherwise the UI gets covered.
//
//          The client looks this interface up through appSystemFactory every
//          frame (same pattern as the skybox/vgui paint callbacks), so a
//          reloaded engine module is never called through a stale pointer.
//
//===========================================================================//

#ifndef HL2SB_RENDERBACKEND_GL_H
#define HL2SB_RENDERBACKEND_GL_H
#ifdef _WIN32
#pragma once
#endif

#include "tier0/basetypes.h"

#define HL2SB_RENDERBACKEND_GL_VERSION "HL2SBRenderBackendGL001"

abstract_class IHL2SBRenderBackendGL
{
public:
	// True when mat_renderbackend_gl and mat_renderbackend_gl_composite are both on.
	virtual bool IsActive( void ) = 0;

	// Uploads the image captured this frame and draws it over the current
	// render target.  Returns false when there is nothing to show yet (no map,
	// or the GL path is still initialising).
	virtual bool CompositeWorld( void ) = 0;
};

#endif // HL2SB_RENDERBACKEND_GL_H
