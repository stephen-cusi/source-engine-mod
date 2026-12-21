#include "cbase.h"
#include "materialsystem/itexture.h"
#include "materialsystem/ihl2sbpixelreadback.h"
#include "luamanager.h"
#include "luasrclib.h"
#include "lrender.h"
#include "model_types.h"
#include "filesystem.h"

// HL2SB GMod compat (ConVars In Garrysmod): the physgun visual toggles.
// physgun_drawbeams is read by hl2sb/weapon_physgun.cpp's draw paths,
// physgun_halo by the Lua halo capture (hl2sb_physgun_halo.lua).
// physgun_halo_shell gates the legacy C++ whole-model glow shell -- OFF by
// default since 2026-09-23: GMod has no such shell, and stacked with the
// halo library it reads as "the whole prop wrapped in one flat color".
ConVar physgun_halo( "physgun_halo", "1", FCVAR_ARCHIVE, "Draw the physgun halo on the held entity" );
ConVar physgun_halo_shell( "physgun_halo_shell", "0", FCVAR_ARCHIVE, "Draw the legacy whole-model physgun glow shell" );
ConVar physgun_drawbeams( "physgun_drawbeams", "1", FCVAR_ARCHIVE, "Draw the physgun beams" );
#ifdef CLIENT_DLL
extern int HL2SB_LuaSetDOFMode( lua_State *state );
#include "rendertexture.h"
#include "view_scene.h"
#include <materialsystem/imaterialsystem.h>
#include <materialsystem/imaterialvar.h>
#include <materialsystem/imesh.h>
#include <vgui/ISurface.h>
#include <VGuiMatSurface/IMatSystemSurface.h>	// HL2SB: cam.Start3D2D surface matrix stack (g_pMatSystemSurface)
#include <vgui_controls/Controls.h>
#include "mathlib/lvector.h"
#include <lColor.h>
#include <renderparm.h>
#include <view.h>
#include "viewrender.h"
#include "ivieweffects.h"
#include <litexture.h>
#include <shaderapi/ishaderapi.h>
#include <utlstack.h>
#include "beamdraw.h"
#include "materialsystem/limaterial.h"
#include "iviewrender_beams.h"
#include <mathlib/lvmatrix.h>
// HL2SB: g_pStudioRender, for render.SetLocalModelLights (declared in istudiorender.h:383).
#include "istudiorender.h"
#include "istudiomaterialoverride.h"
#include "engine/ibrushmaterialoverride.h"
// HL2SB: render.DynamicLight -- dlight_t layout and the IEFX allocator.
#include "dlight.h"
#include "iefx.h"
class IMaterialInternal;
class ITextureInternal;
class CMatCallQueue;
#include "../../../materialsystem/imatrendercontextinternal.h"
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "../../../thirdparty/stb/stb_image_write.h"
#include "tier1/utlbuffer.h"
#include "tier2/renderutils.h"
#include "tier2/beamsegdraw.h"
#include "materialsystem/imaterialsystemhardwareconfig.h"
#include "c_rope.h"
#include <algorithm>
#include <cfloat>
#if defined( _WIN32 )
#include <windows.h>
#endif
#endif

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

LUA_REGISTRATION_INIT( Renders );

#ifdef CLIENT_DLL

LUA_BINDING_BEGIN( Renders, GetViewSetup, "library", "Returns the current view setup.", "client" )
{
    const bool noPlayer = lua_isboolean( L, 1 ) && lua_toboolean( L, 1 ) != 0;
    const CViewSetup *setup = noPlayer ? view->GetViewSetup() : view->GetPlayerViewSetup();
    if ( !setup )
        return 0;

    lua_newtable( L );
    lua_pushvector( L, setup->origin ); lua_setfield( L, -2, "origin" );
    lua_pushangle( L, setup->angles ); lua_setfield( L, -2, "angles" );
    lua_pushnumber( L, setup->m_flAspectRatio ); lua_setfield( L, -2, "aspect" );
    lua_pushinteger( L, setup->x ); lua_setfield( L, -2, "x" );
    lua_pushinteger( L, setup->y ); lua_setfield( L, -2, "y" );
    lua_pushinteger( L, setup->width ); lua_setfield( L, -2, "width" );
    lua_pushinteger( L, setup->height ); lua_setfield( L, -2, "height" );
    lua_pushnumber( L, setup->fov ); lua_setfield( L, -2, "fov" );
    lua_pushnumber( L, setup->fovViewmodel ); lua_setfield( L, -2, "fovviewmodel" );
    const float aspectScale = 1.3333333730697632f / setup->m_flAspectRatio;
    const float fovUnscaled = 2.0f * RAD2DEG( atanf( tanf( DEG2RAD( setup->fov ) * 0.5f ) * aspectScale ) );
    const float vmFovUnscaled = 2.0f * RAD2DEG( atanf( tanf( DEG2RAD( setup->fovViewmodel ) * 0.5f ) * aspectScale ) );
    lua_pushnumber( L, fovUnscaled ); lua_setfield( L, -2, "fov_unscaled" );
    lua_pushnumber( L, vmFovUnscaled ); lua_setfield( L, -2, "fovviewmodel_unscaled" );
    lua_pushinteger( L, CurrentViewID() ); lua_setfield( L, -2, "viewid" );
    lua_pushnumber( L, setup->zNear ); lua_setfield( L, -2, "znear" );
    lua_pushnumber( L, setup->zFar ); lua_setfield( L, -2, "zfar" );
    lua_pushnumber( L, setup->zNearViewmodel ); lua_setfield( L, -2, "znearviewmodel" );
    lua_pushnumber( L, setup->zFarViewmodel ); lua_setfield( L, -2, "zfarviewmodel" );
    lua_pushboolean( L, setup->m_bDoBloomAndToneMapping ); lua_setfield( L, -2, "bloomtone" );
    lua_pushboolean( L, setup->m_bRenderToSubrectOfLargerScreen ); lua_setfield( L, -2, "subrect" );

    if ( setup->m_bOrtho )
    {
        lua_newtable( L );
        lua_pushnumber( L, setup->m_OrthoLeft ); lua_setfield( L, -2, "left" );
        lua_pushnumber( L, setup->m_OrthoRight ); lua_setfield( L, -2, "right" );
        lua_pushnumber( L, setup->m_OrthoTop ); lua_setfield( L, -2, "top" );
        lua_pushnumber( L, setup->m_OrthoBottom ); lua_setfield( L, -2, "bottom" );
        lua_setfield( L, -2, "ortho" );
    }
    if ( setup->m_bOffCenter )
    {
        lua_newtable( L );
        lua_pushnumber( L, setup->m_flOffCenterLeft ); lua_setfield( L, -2, "left" );
        lua_pushnumber( L, setup->m_flOffCenterRight ); lua_setfield( L, -2, "right" );
        lua_pushnumber( L, setup->m_flOffCenterTop ); lua_setfield( L, -2, "top" );
        lua_pushnumber( L, setup->m_flOffCenterBottom ); lua_setfield( L, -2, "bottom" );
        lua_setfield( L, -2, "offcenter" );
    }
    return 1;
}
LUA_BINDING_END()

// Minifaction and magnification filter stacks
static CUtlStack<int> s_TextureFilterMin;
static CUtlStack<int> s_TextureFilterMag;
static int s_nOPGMLuaRenderTargetDepth = 0;

void OPGM_RecoverLuaRenderTargets()
{
    if ( s_nOPGMLuaRenderTargetDepth == 0 )
        return;

    CMatRenderContextPtr context( materials );
    while ( s_nOPGMLuaRenderTargetDepth > 0 )
    {
        context->Flush( false );
        context->PopRenderTargetAndViewport();
        --s_nOPGMLuaRenderTargetDepth;
    }
    Warning( "Warning! Detected missing render.PopRenderTarget call!\n" );
}

// HL2SB: last material bound by render.SetMaterial, so DrawBeam can pass it
// explicitly to CBeamSegDraw::Start (relying on the bound-material path made
// the Nyan Gun's rainbow tracer invisible).
static IMaterial *g_pHL2SBLastBoundMaterial = NULL;
static IHL2SBBrushMaterialOverride *s_pBrushMaterialOverride = NULL;

void HL2SB_RenderBrushOverrideConnect( CreateInterfaceFn factory )
{
    s_pBrushMaterialOverride = factory ? static_cast<IHL2SBBrushMaterialOverride *>(
        factory( HL2SB_BRUSH_MATERIAL_OVERRIDE_VERSION, NULL ) ) : NULL;
}

// HL2SB: path -> IMaterial cache.  SetMaterial is called every frame from
// ENT:Draw and effect Render; re-resolving through FindMaterialEx each time
// re-ran the PNG-synthesise path mid-render, which is the documented
// "creating materials while drawing crashes" landmine.  Resolve once, reuse.
struct HL2SB_MatCacheEntry_t
{
    IMaterial *pMat;
    bool retained;
};
static CUtlDict<HL2SB_MatCacheEntry_t, unsigned short> s_MatCache;

static void HL2SB_SetLastBoundMaterial( IMaterial *material )
{
    if ( material == g_pHL2SBLastBoundMaterial )
        return;
    if ( material )
        material->IncrementReferenceCount();
    if ( g_pHL2SBLastBoundMaterial )
        g_pHL2SBLastBoundMaterial->DecrementReferenceCount();
    g_pHL2SBLastBoundMaterial = material;
}

class CHL2SBLuaRenderMaterialSystem : public CAutoGameSystem
{
public:
    CHL2SBLuaRenderMaterialSystem() : CAutoGameSystem( "HL2SB Lua render materials" ) {}
    void LevelShutdownPostEntity() override { ReleaseMaterials(); }
    void Shutdown() override { ReleaseMaterials(); }

private:
    static void ReleaseMaterials()
    {
        HL2SB_SetLastBoundMaterial( NULL );
        for ( unsigned short i = s_MatCache.First(); i != s_MatCache.InvalidIndex(); i = s_MatCache.Next( i ) )
        {
            const HL2SB_MatCacheEntry_t &entry = s_MatCache[i];
            if ( entry.retained )
                entry.pMat->DecrementReferenceCount();
        }
        s_MatCache.Purge();
    }
};
static CHL2SBLuaRenderMaterialSystem s_LuaRenderMaterialSystem;

#ifdef GAME_DLL

LUA_BINDING_BEGIN( Renders, SpawnBeam, "library", "Spawns a temporary beam entity to render a beam. The alpha of the color servers as the brightness of it.", "server" )
{
    Vector start = LUA_BINDING_ARGUMENT( luaL_checkvector, 1, "start" );
    Vector end = LUA_BINDING_ARGUMENT( luaL_checkvector, 2, "end" );
    int modelIndex = LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "modelIndex" );
    int haloIndex = LUA_BINDING_ARGUMENT( luaL_checknumber, 4, "haloIndex" );
    unsigned char frameStart = LUA_BINDING_ARGUMENT( luaL_checknumber, 5, "frameStart" );
    unsigned char frameRate = LUA_BINDING_ARGUMENT( luaL_checknumber, 6, "frameRate" );
    float life = LUA_BINDING_ARGUMENT( luaL_checknumber, 7, "life" );
    unsigned char width = LUA_BINDING_ARGUMENT( luaL_checknumber, 8, "width" );
    unsigned char endWidth = LUA_BINDING_ARGUMENT( luaL_checknumber, 9, "endWidth" );
    unsigned char fadeLength = LUA_BINDING_ARGUMENT( luaL_checknumber, 10, "fadeLength" );
    unsigned char noise = LUA_BINDING_ARGUMENT( luaL_checknumber, 11, "noise" );
    lua_Color colorAndBrightness = LUA_BINDING_ARGUMENT( luaL_checkcolor, 12, "colorAndBrightness" );
    unsigned char speed = LUA_BINDING_ARGUMENT( luaL_checknumber, 13, "speed" );

    UTIL_Beam(
        start,
        end,
        modelIndex,
        haloIndex,
        frameStart,
        frameRate,
        life,
        width,
        endWidth,
        fadeLength,
        noise,
        colorAndBrightness.r(),
        colorAndBrightness.g(),
        colorAndBrightness.b(),
        colorAndBrightness.a(),
        speed );

    return 0;
}
LUA_BINDING_END()

#endif

LUA_BINDING_BEGIN( Renders, GetRenderTarget, "library", "Get the currently active render target.", "client" )
{
    CMatRenderContextPtr pRenderContext( materials );
    ITexture *pTexture = pRenderContext->GetRenderTarget();

    // GMod returns no values for the backbuffer rather than wrapping NULL.
    if ( pTexture == NULL )
        return 0;
    lua_pushitexture( L, pTexture );

    return 1;
}
LUA_BINDING_END( "Texture", "The currently active render target texture." )

// render.CreateNamedRenderTarget( name, wide, tall ) -- HL2SB (2026-09-27):
// spawnicon snapshot support.  Creates (or finds -- the create call is
// name-keyed, so repeat calls return the same texture) a 32bpp RGBA render
// target with its own depth surface, so a model can be rendered into it once
// and blitted as a texture forever after, instead of every thumbnail rendering
// its model live every frame.
//
// HL2SB (2026-10-07): call the LEGACY create entry, not the Ex2 variant.  Ex2
// refuses everything outside the material system's batch-allocation window
// ("Tried to create render target outside of ... block", NULL back) -- the
// window is only open while the texture manager bulk-loads, so thumbnails
// silently depended on when the menu first opened.  The legacy entry is the
// documented runtime path for mod code called outside that window (it closes
// the allocation batch itself), which is exactly what a menu opening mid-game
// is.
LUA_BINDING_BEGIN( Renders, CreateNamedRenderTarget, "library", "Creates or finds a named render target texture.", "client" )
{
    const char *pszName = LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "name" );
    int nWide = LUA_BINDING_ARGUMENT( luaL_checkint, 2, "wide" );
    int nTall = LUA_BINDING_ARGUMENT( luaL_checkint, 3, "tall" );

    ITexture *pTexture = materials->CreateNamedRenderTargetTextureEx(
        pszName, nWide, nTall, RT_SIZE_LITERAL, IMAGE_FORMAT_RGBA8888,
        MATERIAL_RT_DEPTH_SEPARATE,
        TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT | TEXTUREFLAGS_NOMIP | TEXTUREFLAGS_NOLOD,
        0 );

    if ( pTexture == NULL )
        lua_pushnil( L );
    else
        lua_pushitexture( L, pTexture );

    return 1;
}
LUA_BINDING_END( "Texture", "The render target texture." )

// render.SetFrameBufferCopyTexture( texture, slot ) -- HL2SB (2026-10-03).
// Registers a texture into the frame-buffer-copy slot that "$basetexture
// _rt_FullFrameFB[N]" materials resolve through AT BIND TIME
// (BindStandardTexture case TEXTURE_FRAME_BUFFER_FULL_TEXTURE_N reads
// m_pCurrentFrameBufferCopyTexture[N]; an unregistered slot binds nothing).
// The reference engine binds these materials directly, but engine code that
// re-registers a slot mid-frame silently redirects every later quad sampling
// the screen copy: view_scene.h UpdateRefractTexture puts the power-of-two
// FB into slot 0, so the halo restore/composite read the post-clear BLACK
// POT copy instead of the captured scene.  The halo module re-asserts its
// registrations after each such call.
LUA_BINDING_BEGIN( Renders, SetFrameBufferCopyTexture, "library", "Registers a texture into a frame-buffer-copy slot.", "client" )
{
    ITexture *pTexture = LUA_BINDING_ARGUMENT( luaL_checkitexture, 1, "texture" );
    int nIndex = (int)LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optnumber, 2, 0, "textureIndex" );

    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->SetFrameBufferCopyTexture( pTexture, nIndex );

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, CopyRenderTargetToTexture, "library", "Copies the currently active Render Target to the specified texture.", "client" )
{
    CMatRenderContextPtr pRenderContext( materials );
    ITexture *pTexture = LUA_BINDING_ARGUMENT( luaL_checkitexture, 1, "texture" );

    // HL2SB (2026-10-03): reference behaviour, reference -- the binding is
    // the plain ONE-ARG engine call.  Source = the CURRENT render target
    // (the backbuffer at PostDrawEffects), source and dest rects NULL =
    // full-surface copy (the SDK body resolves to
    // CopyRenderTargetToTextureEx( pTexture, 0, NULL, NULL ) ->
    // ITextureInternal::CopyFrameBufferToMe( 0, NULL, NULL )).  No rect
    // math, no SetFrameBufferCopyTexture registration -- the reference
    // samples the stored texture through a plain $basetexture, which never
    // consults the frame-buffer-copy slot.  The earlier custom rect-scaling
    // implementation diverged from this and is gone.

    pRenderContext->CopyRenderTargetToTexture( pTexture );

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, CreateRenderTargetTextureEx, "library", "Create a new render target texture.", "client" )
{
    const char *name = LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "name" );
    int width = LUA_BINDING_ARGUMENT( luaL_checknumber, 2, "width" );
    int height = LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "height" );
    int sizeMode = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optnumber, 4, RT_SIZE_DEFAULT, "sizeMode" );
    int depthMode = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optnumber, 5, MATERIAL_RT_DEPTH_SHARED, "depthMode" );
    int textureFlags = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optnumber, 6, TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT, "textureFlags" );
    int renderTargetFlags = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optnumber, 7, 0, "renderTargetFlags" );
    int imageFormat = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optnumber, 8, IMAGE_FORMAT_RGBA8888, "imageFormat" );

    g_pMaterialSystem->OverrideRenderTargetAllocation( true );
    ITexture *pTexture = materials->CreateNamedRenderTargetTextureEx(
        name,
        width,
        height,
        ( RenderTargetSizeMode_t )sizeMode,
        ( ImageFormat )imageFormat,
        ( MaterialRenderTargetDepth_t )depthMode,
        textureFlags,
        renderTargetFlags );
    g_pMaterialSystem->OverrideRenderTargetAllocation( false );

    lua_pushitexture( L, pTexture );

    return 1;
}
LUA_BINDING_END( "Texture", "The created render target texture." )

LUA_BINDING_BEGIN( Renders, CullMode, "library", "Sets the cull mode that decides how back faces are culled when rendering geometry.", "client" )
{
    CMatRenderContextPtr pRenderContext( materials );
    MaterialCullMode_t cullMode = LUA_BINDING_ARGUMENT_ENUM( MaterialCullMode_t, 1, "cullMode" );
    pRenderContext->CullMode( cullMode );

    return 0;
}
LUA_BINDING_END()

static int GetScreenEffectTextureIndex( lua_State *L )
{
    if ( lua_type( L, 1 ) != LUA_TNUMBER )
        return 0;
    const double value = lua_tonumber( L, 1 );
    if ( !( value > -1.0 && value < MAX_FB_TEXTURES ) )
        return -1;
    return static_cast<int>( value );
}

static ITexture *FindScreenEffectTexture( int index )
{
    if ( index < 0 )
        return NULL;
    // The engine creates slots 0 and 1. An optional slot may not exist.
    if ( index < 2 )
        return GetFullFrameFrameBufferTexture( index );
    char name[32];
    V_snprintf( name, sizeof( name ), "_rt_FullFrameFB%d", index );
    return materials->FindTexture( name, TEXTURE_GROUP_RENDER_TARGET, false );
}

LUA_BINDING_BEGIN( Renders, GetScreenEffectTexture, "library", "Get the screen effect texture.", "client" )
{
    // HL2SB (2026-09-24, second pass): hand out the ENGINE'S frame-buffer
    // pair (_rt_FullFrameFB / _rt_FullFrameFB1, MAX_FB_TEXTURES = 4) --
    // exactly what GMod's render.GetScreenEffectTexture returns.  The
    // dedicated _rt_hl2sb_screenfx0/1 targets built on 09-22 sampled BLACK
    // through halo's restore/composite quads: this fork's
    // CopyRenderTargetToTextureEx resolves the framebuffer into a texture's
    // DDR clone (cmatrendercontext.cpp "CopyFrameBufferToMe"), and only a
    // texture REGISTERED via SetFrameBufferCopyTexture -- which is what the
    // view_scene.h UpdateScreenEffectTexture inline does for the engine FB
    // pair, and what nothing ever did for the dedicated RTs -- hands that
    // clone to the sampler.  The 09-22 "self-copy garbage" worry is moot in
    // this arrangement: halo captures with UpdateScreenEffectTexture BEFORE
    // drawing any silhouette, so the FB holds the pre-halo scene and is only
    // sampled after the pass.
    ITexture *texture = FindScreenEffectTexture( GetScreenEffectTextureIndex( L ) );
    if ( IsErrorTexture( texture ) )
        return 0;
    lua_pushitexture( L, texture );
    return 1;
}
LUA_BINDING_END( "Texture", "The screen effect texture." )

// Motion-blur targets use full-frame dimensions and the backbuffer format.
LUA_BINDING_BEGIN( Renders, GetMoBlurTex0, "library", "Get the motion blur render target texture.", "client" )
{
    static ITexture *s_pMoBlurTex0 = NULL;
    if ( s_pMoBlurTex0 == NULL )
    {
        s_pMoBlurTex0 = materials->CreateNamedRenderTargetTextureEx(
            "s_pMoBlurTex0", 256, 256, RT_SIZE_FULL_FRAME_BUFFER, materials->GetBackBufferFormat(),
            MATERIAL_RT_DEPTH_SEPARATE,
            TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT, CREATERENDERTARGETFLAGS_HDR );
        if ( s_pMoBlurTex0 == NULL || s_pMoBlurTex0->IsError() )
        {
            s_pMoBlurTex0 = NULL;
            lua_pushnil( L );
            return 1;
        }
    }
    lua_pushitexture( L, s_pMoBlurTex0 );
    return 1;
}
LUA_BINDING_END( "Texture", "The motion blur texture." )

LUA_BINDING_BEGIN( Renders, GetMoBlurTex1, "library", "Get the second motion blur render target texture.", "client" )
{
    static ITexture *s_pMoBlurTex1 = NULL;
    if ( !s_pMoBlurTex1 )
    {
        s_pMoBlurTex1 = materials->CreateNamedRenderTargetTextureEx(
            "s_pMoBlurTex1", 256, 256, RT_SIZE_FULL_FRAME_BUFFER, materials->GetBackBufferFormat(),
            MATERIAL_RT_DEPTH_SEPARATE,
            TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT, CREATERENDERTARGETFLAGS_HDR );
        if ( !s_pMoBlurTex1 || s_pMoBlurTex1->IsError() )
        {
            s_pMoBlurTex1 = NULL;
            lua_pushnil( L );
            return 1;
        }
    }
    lua_pushitexture( L, s_pMoBlurTex1 );
    return 1;
}
LUA_BINDING_END( "Texture", "The second motion blur texture." )

LUA_BINDING_BEGIN( Renders, Spin, "library", "Presents the current frame and begins another.", "client" )
{
    materials->EndFrame();
    materials->SwapBuffers();
    RopeManager()->OnRenderStart();
#if defined( _WIN32 )
    MSG message;
    while ( PeekMessage( &message, NULL, 0, 0, PM_REMOVE ) )
    {
        TranslateMessage( &message );
        DispatchMessage( &message );
    }
#endif
    materials->BeginFrame( gpGlobals->frametime );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, GetResolvedFullFrameDepth, "library", "Returns the resolved full-frame depth texture.", "client" )
{
    ITexture *pTexture = materials->FindTexture( "_rt_ResolvedFullFrameDepth", TEXTURE_GROUP_RENDER_TARGET, true, NULL );
    lua_pushitexture( L, pTexture );
    return 1;
}
LUA_BINDING_END( "Texture", "The resolved full-frame depth texture." )

LUA_BINDING_BEGIN( Renders, EnableClipping, "library", "Enable or disable clipping, returns the previous state.", "client" )
{
    CMatRenderContextPtr pRenderContext( materials );
    // Reference behaviour: the engine's EnableClipping returns
    // the PREVIOUS clipping state and that value is pushed -- First Person
    // Body saves it around its clip plane and restores it afterwards.
    bool bPrevious = pRenderContext->EnableClipping( LUA_BINDING_ARGUMENT( lua_toboolean, 1, "isEnabled" ) );
    lua_pushboolean( L, bPrevious );
    return 1;
}
LUA_BINDING_END( "boolean", "The previous clipping state." )

// Legacy alias kept for content that predates the GMod name.
LUA_BINDING_BEGIN( Renders, SetClippingEnabled, "library", "Set the clipping enabled.", "client" )
{
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->EnableClipping( LUA_BINDING_ARGUMENT( lua_toboolean, 1, "isEnabled" ) );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, GetColorModulation, "library", "Get the color modulation.", "client" )
{
    float flColor[3] = { 1.0f, 1.0f, 1.0f };

    // IVRenderView carries the modulation query (IMatRenderContext in this
    // fork does not expose a getter).
    render->GetColorModulation( flColor );
    lua_pushnumber( L, flColor[0] );
    lua_pushnumber( L, flColor[1] );
    lua_pushnumber( L, flColor[2] );
    return 3;
}
LUA_BINDING_END( "number, number, number", "The r, g, b modulation." )

LUA_BINDING_BEGIN( Renders, GetBlend, "library", "Get the alpha blend.", "client" )
{
    lua_pushnumber( L, render->GetBlend() );
    return 1;
}
LUA_BINDING_END( "number", "The alpha blend." )

