//===== Copyright © 1996-2005, Valve Corporation, All rights reserved. ======//
//
// Purpose: 
//
// $NoKeywords: $
//===========================================================================//

#define LISurface_cpp

#include "cbase.h"
#include "vgui/ISurface.h"
#include "VGuiMatSurface/IMatSystemSurface.h"
#include "VGuiMatSurface/IOPGMSurfaceLuaState.h"
#include "vgui/ISystem.h"   // HL2SB: gui.OpenURL -> ISystem::ShellExecute
#include "vgui/ILocalize.h"
#include "vgui_controls/Controls.h"
#include "luamanager.h"
#include "luasrclib.h"
#include "vgui/LVGUI.h"
#include "vgui_controls/lPanel.h"
#include "materialsystem/imaterial.h"
#include "lua/materialsystem/limaterial.h"
#include "lua/lColor.h"
#include "vgui/IInput.h"
#include "ienginevgui.h"
#include "iviewrender.h"       // HL2SB: gui.ScreenToVector -> view->GetViewSetup()
#include "iclientmode.h"
#include "vgui_controls/Panel.h"
#ifdef CLIENT_DLL
#include "vgui_int.h"
#include "vgui/Cursor.h"
#include "vgui/IInputInternal.h"
#include "vgui/IPanel.h"
#include "hud.h"
#include "hud_closecaption.h"
extern vgui::IInputInternal *g_InputInternal;
#endif
#include "view_shared.h"       // HL2SB: CViewSetup fields (origin/angles/fov)
#include "mathlib/lvector.h"   // HL2SB: lua_pushvector
#include "hl2sb_framestats.h"	// HL2SB: hl2sb_framestats surface draw counter
#include "hl2sb_framestats_cat.h"	// HL2SB: per-category wall-time buckets
#include <cfloat>
#include <climits>

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

extern ConVar hl2sb_dev_msgs;

using namespace vgui;

static IOPGMSurfaceLuaState *OPGM_GetSurfaceLuaState()
{
  return static_cast<IOPGMSurfaceLuaState *>( surface()->QueryInterface( OPGM_SURFACE_LUA_STATE_VERSION ) );
}

static bool OPGM_TrySurfacePixel( double value, int &pixel )
{
  if ( !( value > static_cast<double>( INT_MIN ) - 1.0 &&
          value < static_cast<double>( INT_MAX ) + 1.0 ) )
    return false;
  pixel = static_cast<int>( value );
  return true;
}

// GMod HUDs pass Lua numbers even when ISurface needs pixels or byte colors.
// In particular, ARC9 computes fractional coordinates, font sizes and alpha.
static int SurfaceCheckPixel( lua_State *L, int arg )
{
  int pixel;
  if ( !OPGM_TrySurfacePixel( luaL_checknumber( L, arg ), pixel ) )
    return luaL_argerror( L, arg, "pixel value out of range" );
  return pixel;
}

// Off-screen projections can exceed ISurface's pixel range. Discard those
// primitives without interrupting the rest of the Lua paint callback.
static bool OPGM_ReadSurfaceRect( lua_State *L, int &x, int &y, int &width, int &height )
{
  const double left = luaL_checknumber( L, 1 );
  const double top = luaL_checknumber( L, 2 );
  const double wide = luaL_checknumber( L, 3 );
  const double tall = luaL_checknumber( L, 4 );
  return OPGM_TrySurfacePixel( left, x ) && OPGM_TrySurfacePixel( top, y ) &&
         OPGM_TrySurfacePixel( wide, width ) && OPGM_TrySurfacePixel( tall, height );
}

static int SurfaceEndPixel( int position, int size )
{
  const int64 end = static_cast<int64>( position ) + size;
  return static_cast<int>( clamp( end, static_cast<int64>( INT_MIN ), static_cast<int64>( INT_MAX ) ) );
}

static bool OPGM_TrySurfaceFloat( double value, float &output )
{
  if ( !( value >= -FLT_MAX && value <= FLT_MAX ) )
    return false;
  output = static_cast<float>( value );
  return true;
}

template <size_t N>
static bool OPGM_ReadSurfaceFloats( lua_State *L, int first, float (&values)[N] )
{
  bool valid = true;
  for ( size_t i = 0; i < N; ++i )
    valid = OPGM_TrySurfaceFloat( luaL_checknumber( L, first + static_cast<int>( i ) ), values[i] ) && valid;
  return valid;
}

static int SurfaceChannel( double value )
{
  return value > 0.0 ? static_cast<int>( MIN( value, 255.0 ) ) : 0;
}

static int SurfaceCheckChannel( lua_State *L, int arg )
{
  return SurfaceChannel( luaL_checknumber( L, arg ) );
}

static int SurfaceFontNumber( lua_State *L, int arg, int fallback, int minimum, int maximum )
{
  const double value = luaL_optnumber( L, arg, fallback );
  return value >= minimum ? static_cast<int>( MIN( value, static_cast<double>( maximum ) ) ) : minimum;
}


// ---------------------------------------------------------------------------
// HL2SB: fonts created through GMod's surface.CreateFont( name, fontData ).
//
// GMod keeps a global name -> font table so that surface.SetFont( name ) and
// draw.SimpleText( text, name, ... ) can resolve a font made at runtime.  Its
// engine also lets the font be found by name later.  Ours has no such registry,
// so this file keeps one and surface_SetFont() consults it first.
//
// There is one table per Lua state (client.dll's in-game state and GameUI.dll's
// menu state each have their own), which is what GMod does too -- a font created
// in the menu state is not visible in game and vice versa.
//
// Kept in the Lua registry rather than in a C++ container: it follows the state
// automatically, needs no cleanup at shutdown, and avoids constructing anything
// during DLL load.
// ---------------------------------------------------------------------------
#define LUA_FONTS_REGISTRY_KEY  "hl2sb_lua_fonts"

// Leaves the name -> HFont table on the stack, creating it on first use.
static void LuaFonts_Push (lua_State *L) {
  lua_getfield( L, LUA_REGISTRYINDEX, LUA_FONTS_REGISTRY_KEY );
  if ( !lua_istable( L, -1 ) ) {
    lua_pop( L, 1 );
    lua_newtable( L );
    lua_pushvalue( L, -1 );
    lua_setfield( L, LUA_REGISTRYINDEX, LUA_FONTS_REGISTRY_KEY );
  }
}

// 0 == INVALID_FONT (vgui/VGUI.h) when the name was never created here.
static HFont LuaFont_Find (lua_State *L, const char *szName) {
  if ( L == NULL )
    return 0;

  LuaFonts_Push( L );
  lua_getfield( L, -1, szName );
  HFont hFont = lua_isnumber( L, -1 ) ? (HFont)lua_tointeger( L, -1 ) : 0;
  lua_pop( L, 2 );
  return hFont;
}

bool OPGM_LuaPushFontName(lua_State *L, HFont hFont) {
  LuaFonts_Push(L);
  lua_pushinteger(L, static_cast<lua_Integer>(hFont));
  lua_rawget(L, -2);
  lua_remove(L, -2);
  if (lua_type(L, -1) == LUA_TSTRING)
    return true;
  lua_pop(L, 1);
  return false;
}

static void LuaFont_Store (lua_State *L, const char *szName, HFont hFont) {
  LuaFonts_Push( L );
  lua_pushinteger( L, (lua_Integer)hFont );
  lua_setfield( L, -2, szName );
  lua_pushinteger(L, static_cast<lua_Integer>(hFont));
  lua_pushstring(L, szName);
  lua_rawset(L, -3);
  lua_pop( L, 1 );
}

// ---------------------------------------------------------------------------
// HL2SB: name -> HFont, the ONE resolver.
//
// GMod's Lua API passes font NAMES to everything that takes a font
// (`self:SetFont( "DermaDefault" )`, surface.DrawSetTextFont( name ), ...),
// while this fork's bindings all demanded an HFont userdata because
// luaL_checkfont() was a bare luaL_checkudata.  That is a whole CLASS of
// "bad argument #1 to 'SetFont' (HFont expected, got string)", not one call
// site: it surfaced first as
//
//     lua/vgui/DTextEntry.lua:60   self:SetFont( "DermaDefault" )
//     Hook 'CreateSpawnMenu' (OnGamemodeLoaded) Failed: ... (HFont expected, got string)
//
// because DTextEntry's base is the engine's TextEntry, whose SetFont
// (game/client/lua/scripted_controls/lTextEntry.cpp:318) was NOT covered by the
// Lua-side wrappers that lua/includes/init.lua installs on the Panel and Label
// metatables.  Fixing it per-class would have needed one wrapper per engine
// class and would have missed the next one; this is the shared funnel instead
// (see luaL_checkfont in LVGUI.cpp), and surface.SetFont routes through it too
// so both spellings resolve identically.
//
// Order, matching surface.SetFont's long-standing behaviour:
//   1. the per-Lua-state registry that surface.CreateFont( name, fontData )
//      fills (LuaFont_Find above) -- this is the cache, and it is exactly what
//      DermaDefault / DermaDefaultBold / DermaLarge / GModNotify land in,
//      because lua/derma/init.lua creates them with the GMod table form;
//   2. the HUD viewport's scheme in game, or the menu scheme in GameUI
//      (that is where "Default",
//      "DefaultSmall", "HL2MPTypeDeath" ... come from, via clientscheme.res);
//   3. the scheme's "Default", so an unknown name degrades to a visible font
//      instead of failing.
// ---------------------------------------------------------------------------
static lua_HFont LuaFont_ResolveByNameInternal (lua_State *L, const char *szName, bool fallback) {
  if ( szName == NULL )
    return 0;

  HFont hFont = LuaFont_Find( L, szName );
  if ( hFont != 0 )
    return hFont;

  vgui::HScheme schemeHandle = 0;
  bool menu = false;
  if ( L )
  {
    lua_getglobal( L, "_GAMEUI" );
    menu = lua_toboolean( L, -1 ) != 0;
    lua_pop( L, 1 );
  }
  if ( !menu && g_pClientMode && g_pClientMode->GetViewport() )
    schemeHandle = g_pClientMode->GetViewport()->GetScheme();
  if ( !schemeHandle && !menu )
    schemeHandle = scheme()->GetScheme( "ClientScheme" );
  if ( !schemeHandle )
    schemeHandle = scheme()->GetDefaultScheme();
  vgui::IScheme *pScheme = scheme()->GetIScheme( schemeHandle );
  if ( pScheme == NULL )
    return 0;

  hFont = pScheme->GetFont( szName, false );
  if ( hFont == 0 && menu )
  {
    vgui::HScheme clientScheme = scheme()->GetScheme( "ClientScheme" );
    if ( !clientScheme )
      clientScheme = scheme()->LoadSchemeFromFile( "resource/ClientScheme.res", "ClientScheme" );
    vgui::IScheme *pClientScheme = clientScheme ? scheme()->GetIScheme( clientScheme ) : NULL;
    if ( pClientScheme )
      hFont = pClientScheme->GetFont( szName, false );
  }
  if ( hFont == 0 && fallback )
    hFont = pScheme->GetFont( "Default", false );

  return hFont;
}

