//========= Copyright © 1996-2005, Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
// $NoKeywords: $
//
//=============================================================================//
//
//  cdll_int.h
//
// 4-23-98  
// JOHN:  client dll interface declarations
//

#define lglobalvars_base_cpp

#include "cbase.h"
#include "debugoverlay_shared.h"
#include "engine/ivdebugoverlay.h"
#include "luamanager.h"
#include "luasrclib.h"
#include "mathlib/lvector.h"
#include "lColor.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"



static int debugoverlay_AddBoxOverlay (lua_State *L) {
  debugoverlay->AddBoxOverlay(luaL_checkvector(L, 1), luaL_checkvector(L, 2), luaL_checkvector(L, 3), luaL_checkangle(L, 4), luaL_checkint(L, 5), luaL_checkint(L, 6), luaL_checkint(L, 7), luaL_checkint(L, 8), luaL_checknumber(L, 9));
  return 0;
}

static int debugoverlay_AddBoxOverlay2 (lua_State *L) {
  debugoverlay->AddBoxOverlay2(luaL_checkvector(L, 1), luaL_checkvector(L, 2), luaL_checkvector(L, 3), luaL_checkangle(L, 4), luaL_checkcolor(L, 5), luaL_checkcolor(L, 6), luaL_checknumber(L, 7));
  return 0;
}

static int debugoverlay_AddGridOverlay (lua_State *L) {
  debugoverlay->AddGridOverlay(luaL_checkvector(L, 1));
  return 0;
}

static int debugoverlay_AddLineOverlay (lua_State *L) {
  debugoverlay->AddLineOverlay(luaL_checkvector(L, 1), luaL_checkvector(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4), luaL_checkint(L, 5), luaL_checkboolean(L, 6), luaL_checknumber(L, 7));
  return 0;
}

static int debugoverlay_AddLineOverlayAlpha (lua_State *L) {
  debugoverlay->AddLineOverlayAlpha(luaL_checkvector(L, 1), luaL_checkvector(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4), luaL_checkint(L, 5), luaL_checkint(L, 6), luaL_checkboolean(L, 7), luaL_checknumber(L, 8));
  return 0;
}

static int debugoverlay_AddScreenTextOverlay (lua_State *L) {
  debugoverlay->AddScreenTextOverlay(luaL_checknumber(L, 1), luaL_checknumber(L, 2), luaL_checknumber(L, 3), luaL_checkint(L, 4), luaL_checkint(L, 5), luaL_checkint(L, 6), luaL_checkboolean(L, 7), luaL_checkstring(L, 8));
  return 0;
}

static int debugoverlay_AddSweptBoxOverlay (lua_State *L) {
  debugoverlay->AddSweptBoxOverlay(luaL_checkvector(L, 1), luaL_checkvector(L, 2), luaL_checkvector(L, 3), luaL_checkvector(L, 4), luaL_checkangle(L, 5), luaL_checkint(L, 6), luaL_checkint(L, 7), luaL_checkint(L, 8), luaL_checkint(L, 9), luaL_checknumber(L, 10));
  return 0;
}

static int debugoverlay_AddTriangleOverlay (lua_State *L) {
  debugoverlay->AddTriangleOverlay(luaL_checkvector(L, 1), luaL_checkvector(L, 2), luaL_checkvector(L, 3), luaL_checkint(L, 4), luaL_checkint(L, 5), luaL_checkint(L, 6), luaL_checkint(L, 7), luaL_checkboolean(L, 8), luaL_checknumber(L, 9));
  return 0;
}

static int debugoverlay_Axis( lua_State *L )
{
  const Vector &origin = luaL_checkvector( L, 1 );
  const QAngle &angles = luaL_checkangle( L, 2 );
  const float size = luaL_checknumber( L, 3 );
  const float lifetime = luaL_optnumber( L, 4, 1.0 );
  const bool ignoreZ = luaL_optboolean( L, 5, false );
  static ConVarRef developer( "developer" );
  if ( developer.IsValid() && developer.GetBool() )
    NDebugOverlay::Axis( origin, angles, size, ignoreZ, lifetime );
  return 0;
}

