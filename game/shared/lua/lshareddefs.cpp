//========= Copyright © 1996-2005, Valve Corporation, All rights reserved. ============//
//
// Purpose: Definitions that are shared by the game DLL and the client DLL.
//
// $NoKeywords: $
//=============================================================================//

#define lshareddefs_cpp

#include "cbase.h"
#include "ammodef.h"
#include "luamanager.h"
#include "hl2sb_lua_errors.h"
#include "lshareddefs.h"
#include "lbaseentity_shared.h"
#include "mathlib/lvector.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"


/*
** access functions (stack -> C)
*/


// Missing fields preserve legacy m_* values. GMod reports a malformed
// vector member without unwinding the caller and uses the zero vector.
static void ReadBulletVector( lua_State *L, int idx, const char *pszField, Vector &vecValue )
{
  lua_getfield( L, idx, pszField );
  if ( luaL_testudata( L, -1, "Vector" ) )
    vecValue = luaL_checkvector( L, -1 );
  else if ( !lua_isnil( L, -1 ) )
  {
    vecValue.Init();
    const char *pszMessage = lua_pushfstring( L, "GetTableMember: Invalid type %s, expecting Vector", luaL_typename( L, -1 ) );
    luaL_traceback( L, L, pszMessage, 1 );
    const char *pszReport = lua_tostring( L, -1 );
    luasrc_LuaErrorMsg( pszReport );
    HL2SB_DispatchLuaErrorHooks( L, pszMessage, pszReport );
    lua_pop( L, 2 );
  }
  lua_pop( L, 1 );
}