LUA_BINDING_BEGIN( Renders, UpdateScreenEffectTexture, "library", "Update the screen effect texture.", "client" )
{
    const int index = GetScreenEffectTextureIndex( L );
    if ( IsErrorTexture( FindScreenEffectTexture( index ) ) )
        return 0;

    // HL2SB (2026-10-03): optional bDestFullScreen (arg 2).  The engine's own
    // screen-effect consumers (DoImageSpaceMotionBlur and the bloom composite
    // in viewpostprocess.cpp) pass true so the copy uses a NULL dest rect and
    // "_rt_FullFrameFB is always 100% filled"; modules/halo.lua passes it too.
    const bool bDestFullScreen = luaL_optboolean( L, 2, 0 ) != 0;

    const CViewSetup *pViewSetup = view->GetViewSetup();
    int x = pViewSetup->x;
    int y = pViewSetup->y;
    int width = pViewSetup->width;
    int height = pViewSetup->height;
    {
        CMatRenderContextPtr context( materials );
        if ( context->GetRenderTarget() )
        {
            // A nested scene can restore its outer view while Lua still draws
            // into the scope's render target. Copy from its active viewport.
            context->GetViewport( x, y, width, height );
            int targetWidth, targetHeight;
            context->GetRenderTargetDimensions( targetWidth, targetHeight );
            if ( x < 0 || y < 0 || x >= targetWidth || y >= targetHeight )
                return 0;
            width = MIN( width, targetWidth - x );
            height = MIN( height, targetHeight - y );
            if ( width <= 0 || height <= 0 )
                return 0;
        }
    }

    UpdateScreenEffectTexture( index, x, y, width, height, bDestFullScreen );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, UpdatePowerOfTwoTexture, "library", "Copies the current view into the power-of-two frame buffer.", "client" )
{
    UpdateRefractTexture();
    lua_pushitexture( L, GetPowerOfTwoFrameBufferTexture() );
    return 1;
}
LUA_BINDING_END( "Texture", "The power-of-two frame buffer texture." )

// HL2SB GMod compat: render.UpdateRefractTexture() -- wiki: "Pretty much alias
// of render.UpdatePowerOfTwoTexture but does not return the texture."  The
// Nuke Pack's blastwave effect calls it before drawing refract sprites.
LUA_BINDING_BEGIN( Renders, UpdateRefractTexture, "library", "Updates the refract texture.", "client" )
{
    UpdateRefractTexture();
    return 0;
}
LUA_BINDING_END()

// HL2SB (2026-09-26): GMod's Material():SetTexture/SetString/SetFloat.  The
// GMod post-process stack (halo's pp/copy, pp/add; bloom's pp/blurx) retargets
// material variables at draw time; this fork's Lua Material() is a plain table
// (gmod_surface.lua), so the writes land through this library call.  GMod's
// halo pipeline is dead without it -- mat_Copy:SetTexture("$basetexture", rt)
// silently did nothing and the restore/composite quads sampled stale textures.
LUA_BINDING_BEGIN( Renders, MaterialSetVar, "library", "Sets a material variable (texture, number or string).", "client" )
{
    const char *pszPath = LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "materialPath" );
    const char *pszVar = LUA_BINDING_ARGUMENT( luaL_checkstring, 2, "varName" );

    IMaterial *pMaterial = materials->FindMaterial( pszPath, TEXTURE_GROUP_CLIENT_EFFECTS );
    if ( pMaterial == NULL || pMaterial->IsErrorMaterial() )
        return 0;

    bool bFound = false;
    IMaterialVar *pVar = pMaterial->FindVar( pszVar, &bFound );
    if ( !bFound || pVar == NULL )
        return 0;

    int iType = lua_type( L, 3 );
    if ( iType == LUA_TNUMBER )
    {
        pVar->SetFloatValue( ( float )lua_tonumber( L, 3 ) );
    }
    else if ( iType == LUA_TSTRING )
    {
        pVar->SetStringValue( lua_tostring( L, 3 ) );
    }
    else if ( iType == LUA_TUSERDATA )
    {
        ITexture *pTexture = luaL_checkitexture( L, 3 );
        if ( pTexture != NULL )
            pVar->SetTextureValue( pTexture );
    }

    return 0;
}
LUA_BINDING_END()

// GMod queries the active shader feature level, which can be restricted by
// the material system configuration even with the same graphics device.
LUA_BINDING_BEGIN( Renders, GetDXLevel, "library", "Returns the active DirectX support level.", "client" )
{
    const int level = g_pMaterialSystemHardwareConfig ? g_pMaterialSystemHardwareConfig->GetDXSupportLevel() : 90;
    lua_pushinteger( L, level );
    return 1;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, PushView3D, "library", "Push a 3D view.", "client" )
{
    CViewSetup playerView = *view->GetPlayerViewSetup();

    Vector origin = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optvector, 1, &playerView.origin, "origin" );
    QAngle angles = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optangle, 2, &playerView.angles, "angles" );
    float fov = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optnumber, 3, playerView.fov, "fov" );
    int x = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optnumber, 4, playerView.x, "x" );
    int y = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optnumber, 5, playerView.y, "y" );
    int width = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optnumber, 6, playerView.width, "width" );
    int height = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optnumber, 7, playerView.height, "height" );
    float zNear = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optnumber, 8, playerView.zNear, "zNear" );
    float zFar = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optnumber, 9, playerView.zFar, "zFar" );

    CViewSetup viewSetup( playerView );
    viewSetup.origin = origin;
    viewSetup.angles = angles;
    viewSetup.fov = fov;
    viewSetup.x = x;
    viewSetup.y = y;
    viewSetup.width = width;
    viewSetup.height = height;
    viewSetup.zNear = zNear;
    viewSetup.zFar = zFar;

    /*
    ** HL2SB: the view setup above is copied from the PLAYER's, and that one carries the
    ** SCREEN's aspect ratio in m_flAspectRatio (1920/1280 = 1.5 in game).
    **
    ** CRender::Push3DView prefers that field over the rect when it builds the projection
    ** (engine/gl_rmain.cpp:552-556) and MatrixBuildPerspectiveX makes the vertical FOV
    ** `fovX` scaled by 1/aspect (public/mathlib/vmatrix.h:2027-2028).  A vgui subrect
    ** therefore inherited the screen's proportions and both symptoms of the player model
    ** preview follow (2026-09-17 screenshot): the model came out squashed sideways and
    ** cropped top-to-bottom - a 72-unit model in a 765x984 pane asking for FOV ~37 (which
    ** the engine turned into a ~25 degree vertical lens instead of ~46).
    **
    ** GMod's cam.Start3D() lets the rect decide the aspect; 0 is exactly that, because
    ** ComputeViewMatrices then derives it from width/height (gl_rmain.cpp:553-555).
    */
    viewSetup.m_flAspectRatio = 0.0f;

    render->Push3DView( viewSetup, 0, NULL, view->GetFrustum() );

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, PopView3D, "library", "Pop a 3D view.", "client" )
{
    render->PopView( view->GetFrustum() );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, PushView2D, "library", "Push a 2D view.", "client" )
{
    CViewSetup viewSetup = *view->GetPlayerViewSetup();
    render->Push2DView( viewSetup, 0, NULL, view->GetFrustum() );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, PopView2D, "library", "Pop a 2D view.", "client" )
{
    render->PopView( view->GetFrustum() );
    return 0;
}
LUA_BINDING_END()

// HL2SB: the material render.SetMaterial last bound -- DrawScreenQuad draws it
// (this render context has no GetBoundMaterial).  Defined here so the
// DrawScreenQuad binding below sees it; SetMaterial (further down) writes it.

LUA_BINDING_BEGIN( Renders, DrawLine, "library", "Draws a line in 3D space.", "client" )
{
    const Vector start = luaL_checkvector( L, 1 );
    const Vector end = luaL_checkvector( L, 2 );
    const lua_Color color = luaL_checkcolor( L, 3 );
    const bool writeDepth = lua_toboolean( L, 4 ) != 0;
    RenderLine( start, end, Color( color.r(), color.g(), color.b(), color.a() ), writeDepth );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, DrawBox, "library", "Draws an oriented box with the current material.", "client" )
{
    const Vector origin = luaL_checkvector( L, 1 );
    const QAngle angles = luaL_checkangle( L, 2 );
    const Vector mins = luaL_checkvector( L, 3 );
    const Vector maxs = luaL_checkvector( L, 4 );
    const lua_Color color = luaL_optcolor( L, 5, Color( 255, 255, 255, 255 ) );
    if ( g_pHL2SBLastBoundMaterial )
        RenderBox( origin, angles, mins, maxs,
            Color( color.r(), color.g(), color.b(), color.a() ), g_pHL2SBLastBoundMaterial, false );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, DrawSphere, "library", "Draws a sphere with the current material.", "client" )
{
    const Vector origin = luaL_checkvector( L, 1 );
    const float radius = (float)luaL_checknumber( L, 2 );
    const double longitude = luaL_checknumber( L, 3 );
    const double latitude = luaL_checknumber( L, 4 );
    const lua_Color color = luaL_optcolor( L, 5, Color( 255, 255, 255, 255 ) );
    if ( !g_pHL2SBLastBoundMaterial || !origin.IsValid() || !IsFinite( radius ) )
        return 0;

    // RenderSphere closes the seam with an extra column and uses 16-bit indices.
    if ( !( longitude >= 1 && longitude < 65536 && latitude >= 2 && latitude < 65536 ) )
        return 0;
    const int columns = (int)longitude + 1;
    const int rows = (int)latitude;
    CMatRenderContextPtr context( materials );
    if ( 2LL * columns * (rows - 1) > context->GetMaxVerticesToRender( g_pHL2SBLastBoundMaterial ) ||
         2LL * (columns + 1) * (rows - 1) > context->GetMaxIndicesToRender() )
        return 0;
    RenderSphere( origin, radius, columns, rows,
        Color( color.r(), color.g(), color.b(), color.a() ), g_pHL2SBLastBoundMaterial );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, DrawWireframeBox, "library", "Draws a wireframe box in 3D space.", "client" )
{
    const Vector origin = luaL_checkvector( L, 1 );
    const QAngle angles = luaL_checkangle( L, 2 );
    const Vector mins = luaL_checkvector( L, 3 );
    const Vector maxs = luaL_checkvector( L, 4 );
    const lua_Color color = luaL_optcolor( L, 5, Color( 255, 255, 255, 255 ) );
    const bool writeZ = lua_toboolean( L, 6 ) != 0;
    RenderWireframeBox( origin, angles, mins, maxs,
        Color( color.r(), color.g(), color.b(), color.a() ), writeZ );
    return 0;
}
LUA_BINDING_END()

// The client render extension replaces SupportsHDR after the native library loads.
LUA_BINDING_BEGIN( Renders, SupportsHDR, "library", "Returns whether the hardware supports HDR.", "client" )
{
    lua_pushboolean( L, g_pMaterialSystemHardwareConfig &&
        g_pMaterialSystemHardwareConfig->GetHardwareHDRType() != HDR_TYPE_NONE );
    return 1;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, GetHDREnabled, "library", "Returns whether HDR is currently enabled.", "client" )
{
    lua_pushboolean( L, g_pMaterialSystemHardwareConfig &&
        g_pMaterialSystemHardwareConfig->GetHDREnabled() );
    return 1;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SupportsPixelShaders_1_4, "library", "Queries pixel shader 1.4 support.", "client" )
{
    lua_pushboolean( L, g_pMaterialSystemHardwareConfig &&
        g_pMaterialSystemHardwareConfig->SupportsPixelShaders_1_4() );
    return 1;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SupportsPixelShaders_2_0, "library", "Queries pixel shader 2.0 support.", "client" )
{
    lua_pushboolean( L, g_pMaterialSystemHardwareConfig &&
        g_pMaterialSystemHardwareConfig->SupportsPixelShaders_2_0() );
    return 1;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SupportsVertexShaders_2_0, "library", "Queries vertex shader 2.0 support.", "client" )
{
    lua_pushboolean( L, g_pMaterialSystemHardwareConfig &&
        g_pMaterialSystemHardwareConfig->SupportsVertexShaders_2_0() );
    return 1;
}
LUA_BINDING_END()

static bool HL2SB_TryRenderInteger( double number, int &result );
static int HL2SB_CheckRenderInteger( lua_State *L, int index );

static ITexture *OPGM_GetNamedLuaRenderTarget( const char *name, int width, int height,
    RenderTargetSizeMode_t sizeMode, ImageFormat format, MaterialRenderTargetDepth_t depthMode,
    unsigned int textureFlags, unsigned int targetFlags )
{
    if ( !name[0] )
        return NULL;

    // The engine allocation entry point can replace a loaded texture in-place.
    // The Lua factories reuse a previously created render target by name.
    if ( materials->IsTextureLoaded( name ) )
    {
        ITexture *existing = materials->FindTexture( name, TEXTURE_GROUP_RENDER_TARGET, false );
        return existing && !existing->IsError() && existing->IsRenderTarget() ? existing : NULL;
    }

    if ( ( sizeMode == RT_SIZE_NO_CHANGE && ( width <= 0 || height <= 0 ) ) ||
         ( textureFlags & ( TEXTUREFLAGS_PROCEDURAL | TEXTUREFLAGS_ENVMAP ) ) )
        return NULL;

    return materials->CreateNamedRenderTargetTextureEx( name, width, height, sizeMode,
        format, depthMode, textureFlags, targetFlags );
}

static int luasrc_GetRenderTarget( lua_State *L )
{
    const char *name = luaL_checkstring( L, 1 );
    const int width = HL2SB_CheckRenderInteger( L, 2 );
    const int height = HL2SB_CheckRenderInteger( L, 3 );
    ITexture *texture = OPGM_GetNamedLuaRenderTarget(
        name, width, height, RT_SIZE_NO_CHANGE, materials->GetBackBufferFormat(),
        MATERIAL_RT_DEPTH_SEPARATE, TEXTUREFLAGS_TRILINEAR | TEXTUREFLAGS_NOMIP, 0 );
    if ( !texture || texture->IsError() ) return 0;
    lua_pushitexture( L, texture );
    return 1;
}

static int luasrc_GetRenderTargetEx( lua_State *L )
{
    const char *name = luaL_checkstring( L, 1 );
    const int width = HL2SB_CheckRenderInteger( L, 2 );
    const int height = HL2SB_CheckRenderInteger( L, 3 );
    const int sizeMode = clamp( HL2SB_CheckRenderInteger( L, 4 ), 0, 9 );
    const int depthMode = clamp( HL2SB_CheckRenderInteger( L, 5 ), 0, 3 );
    const int textureFlags = HL2SB_CheckRenderInteger( L, 6 );
    const int targetFlags = HL2SB_CheckRenderInteger( L, 7 );
    const int format = HL2SB_CheckRenderInteger( L, 8 );
    if ( format < -1 || format >= NUM_IMAGE_FORMATS )
        return 0;

    ITexture *texture = OPGM_GetNamedLuaRenderTarget(
        name, width, height, (RenderTargetSizeMode_t)sizeMode,
        format == -1 ? materials->GetBackBufferFormat() : (ImageFormat)format,
        (MaterialRenderTargetDepth_t)depthMode, textureFlags, targetFlags );
    if ( !texture || texture->IsError() ) return 0;
    lua_pushitexture( L, texture );
    return 1;
}

//-----------------------------------------------------------------------------
// HL2SB (2026-09-22): the primitives GMod's halo.lua and the client render.lua
// shim need.  The shim's load gate is render.GetAmbientLightColor -- without
// it the whole file returned early and cam.Start2D/3D, the STENCIL_* aliases
// and render.BlurRenderTarget never existed, which is why the (already ported)
// modules/halo.lua was dead on arrival.
//-----------------------------------------------------------------------------

// render.GetAmbientLightColor() -> Color
LUA_BINDING_BEGIN( Renders, GetAmbientLightColor, "library", "Returns the ambient light color at the origin of the map.", "client" )
{
    Vector vecLight = engine->GetLightForPoint( Vector( 0, 0, 0 ), false );
    lua_Color clr( (unsigned char)clamp( (int)( vecLight.x * 255.0f ), 0, 255 ),
                   (unsigned char)clamp( (int)( vecLight.y * 255.0f ), 0, 255 ),
                   (unsigned char)clamp( (int)( vecLight.z * 255.0f ), 0, 255 ),
                   255 );
    lua_pushcolor( L, clr );
    return 1;
}
LUA_BINDING_END()

// render.Clear( r, g, b, a, clearDepth = false, clearStencil = false )
LUA_BINDING_BEGIN( Renders, Clear, "library", "Clears the current render target with the given color.", "client" )
{
    color32 clr;
    clr.r = (unsigned char)(int)luaL_checknumber( L, 1 );
    clr.g = (unsigned char)(int)luaL_checknumber( L, 2 );
    clr.b = (unsigned char)(int)luaL_checknumber( L, 3 );
    clr.a = (unsigned char)(int)luaL_checknumber( L, 4 );
    bool bClearDepth = lua_toboolean( L, 5 ) != 0;
    bool bClearStencil = lua_toboolean( L, 6 ) != 0;

    CMatRenderContextPtr pRenderContext( materials );

    pRenderContext->ClearColor4ub( clr.r, clr.g, clr.b, clr.a );
    pRenderContext->ClearBuffers( true, bClearDepth, bClearStencil );

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SetRenderTarget, "library", "Sets the render target to draw into.", "client" )
{
    ITexture **texture = (ITexture **)luaL_testudata( L, 1, LUA_ITEXTUREMETANAME );
    CMatRenderContextPtr pRenderContext( materials );
    // Submit pending draws to the outgoing target before switching.
    pRenderContext->Flush( false );
    pRenderContext->SetRenderTarget( texture ? *texture : NULL );
    return 0;
}
LUA_BINDING_END()

// render.PushRenderTarget( texture [, x, y, w, h] ) / render.PopRenderTarget()
LUA_BINDING_BEGIN( Renders, OverrideBlend, "library", "Overrides color and alpha blending.", "client" )
{
    CMatRenderContextPtr context( materials );
    context->OverrideBlendColor( false, true, -1, -1, -1 );
    context->OverrideBlendAlpha( false, true, -1, -1, -1 );
    if ( lua_toboolean( L, 1 ) )
    {
        const int count = lua_gettop( L );
        context->OverrideBlendColor( true, count > 1, (int)lua_tonumber( L, 2 ), (int)lua_tonumber( L, 3 ), (int)lua_tonumber( L, 4 ) );
        context->OverrideBlendAlpha( true, count > 4, (int)lua_tonumber( L, 5 ), (int)lua_tonumber( L, 6 ), (int)lua_tonumber( L, 7 ) );
    }
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, OverrideAlphaWriteEnable, "library", "Overrides alpha writes for rendering.", "client" )
{
    const bool enable = lua_toboolean( L, 1 ) != 0;
    const bool write = lua_toboolean( L, 2 ) != 0;
    CMatRenderContextPtr context( materials );
    context->OverrideAlphaWriteEnable( enable, write );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, OverrideColorWriteEnable, "library", "Overrides color writes for rendering.", "client" )
{
    const bool enable = lua_toboolean( L, 1 ) != 0;
    const bool write = lua_toboolean( L, 2 ) != 0;
    CMatRenderContextPtr context( materials );
    context->OverrideColorWriteEnable( enable, write );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, ComputePixelDiameterOfSphere, "library", "Computes the screen diameter of a sphere.", "client" )
{
    const Vector position = luaL_checkvector( L, 1 );
    const float radius = (float)luaL_checknumber( L, 2 );
    CMatRenderContextPtr context( materials );
    lua_pushnumber( L, context->ComputePixelDiameterOfSphere( position, radius ) );
    return 1;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, UpdateFullScreenDepthTexture, "library", "Updates the full-screen depth texture.", "client" )
{
    UpdateFullScreenDepthTexture();
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, OverrideDepthEnable, "library", "Overrides depth testing.", "client" )
{
    const bool enable = lua_toboolean( L, 1 ) != 0;
    const bool depth = lua_toboolean( L, 2 ) != 0;
    CMatRenderContextPtr context( materials );
    context->OverrideDepthEnable( enable, depth );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SetLightingMode, "library", "Sets the fixed lighting mode.", "client" )
{
    const double number = luaL_checknumber( L, 1 );
    const int value = ( number > -2147483649.0 && number < 2147483648.0 )
        ? (int)number : (-2147483647 - 1);
    const int mode = value < 0 ? 0 : ( value > 2 ? 2 : value );
    CMatRenderContextPtr context( materials );
    context->SetIntRenderingParameter( INT_RENDERPARM_ENABLE_FIXED_LIGHTING, mode );
    return 0;
}
LUA_BINDING_END()

static bool OPGM_ReadRenderViewport( lua_State *L, int first, int &x, int &y, int &width, int &height )
{
    const double left = luaL_checknumber( L, first );
    const double top = luaL_checknumber( L, first + 1 );
    const double wide = luaL_checknumber( L, first + 2 );
    const double tall = luaL_checknumber( L, first + 3 );
    // The native viewport uses full target bounds if either size is negative.
    // Failed x86 size conversions select that path through the negative sentinel.
    if ( !HL2SB_TryRenderInteger( wide, width ) )
        width = -1;
    if ( !HL2SB_TryRenderInteger( tall, height ) )
        height = -1;
    if ( width < 0 || height < 0 )
    {
        x = y = 0;
        return true;
    }
    // Backends take unsigned viewport origins, so a failed conversion must
    // not submit the integer sentinel as a device coordinate.
    return HL2SB_TryRenderInteger( left, x ) && HL2SB_TryRenderInteger( top, y );
}

LUA_BINDING_BEGIN( Renders, SetViewPort, "library", "Sets the current render viewport.", "client" )
{
    int x, y, width, height;
    if ( !OPGM_ReadRenderViewport( L, 1, x, y, width, height ) )
        return 0;
    CMatRenderContextPtr context( materials );
    context->Viewport( x, y, width, height );
    return 0;
}
LUA_BINDING_END()

static bool HL2SB_TryRenderInteger( double number, int &result )
{
    // GMod truncates toward zero. Reject values outside the integer range
    // after truncation before asking C++ to perform the conversion.
    if ( !( number > -2147483649.0 && number < 2147483648.0 ) )
        return false;
    result = static_cast<int>( number );
    return true;
}

static int HL2SB_CheckRenderInteger( lua_State *L, int index )
{
    int result = 0;
    if ( !HL2SB_TryRenderInteger( luaL_checknumber( L, index ), result ) )
        luaL_argerror( L, index, "number is out of integer range" );
    return result;
}

LUA_BINDING_BEGIN( Renders, PushRenderTarget, "library", "Pushes a render target and viewport for rendering.", "client" )
{
    ITexture **texture = (ITexture **)luaL_testudata( L, 1, LUA_ITEXTUREMETANAME );
    ITexture *pTexture = texture ? *texture : NULL;
    int nX, nY, nW, nH;
    const bool bExplicitViewport = lua_type( L, 2 ) == LUA_TNUMBER &&
        OPGM_ReadRenderViewport( L, 2, nX, nY, nW, nH );
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->Flush( false );
    if ( bExplicitViewport )
    {
        pRenderContext->PushRenderTargetAndViewport( pTexture, nX, nY, nW, nH );
    }
    else
    {
        pRenderContext->PushRenderTargetAndViewport( pTexture );
    }
    ++s_nOPGMLuaRenderTargetDepth;
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, PopRenderTarget, "library", "Pops a render target pushed with PushRenderTarget.", "client" )
{
    if ( s_nOPGMLuaRenderTargetDepth == 0 )
    {
        Warning( "render.PopRenderTarget underflow\n" );
        return 0;
    }
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->Flush( false );
    pRenderContext->PopRenderTargetAndViewport();
    --s_nOPGMLuaRenderTargetDepth;
    return 0;
}
LUA_BINDING_END()

static void HL2SB_CaptureWrite(void *context, void *data, int size)
{
    static_cast<CUtlBuffer *>(context)->Put(data, size);
}

static char s_SavePreviewPath[MAX_PATH];

void HL2SB_QueueSavePreview( const char *path )
{
    Q_strncpy( s_SavePreviewPath, path, sizeof(s_SavePreviewPath) );
}

void HL2SB_CaptureSavePreview()
{
    if ( !s_SavePreviewPath[0] ) return;
    char path[MAX_PATH];
    Q_strncpy( path, s_SavePreviewPath, sizeof(path) );
    s_SavePreviewPath[0] = 0;
    CMatRenderContextPtr context( materials );
    int width, height;
    context->GetRenderTargetDimensions( width, height );
    if ( width <= 0 || height <= 0 || width > 8192 || height > 8192 ) return;
    CUtlVector<unsigned char> pixels;
    pixels.SetCount( width * height * 3 );
    context->ReadPixels( 0, 0, width, height, pixels.Base(), IMAGE_FORMAT_RGB888 );
    CUtlBuffer jpeg;
    if ( !stbi_write_jpg_to_func( HL2SB_CaptureWrite, &jpeg, width, height, 3, pixels.Base(), 85 ) ||
         !filesystem->WriteFile( path, "MOD", jpeg ) )
        Warning( "Unable to write save preview %s\n", path );
}

static void HL2SB_ApplyModelLighting();

bool HL2SB_RenderSpawnIcon(C_BaseAnimating *entity, const CViewSetup &camera,
    int width, int height, const Vector *lightbox, CUtlBuffer &png, CUtlVector<unsigned char> &pixels)
{
    char targetName[64];
    Q_snprintf(targetName, sizeof(targetName), "_rt_spawnicon_%ix%i", width, height);
    ITexture *target = materials->CreateNamedRenderTargetTextureEx(targetName, width, height,
        RT_SIZE_LITERAL, IMAGE_FORMAT_RGBA8888, MATERIAL_RT_DEPTH_SEPARATE,
        TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT | TEXTUREFLAGS_NOMIP | TEXTUREFLAGS_NOLOD, 0);
    if (!target) return false;
    CMatRenderContextPtr context(materials);
    IMatRenderContextInternal *internal = static_cast<IMatRenderContextInternal *>(context.operator->());
    int depthAlpha = internal->GetIntRenderingParameter(INT_RENDERPARM_WRITE_DEPTH_TO_DESTALPHA);
    Vector toneMap = context->GetToneMappingScaleLinear();
    float modulation[3]; render->GetColorModulation(modulation);
    float blend = render->GetBlend();
    Vector4D lighting[6];
    for (int i = 0; i < 6; ++i) lighting[i].Init(0.2f, 0.2f, 0.2f, 1);
    lighting[0].Init(1.3f, 1.3f, 1.3f, 1);
    lighting[4].Init(2.3f, 2.3f, 2.3f, 1);
    lighting[5].Init(0.1f, 0.1f, 0.1f, 1);
    if (lightbox)
        for (int i = 0; i < 6; ++i) lighting[i].Init(lightbox[i].x, lightbox[i].y, lightbox[i].z, 1);
    context->PushRenderTargetAndViewport(target, 0, 0, width, height);
    context->SetIntRenderingParameter(INT_RENDERPARM_WRITE_DEPTH_TO_DESTALPHA, 0);
    context->OverrideAlphaWriteEnable(true, true);
    context->ClearColor4ub(0, 0, 0, 0);
    context->ClearBuffers(true, true, false);
    context->SetToneMappingScaleLinear(Vector(1, 1, 1));
    context->SetAmbientLightCube(lighting);
    g_pStudioRender->SetAmbientLightColors(lighting);
    g_pStudioRender->SetLocalLights(0, NULL);
    modelrender->SuppressEngineLighting(true);
    render->Push3DView(camera, 0, NULL, view->GetFrustum());
    const float white[3] = {1, 1, 1};
    render->SetColorModulation(white);
    render->SetBlend(1);
    entity->DrawModel(STUDIO_RENDER);
    render->PopView(view->GetFrustum());
    pixels.SetCount(width * height * 4);
    context->ReadPixels(0, 0, width, height, pixels.Base(), IMAGE_FORMAT_RGBA8888);
    modelrender->SuppressEngineLighting(false);
    render->SetColorModulation(modulation);
    render->SetBlend(blend);
    context->SetToneMappingScaleLinear(toneMap);
    context->SetIntRenderingParameter(INT_RENDERPARM_WRITE_DEPTH_TO_DESTALPHA, depthAlpha);
    context->OverrideAlphaWriteEnable(false, true);
    context->PopRenderTargetAndViewport();
    HL2SB_ApplyModelLighting();
    return stbi_write_png_to_func(HL2SB_CaptureWrite, &png, width, height, 4,
        pixels.Base(), width * 4) != 0;
}