LUA_API lua_HFont LuaFont_ResolveByName (lua_State *L, const char *szName) {
  return LuaFont_ResolveByNameInternal( L, szName, true );
}



static int surface_AddBitmapFontFile (lua_State *L) {
  lua_pushboolean(L, surface()->AddBitmapFontFile(luaL_checkstring(L, 1)));
  return 1;
}

// HL2SB: enabled - the sandbox gamemode's CreateDefaultPanels() registers its
// DIN-Light ttf through this, and without it that hook aborts.
static int surface_AddCustomFontFile (lua_State *L) {
  lua_pushboolean(L, surface()->AddCustomFontFile(luaL_checkstring(L, 1), luaL_checkstring(L, 2)));
  return 1;
}

static int surface_AddPanel (lua_State *L) {
  surface()->AddPanel(luaL_checkvpanel(L, 1));
  return 0;
}

static int surface_ApplyChanges (lua_State *L) {
  surface()->ApplyChanges();
  return 0;
}

static int surface_BringToFront (lua_State *L) {
  surface()->BringToFront(luaL_checkvpanel(L, 1));
  return 0;
}

static int surface_CalculateMouseVisible (lua_State *L) {
  surface()->CalculateMouseVisible();
  return 0;
}

static int surface_ClearTemporaryFontCache (lua_State *L) {
  surface()->ClearTemporaryFontCache();
  return 0;
}

// ---------------------------------------------------------------------------
// HL2SB: two calling conventions, matching GMod and the legacy HL2SB one.
//
//   surface.CreateFont( name, fontData )   -- GMod.  fontData is the FontData
//       structure (https://wiki.facepunch.com/gmod/Structures/FontData):
//         font (string, "Arial"), size (13), weight (500), blursize (0),
//         scanlines (0), antialias (true), and the booleans extended /
//         underline / italic / strikeout / symbol / rotary / shadow /
//         additive / outline (all false).
//       The resulting handle is filed under `name` so surface.SetFont( name )
//       and draw.* resolve it.  Returns the HFont as well (GMod returns
//       nothing; handing the handle back is a harmless superset).
//
//   surface.CreateFont()                   -- legacy HL2SB/Experiment form.
//       Returns a bare HFont for the caller to fill in with
//       surface.SetFontGlyphSet().  In-tree Lua still uses it
//       (lua/includes/modules/gmod_vgui.lua), so both forms have to live here.
// ---------------------------------------------------------------------------
static int surface_CreateFont (lua_State *L) {
  if ( !lua_istable( L, 2 ) )
  {
    lua_pushfont( L, surface()->CreateFont() );
    return 1;
  }

  const char *szName = luaL_checkstring( L, 1 );

  // Keep dynamically supplied font names alive while reading other fields.
  lua_getfield( L, 2, "font" );
  const char *szFace = luaL_optstring( L, -1, "Arial" );
  lua_getfield( L, 2, "size" );       int iTall          = SurfaceFontNumber( L, -1, 13, 4, 255 );       lua_pop( L, 1 );
  lua_getfield( L, 2, "weight" );     int iWeight        = SurfaceFontNumber( L, -1, 500, 0, INT_MAX );   lua_pop( L, 1 );
  lua_getfield( L, 2, "blursize" );   int iBlur          = SurfaceFontNumber( L, -1, 0, 0, 80 );         lua_pop( L, 1 );
  lua_getfield( L, 2, "scanlines" );  int iScanlines     = SurfaceFontNumber( L, -1, 0, 0, INT_MAX );     lua_pop( L, 1 );
  lua_getfield( L, 2, "antialias" );  bool bAntialias     = luaL_optboolean( L, -1, true );     lua_pop( L, 1 );
  lua_getfield( L, 2, "extended" );   bool bExtended      = luaL_optboolean( L, -1, false );    lua_pop( L, 1 );
  lua_getfield( L, 2, "underline" );  bool bUnderline     = luaL_optboolean( L, -1, false );    lua_pop( L, 1 );
  lua_getfield( L, 2, "italic" );     bool bItalic        = luaL_optboolean( L, -1, false );    lua_pop( L, 1 );
  lua_getfield( L, 2, "strikeout" );  bool bStrikeout     = luaL_optboolean( L, -1, false );    lua_pop( L, 1 );
  lua_getfield( L, 2, "symbol" );     bool bSymbol        = luaL_optboolean( L, -1, false );    lua_pop( L, 1 );
  lua_getfield( L, 2, "rotary" );     bool bRotary        = luaL_optboolean( L, -1, false );    lua_pop( L, 1 );
  lua_getfield( L, 2, "shadow" );     bool bShadow        = luaL_optboolean( L, -1, false );    lua_pop( L, 1 );
  lua_getfield( L, 2, "additive" );   bool bAdditive      = luaL_optboolean( L, -1, false );    lua_pop( L, 1 );
  lua_getfield( L, 2, "outline" );    bool bOutline       = luaL_optboolean( L, -1, false );    lua_pop( L, 1 );

  int iFlags = ISurface::FONTFLAG_NONE;
  if ( bItalic )    iFlags |= ISurface::FONTFLAG_ITALIC;
  if ( bUnderline ) iFlags |= ISurface::FONTFLAG_UNDERLINE;
  if ( bStrikeout ) iFlags |= ISurface::FONTFLAG_STRIKEOUT;
  if ( bSymbol )    iFlags |= ISurface::FONTFLAG_SYMBOL;
  if ( bAntialias ) iFlags |= ISurface::FONTFLAG_ANTIALIAS;
  if ( bRotary )    iFlags |= ISurface::FONTFLAG_ROTARY;
  if ( bShadow )    iFlags |= ISurface::FONTFLAG_DROPSHADOW;
  if ( bAdditive )  iFlags |= ISurface::FONTFLAG_ADDITIVE;
  if ( bOutline )   iFlags |= ISurface::FONTFLAG_OUTLINE;

  // GMod's "extended" is deliberately NOT translated into an explicit glyph
  // range here, because in this engine the range arguments mean the opposite of
  // what they look like.  vgui2's CFontManager::SetFontGlyphSet()
  // (vgui2/vgui_surfacelib/FontManager.cpp:121-218) builds an AMALGAM:
  //
  //   range 0, 0 (default)  ->  requested face covers 0x0000-0x00FF,
  //                             the foreign fallback face covers 0x0100-0xFFFF
  //   range 0, 0xFFFF       ->  the requested face claims the WHOLE BMP and the
  //                             fallback is never consulted
  //
  // so passing the full range would make e.g. Tahoma claim CJK and render it as
  // missing-glyph boxes -- the exact opposite of "extended".  It also skips the
  // glyph load in FontManager.  A face that is itself foreign-language capable
  // (Microsoft YaHei, ...) gets the full range regardless of these arguments
  // (FontManager.cpp:162-168), so nothing is lost.
  //
  // Net: always 0, 0.  `extended` is accepted and ignored, as GMod code passes
  // it habitually.
  (void)bExtended;

  HFont hFont = surface()->CreateFont();

  // HL2SB: a face that does not resolve used to fall back to Verdana SILENTLY, which
  // is how GMod's skin glyph font (Marlett: r = close, 0 = minimize, 1 = maximize,
  // 2 = restore) silently became "0 1 r" letters on screen.  Try the requested face,
  // then the same face without the antialias/weight request (glyph fonts such as
  // Marlett are stroke fonts and often refuse an anti-aliased/weighted request), and
  // only then fall back - reporting it so the log says what happened.
  bool bSet = surface()->SetFontGlyphSet( hFont, szFace, iTall, iWeight, iBlur, iScanlines, iFlags );

  if ( !bSet && ( iFlags & vgui::ISurface::FONTFLAG_ANTIALIAS ) )
  {
    bSet = surface()->SetFontGlyphSet( hFont, szFace, iTall, 400, iBlur, iScanlines,
                                       iFlags & ~vgui::ISurface::FONTFLAG_ANTIALIAS );

    if ( bSet && hl2sb_dev_msgs.GetBool() )
    {
      Msg( "[HL2SB] surface.CreateFont( \"%s\" ): face \"%s\" only resolved without "
           "antialias/weight\n", szName, szFace );
    }
  }

  if ( !bSet )
  {
    // The face name did not resolve.  Retry with a face that always exists so the
    // caller still gets a visible font instead of an empty one.
    Warning( "surface.CreateFont( \"%s\" ): face \"%s\" (size %d, weight %d) did not "
             "resolve - falling back to Verdana\n", szName, szFace, iTall, iWeight );

    surface()->SetFontGlyphSet( hFont, "Verdana", iTall, iWeight, iBlur, iScanlines, iFlags );
  }

  LuaFont_Store( L, szName, hFont );

  lua_pushfont( L, hFont );
  return 1;
}

static int surface_CreateNewTextureID (lua_State *L) {
  lua_pushinteger(L, surface()->CreateNewTextureID(luaL_optboolean(L, 1, false)));
  return 1;
}

static int surface_CreatePopup (lua_State *L) {
  surface()->CreatePopup(luaL_checkvpanel(L, 1), luaL_checkboolean(L, 2), luaL_optboolean(L, 3, true), luaL_optboolean(L, 4, false), luaL_optboolean(L, 5, true), luaL_optboolean(L, 6, true));
  return 0;
}

static int surface_DrawFilledRect (lua_State *L) {
  HL2SB_FrameStats_AddSurfaceDraw();
  HL2SB_FrameStatsCatScope fcScope( HL2SB_FCAT_SURF_RECT );
  surface()->DrawFilledRect(SurfaceCheckPixel(L, 1), SurfaceCheckPixel(L, 2), SurfaceCheckPixel(L, 3), SurfaceCheckPixel(L, 4));
  return 0;
}

static int surface_DrawRect (lua_State *L) {
  int x, y, width, height;
  if ( !OPGM_ReadSurfaceRect( L, x, y, width, height ) )
    return 0;
  HL2SB_FrameStats_AddSurfaceDraw();
  HL2SB_FrameStatsCatScope fcScope( HL2SB_FCAT_SURF_RECT );
  surface()->DrawFilledRect( x, y, SurfaceEndPixel( x, width ), SurfaceEndPixel( y, height ) );
  return 0;
}

