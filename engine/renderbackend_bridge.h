//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: Engine-side recorder for the API-neutral render packet.
//
//          With mat_renderbackend 1 the engine records the structure of every
//          frame (passes + world/model draws) into a RenderFrame_t and hands it
//          to the null render device, which validates it.  Nothing is drawn by
//          the new path: the existing D3D9 renderer is untouched, so the switch
//          is a pure observation tool and can never change what appears on
//          screen.
//
//          What this proves:
//            - the packet can express a real engine frame (passes, world
//              surfaces, studio models, draw counts),
//            - the packet validates every frame instead of silently drifting,
//            - per-frame cost/statistics are available for the future GL path.
//
//          Deliberately NOT recorded yet (see docs/renderbackend.md):
//          shader state, material bindings, vertex/index data and uploads.  Those
//          need the materialsystem to hand over its StateSnapshot_t and mesh
//          ranges, which is the next step.
//
//===========================================================================//

#ifndef RENDERBACKEND_BRIDGE_H
#define RENDERBACKEND_BRIDGE_H
#ifdef _WIN32
#pragma once
#endif

class IMaterial;
class CViewSetup;

// True when mat_renderbackend is on.
bool RB_Bridge_IsActive( void );

// The most recent 3D view pushed by CRender::Push3DView.  ViewGetCurrent() is
// useless at frame end (the stack has been popped), so the recorder stores the
// view while it is valid; the GL world path needs a real camera.
void RB_Bridge_StoreView( const CViewSetup &view );
bool RB_Bridge_GetStoredView( CViewSetup &outView );

// Frame boundary: called from V_RenderView().
void RB_Bridge_BeginFrame( void );
void RB_Bridge_EndFrame( void );

// Pass boundary: called from CRender::Push3DView / Push2DView / PopView.
void RB_Bridge_BeginPass( int nWidth, int nHeight );
void RB_Bridge_EndPass( void );

// Draw recording: called once per world surface / studio model.
// The world path passes the material so the packet carries real texture
// bindings ($basetexture, $bumpmap, $detail, ...), not just a shader name.
void RB_Bridge_RecordWorldDraw( IMaterial *pMaterial, int nIndexCount );
void RB_Bridge_RecordModelDraw( const char *pModelName, int nIndexCount );

// Called from R_Shutdown().
void RB_Bridge_Shutdown( void );

#endif // RENDERBACKEND_BRIDGE_H