// GMod's RenderCaptureData integer fields accept numbers and truncate them.
// A non-number field uses its default instead of raising a Lua type error.
static int HL2SB_CaptureIntField( lua_State *L, const char *name, int fallback )
{
    lua_getfield( L, 1, name );
    int value = fallback;
    if ( lua_type( L, -1 ) == LUA_TNUMBER )
    {
        if ( !HL2SB_TryRenderInteger( lua_tonumber( L, -1 ), value ) )
            value = -2147483647 - 1;
    }
    lua_pop( L, 1 );
    return value;
}

LUA_BINDING_BEGIN( Renders, Capture, "library", "Captures a render target rectangle as PNG or JPEG data.", "client" )
{
    luaL_checktype(L, 1, LUA_TTABLE);
    CMatRenderContextPtr context(materials);
    int targetWidth = 0;
    int targetHeight = 0;
    context->GetRenderTargetDimensions(targetWidth, targetHeight);
    lua_getfield(L, 1, "format");
    const char *format = luaL_optstring(L, -1, "jpg");
    bool png = !Q_stricmp(format, "png");
    bool jpeg = !Q_stricmp(format, "jpg") || !Q_stricmp(format, "jpeg");
    lua_pop(L, 1);
    if (!png && !jpeg) return luaL_error(L, "render.Capture: unsupported image format");
    const int x = HL2SB_CaptureIntField( L, "x", 0 );
    const int y = HL2SB_CaptureIntField( L, "y", 0 );
    const int width = HL2SB_CaptureIntField( L, "w", 512 );
    const int height = HL2SB_CaptureIntField( L, "h", 512 );
    const int quality = clamp( HL2SB_CaptureIntField( L, "quality", 90 ), 1, 100 );
    lua_getfield(L, 1, "alpha"); bool alpha = png && (lua_isnil(L, -1) || lua_toboolean(L, -1)); lua_pop(L, 1);
    if (x < 0 || y < 0 || width < 1 || height < 1 || width > 8192 || height > 8192 ||
        targetWidth < width || targetHeight < height ||
        x > targetWidth - width || y > targetHeight - height) {
        lua_pushnil(L);
        return 1;
    }
    int channels = alpha ? 4 : 3;
    CUtlVector<unsigned char> pixels;
    pixels.SetCount(width * height * channels);
    IHL2SBPixelReadback *pReadback = static_cast<IHL2SBPixelReadback *>(
        materials->QueryInterface( HL2SB_MATERIAL_PIXEL_READBACK_VERSION ) );
    if ( !pReadback || !pReadback->ReadPixelsWithStatus( x, y, width, height, pixels.Base(),
        alpha ? IMAGE_FORMAT_RGBA8888 : IMAGE_FORMAT_RGB888 ) )
    {
        lua_pushnil( L );
        return 1;
    }
    CUtlBuffer output;
    int written = png ? stbi_write_png_to_func(HL2SB_CaptureWrite, &output, width, height, channels, pixels.Base(), width * channels) :
        stbi_write_jpg_to_func(HL2SB_CaptureWrite, &output, width, height, channels, pixels.Base(), quality);
    if (written) lua_pushlstring(L, static_cast<const char *>(output.Base()), output.TellPut());
    else lua_pushnil(L);
    return 1;
}
LUA_BINDING_END()

struct HL2SBCapturedPixel
{
    unsigned char rgba[4];
};
static_assert( sizeof( HL2SBCapturedPixel ) == 4, "RGBA8888 requires four contiguous bytes" );

static CUtlVector<HL2SBCapturedPixel> s_CapturedPixels;
static int s_CapturedWidth = 0;
static int s_CapturedHeight = 0;

LUA_BINDING_BEGIN( Renders, CapturePixels, "library", "Captures the current render target for pixel reads.", "client" )
{
    CMatRenderContextPtr context( materials );
    int width = 0, height = 0;
    context->GetRenderTargetDimensions( width, height );
    if ( width <= 0 || height <= 0 || width > 8192 || height > 8192 )
    {
        s_CapturedPixels.RemoveAll();
        s_CapturedWidth = s_CapturedHeight = 0;
        return 0;
    }
    s_CapturedWidth = width;
    s_CapturedHeight = height;
    s_CapturedPixels.SetCount( width * height );
    // Readback failure must not expose an old or uninitialized pixel to Lua.
    const HL2SBCapturedPixel black = {{ 0, 0, 0, 255 }};
    std::fill_n( s_CapturedPixels.Base(), s_CapturedPixels.Count(), black );
    context->ReadPixels( 0, 0, width, height,
        reinterpret_cast<unsigned char *>( s_CapturedPixels.Base() ), IMAGE_FORMAT_RGBA8888 );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, ReadPixel, "library", "Reads a pixel from the last capture.", "client" )
{
    const double inputX = luaL_checknumber( L, 1 );
    const double inputY = luaL_checknumber( L, 2 );
    int x, y;
    if ( !HL2SB_TryRenderInteger( inputX, x ) || !HL2SB_TryRenderInteger( inputY, y ) ||
        x < 0 || y < 0 || x >= s_CapturedWidth || y >= s_CapturedHeight || s_CapturedPixels.Count() == 0 )
    {
        lua_pushinteger( L, 0 ); lua_pushinteger( L, 0 ); lua_pushinteger( L, 0 );
        return 3;
    }
    const unsigned char *pixel = s_CapturedPixels[ y * s_CapturedWidth + x ].rgba;
    for ( int i = 0; i < 4; ++i ) lua_pushinteger( L, pixel[i] );
    return 4;
}
LUA_BINDING_END()

// render.GetSuperFPTex() / render.GetSuperFPTex2() -- GMod's portal-view
// render targets. They use full-frame sizing and floating-point pixels.
static ITexture *HL2SB_GetSuperFPTex( int nIndex )
{
    static ITexture *s_pSuperFPTex[ 2 ] = { NULL, NULL };
    if ( s_pSuperFPTex[ nIndex ] == NULL )
    {
        if ( !g_pMaterialSystemHardwareConfig || g_pMaterialSystemHardwareConfig->GetDXSupportLevel() < 90 )
            return NULL;
        s_pSuperFPTex[ nIndex ] = materials->CreateNamedRenderTargetTextureEx(
            nIndex == 0 ? "__rt_SuperTexture1" : "__rt_SuperTexture2",
            512, 512, RT_SIZE_FULL_FRAME_BUFFER, IMAGE_FORMAT_RGBA16161616F,
            MATERIAL_RT_DEPTH_SHARED, TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT,
            CREATERENDERTARGETFLAGS_HDR );
        if ( s_pSuperFPTex[ nIndex ] && s_pSuperFPTex[ nIndex ]->IsError() )
            s_pSuperFPTex[ nIndex ] = NULL;
    }
    return s_pSuperFPTex[ nIndex ];
}

LUA_BINDING_BEGIN( Renders, GetSuperFPTex, "library", "Returns the first SuperFP render target texture.", "client" )
{
    ITexture *pTexture = HL2SB_GetSuperFPTex( 0 );
    if ( pTexture == NULL )
        lua_pushnil( L );
    else
        lua_pushitexture( L, pTexture );
    return 1;
}
LUA_BINDING_END( "Texture", "The SuperFP render target texture." )

LUA_BINDING_BEGIN( Renders, GetSuperFPTex2, "library", "Returns the second SuperFP render target texture.", "client" )
{
    ITexture *pTexture = HL2SB_GetSuperFPTex( 1 );
    if ( pTexture == NULL )
        lua_pushnil( L );
    else
        lua_pushitexture( L, pTexture );
    return 1;
}
LUA_BINDING_END( "Texture", "The second SuperFP render target texture." )

// render.DrawScreenQuad() -- one quad over the current viewport with the
// material set by render.SetMaterial.
LUA_BINDING_BEGIN( Renders, DrawScreenQuad, "library", "Draws a fullscreen quad with the currently bound material.", "client" )
{
    CMatRenderContextPtr pRenderContext( materials );
    IMaterial *pMaterial = g_pHL2SBLastBoundMaterial;
    if ( pMaterial == NULL )
    {
        Warning( "render.DrawScreenQuad - No Material!\n" );
        return 0;
    }

    int nWide, nTall;
    pRenderContext->GetRenderTargetDimensions( nWide, nTall );
    if ( nWide <= 0 || nTall <= 0 )
        return 0;

    // GMod draws over the current target's full dimensions and restores the
    // previous viewport afterwards. Blur passes may alternate target sizes.
    ITexture *pTarget = pRenderContext->GetRenderTarget();
    CViewSetup view2D;
    view2D.x = view2D.y = 0;
    view2D.width = nWide;
    view2D.height = nTall;
    render->Push2DView( view2D, 0, pTarget, view->GetFrustum() );
    pRenderContext->Flush( false );
    pRenderContext->Bind( pMaterial );

    float flHalfPixel = 0.5f;
    if ( pTarget != NULL && pTarget->GetActualWidth() > 1 )
        flHalfPixel *= (float)nWide / (float)( pTarget->GetActualWidth() - 1 );

    const float positions[4][2] = {
        { -flHalfPixel, -flHalfPixel },
        { nWide - flHalfPixel, -flHalfPixel },
        { nWide - flHalfPixel, nTall - flHalfPixel },
        { -flHalfPixel, nTall - flHalfPixel }
    };
    const float texcoords[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    IMesh *pMesh = pRenderContext->GetDynamicMesh( true );
    CMeshBuilder meshBuilder;
    meshBuilder.Begin( pMesh, MATERIAL_QUADS, 1 );
    for ( int i = 0; i < 4; ++i )
    {
        meshBuilder.Position3f( positions[i][0], positions[i][1], 0 );
        meshBuilder.Color4ub( 255, 255, 255, 255 );
        meshBuilder.TexCoord2f( 0, texcoords[i][0], texcoords[i][1] );
        meshBuilder.AdvanceVertex();
    }
    meshBuilder.End();
    pMesh->Draw();
    pRenderContext->Flush( false );
    render->PopView( view->GetFrustum() );
    return 0;
}
LUA_BINDING_END()

// render.DrawScreenQuadEx( x, y, w, h ) -- GMod's bounded sibling of
// DrawScreenQuad: the material set by render.SetMaterial is drawn over an
// arbitrary screen rectangle instead of the whole viewport.  The NVG addon's
// chromatic-aberration pass feeds each color channel a slightly different
// rectangle (fractional offsets), hence the texcoords below.
LUA_BINDING_BEGIN( Renders, DrawScreenQuadEx, "library", "Draws a textured screen rectangle with the currently bound material.", "client" )
{
    int nX = LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "x" );
    int nY = LUA_BINDING_ARGUMENT( luaL_checknumber, 2, "y" );
    int nWide = LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "wide" );
    int nTall = LUA_BINDING_ARGUMENT( luaL_checknumber, 4, "tall" );

    CMatRenderContextPtr pRenderContext( materials );
    IMaterial *pMaterial = g_pHL2SBLastBoundMaterial;
    if ( pMaterial == NULL || pMaterial->IsErrorMaterial() )
        return luaL_error( L, "render.DrawScreenQuadEx: no material bound (call render.SetMaterial first)" );

    // HL2SB (2026-10-12): DrawScreenSpaceRectangle's s0/t0..s1/t1 arguments
    // are SOURCE-TEXTURE TEXEL coordinates, not normalized UVs -- see
    // tier2/renderutils.cpp: the endpoints get shifted half a texel towards
    // texel centres and are then divided by the texture size.  The reference
    // engine's DrawScreenQuadEx puts normalized 0..1 texcoords on its quad
    // directly; passing 0,0,1,1 here instead parked the whole quad on a
    // one-texel-wide sliver out of the top-left corner of the bound texture
    // and smeared it across the rectangle, so the NVG addon's chromatic
    // aberration pass warped the picture instead of fringeing it.  The range
    // 0..(nWide-1) makes the texel-per-pixel factor exactly 1, so the
    // endpoints land on UV 0 and 1 whatever the real texture size is --
    // same convention as the engine's own callers (morph.cpp,
    // sys_getmodes.cpp), and equivalent to the reference quad's texcoords.
    // HL2SB GMod compat (2026-10-13): same MODEL-leg bracket as
    // render.DrawScreenQuad above -- DrawScreenSpaceRectangle covers VIEW and
    // PROJECTION internally, the reference engine's quad core also resets the
    // model matrix around every quad.
    pRenderContext->MatrixMode( MATERIAL_MODEL );
    pRenderContext->PushMatrix();
    pRenderContext->LoadIdentity();

    pRenderContext->DrawScreenSpaceRectangle( pMaterial, nX, nY, nWide, nTall,
                                              0.0f, 0.0f,
                                              (float)( nWide - 1 ), (float)( nTall - 1 ),
                                              nWide, nTall );

    pRenderContext->MatrixMode( MATERIAL_MODEL );
    pRenderContext->PopMatrix();
    return 0;
}
LUA_BINDING_END()

static float OPGM_ReadRenderViewNumber( lua_State *L, int iTable, const char *pszKey, float flDefault )
{
    lua_getfield( L, iTable, pszKey );
    const float flValue = lua_type( L, -1 ) == LUA_TNUMBER ? (float)lua_tonumber( L, -1 ) : flDefault;
    lua_pop( L, 1 );
    return flValue;
}

static int OPGM_ReadRenderViewCoordinate( lua_State *L, const char *pszKey, int iDefault )
{
    const float flValue = OPGM_ReadRenderViewNumber( L, 1, pszKey, (float)iDefault );
    int iValue = iDefault;
    HL2SB_TryRenderInteger( flValue, iValue );
    return iValue;
}

// render.RenderView( viewData ) -- GMod's recursive scene render: runs a full
// world/entity draw into the CURRENT render target from inside a hook.  The
// portalgun renders each portal's view into its own render target with this
// (SetRenderTarget -> Clear -> RenderView -> UpdateScreenEffectTexture).
// Fields, GMod wiki: origin, angles, x, y, w, h, fov, znear, zfar, aspect,
// drawviewmodel, drawhud, dopostprocess, drawmonitors, bloomtone, and ortho
// (table with left/top/right/bottom). Camera fields inherit the current view.
LUA_BINDING_BEGIN( Renders, RenderView, "library", "Renders a scene view into the current render target.", "client" )
{
    if ( lua_isnoneornil( L, 1 ) )
    {
        lua_settop( L, 1 );
        lua_newtable( L );
        lua_replace( L, 1 );
    }
    luaL_checktype( L, 1, LUA_TTABLE );

    CViewSetup viewSetup;
    viewSetup.fov = 90.0f;
    viewSetup.zNear = 4.0f;
    viewSetup.zFar = 3000.0f;
    viewSetup.x = 0;
    viewSetup.y = 0;
    viewSetup.width = 640;
    viewSetup.height = 480;

    const CViewSetup *pCurrent = view->GetViewSetup();
    if ( pCurrent != NULL )
    {
        viewSetup = *pCurrent;
    }
    else
    {
        engine->GetScreenSize( viewSetup.width, viewSetup.height );
        viewSetup.origin = vec3_origin;
        viewSetup.angles = vec3_angle;
    }

    lua_getfield( L, 1, "origin" );
    if ( !lua_isnil( L, -1 ) )
        viewSetup.origin = luaL_checkvector( L, -1 );
    lua_pop( L, 1 );

    lua_getfield( L, 1, "angles" );
    if ( !lua_isnil( L, -1 ) )
        viewSetup.angles = luaL_checkangle( L, -1 );
    lua_pop( L, 1 );

    viewSetup.x = OPGM_ReadRenderViewCoordinate( L, "x", viewSetup.x );
    viewSetup.y = OPGM_ReadRenderViewCoordinate( L, "y", viewSetup.y );
    viewSetup.width = OPGM_ReadRenderViewCoordinate( L, "w", viewSetup.width );
    viewSetup.height = OPGM_ReadRenderViewCoordinate( L, "h", viewSetup.height );

    viewSetup.fov = OPGM_ReadRenderViewNumber( L, 1, "fov", viewSetup.fov );
    viewSetup.zNear = OPGM_ReadRenderViewNumber( L, 1, "znear", viewSetup.zNear );
    viewSetup.zFar = OPGM_ReadRenderViewNumber( L, 1, "zfar", viewSetup.zFar );

    viewSetup.m_flAspectRatio = engine->GetScreenAspectRatio();
    if ( !( viewSetup.m_flAspectRatio > 0.0f ) && viewSetup.height > 0 )
        viewSetup.m_flAspectRatio = (float)viewSetup.width / (float)viewSetup.height;
    viewSetup.m_flAspectRatio = OPGM_ReadRenderViewNumber( L, 1, "aspect", viewSetup.m_flAspectRatio );
    // The reference reads the legacy alias after aspect, so it takes precedence.
    viewSetup.m_flAspectRatio = OPGM_ReadRenderViewNumber( L, 1, "aspectratio", viewSetup.m_flAspectRatio );
    viewSetup.fovViewmodel = OPGM_ReadRenderViewNumber( L, 1, "viewmodelfov", viewSetup.fovViewmodel );
    viewSetup.zNearViewmodel = OPGM_ReadRenderViewNumber( L, 1, "znearviewmodel", viewSetup.zNearViewmodel );
    viewSetup.zFarViewmodel = OPGM_ReadRenderViewNumber( L, 1, "zfarviewmodel", viewSetup.zFarViewmodel );

    lua_getfield( L, 1, "offcenter" );
    const bool bOffCenter = lua_istable( L, -1 ) && viewSetup.width > 0 && viewSetup.height > 0;
    if ( bOffCenter )
    {
        const float flWidth = (float)viewSetup.width;
        const float flHeight = (float)viewSetup.height;
        const float flLeft = viewSetup.m_bOffCenter ? viewSetup.m_flOffCenterLeft : 0.0f;
        const float flRight = viewSetup.m_bOffCenter ? viewSetup.m_flOffCenterRight : flWidth;
        const float flTop = viewSetup.m_bOffCenter ? viewSetup.m_flOffCenterTop : flHeight;
        const float flBottom = viewSetup.m_bOffCenter ? viewSetup.m_flOffCenterBottom : 0.0f;
        viewSetup.m_flOffCenterLeft = OPGM_ReadRenderViewNumber( L, -1, "left", flLeft ) / flWidth;
        viewSetup.m_flOffCenterRight = OPGM_ReadRenderViewNumber( L, -1, "right", flRight ) / flWidth;
        viewSetup.m_flOffCenterTop = OPGM_ReadRenderViewNumber( L, -1, "top", flTop ) / flHeight;
        viewSetup.m_flOffCenterBottom = OPGM_ReadRenderViewNumber( L, -1, "bottom", flBottom ) / flHeight;
    }
    viewSetup.m_bOffCenter = bOffCenter;
    lua_pop( L, 1 );

    lua_getfield( L, 1, "ortho" );
    const bool bOrthoTable = lua_istable( L, -1 );
    const bool bLegacyOrtho = lua_isboolean( L, -1 ) && lua_toboolean( L, -1 );
    if ( bOrthoTable || bLegacyOrtho )
    {
        const int iOrthoTable = bOrthoTable ? -1 : 1;
        const float flLeft = viewSetup.m_bOrtho ? viewSetup.m_OrthoLeft : 0.0f;
        const float flRight = viewSetup.m_bOrtho ? viewSetup.m_OrthoRight : 0.0f;
        const float flTop = viewSetup.m_bOrtho ? viewSetup.m_OrthoTop : 0.0f;
        const float flBottom = viewSetup.m_bOrtho ? viewSetup.m_OrthoBottom : 0.0f;
        viewSetup.m_OrthoLeft = OPGM_ReadRenderViewNumber( L, iOrthoTable, bOrthoTable ? "left" : "ortholeft", flLeft );
        viewSetup.m_OrthoRight = OPGM_ReadRenderViewNumber( L, iOrthoTable, bOrthoTable ? "right" : "orthoright", flRight );
        viewSetup.m_OrthoTop = OPGM_ReadRenderViewNumber( L, iOrthoTable, bOrthoTable ? "top" : "orthotop", flTop );
        viewSetup.m_OrthoBottom = OPGM_ReadRenderViewNumber( L, iOrthoTable, bOrthoTable ? "bottom" : "orthobottom", flBottom );
    }
    viewSetup.m_bOrtho = bOrthoTable || bLegacyOrtho;
    lua_pop( L, 1 );

    lua_getfield( L, 1, "drawviewmodel" );
    const bool bDrawViewModel = !lua_isboolean( L, -1 ) || lua_toboolean( L, -1 );
    lua_pop( L, 1 );

    lua_getfield( L, 1, "drawhud" );
    const bool bDrawHud = lua_isboolean( L, -1 ) && lua_toboolean( L, -1 );
    lua_pop( L, 1 );

    lua_getfield( L, 1, "drawviewer" );
    const bool bForceDrawViewer = lua_isboolean( L, -1 ) && lua_toboolean( L, -1 );
    lua_pop( L, 1 );

    lua_getfield( L, 1, "dopostprocess" );
    const bool bDoPostProcess = lua_isboolean( L, -1 ) && lua_toboolean( L, -1 );
    lua_pop( L, 1 );

    lua_getfield( L, 1, "drawmonitors" );
    const bool bDrawMonitors = lua_isboolean( L, -1 ) && lua_toboolean( L, -1 );
    lua_pop( L, 1 );

    lua_getfield( L, 1, "bloomtone" );
    viewSetup.m_bDoBloomAndToneMapping = !lua_isboolean( L, -1 ) || lua_toboolean( L, -1 );
    lua_pop( L, 1 );

    viewSetup.m_bRenderToSubrectOfLargerScreen =
        ( viewSetup.x != 0 || viewSetup.y != 0 ||
          viewSetup.width != ScreenWidth() || viewSetup.height != ScreenHeight() );

    // The main frame dispatches RenderScene before the native RenderView.
    // A view requested from Lua must not consume that hook's dispatch.
    int whatToDraw = RENDERVIEW_SUPPRESSRENDERSCENE;
    if ( bDrawViewModel )
        whatToDraw |= RENDERVIEW_DRAWVIEWMODEL;
    if ( bDrawHud )
        whatToDraw |= RENDERVIEW_DRAWHUD;
    if ( !bDoPostProcess )
        whatToDraw |= RENDERVIEW_SUPPRESSPOSTPROCESSING;
    if ( !bDrawMonitors )
        whatToDraw |= RENDERVIEW_SUPPRESSMONITORRENDERING;

    lua_getfield( L, 1, "viewid" );
    int iViewID = VIEW_MAIN;
    if ( lua_type( L, -1 ) == LUA_TNUMBER )
        HL2SB_TryRenderInteger( lua_tonumber( L, -1 ), iViewID );
    lua_pop( L, 1 );
    const view_id_t viewID = (view_id_t)clamp( iViewID, (int)VIEW_MAIN, (int)OPGM_VIEW_LUA_MAX );

    extern bool HL2SB_GetLuaViewDrawViewer();
    extern void HL2SB_SetLuaViewDrawViewer( bool bSet );
    extern void HL2SB_ResetDrawLocalPlayerCache();
    const bool bPrevDrawViewer = HL2SB_GetLuaViewDrawViewer();
    if ( bForceDrawViewer )
        HL2SB_SetLuaViewDrawViewer( true );
    HL2SB_ResetDrawLocalPlayerCache();
    CViewRender::GetMainView()->OPGM_RenderViewWithID( viewSetup,
        VIEW_CLEAR_COLOR | VIEW_CLEAR_DEPTH | VIEW_CLEAR_STENCIL, whatToDraw, viewID );
    if ( bForceDrawViewer )
        HL2SB_SetLuaViewDrawViewer( bPrevDrawViewer );
    HL2SB_ResetDrawLocalPlayerCache();
    return 0;
}
LUA_BINDING_END()

// render.DrawScreenQuadWithTexture( texture, materialName ) -- finds the REAL
// IMaterial (bypassing the Lua Material() stub wrapper, which cannot touch
// material vars and broke halo's scene-restore/composite steps), drives its
// $basetexture var, and draws one fullscreen quad with it.
LUA_BINDING_BEGIN( Renders, DrawScreenQuadWithTexture, "library", "Draws a fullscreen quad of the texture through the named material.", "client" )
{
    ITexture *pTexture = LUA_BINDING_ARGUMENT( luaL_checkitexture, 1, "texture" );
    const char *pszMaterial = luaL_checkstring( L, 2 );

    IMaterial *pMaterial = materials->FindMaterial( pszMaterial, TEXTURE_GROUP_CLIENT_EFFECTS );
    if ( pMaterial == NULL || pMaterial->IsErrorMaterial() )
        return luaL_error( L, "render.DrawScreenQuadWithTexture: material '%s' not found", pszMaterial );

    bool bFound = false;
    IMaterialVar *pBaseTexture = pMaterial->FindVar( "$basetexture", &bFound, false );
    if ( !bFound || pBaseTexture == NULL )
        return luaL_error( L, "render.DrawScreenQuadWithTexture: material '%s' has no $basetexture", pszMaterial );
    pBaseTexture->SetTextureValue( pTexture );

    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->Bind( pMaterial );

    // HL2SB GMod compat (2026-10-13): MODEL-leg bracket, same as
    // render.DrawScreenQuad above.
    pRenderContext->MatrixMode( MATERIAL_MODEL );
    pRenderContext->PushMatrix();
    pRenderContext->LoadIdentity();

    pRenderContext->DrawScreenSpaceQuad( pMaterial );

    pRenderContext->MatrixMode( MATERIAL_MODEL );
    pRenderContext->PopMatrix();
    return 0;
}
LUA_BINDING_END()