static int surface_DrawFilledRectFade (lua_State *L) {
  HL2SB_FrameStatsCatScope fcScope( HL2SB_FCAT_SURF_RECT );
  surface()->DrawFilledRectFade(luaL_checkint(L, 1), luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4), luaL_checkint(L, 5), luaL_checkint(L, 6), luaL_checkboolean(L, 7));
  return 0;
}

static int surface_DrawFlushText (lua_State *L) {
  surface()->DrawFlushText();
  return 0;
}

static int surface_DrawGetAlphaMultiplier (lua_State *L) {
  lua_pushnumber(L, surface()->DrawGetAlphaMultiplier());
  return 1;
}

static int surface_DrawGetTextPos (lua_State *L) {
  int x = 0, y = 0;
  surface()->DrawGetTextPos(x, y);
  lua_pushinteger(L, x);
  lua_pushinteger(L, y);
  return 2;
}

static int surface_DrawGetTextureFile (lua_State *L) {
  char * filename = "";
  lua_pushboolean(L, surface()->DrawGetTextureFile(luaL_checkint(L, 1), filename, luaL_checkint(L, 2)));
  lua_pushstring(L, filename);
  return 2;
}

static int surface_DrawGetTextureId (lua_State *L) {
  lua_pushinteger(L, surface()->DrawGetTextureId(luaL_checkstring(L, 1)));
  return 1;
}

static int surface_DrawGetTextureSize (lua_State *L) {
  int wide = 0;
  int tall = 0;
  surface()->DrawGetTextureSize(luaL_checkint(L, 1), wide, tall);
  lua_pushinteger(L, wide);
  lua_pushinteger(L, tall);
  return 2;
}

static int surface_DrawLine (lua_State *L) {
  float points[4];
  if ( !OPGM_ReadSurfaceFloats( L, 1, points ) )
    return 0;
  IOPGMSurfaceLuaState *pState = OPGM_GetSurfaceLuaState();
  if ( pState )
    pState->DrawLineFloat( points[0], points[1], points[2], points[3] );
  else
  {
    int x0, y0, x1, y1;
    if ( OPGM_TrySurfacePixel( points[0], x0 ) && OPGM_TrySurfacePixel( points[1], y0 ) &&
         OPGM_TrySurfacePixel( points[2], x1 ) && OPGM_TrySurfacePixel( points[3], y1 ) )
      surface()->DrawLine( x0, y0, x1, y1 );
  }
  return 0;
}

static int surface_DrawCircle (lua_State *L) {
  const double left = luaL_checknumber( L, 1 );
  const double top = luaL_checknumber( L, 2 );
  const double radius = luaL_checknumber( L, 3 );
  if ( !lua_isnoneornil( L, 4 ) ) {
    int channels[4] = { 255, 255, 255, 255 };
    if ( lua_istable( L, 4 ) ) {
      const char *names[] = { "r", "g", "b", "a" };
      for ( int i = 0; i < 4; ++i ) {
        lua_getfield( L, 4, names[i] );
        if ( lua_isnumber( L, -1 ) )
          channels[i] = SurfaceChannel( lua_tonumber( L, -1 ) );
        lua_pop( L, 1 );
      }
    } else {
      for ( int i = 0; i < 3; ++i )
        channels[i] = SurfaceCheckChannel( L, 4 + i );
      if ( lua_isnumber( L, 7 ) )
        channels[3] = SurfaceChannel( lua_tonumber( L, 7 ) );
    }
    surface()->DrawSetColor( channels[0], channels[1], channels[2], channels[3] );
  }
  int x, y, pixelRadius;
  if ( !OPGM_TrySurfacePixel( left, x ) || !OPGM_TrySurfacePixel( top, y ) ||
       !( radius > -FLT_MAX && radius < FLT_MAX ) )
    return 0;
  const float drawRadius = static_cast<float>( radius );
  if ( !OPGM_TrySurfacePixel( drawRadius, pixelRadius ) )
    return 0;
  const float magnitude = drawRadius < 0.0f ? -drawRadius : drawRadius;
  const int segments = static_cast<int>( clamp( magnitude, 8.0f, 64.0f ) );
  surface()->DrawOutlinedCircle( x, y, pixelRadius, segments );
  return 0;
}

static int surface_DrawOutlinedCircle (lua_State *L) {
  surface()->DrawOutlinedCircle(luaL_checkint(L, 1), luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4));
  return 0;
}

static int surface_DrawOutlinedRect (lua_State *L) {
  int x, y, width, height, thickness;
  if ( !OPGM_ReadSurfaceRect( L, x, y, width, height ) ||
       !OPGM_TrySurfacePixel( luaL_optnumber( L, 5, 1.0 ), thickness ) )
    return 0;
  HL2SB_FrameStats_AddSurfaceDraw();
  HL2SB_FrameStatsCatScope fcScope( HL2SB_FCAT_SURF_RECT );
  if ( width <= 0 || height <= 0 || thickness <= 0 )
    return 0;

  const int right = SurfaceEndPixel( x, width );
  const int bottom = SurfaceEndPixel( y, height );
  const int topEdge = MIN( bottom, SurfaceEndPixel( y, thickness ) );
  const int bottomEdge = MAX( topEdge, SurfaceEndPixel( bottom, -thickness ) );
  const int leftEdge = MIN( right, SurfaceEndPixel( x, thickness ) );
  const int rightEdge = MAX( leftEdge, SurfaceEndPixel( right, -thickness ) );
  surface()->DrawFilledRect( x, y, right, topEdge );
  surface()->DrawFilledRect( x, bottomEdge, right, bottom );
  surface()->DrawFilledRect( x, topEdge, leftEdge, bottomEdge );
  surface()->DrawFilledRect( rightEdge, topEdge, right, bottomEdge );
  return 0;
}

static size_t OPGM_SurfaceTextLength( lua_State *L, int arg, const char *text )
{
  const size_t bytes = strlen( text );
  if ( bytes >= INT_MAX / sizeof( wchar_t ) )
    luaL_argerror( L, arg, "text is too long" );
  return bytes;
}

static const wchar_t *SurfaceWideText( const char *text, size_t bytes, CUtlVectorFixedGrowable<wchar_t, 256> &buffer )
{
  if ( text[0] == '#' )
  {
    const wchar_t *phrase = g_pVGuiLocalize->Find( text + 1 );
    if ( phrase )
      return phrase;
  }

  buffer.SetCount( static_cast<int>( bytes + 1 ) );
  buffer[0] = L'\0';
  g_pVGuiLocalize->ConvertANSIToUnicode( text, buffer.Base(), buffer.Count() * sizeof( wchar_t ) );
  return buffer.Base();
}

static void SurfacePrintText( lua_State *L, const char *utf8, FontDrawType_t drawType )
{
  const size_t bytes = OPGM_SurfaceTextLength( L, 1, utf8 );
  HL2SB_FrameStats_AddSurfaceDraw();
  HL2SB_FrameStatsCatScope fcScope( HL2SB_FCAT_SURF_TEXTPRINT );
  CUtlVectorFixedGrowable<wchar_t, 256> buffer;
  const wchar_t *text = SurfaceWideText( utf8, bytes, buffer );
  surface()->DrawPrintText( text, static_cast<int>( wcslen( text ) ), drawType );
}

static int surface_DrawPrintText( lua_State *L )
{
  SurfacePrintText( L, luaL_checkstring( L, 1 ), static_cast<FontDrawType_t>( luaL_optint( L, 3, FONT_DRAW_DEFAULT ) ) );
  return 0;
}

static int surface_DrawText( lua_State *L )
{
  const char *text = lua_tolstring( L, 1, NULL );
  if ( !text )
    return 0;
  const FontDrawType_t drawType = lua_isnoneornil( L, 2 ) ? FONT_DRAW_DEFAULT :
    ( lua_toboolean( L, 2 ) ? FONT_DRAW_ADDITIVE : FONT_DRAW_NONADDITIVE );
  SurfacePrintText( L, text, drawType );
  surface()->DrawFlushText();
  return 0;
}

static int surface_DrawSetAlphaMultiplier (lua_State *L) {
  surface()->DrawSetAlphaMultiplier(luaL_checknumber(L, 1));
  return 0;
}

static int surface_DrawSetColor (lua_State *L) {
  const int r = SurfaceCheckChannel(L, 1);
  const int g = SurfaceCheckChannel(L, 2);
  const int b = SurfaceCheckChannel(L, 3);
  const int a = SurfaceCheckChannel(L, 4);
  surface()->DrawSetColor(r, g, b, a);
  return 0;
}

static int surface_DrawSetTextColor (lua_State *L) {
  surface()->DrawSetTextColor(SurfaceCheckChannel(L, 1), SurfaceCheckChannel(L, 2), SurfaceCheckChannel(L, 3), SurfaceCheckChannel(L, 4));
  return 0;
}

static Color SurfaceReadColor( lua_State *L )
{
  if ( !lua_istable( L, 1 ) ) {
    const int red = SurfaceCheckChannel( L, 1 );
    const int green = SurfaceCheckChannel( L, 2 );
    const int blue = SurfaceCheckChannel( L, 3 );
    const int alpha = lua_type( L, 4 ) == LUA_TNUMBER ? SurfaceCheckChannel( L, 4 ) : 255;
    return Color( red, green, blue, alpha );
  }

  const char *const keys[] = { "r", "g", "b", "a" };
  int channels[4];
  for ( int i = 0; i < 4; ++i ) {
    lua_getfield( L, 1, keys[i] );
    channels[i] = static_cast<unsigned char>( luaL_optinteger( L, -1, 255 ) );
    lua_pop( L, 1 );
  }
  return Color( channels[0], channels[1], channels[2], channels[3] );
}

static int surface_SetDrawColor( lua_State *L )
{
  surface()->DrawSetColor( SurfaceReadColor( L ) );
  return 0;
}

static int surface_SetTextColor( lua_State *L )
{
  surface()->DrawSetTextColor( SurfaceReadColor( L ) );
  return 0;
}

static int surface_GetDrawColor( lua_State *L )
{
  IOPGMSurfaceLuaState *state = OPGM_GetSurfaceLuaState();
  if ( !state )
    return luaL_error( L, "surface color state unavailable" );
  lua_pushcolor( L, state->GetDrawColor() );
  return 1;
}

static int surface_GetTextColor( lua_State *L )
{
  IOPGMSurfaceLuaState *state = OPGM_GetSurfaceLuaState();
  if ( !state )
    return luaL_error( L, "surface text color state unavailable" );
  lua_pushcolor( L, state->GetTextColor() );
  return 1;
}

