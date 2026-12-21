//========= Copyright © 1996-2005, Valve Corporation, All rights reserved. ============//
//
// Purpose: Bridge native RGBA bytes and the Color tables from includes/util/color.lua.
//
// $NoKeywords: $
//=============================================================================//

#include "cbase.h"
#include "lua.hpp"

#include "lColor.h"
#include "luasrclib.h"
#include "luamanager.h"
#include <limits.h>

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

#ifdef _MSC_VER
// The Lua methods round-trip through HSV/HSL and floor the resulting channels.
// Reassociating the conversions can change an output byte.
#pragma float_control(precise, on, push)
#endif

static int OPGM_ColorInt( double value )
{
  // A failed signed conversion produces INT_MIN (zero in the low byte).
  return value >= INT_MIN && value < -(double)INT_MIN ? (int)value : INT_MIN;
}

static double OPGM_ColorField( lua_State *L, int idx, const char *field )
{
  lua_getfield( L, idx, field );
  const double value = lua_type( L, -1 ) == LUA_TNUMBER ? lua_tonumber( L, -1 ) : 255.0;
  lua_pop( L, 1 );
  return value;
}

LUA_API lua_Color lua_tocolor (lua_State *L, int idx) {
  luaL_checktype( L, idx, LUA_TTABLE );
  // Read order is observable through __index. Native Color stores the low bytes.
  const int a = OPGM_ColorInt( OPGM_ColorField( L, idx, "a" ) );
  const int b = OPGM_ColorInt( OPGM_ColorField( L, idx, "b" ) );
  const int g = OPGM_ColorInt( OPGM_ColorField( L, idx, "g" ) );
  const int r = OPGM_ColorInt( OPGM_ColorField( L, idx, "r" ) );
  return Color( r, g, b, a );
}

LUALIB_API lua_Color luaL_checkcolor (lua_State *L, int narg) {
  return lua_tocolor(L, narg);
}

LUA_API void lua_pushcolor (lua_State *L, const lua_Color &clr) {
  lua_createtable(L, 0, 4);
  lua_pushinteger(L, clr.r()); lua_setfield(L, -2, "r");
  lua_pushinteger(L, clr.g()); lua_setfield(L, -2, "g");
  lua_pushinteger(L, clr.b()); lua_setfield(L, -2, "b");
  lua_pushinteger(L, clr.a()); lua_setfield(L, -2, "a");
  luaL_getmetatable(L, LUA_COLORLIBNAME);
  lua_setmetatable(L, -2);
}

LUALIB_API lua_Color luaL_optcolor (lua_State *L, int narg, lua_Color def) {
  if (lua_isnoneornil(L, narg))
    return def;
  return luaL_checkcolor(L, narg);
}

LUALIB_API bool lua_iscolor (lua_State *L, int narg) {
  if (!lua_istable(L, narg))
    return false;
  if (!lua_getmetatable(L, narg))
    return false;
  luaL_getmetatable(L, LUA_COLORLIBNAME);
  bool bIsColor = lua_rawequal(L, -1, -2) != 0;
  lua_pop(L, 2);
  return bIsColor;
}

// Color-space conversion uses signed integer channels read through floats.
// It does not consume alpha or narrow the input to the renderer's byte color.
struct OPGM_ColorRGB
{
  explicit OPGM_ColorRGB( lua_State *L )
  {
    luaL_checktype( L, 1, LUA_TTABLE );
    b = OPGM_ColorInt( (float)OPGM_ColorField( L, 1, "b" ) );
    g = OPGM_ColorInt( (float)OPGM_ColorField( L, 1, "g" ) );
    r = OPGM_ColorInt( (float)OPGM_ColorField( L, 1, "r" ) );
    low = MIN( r, MIN( g, b ) );
    high = MAX( r, MAX( g, b ) );
  }

  int r, g, b;
  int low, high;
};

// Keep channel arithmetic defined even for Lua tables outside the RGB range.
static int OPGM_ColorDifference( int a, int b )
{
  return (int)( (unsigned int)a - (unsigned int)b );
}

static int OPGM_PushColorSpace( lua_State *L, float hue, float saturation, float value )
{
  lua_pushnumber( L, hue );
  lua_pushnumber( L, saturation * (1.0f / 255.0f) );
  lua_pushnumber( L, value * (1.0f / 255.0f) );
  return 3;
}

static int OPGM_ColorToHSV( lua_State *L )
{
  const OPGM_ColorRGB c( L );
  if ( c.high == c.low )
    return OPGM_PushColorSpace( L, 0, 0, (float)c.high );

  // HSV quantizes saturation to integer steps before scaling to [0,1].
  const double delta = (double)c.high - c.low;
  const int saturation = c.high ? OPGM_ColorInt( (delta / c.high) * 255.0 ) : INT_MIN;
  const double scale = 1.0 / delta;
  double hue;
  if ( c.high == c.r )
    hue = OPGM_ColorDifference( c.g, c.b ) * scale;
  else if ( c.high == c.g )
    hue = OPGM_ColorDifference( c.b, c.r ) * scale + 2.0;
  else
    hue = OPGM_ColorDifference( c.r, c.g ) * scale + 4.0;
  hue *= 60.0;
  if ( hue < 0.0 )
    hue += 360.0;
  if ( hue == 360.0 )
    hue = 0.0;
  return OPGM_PushColorSpace( L, (float)hue, (float)saturation, (float)c.high );
}

static int OPGM_ColorToHSL( lua_State *L )
{
  const OPGM_ColorRGB c( L );
  const int sum = (int)( (unsigned int)c.high + (unsigned int)c.low );
  const float lightness = sum * 0.5f;
  if ( c.high == c.low )
    return OPGM_PushColorSpace( L, 0, 0, lightness );

  // HSL uses the 0..255 range for hue as well as saturation and lightness.
  // The high-lightness branch uses a denominator of 511 - (max + min).
  const float delta = (float)OPGM_ColorDifference( c.high, c.low );
  const int divisor = lightness < 128.0f ? sum : 511 - sum;
  const float saturation = (delta * 255.0f) / divisor;
  float hue;
  if ( c.high == c.r )
    hue = OPGM_ColorDifference( c.g, c.b ) / delta;
  else if ( c.high == c.g )
    hue = OPGM_ColorDifference( c.b, c.r ) * (1.0f / delta) + 2.0f;
  else
    hue = OPGM_ColorDifference( c.r, c.g ) * (1.0f / delta) + 4.0f;
  hue *= 255.0f / 6.0f;
  if ( hue < 0.0f )
    hue += 255.0f;
  else if ( hue > 255.0f )
    hue -= 255.0f;
  return OPGM_PushColorSpace( L, hue * (360.0f / 255.0f), saturation, lightness );
}

#ifdef _MSC_VER
#pragma float_control(pop)
#endif

// The stock Lua bootstrap owns the class, constructors and named colors.
LUALIB_API int luaopen_Color (lua_State *L) {
  lua_pushcfunction( L, OPGM_ColorToHSV );
  lua_setglobal( L, "ColorToHSV" );
  lua_pushcfunction( L, OPGM_ColorToHSL );
  lua_setglobal( L, "ColorToHSL" );
  return 0;
}