// render.CopyFrameToTexture( texture ) -- copies the CURRENT FRAME into the
// given render target texture, using the same call the engine's own freeze
// frame uses (CopyRenderTargetToTextureEx with the view rect).  The plain
// CopyRenderTargetToTexture binding produced BLACK in this DX9 layer, which
// is what black-screened halo's scene-restore step.
LUA_BINDING_BEGIN( Renders, CopyFrameToTexture, "library", "Copies the current frame into the given texture.", "client" )
{
    ITexture *pTexture = LUA_BINDING_ARGUMENT( luaL_checkitexture, 1, "texture" );

    CViewSetup playerView = *view->GetPlayerViewSetup();
    Rect_t rect;
    rect.x = playerView.x;
    rect.y = playerView.y;
    rect.width = playerView.width;
    rect.height = playerView.height;

    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->CopyRenderTargetToTextureEx( pTexture, 0, &rect, &rect );

    return 0;
}
LUA_BINDING_END()

// render.GetBloomTex0() / GetBloomTex1() -> Texture
LUA_BINDING_BEGIN( Renders, GetBloomTex0, "library", "Returns the bloom render target texture.", "client" )
{
    lua_pushitexture( L, materials->FindTexture( "_rt_Bloom0", TEXTURE_GROUP_RENDER_TARGET ) );
    return 1;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, GetBloomTex1, "library", "Returns the bloom render target texture.", "client" )
{
    lua_pushitexture( L, materials->FindTexture( "_rt_Bloom1", TEXTURE_GROUP_RENDER_TARGET ) );
    return 1;
}
LUA_BINDING_END()

// render.BlurRenderTarget is implemented in lua/includes/extensions/client/render.lua
// using the pp/blurx and pp/blury shaders.

// render.ModelMaterialOverride( IMaterial|nil ) -- forces the material onto
// every DrawModel until cleared with nil.  The stable halo technique: draw the
// entity tinted with an additive flat material on top of its normal pass.
LUA_BINDING_BEGIN( Renders, ModelMaterialOverride, "library", "Forces a material onto all model rendering (nil clears).", "client" )
{
    if ( lua_isnoneornil( L, 1 ) )
    {
        modelrender->ForcedMaterialOverride( NULL );
        return 0;
    }

    IMaterial *pMaterial = NULL;
    if ( luaL_testudata( L, 1, LUA_MATERIALLIBNAME ) != NULL )
    {
        pMaterial = luaL_checkmaterial( L, 1 );
    }
    else if ( lua_type( L, 1 ) == LUA_TTABLE || lua_type( L, 1 ) == LUA_TSTRING )
    {
        // GMod parity with render.SetMaterial: accept Material() proxies/paths.
        const char *pszName = NULL;
        if ( lua_type( L, 1 ) == LUA_TSTRING )
        {
            pszName = lua_tostring( L, 1 );
        }
        else
        {
            lua_getfield( L, 1, "__path" );
            if ( lua_type( L, -1 ) == LUA_TSTRING )
                pszName = lua_tostring( L, -1 );
            // Keep the result on the stack while pszName is in use.
        }
        if ( pszName != NULL && pszName[0] != '\0' )
            pMaterial = materials->FindMaterial( pszName, TEXTURE_GROUP_CLIENT_EFFECTS, false );
    }

    if ( pMaterial == NULL || pMaterial->IsErrorMaterial() )
        return luaL_error( L, "render.ModelMaterialOverride: material expected" );

    modelrender->ForcedMaterialOverride( pMaterial );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, MaterialOverride, "library", "Overrides the material for model rendering (nil clears).", "client" )
    return Renders_ModelMaterialOverride( L );
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, MaterialOverrideByIndex, "library", "Overrides a model material by index.", "client" )
{
    IHL2SBStudioMaterialOverride *overrides = g_pStudioRender
        ? static_cast<IHL2SBStudioMaterialOverride *>( g_pStudioRender->QueryInterface( HL2SB_STUDIO_MATERIAL_OVERRIDE_VERSION ) ) : NULL;
    if ( !overrides ) return luaL_error( L, "indexed studio material overrides are unavailable" );
    if ( lua_type( L, 1 ) != LUA_TNUMBER )
    {
        overrides->ClearMaterialOverridesByIndex();
        return 0;
    }
    const double number = lua_tonumber( L, 1 );
    const int index = ( number > -2147483649.0 && number < 2147483648.0 )
        ? (int)number : (-2147483647 - 1);
    IMaterial *material = luaL_testudata( L, 2, LUA_MATERIALLIBNAME ) ? luaL_checkmaterial( L, 2 ) : NULL;
    overrides->SetMaterialOverrideByIndex( index, material );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, BrushMaterialOverride, "library", "Overrides brush rendering materials.", "client" )
{
    if ( !s_pBrushMaterialOverride ) return luaL_error( L, "brush material override is unavailable" );
    IMaterial *material = luaL_testudata( L, 1, LUA_MATERIALLIBNAME ) ? luaL_checkmaterial( L, 1 ) : NULL;
    s_pBrushMaterialOverride->SetBrushMaterialOverride( material );
    return 0;
}
LUA_BINDING_END()

//-----------------------------------------------------------------------------
// HL2SB GMod compat: the cam library.  cam.Start( {type="3D"/"2D", ...} )
// mirrors the table API the content render.lua shim builds on top of.
//
// The "2D" type brackets the matrices using the CURRENT viewport.  It must
// establish a pixel-space projection even outside HUD painting, while keeping
// the caller's render target and viewport (including toolgun-sized targets).
//-----------------------------------------------------------------------------

static int s_nCam2DDepth = 0;   // open cam.Start2D without a matching cam.End
static int s_nCamViewDepth = 0; // 3D views pushed through cam.Start
static int s_nCam3D2DDepth = 0; // independent 3D2D model scopes
static int s_nOPGMCamOrthoDepth = 0;
enum LuaCameraScope { LUA_CAMERA_2D, LUA_CAMERA_3D, LUA_CAMERA_3D2D, LUA_CAMERA_MODEL_MATRIX, LUA_CAMERA_ORTHO };
static CUtlVector<LuaCameraScope> s_LuaCameraScopes;

static void HL2SB_ForgetLuaCameraScope( LuaCameraScope scope )
{
  for ( int i = s_LuaCameraScopes.Count() - 1; i >= 0; --i )
  {
    if ( s_LuaCameraScopes[i] == scope )
    {
      s_LuaCameraScopes.Remove( i );
      break;
    }
  }
}

static IHL2SBCameraSurfacePaint *HL2SB_GetCameraSurfacePaint()
{
  return g_pMatSystemSurface ? static_cast<IHL2SBCameraSurfacePaint *>(
      g_pMatSystemSurface->QueryInterface( HL2SB_CAMERA_SURFACE_PAINT_VERSION ) ) : NULL;
}

static void HL2SB_PushCam2D()
{
  CMatRenderContextPtr pRenderContext( materials );
  int x, y, width, height;
  pRenderContext->GetViewport( x, y, width, height );

  // Flush the outer panel's text before switching to the 2D camera matrices.
  if ( IHL2SBCameraSurfacePaint *paint = HL2SB_GetCameraSurfacePaint() )
    paint->PushCameraPaint( width, height );

  pRenderContext->MatrixMode( MATERIAL_PROJECTION );
  pRenderContext->PushMatrix();
  pRenderContext->LoadIdentity();
  pRenderContext->Scale( 1.0f, -1.0f, 1.0f );
  pRenderContext->Ortho( 0.5, 0.5, width + 0.5, height + 0.5, -1.0, 1.0 );

  pRenderContext->MatrixMode( MATERIAL_MODEL );
  pRenderContext->PushMatrix();
  pRenderContext->LoadIdentity();

  pRenderContext->MatrixMode( MATERIAL_VIEW );
  pRenderContext->PushMatrix();
  pRenderContext->LoadIdentity();
}

static void HL2SB_PopCam2D()
{
  if ( IHL2SBCameraSurfacePaint *paint = HL2SB_GetCameraSurfacePaint() )
    paint->PopCameraPaint();

  CMatRenderContextPtr pRenderContext( materials );
  pRenderContext->MatrixMode( MATERIAL_PROJECTION );
  pRenderContext->PopMatrix();
  pRenderContext->MatrixMode( MATERIAL_MODEL );
  pRenderContext->PopMatrix();
  pRenderContext->MatrixMode( MATERIAL_VIEW );
  pRenderContext->PopMatrix();
}

static void OPGM_ReadCamViewportField( lua_State *L, const char *name, int &value )
{
  lua_getfield( L, 1, name );
  if ( lua_type( L, -1 ) == LUA_TNUMBER )
  {
    const double number = lua_tonumber( L, -1 );
    int pixel;
    if ( HL2SB_TryRenderInteger( number, pixel ) )
      HL2SB_TryRenderInteger( static_cast<float>( number ), value );
  }
  lua_pop( L, 1 );
}

static int cam_Start (lua_State *L) {
  luaL_checktype( L, 1, LUA_TTABLE );

  lua_getfield( L, 1, "type" );
  const bool bTwoDimensional = lua_type( L, -1 ) == LUA_TSTRING && lua_tostring( L, -1 )[0] == '2';
  lua_pop( L, 1 );

  if ( bTwoDimensional )
  {
    HL2SB_PushCam2D();
    s_nCam2DDepth++;
    s_LuaCameraScopes.AddToTail( LUA_CAMERA_2D );
    return 0;
  }

  // Reuse the active render view, including camera overrides and its aspect.
  CViewSetup viewSetup( *view->GetViewSetup() );

  lua_getfield( L, 1, "origin" );
  if ( !lua_isnil( L, -1 ) ) viewSetup.origin = luaL_checkvector( L, -1 );
  lua_pop( L, 1 );

  lua_getfield( L, 1, "angles" );
  if ( !lua_isnil( L, -1 ) ) viewSetup.angles = luaL_checkangle( L, -1 );
  lua_pop( L, 1 );

  viewSetup.fov = OPGM_ReadRenderViewNumber( L, 1, "fov", viewSetup.fov );
  OPGM_ReadCamViewportField( L, "x", viewSetup.x );
  OPGM_ReadCamViewportField( L, "y", viewSetup.y );
  OPGM_ReadCamViewportField( L, "w", viewSetup.width );
  OPGM_ReadCamViewportField( L, "h", viewSetup.height );
  viewSetup.m_flAspectRatio = OPGM_ReadRenderViewNumber( L, 1, "aspect", viewSetup.m_flAspectRatio );
  viewSetup.zNear = OPGM_ReadRenderViewNumber( L, 1, "znear", viewSetup.zNear );
  viewSetup.zFar = OPGM_ReadRenderViewNumber( L, 1, "zfar", viewSetup.zFar );

  lua_getfield( L, 1, "subrect" );
  const bool bSubrect = viewSetup.x != 0 || viewSetup.y != 0 ||
                        viewSetup.width != ScreenWidth() || viewSetup.height != ScreenHeight();
  viewSetup.m_bRenderToSubrectOfLargerScreen = lua_isboolean( L, -1 ) ? lua_toboolean( L, -1 ) != 0 : bSubrect;
  lua_pop( L, 1 );

  lua_getfield( L, 1, "offcenter" );
  const bool bOffCenter = lua_istable( L, -1 ) && viewSetup.width > 0 && viewSetup.height > 0;
  if ( bOffCenter )
  {
    const float width = static_cast<float>( viewSetup.width );
    const float height = static_cast<float>( viewSetup.height );
    const bool bPreviousOffCenter = viewSetup.m_bOffCenter;
    const float invWidth = 1.0f / width;
    const float invHeight = 1.0f / height;
    viewSetup.m_flOffCenterLeft = OPGM_ReadRenderViewNumber( L, -1, "left", bPreviousOffCenter ? viewSetup.m_flOffCenterLeft : 0.0f ) * invWidth;
    viewSetup.m_flOffCenterRight = OPGM_ReadRenderViewNumber( L, -1, "right", bPreviousOffCenter ? viewSetup.m_flOffCenterRight : width ) * invWidth;
    viewSetup.m_flOffCenterBottom = OPGM_ReadRenderViewNumber( L, -1, "bottom", bPreviousOffCenter ? viewSetup.m_flOffCenterBottom : 0.0f ) * invHeight;
    viewSetup.m_flOffCenterTop = OPGM_ReadRenderViewNumber( L, -1, "top", bPreviousOffCenter ? viewSetup.m_flOffCenterTop : height ) * invHeight;
  }
  lua_pop( L, 1 );
  viewSetup.m_bOffCenter = bOffCenter;

  lua_getfield( L, 1, "ortho" );
  const bool bOrtho = lua_istable( L, -1 );
  if ( bOrtho )
  {
    const bool bPreviousOrtho = viewSetup.m_bOrtho;
    viewSetup.m_OrthoLeft = OPGM_ReadRenderViewNumber( L, -1, "left", bPreviousOrtho ? viewSetup.m_OrthoLeft : 0.0f );
    viewSetup.m_OrthoRight = OPGM_ReadRenderViewNumber( L, -1, "right", bPreviousOrtho ? viewSetup.m_OrthoRight : 0.0f );
    viewSetup.m_OrthoTop = OPGM_ReadRenderViewNumber( L, -1, "top", bPreviousOrtho ? viewSetup.m_OrthoTop : 0.0f );
    viewSetup.m_OrthoBottom = OPGM_ReadRenderViewNumber( L, -1, "bottom", bPreviousOrtho ? viewSetup.m_OrthoBottom : 0.0f );
  }
  lua_pop( L, 1 );
  viewSetup.m_bOrtho = bOrtho;

  render->Push3DView( viewSetup, 0, NULL, view->GetFrustum() );
  s_nCamViewDepth++;
  s_LuaCameraScopes.AddToTail( LUA_CAMERA_3D );
  return 0;
}

// The three closers are separate functions, GMod's shape: an unbalanced closer
// must only affect its OWN kind.  A single generic closer that consults the 2D
// depth first would let one skipped cam.End2D (any Lua error between a Start2D
// and its End2D) swallow every later cam.End3D - the 3D views would never pop
// and the whole frame renders black.
static int cam_End2D (lua_State *L) {
  if ( s_nCam2DDepth <= 0 )
    return luaL_error( L, "cam.End2D underflow" );
  s_nCam2DDepth--;
  HL2SB_ForgetLuaCameraScope( LUA_CAMERA_2D );
  HL2SB_PopCam2D();
  return 0;
}

static int cam_End3D (lua_State *L) {
  if ( s_nCamViewDepth <= 0 )
    return luaL_error( L, "cam.End3D underflow" );
  s_nCamViewDepth--;
  HL2SB_ForgetLuaCameraScope( LUA_CAMERA_3D );
  render->PopView( view->GetFrustum() );
  return 0;
}

static int cam_End (lua_State *L) {
  if ( s_nCamViewDepth <= 0 )
    return luaL_error( L, "cam.End underflow" );
  return cam_End3D( L );
}

static int OPGM_CamStartOrthoView( lua_State *L )
{
  const float left = luaL_checknumber( L, 1 );
  const float top = luaL_checknumber( L, 2 );
  const float right = luaL_checknumber( L, 3 );
  const float bottom = luaL_checknumber( L, 4 );

  CMatRenderContextPtr context( materials );
  context->MatrixMode( MATERIAL_PROJECTION );
  context->PushMatrix();
  context->LoadIdentity();
  context->Scale( 1.0f, -1.0f, 1.0f );
  context->Ortho( left, top, right, bottom, -99999.0, 99999.0 );
  ++s_nOPGMCamOrthoDepth;
  s_LuaCameraScopes.AddToTail( LUA_CAMERA_ORTHO );
  return 0;
}

static int OPGM_CamEndOrthoView( lua_State *L )
{
  if ( s_nOPGMCamOrthoDepth <= 0 )
    return luaL_error( L, "cam.EndOrthoView underflow" );

  CMatRenderContextPtr context( materials );
  context->MatrixMode( MATERIAL_PROJECTION );
  context->PopMatrix();
  --s_nOPGMCamOrthoDepth;
  HL2SB_ForgetLuaCameraScope( LUA_CAMERA_ORTHO );
  return 0;
}

static int OPGM_CamGetProjectionMatrix( lua_State *L )
{
  CMatRenderContextPtr context( materials );
  VMatrix matrix;
  context->GetMatrix( MATERIAL_PROJECTION, &matrix );
  lua_pushvmatrix( L, matrix );
  return 1;
}

static int OPGM_CamGetViewMatrix( lua_State *L )
{
  CMatRenderContextPtr context( materials );
  VMatrix matrix;
  context->GetMatrix( MATERIAL_VIEW, &matrix );
  lua_pushvmatrix( L, matrix );
  return 1;
}

static int OPGM_CamApplyShake( lua_State *L )
{
  Vector position = luaL_checkvector( L, 1 );
  QAngle angles = luaL_checkangle( L, 2 );
  const float factor = luaL_checknumber( L, 3 );
  vieweffects->CalcShake();
  vieweffects->ApplyShake( position, angles, factor );
  lua_pushvector( L, position );
  lua_pushangle( L, angles );
  return 2;
}

// cam.IgnoreZ( ignore ) -- depth override for subsequent 2D/3D2D draws.
// Reference behavior (GMod): the context's depth range is clamped to
// (0, 0.01) while ignored -- everything drawn afterwards maps to the near
// plane, so already-rendered geometry cannot occlude it -- and restored to
// (0, 1) when the override is lifted.
static int cam_IgnoreZ (lua_State *L) {
  bool bIgnore = lua_toboolean( L, 1 ) != 0;

  CMatRenderContextPtr pRenderContext( materials );
  pRenderContext->DepthRange( 0.0f, bIgnore ? 0.01f : 1.0f );
  return 0;
}

// cam.Start3D2D( pos, angles, scale ) / cam.End3D2D() -- HL2SB GMod compat
// (2026-09-25).  GMod: builds Translate(pos)*Rotate(angles)*Scale(scale) and
// pushes it as the model matrix so 2D draws land in that world plane.  The
// push goes to BOTH consumers: the render context (meshes, render.DrawQuad)
// and CMatSystemSurface (surface text/rects - its StartDrawing resets the
// context matrix around every batch, so it carries its own stack, see
// vguimatsurface/MatSystemSurface.cpp).
static int cam_Start3D2D (lua_State *L) {
	Vector pos = luaL_checkvector( L, 1 );
	QAngle ang = luaL_checkangle( L, 2 );
	float scale = luaL_optnumber( L, 3, 1.0f );

	if ( !g_pMatSystemSurface )
		return 0;

	// Reference matrix, bit for bit: AngleMatrix( angles, pos ) multiplied by
	// diag( scale, -scale, 1 ).  The product's COLUMNS carry the scale, so the
	// translation column survives untouched and the 2D origin lands exactly
	// at pos.  The previous implementation scaled ROWS, which dragged the
	// translation along (pos became (pos.x*scale, -pos.y*scale, pos.z)) and
	// planted the plane at world coordinates unrelated to the caller's --
	// every draw executed without an error and nothing was ever on screen.
	// The negative y mirrors vgui's downward text axis onto the plane.
	matrix3x4_t mat;
	AngleMatrix( ang, pos, mat );
	VMatrix vmAngle( mat );
	VMatrix vmScale;
	MatrixBuildScale( vmScale, scale, -scale, 1.0f );

	VMatrix vm;
	MatrixMultiply( vmAngle, vmScale, vm );

	g_pMatSystemSurface->PushModelMatrix( vm );
	CMatRenderContextPtr pRenderContext( materials );
	pRenderContext->MatrixMode( MATERIAL_MODEL );
	pRenderContext->PushMatrix();
	pRenderContext->LoadMatrix( vm );
	++s_nCam3D2DDepth;
	s_LuaCameraScopes.AddToTail( LUA_CAMERA_3D2D );
	return 0;
}

static int cam_End3D2D (lua_State *L) {
	if ( !g_pMatSystemSurface )
		return 0;
	if ( s_nCam3D2DDepth <= 0 )
		return luaL_error( L, "cam.End3D2D underflow" );
	--s_nCam3D2DDepth;
	HL2SB_ForgetLuaCameraScope( LUA_CAMERA_3D2D );
	// Text is batched by the surface; submit it while the 3D2D model
	// transform is still active, before restoring the previous matrix.
	vgui::surface()->DrawFlushText();
	CMatRenderContextPtr pRenderContext( materials );
	pRenderContext->MatrixMode( MATERIAL_MODEL );
	pRenderContext->PopMatrix();
	g_pMatSystemSurface->PopModelMatrix();
	return 0;
}

int HL2SB_LuaCameraScopeDepth()
{
  return s_LuaCameraScopes.Count();
}

static int Renders_PopModelMatrix( lua_State *L );

void HL2SB_UnwindLuaCameraScopes( lua_State *L, int depth )
{
  while ( s_LuaCameraScopes.Count() > depth )
  {
    const int before = s_LuaCameraScopes.Count();
    switch ( s_LuaCameraScopes.Tail() )
    {
    case LUA_CAMERA_2D: cam_End2D( L ); break;
    case LUA_CAMERA_3D: cam_End3D( L ); break;
    case LUA_CAMERA_3D2D: cam_End3D2D( L ); break;
    case LUA_CAMERA_MODEL_MATRIX: Renders_PopModelMatrix( L ); break;
    case LUA_CAMERA_ORTHO: OPGM_CamEndOrthoView( L ); break;
    }
    if ( s_LuaCameraScopes.Count() == before )
      break;
  }
}

static int Renders_PushModelMatrix( lua_State *L );
static int Renders_GetModelMatrix( lua_State *L );

static const luaL_Reg cam_funcs[] = {
  { "Start", cam_Start },
  { "End", cam_End },
  { "End2D", cam_End2D },
  { "End3D", cam_End3D },
  { "IgnoreZ", cam_IgnoreZ },
  { "Start3D2D", cam_Start3D2D },
  { "End3D2D", cam_End3D2D },
  { "PushModelMatrix", Renders_PushModelMatrix },
  { "PopModelMatrix", Renders_PopModelMatrix },
  { "GetModelMatrix", Renders_GetModelMatrix },
  { "GetProjectionMatrix", OPGM_CamGetProjectionMatrix },
  { "GetViewMatrix", OPGM_CamGetViewMatrix },
  { "StartOrthoView", OPGM_CamStartOrthoView },
  { "EndOrthoView", OPGM_CamEndOrthoView },
  { "ApplyShake", OPGM_CamApplyShake },
  { NULL, NULL }
};


LUA_BINDING_BEGIN( Renders, PushCustomClipPlane, "library", "Push a custom clip plane.", "client" )
{
    Vector normal = LUA_BINDING_ARGUMENT( luaL_checkvector, 1, "normal" );
    float distance = LUA_BINDING_ARGUMENT( luaL_checknumber, 2, "distance" );

    Vector4D plane;
    VectorCopy( normal, plane.AsVector3D() );
    plane.w = distance + 0.1f;

    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->PushCustomClipPlane( plane.Base() );

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, PopCustomClipPlane, "library", "Pop a custom clip plane.", "client" )
{
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->PopCustomClipPlane();

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, GetModelMatrix, "library", "Get the model matrix.", "client" )
{
    VMatrix matrix;
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->GetMatrix( MATERIAL_MODEL, &matrix );
    lua_pushvmatrix( L, matrix );

    return 1;
}
LUA_BINDING_END( "VMatrix", "The model matrix." )

LUA_BINDING_BEGIN( Renders, PushModelMatrix, "library", "Push a model matrix.", "client" )
{
    VMatrix matrix = LUA_BINDING_ARGUMENT( luaL_checkvmatrix, 1, "matrix" );
    bool shouldMultiply = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optboolean, 2, false, "shouldMultiply" );

    vgui::surface()->DrawFlushText();
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->MatrixMode( MATERIAL_MODEL );
    pRenderContext->PushMatrix();

    if ( shouldMultiply )
        pRenderContext->MultMatrixLocal( matrix );
    else
        pRenderContext->LoadMatrix( matrix );
    s_LuaCameraScopes.AddToTail( LUA_CAMERA_MODEL_MATRIX );

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, PopModelMatrix, "library", "Pop a model matrix.", "client" )
{
    if ( s_LuaCameraScopes.Count() == 0 || s_LuaCameraScopes.Tail() != LUA_CAMERA_MODEL_MATRIX )
        return 0;

    vgui::surface()->DrawFlushText();
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->MatrixMode( MATERIAL_MODEL );
    pRenderContext->PopMatrix();
    s_LuaCameraScopes.RemoveMultipleFromTail( 1 );

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SuppressEngineLighting, "library", "Suppress engine lighting.", "client" )
{
    const bool suppress = LUA_BINDING_ARGUMENT( lua_toboolean, 1, "suppress" ) != 0;
    modelrender->SuppressEngineLighting( suppress );
    if ( suppress && g_pStudioRender )
    {
        // GMod uses a white ambient cube and no local lights when entering
        // the custom lighting path, instead of inheriting the last model's.
        static const Vector ambient[6] = {
            Vector( 1.0f, 1.0f, 1.0f ), Vector( 1.0f, 1.0f, 1.0f ),
            Vector( 1.0f, 1.0f, 1.0f ), Vector( 1.0f, 1.0f, 1.0f ),
            Vector( 1.0f, 1.0f, 1.0f ), Vector( 1.0f, 1.0f, 1.0f ),
        };
        g_pStudioRender->SetAmbientLightColors( ambient );
        g_pStudioRender->SetLocalLights( 0, NULL );
    }
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SetLightingOrigin, "library", "Set the lighting origin.", "client" )
{
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->SetLightingOrigin( LUA_BINDING_ARGUMENT( luaL_checkvector, 1, "lightingOrigin" ) );
    return 0;
}
LUA_BINDING_END()