static int surface_DrawSetTextFont (lua_State *L) {
  HL2SB_FrameStatsCatScope fcScope( HL2SB_FCAT_SURF_SETFONT );
  surface()->DrawSetTextFont(luaL_checkfont(L, 1));
  return 0;
}

static int surface_DrawSetTextPos (lua_State *L) {
  const double x = luaL_checknumber( L, 1 );
  const double y = luaL_checknumber( L, 2 );
  int pixelX, pixelY;
  if ( OPGM_TrySurfacePixel( x, pixelX ) && OPGM_TrySurfacePixel( y, pixelY ) )
    surface()->DrawSetTextPos( pixelX, pixelY );
  return 0;
}

// GMod surface.SetAlphaMultiplier: "Sets the alpha multiplier that will
// influence all upcoming drawing operations", multiplier ranges 0 to 1.
// Direct passthrough to the Valve ISurface method both forks share.
static int surface_SetAlphaMultiplier (lua_State *L) {
  surface()->DrawSetAlphaMultiplier((float)luaL_checknumber(L, 1));
  return 0;
}

static int surface_GetAlphaMultiplier (lua_State *L) {
  lua_pushnumber(L, surface()->DrawGetAlphaMultiplier());
  return 1;
}

static int surface_DrawSetTextScale (lua_State *L) {
  surface()->DrawSetTextScale(luaL_checknumber(L, 1), luaL_checknumber(L, 2));
  return 0;
}

static int surface_GetTextureID (lua_State *L) {
  const char *path = luaL_checkstring(L, 1);
  int texture = surface()->DrawGetTextureId(path);
  if (texture == -1) {
    texture = surface()->CreateNewTextureID(false);
    surface()->DrawSetTextureFile(texture, path, false, false);
  }
  lua_pushinteger(L, texture);
  return 1;
}

static int surface_DrawSetTexture (lua_State *L) {
  surface()->DrawSetTexture(luaL_checkint(L, 1));
  return 0;
}

static int OPGM_SurfaceTextureID( lua_State *L )
{
  int textureID;
  if ( !OPGM_TrySurfacePixel( luaL_checknumber( L, 1 ), textureID ) )
    return -1;
  return textureID;
}

static int surface_SetTexture( lua_State *L )
{
  surface()->DrawSetTexture( OPGM_SurfaceTextureID( L ) );
  return 0;
}

static int surface_GetTextureSize( lua_State *L )
{
  int wide = 0, tall = 0;
  surface()->DrawGetTextureSize( OPGM_SurfaceTextureID( L ), wide, tall );
  lua_pushinteger( L, wide );
  lua_pushinteger( L, tall );
  return 2;
}

// GMod: surface.SetMaterial( material ) -- use a real IMaterial for the
// following DrawTexturedRect* calls.  That is how the Derma skin
// (lua/derma/derma_gwen.lua -> GWEN.CreateTextureBorder) and killicon.lua draw.
//
// Obtain IMatSystemSurface from the active surface instance. Runtime materials
// must be bound by pointer because they have no material file to load by name.
// HL2SB: the vgui texture slot used by surface.SetMaterial is created in
// luaopen_surface(), NOT here: creating it lazily means doing it mid-frame while
// a Derma panel paints (the undo notice is the first one that paints through the
// skin), and creating surface resources inside the render context is where this
// build faults.  The fallback below only covers "library open did not run".
static int s_nMaterialDrawTextureID = -1;

static int surface_SetMaterial (lua_State *L) {
  HL2SB_FrameStatsCatScope fcScope( HL2SB_FCAT_SURF_SETMATERIAL );

  IMaterial *material = luaL_checkmaterial( L, 1 );
  ISurface *vguiSurface = surface();
  if ( s_nMaterialDrawTextureID == -1 )
    s_nMaterialDrawTextureID = vguiSurface->CreateNewTextureID( false );

  // Reuse one texture slot for Lua's current material. The texture dictionary
  // releases the previous slot reference when the material changes.
  if ( IMatSystemSurface *materialSurface = dynamic_cast<IMatSystemSurface *>( vguiSurface ) )
  {
    if ( materialSurface->DrawGetTextureMaterial( s_nMaterialDrawTextureID ) != material )
      materialSurface->DrawSetTextureMaterial( s_nMaterialDrawTextureID, material );
  }
  else
  {
    vguiSurface->DrawSetTextureFile( s_nMaterialDrawTextureID, material->GetName(), true, false );
  }

  vguiSurface->DrawSetTexture( s_nMaterialDrawTextureID );
  return 0;
}

// GMod: DisableClipping( bDisable ) -> boolean (the PREVIOUS state).
//
// lua/skins/default.lua:344 draws the DFrame shadow outside the panel with
//
//     local wasEnabled = DisableClipping( true )
//     self.tex.Shadow( -4, -4, w + 10, h + 10 )
//     DisableClipping( wasEnabled )
//
// Query the active surface instance so clipping changes and reads share state.
static int HL2SB_DisableClipping (lua_State *L) {
  bool bDisable = luaL_checkboolean(L, 1);
  bool bWasDisabled = true;
  if (IMatSystemSurface *pSurface = dynamic_cast<IMatSystemSurface *>(surface())) {
    int left, top, right, bottom;
    pSurface->GetClippingRect(left, top, right, bottom, bWasDisabled);
    pSurface->DisableClipping(bDisable);
  }
  lua_pushboolean(L, bWasDisabled ? 1 : 0);
  return 1;
}

static int surface_GetScissorRect(lua_State *L) {
  int left = 0, top = 0, right = 0, bottom = 0;
  bool disabled = true;
  surface()->GetScreenSize(right, bottom);
  if (IMatSystemSurface *pSurface = dynamic_cast<IMatSystemSurface *>(surface()))
    pSurface->GetClippingRect(left, top, right, bottom, disabled);
  lua_pushboolean(L, !disabled);
  lua_pushinteger(L, left); lua_pushinteger(L, top);
  lua_pushinteger(L, right); lua_pushinteger(L, bottom);
  return 5;
}

static int surface_GetPanelPaintState( lua_State *L )
{
  IOPGMSurfaceLuaState *state = OPGM_GetSurfaceLuaState();
  IMatSystemSurface *materialSurface = dynamic_cast<IMatSystemSurface *>( surface() );
  if ( !state || !materialSurface )
    return luaL_error( L, "surface panel paint state unavailable" );

  int x, y, left, top, right, bottom;
  bool disabled;
  state->GetPaintTranslation( x, y );
  materialSurface->GetClippingRect( left, top, right, bottom, disabled );
  lua_createtable( L, 0, 7 );
  lua_pushinteger( L, x ); lua_setfield( L, -2, "translate_x" );
  lua_pushinteger( L, y ); lua_setfield( L, -2, "translate_y" );
  lua_pushinteger( L, left ); lua_setfield( L, -2, "scissor_left" );
  lua_pushinteger( L, top ); lua_setfield( L, -2, "scissor_top" );
  lua_pushinteger( L, right ); lua_setfield( L, -2, "scissor_right" );
  lua_pushinteger( L, bottom ); lua_setfield( L, -2, "scissor_bottom" );
  lua_pushboolean( L, !disabled ); lua_setfield( L, -2, "scissor_enabled" );
  return 1;
}

// ---------------------------------------------------------------------------
// HL2SB: GMod's gui.* library (client only).  See luaopen_surface.
// ---------------------------------------------------------------------------
static void HL2SB_GetCursorPos (int &x, int &y) {
  x = y = 0;

  if ( (!engine || engine->IsActiveApp()) && surface() && surface()->IsCursorVisible() && vgui::input() ) {
    vgui::input()->GetCursorPos(x, y);
  }
}

static int HL2SB_gui_SetMousePos (lua_State *L) {
  if ( (engine && !engine->IsActiveApp()) || (enginevgui && enginevgui->IsGameUIVisible()) )
    return 0;
  const double luaX = luaL_checknumber(L, 1);
  const double luaY = luaL_checknumber(L, 2);
  int x, y;
  if ( vgui::input() && OPGM_TrySurfacePixel(luaX, x) && OPGM_TrySurfacePixel(luaY, y) )
    vgui::input()->SetCursorPos(x, y);
  return 0;
}

#ifdef CLIENT_DLL
static bool OPGM_GuiCanInjectInput() {
  if ((enginevgui && enginevgui->IsGameUIVisible()) || !vgui::input() || !vgui::ipanel() || !g_InputInternal)
    return false;
  const vgui::VPANEL focus = vgui::input()->GetFocus();
  if (!focus) return true;
  vgui::Panel *panel = vgui::ipanel()->GetPanel(focus, vgui::GetControlsModuleName());
  return panel && panel->IsVisible();
}

static int OPGM_GuiInteger(lua_State *L, int index = 1) {
  const double number = luaL_checknumber(L, index);
  return number > -2147483649.0 && number < 2147483648.0
    ? (int)number : (-2147483647 - 1);
}

static int OPGM_GuiInternalCursorMoved(lua_State *L) {
  if (!OPGM_GuiCanInjectInput()) return 0;
  const int x = OPGM_GuiInteger(L, 1);
  const int y = OPGM_GuiInteger(L, 2);
  g_InputInternal->InternalCursorMoved(x, y);
  return 0;
}

static int OPGM_GuiInternalKeyCodePressed(lua_State *L) {
  if (OPGM_GuiCanInjectInput())
    g_InputInternal->InternalKeyCodePressed(static_cast<vgui::KeyCode>(OPGM_GuiInteger(L)));
  return 0;
}

static int OPGM_GuiInternalKeyCodeReleased(lua_State *L) {
  if (OPGM_GuiCanInjectInput())
    g_InputInternal->InternalKeyCodeReleased(static_cast<vgui::KeyCode>(OPGM_GuiInteger(L)));
  return 0;
}

static int OPGM_GuiInternalKeyCodeTyped(lua_State *L) {
  if (OPGM_GuiCanInjectInput())
    g_InputInternal->InternalKeyCodeTyped(static_cast<vgui::KeyCode>(OPGM_GuiInteger(L)));
  return 0;
}

static int OPGM_GuiInternalKeyTyped(lua_State *L) {
  if (!OPGM_GuiCanInjectInput()) return 0;
  const int code = OPGM_GuiInteger(L);
  if (code >= 0 && code <= 0xffff)
    g_InputInternal->InternalKeyTyped(static_cast<wchar_t>(code));
  return 0;
}

static int OPGM_GuiInternalMouseDoublePressed(lua_State *L) {
  if (!OPGM_GuiCanInjectInput()) return 0;
  const int code = OPGM_GuiInteger(L);
  if (code >= MOUSE_FIRST && code <= MOUSE_LAST)
    g_InputInternal->InternalMouseDoublePressed(static_cast<vgui::MouseCode>(code));
  return 0;
}