static bool DebugOverlayEnabled()
{
  static ConVarRef developer("developer");
  return developer.IsValid() && developer.GetBool();
}

static int debugoverlay_Box(lua_State *L)
{
  if (!DebugOverlayEnabled())
    return 0;
  const Vector &origin = luaL_checkvector(L, 1);
  const Vector &mins = luaL_checkvector(L, 2);
  const Vector &maxs = luaL_checkvector(L, 3);
  const float duration = luaL_optnumber(L, 4, 1);
  const Color color = luaL_optcolor(L, 5, Color(255, 255, 255, 255));
  NDebugOverlay::Box(origin, mins, maxs, color.r(), color.g(), color.b(), color.a(), duration);
  return 0;
}

static int debugoverlay_BoxAngles(lua_State *L)
{
  if (!DebugOverlayEnabled())
    return 0;
  const Vector &origin = luaL_checkvector(L, 1);
  const Vector &mins = luaL_checkvector(L, 2);
  const Vector &maxs = luaL_checkvector(L, 3);
  const QAngle &angles = luaL_checkangle(L, 4);
  const float duration = luaL_optnumber(L, 5, 1);
  const Color color = luaL_optcolor(L, 6, Color(255, 255, 255, 255));
  NDebugOverlay::BoxAngles(origin, mins, maxs, angles, color.r(), color.g(), color.b(), color.a(), duration);
  return 0;
}

static int debugoverlay_SweptBox(lua_State *L)
{
  if (!DebugOverlayEnabled())
    return 0;
  const Vector &start = luaL_checkvector(L, 1);
  const Vector &end = luaL_checkvector(L, 2);
  const Vector &mins = luaL_checkvector(L, 3);
  const Vector &maxs = luaL_checkvector(L, 4);
  const QAngle &angles = luaL_checkangle(L, 5);
  const float duration = luaL_optnumber(L, 6, 1);
  const Color color = luaL_optcolor(L, 7, Color(255, 255, 255, 255));
  NDebugOverlay::SweptBox(start, end, mins, maxs, angles, color.r(), color.g(), color.b(), color.a(), duration);
  return 0;
}

static int debugoverlay_Sphere(lua_State *L)
{
  if (!DebugOverlayEnabled())
    return 0;
  const Vector &origin = luaL_checkvector(L, 1);
  const float radius = luaL_checknumber(L, 2);
  const float duration = luaL_optnumber(L, 3, 1);
  const Color color = luaL_optcolor(L, 4, Color(255, 255, 255, 255));
  const bool ignoreZ = luaL_optboolean(L, 5, false);
  NDebugOverlay::Sphere(origin, vec3_angle, radius, color.r(), color.g(), color.b(), color.a(), ignoreZ, duration);
  return 0;
}

static int debugoverlay_Cross(lua_State *L)
{
  if (!DebugOverlayEnabled())
    return 0;
  const Vector &position = luaL_checkvector(L, 1);
  const float size = luaL_checknumber(L, 2);
  const float duration = luaL_optnumber(L, 3, 1);
  const Color color = luaL_optcolor(L, 4, Color(255, 255, 255, 255));
  const bool ignoreZ = luaL_optboolean(L, 5, false);
  NDebugOverlay::Cross3D(position, size, color.r(), color.g(), color.b(), ignoreZ, duration);
  return 0;
}

static int debugoverlay_Line(lua_State *L)
{
  if (!DebugOverlayEnabled())
    return 0;
  const Vector &start = luaL_checkvector(L, 1);
  const Vector &end = luaL_checkvector(L, 2);
  const float duration = luaL_optnumber(L, 3, 1);
  const Color color = luaL_optcolor(L, 4, Color(255, 255, 255, 255));
  const bool ignoreZ = luaL_optboolean(L, 5, false);
  NDebugOverlay::Line(start, end, color.r(), color.g(), color.b(), ignoreZ, duration);
  return 0;
}