/*
directionFace:
    TODO: Check that these match the values in the engine
    BOX_FRONT	0	Place the light from the front
    BOX_BACK	1	Place the light behind
    BOX_RIGHT	2	Place the light to the right
    BOX_LEFT	3	Place the light to the left
    BOX_TOP	4	Place the light to the top
    BOX_BOTTOM	5	Place the light to the bottom
*/
static Vector s_ModelLighting[6];

static void HL2SB_ApplyModelLighting()
{
    Vector4D cube[6];
    for (int i = 0; i < 6; ++i)
        cube[i].Init(s_ModelLighting[i].x, s_ModelLighting[i].y, s_ModelLighting[i].z, 1.0f);
    CMatRenderContextPtr context(materials);
    context->SetAmbientLightCube(cube);
    g_pStudioRender->SetAmbientLightColors(s_ModelLighting);
}

LUA_BINDING_BEGIN( Renders, ResetModelLighting, "library", "Sets every model lighting cube face.", "client" )
{
    const Vector color(luaL_checknumber(L, 1), luaL_checknumber(L, 2), luaL_checknumber(L, 3));
    for (int i = 0; i < 6; ++i)
        s_ModelLighting[i] = color;
    HL2SB_ApplyModelLighting();
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SetModelLighting, "library", "Sets one model lighting cube face.", "client" )
{
    const int face = luaL_checkint(L, 1);
    const Vector color(luaL_checknumber(L, 2), luaL_checknumber(L, 3), luaL_checknumber(L, 4));
    if (face >= 0 && face < 6)
    {
        s_ModelLighting[face] = color;
        HL2SB_ApplyModelLighting();
    }
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SetAmbientLight, "library", "Sets ambient lighting for subsequent rendering.", "client" )
{
    const float r = (float)luaL_checknumber( L, 1 );
    const float g = (float)luaL_checknumber( L, 2 );
    const float b = (float)luaL_checknumber( L, 3 );
    CMatRenderContextPtr context( materials );
    context->SetAmbientLight( r, g, b );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SetAmbientLightCube, "library", "Set the ambient light cube.", "client" )
{
    int directionFace = LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "directionFace" );
    float r = LUA_BINDING_ARGUMENT( luaL_checknumber, 2, "r" );
    float g = LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "g" );
    float b = LUA_BINDING_ARGUMENT( luaL_checknumber, 4, "b" );
    static Vector4D cubeFaces[6];
    int i;

    for ( i = 0; i < 6; i++ )
    {
        if ( i == directionFace )
        {
            cubeFaces[i].Init( r, g, b, 1.0f );
        }
        else
        {
            cubeFaces[i].Init( 0.0f, 0.0f, 0.0f, 0.0f );
        }
    }

    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->SetAmbientLightCube( cubeFaces );

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, ResetAmbientLightCube, "library", "Reset the ambient light cube.", "client" )
{
    float r = LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "r" );
    float g = LUA_BINDING_ARGUMENT( luaL_checknumber, 2, "g" );
    float b = LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "b" );

    static Vector4D cubeFaces[6];
    int i;

    for ( i = 0; i < 6; i++ )
    {
        cubeFaces[i].Init( r, g, b, 1.0f );
    }

    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->SetAmbientLightCube( cubeFaces );

    return 0;
}
LUA_BINDING_END()

extern void OPGM_RenderFlashlights( void (*draw)( void * ), void *context );

static void OPGM_DrawFlashlight( void *context )
{
    lua_State *L = static_cast<lua_State *>( context );
    lua_pushvalue( L, 1 );
    luasrc_pcall( L, 0, 0, 0 );
}

LUA_BINDING_BEGIN( Renders, RenderFlashlights, "library", "Render flashlights.", "client" )
{
    // Check that a function is provided
    luaL_checktype( L, 1, LUA_TFUNCTION );

    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->SetFlashlightMode( true );
    OPGM_RenderFlashlights( OPGM_DrawFlashlight, L );
    pRenderContext->SetFlashlightMode( false );

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SetLight, "library", "Set a light.", "client" )
{
    LightDesc_t desc;
    memset( &desc, 0, sizeof( desc ) );

    desc.m_Type = MATERIAL_LIGHT_DIRECTIONAL;

    desc.m_Color[0] = LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "r" );
    desc.m_Color[1] = LUA_BINDING_ARGUMENT( luaL_checknumber, 2, "g" );
    desc.m_Color[2] = LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "b" );
    desc.m_Color *= LUA_BINDING_ARGUMENT( luaL_checknumber, 4, "intensity" ) / 255.0f;

    desc.m_Attenuation0 = 1.0f;
    desc.m_Attenuation1 = 0.0f;
    desc.m_Attenuation2 = 0.0f;
    desc.m_Flags = LIGHTTYPE_OPTIMIZATIONFLAGS_HAS_ATTENUATION0;

    desc.m_Direction = LUA_BINDING_ARGUMENT( luaL_checkvector, 5, "direction" );
    VectorNormalize( desc.m_Direction );

    desc.m_Theta = 0.0f;
    desc.m_Phi = 0.0f;
    desc.m_Falloff = 1.0f;

    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->SetLight( LUA_BINDING_ARGUMENT( luaL_checknumber, 6, "lightIndex" ), desc );

    return 0;
}
LUA_BINDING_END()

/*
** HL2SB: GMod's render.SetLocalModelLights( lights )
**   https://wiki.facepunch.com/gmod/render.SetLocalModelLights
**   https://wiki.facepunch.com/gmod/Structures/LocalLight
**   enums: MATERIAL_LIGHT_DISABLE/POINT/DIRECTIONAL/SPOT = 0/1/2/3
**          (https://wiki.facepunch.com/gmod/Enums/MATERIAL_LIGHT)
**
** Up to four lights, used by the player model editor for its three coloured point
** lights (sandbox/gamemode/editor_player.lua, mdl:PreDrawModel).
**
** WARNING: the studio renderer KEEPS THE POINTER, so the array has to outlive the draw
** call.  It is a file static for that reason: handing it a stack local is exactly the
** bug that turns every model and brush purple after a CModelPanel overlay closes
** (the removed C++ context menu hit the same trap in its CModelPanel::Paint override).
*/
static LightDesc_t g_HL2SBLocalModelLights[4];
static int g_nHL2SBLocalModelLights = 0;

// Read a Vector field out of the table at the top of the stack.  luaL_checkvector()
// asserts the metatable, so a table holding something else must not reach it.
static bool HL2SB_LuaTableVector( lua_State *L, const char *pszField, Vector &out )
{
    bool bFound = false;

    lua_getfield( L, -1, pszField );

    if ( luaL_testudata( L, -1, LUA_VECTORLIBNAME ) != NULL )
    {
        out = luaL_checkvector( L, -1 );
        bFound = true;
    }

    lua_pop( L, 1 );
    return bFound;
}

static float HL2SB_LuaTableNumber( lua_State *L, const char *pszField, float flDefault )
{
    float flValue = flDefault;

    lua_getfield( L, -1, pszField );

    if ( lua_isnumber( L, -1 ) )
        flValue = (float)lua_tonumber( L, -1 );

    lua_pop( L, 1 );
    return flValue;
}

LUA_BINDING_BEGIN( Renders, SetLocalModelLights, "library", "Sets up local lighting for any upcoming render operation", "client" )
{
    g_nHL2SBLocalModelLights = 0;

    if ( lua_istable( L, 1 ) )
    {
        for ( int i = 0; i < 4; i++ )
        {
            lua_rawgeti( L, 1, i + 1 );

            if ( !lua_istable( L, -1 ) )
            {
                lua_pop( L, 1 );
                break;      // a sequential table ends at the first hole
            }

            LightDesc_t &desc = g_HL2SBLocalModelLights[g_nHL2SBLocalModelLights];
            memset( &desc, 0, sizeof( desc ) );

            Vector vecColor = vec3_origin;
            Vector vecPos = vec3_origin;
            Vector vecDir = Vector( 0, 1, 0 );

            HL2SB_LuaTableVector( L, "color", vecColor );
            HL2SB_LuaTableVector( L, "pos", vecPos );
            HL2SB_LuaTableVector( L, "dir", vecDir );

            const int iType = (int)HL2SB_LuaTableNumber( L, "type", MATERIAL_LIGHT_POINT );

            // Angles are degrees in Lua (the wiki says so) and radians in LightDesc_t.
            const float flInner = DEG2RAD( HL2SB_LuaTableNumber( L, "innerAngle", 45.0f ) );
            const float flOuter = DEG2RAD( HL2SB_LuaTableNumber( L, "outerAngle", 45.0f ) );

            if ( iType == MATERIAL_LIGHT_DIRECTIONAL )
            {
                desc.InitDirectional( vecDir, vecColor );
            }
            else if ( iType == MATERIAL_LIGHT_SPOT )
            {
                desc.InitSpot( vecPos, vecColor, vecPos + vecDir * 100.0f, flInner, flOuter );
                desc.m_Falloff = HL2SB_LuaTableNumber( L, "angularFalloff", 5.0f );
            }
            else
            {
                desc.InitPoint( vecPos, vecColor );
            }

            desc.m_Range = HL2SB_LuaTableNumber( L, "range", 0.0f );

            /*
            ** Falloff, in GMod's documented order of preference
            ** (Structures/LocalLight): fiftyPercentDistance/zeroPercentDistance win, and
            ** the explicit constant/linear/quadratic terms are only used without them.
            **
            ** GMod's own engine has its own attenuation model that this tree has no
            ** source for; what is implemented here is the same shape:
            **   intensity(d) = 1 / ( a0 + a1*d + a2*d^2 )
            **   - a1 = 1 / fiftyPercentDistance   gives exactly 50% at that distance
            **   - zeroPercentDistance becomes the light's range (it fades to nothing)
            ** so the three-light rig the player editor builds (which passes neither) and
            ** the common addon form both behave.
            */
            const float flFifty = HL2SB_LuaTableNumber( L, "fiftyPercentDistance", 0.0f );
            const float flZero = HL2SB_LuaTableNumber( L, "zeroPercentDistance", 0.0f );

            if ( flFifty > 0.0f || flZero > 0.0f )
            {
                desc.m_Attenuation0 = 1.0f;
                desc.m_Attenuation1 = ( flFifty > 0.0f ) ? ( 1.0f / flFifty ) : 0.0f;
                desc.m_Attenuation2 = 0.0f;
                desc.m_Flags |= LIGHTTYPE_OPTIMIZATIONFLAGS_HAS_ATTENUATION0;
                desc.m_Flags |= LIGHTTYPE_OPTIMIZATIONFLAGS_HAS_ATTENUATION1;

                if ( flZero > 0.0f && desc.m_Range <= 0.0f )
                    desc.m_Range = flZero;
            }
            else
            {
                desc.m_Attenuation0 = HL2SB_LuaTableNumber( L, "constantFalloff", 1.0f );
                desc.m_Attenuation1 = HL2SB_LuaTableNumber( L, "linearFalloff", 0.0f );
                desc.m_Attenuation2 = HL2SB_LuaTableNumber( L, "quadraticFalloff", 0.0f );

                desc.m_Flags |= LIGHTTYPE_OPTIMIZATIONFLAGS_HAS_ATTENUATION0;

                if ( desc.m_Attenuation1 != 0.0f )
                    desc.m_Flags |= LIGHTTYPE_OPTIMIZATIONFLAGS_HAS_ATTENUATION1;

                if ( desc.m_Attenuation2 != 0.0f )
                    desc.m_Flags |= LIGHTTYPE_OPTIMIZATIONFLAGS_HAS_ATTENUATION2;
            }

            desc.RecalculateDerivedValues();

            g_nHL2SBLocalModelLights++;

            lua_pop( L, 1 );
        }
    }

    if ( g_pStudioRender != NULL )
    {
        g_pStudioRender->SetLocalLights( g_nHL2SBLocalModelLights,
            ( g_nHL2SBLocalModelLights > 0 ) ? g_HL2SBLocalModelLights : NULL );
    }

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, BindLocalCubemap, "library", "Binds a cubemap for the upcoming model draws.", "client" )
{
    /*
    ** GMod: render.BindLocalCubemap( name ) -- "Binds a local cubemap to be used in the
    ** next render operations" (wiki).  Its own player model selector calls it with
    ** "editor/cubemap" so the preview does not inherit the map's reflections:
    **
    **     render.BindLocalCubemap( "editor/cubemap" )
    **     (garrysmod/gamemodes/sandbox/gamemode/editor_player.lua, mdl:PreDrawModel)
    **
    ** The texture is the one the engine's own CModelPanel already loads for every model
    ** preview (game/client/game_controls/basemodelpanel.cpp:511), so it is present in
    ** this fork's content.
    **
    ** Deviation: nil clears the binding again.  The bind is global render state and the
    ** Lua model panel draws inside a vgui paint, so leaving the preview's cubemap bound
    ** would leak it into the world pass - the same class of leak documented in
    ** the removed C++ context menu hit the same trap.
    */
    CMatRenderContextPtr pRenderContext( materials );

    if ( lua_isnoneornil( L, 1 ) )
    {
        pRenderContext->BindLocalCubemap( NULL );
        return 0;
    }

    const char *pszName = LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "name" );
    pRenderContext->BindLocalCubemap( materials->FindTexture( pszName, NULL, true ) );

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SetColorModulation, "library", "Set the color modulation.", "client" )
{
    float color[3];
    color[0] = LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "r" );
    color[1] = LUA_BINDING_ARGUMENT( luaL_checknumber, 2, "g" );
    color[2] = LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "b" );

    render->SetColorModulation( color );

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SetBlend, "library", "Set the blend.", "client" )
{
    render->SetBlend( LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "blend" ) );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, FogMode, "library", "Set the mode of fog.", "client" )
{
    const int nFogMode = ( int )LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "fogMode" );
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->FogMode( ( MaterialFogMode_t )nFogMode );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, FogStart, "library", "Set the fog start distance.", "client" )
{
    const float flStart = ( float )LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "start" );
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->FogStart( flStart );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, FogEnd, "library", "Set the fog end distance.", "client" )
{
    const float flEnd = ( float )LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "end" );
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->FogEnd( flEnd );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SetFogZ, "library", "Set the fog Z distance.", "client" )
{
    const float flFogZ = ( float )LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "fogZ" );
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->SetFogZ( flFogZ );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, FogColor, "library", "Set the fog color.", "client" )
{
    const int nRed = ( int )LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "red" ) & 0xff;
    const int nGreen = ( int )LUA_BINDING_ARGUMENT( luaL_checknumber, 2, "green" ) & 0xff;
    const int nBlue = ( int )LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "blue" ) & 0xff;
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->FogColor3ub( ( unsigned char )nRed, ( unsigned char )nGreen, ( unsigned char )nBlue );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, GetFogColor, "library", "Get the fog color.", "client" )
{
    unsigned char rgb[ 3 ] = { 0, 0, 0 };
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->GetFogColor( rgb );
    lua_pushnumber( L, rgb[ 0 ] );
    lua_pushnumber( L, rgb[ 1 ] );
    lua_pushnumber( L, rgb[ 2 ] );
    return 3;
}
LUA_BINDING_END( "number", "Red", "number", "Green", "number", "Blue" )

LUA_BINDING_BEGIN( Renders, GetFogDistances, "library", "Get the fog distances.", "client" )
{
    float flStart = 0.0f, flEnd = 0.0f, flFogZ = 0.0f;
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->GetFogDistances( &flStart, &flEnd, &flFogZ );
    lua_pushnumber( L, flStart );
    lua_pushnumber( L, flEnd );
    lua_pushnumber( L, flFogZ );
    return 3;
}
LUA_BINDING_END( "number", "Start", "number", "End", "number", "Fog Z" )

LUA_BINDING_BEGIN( Renders, FogMaxDensity, "library", "Set the maximum fog density.", "client" )
{
    const float flDensity = ( float )LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "density" );
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->FogMaxDensity( flDensity );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, GetFogMode, "library", "Get the fog mode.", "client" )
{
    CMatRenderContextPtr pRenderContext( materials );
    lua_pushnumber( L, ( int )pRenderContext->GetFogMode() );
    return 1;
}
LUA_BINDING_END( "number", "Fog mode" )


LUA_BINDING_BEGIN( Renders, ClearDepth, "library", "Clears depth and optionally stencil while preserving color.", "client" )
{
    const bool clearStencil = lua_isnoneornil(L, 1) || lua_toboolean(L, 1);
    CMatRenderContextPtr context(materials);
    context->ClearBuffers(false, true, clearStencil);
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, ClearColor, "library", "Clear the color.", "client" )
{
    lua_Color clr = LUA_BINDING_ARGUMENT( luaL_checkcolor, 1, "color" );

    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->ClearColor4ub( clr.r(), clr.g(), clr.b(), clr.a() );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SetScissorRectangle, "library", "Set the scissor rectangle.", "client" )
{
    int nLeft = LUA_BINDING_ARGUMENT( HL2SB_CheckRenderInteger, 1, "left" );
    int nTop = LUA_BINDING_ARGUMENT( HL2SB_CheckRenderInteger, 2, "top" );
    int nRight = LUA_BINDING_ARGUMENT( HL2SB_CheckRenderInteger, 3, "right" );
    int nBottom = LUA_BINDING_ARGUMENT( HL2SB_CheckRenderInteger, 4, "bottom" );
    bool bEnableScissor = LUA_BINDING_ARGUMENT( lua_toboolean, 5, "enableScissor" );

    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->SetScissorRect( nLeft, nTop, nRight, nBottom, bEnableScissor );

    return 0;
}
LUA_BINDING_END()

// GMod's name for the same call; addons (the NVG addon's battery bar) use
// render.SetScissorRect, fork content used the long spelling.
LUA_BINDING_BEGIN( Renders, SetScissorRect, "library", "Set the scissor rectangle.", "client" )
{
    int nLeft = LUA_BINDING_ARGUMENT( HL2SB_CheckRenderInteger, 1, "left" );
    int nTop = LUA_BINDING_ARGUMENT( HL2SB_CheckRenderInteger, 2, "top" );
    int nRight = LUA_BINDING_ARGUMENT( HL2SB_CheckRenderInteger, 3, "right" );
    int nBottom = LUA_BINDING_ARGUMENT( HL2SB_CheckRenderInteger, 4, "bottom" );
    bool bEnableScissor = LUA_BINDING_ARGUMENT( lua_toboolean, 5, "enableScissor" );

    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->SetScissorRect( nLeft, nTop, nRight, nBottom, bEnableScissor );

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SetWriteDepthToDestinationAlpha, "library", "Set the write depth to destination alpha.", "client" )
{
    bool bEnable = LUA_BINDING_ARGUMENT( lua_toboolean, 1, "enable" );

    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->SetIntRenderingParameter( INT_RENDERPARM_WRITE_DEPTH_TO_DESTALPHA, bEnable );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SetWriteDepthToDestAlpha, "library", "Set the write depth to destination alpha.", "client" )
{
    bool bEnable = lua_toboolean( L, 1 ) != 0;
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->SetIntRenderingParameter( INT_RENDERPARM_WRITE_DEPTH_TO_DESTALPHA, bEnable );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, MainViewOrigin, "library", "Get the main view origin.", "client" )
{
    lua_pushvector( L, MainViewOrigin() );
    return 1;
}
LUA_BINDING_END( "Vector", "The main view origin." )

LUA_BINDING_BEGIN( Renders, MainViewAngles, "library", "Get the main view angles.", "client" )
{
    lua_pushangle( L, MainViewAngles() );
    return 1;
}
LUA_BINDING_END( "Angle", "The main view angles." )

LUA_BINDING_BEGIN( Renders, MainViewForward, "library", "Get the main view forward.", "client" )
{
    lua_pushvector( L, MainViewForward() );
    return 1;
}
LUA_BINDING_END( "Vector", "The main view forward." )

static ShaderTexFilterMode_t FilterModeFromEnumeration( int enumeration )
{
    switch ( enumeration )
    {
        case 0:
            return SHADER_TEXFILTERMODE_NEAREST;
        case 1:
            return SHADER_TEXFILTERMODE_NEAREST;
        case 2:
            return SHADER_TEXFILTERMODE_LINEAR;
        case 3:
            return SHADER_TEXFILTERMODE_ANISOTROPIC;
        default:
            return SHADER_TEXFILTERMODE_NEAREST;
            break;
    }
}

/*
** HL2SB: Renders.PushFilterMinification / PopFilterMinification /
** PushFilterMagnification / PopFilterMagnification are not ported.  Upstream marks
** all four "Non-functional; help wanted" / "TODO: This doesn't work", and they reach
** straight into the shader API through `g_pShaderApi`, which HL2SB does not expose
** outside the materialsystem DLL.  The filter stacks they maintained had no other
** user, so the whole group is left out rather than shipped broken.
*/
// Queue filter changes through the render context so they remain ordered with draws.
static int HL2SB_PushTextureFilter( lua_State *L, CUtlStack<int> &stack, int parameter, const char *name )
{
    const int filter = clamp( (int)luaL_checknumber( L, 1 ), 0, 8 );
    if ( stack.Count() >= 200 )
    {
        luasrc_LuaErrorMsgF( "%s overflow\n", name );
        return 0;
    }
    stack.Push( filter );
    CMatRenderContextPtr context( materials );
    context->SetIntRenderingParameter( parameter, filter );
    return 0;
}

static int HL2SB_PopTextureFilter( lua_State *L, CUtlStack<int> &stack, int parameter, const char *name )
{
    if ( stack.Count() == 0 )
    {
        luasrc_LuaErrorMsgF( "%s underflow!\n", name );
        return 0;
    }
    stack.Pop();
    CMatRenderContextPtr context( materials );
    context->SetIntRenderingParameter( parameter, stack.Count() ? stack.Top() : 0 );
    return 0;
}

LUA_BINDING_BEGIN( Renders, PushFilterMag, "library", "Push a magnification filter.", "client" )
{
    return HL2SB_PushTextureFilter( L, s_TextureFilterMag, INT_RENDERPARM_TEXTURE_FILTER_MAG, "render.PushFilterMag" );
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, PushFilterMin, "library", "Push a minification filter.", "client" )
{
    return HL2SB_PushTextureFilter( L, s_TextureFilterMin, INT_RENDERPARM_TEXTURE_FILTER_MIN, "render.PushFilterMin" );
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, PopFilterMag, "library", "Pop a magnification filter.", "client" )
{
    return HL2SB_PopTextureFilter( L, s_TextureFilterMag, INT_RENDERPARM_TEXTURE_FILTER_MAG, "render.PopFilterMag" );
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, PopFilterMin, "library", "Pop a minification filter.", "client" )
{
    return HL2SB_PopTextureFilter( L, s_TextureFilterMin, INT_RENDERPARM_TEXTURE_FILTER_MIN, "render.PopFilterMin" );
}
LUA_BINDING_END()

#if 0

LUA_BINDING_BEGIN( Renders, PushFilterMinification, "library", "Push a minification filter. (Non-functional; help wanted)", "client" )
{
    int filterMode = LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "filter" );

    // TODO: This doesn't work
    CMatRenderContextPtr pRenderContext( materials );
    ITexture *screenTexture = pRenderContext->GetFrameBufferCopyTexture( 0 );
    ShaderAPITextureHandle_t hTexture = g_pShaderApi->CreateTexture(
        screenTexture->GetActualWidth(),
        screenTexture->GetActualHeight(),
        1,
        screenTexture->GetImageFormat(),
        1,
        1,
        TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT,
        "filterTextureMinification",
        "RenderTarget" );

    filterTextureHandlesMinification.Push( hTexture );
    g_pShaderApi->ModifyTexture( hTexture );
    g_pShaderApi->TexMinFilter( FilterModeFromEnumeration( filterMode ) );

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, PopFilterMinification, "library", "Pop a minification filter.", "client" )
{
    g_pShaderApi->DeleteTexture( filterTextureHandlesMinification.Top() );
    filterTextureHandlesMinification.Pop();

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, PushFilterMagnification, "library", "Push a magnification filter.", "client" )
{
    int filterMode = LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "filter" );

    // TODO: This doesn't work
    CMatRenderContextPtr pRenderContext( materials );
    ITexture *screenTexture = pRenderContext->GetFrameBufferCopyTexture( 0 );
    ShaderAPITextureHandle_t hTexture = g_pShaderApi->CreateTexture(
        screenTexture->GetActualWidth(),
        screenTexture->GetActualHeight(),
        1,
        screenTexture->GetImageFormat(),
        1,
        1,
        TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT,
        "filterTextureMagnification",
        "RenderTarget" );

    filterTextureHandlesMagnification.Push( hTexture );
    g_pShaderApi->ModifyTexture( hTexture );
    g_pShaderApi->TexMagFilter( FilterModeFromEnumeration( filterMode ) );

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, PopFilterMagnification, "library", "Pop a magnification filter. (Non-functional; help wanted)", "client" )
{
    g_pShaderApi->DeleteTexture( filterTextureHandlesMagnification.Top() );
    filterTextureHandlesMagnification.Pop();

    return 0;
}
LUA_BINDING_END()

#endif  // 0: the shader-API filter stack, see above

LUA_BINDING_BEGIN( Renders, DepthRange, "library", "Set's the depth range of the upcoming render.", "client" )
{
    float depthMin = LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "depthMin" );
    float depthMax = LUA_BINDING_ARGUMENT( luaL_checknumber, 2, "depthMax" );

    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->DepthRange( depthMin, depthMax );

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, GetViewEntity, "library", "Returns the entity the client is using to see (mostly the player itself)", "client" )
{
    int viewEntityId = render->GetViewEntity();
    C_BaseEntity *pCameraObject = cl_entitylist->GetEnt( viewEntityId );
    CBaseEntity::PushLuaInstanceSafe( L, pCameraObject );

    return 1;
}
LUA_BINDING_END( "Entity", "The view entity." )