static int OPGM_GuiActivateGameUI(lua_State *) {
  if (engine && enginevgui && !enginevgui->IsGameUIVisible())
    engine->ClientCmd_Unrestricted("gameui_activate\n");
  return 0;
}

static int OPGM_GuiHideGameUI(lua_State *) {
  if (engine && enginevgui && enginevgui->IsGameUIVisible()
      && (!vgui::input() || !vgui::input()->IsKeyDown(KEY_ESCAPE)))
    engine->ClientCmd_Unrestricted("gameui_hide\n");
  return 0;
}

static int OPGM_GuiAddCaption(lua_State *L) {
  const char *text = luaL_checkstring(L, 1);
  const float duration = static_cast<float>(luaL_checknumber(L, 2));
  const bool fromPlayer = lua_toboolean(L, 3) != 0;
  CHudCloseCaption *caption = GET_HUDELEMENT(CHudCloseCaption);
  if (caption) {
    wchar_t stream[4096] = {};
    V_UTF8ToUnicode(text, stream, sizeof(stream));
    caption->Process(stream, duration, "customLuaToken", fromPlayer);
  }
  return 0;
}

static int HL2SB_gui_InternalMousePressed(lua_State *L) {
  if (!OPGM_GuiCanInjectInput()) return 0;
  const int code = OPGM_GuiInteger(L);
  if (code < MOUSE_FIRST || code > MOUSE_LAST) return 0;
  g_InputInternal->InternalMousePressed(static_cast<vgui::MouseCode>(code));
  return 0;
}

static int HL2SB_gui_InternalMouseReleased(lua_State *L) {
  if (!OPGM_GuiCanInjectInput()) return 0;
  const int code = OPGM_GuiInteger(L);
  if (code < MOUSE_FIRST || code > MOUSE_LAST) return 0;
  g_InputInternal->InternalMouseReleased(static_cast<vgui::MouseCode>(code));
  return 0;
}

static int HL2SB_gui_InternalMouseWheeled(lua_State *L) {
  if (!OPGM_GuiCanInjectInput()) return 0;
  const int delta = OPGM_GuiInteger(L);
  g_InputInternal->InternalMouseWheeled(delta);
  return 0;
}

static int HL2SB_gui_EnableScreenClicker (lua_State *L) {
  static vgui::DHANDLE<vgui::Panel> clicker;
  const bool enabled = lua_toboolean(L, 1) != 0;
  vgui::Panel *root = VGui_GetClientLuaRootPanel();
  if (!root) return 0;
  if (enabled && !clicker.Get()) {
    clicker = new vgui::Panel(root, "ScreenClicker");
    clicker->SetVisible(false);
    clicker->SetPaintBackgroundEnabled(false);
    clicker->SetPaintEnabled(false);
    // Surface cursor visibility is driven by mouse-enabled popups. This
    // popup only requests the cursor; the Lua controls still get the hits.
    clicker->DisableMouseInputForThisPanel(true);
    vgui::surface()->CreatePopup(clicker->GetVPanel(), false, false, false, true, false);
    clicker->SetCursor(vgui::dc_arrow);
    clicker->SetAutoResize(vgui::Panel::PIN_TOPLEFT, vgui::Panel::AUTORESIZE_DOWNANDRIGHT, 0, 0, 0, 0);
  }
  if (clicker.Get()) {
    clicker->SetBounds(0, 0, root->GetWide(), root->GetTall());
    clicker->SetMouseInputEnabled(enabled);
    clicker->SetVisible(enabled);
  }
  return 0;
}
#endif

static int HL2SB_gui_MouseX (lua_State *L) {
  int x = 0, y = 0;
  HL2SB_GetCursorPos(x, y);
  lua_pushinteger(L, x);
  return 1;
}

static int HL2SB_gui_MouseY (lua_State *L) {
  int x = 0, y = 0;
  HL2SB_GetCursorPos(x, y);
  lua_pushinteger(L, y);
  return 1;
}

// HL2SB: GMod's gui.MousePos() -- the cursor as BOTH coordinates (the pair
// the nvg addon feeds into gui.ScreenToVector, and the drag handlers in the
// enhanced playermodel selector read).  One cursor query, two results.
static int HL2SB_gui_MousePos (lua_State *L) {
  int x = 0, y = 0;
  HL2SB_GetCursorPos(x, y);
  lua_pushinteger(L, x);
  lua_pushinteger(L, y);
  return 2;
}

static int HL2SB_gui_ScreenWidth (lua_State *L) {
  int w = 0, h = 0;

  if ( surface() != NULL ) {
    surface()->GetScreenSize(w, h);
  }

  lua_pushinteger(L, w);
  return 1;
}

static int HL2SB_gui_ScreenHeight (lua_State *L) {
  int w = 0, h = 0;

  if ( surface() != NULL ) {
    surface()->GetScreenSize(w, h);
  }

  lua_pushinteger(L, h);
  return 1;
}

static int HL2SB_gui_IsConsoleVisible (lua_State *L) {
  lua_pushboolean(L, engine && engine->Con_IsVisible());
  return 1;
}

static int HL2SB_gui_IsGameUIVisible (lua_State *L) {
  lua_pushboolean(L, (enginevgui != NULL && enginevgui->IsGameUIVisible()) ? 1 : 0);
  return 1;
}

// GMod: gui.OpenURL( strURL ).  lua/vgui/dlabelurl.lua's click handler and a lot of
// addon "open the workshop page" code call it.  vgui2's ISystem::ShellExecute is the
// documented way to hand a URL to the OS (public/vgui/ISystem.h:41).
static int HL2SB_gui_OpenURL (lua_State *L) {
  const char *pszURL = luaL_checkstring(L, 1);

  if ( system() != NULL && pszURL != NULL && pszURL[ 0 ] != '\0' ) {
    system()->ShellExecute("open", pszURL);
  }

  return 0;
}

// HL2SB: GMod's gui.ScreenToVector( x, y ) -- the unit direction of the ray
// through the given screen pixel, built from the CURRENT render view (the
// CViewSetup the frame was drawn with, so CalcView modifications are included).
// Formula matches GMod's observable contract: offset the pixel from the screen
// centre, scale by halfWidth / tan( halfFov ), combine forward/right/up, and
// normalize.  The nvg addon traces with it every HUD frame; without the
// binding the trace line died on a nil call.
static int HL2SB_gui_ScreenToVector (lua_State *L) {
  const float x = (float)(int)luaL_checknumber(L, 1);
  const float y = (float)(int)luaL_checknumber(L, 2);

  int w = 0, h = 0;
  if ( surface() != NULL ) {
    surface()->GetScreenSize(w, h);
  }

  Vector dir(0, 0, 0);
  const CViewSetup *pView = (view != NULL) ? view->GetViewSetup() : NULL;
  if ( pView != NULL && w > 0 && h > 0 ) {
    const float fov = (pView->fov > 1.0f) ? pView->fov : 90.0f;

    Vector fwd, right, up;
    AngleVectors(pView->angles, &fwd, &right, &up);

    const float halfW = w * 0.5f;
    const float halfH = h * 0.5f;
    const float dist = halfW / tanf(DEG2RAD(fov) * 0.5f);

    dir = fwd * dist + right * (x - halfW) + up * (halfH - y);
    VectorNormalize(dir);
  }

  lua_pushvector(L, dir);
  return 1;
}

static int surface_DrawSetTextureFile (lua_State *L) {
  surface()->DrawSetTextureFile(luaL_checkint(L, 1), luaL_checkstring(L, 2), luaL_checkint(L, 3), luaL_checkboolean(L, 4));
  return 0;
}

// HL2SB: decode a PNG straight onto this texture id (filesystem read + stbi +
// DrawSetTextureRGBA, implemented next to the image-material loader in
// litexture.cpp, which owns the stb translation unit).  File textures added
// with DrawSetTextureFile are texture-manager entries that die on level
// transitions; an immediate RGBA upload survives them.  Returns true when the
// file was read and decoded.
bool HL2SB_UploadPNGToTexture( int nTextureID, const char *pszPath );

static int surface_DrawSetTexturePNG (lua_State *L) {
  lua_pushboolean(L, HL2SB_UploadPNGToTexture(luaL_checkint(L, 1), luaL_checkstring(L, 2)) ? 1 : 0);
  return 1;
}

// Old content can still forward from its Lua shim with already-computed corners.
static int surface_DrawTexturedRectCorners (lua_State *L) {
  HL2SB_FrameStats_AddSurfaceDraw();
  HL2SB_FrameStatsCatScope fcScope( HL2SB_FCAT_SURF_TEXRECT );
  surface()->DrawTexturedRect(SurfaceCheckPixel(L, 1), SurfaceCheckPixel(L, 2), SurfaceCheckPixel(L, 3), SurfaceCheckPixel(L, 4));
  return 0;
}

static int surface_DrawTexturedRect( lua_State *L )
{
  int x, y, width, height;
  if ( !OPGM_ReadSurfaceRect( L, x, y, width, height ) )
    return 0;
  HL2SB_FrameStats_AddSurfaceDraw();
  HL2SB_FrameStatsCatScope fcScope( HL2SB_FCAT_SURF_TEXRECT );
  surface()->DrawTexturedRect( x, y, SurfaceEndPixel( x, width ), SurfaceEndPixel( y, height ) );
  return 0;
}

static int surface_DrawTexturedSubRect (lua_State *L) {
  HL2SB_FrameStats_AddSurfaceDraw();
  HL2SB_FrameStatsCatScope fcScope( HL2SB_FCAT_SURF_TEXRECT );
  surface()->DrawTexturedSubRect(luaL_checkint(L, 1), luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4), luaL_checknumber(L, 5), luaL_checknumber(L, 6), luaL_checknumber(L, 7), luaL_checknumber(L, 8));
  return 0;
}

// ---------------------------------------------------------------------------
// HL2SB: GMod's surface.DrawTexturedRectUV( x, y, w, h, u0, v0, u1, v1 ).
//
// The stock binding DrawTexturedSubRect() takes the far CORNER instead of a
// size, and its texture coordinates are 0..1 normalised (vguimatsurface's
// CMatSystemSurface::DrawTexturedSubRect rescales them into the bound texture's
// real range), which is exactly what GMod's version means -- so this is only an
// argument-shape translation.  draw.RoundedBox() builds its corners with it.
// ---------------------------------------------------------------------------
static int surface_DrawTexturedRectUV (lua_State *L) {
  int x, y, w, h;
  const bool validRect = OPGM_ReadSurfaceRect( L, x, y, w, h );
  float uv[4];
  if ( !OPGM_ReadSurfaceFloats( L, 5, uv ) || !validRect )
    return 0;
  HL2SB_FrameStats_AddSurfaceDraw();
  HL2SB_FrameStatsCatScope fcScope( HL2SB_FCAT_SURF_TEXRECT );
  surface()->DrawTexturedSubRect(x, y, SurfaceEndPixel(x, w), SurfaceEndPixel(y, h), uv[0], uv[1], uv[2], uv[3]);
  return 0;
}

