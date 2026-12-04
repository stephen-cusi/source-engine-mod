//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: Real OpenGL draw of the world's brush geometry.
//
//          This is the first half of "GL actually renders something": instead of
//          the dummy buffers the recorder uses, the world's triangles are
//          exported straight out of worldbrushdata_t (the same data the D3D9
//          renderer batches), uploaded to a real VBO/IBO and drawn with a real
//          GLSL 4.60 program into an offscreen target.  The pixels are then read
//          back and summarised, which proves the geometry reached the GPU without
//          needing the D3D9 composition step (that is the next stage).
//
//          It owns a private hidden window + GL context so it never touches the
//          D3D9 swap chain.
//
//          Enabled by mat_renderbackend_gl:
//            0 = off (default)
//            1 = on: export once, then draw + report every N frames
//
//===========================================================================//

#ifndef RENDERBACKEND_WORLDGL_H
#define RENDERBACKEND_WORLDGL_H
#ifdef _WIN32
#pragma once
#endif

// True when mat_renderbackend_gl is on.
bool RB_WorldGL_Enabled( void );

// Exports the world (once per level) and draws it, reporting a summary.
// Safe to call every frame: the export is cached and the report is rate-limited.
void RB_WorldGL_RenderOnce( void );

// Drops the context and all GL objects.  Called from R_Shutdown().
void RB_WorldGL_Shutdown( void );

#endif // RENDERBACKEND_WORLDGL_H