LUA_BINDING_BEGIN( Renders, SetMaterial, "library", "Binds a material for use in the next render operations", "client" )
{
    IMaterial *pMaterial = NULL;

    // HL2SB: the path this call asked for, kept in scope for the diagnostic
    // below (NULL when the caller handed us a real IMaterial object).
    const char *pszName = NULL;

    // HL2SB: GMod spells this render.SetMaterial( Material( path ) ), and this
    // engine's Material() is a Lua proxy table
    // (lua/includes/extensions/gmod_surface.lua) that only wraps a texture id --
    // it has Width/Height/GetTextureID but it is NOT an IMaterial, and render.*
    // is a 3D API that needs one.
    //
    // Every scripted effect (lua/effects/rb655_nyan_bounce.lua: Material(
    // "nyan/cat" ) then render.SetMaterial( Cat )) and ENT:Draw go through here,
    // and without this the call raised "bad argument #1 to 'SetMaterial'
    // (IMaterial expected, got table)" and nothing drew at all.
    if ( luaL_testudata( L, 1, LUA_MATERIALLIBNAME ) != NULL )
    {
        pMaterial = luaL_checkmaterial( L, 1 );
    }
    else
    {
        if ( lua_type( L, 1 ) == LUA_TSTRING )
        {
            pszName = lua_tostring( L, 1 );
        }
        else if ( lua_istable( L, 1 ) )
        {
            // The proxy keeps its path in __path (mat:GetName() returns it).
            lua_getfield( L, 1, "__path" );
            if ( lua_type( L, -1 ) == LUA_TSTRING )
                pszName = lua_tostring( L, -1 );
            lua_pop( L, 1 );
        }
        else if ( lua_isnumber( L, 1 ) )
        {
            // Older HL2SB scripts pass a bare surface texture number.
            pszName = lua_tostring( L, 1 );
        }

        if ( pszName == NULL || pszName[0] == '\0' )
            luaL_argerror( L, 1, "material, material path or texture name expected" );

        // Cache hit: reuse the previously resolved material.  Avoids
        // re-running FindMaterialEx (and its PNG-synthesise path) every frame
        // from ENT:Draw / effect Render, which is the documented
        // "create material while drawing" crash.
        unsigned short idx = s_MatCache.Find( pszName );
        if ( s_MatCache.IsValidIndex( idx ) && s_MatCache[idx].pMat != NULL )
        {
            pMaterial = s_MatCache[idx].pMat;
        }
        else
        {
            char szResolved[ 512 ];
            Q_strncpy( szResolved, pszName, sizeof( szResolved ) );

            pMaterial = materials->FindMaterial( szResolved, TEXTURE_GROUP_OTHER, false );

            // GMod scripts routinely name the image where the shader next to it is
            // what actually ships: Material( "nyan/cat.png" ) against
            // materials/nyan/cat.vmt.  Retry without the image extension before
            // giving up on the error material.
            if ( pMaterial == NULL || pMaterial->IsErrorMaterial() )
            {
                int nLastDot = -1;
                int nLastSlash = -1;
                for ( int i = 0; szResolved[ i ] != '\0'; ++i )
                {
                    if ( szResolved[ i ] == '.' )
                        nLastDot = i;
                    else if ( szResolved[ i ] == '/' )
                        nLastSlash = i;
                }

                if ( nLastDot > nLastSlash )
                {
                    szResolved[ nLastDot ] = '\0';
                    IMaterial *pRetry = materials->FindMaterial( szResolved, TEXTURE_GROUP_OTHER, false );
                    if ( pRetry != NULL && !pRetry->IsErrorMaterial() )
                        pMaterial = pRetry;
                }
            }

            if ( pMaterial == NULL )
            {
                pMaterial = materials->FindMaterial( "debug/debugempty", TEXTURE_GROUP_OTHER, false );
            }

            if ( s_MatCache.Count() < 256 )
            {
                unsigned short newIdx = s_MatCache.Insert( pszName );
                if ( s_MatCache.IsValidIndex( newIdx ) )
                {
                    const bool retained = pMaterial && !pMaterial->IsErrorMaterial();
                    s_MatCache[newIdx] = { pMaterial, retained };
                    // Pin so the material system cannot evict it while the
                    // cache holds the pointer (dangling-pointer crash).
                    if ( retained )
                        pMaterial->IncrementReferenceCount();
                }
            }
        }
    }

    HL2SB_SetLastBoundMaterial( pMaterial );
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->Bind( pMaterial );

    // HL2SB diagnostic: name what a script's Material() path actually resolved
    // to.  A proxy table (gmod_surface.lua's Material()) is not an IMaterial, so
    // this is also the place that can silently hand back the error material.
    // PERF (2026-09-23): SetMaterial runs per entity per frame on the render
    // path; only the error-material case is worth a lookup + format.  The
    // not-an-error spam was WarnOnce-deduped anyway, so nothing visible changes.
    if ( pMaterial != NULL && pMaterial->IsErrorMaterial() )
    {
        char szKey[ 192 ];
        Q_snprintf( szKey, sizeof( szKey ), "setmaterial:%s", pMaterial->GetName() );
        HL2SB_WarnOnce( szKey,
            "render.SetMaterial -> '%s' (error=%d, requested '%s')\n",
            pMaterial->GetName(),
            pMaterial->IsErrorMaterial() ? 1 : 0,
            ( pszName != NULL ) ? pszName : "<material object>" );
    }

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, DrawQuad, "library", "Draws a quad with the currently bound material.", "client" )
{
    Vector corners[4] = {
        luaL_checkvector(L, 1), luaL_checkvector(L, 2),
        luaL_checkvector(L, 3), luaL_checkvector(L, 4)
    };
    lua_Color color = luaL_optcolor(L, 5, lua_Color(255, 255, 255, 255));
    CMatRenderContextPtr context(materials);
    IMesh *mesh = context->GetDynamicMesh(true, NULL, NULL, g_pHL2SBLastBoundMaterial);
    CMeshBuilder builder;
    builder.Begin(mesh, MATERIAL_QUADS, 1);
    const float uv[4][2] = { {0, 0}, {1, 0}, {1, 1}, {0, 1} };
    for (int i = 0; i < 4; ++i) {
        builder.Position3fv(corners[i].Base());
        builder.Color4ub(color.r(), color.g(), color.b(), color.a());
        builder.TexCoord2f(0, uv[i][0], uv[i][1]);
        builder.AdvanceVertex();
    }
    builder.End();
    mesh->Draw();
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, DrawQuadEasy, "library", "Draws a quad with the currently bound material, facing the given normal.", "client" )
{
    Vector position = LUA_BINDING_ARGUMENT( luaL_checkvector, 1, "position" );
    Vector normal = LUA_BINDING_ARGUMENT( luaL_checkvector, 2, "normal" );
    float width = LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "width" );
    float height = LUA_BINDING_ARGUMENT( luaL_checknumber, 4, "height" );
    lua_Color color = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optcolor, 5, lua_Color( 255, 255, 255, 255 ), "color" );
    float rotation = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optnumber, 6, 0.0f, "rotation" );

    // An opt-in probe for effects that draw through this binding.
    static bool s_bLoggedDrawQuad = false;
    const ConVar *pDevMessages = s_bLoggedDrawQuad ? NULL : cvar->FindVar( "hl2sb_dev_msgs" );
    if ( pDevMessages && pDevMessages->GetBool() )
    {
        s_bLoggedDrawQuad = true;
        HL2SB_WarnOnce( "DrawQuadEasy",
            "DrawQuadEasy mat='%s' pos=(%.0f %.0f %.0f) n=(%.1f %.1f %.1f) %.0fx%.0f a=%d\n",
            ( g_pHL2SBLastBoundMaterial != NULL ) ? g_pHL2SBLastBoundMaterial->GetName() : "<none>",
            position.x, position.y, position.z,
            normal.x, normal.y, normal.z,
            width, height, color.a() );
    }

    VectorNormalize( normal );

    // A basis perpendicular to the quad's normal.
    Vector reference( 0.0f, 0.0f, 1.0f );
    if ( fabs( normal.z ) > 0.99f )
    {
        reference.Init( 0.0f, 1.0f, 0.0f );
    }

    Vector right = normal.Cross( reference );
    VectorNormalize( right );
    // HL2SB (2026-09-21): was right.Cross( normal ) -- the in-plane up ended
    // up 180 degrees from GMod's convention and every DrawQuadEasy sprite
    // (the nyan grenade cat) rendered upside-down.  normal.Cross( right ) is
    // the GMod orientation (verified against the nyan addon's tuned rotation).
    Vector up = normal.Cross( right );
    VectorNormalize( up );

    if ( rotation != 0.0f )
    {
        float flSin, flCos;
        SinCos( DEG2RAD( rotation ), &flSin, &flCos );

        Vector rotatedRight = right * flCos + up * flSin;
        Vector rotatedUp = up * flCos - right * flSin;

        right = rotatedRight;
        up = rotatedUp;
    }

    const Vector rightHalf = right * ( width * 0.5f );
    const Vector upHalf = up * ( height * 0.5f );

    const float flRed = color.r() / 255.0f;
    const float flGreen = color.g() / 255.0f;
    const float flBlue = color.b() / 255.0f;
    const float flAlpha = color.a() / 255.0f;

    CMatRenderContextPtr pRenderContext( materials );
    // HL2SB: the material goes in explicitly -- the mesh's vertex format comes
    // from it, and the no-argument form can hand back a mesh whose format does
    // not match, in which case the vertex writes land in the wrong fields.
    IMesh *pMesh = pRenderContext->GetDynamicMesh( true, NULL, NULL, g_pHL2SBLastBoundMaterial );

    CMeshBuilder meshBuilder;
    meshBuilder.Begin( pMesh, MATERIAL_QUADS, 1 );

    // Reference corner order and uv pairing (from the reference implementation):
    // the front face points along +normal and v grows along -up, i.e.
    //   (+right,-up) uv(1,1), (-right,-up) uv(0,1), (-right,+up) uv(0,0), (+right,+up) uv(1,0)
    // The old pairing put v along +up and wound the quad the other way, which
    // made one-sided materials show the texture upside-down (or disappear
    // entirely through back-face culling, since the front faced -normal).
    const float flU[ 4 ] = { 1.0f, 0.0f, 0.0f, 1.0f };
    const float flV[ 4 ] = { 1.0f, 1.0f, 0.0f, 0.0f };
    const float flSign[ 4 ][ 2 ] = { { 1.0f, -1.0f }, { -1.0f, -1.0f }, { -1.0f, 1.0f }, { 1.0f, 1.0f } };

    for ( int i = 0; i < 4; ++i )
    {
        Vector corner = position + rightHalf * flSign[ i ][ 0 ] + upHalf * flSign[ i ][ 1 ];

        meshBuilder.Position3fv( corner.Base() );
        meshBuilder.Color4f( flRed, flGreen, flBlue, flAlpha );
        meshBuilder.TexCoord2f( 0, flU[ i ], flV[ i ] );
        meshBuilder.AdvanceVertex();
    }

    meshBuilder.End();
    pMesh->Draw();

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, DrawSprite, "library", "Draws a sprite", "client" )
{
    Vector position = LUA_BINDING_ARGUMENT( luaL_checkvector, 1, "position" );
    const double width = LUA_BINDING_ARGUMENT( luaL_checknumber, 2, "width" );
    const double height = LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "height" );
    lua_Color color = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optcolor, 4, lua_Color( 255, 255, 255, 255 ), "color" );
    if ( !position.IsValid() || !( width >= -FLT_MAX && width <= FLT_MAX ) ||
        !( height >= -FLT_MAX && height <= FLT_MAX ) )
        return 0;

    // HL2SB: the casts are required - clang and gcc both reject narrowing an int
    // to color32's byte fields inside a braced initializer list
    // ([-Wc++11-narrowing] on the Android builds).  MSVC accepts it silently.
    color32 rawColor = { (byte)color.r(), (byte)color.g(), (byte)color.b(), (byte)color.a() };
    DrawSprite( position, static_cast<float>( width ), static_cast<float>( height ), rawColor );

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, ComputeLighting, "library", "Returns the lighting at the given position.", "client" )
{
    const Vector position = luaL_checkvector(L, 1);
    const Vector *normal = lua_isnoneornil(L, 2) ? NULL : &luaL_checkvector(L, 2);
    Vector color = vec3_origin;
    engine->ComputeLighting(position, normal, false, color, NULL);
    lua_pushvector(L, color);
    return 1;
}
LUA_BINDING_END("Vector", "Lighting colour")

LUA_BINDING_BEGIN( Renders, ComputeDynamicLighting, "library", "Returns the dynamic lighting at a position and normal.", "client" )
{
    const Vector position = luaL_checkvector(L, 1);
    const Vector normal = luaL_checkvector(L, 2);
    Vector color = vec3_origin;
    engine->ComputeDynamicLighting(position, &normal, color);
    lua_pushvector(L, color);
    return 1;
}
LUA_BINDING_END("Vector", "Dynamic lighting colour")

LUA_BINDING_BEGIN( Renders, DrawBeam, "library", "Draws a beam", "client" )
{
    const Vector start = LUA_BINDING_ARGUMENT( luaL_checkvector, 1, "start" );
    const Vector end = LUA_BINDING_ARGUMENT( luaL_checkvector, 2, "end" );
    const double inputWidth = LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "width" );
    const double inputTextureStart = LUA_BINDING_ARGUMENT( luaL_checknumber, 4, "textureStart" );
    const double inputTextureEnd = LUA_BINDING_ARGUMENT( luaL_checknumber, 5, "textureEnd" );
    lua_Color color = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optcolor, 6, lua_Color( 255, 255, 255, 255 ), "color" );
    if ( !start.IsValid() || !end.IsValid() ||
        !( inputWidth >= -FLT_MAX && inputWidth <= FLT_MAX ) ||
        !( inputTextureStart >= -FLT_MAX && inputTextureStart <= FLT_MAX ) ||
        !( inputTextureEnd >= -FLT_MAX && inputTextureEnd <= FLT_MAX ) )
        return 0;
    const Vector vecAlong = end - start;
    if ( !vecAlong.IsValid() )
        return 0;
    const float beamLengthSquared = vecAlong.LengthSqr();
    if ( !IsFinite( beamLengthSquared ) || beamLengthSquared == 0.0f )
        return 0;
    const float width = static_cast<float>( inputWidth );
    const float textureStart = static_cast<float>( inputTextureStart );
    const float textureEnd = static_cast<float>( inputTextureEnd );

    CMatRenderContextPtr pRenderContext( materials );

    if ( g_pHL2SBLastBoundMaterial != NULL )
    {
        const VertexFormat_t format = g_pHL2SBLastBoundMaterial->GetVertexFormat();
        if ( (format & VERTEX_TANGENT_SPACE) == VERTEX_TANGENT_SPACE && TexCoordSize(1, format) >= 2 )
        {
            CBeamSegDraw beam;
            beam.Start( pRenderContext, 2, g_pHL2SBLastBoundMaterial );
            BeamSeg_t segment;
            segment.m_vColor.Init( color.r() / 255.0f, color.g() / 255.0f, color.b() / 255.0f );
            segment.m_flAlpha = color.a() / 255.0f;
            segment.m_flWidth = width;
            segment.m_vPos = start;
            segment.m_flTexCoord = textureStart;
            beam.NextSeg( &segment );
            segment.m_vPos = end;
            segment.m_flTexCoord = textureEnd;
            beam.NextSeg( &segment );
            beam.End();
            return 0;
        }
    }

    // HL2SB: hand-built ribbon instead of CBeamSegDraw.
    //
    // CBeamSegDraw::SpecifySeg() writes a SECOND texture coordinate and
    // TANGENT_S/TANGENT_T per vertex.  That is fine for the materials the engine
    // feeds it (CSpriteTrail passes a sprite-shader material, and the Nyan Gun's
    // bomb trail -- the one rainbow that is actually visible -- is drawn that
    // way), but a GMod effect beam binds an ordinary UnlitGeneric vmt
    // (nyan/rainbow.vmt, sprites/redglow1.vmt, ...): its vertex format has no
    // tangent and no second uv set, so those writes land on a -1 vertex offset
    // and the beam comes out with uninitialised vertex data.
    //
    // The ribbon is therefore built the way the engine's own FX line renderer
    // builds its tracers (game/client/fx_line.cpp, CFXLine::Draw): a
    // camera-facing quad out of position/colour/texcoord0, with the width axis
    // taken from the CURRENT VIEW ORIGIN.  That last part is not cosmetic: the
    // render context's world-space camera position is not necessarily filled in
    // inside the client-effect pass, and a wrong origin turns the quad edge-on --
    // every number in the log still correct, and not one pixel on screen.
    Vector vecCameraPos = MainViewOrigin();

    Vector vecWidth;

    CrossProduct( vecAlong, start - vecCameraPos, vecWidth );

    if ( vecWidth.LengthSqr() < 1e-6f )
    {
        // The beam points at the camera: fall back to a stable world axis.
        Vector vecReference( 0.0f, 0.0f, 1.0f );
        if ( fabs( vecAlong.z ) > 0.9f )
        {
            vecReference.Init( 1.0f, 0.0f, 0.0f );
        }

        CrossProduct( vecAlong, vecReference, vecWidth );
    }

    if ( !IsFinite( vecWidth.LengthSqr() ) || vecWidth.LengthSqr() < 1e-12f )
    {
        // Degenerate both ways (zero length beam): nothing to draw.
        return 0;
    }

    VectorNormalize( vecWidth );

    const Vector &vecAxis = vecWidth;	// unit width axis
    const Vector vecHalfA = vecAxis * ( width * 0.5f );

    const float flRed   = color.r() / 255.0f;
    const float flGreen = color.g() / 255.0f;
    const float flBlue  = color.b() / 255.0f;
    const float flAlpha = color.a() / 255.0f;

    const unsigned char ubRed   = (unsigned char)( flRed * 255.0f );
    const unsigned char ubGreen = (unsigned char)( flGreen * 255.0f );
    const unsigned char ubBlue  = (unsigned char)( flBlue * 255.0f );
    const unsigned char ubAlpha = (unsigned char)( flAlpha * 255.0f );

    // The material goes in explicitly: the mesh's vertex format comes from it,
    // and GetDynamicMesh() without it can hand back a mesh whose format does not
    // match the material at all -- the draw then writes the wrong fields and
    // nothing appears.  (CBeamSegDraw::Start did the same thing.)
    IMesh *pMesh = pRenderContext->GetDynamicMesh( true, NULL, NULL, g_pHL2SBLastBoundMaterial );
    if ( !pMesh )
        return 0;
    CMeshBuilder meshBuilder;

    // One quad, written exactly the way CFXLine::Draw() (game/client/fx_line.cpp)
    // writes the engine's own tracers: position, texcoord0, colour and normal,
    // MATERIAL_QUADS.  Staying identical to the working implementation matters
    // more here than any cleverness of my own.
    Vector vecTmp;

    meshBuilder.Begin( pMesh, MATERIAL_QUADS, 1 );

    // Start edge, u = 0
    VectorMA( start, -1.0f, vecHalfA, vecTmp );
    meshBuilder.Position3fv( vecTmp.Base() );
    meshBuilder.TexCoord2f( 0, 0.0f, textureStart );
    meshBuilder.Color4ub( ubRed, ubGreen, ubBlue, ubAlpha );
    meshBuilder.Normal3fv( vecAxis.Base() );
    meshBuilder.AdvanceVertex();

    // Start edge, u = 1
    VectorMA( start, 1.0f, vecHalfA, vecTmp );
    meshBuilder.Position3fv( vecTmp.Base() );
    meshBuilder.TexCoord2f( 0, 1.0f, textureStart );
    meshBuilder.Color4ub( ubRed, ubGreen, ubBlue, ubAlpha );
    meshBuilder.Normal3fv( vecAxis.Base() );
    meshBuilder.AdvanceVertex();

    // End edge, u = 1
    VectorMA( end, 1.0f, vecHalfA, vecTmp );
    meshBuilder.Position3fv( vecTmp.Base() );
    meshBuilder.TexCoord2f( 0, 1.0f, textureEnd );
    meshBuilder.Color4ub( ubRed, ubGreen, ubBlue, ubAlpha );
    meshBuilder.Normal3fv( vecAxis.Base() );
    meshBuilder.AdvanceVertex();

    // End edge, u = 0
    VectorMA( end, -1.0f, vecHalfA, vecTmp );
    meshBuilder.Position3fv( vecTmp.Base() );
    meshBuilder.TexCoord2f( 0, 0.0f, textureEnd );
    meshBuilder.Color4ub( ubRed, ubGreen, ubBlue, ubAlpha );
    meshBuilder.Normal3fv( vecAxis.Base() );
    meshBuilder.AdvanceVertex();

    meshBuilder.End();
    pMesh->Draw();

    return 0;
}
LUA_BINDING_END()

#define STENCIL_COMPARISON_FUNCTION StencilComparisonFunction_t
#define STENCIL_OPERATION StencilOperation_t

LUA_BINDING_BEGIN( Renders, SetStencilCompareFunction, "library", "Set the stencil compare function.", "client" )
{
    const int function = HL2SB_CheckRenderInteger( L, 1 );
    if ( function < STENCILCOMPARISONFUNCTION_NEVER || function > STENCILCOMPARISONFUNCTION_ALWAYS )
        return luaL_argerror( L, 1, "stencil compare function is out of range" );
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->SetStencilCompareFunction( static_cast<STENCIL_COMPARISON_FUNCTION>( function ) );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SetStencilEnable, "library", "Set the stencil enable.", "client" )
{
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->SetStencilEnable( LUA_BINDING_ARGUMENT( lua_toboolean, 1, "enable" ) );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SetStencilFailOperation, "library", "Set the stencil fail operation.", "client" )
{
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->SetStencilFailOperation( LUA_BINDING_ARGUMENT_ENUM( STENCIL_OPERATION, 1, "failOperation" ) );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SetStencilPassOperation, "library", "Set the stencil pass operation.", "client" )
{
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->SetStencilPassOperation( LUA_BINDING_ARGUMENT_ENUM( STENCIL_OPERATION, 1, "passOperation" ) );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SetStencilReferenceValue, "library", "Set the stencil reference value.", "client" )
{
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->SetStencilReferenceValue( LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "referenceValue" ) );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SetStencilTestMask, "library", "Set the stencil test mask.", "client" )
{
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->SetStencilTestMask( LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "testMask" ) );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SetStencilWriteMask, "library", "Set the stencil write mask.", "client" )
{
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->SetStencilWriteMask( LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "writeMask" ) );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SetStencilZFailOperation, "library", "Set the stencil z fail operation.", "client" )
{
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->SetStencilZFailOperation( LUA_BINDING_ARGUMENT_ENUM( STENCIL_OPERATION, 1, "zFailOperation" ) );
    return 0;
}
LUA_BINDING_END()

// render.ClearStencil() -- GMod contract: clear ONLY the stencil buffer
// (color and depth untouched).  The nvg addon wipes the template before it
// rewrites it every frame; without this binding the hook died at the call.
LUA_BINDING_BEGIN( Renders, ClearStencil, "library", "Clear the stencil buffer.", "client" )
{
    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->ClearBuffers( false, false, true );

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, ClearStencilBufferRectangle, "library", "Clear the stencil buffer rectangle.", "client" )
{
    int startX = LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "startX" );
    int startY = LUA_BINDING_ARGUMENT( luaL_checknumber, 2, "startY" );
    int endX = LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "endX" );
    int endY = LUA_BINDING_ARGUMENT( luaL_checknumber, 4, "endY" );
    int value = LUA_BINDING_ARGUMENT( luaL_checknumber, 5, "value" );

    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->ClearStencilBufferRectangle( startX, startY, endX, endY, value );

    return 0;
}
LUA_BINDING_END()

// ---------------------------------------------------------------------------
// HL2SB GMod compat: render.StartBeam( count ) / AddBeam( pos, width, t, color )
// / EndBeam() -- GMod's multi-point beam ribbon.  hl1sweps draws the egon beam
// and the tripmine laser through this triple; the engine's single-segment
// DrawBeam cannot express a bending multi-point strip.
//
// The points accumulate in a static buffer and EndBeam submits one camera-facing
// triangle strip, built exactly like DrawBeam above: position / texcoord0 /
// colour / normal from the CURRENT VIEW ORIGIN, material taken from the last
// render.SetMaterial.  Per-point width axis uses the neighbouring-point
// direction so the ribbon bends smoothly.
// ---------------------------------------------------------------------------
struct HL2SB_BeamPoint_t
{
    Vector vecPos;
    float flWidth;
    float flTexCoord;
    lua_Color color;
};

static CUtlVector<HL2SB_BeamPoint_t> s_HL2SBBeamPoints;