// ---------------------------------------------------------------------------
// HL2SB: GMod's surface.DrawTexturedRectRotated( x, y, w, h, rotation ).
//
//   * x, y are the CENTRE of the rectangle, not its top-left corner.
//   * rotation is in degrees.
//     (https://wiki.facepunch.com/gmod/surface.DrawTexturedRectRotated)
//
// GMod's engine gained a real ISurface entry point for this; Source 2013's
// vgui::ISurface does not have one.  It does, however, expose
// ISurface::DrawTexturedPolygon(), so the quad is built here and handed to it
// -- no interface change and no vguimatsurface/engine rebuild, the binding
// lives entirely in client.dll and GameUI.dll.
//
// Direction: positive rotation is counter-clockwise on screen (y grows down).
// That is not a guess -- GMod's own HUD depends on it.  cl_hudpickup.lua blits
// the same gui/corner8 four times at 0/90/180/270 and the rounding only lands in
// the correct screen corner with this sign; it is the same mapping
// draw.RoundedBoxEx() gets from flipping its UVs
// (TL 0,0,1,1 / TR 1,0,0,1 / BL 0,1,1,0 / BR 1,1,0,0).
//
// Texture coordinates are 0..1 from corner to corner.  That is correct here
// because CTextureDictionary::GetTextureTexCoords() only deviates from 0..1 for
// fonts, which live in a shared page and are never drawn through this path.
// ---------------------------------------------------------------------------
static int surface_DrawTexturedRectRotated (lua_State *L) {
  int x, y, w, h;
  const bool validRect = OPGM_ReadSurfaceRect( L, x, y, w, h );
  float flRot;
  if ( !OPGM_TrySurfaceFloat( luaL_checknumber( L, 5 ), flRot ) || !validRect )
    return 0;

  const float flRad = flRot * 0.017453292519943295f;   // degrees -> radians
  const float flCos = cosf(flRad);
  const float flSin = sinf(flRad);

  const float flHW = w * 0.5f;
  const float flHH = h * 0.5f;

  // Local corner offsets and their texture coordinates, clockwise from top-left.
  static const float pflCX[4] = { -1.0f,  1.0f,  1.0f, -1.0f };
  static const float pflCY[4] = { -1.0f, -1.0f,  1.0f,  1.0f };
  static const float pflCU[4] = {  0.0f,  1.0f,  1.0f,  0.0f };
  static const float pflCV[4] = {  0.0f,  0.0f,  1.0f,  1.0f };

  Vertex_t verts[4];
  for ( int i = 0; i < 4; ++i )
  {
    const float flPX = pflCX[i] * flHW;
    const float flPY = pflCY[i] * flHH;

    verts[i].m_Position.x = x + ( flPX * flCos + flPY * flSin );
    verts[i].m_Position.y = y + ( -flPX * flSin + flPY * flCos );
    if ( !IsFinite( verts[i].m_Position.x ) || !IsFinite( verts[i].m_Position.y ) )
      return 0;
    verts[i].m_TexCoord.x = pflCU[i];
    verts[i].m_TexCoord.y = pflCV[i];
  }

  HL2SB_FrameStats_AddSurfaceDraw();
  HL2SB_FrameStatsCatScope fcScope( HL2SB_FCAT_SURF_TEXRECT );
  surface()->DrawTexturedPolygon( 4, verts, true );
  return 0;
}

static bool OPGM_ReadSurfacePolyNumber( lua_State *L, const char *name, float &value )
{
  lua_getfield( L, -1, name );
  const double number = lua_type( L, -1 ) == LUA_TNUMBER ? lua_tonumber( L, -1 ) : 0.0;
  lua_pop( L, 1 );
  return OPGM_TrySurfaceFloat( number, value );
}

static int surface_DrawPoly( lua_State *L )
{
  luaL_checktype( L, 1, LUA_TTABLE );
  Vertex_t vertices[4095];
  int count = 0;
  for ( int index = 1; index < 4096; ++index )
  {
    lua_pushinteger( L, index );
    lua_gettable( L, 1 );
    if ( !lua_istable( L, -1 ) )
    {
      lua_pop( L, 1 );
      if ( index == 1 )
        return luaL_argerror( L, 1, "first vertex must be a table" );
      break;
    }
    Vertex_t &vertex = vertices[count++];
    const bool valid = OPGM_ReadSurfacePolyNumber( L, "x", vertex.m_Position.x ) &&
                       OPGM_ReadSurfacePolyNumber( L, "y", vertex.m_Position.y ) &&
                       OPGM_ReadSurfacePolyNumber( L, "u", vertex.m_TexCoord.x ) &&
                       OPGM_ReadSurfacePolyNumber( L, "v", vertex.m_TexCoord.y );
    lua_pop( L, 1 );
    if ( !valid )
      return 0;
  }
  if ( count < 3 )
    return 0;

  HL2SB_FrameStats_AddSurfaceDraw();
  HL2SB_FrameStatsCatScope fcScope( HL2SB_FCAT_SURF_TEXRECT );
  surface()->DrawTexturedPolygon( count, vertices, true );
  return 0;
}

static int surface_EnableMouseCapture (lua_State *L) {
  surface()->EnableMouseCapture(luaL_checkvpanel(L, 1), luaL_checkboolean(L, 2));
  return 0;
}

static int surface_FlashWindow (lua_State *L) {
  surface()->FlashWindow(luaL_checkvpanel(L, 1), luaL_checkboolean(L, 2));
  return 0;
}

static int surface_GetAbsoluteWindowBounds (lua_State *L) {
  int x, y, wide, tall;
  surface()->GetAbsoluteWindowBounds(x, y, wide, tall);
  lua_pushinteger(L, x);
  lua_pushinteger(L, y);
  lua_pushinteger(L, wide);
  lua_pushinteger(L, tall);
  return 4;
}

static int surface_GetBitmapFontName (lua_State *L) {
  lua_pushstring(L, surface()->GetBitmapFontName(luaL_checkstring(L, 1)));
  return 1;
}

static int surface_GetCharABCwide (lua_State *L) {
  int a, b, c;
  surface()->GetCharABCwide(luaL_checkfont(L, 1), luaL_checkint(L, 2), a, b, c);
  lua_pushinteger(L, a);
  lua_pushinteger(L, b);
  lua_pushinteger(L, c);
  return 3;
}

static int surface_GetCharacterWidth (lua_State *L) {
  lua_pushinteger(L, surface()->GetCharacterWidth(luaL_checkfont(L, 1), luaL_checkint(L, 2)));
  return 1;
}

static int surface_GetEmbeddedPanel (lua_State *L) {
  lua_pushpanel(L, surface()->GetEmbeddedPanel());
  return 1;
}

static int surface_GetFontAscent (lua_State *L) {
  wchar_t wch[3] = { 0, 0, 0 };
  g_pVGuiLocalize->ConvertANSIToUnicode(luaL_checkstring(L, 2), wch, sizeof(wch));
  lua_pushinteger(L, surface()->GetFontAscent(luaL_checkfont(L, 1), wch[0]));
  return 1;
}

static int surface_GetFontTall (lua_State *L) {
  lua_pushinteger(L, surface()->GetFontTall(luaL_checkfont(L, 1)));
  return 1;
}

static int surface_GetModalPanel (lua_State *L) {
  lua_pushpanel(L, surface()->GetModalPanel());
  return 1;
}

static int surface_GetNotifyPanel (lua_State *L) {
  lua_pushpanel(L, surface()->GetNotifyPanel());
  return 1;
}

static int surface_GetPopup (lua_State *L) {
  lua_pushpanel(L, surface()->GetPopup(luaL_checkint(L, 1)));
  return 1;
}

static int surface_GetPopupCount (lua_State *L) {
  lua_pushinteger(L, surface()->GetPopupCount());
  return 1;
}

static int surface_GetProportionalBase (lua_State *L) {
  int width, height;
  surface()->GetProportionalBase(width, height);
  lua_pushinteger(L, width);
  lua_pushinteger(L, height);
  return 2;
}

static int surface_GetResolutionKey (lua_State *L) {
  lua_pushstring(L, surface()->GetResolutionKey());
  return 1;
}

static int surface_GetScreenSize (lua_State *L) {
  int wide, tall;
  surface()->GetScreenSize(wide, tall);
  lua_pushinteger(L, wide);
  lua_pushinteger(L, tall);
  return 2;
}

// HL2SB GMod compat (2026-09-25): GMod's surface.GetTextSize( text )
// measures with the font last set via surface.SetFont (wiki).  Track it
// here; GetTextSize falls back to it for the single-argument form.
// The client owns two Lua realms, each with its own current font for measurement.
static const char *const OPGM_LAST_SURFACE_TEXT_FONT = "opgm_last_surface_text_font";
static int surface_GetTextSize (lua_State *L) {
  // Keep the legacy explicit HFont overload. The public form uses this realm's
  // current font and accepts arguments that can be converted to a string.
  const bool hasExplicitFont = lua_gettop( L ) > 1 && luaL_testudata( L, 1, "HFont" );
  HFont font;
  if ( hasExplicitFont )
    font = luaL_checkfont( L, 1 );
  else
  {
    lua_getfield( L, LUA_REGISTRYINDEX, OPGM_LAST_SURFACE_TEXT_FONT );
    font = static_cast<HFont>( lua_tointeger( L, -1 ) );
    lua_pop( L, 1 );
    if ( font == 0 )
      return 0;
  }

  const int arg = hasExplicitFont ? 2 : 1;
  const char *utf8 = hasExplicitFont ? luaL_checkstring( L, arg ) : lua_tolstring( L, arg, NULL );
  if ( !utf8 )
  {
    lua_pushinteger( L, 0 );
    lua_pushinteger( L, 0 );
    return 2;
  }
  const size_t bytes = OPGM_SurfaceTextLength( L, arg, utf8 );
  HL2SB_FrameStatsCatScope fcScope( HL2SB_FCAT_SURF_TEXTMEASURE );
  CUtlVectorFixedGrowable<wchar_t, 256> buffer;
  const wchar_t *text = SurfaceWideText( utf8, bytes, buffer );
  int wide = 0;
  int tall = 0;
  surface()->GetTextSize( font, text, wide, tall );
  lua_pushinteger(L, wide);
  lua_pushinteger(L, tall);
  return 2;
}

