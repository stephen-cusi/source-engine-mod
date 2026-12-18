//===== Copyright © 1996-2005, Valve Corporation, All rights reserved. ======//
//
// Purpose: 
//
//===========================================================================//

#define leiface_cpp

#include "cbase.h"
#include "luamanager.h"
#include "luasrclib.h"
#include "lColor.h"
#include "tier1/lconvar.h"
#include "hl2sb_framestats_cat.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"


static int cvar_AllocateDLLIdentifier (lua_State *L) {
  lua_pushinteger(L, cvar->AllocateDLLIdentifier());
  return 1;
}

static int cvar_ConsoleColorPrintf (lua_State *L) {
  cvar->ConsoleColorPrintf(luaL_checkcolor(L, 1), "%s", luaL_checkstring(L, 2));
  return 0;
}

static int cvar_ConsoleDPrintf (lua_State *L) {
  cvar->ConsoleDPrintf("%s", luaL_checkstring(L, 1));
  return 0;
}

static int cvar_ConsolePrintf (lua_State *L) {
  cvar->ConsolePrintf("%s", luaL_checkstring(L, 1));
  return 0;
}

static int cvar_FindVar (lua_State *L) {
  HL2SB_FrameStatsCatScope fcScope( HL2SB_FCAT_CONVAR_LOOKUP );
  // HL2SB (2026-10-08): an unknown name must answer nil, the same contract the
  // one-argument read form of ConVar(name) and GetConVar_Internal already keep.
  // Pushing the NULL pointer wrapped as a ConVar userdata instead made every
  // `local v = cvar.FindVar(name); if ( v == nil )` style guard dead code
  // (cvars.Number's default fell into that class) and the first :GetFloat() on
  // such a value dereferenced the NULL object.
  ConVar *pFound = cvar->FindVar(luaL_checkstring(L, 1));
  if ( pFound == NULL )
    lua_pushnil(L);
  else
    lua_pushconvar(L, pFound);
  return 1;
}

static int cvar_GetCommandLineValue (lua_State *L) {
  lua_pushstring(L, cvar->GetCommandLineValue(luaL_checkstring(L, 1)));
  return 1;
}

static int cvar_RevertFlaggedConVars (lua_State *L) {
  cvar->RevertFlaggedConVars(luaL_checkint(L, 1));
  return 0;
}


static const luaL_Reg cvarlib[] = {
  {"AllocateDLLIdentifier",   cvar_AllocateDLLIdentifier},
  {"ConsoleColorPrintf",   cvar_ConsoleColorPrintf},
  {"ConsoleDPrintf",   cvar_ConsoleDPrintf},
  {"ConsolePrintf",   cvar_ConsolePrintf},
  {"FindVar",   cvar_FindVar},
  {"GetCommandLineValue",   cvar_GetCommandLineValue},
  {"RevertFlaggedConVars",   cvar_RevertFlaggedConVars},
  {NULL, NULL}
};


static bool PushLuaConVarChangeHandler( lua_State *state, const char *library, const char *handler )
{
  lua_getglobal( state, library );
  if ( lua_istable( state, -1 ) ) {
    lua_getfield( state, -1, handler );
    if ( lua_isfunction( state, -1 ) ) {
      lua_remove( state, -2 );
      return true;
    }
    lua_pop( state, 1 );
  }
  lua_pop( state, 1 );
  return false;
}

void CV_GlobalChange_Lua( IConVar *var, const char *pOldString, float flOldValue )
{
  lua_State *state = L;
  if ( !state || !var || !cvar || !lua_checkstack( state, 8 ) )
    return;

  const char *name = var->GetName();
  ConVar *changed = cvar->FindVar( name );
  if ( !changed )
    return;

  if ( PushLuaConVarChangeHandler( state, "cvars", "OnConVarChanged" ) ) {
    lua_pushstring( state, name );
    if ( changed->IsFlagSet( FCVAR_NEVER_AS_STRING ) ) {
      lua_pushnumber( state, flOldValue );
      lua_pushnumber( state, changed->GetFloat() );
    } else {
      lua_pushstring( state, pOldString ? pOldString : "" );
      lua_pushstring( state, changed->GetString() );
    }
    luasrc_pcall( state, 3, 0, 0 );
  } else if ( PushLuaConVarChangeHandler( state, "cvar", "CallGlobalChangeCallbacks" ) ) {
    lua_pushconvar( state, changed );
    lua_pushstring( state, pOldString );
    lua_pushnumber( state, flOldValue );
    luasrc_pcall( state, 3, 0, 0 );
  }
}

void InstallGlobalChangeCallbacks( void )
{
	// Install the global cvar callback
	cvar->InstallGlobalChangeCallback( CV_GlobalChange_Lua );
}

void RemoveGlobalChangeCallbacks( void )
{
	// Remove the global cvar callback
	cvar->RemoveGlobalChangeCallback( CV_GlobalChange_Lua );
}


/*
** Open cvar library
*/
LUALIB_API int luaopen_cvar (lua_State *L) {
  luaL_register(L, LUA_CVARLIBNAME, cvarlib);
  InstallGlobalChangeCallbacks();
  return 1;
}