LUA_BINDING_BEGIN( Renders, StartBeam, "library", "Begins a multi-point beam. The count reserves the following AddBeam calls.", "client" )
{
    int nCount = (int)LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "count" );
    s_HL2SBBeamPoints.Purge();
    if ( nCount > 0 )
        s_HL2SBBeamPoints.EnsureCapacity( nCount );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, AddBeam, "library", "Adds a point to the beam started with StartBeam.", "client" )
{
    HL2SB_BeamPoint_t point;
    point.vecPos = LUA_BINDING_ARGUMENT( luaL_checkvector, 1, "position" );
    point.flWidth = (float)LUA_BINDING_ARGUMENT( luaL_checknumber, 2, "width" );
    point.flTexCoord = (float)LUA_BINDING_ARGUMENT( luaL_checknumber, 3, "texcoord" );
    point.color = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optcolor, 4, lua_Color( 255, 255, 255, 255 ), "color" );
    s_HL2SBBeamPoints.AddToTail( point );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, EndBeam, "library", "Draws the beam accumulated since StartBeam.", "client" )
{
    CUtlVector<HL2SB_BeamPoint_t> &points = s_HL2SBBeamPoints;
    if ( points.Count() < 2 )
    {
        points.Purge();
        return 0;
    }

    const Vector vecCameraPos = MainViewOrigin();
    IMaterial *pMaterial = const_cast< IMaterial * >( g_pHL2SBLastBoundMaterial );

    CMatRenderContextPtr pRenderContext( materials );
    IMesh *pMesh = pRenderContext->GetDynamicMesh( true, NULL, NULL, pMaterial );
    CMeshBuilder meshBuilder;

    meshBuilder.Begin( pMesh, MATERIAL_TRIANGLE_STRIP, points.Count() * 2 );

    Vector vecPrevDir = points[1].vecPos - points[0].vecPos;
    for ( int i = 0; i < points.Count(); ++i )
    {
        // Direction through this point: from the previous point to the next
        // (one-sided at the ends), so the ribbon bends with the beam.
        Vector vecDir;
        if ( i == 0 )
            vecDir = points[1].vecPos - points[0].vecPos;
        else if ( i == points.Count() - 1 )
            vecDir = points[i].vecPos - points[i - 1].vecPos;
        else
            vecDir = points[i + 1].vecPos - points[i - 1].vecPos;

        Vector vecWidth;
        CrossProduct( vecDir, points[i].vecPos - vecCameraPos, vecWidth );
        if ( vecWidth.LengthSqr() < 1e-6f )
        {
            CrossProduct( vecPrevDir, points[i].vecPos - vecCameraPos, vecWidth );
        }
        if ( vecWidth.LengthSqr() < 1e-12f )
        {
            // Beam points at the camera (or zero length here): any stable
            // world axis keeps the strip valid.
            Vector vecReference( 0.0f, 0.0f, 1.0f );
            if ( fabs( vecDir.z ) > 0.9f )
                vecReference.Init( 1.0f, 0.0f, 0.0f );
            CrossProduct( vecDir, vecReference, vecWidth );
        }
        VectorNormalize( vecWidth );
        vecPrevDir = vecDir;

        Vector vecHalf = vecWidth * ( points[i].flWidth * 0.5f );
        Vector vecTmp;
        const unsigned char ubRed = (unsigned char)points[i].color.r();
        const unsigned char ubGreen = (unsigned char)points[i].color.g();
        const unsigned char ubBlue = (unsigned char)points[i].color.b();
        const unsigned char ubAlpha = (unsigned char)points[i].color.a();

        // Strip order: left/right of each point, matching the DrawBeam quad
        // edge orientation so the texture does not flip mid-strip.
        VectorMA( points[i].vecPos, -1.0f, vecHalf, vecTmp );
        meshBuilder.Position3fv( vecTmp.Base() );
        meshBuilder.TexCoord2f( 0, 1.0f, points[i].flTexCoord );
        meshBuilder.Color4ub( ubRed, ubGreen, ubBlue, ubAlpha );
        meshBuilder.Normal3fv( vecWidth.Base() );
        meshBuilder.AdvanceVertex();

        VectorMA( points[i].vecPos, 1.0f, vecHalf, vecTmp );
        meshBuilder.Position3fv( vecTmp.Base() );
        meshBuilder.TexCoord2f( 0, 0.0f, points[i].flTexCoord );
        meshBuilder.Color4ub( ubRed, ubGreen, ubBlue, ubAlpha );
        meshBuilder.Normal3fv( vecWidth.Base() );
        meshBuilder.AdvanceVertex();
    }

    meshBuilder.End();
    pMesh->Draw();

    points.Purge();
    return 0;
}
LUA_BINDING_END()

// HL2SB GMod compat (2026-10-07, revised 2026-10-13): render.GetLightColor(
// position ) -- the reference shape is a VECTOR of light values (not a 0..255
// Color), which is what engine->ComputeLighting produces before any scaling.
// The hl1sweps weapon-glow matproxies feed the result straight into arithmetic
// and IMaterial:SetVector, so the old 0..255 Color answer was wrong on both
// the type and the range.  The reference binding passes bClamp=false: the
// value is what the lightcache computes and is usually 0..1, but a fully lit
// spot is allowed to exceed 1 instead of being capped.  Consumers that need a
// bounded value clamp themselves (the NVG addon clamps its bloom input to
// 0.45).
// For lighting along a surface normal, use render.ComputeLighting.
LUA_BINDING_BEGIN( Renders, GetLightColor, "library", "Returns the world lighting at the position as a color vector.", "client" )
{
    const Vector position = LUA_BINDING_ARGUMENT( luaL_checkvector, 1, "position" );

    Vector color( 1, 1, 1 );
    engine->ComputeLighting( position, NULL, false, color, NULL );

    lua_pushvector( L, color );
    return 1;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, ResetToneMappingScale, "library", "Applies the HDR scale immediately and resets the goal to one.", "client" )
{
    const float scale = static_cast<float>( LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "scale" ) );
    CMatRenderContextPtr context( materials );
    context->ResetToneMappingScale( scale );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SetGoalToneMappingScale, "library", "Sets the target HDR scale.", "client" )
{
    const float scale = static_cast<float>( LUA_BINDING_ARGUMENT( luaL_checknumber, 1, "scale" ) );
    CMatRenderContextPtr context( materials );
    context->SetGoalToneMappingScale( scale );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, TurnOnToneMapping, "library", "Advances tone mapping toward the target scale.", "client" )
{
    CMatRenderContextPtr context( materials );
    context->TurnOnToneMapping();
    return 0;
}
LUA_BINDING_END()

// HL2SB GMod compat (2026-10-07): render.GetToneMappingScaleLinear() -- the
// reference shape is a three-component Vector (x = output scale, y = lightmap
// scale, z = reflection scale); the hl1sweps matproxies index it component
// wise, so the old scalar answer broke them.
LUA_BINDING_BEGIN( Renders, GetToneMappingScaleLinear, "library", "Returns the linear tone mapping scale as a vector.", "client" )
{
    CMatRenderContextPtr pRenderContext( materials );
    lua_pushvector( L, pRenderContext->GetToneMappingScaleLinear() );
    return 1;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Renders, SetToneMappingScaleLinear, "library", "Sets the linear tone mapping scale.", "client" )
{
    const Vector &scales = luaL_checkvector( L, 1 );
    CMatRenderContextPtr context( materials );
    context->SetToneMappingScaleLinear( scales );
    return 0;
}
LUA_BINDING_END()

// HL2SB GMod compat (2026-10-07): DynamicLight( index [, elight ] ) -- creates
// (or reuses, keyed) an engine dynamic light and hands back a LIVE table view:
// every recognised field write lands directly in the engine light struct, and
// the light expires by itself once its DieTime passes.  GMod's key set is
// mixed-case (Pos/Size/DieTime/Brightness/Decay/MinLight/Style/Key/InnerAngle/
// OuterAngle/r/g/b/Dir/nomodel/noworld); the R/G/B spellings hl1sweps writes
// are accepted too so nothing degrades into a silent no-op.  Field writes must
// keep landing in the struct on EVERY write, so values are stashed under an
// internal "__<key>" double and both metamethods translate -- a plain rawset
// would make the second write to the same key bypass __newindex.
static int HL2SB_DynamicLightIndex( lua_State *L )
{
    if ( !lua_istable( L, 1 ) || !lua_isstring( L, 2 ) )
    {
        lua_pushnil( L );
        return 1;
    }
    lua_pushfstring( L, "__%s", lua_tostring( L, 2 ) );
    lua_rawget( L, 1 );
    return 1;
}

static byte HL2SB_DynamicLightColorByte( double value )
{
    // GMod's x64 setter truncates to int32 and stores its low byte. An
    // invalid conversion also stores zero in that byte; avoid undefined casts.
    if ( !( value > -2147483649.0 && value < 2147483648.0 ) )
        return 0;
    return static_cast<byte>( static_cast<int>( value ) );
}

static int HL2SB_DynamicLightNewIndex( lua_State *L )
{
    // [1]=table [2]=key [3]=value
    if ( !lua_istable( L, 1 ) || !lua_isstring( L, 2 ) )
        return 0;

    lua_getfield( L, 1, "__dlight" );
    dlight_t *dl = (dlight_t *)lua_touserdata( L, -1 );
    lua_pop( L, 1 );
    if ( dl == NULL )
        return 0;

    const char *pszKey = lua_tostring( L, 2 );

    // stash under the internal double first (rawset here never collides with
    // the metamethod, because the internal keys are never written from Lua)
    lua_pushfstring( L, "__%s", pszKey );
    lua_pushvalue( L, 3 );
    lua_rawset( L, 1 );

    // RGB are independent bytes. Brightness is the signed RGB exponent.
    // ARC9 customisation deliberately uses negative values to dim the model.
    if ( Q_stricmp( pszKey, "r" ) == 0 )
        dl->color.r = HL2SB_DynamicLightColorByte( luaL_checknumber( L, 3 ) );
    else if ( Q_stricmp( pszKey, "g" ) == 0 )
        dl->color.g = HL2SB_DynamicLightColorByte( luaL_checknumber( L, 3 ) );
    else if ( Q_stricmp( pszKey, "b" ) == 0 )
        dl->color.b = HL2SB_DynamicLightColorByte( luaL_checknumber( L, 3 ) );
    else if ( Q_stricmp( pszKey, "brightness" ) == 0 )
    {
        const int exponent = HL2SB_DynamicLightColorByte( luaL_checknumber( L, 3 ) );
        dl->color.exponent = static_cast<signed char>( exponent < 128 ? exponent : exponent - 256 );
    }
    else if ( Q_stricmp( pszKey, "Pos" ) == 0 && luaL_testudata( L, 3, "Vector" ) != NULL )
        dl->origin = luaL_checkvector( L, 3 );
    else if ( Q_stricmp( pszKey, "Dir" ) == 0 && luaL_testudata( L, 3, "Vector" ) != NULL )
        dl->m_Direction = luaL_checkvector( L, 3 );
    else if ( Q_stricmp( pszKey, "Size" ) == 0 && lua_isnumber( L, 3 ) )
        dl->radius = (float)lua_tonumber( L, 3 );
    else if ( Q_stricmp( pszKey, "DieTime" ) == 0 && lua_isnumber( L, 3 ) )
        dl->die = (float)lua_tonumber( L, 3 );
    else if ( Q_stricmp( pszKey, "Decay" ) == 0 && lua_isnumber( L, 3 ) )
        dl->decay = (float)lua_tonumber( L, 3 );
    else if ( Q_stricmp( pszKey, "MinLight" ) == 0 && lua_isnumber( L, 3 ) )
        dl->minlight = (float)lua_tonumber( L, 3 );
    else if ( Q_stricmp( pszKey, "Style" ) == 0 && lua_isnumber( L, 3 ) )
        dl->style = (int)lua_tonumber( L, 3 );
    else if ( Q_stricmp( pszKey, "Key" ) == 0 && lua_isnumber( L, 3 ) )
        dl->key = (int)lua_tonumber( L, 3 );
    else if ( Q_stricmp( pszKey, "InnerAngle" ) == 0 && lua_isnumber( L, 3 ) )
        dl->m_InnerAngle = (float)lua_tonumber( L, 3 );
    else if ( Q_stricmp( pszKey, "OuterAngle" ) == 0 && lua_isnumber( L, 3 ) )
        dl->m_OuterAngle = (float)lua_tonumber( L, 3 );
    // unrecognised keys (nomodel/noworld and everything else) are kept on the
    // table only -- the same "write accepted, engine side may ignore" answer
    return 0;
}

LUA_BINDING_BEGIN( Renders, DynamicLight, "library", "Creates or reuses a dynamic light with the given id and returns a live table view of it.", "client" )
{
    const int nKey = LUA_BINDING_ARGUMENT( luaL_checkint, 1, "index" );
    const bool bElight = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optboolean, 2, 0, "elight" );

    dlight_t *dl = bElight ? effects->CL_AllocElight( nKey ) : effects->CL_AllocDlight( nKey );

    lua_newtable( L );
    if ( dl != NULL )
    {
        lua_pushlightuserdata( L, dl );
        lua_setfield( L, -2, "__dlight" );

        if ( luaL_newmetatable( L, "HL2SB_DynamicLightView" ) )
        {
            // keep the metatable away from Lua's rawset semantics: hide it
            lua_pushboolean( L, 0 );
            lua_setfield( L, -2, "__metatable" );
            lua_pushcfunction( L, HL2SB_DynamicLightIndex );
            lua_setfield( L, -2, "__index" );
            lua_pushcfunction( L, HL2SB_DynamicLightNewIndex );
            lua_setfield( L, -2, "__newindex" );
        }
        lua_pop( L, 1 );
        luaL_getmetatable( L, "HL2SB_DynamicLightView" );
        lua_setmetatable( L, -2 );
    }
    return 1;
}
LUA_BINDING_END()

// Buffer Lua vertices until End so an interrupted script never leaves a native
// mesh locked or a render context retained across protected calls.
struct LuaMeshVertex
{
    Vector position;
    Vector normal;
    Vector tangent;
    Vector binormal;
    unsigned char color[4];
    unsigned char specular[4];
    float texcoord[8][4];
    float userData[4];
    float boneWeights[2];
    unsigned char boneIndices[3];
    bool hasUserData;
};

struct LuaStaticMesh
{
    IMesh *mesh;
    VertexFormat_t format;
    int vertexCount;
    bool destroyed;
};

static const char *kLuaStaticMeshType = "HL2SB.IMesh";
static LuaStaticMesh *s_LuaStaticMesh = NULL;
static lua_State *s_LuaStaticMeshState = NULL;
static int s_LuaStaticMeshRef = LUA_NOREF;

static void LuaStaticMeshDestroy(LuaStaticMesh *object)
{
    if (object->mesh && materials)
    {
        CMatRenderContextPtr context(materials);
        context->DestroyStaticMesh(object->mesh);
    }
    object->mesh = NULL;
    object->destroyed = true;
}

static int LuaStaticMeshGC(lua_State *state)
{
    LuaStaticMeshDestroy(static_cast<LuaStaticMesh *>(luaL_checkudata(state, 1, kLuaStaticMeshType)));
    return 0;
}

static int LuaStaticMeshIsValid(lua_State *state)
{
    LuaStaticMesh *object = static_cast<LuaStaticMesh *>(luaL_checkudata(state, 1, kLuaStaticMeshType));
    lua_pushboolean(state, !object->destroyed);
    return 1;
}

static int LuaStaticMeshToString(lua_State *state)
{
    LuaStaticMesh *object = static_cast<LuaStaticMesh *>(luaL_testudata(state, 1, kLuaStaticMeshType));
    if (!object || object->destroyed)
        lua_pushliteral(state, "IMesh [NULL]");
    else if (!object->mesh)
        lua_pushliteral(state, "IMesh [0 verts, 0 indices]");
    else
        lua_pushfstring(state, "IMesh [%d verts, %d indices]", object->mesh->VertexCount(), object->mesh->IndexCount());
    return 1;
}

static int LuaStaticMeshDraw(lua_State *state)
{
    LuaStaticMesh *object = static_cast<LuaStaticMesh *>(luaL_checkudata(state, 1, kLuaStaticMeshType));
    if (object->destroyed)
        return luaL_error(state, "attempt to draw a destroyed mesh");
    if (object->mesh && NumBoneWeights(object->format))
        return luaL_error(state, "use DrawSkinned for a mesh with bone weights");
    if (object->mesh)
        object->mesh->Draw();
    return 0;
}

static int LuaStaticMeshDrawSkinned(lua_State *state)
{
    LuaStaticMesh *object = static_cast<LuaStaticMesh *>(luaL_checkudata(state, 1, kLuaStaticMeshType));
    if (object->destroyed)
        return luaL_error(state, "attempt to draw a destroyed mesh");
    if (!object->mesh || !NumBoneWeights(object->format))
        return LuaStaticMeshDraw(state);

    luaL_checktype(state, 2, LUA_TTABLE);
    const bool multiply = luaL_optboolean(state, 3, false);
    const size_t tableLength = lua_objlen(state, 2);
    if (tableLength >= NUM_MODEL_TRANSFORMS)
        return luaL_argerror(state, 2, "too many bone matrices");
    const int boneCount = static_cast<int>(tableLength);

    VMatrix bones[NUM_MODEL_TRANSFORMS - 1];
    for (int i = 0; i < boneCount; ++i)
    {
        lua_rawgeti(state, 2, i + 1);
        bones[i] = luaL_checkvmatrix(state, -1);
        lua_pop(state, 1);
    }

    CMatRenderContextPtr context(materials);
    VMatrix modelMatrix;
    context->GetMatrix(MATERIAL_MODEL, &modelMatrix);
    VMatrix unusedBone;
    unusedBone.Identity();
    if (multiply)
        unusedBone = modelMatrix;
    for (int i = 0; i < NUM_MODEL_TRANSFORMS - 1; ++i)
    {
        const VMatrix bone = i >= boneCount ? unusedBone : (multiply ? modelMatrix * bones[i] : bones[i]);
        context->LoadBoneMatrix(i + 1, bone.As3x4());
    }

    const int previousBoneCount = context->GetCurrentNumBones();
    context->SetNumBoneWeights(NumBoneWeights(object->format));
    context->MatrixMode(MATERIAL_MODEL);
    context->PushMatrix();
    object->mesh->Draw();
    context->MatrixMode(MATERIAL_MODEL);
    context->PopMatrix();
    context->SetNumBoneWeights(previousBoneCount);
    return 0;
}

static int LuaCreateStaticMesh(lua_State *state)
{
    IMaterial *material = lua_isnoneornil(state, 1) ? NULL : luaL_checkmaterial(state, 1);
    const int boneWeights = luaL_optint(state, 2, 0);
    if (boneWeights > 0 && boneWeights != 2)
        return luaL_argerror(state, 2, "bone weight count must be 0 or 2");
    if (material)
        material->GetNumPasses(); // Precache the material before reading its vertex format.
    // A material-less GMod Mesh() still reserves four floats for shader data.
    VertexFormat_t format = material ? material->GetVertexFormat() :
        (VERTEX_POSITION | VERTEX_NORMAL | VERTEX_COLOR | VERTEX_TEXCOORD_SIZE(0, 2) | VERTEX_USERDATA_SIZE(4));
    if (!(format & VERTEX_POSITION))
        return luaL_argerror(state, 1, "material has no vertex position data");
    format &= ~(VERTEX_FORMAT_COMPRESSED | VERTEX_BONE_WEIGHT_MASK | VERTEX_BONE_INDEX);
    if (boneWeights == 2)
        format |= VERTEX_BONEWEIGHT(2) | VERTEX_BONE_INDEX;

    LuaStaticMesh *object = static_cast<LuaStaticMesh *>(lua_newuserdata(state, sizeof(LuaStaticMesh)));
    object->mesh = NULL;
    object->format = format;
    object->vertexCount = 0;
    object->destroyed = false;
    luaL_getmetatable(state, kLuaStaticMeshType);
    lua_setmetatable(state, -2);
    return 1;
}

static CUtlVector<LuaMeshVertex> s_LuaMeshVertices;
static bool s_LuaMeshBuilding = false;
static int s_LuaMeshLimit = 0;
static int s_LuaMeshPrimitive = MATERIAL_TRIANGLES;
static int s_LuaMeshCount = 0;
static int s_LuaMeshWritten = 0;

static void LuaInitMeshVertices(LuaMeshVertex *vertices, int vertexCount)
{
    Q_memset(vertices, 0, sizeof(LuaMeshVertex) * vertexCount);
    for (int i = 0; i < vertexCount; ++i)
    {
        Q_memset(vertices[i].color, 255, sizeof(vertices[i].color));
        vertices[i].boneWeights[0] = 1.0f;
    }
}

static void LuaWriteMeshVertices(IMesh *mesh, MaterialPrimitiveType_t primitive, int count,
    const LuaMeshVertex *vertices, int vertexCount, bool tableAttributes, bool skinned)
{
    CMeshBuilder builder;
    builder.Begin(mesh, primitive, count);
    const VertexFormat_t format = mesh->GetVertexFormat();
    const bool tangent = (format & VERTEX_TANGENT_T) != 0;
    const bool binormal = (format & VERTEX_TANGENT_S) != 0;
    const bool specular = (format & VERTEX_SPECULAR) != 0;
    const bool userData = UserDataSize(format) >= 4;
    const bool boneData = skinned && NumBoneWeights(format) == 2;
    for (int i = 0; i < vertexCount; ++i)
    {
        const LuaMeshVertex &vertex = vertices[i];
        builder.Position3fv(vertex.position.Base());
        builder.Normal3fv(vertex.normal.Base());
        builder.Color4ubv(vertex.color);
        if (specular)
            builder.Specular4ubv(vertex.specular);
        if (tangent)
            builder.TangentT3fv(vertex.tangent.Base());
        if (binormal)
            builder.TangentS3fv(vertex.binormal.Base());
        if (userData)
        {
            if (tableAttributes || vertex.hasUserData)
                builder.UserData(vertex.userData);
            else
            {
                // VertexLitGeneric's flashlight pass can read a tangent even
                // when the Lua mesh only supplied position, normal and UV.
                const Vector axis = fabsf(vertex.normal.z) < 0.9f ? Vector(0, 0, 1) : Vector(0, 1, 0);
                Vector tangent;
                CrossProduct(axis, vertex.normal, tangent);
                if (VectorNormalize(tangent) == 0.0f)
                    tangent.Init(1, 0, 0);
                const float defaultUserData[4] = {tangent.x, tangent.y, tangent.z, 1.0f};
                builder.UserData(defaultUserData);
            }
        }
        if (boneData)
        {
            builder.BoneWeight(0, vertex.boneWeights[0]);
            builder.BoneWeight(1, vertex.boneWeights[1]);
            for (int j = 0; j < 3; ++j)
                builder.BoneMatrix(j, vertex.boneIndices[j]);
            builder.BoneMatrix(3, 0);
        }
        for (int channel = 0; channel < 8; ++channel)
        {
            const float *uv = vertex.texcoord[channel];
            switch (TexCoordSize(channel, format))
            {
            case 1: builder.TexCoord1f(channel, uv[0]); break;
            case 2: builder.TexCoord2fv(channel, uv); break;
            case 3: builder.TexCoord3fv(channel, uv); break;
            case 4: builder.TexCoord4fv(channel, uv); break;
            }
        }
        builder.AdvanceVertex();
    }
    builder.End();
}

static void LuaMeshReadField(lua_State *state, const char *name)
{
    lua_pushstring(state, name);
    lua_rawget(state, -2);
}

static void LuaMeshReadVector(lua_State *state, const char *name, Vector &value)
{
    LuaMeshReadField(state, name);
    if (!lua_isnil(state, -1))
        value = luaL_checkvector(state, -1);
    lua_pop(state, 1);
}

static float LuaMeshReadFloat(lua_State *state, const char *name)
{
    LuaMeshReadField(state, name);
    const float value = static_cast<float>(luaL_optnumber(state, -1, 0));
    lua_pop(state, 1);
    return value;
}

static void LuaMeshReadBoneWeights(lua_State *state, LuaMeshVertex &vertex)
{
    LuaMeshReadField(state, "weights");
    if (!lua_isnil(state, -1))
    {
        luaL_checktype(state, -1, LUA_TTABLE);
        for (int i = 0; i < 3; ++i)
        {
            lua_rawgeti(state, -1, i + 1);
            if (lua_isnil(state, -1))
            {
                lua_pop(state, 1);
                break;
            }
            luaL_checktype(state, -1, LUA_TTABLE);
            LuaMeshReadField(state, "bone");
            const int bone = HL2SB_CheckRenderInteger(state, -1);
            lua_pop(state, 1);
            if (bone < 0 || bone >= NUM_MODEL_TRANSFORMS)
                luaL_error(state, "invalid bone index in mesh weights");
            const float weight = LuaMeshReadFloat(state, "weight");
            if (!(weight >= 0 && weight <= 1))
                luaL_error(state, "invalid weight in mesh weights");
            vertex.boneIndices[i] = static_cast<unsigned char>(bone);
            if (i < 2)
                vertex.boneWeights[i] = weight;
            lua_pop(state, 1);
        }
    }
    lua_pop(state, 1);
}

static int LuaStaticMeshBuildFromTriangles(lua_State *state)
{
    LuaStaticMesh *object = static_cast<LuaStaticMesh *>(luaL_checkudata(state, 1, kLuaStaticMeshType));
    if (object->destroyed)
        return luaL_error(state, "attempt to build a destroyed mesh");
    if (s_LuaMeshBuilding)
        return luaL_error(state, "cannot build a mesh during mesh.Begin");
    luaL_checktype(state, 2, LUA_TTABLE);
    const size_t length = lua_objlen(state, 2);
    if (length > 65535)
        return luaL_argerror(state, 2, "too many mesh vertices");
    const int vertexCount = static_cast<int>(length - length % 3);
    if (vertexCount == 0)
        return 0;
    if (object->mesh && object->vertexCount != vertexCount)
        return luaL_error(state, "rebuilt mesh must have the same vertex count");

    LuaMeshVertex *vertices = static_cast<LuaMeshVertex *>(lua_newuserdata(state, sizeof(LuaMeshVertex) * vertexCount));
    LuaInitMeshVertices(vertices, vertexCount);
    for (int i = 0; i < vertexCount; ++i)
    {
        lua_rawgeti(state, 2, i + 1);
        luaL_checktype(state, -1, LUA_TTABLE);
        LuaMeshVertex &vertex = vertices[i];
        LuaMeshReadVector(state, "pos", vertex.position);
        LuaMeshReadVector(state, "normal", vertex.normal);
        LuaMeshReadVector(state, "tangent", vertex.tangent);
        LuaMeshReadVector(state, "binormal", vertex.binormal);
        vertex.texcoord[0][0] = LuaMeshReadFloat(state, "u");
        vertex.texcoord[0][1] = LuaMeshReadFloat(state, "v");
        vertex.texcoord[1][0] = LuaMeshReadFloat(state, "u1");
        vertex.texcoord[1][1] = LuaMeshReadFloat(state, "v1");
        LuaMeshReadField(state, "color");
        if (!lua_isnil(state, -1))
        {
            const lua_Color color = luaL_checkcolor(state, -1);
            vertex.color[0] = color.r();
            vertex.color[1] = color.g();
            vertex.color[2] = color.b();
            vertex.color[3] = color.a();
        }
        lua_pop(state, 1);
        LuaMeshReadField(state, "userdata");
        if (!lua_isnil(state, -1))
        {
            luaL_checktype(state, -1, LUA_TTABLE);
            for (int j = 0; j < 4; ++j)
            {
                lua_rawgeti(state, -1, j + 1);
                vertex.userData[j] = static_cast<float>(luaL_optnumber(state, -1, 0));
                lua_pop(state, 1);
            }
        }
        lua_pop(state, 1);
        if (NumBoneWeights(object->format))
            LuaMeshReadBoneWeights(state, vertex);
        lua_pop(state, 1);
    }

    {
        CMatRenderContextPtr context(materials);
        IMesh *mesh = context->CreateStaticMesh(object->format, TEXTURE_GROUP_OTHER);
        if (mesh)
        {
            LuaWriteMeshVertices(mesh, MATERIAL_TRIANGLES, vertexCount / 3, vertices, vertexCount, true,
                NumBoneWeights(object->format) != 0);
            if (object->mesh)
                context->DestroyStaticMesh(object->mesh);
            object->mesh = mesh;
            object->vertexCount = vertexCount;
            return 0;
        }
    }
    return luaL_error(state, "could not create static mesh");
}