static int debugoverlay_Text(lua_State *L)
{
  if (!DebugOverlayEnabled())
    return 0;
  const Vector &origin = luaL_checkvector(L, 1);
  const char *text = luaL_checkstring(L, 2);
  const float duration = luaL_optnumber(L, 3, 1);
  const bool viewCheck = luaL_optboolean(L, 4, false);
  NDebugOverlay::Text(origin, text, viewCheck, duration);
  return 0;
}

static int debugoverlay_EntityTextAtPosition(lua_State *L)
{
  if (!DebugOverlayEnabled())
    return 0;
  const Vector &origin = luaL_checkvector(L, 1);
  const int line = luaL_checkint(L, 2);
  const char *text = luaL_checkstring(L, 3);
  const float duration = luaL_optnumber(L, 4, 1);
  const Color color = luaL_optcolor(L, 5, Color(255, 255, 255, 255));
  NDebugOverlay::EntityTextAtPosition(origin, line, text, duration, color.r(), color.g(), color.b(), color.a());
  return 0;
}

static int debugoverlay_ScreenText(lua_State *L)
{
  if (!DebugOverlayEnabled())
    return 0;
  const float x = luaL_checknumber(L, 1);
  const float y = luaL_checknumber(L, 2);
  const char *text = luaL_checkstring(L, 3);
  const float duration = luaL_optnumber(L, 4, 1);
  const Color color = luaL_optcolor(L, 5, Color(255, 255, 255, 255));
  NDebugOverlay::ScreenText(x, y, text, color.r(), color.g(), color.b(), color.a(), duration);
  return 0;
}

static int debugoverlay_ClearAllOverlays (lua_State *L) {
  debugoverlay->ClearAllOverlays();
  return 0;
}

static int debugoverlay_ClearDeadOverlays (lua_State *L) {
  debugoverlay->ClearDeadOverlays();
  return 0;
}

static int debugoverlay_ScreenPosition (lua_State *L) {
  lua_pushinteger(L, debugoverlay->ScreenPosition(luaL_checkvector(L, 1), luaL_checkvector(L, 2)));
  return 0;
}


static const luaL_Reg debugoverlaylib[] = {
  {"AddBoxOverlay",   debugoverlay_AddBoxOverlay},
  {"AddBoxOverlay2",   debugoverlay_AddBoxOverlay2},
  {"AddGridOverlay",   debugoverlay_AddGridOverlay},
  {"AddLineOverlay",   debugoverlay_AddLineOverlay},
  {"AddLineOverlayAlpha",   debugoverlay_AddLineOverlayAlpha},
  {"AddScreenTextOverlay",   debugoverlay_AddScreenTextOverlay},
  {"AddSweptBoxOverlay",   debugoverlay_AddSweptBoxOverlay},
  {"AddTriangleOverlay",   debugoverlay_AddTriangleOverlay},
  {"Axis", debugoverlay_Axis},
  {"Box", debugoverlay_Box},
  {"BoxAngles", debugoverlay_BoxAngles},
  {"SweptBox", debugoverlay_SweptBox},
  {"Sphere", debugoverlay_Sphere},
  {"Cross", debugoverlay_Cross},
  {"Line", debugoverlay_Line},
  {"Text", debugoverlay_Text},
  {"EntityTextAtPosition", debugoverlay_EntityTextAtPosition},
  {"ScreenText", debugoverlay_ScreenText},
  {"ClearAllOverlays",   debugoverlay_ClearAllOverlays},
  {"ClearDeadOverlays",   debugoverlay_ClearDeadOverlays},
  {"ScreenPosition",   debugoverlay_ScreenPosition},
  {NULL, NULL}
};


/*
** Open debugoverlay library
*/
LUALIB_API int luaopen_debugoverlay (lua_State *L) {
  luaL_register(L, LUA_DEBUGOVERLAYLIBNAME, debugoverlaylib);
  return 1;
}