static int surface_GetTitle (lua_State *L) {
  char szTitle[256];
  const wchar_t *wszTitle = surface()->GetTitle(luaL_checkvpanel(L, 1));
  g_pVGuiLocalize->ConvertUnicodeToANSI( wszTitle, szTitle, sizeof( szTitle ) );
  lua_pushstring(L, szTitle);
  return 1;
}

static int surface_GetTopmostPopup (lua_State *L) {
  lua_pushpanel(L, surface()->GetTopmostPopup());
  return 1;
}

static int surface_GetWorkspaceBounds (lua_State *L) {
  int x, y, wide, tall;
  surface()->GetWorkspaceBounds(x, y, wide, tall);
  lua_pushinteger(L, x);
  lua_pushinteger(L, y);
  lua_pushinteger(L, wide);
  lua_pushinteger(L, tall);
  return 4;
}

static int surface_GetZPos (lua_State *L) {
  lua_pushnumber(L, surface()->GetZPos());
  return 1;
}

static int surface_HasCursorPosFunctions (lua_State *L) {
  lua_pushboolean(L, surface()->HasCursorPosFunctions());
  return 1;
}

static int surface_HasFocus (lua_State *L) {
  lua_pushboolean(L, surface()->HasFocus());
  return 1;
}

static int surface_Invalidate (lua_State *L) {
  surface()->Invalidate(luaL_checkvpanel(L, 1));
  return 0;
}

static int surface_IsCursorLocked (lua_State *L) {
  lua_pushboolean(L, surface()->IsCursorLocked());
  return 1;
}

static int surface_IsCursorVisible (lua_State *L) {
  lua_pushboolean(L, surface()->IsCursorVisible());
  return 1;
}

static int surface_IsFontAdditive (lua_State *L) {
  lua_pushboolean(L, surface()->IsFontAdditive(luaL_checkfont(L, 1)));
  return 1;
}

static int surface_IsMinimized (lua_State *L) {
  lua_pushboolean(L, surface()->IsMinimized(luaL_checkvpanel(L, 1)));
  return 1;
}

static int surface_IsTextureIDValid (lua_State *L) {
  lua_pushboolean(L, surface()->IsTextureIDValid(luaL_checkint(L, 1)));
  return 1;
}

static int surface_IsWithin (lua_State *L) {
  lua_pushboolean(L, surface()->IsWithin(luaL_checkint(L, 1), luaL_checkint(L, 2)));
  return 1;
}

static int surface_LockCursor (lua_State *L) {
  surface()->LockCursor();
  return 0;
}

static int surface_MovePopupToBack (lua_State *L) {
  surface()->MovePopupToBack(luaL_checkvpanel(L, 1));
  return 0;
}

static int surface_MovePopupToFront (lua_State *L) {
  surface()->MovePopupToFront(luaL_checkvpanel(L, 1));
  return 0;
}

static int surface_NeedKBInput (lua_State *L) {
  lua_pushboolean(L, surface()->NeedKBInput());
  return 1;
}

static int surface_OnScreenSizeChanged (lua_State *L) {
  surface()->OnScreenSizeChanged(luaL_checkint(L, 1), luaL_checkint(L, 2));
  return 0;
}

static int surface_PaintTraverse (lua_State *L) {
  surface()->PaintTraverse(luaL_checkvpanel(L, 1));
  return 0;
}

static int surface_PaintTraverseEx (lua_State *L) {
  surface()->PaintTraverseEx(luaL_checkvpanel(L, 1), luaL_optboolean(L, 2, false));
  return 0;
}

static int surface_PlaySound (lua_State *L) {
  surface()->PlaySound(luaL_checkstring(L, 1));
  return 0;
}

static int surface_PopMakeCurrent (lua_State *L) {
  surface()->PopMakeCurrent(luaL_checkvpanel(L, 1));
  return 0;
}

static int surface_RunFrame (lua_State *L) {
  surface()->RunFrame();
  return 0;
}

static int surface_SetAllowHTMLJavaScript (lua_State *L) {
  surface()->SetAllowHTMLJavaScript(luaL_checkboolean(L, 1));
  return 0;
}

static int surface_SetBitmapFontName (lua_State *L) {
  surface()->SetBitmapFontName(luaL_checkstring(L, 1), luaL_checkstring(L, 2));
  return 0;
}

// HL2SB: GMod-style SetFont by string name.  GMod scripts (and the ported
// draw.lua) call surface.SetFont("DermaDefault") / surface.SetFont("Default")
// where the argument is a face NAME, not an HFont handle.  The stock binding
// only has SetFontGlyphSet(hfont,...). Resolve the name to an HFont and select
// it for text drawing. An unknown name reports an error.
static int surface_SetFont (lua_State *L) {
  HL2SB_FrameStatsCatScope fcScope( HL2SB_FCAT_SURF_SETFONT );
  const char *szName = luaL_checkstring(L, 1);

  // HL2SB: the shared resolver (LuaFont_ResolveByName above) -- registry first
  // (fonts made at runtime with the GMod form of surface.CreateFont must win
  // over the scheme, which cannot know about them), then the scheme.
  HFont hFont = LuaFont_ResolveByNameInternal( L, szName, false );
  lua_pushinteger( L, hFont );
  lua_setfield( L, LUA_REGISTRYINDEX, OPGM_LAST_SURFACE_TEXT_FONT );

  if ( hFont == 0 )
  {
    luasrc_LuaErrorMsgF( "'%s' isn't a valid font\n", szName );
    return 0;
  }

  surface()->DrawSetTextFont( hFont );
  return 0;
}

static int surface_SetEmbeddedPanel (lua_State *L) {
  surface()->SetEmbeddedPanel(luaL_checkvpanel(L, 1));
  return 0;
}

static int surface_SetFontGlyphSet (lua_State *L) {
  lua_pushboolean(L, surface()->SetFontGlyphSet(luaL_checkfont(L, 1), luaL_checkstring(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4), luaL_checkint(L, 5), luaL_checkint(L, 6), luaL_checkint(L, 7), luaL_optint(L, 8, 0), luaL_optint(L, 9, 0)));
  return 1;
}

static int surface_SetTranslateExtendedKeys (lua_State *L) {
  surface()->SetTranslateExtendedKeys(luaL_checkboolean(L, 1));
  return 0;
}

static int surface_SetWorkspaceInsets (lua_State *L) {
  surface()->SetWorkspaceInsets(luaL_checkint(L, 1), luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4));
  return 0;
}

static int surface_SupportsFeature (lua_State *L) {
  surface()->SupportsFeature((ISurface::SurfaceFeature_e)luaL_checkint(L, 1));
  return 0;
}

static int surface_SurfaceGetCursorPos (lua_State *L) {
  int x, y;
  surface()->SurfaceGetCursorPos(x, y);
  lua_pushinteger(L, x);
  lua_pushinteger(L, y);
  return 2;
}

static int surface_SurfaceSetCursorPos (lua_State *L) {
  surface()->SurfaceSetCursorPos(luaL_checkint(L, 1), luaL_checkint(L, 2));
  return 0;
}

static int surface_UnlockCursor (lua_State *L) {
  surface()->UnlockCursor();
  return 0;
}