void HL2SB_AbortLuaMesh()
{
    s_LuaMeshBuilding = false;
    s_LuaMeshLimit = 0;
    s_LuaMeshWritten = 0;
    s_LuaMeshVertices.RemoveAll();
    s_LuaStaticMesh = NULL;
    if (s_LuaStaticMeshState && s_LuaStaticMeshRef != LUA_NOREF)
        luaL_unref(s_LuaStaticMeshState, LUA_REGISTRYINDEX, s_LuaStaticMeshRef);
    s_LuaStaticMeshState = NULL;
    s_LuaStaticMeshRef = LUA_NOREF;
}

static int LuaMeshVertexCount(int primitive, int count, int limit)
{
    if (count < 1 || count > limit) return 0;
    int vertices = 0;
    switch (primitive)
    {
    case MATERIAL_POINTS:
    case MATERIAL_LINE_LOOP: vertices = count; break;
    case MATERIAL_LINES: vertices = count * 2; break;
    case MATERIAL_TRIANGLES: vertices = count * 3; break;
    case MATERIAL_TRIANGLE_STRIP: vertices = count + 2; break;
    case MATERIAL_LINE_STRIP: vertices = count + 1; break;
    case MATERIAL_POLYGON: if (count >= 3) vertices = count; break;
    case MATERIAL_QUADS: vertices = count * 4; break;
    default: break;
    }
    int indices = vertices;
    if (primitive == MATERIAL_QUADS) indices = count * 6;
    else if (primitive == MATERIAL_POLYGON) indices = (count - 2) * 3;
    else if (primitive == MATERIAL_LINE_STRIP || primitive == MATERIAL_LINE_LOOP) indices = count * 2;
    return vertices <= limit && indices <= limit ? vertices : 0;
}

static int mesh_Begin(lua_State *state)
{
    if (s_LuaMeshBuilding)
    {
        HL2SB_AbortLuaMesh();
        return luaL_error(state, "mesh.Begin called before mesh.End");
    }
    LuaStaticMesh *object = static_cast<LuaStaticMesh *>(luaL_testudata(state, 1, kLuaStaticMeshType));
    const int first = object ? 2 : 1;
    if (object && object->destroyed)
        return luaL_error(state, "attempt to build a destroyed mesh");
    const lua_Number primitiveValue = luaL_checknumber(state, first);
    const lua_Number countValue = luaL_checknumber(state, first + 1);
    const int limit = object ? 65535 : 32768;
    if (!(primitiveValue >= 0 && primitiveValue < 8 && countValue >= 1 && countValue <= limit))
        return luaL_error(state, "Invalid mesh primitive or vertex count");
    const int primitive = (int)primitiveValue;
    const int count = (int)countValue;
    const int vertices = LuaMeshVertexCount(primitive, count, limit);
    if (!vertices) return luaL_error(state, "Invalid mesh primitive or vertex count");
    if (object && object->mesh && object->vertexCount != vertices)
        return luaL_error(state, "rebuilt mesh must have the same vertex count");
    s_LuaMeshVertices.SetCount(vertices);
    LuaInitMeshVertices(s_LuaMeshVertices.Base(), vertices);
    s_LuaMeshPrimitive = primitive;
    s_LuaMeshCount = count;
    s_LuaMeshLimit = vertices;
    s_LuaMeshBuilding = true;
    s_LuaMeshWritten = 0;
    if (object)
    {
        lua_pushvalue(state, 1);
        s_LuaStaticMeshRef = luaL_ref(state, LUA_REGISTRYINDEX);
        s_LuaStaticMeshState = state;
        s_LuaStaticMesh = object;
    }
    return 0;
}

static LuaMeshVertex *LuaMeshCurrent(lua_State *state)
{
    if (!s_LuaMeshBuilding)
    {
        luaL_error(state, "mesh vertex operation without mesh.Begin");
        return NULL;
    }
    const int index = s_LuaMeshWritten;
    return index < s_LuaMeshLimit ? s_LuaMeshVertices.Base() + index : NULL;
}

static int mesh_Position(lua_State *state)
{
    LuaMeshVertex *vertex = LuaMeshCurrent(state);
    if (!vertex) return 0;
    if (lua_isnumber(state, 1))
        vertex->position.Init((float)luaL_checknumber(state, 1),
            (float)luaL_checknumber(state, 2), (float)luaL_checknumber(state, 3));
    else
        vertex->position = luaL_checkvector(state, 1);
    return 0;
}

static int mesh_Normal(lua_State *state)
{
    LuaMeshVertex *vertex = LuaMeshCurrent(state);
    if (!vertex) return 0;
    if (lua_isnumber(state, 1))
        vertex->normal.Init((float)luaL_checknumber(state, 1),
            (float)luaL_checknumber(state, 2), (float)luaL_checknumber(state, 3));
    else
        vertex->normal = luaL_checkvector(state, 1);
    return 0;
}

static int mesh_TexCoord(lua_State *state)
{
    LuaMeshVertex *vertex = LuaMeshCurrent(state);
    if (!vertex) return 0;
    int channel;
    if (!HL2SB_TryRenderInteger(luaL_checknumber(state, 1), channel) || channel < 0 || channel >= 8)
        return 0;
    const int dimensions = MIN(lua_gettop(state) - 1, 4);
    for (int i = 0; i < dimensions; ++i)
        vertex->texcoord[channel][i] = (float)luaL_checknumber(state, i + 2);
    return 0;
}

static int mesh_Color(lua_State *state)
{
    LuaMeshVertex *vertex = LuaMeshCurrent(state);
    if (!vertex) return 0;
    int color[4];
    for (int i = 0; i < 4; ++i)
        color[i] = HL2SB_CheckRenderInteger(state, i + 1);
    for (int i = 0; i < 4; ++i)
        vertex->color[i] = static_cast<unsigned char>(color[i]);
    return 0;
}

static int mesh_Color32(lua_State *state)
{
    LuaMeshVertex *vertex = LuaMeshCurrent(state);
    if (!vertex) return 0;
    const lua_Color color = luaL_checkcolor(state, 1);
    vertex->color[0] = (unsigned char)color.r();
    vertex->color[1] = (unsigned char)color.g();
    vertex->color[2] = (unsigned char)color.b();
    vertex->color[3] = (unsigned char)color.a();
    return 0;
}

static int mesh_Specular(lua_State *state)
{
    LuaMeshVertex *vertex = LuaMeshCurrent(state);
    if (!vertex)
        return 0;
    unsigned char color[4];
    for (int i = 0; i < 4; ++i)
        color[i] = static_cast<unsigned char>(HL2SB_CheckRenderInteger(state, i + 1));
    Q_memcpy(vertex->specular, color, sizeof(color));
    return 0;
}

static int OPGM_MeshTangent(lua_State *state, Vector LuaMeshVertex::*field)
{
    LuaMeshVertex *vertex = LuaMeshCurrent(state);
    if (!vertex)
        return 0;
    Vector &tangent = vertex->*field;
    if (lua_type(state, 1) == LUA_TNUMBER)
        tangent.Init((float)luaL_checknumber(state, 1), (float)luaL_checknumber(state, 2),
            (float)luaL_checknumber(state, 3));
    else
        tangent = luaL_checkvector(state, 1);
    return 0;
}

static int mesh_TangentS(lua_State *state)
{
    return OPGM_MeshTangent(state, &LuaMeshVertex::binormal);
}

static int mesh_TangentT(lua_State *state)
{
    return OPGM_MeshTangent(state, &LuaMeshVertex::tangent);
}

static int mesh_UserData(lua_State *state)
{
    LuaMeshVertex *vertex = LuaMeshCurrent(state);
    if (!vertex)
        return 0;
    float userData[4];
    for (int i = 0; i < 4; ++i)
        userData[i] = static_cast<float>(luaL_checknumber(state, i + 1));
    Q_memcpy(vertex->userData, userData, sizeof(userData));
    vertex->hasUserData = true;
    return 0;
}

static int mesh_VertexCount(lua_State *state)
{
    if (!s_LuaMeshBuilding)
        return luaL_error(state, "cannot call mesh.VertexCount if no mesh was started using mesh.Begin");
    lua_pushinteger(state, s_LuaMeshWritten);
    return 1;
}

static void OPGM_AppendMeshQuad(const Vector (&corners)[4], const Vector &normal, const lua_Color &color)
{
    static const float texcoord[4][2] = { {1, 1}, {0, 1}, {0, 0}, {1, 0} };
    for (int i = 0; i < 4 && s_LuaMeshWritten < s_LuaMeshLimit; ++i)
    {
        LuaMeshVertex &vertex = s_LuaMeshVertices[s_LuaMeshWritten++];
        vertex.position = corners[i];
        vertex.normal = normal;
        vertex.color[0] = color.r();
        vertex.color[1] = color.g();
        vertex.color[2] = color.b();
        vertex.color[3] = color.a();
        vertex.texcoord[0][0] = texcoord[i][0];
        vertex.texcoord[0][1] = texcoord[i][1];
    }
}

static int mesh_Quad(lua_State *state)
{
    if (!s_LuaMeshBuilding)
        return luaL_error(state, "cannot call mesh.Quad if no mesh was started using mesh.Begin");
    const Vector corners[4] = {luaL_checkvector(state, 1), luaL_checkvector(state, 2),
        luaL_checkvector(state, 3), luaL_checkvector(state, 4)};
    const lua_Color color = luaL_checkcolor(state, 5);
    Vector normal = (corners[1] - corners[0]).Cross(corners[2] - corners[0]);
    VectorNormalize(normal);
    OPGM_AppendMeshQuad(corners, normal, color);
    return 0;
}

static int mesh_QuadEasy(lua_State *state)
{
    if (!s_LuaMeshBuilding)
        return luaL_error(state, "cannot call mesh.QuadEasy if no mesh was started using mesh.Begin");
    const Vector position = luaL_checkvector(state, 1);
    const Vector normal = luaL_checkvector(state, 2);
    const float halfWidth = 0.5f * static_cast<float>(luaL_checknumber(state, 3));
    const float halfHeight = 0.5f * static_cast<float>(luaL_checknumber(state, 4));
    const lua_Color color = luaL_checkcolor(state, 5);
    const float rotation = lua_type(state, 6) == LUA_TNUMBER ? static_cast<float>(lua_tonumber(state, 6)) : 0.0f;

    Vector right, up;
    VectorVectors(normal, right, up);
    float sine, cosine;
    SinCos(DEG2RAD(rotation), &sine, &cosine);
    const Vector horizontal = (right * cosine - up * sine) * halfWidth;
    const Vector vertical = (up * cosine + right * sine) * halfHeight;
    const Vector corners[4] = {position + horizontal + vertical, position - horizontal + vertical,
        position - horizontal - vertical, position + horizontal - vertical};
    OPGM_AppendMeshQuad(corners, normal, color);
    return 0;
}

static int mesh_BoneData(lua_State *state)
{
    LuaMeshVertex *vertex = LuaMeshCurrent(state);
    if (!vertex)
        return 0;
    if (!s_LuaStaticMesh || !NumBoneWeights(s_LuaStaticMesh->format))
        return luaL_error(state, "mesh has no bone weights");
    const int slot = HL2SB_CheckRenderInteger(state, 1);
    const int bone = HL2SB_CheckRenderInteger(state, 2);
    luaL_argcheck(state, slot >= 0 && slot < 3, 1, "invalid vertex bone slot");
    luaL_argcheck(state, bone >= 0 && bone < NUM_MODEL_TRANSFORMS, 2, "invalid bone matrix index");
    if (slot < 2)
    {
        const float weight = static_cast<float>(luaL_checknumber(state, 3));
        luaL_argcheck(state, weight >= 0 && weight <= 1, 3, "invalid vertex bone weight");
        vertex->boneWeights[slot] = weight;
    }
    vertex->boneIndices[slot] = static_cast<unsigned char>(bone);
    return 0;
}

static int mesh_AdvanceVertex(lua_State *state)
{
    if (LuaMeshCurrent(state))
        ++s_LuaMeshWritten;
    return 0;
}

static int mesh_End(lua_State *state)
{
    if (!s_LuaMeshBuilding) return luaL_error(state, "mesh.End without mesh.Begin");
    int vertices = s_LuaMeshWritten;
    if (s_LuaMeshPrimitive == MATERIAL_QUADS) vertices -= vertices % 4;
    else if (s_LuaMeshPrimitive == MATERIAL_TRIANGLES) vertices -= vertices % 3;
    else if (s_LuaMeshPrimitive == MATERIAL_LINES) vertices -= vertices % 2;
    else if ((s_LuaMeshPrimitive == MATERIAL_POLYGON || s_LuaMeshPrimitive == MATERIAL_TRIANGLE_STRIP ||
        s_LuaMeshPrimitive == MATERIAL_LINE_LOOP) && vertices < 3) vertices = 0;
    else if (s_LuaMeshPrimitive == MATERIAL_LINE_STRIP && vertices < 2) vertices = 0;
    s_LuaMeshBuilding = false;
    if (vertices == 0) { HL2SB_AbortLuaMesh(); return 0; }
    // All argument checks are complete before acquiring native resources.
    CMatRenderContextPtr context(materials);
    LuaStaticMesh *object = s_LuaStaticMesh;
    if (object && object->destroyed)
    {
        HL2SB_AbortLuaMesh();
        return luaL_error(state, "attempt to build a destroyed mesh");
    }
    IMesh *mesh = object ? context->CreateStaticMesh(object->format, TEXTURE_GROUP_OTHER) :
        context->GetDynamicMesh(false, NULL, NULL, g_pHL2SBLastBoundMaterial);
    if (mesh)
    {
        LuaWriteMeshVertices(mesh, (MaterialPrimitiveType_t)s_LuaMeshPrimitive, s_LuaMeshCount,
            s_LuaMeshVertices.Base(), vertices, false, object && NumBoneWeights(object->format));
        if (object)
        {
            if (object->mesh)
                context->DestroyStaticMesh(object->mesh);
            object->mesh = mesh;
            object->vertexCount = s_LuaMeshLimit;
        }
        else
            mesh->Draw();
    }
    HL2SB_AbortLuaMesh();
    if (object && !mesh)
        return luaL_error(state, "could not create static mesh");
    return 0;
}

static const luaL_Reg mesh_funcs[] = {
    {"Begin", mesh_Begin}, {"End", mesh_End},
    {"Position", mesh_Position}, {"Normal", mesh_Normal},
    {"TexCoord", mesh_TexCoord}, {"Color", mesh_Color},
    {"Color32", mesh_Color32}, {"BoneData", mesh_BoneData}, {"AdvanceVertex", mesh_AdvanceVertex},
    {"Specular", mesh_Specular}, {"TangentS", mesh_TangentS}, {"TangentT", mesh_TangentT},
    {"UserData", mesh_UserData}, {"VertexCount", mesh_VertexCount}, {"Quad", mesh_Quad}, {"QuadEasy", mesh_QuadEasy},
    {NULL, NULL}
};

#endif  // CLIENT_DLL

/*
** Open render library
*/
LUALIB_API int luaopen_render( lua_State *L )
{
    LUA_REGISTRATION_COMMIT_LIBRARY( Renders );

#ifdef CLIENT_DLL
    extern void HL2SB_LuaOpenVideo( lua_State * );
    HL2SB_LuaOpenVideo( L );
    lua_pushcfunction( L, HL2SB_LuaSetDOFMode );
    lua_setglobal( L, "DOFModeHack" );
    lua_getfield(L, -1, "GetViewEntity");
    lua_setglobal(L, "GetViewEntity");
    lua_pushcfunction( L, luasrc_GetRenderTarget );
    lua_setglobal( L, "GetRenderTarget" );
    lua_pushcfunction( L, luasrc_GetRenderTargetEx );
    lua_setglobal( L, "GetRenderTargetEx" );
    lua_pushinteger( L, RT_SIZE_FULL_FRAME_BUFFER );
    lua_setglobal( L, "RT_SIZE_FULL_FRAME_BUFFER" );
    lua_pushinteger( L, RT_SIZE_NO_CHANGE );
    lua_setglobal( L, "RT_SIZE_NO_CHANGE" );
    lua_pushinteger( L, RT_SIZE_LITERAL );
    lua_setglobal( L, "RT_SIZE_LITERAL" );
    lua_pushinteger( L, MATERIAL_RT_DEPTH_SHARED );
    lua_setglobal( L, "MATERIAL_RT_DEPTH_SHARED" );
    lua_pushinteger( L, MATERIAL_RT_DEPTH_SEPARATE );
    lua_setglobal( L, "MATERIAL_RT_DEPTH_SEPARATE" );
    lua_pushinteger( L, MATERIAL_RT_DEPTH_NONE );
    lua_setglobal( L, "MATERIAL_RT_DEPTH_NONE" );
    lua_pushinteger( L, -1 );
    lua_setglobal( L, "IMAGE_FORMAT_DEFAULT" );
    lua_pushinteger( L, IMAGE_FORMAT_RGBA8888 );
    lua_setglobal( L, "IMAGE_FORMAT_RGBA8888" );
    lua_pushinteger( L, IMAGE_FORMAT_RGB888 );
    lua_setglobal( L, "IMAGE_FORMAT_RGB888" );
    lua_pushinteger( L, IMAGE_FORMAT_BGR888 );
    lua_setglobal( L, "IMAGE_FORMAT_BGR888" );
    lua_pushinteger( L, IMAGE_FORMAT_BGRA8888 );
    lua_setglobal( L, "IMAGE_FORMAT_BGRA8888" );

    // HL2SB: the cam library -- cam.Start( {type="3D"/"2D", ...} ) / cam.End() /
    // cam.IgnoreZ().  The content render.lua shim builds cam.Start3D/Start2D on
    // top of these.
    luaL_register( L, "cam", cam_funcs );
    lua_pop( L, 1 );
    HL2SB_AbortLuaMesh();
    if (luaL_newmetatable(L, kLuaStaticMeshType))
    {
        lua_pushvalue(L, -1); lua_setfield(L, -2, "__index");
        lua_pushcfunction(L, LuaStaticMeshGC); lua_setfield(L, -2, "__gc");
        lua_pushcfunction(L, LuaStaticMeshToString); lua_setfield(L, -2, "__tostring");
        lua_pushcfunction(L, LuaStaticMeshGC); lua_setfield(L, -2, "Destroy");
        lua_pushcfunction(L, LuaStaticMeshDraw); lua_setfield(L, -2, "Draw");
        lua_pushcfunction(L, LuaStaticMeshDrawSkinned); lua_setfield(L, -2, "DrawSkinned");
        lua_pushcfunction(L, LuaStaticMeshBuildFromTriangles); lua_setfield(L, -2, "BuildFromTriangles");
        lua_pushcfunction(L, LuaStaticMeshIsValid); lua_setfield(L, -2, "IsValid");
    }
    lua_pop(L, 1);
    lua_pushcfunction(L, LuaCreateStaticMesh);
    lua_setglobal(L, "Mesh");
    luaL_register(L, "mesh", mesh_funcs);
    lua_pop(L, 1);
    const char *primitiveNames[] = {"MATERIAL_POINTS", "MATERIAL_LINES", "MATERIAL_TRIANGLES",
        "MATERIAL_TRIANGLE_STRIP", "MATERIAL_LINE_STRIP", "MATERIAL_LINE_LOOP",
        "MATERIAL_POLYGON", "MATERIAL_QUADS"};
    for (int i = 0; i < ARRAYSIZE(primitiveNames); ++i)
    {
        lua_pushinteger(L, i);
        lua_setglobal(L, primitiveNames[i]);
    }

    LUA_SET_ENUM_LIB_BEGIN( L, "MATERIAL_FOG" );
    lua_pushenum_nobare( L, MATERIAL_FOG_NONE, "NONE" );
    lua_pushenum_nobare( L, MATERIAL_FOG_LINEAR, "LINEAR" );
    lua_pushenum_nobare( L, MATERIAL_FOG_LINEAR_BELOW_FOG_Z, "LINEAR_BELOW_FOG_Z" );
    LUA_SET_ENUM_LIB_END( L );

    LUA_SET_ENUM_LIB_BEGIN( L, "CULL_MODE" );
    lua_pushenum( L, MaterialCullMode_t::MATERIAL_CULLMODE_CCW, "COUNTER_CLOCKWISE" );
    lua_pushenum( L, MaterialCullMode_t::MATERIAL_CULLMODE_CW, "CLOCKWISE" );
    LUA_SET_ENUM_LIB_END( L );
    lua_pushinteger( L, MATERIAL_CULLMODE_CCW ); lua_setglobal( L, "MATERIAL_CULLMODE_CCW" );
    lua_pushinteger( L, MATERIAL_CULLMODE_CW ); lua_setglobal( L, "MATERIAL_CULLMODE_CW" );

    LUA_SET_ENUM_LIB_BEGIN( L, "STENCIL_COMPARISON_FUNCTION" );
    lua_pushenum( L, StencilComparisonFunction_t::STENCILCOMPARISONFUNCTION_NEVER, "NEVER" );
    lua_pushenum( L, StencilComparisonFunction_t::STENCILCOMPARISONFUNCTION_LESS, "LESS" );
    lua_pushenum( L, StencilComparisonFunction_t::STENCILCOMPARISONFUNCTION_EQUAL, "EQUAL" );
    lua_pushenum( L, StencilComparisonFunction_t::STENCILCOMPARISONFUNCTION_LESSEQUAL, "LESS_OR_EQUAL" );
    lua_pushenum( L, StencilComparisonFunction_t::STENCILCOMPARISONFUNCTION_GREATER, "GREATER" );
    lua_pushenum( L, StencilComparisonFunction_t::STENCILCOMPARISONFUNCTION_NOTEQUAL, "NOT_EQUAL" );
    lua_pushenum( L, StencilComparisonFunction_t::STENCILCOMPARISONFUNCTION_GREATEREQUAL, "GREATER_OR_EQUAL" );
    lua_pushenum( L, StencilComparisonFunction_t::STENCILCOMPARISONFUNCTION_ALWAYS, "ALWAYS" );
    LUA_SET_ENUM_LIB_END( L );

    static const char * const stencilCompareGlobals[] = {
        "STENCILCOMPARISONFUNCTION_NEVER", "STENCILCOMPARISONFUNCTION_LESS",
        "STENCILCOMPARISONFUNCTION_EQUAL", "STENCILCOMPARISONFUNCTION_LESSEQUAL",
        "STENCILCOMPARISONFUNCTION_GREATER", "STENCILCOMPARISONFUNCTION_NOTEQUAL",
        "STENCILCOMPARISONFUNCTION_GREATEREQUAL", "STENCILCOMPARISONFUNCTION_ALWAYS"
    };
    static const char * const stencilOperationGlobals[] = {
        "STENCILOPERATION_KEEP", "STENCILOPERATION_ZERO", "STENCILOPERATION_REPLACE",
        "STENCILOPERATION_INCRSAT", "STENCILOPERATION_DECRSAT", "STENCILOPERATION_INVERT",
        "STENCILOPERATION_INCR", "STENCILOPERATION_DECR"
    };
    for ( int i = 0; i < ARRAYSIZE( stencilCompareGlobals ); ++i ) {
        lua_pushinteger( L, i + 1 );
        lua_setglobal( L, stencilCompareGlobals[i] );
        lua_pushinteger( L, i + 1 );
        lua_setglobal( L, stencilOperationGlobals[i] );
    }

    // HL2SB: the light types render.SetLocalModelLights takes
    // (https://wiki.facepunch.com/gmod/Enums/MATERIAL_LIGHT).  lua_pushenum publishes
    // both the short name ( MATERIAL_LIGHT_POINT ) and the table field
    // ( MATERIAL_LIGHT.POINT ), so GMod Lua finds the global it expects.
    LUA_SET_ENUM_LIB_BEGIN( L, "MATERIAL_LIGHT" );
    lua_pushenum( L, MATERIAL_LIGHT_DISABLE, "DISABLE" );
    lua_pushenum( L, MATERIAL_LIGHT_POINT, "POINT" );
    lua_pushenum( L, MATERIAL_LIGHT_DIRECTIONAL, "DIRECTIONAL" );
    lua_pushenum( L, MATERIAL_LIGHT_SPOT, "SPOT" );
    LUA_SET_ENUM_LIB_END( L );

    LUA_SET_ENUM_LIB_BEGIN( L, "STENCIL_OPERATION" );
    lua_pushenum( L, StencilOperation_t::STENCILOPERATION_KEEP, "KEEP" );
    lua_pushenum( L, StencilOperation_t::STENCILOPERATION_ZERO, "ZERO" );
    lua_pushenum( L, StencilOperation_t::STENCILOPERATION_REPLACE, "REPLACE" );
    lua_pushenum( L, StencilOperation_t::STENCILOPERATION_INCRSAT, "INCREMENT_CLAMP" );
    lua_pushenum( L, StencilOperation_t::STENCILOPERATION_DECRSAT, "DECREMENT_CLAMP" );
    lua_pushenum( L, StencilOperation_t::STENCILOPERATION_INVERT, "INVERT" );
    lua_pushenum( L, StencilOperation_t::STENCILOPERATION_INCR, "INCREMENT_WRAP" );
    lua_pushenum( L, StencilOperation_t::STENCILOPERATION_DECR, "DECREMENT_WRAP" );
    LUA_SET_ENUM_LIB_END( L );
#endif

    return 1;
}