LUA_API lua_FireBulletsInfo_t lua_tofirebulletsinfo (lua_State *L, int idx) {
  luaL_checktype(L, idx, LUA_TTABLE);
  FireBulletsInfo_t info;

  // HL2SB: FireBulletsInfo_t's default constructor only initialises m_iAmmoType,
  // m_vecSrc and m_vecDirShooting under _DEBUG (shareddefs.h:686) -- in a release
  // build they are indeterminate, and GMod scripts routinely omit AmmoType
  // (weapon_nyangun.lua deliberately comments it out: "For some extremely stupid
  // reason this breaks the tracer effect").  The garbage then reaches
  // GetAmmoDef()->TracerType( info.m_iAmmoType ) / DamageType( ... ) and
  // pAmmoDef->Flags( ... ), which are plain array reads -- an out-of-range access.
  // 0 is the engine's own "None" ammo type, which is also GMod's fallback.
  info.m_iAmmoType = 0;
  info.m_flDamage = 1.0f;
  info.m_iPlayerDamage = 0;
  info.m_vecSrc.Init();
  info.m_vecDirShooting.Init();


  lua_getfield(L, idx, "m_bPrimaryAttack");
  if (!lua_isnil(L, -1))
    info.m_bPrimaryAttack = luaL_checkboolean(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "m_flDamageForceScale");
  if (!lua_isnil(L, -1))
    info.m_flDamageForceScale = luaL_checknumber(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "m_flDistance");
  if (!lua_isnil(L, -1))
    info.m_flDistance = luaL_checknumber(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "m_iAmmoType");
  if (!lua_isnil(L, -1))
    info.m_iAmmoType = luaL_checkint(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "m_iDamage");
  if (!lua_isnil(L, -1))
    info.m_flDamage = luaL_checkint(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "m_iPlayerDamage");
  if (!lua_isnil(L, -1))
    info.m_iPlayerDamage = luaL_checkint(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "m_iShots");
  if (!lua_isnil(L, -1))
    info.m_iShots = luaL_checkint(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "m_iTracerFreq");
  if (!lua_isnil(L, -1))
    info.m_iTracerFreq = luaL_checkint(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "m_nFlags");
  if (!lua_isnil(L, -1))
    info.m_nFlags = luaL_checkint(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "m_pAdditionalIgnoreEnt");
  if (!lua_isnil(L, -1))
    info.m_pAdditionalIgnoreEnt = lua_toentity(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "m_pAttacker");
  if (!lua_isnil(L, -1))
    info.m_pAttacker = lua_toentity(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "m_vecDirShooting");
  if (!lua_isnil(L, -1))
    info.m_vecDirShooting = luaL_checkvector(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "m_vecSpread");
  if (!lua_isnil(L, -1))
    info.m_vecSpread = luaL_checkvector(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "m_vecSrc");
  if (!lua_isnil(L, -1))
    info.m_vecSrc = luaL_checkvector(L, -1);
  lua_pop(L, 1);

  // HL2SB GMod SWEP compat: GMod bullet field names take priority when present.
  // GMod's ShootBullet always passes these keys, so an explicit 0 / origin value
  // must be honoured (the old "only if the m_* field is falsy" heuristic silently
  // dropped e.g. Damage = 0). Missing GMod keys still fall back to the m_* values
  // read above, so legacy HL2SB-style tables keep working.
  lua_getfield(L, idx, "Num");   // -> m_iShots
  if (!lua_isnil(L, -1))
    info.m_iShots = luaL_checkint(L, -1);
  lua_pop(L, 1);
  ReadBulletVector( L, idx, "Src", info.m_vecSrc );
  ReadBulletVector( L, idx, "Dir", info.m_vecDirShooting );
  ReadBulletVector( L, idx, "Spread", info.m_vecSpread );
  lua_getfield(L, idx, "Damage");  // -> m_flDamage
  if (!lua_isnil(L, -1))
    info.m_flDamage = luaL_checknumber(L, -1);
  lua_pop(L, 1);

  // A Lua FireBullets Damage value is authoritative for both players and NPCs.
  // Keep the explicit value separate from the ammo-definition fallback below.
  if ( info.m_flDamage > 0.0f )
    info.m_iPlayerDamage = 0;
  lua_getfield(L, idx, "Force");   // -> m_flDamageForceScale
  if (!lua_isnil(L, -1))
    info.m_flDamageForceScale = luaL_checknumber(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "AmmoType"); // -> m_iAmmoType (GMod passes a string ammo name)
  if (!lua_isnil(L, -1))
  {
    if (lua_type(L, -1) == LUA_TSTRING)
    {
      const char *pAmmo = lua_tostring(L, -1);
      int idx2 = GetAmmoDef()->Index(pAmmo);
      if (idx2 >= 0)
        info.m_iAmmoType = idx2;
    }
    else if (lua_isnumber(L, -1))
    {
      info.m_iAmmoType = luaL_checkint(L, -1);
    }
  }
  lua_pop(L, 1);
  lua_getfield(L, idx, "Tracer");   // -> m_iTracerFreq
  if (!lua_isnil(L, -1))
    info.m_iTracerFreq = luaL_checkint(L, -1);
  lua_pop(L, 1);

  // HL2SB GMod SWEP compat: GMod's ShootBullet sets bullet.Attacker (and
  // bullet.Inflictor).  FireBulletsInfo_t only carries m_pAttacker; ignore
  // Inflictor (HL2SB's FireBullets derives inflictor itself).
  lua_getfield(L, idx, "Attacker");  // -> m_pAttacker
  if (!lua_isnil(L, -1))
    info.m_pAttacker = lua_toentity(L, -1);
  lua_pop(L, 1);

  // HL2SB GMod compat (2026-10-14): GMod's Entity:FireBullets Lua binding
  // clamps the bullet table's Num to [1,128] and Force to [0,100] before the
  // shot reaches CBaseEntity::FireBullets (reference: GMod server.dll
  // Entity:FireBullets binding).  Damage is NOT clamped - GMod passes it
  // through unchanged, and the wiki documents no damage cap.
  // Without the Force clamp a SWEP carrying Force = 1000000 (the "Ultimate
  // Admin Gun" addon) applies 10000x GMod's maximum bullet force to every
  // physics object the shot touches; the client's sprite particle renderer
  // then exhausts the queued-render vertex pool (AllocVertices deliberate
  // crash) after a few shots.  Clamp here, at the single Lua entry point,
  // so C++ weapons (which GMod also leaves unclamped) keep their behavior.
  if ( info.m_iShots <= 0 )
    info.m_iShots = 1;
  else if ( info.m_iShots > 128 )
    info.m_iShots = 128;

  if ( info.m_flDamageForceScale < 0.0f )
    info.m_flDamageForceScale = 0.0f;
  else if ( info.m_flDamageForceScale > 100.0f )
    info.m_flDamageForceScale = 100.0f;

  return info;
}

LUA_API void lua_toemitsound (lua_State *L, int idx, EmitSound_t &ep) {
  luaL_checktype(L, idx, LUA_TTABLE);
  lua_getfield(L, idx, "m_nChannel");
  if (!lua_isnil(L, -1))
    ep.m_nChannel = luaL_checkint(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "m_pSoundName");
  if (!lua_isnil(L, -1))
    ep.m_pSoundName = luaL_checkstring(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "m_flVolume");
  if (!lua_isnil(L, -1))
    ep.m_flVolume = luaL_checknumber(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "m_SoundLevel");
  if (!lua_isnil(L, -1))
    ep.m_SoundLevel = (soundlevel_t)luaL_checkinteger(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "m_nFlags");
  if (!lua_isnil(L, -1))
    ep.m_nFlags = luaL_checkint(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "m_nPitch");
  if (!lua_isnil(L, -1))
    ep.m_nPitch = luaL_checkint(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "m_pOrigin");
  if (!lua_isnil(L, -1))
    ep.m_pOrigin = &luaL_checkvector(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "m_flSoundTime");
  if (!lua_isnil(L, -1))
    ep.m_flSoundTime = luaL_checknumber(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "m_pflSoundDuration");
  if (!lua_isnil(L, -1)) {
    float duration = luaL_checknumber(L, -1);
    ep.m_pflSoundDuration = &duration;
  }
  lua_pop(L, 1);
}