static const luaL_Reg surfacelib[] = {
  {"AddBitmapFontFile",   surface_AddBitmapFontFile},
  {"AddCustomFontFile",   surface_AddCustomFontFile},
  {"AddPanel",   surface_AddPanel},
  {"ApplyChanges",   surface_ApplyChanges},
  {"BringToFront",   surface_BringToFront},
  {"CalculateMouseVisible",   surface_CalculateMouseVisible},
  {"ClearTemporaryFontCache",   surface_ClearTemporaryFontCache},
  {"CreateFont",   surface_CreateFont},
  {"CreateNewTextureID",   surface_CreateNewTextureID},
  {"CreatePopup",   surface_CreatePopup},
  {"DrawFilledRect",   surface_DrawFilledRect},
  {"DrawFilledRectFade",   surface_DrawFilledRectFade},
  {"DrawFlushText",   surface_DrawFlushText},
  {"DrawGetAlphaMultiplier",   surface_DrawGetAlphaMultiplier},
  {"DrawGetTextPos",   surface_DrawGetTextPos},
  {"DrawGetTextureFile",   surface_DrawGetTextureFile},
  {"DrawGetTextureId",   surface_DrawGetTextureId},
  {"DrawGetTextureSize",   surface_DrawGetTextureSize},
  {"DrawLine",   surface_DrawLine},
  {"DrawCircle", surface_DrawCircle},
  {"DrawOutlinedCircle",   surface_DrawOutlinedCircle},
  {"DrawOutlinedRect",   surface_DrawOutlinedRect},
  {"DrawRect",   surface_DrawRect},
  {"DrawPrintText",   surface_DrawPrintText},
  {"DrawText",   surface_DrawText},
  {"DrawSetAlphaMultiplier",   surface_DrawSetAlphaMultiplier},
  {"DrawSetColor",   surface_DrawSetColor},
  {"DrawSetTextColor",   surface_DrawSetTextColor},
  {"DrawSetTextFont",   surface_DrawSetTextFont},
  {"DrawSetTextPos",   surface_DrawSetTextPos},
  {"DrawSetTextScale",   surface_DrawSetTextScale},
  {"SetAlphaMultiplier",   surface_SetAlphaMultiplier},
  {"GetAlphaMultiplier",   surface_GetAlphaMultiplier},
  {"GetTextureID",     surface_GetTextureID},
  {"SetTexture",       surface_SetTexture},
  {"DrawSetTexture",   surface_DrawSetTexture},
  {"DrawSetTextureFile",   surface_DrawSetTextureFile},
  {"DrawSetTexturePNG",    surface_DrawSetTexturePNG},
  {"DrawTexturedRect",   surface_DrawTexturedRect},
  {"__hl2sb_cornerRect", surface_DrawTexturedRectCorners},
  {"DrawTexturedSubRect",   surface_DrawTexturedSubRect},
  // HL2SB: GMod spellings.  Both are pure translations onto the stock bindings
  // (DrawTexturedSubRect / DrawTexturedPolygon), added so GMod's own draw.lua
  // and cl_hudpickup.lua run unmodified.
  {"DrawTexturedRectUV",   surface_DrawTexturedRectUV},
  {"DrawTexturedRectRotated",   surface_DrawTexturedRectRotated},
  {"DrawPoly",   surface_DrawPoly},
  {"EnableMouseCapture",   surface_EnableMouseCapture},
  {"FlashWindow",   surface_FlashWindow},
  {"GetAbsoluteWindowBounds",   surface_GetAbsoluteWindowBounds},
  {"GetBitmapFontName",   surface_GetBitmapFontName},
  {"GetCharABCwide",   surface_GetCharABCwide},
  {"GetCharacterWidth",   surface_GetCharacterWidth},
  {"GetEmbeddedPanel",   surface_GetEmbeddedPanel},
  {"GetFontAscent",   surface_GetFontAscent},
  {"GetFontTall",   surface_GetFontTall},
  {"GetModalPanel",   surface_GetModalPanel},
  {"GetNotifyPanel",   surface_GetNotifyPanel},
  {"GetPopup",   surface_GetPopup},
  {"GetPopupCount",   surface_GetPopupCount},
  {"GetProportionalBase",   surface_GetProportionalBase},
  {"GetResolutionKey",   surface_GetResolutionKey},
  {"GetScreenSize",   surface_GetScreenSize},
  {"GetTextSize",   surface_GetTextSize},
  {"GetTextPos",   surface_DrawGetTextPos},
  {"GetTextureSize",   surface_GetTextureSize},
  {"GetTitle",   surface_GetTitle},
  {"GetTopmostPopup",   surface_GetTopmostPopup},
  {"GetWorkspaceBounds",   surface_GetWorkspaceBounds},
  {"GetZPos",   surface_GetZPos},
  {"HasCursorPosFunctions",   surface_HasCursorPosFunctions},
  {"HasFocus",   surface_HasFocus},
  {"Invalidate",   surface_Invalidate},
  {"IsCursorLocked",   surface_IsCursorLocked},
  {"IsCursorVisible",   surface_IsCursorVisible},
  {"IsFontAdditive",   surface_IsFontAdditive},
  {"IsMinimized",   surface_IsMinimized},
  {"IsTextureIDValid",   surface_IsTextureIDValid},
  {"IsWithin",   surface_IsWithin},
  {"LockCursor",   surface_LockCursor},
  {"MovePopupToBack",   surface_MovePopupToBack},
  {"MovePopupToFront",   surface_MovePopupToFront},
  {"NeedKBInput",   surface_NeedKBInput},
  {"OnScreenSizeChanged",   surface_OnScreenSizeChanged},
  {"PaintTraverse",   surface_PaintTraverse},
  {"PaintTraverseEx",   surface_PaintTraverseEx},
  {"PlaySound",   surface_PlaySound},
  {"GetScissorRect", surface_GetScissorRect},
  {"GetPanelPaintState", surface_GetPanelPaintState},
  {"DisableClipping", HL2SB_DisableClipping},
  {"PopMakeCurrent",   surface_PopMakeCurrent},
  {"RunFrame",   surface_RunFrame},
  {"SetAllowHTMLJavaScript",   surface_SetAllowHTMLJavaScript},
  {"SetBitmapFontName",   surface_SetBitmapFontName},
  {"SetFont",   surface_SetFont},
  {"SetEmbeddedPanel",   surface_SetEmbeddedPanel},
  {"SetFontGlyphSet",   surface_SetFontGlyphSet},
  {"SetDrawColor",   surface_SetDrawColor},
  {"GetDrawColor",   surface_GetDrawColor},
  {"SetMaterial",   surface_SetMaterial},
  {"SetTextColor",   surface_SetTextColor},
  {"GetTextColor",   surface_GetTextColor},
  {"SetTextPos",   surface_DrawSetTextPos},
  {"SetTranslateExtendedKeys",   surface_SetTranslateExtendedKeys},
  {"SetWorkspaceInsets",   surface_SetWorkspaceInsets},
  {"SupportsFeature",   surface_SupportsFeature},
  {"SurfaceGetCursorPos",   surface_SurfaceGetCursorPos},
  {"SurfaceSetCursorPos",   surface_SurfaceSetCursorPos},
  {"UnlockCursor",   surface_UnlockCursor},
  // HL2SB GMod compat: surface.ScreenWidth()/ScreenHeight() -- GMod wiki marks
  // both deprecated in favour of ScrW()/ScrH(), but the Nuke Pack's HUD effects
  // still call them; same answer as the gui.* pair above.
  {"ScreenWidth",   HL2SB_gui_ScreenWidth},
  {"ScreenHeight",   HL2SB_gui_ScreenHeight},
  {NULL, NULL}
};


/*
** Open surface library
*/
LUALIB_API int luaopen_surface (lua_State *L) {
  luaL_register(L, LUA_SURFACELIBNAME, surfacelib);

  // HL2SB: create the surface.SetMaterial texture slot here, outside of any paint.
  if ( s_nMaterialDrawTextureID == -1 ) {
    s_nMaterialDrawTextureID = surface()->CreateNewTextureID();
  }

  // HL2SB: GMod's client global that lives on IMatSystemSurface.
  lua_pushcfunction(L, HL2SB_DisableClipping);
  lua_setglobal(L, "DisableClipping");

  // HL2SB: GMod's gui.* library.
  //
  // lua/vgui/DFrame.lua:218 (DFrame:OnMousePressed) calls gui.MouseX()/MouseY()
  // to start a drag, so a DFrame could not be dragged at all:
  //
  //   lua/vgui/DFrame.lua:218: attempt to index a nil value (global 'gui')
  //
  // Nothing else in this engine owns the name (the error above proves it was
  // nil), so the table is built here, next to the other client-only globals.
  lua_newtable(L);
  lua_pushcfunction(L, HL2SB_gui_MouseX);
  lua_setfield(L, -2, "MouseX");
  lua_pushcfunction(L, HL2SB_gui_MouseY);
  lua_setfield(L, -2, "MouseY");
  lua_pushcfunction(L, HL2SB_gui_SetMousePos);
  lua_setfield(L, -2, "SetMousePos");
#ifdef CLIENT_DLL
  lua_pushcfunction(L, HL2SB_gui_EnableScreenClicker);
  lua_setfield(L, -2, "EnableScreenClicker");
  lua_pushcfunction(L, OPGM_GuiActivateGameUI);
  lua_setfield(L, -2, "ActivateGameUI");
  lua_pushcfunction(L, OPGM_GuiHideGameUI);
  lua_setfield(L, -2, "HideGameUI");
  if (L != LGameUI) {
    lua_pushcfunction(L, OPGM_GuiAddCaption);
    lua_setfield(L, -2, "AddCaption");
  }
  lua_pushcfunction(L, OPGM_GuiInternalCursorMoved);
  lua_setfield(L, -2, "InternalCursorMoved");
  lua_pushcfunction(L, OPGM_GuiInternalKeyCodePressed);
  lua_setfield(L, -2, "InternalKeyCodePressed");
  lua_pushcfunction(L, OPGM_GuiInternalKeyCodeReleased);
  lua_setfield(L, -2, "InternalKeyCodeReleased");
  lua_pushcfunction(L, OPGM_GuiInternalKeyCodeTyped);
  lua_setfield(L, -2, "InternalKeyCodeTyped");
  lua_pushcfunction(L, OPGM_GuiInternalKeyTyped);
  lua_setfield(L, -2, "InternalKeyTyped");
  lua_pushcfunction(L, OPGM_GuiInternalMouseDoublePressed);
  lua_setfield(L, -2, "InternalMouseDoublePressed");
  lua_pushcfunction(L, HL2SB_gui_InternalMousePressed);
  lua_setfield(L, -2, "InternalMousePressed");
  lua_pushcfunction(L, HL2SB_gui_InternalMouseReleased);
  lua_setfield(L, -2, "InternalMouseReleased");
  lua_pushcfunction(L, HL2SB_gui_InternalMouseWheeled);
  lua_setfield(L, -2, "InternalMouseWheeled");
#endif
  lua_pushcfunction(L, HL2SB_gui_MousePos);
  lua_setfield(L, -2, "MousePos");
  lua_pushcfunction(L, HL2SB_gui_ScreenWidth);
  lua_setfield(L, -2, "ScreenWidth");
  lua_pushcfunction(L, HL2SB_gui_ScreenHeight);
  lua_setfield(L, -2, "ScreenHeight");
  lua_pushcfunction(L, HL2SB_gui_IsConsoleVisible);
  lua_setfield(L, -2, "IsConsoleVisible");
  lua_pushcfunction(L, HL2SB_gui_IsGameUIVisible);
  lua_setfield(L, -2, "IsGameUIVisible");
  // gui.OpenURL( url ) -- GMod's "open this link in the browser".
  //
  // lua/vgui/dlabelurl.lua opens the label's URL on click.  GMod's own gui.OpenURL
  // went through vgui's ISystem / the Steam overlay; this fork has no Steam overlay
  // binding reachable from Lua, but vgui2 does ship ISystem::ShellExecute
  // (public/vgui/ISystem.h:41 -- "use this with the open command to launch web
  // browsers/explorer windows"), so that is the route taken here.
  lua_pushcfunction(L, HL2SB_gui_OpenURL);
  lua_setfield(L, -2, "OpenURL");
  lua_pushcfunction(L, HL2SB_gui_ScreenToVector);
  lua_setfield(L, -2, "ScreenToVector");
  lua_setglobal(L, "gui");

  return 1;
}


/*
** Open FONTFLAG library
*/
LUALIB_API int luaopen_FONTFLAG (lua_State *L) {
  BEGIN_LUA_SET_ENUM_LIB(L, LUA_FONTFLAGLIBNAME);
    lua_pushenum(L, vgui::ISurface::FONTFLAG_NONE, "NONE");
    lua_pushenum(L, vgui::ISurface::FONTFLAG_ITALIC, "ITALIC");
    lua_pushenum(L, vgui::ISurface::FONTFLAG_UNDERLINE, "UNDERLINE");
    lua_pushenum(L, vgui::ISurface::FONTFLAG_STRIKEOUT, "STRIKEOUT");
    lua_pushenum(L, vgui::ISurface::FONTFLAG_SYMBOL, "SYMBOL");
    lua_pushenum(L, vgui::ISurface::FONTFLAG_ANTIALIAS, "ANTIALIAS");
    lua_pushenum(L, vgui::ISurface::FONTFLAG_GAUSSIANBLUR, "GAUSSIANBLUR");
    lua_pushenum(L, vgui::ISurface::FONTFLAG_ROTARY, "ROTARY");
    lua_pushenum(L, vgui::ISurface::FONTFLAG_DROPSHADOW, "DROPSHADOW");
    lua_pushenum(L, vgui::ISurface::FONTFLAG_ADDITIVE, "ADDITIVE");
    lua_pushenum(L, vgui::ISurface::FONTFLAG_OUTLINE, "OUTLINE");
    lua_pushenum(L, vgui::ISurface::FONTFLAG_CUSTOM, "CUSTOM");
    lua_pushenum(L, vgui::ISurface::FONTFLAG_BITMAP, "BITMAP");
  END_LUA_SET_ENUM_LIB(L);
  return 0;
}

