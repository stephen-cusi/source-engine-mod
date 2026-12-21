//========= Copyright © 1996-2005, Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================//
#define lbasecombatweapon_shared_cpp

#include "cbase.h"
#include "luamanager.h"
#include "luasrclib.h"
#include "lbasecombatweapon_shared.h"
#include "lbaseentity_shared.h"
#include "lbaseplayer_shared.h"
#include "basescripted.h"
#include "weapon_hl2mpbase_scriptedweapon.h"
#include "activitylist.h"
#include "mathlib/lvector.h"
#include "usermessages.h"
#ifndef CLIENT_DLL
#include "recipientfilter.h"
#endif

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

/*
** access functions (stack -> C)
*/


bool HL2SB_IsEntityUserdata( lua_State *L, int index );

LUA_API lua_CBaseCombatWeapon *lua_toweapon (lua_State *L, int idx) {
  if ( !HL2SB_IsEntityUserdata( L, idx ) )
    return NULL;
  const CBaseHandle *hWeapon = static_cast<const CBaseHandle *>( lua_touserdata( L, idx ) );
  return dynamic_cast<lua_CBaseCombatWeapon *>( hWeapon->Get() );
}



/*
** push functions (C -> stack)
*/


// HL2SB: the raw push (userdata + metatable), no side effects.  lua_pushweapon
// needs it for the seeded method's upvalue below -- routing that upvalue back
// through lua_pushweapon would recurse into the seed forever.
static void HL2SB_PushWeaponRaw (lua_State *L, const CBaseHandle &weaponHandle) {
  CBaseHandle *hWeapon = (CBaseHandle *)lua_newuserdata(L, sizeof(CBaseHandle));
  CopyConstruct(hWeapon, weaponHandle);
  luaL_getmetatable(L, "CBaseCombatWeapon");
  lua_setmetatable(L, -2);
}

// HL2SB (2026-10-11): WEAPON:GetOwner() as seen from a callback dispatched
// with the weapon's script TABLE as self.  A plain table can only answer
// script fields; the C method set lives on the userdata metatable and the
// instance table has no route to it -- stock weapon_base's FireAnimationEvent
// calls self:GetOwner():GetViewModel() on every CS muzzle event and raised
// "attempt to call a nil value (method 'GetOwner')" on the client.  The
// weapon itself rides as the upvalue (a handle, so the answer stays live
// after the weapon changes hands or is removed), and the lookup mirrors
// Entity:GetOwner, including its NULL entity result. A script-defined GetOwner keeps priority -- the
// seed only runs when the merged instance table has no GetOwner FUNCTION (a
// non-function value is shadowed, matching the userdata __index order).
static int HL2SB_WeaponTableGetOwner (lua_State *L) {
  CBaseCombatWeapon *pWeapon = lua_toweapon(L, lua_upvalueindex(1));
  if (pWeapon == NULL) {
    lua_pushnil(L);
    return 1;
  }
  CBaseEntity::PushLuaInstanceSafe(L, pWeapon->GetOwnerEntity());
  return 1;
}

LUA_API void lua_pushweapon (lua_State *L, lua_CBaseCombatWeapon *pWeapon) {
  // lua_newuserdata may run GC finalizers before returning. Capture the
  // serial-checked handle while the original pointer is still valid.
  CBaseHandle weaponHandle;
  weaponHandle.Set(pWeapon);
  HL2SB_PushWeaponRaw(L, weaponHandle);
  pWeapon = lua_toweapon(L, -1);

  /* HL2SB (2026-10-11): keep the instance table's GetOwner seed in place.
  ** Every callback dispatch refreshes the owner fields through this push
  ** before it calls into the script (the viewmodel muzzle-flash path updates
  ** self.Owner / self.Weapon first, Deploy does the same), so by the time a
  ** table-self callback reads self:GetOwner() the method is already there.
  ** Same precedent as basescripted's per-instance IsValid / NetworkVar seeds;
  ** the check costs one getfield per push and stops once seeded. */
  if ( pWeapon != NULL && lua_isrefvalid( L, pWeapon->m_nTableReference ) )
  {
    lua_getref( L, pWeapon->m_nTableReference );
    if ( lua_istable( L, -1 ) )
    {
      // weapons.Get materializes inherited methods in the instance table.
      // Do not run user metamethods during a native userdata push.
      lua_pushliteral( L, "GetOwner" );
      lua_rawget( L, -2 );
      const bool hasMethod = lua_isfunction( L, -1 );
      lua_pop( L, 1 );
      if ( !hasMethod )
      {
        lua_pushliteral( L, "GetOwner" );
        HL2SB_PushWeaponRaw( L, weaponHandle );
        lua_pushcclosure( L, HL2SB_WeaponTableGetOwner, 1 );
        lua_rawset( L, -3 );
      }
    }
    lua_pop( L, 1 );                              // the instance table
  }
}


LUALIB_API lua_CBaseCombatWeapon *luaL_checkweapon (lua_State *L, int narg) {
  lua_CBaseCombatWeapon *d = lua_toweapon(L, narg);
  if (d == NULL)  /* avoid extra test when d is not 0 */
    luaL_argerror(L, narg, "CBaseCombatWeapon expected, got NULL entity");
  return d;
}


static int CBaseCombatWeapon_AbortReload (lua_State *L) {
  luaL_checkweapon(L, 1)->AbortReload();
  return 0;
}

static int CBaseCombatWeapon_Activate (lua_State *L) {
  luaL_checkweapon(L, 1)->Activate();
  return 0;
}

static int CBaseCombatWeapon_ActivityListCount (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->ActivityListCount());
  return 1;
}

static int CBaseCombatWeapon_ActivityOverride (lua_State *L) {
  // HL2SB (2026-10-03): the out-flag was (bool *)luaL_checkboolean -- the 0/1
  // int CAST to a pointer, and ActivityOverride writes *pRequired whenever the
  // base act resolves, so a `true` argument wrote to address 0x1.  Take the
  // address of a real local and hand both answers back.
  CBaseCombatWeapon *pWeapon = luaL_checkweapon(L, 1);
  Activity baseAct = (Activity)luaL_checkint(L, 2);
  bool bRequired = luaL_optboolean(L, 3, false);
  lua_pushinteger(L, pWeapon->ActivityOverride(baseAct, &bRequired));
  lua_pushboolean(L, bRequired);
  return 2;
}

static int CBaseCombatWeapon_AddViewKick (lua_State *L) {
  luaL_checkweapon(L, 1)->AddViewKick();
  return 0;
}

static int CBaseCombatWeapon_AllowsAutoSwitchFrom (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->AllowsAutoSwitchFrom());
  return 1;
}

static int CBaseCombatWeapon_AllowsAutoSwitchTo (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->AllowsAutoSwitchTo());
  return 1;
}

static int CBaseCombatWeapon_CalcViewmodelBob (lua_State *L) {
  lua_pushnumber(L, luaL_checkweapon(L, 1)->CalcViewmodelBob());
  return 1;
}

static int CBaseCombatWeapon_CanBePickedUpByNPCs (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->CanBePickedUpByNPCs());
  return 1;
}

static int CBaseCombatWeapon_CanBeSelected (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->CanBeSelected());
  return 1;
}

static int CBaseCombatWeapon_CanDeploy (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->CanDeploy());
  return 1;
}

static int CBaseCombatWeapon_CanHolster (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->CanHolster());
  return 1;
}

static int CBaseCombatWeapon_CanLower (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->CanLower());
  return 1;
}

static int CBaseCombatWeapon_CheckReload (lua_State *L) {
  luaL_checkweapon(L, 1)->CheckReload();
  return 0;
}

static int CBaseCombatWeapon_Clip1 (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->Clip1());
  return 1;
}

static int CBaseCombatWeapon_Clip2 (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->Clip2());
  return 1;
}

// Match the original truncating conversion, including its result for
// unrepresentable numbers, without an out-of-range C++ cast.
static int OPGM_WeaponInteger( lua_State *L, int index )
{
  const double value = luaL_checknumber( L, index );
  return value > -2147483649.0 && value < 2147483648.0
    ? static_cast<int>( value ) : (-2147483647 - 1);
}

static int CBaseCombatWeapon_SetClip1 (lua_State *L) {
  CBaseCombatWeapon *weapon = luaL_checkweapon(L, 1);
  weapon->m_iClip1 = OPGM_WeaponInteger(L, 2);
  return 0;
}

static int CBaseCombatWeapon_SetClip2 (lua_State *L) {
  CBaseCombatWeapon *weapon = luaL_checkweapon(L, 1);
  weapon->m_iClip2 = OPGM_WeaponInteger(L, 2);
  return 0;
}

// HL2SB GMod SWEP compat: GMod's engine exposes these four on every SWEP.  GMod
// weapon scripts throttle their own attacks with them (weapon_fists calls
// self:GetNextPrimaryFire() from its PrimaryAttack and threw
// "attempt to call a nil value (method 'GetNextPrimaryFire')" 1121 times in one
// session), and the engine's own GMod weapon loop in ItemPostFrame reads the
// same fields, so they belong to the engine and not to a Lua shim.
static int CBaseCombatWeapon_GetNextPrimaryFire (lua_State *L) {
  lua_pushnumber(L, luaL_checkweapon(L, 1)->m_flNextPrimaryAttack);
  return 1;
}

static int CBaseCombatWeapon_SetNextPrimaryFire (lua_State *L) {
  luaL_checkweapon(L, 1)->m_flNextPrimaryAttack = luaL_checknumber(L, 2);
  return 0;
}

static int CBaseCombatWeapon_GetNextSecondaryFire (lua_State *L) {
  lua_pushnumber(L, luaL_checkweapon(L, 1)->m_flNextSecondaryAttack);
  return 1;
}

static int CBaseCombatWeapon_SetNextSecondaryFire (lua_State *L) {
  luaL_checkweapon(L, 1)->m_flNextSecondaryAttack = luaL_checknumber(L, 2);
  return 0;
}

static int CBaseCombatWeapon_DefaultDeploy (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->DefaultDeploy( (char*)luaL_checkstring(L, 2), (char*)luaL_checkstring(L, 3), luaL_checkint(L, 4), (char*)luaL_checkstring(L, 5) ));
  return 1;
}

static int CBaseCombatWeapon_DefaultReload (lua_State *L) {
  CBaseCombatWeapon *pWeapon = luaL_checkweapon(L, 1);
  // HL2SB GMod compat: GMod's SWEPs call DefaultReload( act ) with a single
  // activity and the engine fills in both clips; the Source signature is
  // DefaultReload( iClip1, iClip2, act ).  Accept both.
  if ( lua_gettop( L ) == 2 )
  {
    lua_pushboolean( L, pWeapon->DefaultReload( pWeapon->GetMaxClip1(), pWeapon->GetMaxClip2(), luaL_checkint( L, 2 ) ) );
    return 1;
  }
  lua_pushboolean(L, pWeapon->DefaultReload(luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4)));
  return 1;
}

static int CBaseCombatWeapon_DefaultTouch (lua_State *L) {
  luaL_checkweapon(L, 1)->DefaultTouch(luaL_checkentity(L, 2));
  return 0;
}

static int CBaseCombatWeapon_Deploy (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->Deploy());
  return 1;
}

static int CBaseCombatWeapon_DisplayAltFireHudHint (lua_State *L) {
  luaL_checkweapon(L, 1)->DisplayAltFireHudHint();
  return 0;
}

static int CBaseCombatWeapon_DisplayReloadHudHint (lua_State *L) {
  luaL_checkweapon(L, 1)->DisplayReloadHudHint();
  return 0;
}

static int CBaseCombatWeapon_Drop (lua_State *L) {
  luaL_checkweapon(L, 1)->Drop(luaL_checkvector(L, 2));
  return 0;
}

static int CBaseCombatWeapon_FinishReload (lua_State *L) {
  luaL_checkweapon(L, 1)->FinishReload();
  return 0;
}

static int CBaseCombatWeapon_GetActivity (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->GetActivity());
  return 1;
}

static int CBaseCombatWeapon_GetAnimPrefix (lua_State *L) {
  lua_pushstring(L, luaL_checkweapon(L, 1)->GetAnimPrefix());
  return 1;
}

static int CBaseCombatWeapon_GetBulletType (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->GetBulletType());
  return 1;
}

static int CBaseCombatWeapon_GetDamage (lua_State *L) {
  lua_pushnumber(L, luaL_checkweapon(L, 1)->GetDamage(luaL_checknumber(L, 2), luaL_checkint(L, 3)));
  return 1;
}

static int CBaseCombatWeapon_GetDeathNoticeName (lua_State *L) {
  lua_pushstring(L, luaL_checkweapon(L, 1)->GetDeathNoticeName());
  return 1;
}

static int CBaseCombatWeapon_GetDefaultAnimSpeed (lua_State *L) {
  lua_pushnumber(L, luaL_checkweapon(L, 1)->GetDefaultAnimSpeed());
  return 1;
}

static int CBaseCombatWeapon_GetDefaultClip1 (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->GetDefaultClip1());
  return 1;
}

static int CBaseCombatWeapon_GetDefaultClip2 (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->GetDefaultClip2());
  return 1;
}

static int CBaseCombatWeapon_GetDrawActivity (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->GetDrawActivity());
  return 1;
}

static int CBaseCombatWeapon_GetFireRate (lua_State *L) {
  lua_pushnumber(L, luaL_checkweapon(L, 1)->GetFireRate());
  return 1;
}

static int CBaseCombatWeapon_GetIdealActivity (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->GetIdealActivity());
  return 1;
}

static int CBaseCombatWeapon_GetIdealSequence (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->GetIdealSequence());
  return 1;
}

static int CBaseCombatWeapon_GetMaxAutoAimDeflection (lua_State *L) {
  lua_pushnumber(L, luaL_checkweapon(L, 1)->GetMaxAutoAimDeflection());
  return 1;
}

static int CBaseCombatWeapon_GetMaxBurst (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->GetMaxBurst());
  return 1;
}

static int CBaseCombatWeapon_GetMaxClip1 (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->GetMaxClip1());
  return 1;
}

static int CBaseCombatWeapon_GetMaxClip2 (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->GetMaxClip2());
  return 1;
}

static int CBaseCombatWeapon_GetMaxRestTime (lua_State *L) {
  lua_pushnumber(L, luaL_checkweapon(L, 1)->GetMaxRestTime());
  return 1;
}

static int CBaseCombatWeapon_GetMinBurst (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->GetMinBurst());
  return 1;
}

static int CBaseCombatWeapon_GetMinRestTime (lua_State *L) {
  lua_pushnumber(L, luaL_checkweapon(L, 1)->GetMinRestTime());
  return 1;
}

// Entity ownership can be assigned before the weapon is equipped.
static int CBaseCombatWeapon_GetOwner (lua_State *L) {
  CBaseEntity::PushLuaInstanceSafe(L, luaL_checkweapon(L, 1)->GetOwnerEntity());
  return 1;
}

static int CBaseCombatWeapon_GetPosition (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->GetPosition());
  return 1;
}

static int CBaseCombatWeapon_GetPrimaryAmmoCount (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->GetPrimaryAmmoCount());
  return 1;
}

static int CBaseCombatWeapon_GetPrimaryAmmoType (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->GetPrimaryAmmoType());
  return 1;
}

static int CBaseCombatWeapon_GetPrimaryAttackActivity (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->GetPrimaryAttackActivity());
  return 1;
}

static int CBaseCombatWeapon_SetHoldType (lua_State *L) {
  CBaseCombatWeapon *weapon = luaL_checkweapon(L, 1);
  const char *name = luaL_checkstring(L, 2);
  if (weapon->IsScripted()) {
    CHL2MPScriptedWeapon *scripted = static_cast<CHL2MPScriptedWeapon *>(weapon);
    scripted->SetNativeHoldType(name);
    scripted->UpdateHoldType();
  }
  return 0;
}

static int CBaseCombatWeapon_GetHoldType (lua_State *L) {
  CBaseCombatWeapon *pWeapon = luaL_checkweapon(L, 1);
  if ( pWeapon->IsScripted() ) {
    lua_pushstring(L, static_cast<CHL2MPScriptedWeapon *>(pWeapon)->GetNativeHoldType());
    return 1;
  }
  const Activity activity = pWeapon->ActivityOverride( ACT_MP_STAND_IDLE, NULL );
  const char *name = ActivityList_NameForIndex( activity );
  const char *prefix = "ACT_HL2MP_IDLE_";
  if ( name != NULL && !Q_strnicmp( name, prefix, Q_strlen( prefix ) ) ) {
    char holdType[64];
    Q_strncpy( holdType, name + Q_strlen( prefix ), sizeof( holdType ) );
    Q_strlower( holdType );
    lua_pushstring( L, !Q_strcmp( holdType, "smg1" ) ? "smg" : holdType );
  } else {
    lua_pushliteral( L, "normal" );
  }
  return 1;
}

static int CBaseCombatWeapon_GetPrintName (lua_State *L) {
  lua_pushstring(L, luaL_checkweapon(L, 1)->GetPrintName());
  return 1;
}

static int CBaseCombatWeapon_GetRandomBurst (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->GetRandomBurst());
  return 1;
}

static int CBaseCombatWeapon_GetRumbleEffect (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->GetRumbleEffect());
  return 1;
}

static int CBaseCombatWeapon_GetSecondaryAmmoCount (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->GetSecondaryAmmoCount());
  return 1;
}

static int CBaseCombatWeapon_GetSecondaryAmmoType (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->GetSecondaryAmmoType());
  return 1;
}

static int CBaseCombatWeapon_GetSecondaryAttackActivity (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->GetSecondaryAttackActivity());
  return 1;
}

static int CBaseCombatWeapon_GetShootSound (lua_State *L) {
  lua_pushstring(L, luaL_checkweapon(L, 1)->GetShootSound(luaL_checkint(L, 2)));
  return 1;
}

static int CBaseCombatWeapon_GetSlot (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->GetSlot());
  return 1;
}

// HL2SB GMod compat (2026-09-23): Weapon:GetSlotPos() -- GMod has it, the
// scripted weapon already carries the SWEP.SlotPos value (read in
// InitScriptedWeapon) and exposes it through the GetPosition() virtual.
static int CBaseCombatWeapon_GetSlotPos (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->GetPosition());
  return 1;
}

// HL2SB GMod compat (2026-09-23): Weapon:GetWeaponViewModel() /
// Weapon:GetWeaponWorldModel() -- the model path strings from the weapon's
// SCRIPTED WEAPON / properties, exactly what GMod returns.
static int CBaseCombatWeapon_GetWeaponViewModel (lua_State *L) {
  const char *psz = luaL_checkweapon(L, 1)->GetViewModel( 0 );
  lua_pushstring(L, psz ? psz : "");
  return 1;
}

static int CBaseCombatWeapon_GetWeaponWorldModel (lua_State *L) {
  const char *psz = luaL_checkweapon(L, 1)->GetWorldModel();
  lua_pushstring(L, psz ? psz : "");
  return 1;
}

static int CBaseCombatWeapon_GetSubType (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->GetSubType());
  return 1;
}

static int CBaseCombatWeapon_GetViewModelSequenceDuration (lua_State *L) {
  lua_pushnumber(L, luaL_checkweapon(L, 1)->GetViewModelSequenceDuration());
  return 1;
}

static int CBaseCombatWeapon_GetWeaponIdleTime (lua_State *L) {
  lua_pushnumber(L, luaL_checkweapon(L, 1)->GetWeaponIdleTime());
  return 1;
}

extern ConVar sv_defaultdeployspeed;

float OPGM_EffectiveWeaponDeploySpeed( const CBaseCombatWeapon *weapon )
{
  float speed = sv_defaultdeployspeed.GetFloat();
  lua_State *state = ::L;
  if ( state && weapon->IsScripted() && lua_isrefvalid( state, weapon->m_nTableReference ) )
  {
    lua_getref( state, weapon->m_nTableReference );
    if ( lua_istable( state, -1 ) )
    {
      lua_pushliteral( state, "m_WeaponDeploySpeed" );
      lua_rawget( state, -2 );
      if ( lua_isnumber( state, -1 ) )
        speed = (float)lua_tonumber( state, -1 );
      lua_pop( state, 1 );
    }
    lua_pop( state, 1 );
  }

  return speed > 0.1f ? speed : 0.1f;
}

static int CBaseCombatWeapon_GetDeploySpeed (lua_State *L) {
  lua_pushnumber(L, OPGM_EffectiveWeaponDeploySpeed(luaL_checkweapon(L, 1)));
  return 1;
}

static int CBaseCombatWeapon_SetDeploySpeed (lua_State *L) {
  CBaseCombatWeapon *weapon = luaL_checkweapon(L, 1);
  const float speed = luaL_checknumber(L, 2);
  if ( weapon->IsScripted() && lua_isrefvalid( L, weapon->m_nTableReference ) )
  {
    lua_getref( L, weapon->m_nTableReference );
    if ( lua_istable( L, -1 ) )
    {
      lua_pushliteral( L, "m_WeaponDeploySpeed" );
      lua_pushnumber( L, speed );
      lua_rawset( L, -3 );
    }
    lua_pop( L, 1 );
  }
  return 0;
}

#ifdef CLIENT_DLL
// HL2SB GMod compat (2026-10-03): WEAPON:IsCarriedByLocalPlayer -- the
// C_BaseCombatWeapon member already exists; GMod binds it client-only.
static int CBaseCombatWeapon_IsCarriedByLocalPlayer (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->IsCarriedByLocalPlayer());
  return 1;
}
#endif

static int CBaseCombatWeapon_GetWeight (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->GetWeight());
  return 1;
}

static int CBaseCombatWeapon_GetWorldModel (lua_State *L) {
  lua_pushstring(L, luaL_checkweapon(L, 1)->GetWorldModel());
  return 1;
}

extern const char *pWeaponSoundCategories[ NUM_SHOOT_SOUND_TYPES ];

static int CBaseCombatWeapon_GetWpnData (lua_State *L) {
  const FileWeaponInfo_t &weaponInfo = luaL_checkweapon(L, 1)->GetWpnData();
  lua_newtable(L);
  lua_pushstring(L, "aShootSounds");
  lua_newtable(L);
  for ( int i = EMPTY; i < NUM_SHOOT_SOUND_TYPES; i++ )
  {
	lua_pushstring( L, pWeaponSoundCategories[i] );
	const char *soundname = weaponInfo.aShootSounds[i];
	if ( soundname && soundname[0] )
	{
		lua_pushstring( L, soundname );
		lua_settable( L, -3 );
	}
	else
	{
		lua_pop( L, 1 );
	}
  }
  lua_settable(L, -3);
  lua_pushstring(L, "bAutoSwitchFrom");
  lua_pushboolean(L, weaponInfo.bAutoSwitchFrom);
  lua_settable(L, -3);
  lua_pushstring(L, "bAutoSwitchTo");
  lua_pushboolean(L, weaponInfo.bAutoSwitchTo);
  lua_settable(L, -3);
  lua_pushstring(L, "bLoadedHudElements");
  lua_pushboolean(L, weaponInfo.bLoadedHudElements);
  lua_settable(L, -3);
  lua_pushstring(L, "bParsedScript");
  lua_pushboolean(L, weaponInfo.bParsedScript);
  lua_settable(L, -3);
  lua_pushstring(L, "bShowUsageHint");
  lua_pushboolean(L, weaponInfo.bShowUsageHint);
  lua_settable(L, -3);
  lua_pushstring(L, "iAmmo2Type");
  lua_pushinteger(L, weaponInfo.iAmmo2Type);
  lua_settable(L, -3);
  lua_pushstring(L, "iAmmoType");
  lua_pushinteger(L, weaponInfo.iAmmoType);
  lua_settable(L, -3);
  lua_pushstring(L, "iDefaultClip1");
  lua_pushinteger(L, weaponInfo.iDefaultClip1);
  lua_settable(L, -3);
  lua_pushstring(L, "iDefaultClip2");
  lua_pushinteger(L, weaponInfo.iDefaultClip2);
  lua_settable(L, -3);
  lua_pushstring(L, "iFlags");
  lua_pushinteger(L, weaponInfo.iFlags);
  lua_settable(L, -3);
  lua_pushstring(L, "iMaxClip1");
  lua_pushinteger(L, weaponInfo.iMaxClip1);
  lua_settable(L, -3);
  lua_pushstring(L, "iMaxClip2");
  lua_pushinteger(L, weaponInfo.iMaxClip2);
  lua_settable(L, -3);
  lua_pushstring(L, "iPosition");
  lua_pushinteger(L, weaponInfo.iPosition);
  lua_settable(L, -3);
  lua_pushstring(L, "iRumbleEffect");
  lua_pushinteger(L, weaponInfo.iRumbleEffect);
  lua_settable(L, -3);
  lua_pushstring(L, "iSlot");
  lua_pushinteger(L, weaponInfo.iSlot);
  lua_settable(L, -3);
  lua_pushstring(L, "iSpriteCount");
  lua_pushinteger(L, weaponInfo.iSpriteCount);
  lua_settable(L, -3);
  lua_pushstring(L, "iWeight");
  lua_pushinteger(L, weaponInfo.iWeight);
  lua_settable(L, -3);
  lua_pushstring(L, "m_bAllowFlipping");
  lua_pushboolean(L, weaponInfo.m_bAllowFlipping);
  lua_settable(L, -3);
  lua_pushstring(L, "m_bBuiltRightHanded");
  lua_pushboolean(L, weaponInfo.m_bBuiltRightHanded);
  lua_settable(L, -3);
  lua_pushstring(L, "m_bMeleeWeapon");
  lua_pushboolean(L, weaponInfo.m_bMeleeWeapon);
  lua_settable(L, -3);
  lua_pushstring(L, "szAmmo1");
  lua_pushstring(L, weaponInfo.szAmmo1);
  lua_settable(L, -3);
  lua_pushstring(L, "szAmmo2");
  lua_pushstring(L, weaponInfo.szAmmo2);
  lua_settable(L, -3);
  lua_pushstring(L, "szAnimationPrefix");
  lua_pushstring(L, weaponInfo.szAnimationPrefix);
  lua_settable(L, -3);
  lua_pushstring(L, "szClassName");
  lua_pushstring(L, weaponInfo.szClassName);
  lua_settable(L, -3);
  lua_pushstring(L, "szPrintName");
  lua_pushstring(L, weaponInfo.szPrintName);
  lua_settable(L, -3);
  lua_pushstring(L, "szViewModel");
  lua_pushstring(L, weaponInfo.szViewModel);
  lua_settable(L, -3);
  lua_pushstring(L, "szWorldModel");
  lua_pushstring(L, weaponInfo.szWorldModel);
  lua_settable(L, -3);
  lua_pushstring(L, "iViewModelFOV");
  lua_pushinteger(L, weaponInfo.iViewModelFOV);
  lua_settable(L, -3);
  return 1;
}

static int CBaseCombatWeapon_GiveDefaultAmmo (lua_State *L) {
  luaL_checkweapon(L, 1)->GiveDefaultAmmo();
  return 0;
}

static int CBaseCombatWeapon_HandleFireOnEmpty (lua_State *L) {
  luaL_checkweapon(L, 1)->HandleFireOnEmpty();
  return 0;
}

static int CBaseCombatWeapon_HasAmmo (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->HasAmmo());
  return 1;
}

static int CBaseCombatWeapon_HasAnyAmmo (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->HasAnyAmmo());
  return 1;
}

static int CBaseCombatWeapon_HasPrimaryAmmo (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->HasPrimaryAmmo());
  return 1;
}

static int CBaseCombatWeapon_HasSecondaryAmmo (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->HasSecondaryAmmo());
  return 1;
}

static int CBaseCombatWeapon_HasWeaponIdleTimeElapsed (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->HasWeaponIdleTimeElapsed());
  return 1;
}

static int CBaseCombatWeapon_HideThink (lua_State *L) {
  luaL_checkweapon(L, 1)->HideThink();
  return 0;
}

static int CBaseCombatWeapon_IsAllowedToSwitch (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->IsAllowedToSwitch());
  return 1;
}

static int CBaseCombatWeapon_IsLocked (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->IsLocked(luaL_checkentity(L, 2)));
  return 1;
}

static int CBaseCombatWeapon_IsPredicted (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->IsPredicted());
  return 1;
}

bool OPGM_WeaponHasScriptName( CBaseCombatWeapon *weapon )
{
  // The engine's IsScripted() is a type check. Lua inspects the current name.
  CHL2MPScriptedWeapon *scripted = dynamic_cast<CHL2MPScriptedWeapon *>( weapon );
  return scripted ? scripted->OPGM_HasScriptName() : weapon->IsScripted();
}

static int CBaseCombatWeapon_IsScripted (lua_State *L) {
  lua_pushboolean(L, OPGM_WeaponHasScriptName( luaL_checkweapon(L, 1) ));
  return 1;
}

static int CBaseCombatWeapon_IsViewModelSequenceFinished (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->IsViewModelSequenceFinished());
  return 1;
}

// Weapon's class predicate is also callable directly from its metatable.
static int CBaseCombatWeapon_IsWeapon (lua_State *L) {
  lua_pushboolean(L, true);
  return 1;
}

static int CBaseCombatWeapon_IsWeaponVisible (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->IsWeaponVisible());
  return 1;
}

static int CBaseCombatWeapon_IsWeaponZoomed (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->IsWeaponZoomed());
  return 1;
}

static int CBaseCombatWeapon_ItemBusyFrame (lua_State *L) {
  luaL_checkweapon(L, 1)->ItemBusyFrame();
  return 0;
}

static int CBaseCombatWeapon_ItemHolsterFrame (lua_State *L) {
  luaL_checkweapon(L, 1)->ItemHolsterFrame();
  return 0;
}

static int CBaseCombatWeapon_ItemPostFrame (lua_State *L) {
  luaL_checkweapon(L, 1)->ItemPostFrame();
  return 0;
}

static int CBaseCombatWeapon_ItemPreFrame (lua_State *L) {
  luaL_checkweapon(L, 1)->ItemPreFrame();
  return 0;
}

static int CBaseCombatWeapon_Lock (lua_State *L) {
  luaL_checkweapon(L, 1)->Lock(luaL_checknumber(L, 2), luaL_checkentity(L, 3));
  return 0;
}

static int CBaseCombatWeapon_Lower (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->Lower());
  return 1;
}

static int CBaseCombatWeapon_MaintainIdealActivity (lua_State *L) {
  luaL_checkweapon(L, 1)->MaintainIdealActivity();
  return 0;
}

static int CBaseCombatWeapon_OnActiveStateChanged (lua_State *L) {
  luaL_checkweapon(L, 1)->OnActiveStateChanged(luaL_checkint(L, 2));
  return 0;
}

static int CBaseCombatWeapon_OnRestore (lua_State *L) {
  luaL_checkweapon(L, 1)->OnRestore();
  return 0;
}

static int CBaseCombatWeapon_Precache (lua_State *L) {
  luaL_checkweapon(L, 1)->Precache();
  return 0;
}


static int CBaseCombatWeapon_Ready (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->Ready());
  return 1;
}

static int CBaseCombatWeapon_Reload (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->Reload());
  return 1;
}

static int CBaseCombatWeapon_ReloadOrSwitchWeapons (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->ReloadOrSwitchWeapons());
  return 1;
}

static int CBaseCombatWeapon_RescindAltFireHudHint (lua_State *L) {
  luaL_checkweapon(L, 1)->RescindAltFireHudHint();
  return 0;
}

static int CBaseCombatWeapon_RescindReloadHudHint (lua_State *L) {
  luaL_checkweapon(L, 1)->RescindReloadHudHint();
  return 0;
}


static int CBaseCombatWeapon_SendViewModelAnim (lua_State *L) {
  luaL_checkweapon(L, 1)->SendViewModelAnim(luaL_checkint(L, 2));
  return 0;
}

static int CBaseCombatWeapon_SendWeaponAnim (lua_State *L) {
  CBaseCombatWeapon *weapon = luaL_checkweapon(L, 1);
  const int activity = OPGM_WeaponInteger(L, 2);
  if ( activity < 0 )
    return luaL_argerror( L, 2, "invalid activity" );
  weapon->SendWeaponAnim( activity );
  return 0;
}

static int CBaseCombatWeapon_SetActivity (lua_State *L) {
  luaL_checkweapon(L, 1)->SetActivity((Activity)luaL_checkint(L, 2));
  return 0;
}

static int CBaseCombatWeapon_SetIdealActivity (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->SetIdealActivity((Activity)luaL_checkint(L, 2)));
  return 1;
}

static int CBaseCombatWeapon_SetPickupTouch (lua_State *L) {
  luaL_checkweapon(L, 1)->SetPickupTouch();
  return 0;
}

static int CBaseCombatWeapon_SetPrimaryAmmoCount (lua_State *L) {
  luaL_checkweapon(L, 1)->SetPrimaryAmmoCount(luaL_checkint(L, 2));
  return 0;
}

static int CBaseCombatWeapon_SetSecondaryAmmoCount (lua_State *L) {
  luaL_checkweapon(L, 1)->SetSecondaryAmmoCount(luaL_checkint(L, 2));
  return 0;
}

static int CBaseCombatWeapon_SetSubType (lua_State *L) {
  luaL_checkweapon(L, 1)->SetSubType(luaL_checkint(L, 2));
  return 0;
}

static int CBaseCombatWeapon_SetViewModelIndex (lua_State *L) {
  luaL_checkweapon(L, 1)->SetViewModelIndex(luaL_optint(L, 2, 0));
  return 0;
}

static int CBaseCombatWeapon_SetWeaponIdleTime (lua_State *L) {
  luaL_checkweapon(L, 1)->SetWeaponIdleTime(luaL_checknumber(L, 2));
  return 0;
}

static int CBaseCombatWeapon_SetWeaponVisible (lua_State *L) {
  luaL_checkweapon(L, 1)->SetWeaponVisible(luaL_checkboolean(L, 2));
  return 0;
}

static int CBaseCombatWeapon_ShouldDisplayAltFireHUDHint (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->ShouldDisplayAltFireHUDHint());
  return 1;
}

static int CBaseCombatWeapon_ShouldDisplayReloadHUDHint (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->ShouldDisplayReloadHUDHint());
  return 1;
}

static int CBaseCombatWeapon_ShouldShowControlPanels (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->ShouldShowControlPanels());
  return 1;
}

static int CBaseCombatWeapon_Spawn (lua_State *L) {
  luaL_checkweapon(L, 1)->Spawn();
  return 0;
}

static int CBaseCombatWeapon_StartSprinting (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->StartSprinting());
  return 1;
}

static int CBaseCombatWeapon_StopSprinting (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->StopSprinting());
  return 1;
}

static int CBaseCombatWeapon_StopWeaponSound (lua_State *L) {
  luaL_checkweapon(L, 1)->StopWeaponSound((WeaponSound_t)luaL_checkint(L, 2));
  return 0;
}

static int CBaseCombatWeapon_UsesClipsForAmmo1 (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->UsesClipsForAmmo1());
  return 1;
}

static int CBaseCombatWeapon_UsesClipsForAmmo2 (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->UsesClipsForAmmo2());
  return 1;
}

static int CBaseCombatWeapon_UsesPrimaryAmmo (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->UsesPrimaryAmmo());
  return 1;
}

static int CBaseCombatWeapon_UsesSecondaryAmmo (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->UsesSecondaryAmmo());
  return 1;
}

static int CBaseCombatWeapon_VisibleInWeaponSelection (lua_State *L) {
  lua_pushboolean(L, luaL_checkweapon(L, 1)->VisibleInWeaponSelection());
  return 1;
}

static int CBaseCombatWeapon_WeaponAutoAimScale (lua_State *L) {
  lua_pushnumber(L, luaL_checkweapon(L, 1)->WeaponAutoAimScale());
  return 1;
}

static int CBaseCombatWeapon_WeaponState (lua_State *L) {
  lua_pushinteger(L, luaL_checkweapon(L, 1)->WeaponState());
  return 1;
}

static int CBaseCombatWeapon___index (lua_State *L) {
  CBaseCombatWeapon *pWeapon = lua_toweapon(L, 1);
  if (pWeapon == NULL) {
    /* HL2SB (2026-09-28): NULL-safe READ, same as every other entity-class
    ** __index (HL2SB_PushNullEntityIndex, lbaseentity_shared.cpp).  This was
    ** the last __index still raising: an alive-but-unarmed player (the
    ** normal state on custom RP maps until their loadout runs) made every
    ** per-tick `IsValid(p:GetActiveWeapon())` hook -- e.g. combustible
    ** lemon's Tick_CombustibleLemonSwep_DropOnDeath -- flood the console
    ** with "attempt to index a NULL entity" at util.lua:318, 7000+ lines in
    ** a single session.  Writes to NULL are silently discarded in
    ** __newindex, matching CBaseEntity___newindex.
    */
    HL2SB_PushNullEntityIndex( L, lua_tostring( L, 2 ) );
    return 1;
  }
  if (lua_type(L, 2) != LUA_TSTRING) {
    if (lua_isrefvalid(L, pWeapon->m_nTableReference)) {
      lua_getref(L, pWeapon->m_nTableReference);
      if (lua_istable(L, -1)) {
        lua_pushvalue(L, 2);
        lua_gettable(L, -2);
        return 1;
      }
      lua_pop(L, 1);
    }
    lua_pushnil(L);
    return 1;
  }
  const char *field = lua_tostring(L, 2);
  /* GMod SWEP compat: stock scripts use self.Owner instead of GetOwner(). */
  if (Q_strcmp(field, "Owner") == 0) {
    /* HL2SB (2026-10-03): reads and writes must agree.  __newindex stores a
    ** script-supplied self.Owner into the per-instance table; answering the
    ** C++ owner first means that value can never be read back -- the same
    ** asymmetry fixed on the entity __index on 2026-09-29 ("instance fields
    ** beat C branches").  Script value wins, C++ owner is the fallback. */
    if (lua_isrefvalid(L, pWeapon->m_nTableReference)) {
      lua_getref(L, pWeapon->m_nTableReference);
      lua_getfield(L, -1, field);
      if (!lua_isnil(L, -1)) {
        lua_remove(L, -2);
        return 1;
      }
      lua_pop(L, 2);
    }
    return CBaseCombatWeapon_GetOwner(L);
  }
  if (Q_strcmp(field, "m_bAltFiresUnderwater") == 0)
    lua_pushboolean(L, pWeapon->m_bAltFiresUnderwater);
  else if (Q_strcmp(field, "m_bFireOnEmpty") == 0)
    lua_pushboolean(L, pWeapon->m_bFireOnEmpty);
  else if (Q_strcmp(field, "m_bFiresUnderwater") == 0)
    lua_pushboolean(L, pWeapon->m_bFiresUnderwater);
  else if (Q_strcmp(field, "m_bInReload") == 0)
    lua_pushboolean(L, pWeapon->m_bInReload);
  else if (Q_strcmp(field, "m_bReloadsSingly") == 0)
    lua_pushboolean(L, pWeapon->m_bReloadsSingly);
  else if (Q_strcmp(field, "m_fFireDuration") == 0)
    lua_pushnumber(L, pWeapon->m_fFireDuration);
  else if (Q_strcmp(field, "m_flNextEmptySoundTime") == 0)
    lua_pushnumber(L, pWeapon->m_flNextEmptySoundTime);
  else if (Q_strcmp(field, "m_flNextPrimaryAttack") == 0)
    lua_pushnumber(L, pWeapon->m_flNextPrimaryAttack);
  else if (Q_strcmp(field, "m_flNextSecondaryAttack") == 0)
    lua_pushnumber(L, pWeapon->m_flNextSecondaryAttack);
  else if (Q_strcmp(field, "m_flTimeWeaponIdle") == 0)
    lua_pushnumber(L, pWeapon->m_flTimeWeaponIdle);
  else if (Q_strcmp(field, "m_flUnlockTime") == 0)
    lua_pushnumber(L, pWeapon->m_flUnlockTime);
  else if (Q_strcmp(field, "m_fMaxRange1") == 0)
    lua_pushnumber(L, pWeapon->m_fMaxRange1);
  else if (Q_strcmp(field, "m_fMaxRange2") == 0)
    lua_pushnumber(L, pWeapon->m_fMaxRange2);
  else if (Q_strcmp(field, "m_fMinRange1") == 0)
    lua_pushnumber(L, pWeapon->m_fMinRange1);
  else if (Q_strcmp(field, "m_fMinRange2") == 0)
    lua_pushnumber(L, pWeapon->m_fMinRange2);
  else if (Q_strcmp(field, "m_iClip1") == 0)
    lua_pushinteger(L, pWeapon->m_iClip1);
  else if (Q_strcmp(field, "m_iClip2") == 0)
    lua_pushinteger(L, pWeapon->m_iClip2);
  else if (Q_strcmp(field, "m_iPrimaryAmmoType") == 0)
    lua_pushinteger(L, pWeapon->m_iPrimaryAmmoType);
  else if (Q_strcmp(field, "m_iSecondaryAmmoType") == 0)
    lua_pushinteger(L, pWeapon->m_iSecondaryAmmoType);
  else if (Q_strcmp(field, "m_iState") == 0)
    lua_pushinteger(L, pWeapon->m_iState);
  else if (Q_strcmp(field, "m_iSubType") == 0)
    lua_pushinteger(L, pWeapon->m_iSubType);
  else if (Q_strcmp(field, "m_iViewModelIndex") == 0)
    lua_pushinteger(L, pWeapon->m_iViewModelIndex);
  else if (Q_strcmp(field, "m_iWorldModelIndex") == 0)
    lua_pushinteger(L, pWeapon->m_iWorldModelIndex);
  else if (Q_strcmp(field, "m_nViewModelIndex") == 0)
    lua_pushinteger(L, pWeapon->m_nViewModelIndex);
  else if (Q_strcmp(field, "Weapon") == 0) {
    /* HL2SB GMod compat: self.Weapon is the weapon entity
    ** (weapon_redeemer/shared.lua:126 self.Weapon:Clip1()).  Answer with the
    ** weapon's own userdata, like GMod's engine field does -- the SWEP table
    ** is a per-instance copy with no route back here. */
    lua_pushvalue(L, 1);
  }
  else if (lua_isrefvalid(L, pWeapon->m_nTableReference)) {
    lua_getref(L, pWeapon->m_nTableReference);
    lua_getfield(L, -1, field);
    if (lua_isnil(L, -1)) {
      lua_pop(L, 2);
      lua_getmetatable(L, 1);
      lua_getfield(L, -1, field);
      if (lua_isnil(L, -1)) {
        lua_pop(L, 2);
        luaL_getmetatable(L, "CBaseAnimating");
        lua_getfield(L, -1, field);
        if (lua_isnil(L, -1)) {
          lua_pop(L, 2);
          luaL_getmetatable(L, "CBaseEntity");
          lua_getfield(L, -1, field);
        }
      }
    }
  }
  else {
    lua_getmetatable(L, 1);
    lua_getfield(L, -1, field);
    if (lua_isnil(L, -1)) {
      lua_pop(L, 2);
      luaL_getmetatable(L, "CBaseAnimating");
      lua_getfield(L, -1, field);
      if (lua_isnil(L, -1)) {
        lua_pop(L, 2);
        luaL_getmetatable(L, "CBaseEntity");
        lua_getfield(L, -1, field);
      }
    }
  }
  return 1;
}

static int CBaseCombatWeapon___newindex (lua_State *L) {
  CBaseCombatWeapon *pWeapon = lua_toweapon(L, 1);
  if (pWeapon == NULL) {
    /* HL2SB (2026-10-12): silently discard the write, same as
    ** CBaseEntity___newindex (2026-10-03).  The reference gives the weapon
    ** class no __newindex of its own -- field writes inherit the entity one,
    ** whose NULL path falls through every guard and returns without raising,
    ** so `GetActiveWeapon().UseReleased = true` on an unarmed player is a
    ** no-op there.  This branch used to raise "attempt to index a NULL
    ** entity" and spammed the portalgun Think hook once per unarmed player
    ** per tick.  (The PLAYER class is different on purpose: its reference
    ** __newindex errors on NULL, so CHL2MP_Player___newindex keeps raising.)
    */
    return 0;
  }
  // Native fields use string names. Lua instance keys keep their original type.
  if (lua_type(L, 2) != LUA_TSTRING) {
    HL2SB_PushEntityInstanceTable( L, pWeapon );
    lua_pushvalue(L, 2);
    lua_pushvalue(L, 3);
    lua_settable(L, -3);
    lua_pop(L, 1);
    return 0;
  }
  const char *field = lua_tostring(L, 2);
#ifdef CLIENT_DLL
  pWeapon->UpdateScriptedRenderTransform( L, field, 3 );
#endif
  if (Q_strcmp(field, "m_bAltFiresUnderwater") == 0)
    pWeapon->m_bAltFiresUnderwater = luaL_checkboolean(L, 3);
  else if (Q_strcmp(field, "m_bFireOnEmpty") == 0)
    pWeapon->m_bFireOnEmpty = luaL_checkboolean(L, 3);
  else if (Q_strcmp(field, "m_bFiresUnderwater") == 0)
    pWeapon->m_bFiresUnderwater = luaL_checkboolean(L, 3);
  else if (Q_strcmp(field, "m_bInReload") == 0)
    pWeapon->m_bInReload = luaL_checkboolean(L, 3);
  else if (Q_strcmp(field, "m_bReloadsSingly") == 0)
    pWeapon->m_bReloadsSingly = luaL_checkboolean(L, 3);
  else if (Q_strcmp(field, "m_fFireDuration") == 0)
    pWeapon->m_fFireDuration = luaL_checknumber(L, 3);
  else if (Q_strcmp(field, "m_flNextEmptySoundTime") == 0)
    pWeapon->m_flNextEmptySoundTime = luaL_checknumber(L, 3);
  else if (Q_strcmp(field, "m_flNextPrimaryAttack") == 0)
    pWeapon->m_flNextPrimaryAttack.GetForModify() = luaL_checknumber(L, 3);
  else if (Q_strcmp(field, "m_flNextSecondaryAttack") == 0)
    pWeapon->m_flNextSecondaryAttack.GetForModify() = luaL_checknumber(L, 3);
  else if (Q_strcmp(field, "m_flTimeWeaponIdle") == 0)
    pWeapon->m_flTimeWeaponIdle.GetForModify() = luaL_checknumber(L, 3);
  else if (Q_strcmp(field, "m_flUnlockTime") == 0)
    pWeapon->m_flUnlockTime = luaL_checknumber(L, 3);
  else if (Q_strcmp(field, "m_fMaxRange1") == 0)
    pWeapon->m_fMaxRange1 = luaL_checknumber(L, 3);
  else if (Q_strcmp(field, "m_fMaxRange2") == 0)
    pWeapon->m_fMaxRange2 = luaL_checknumber(L, 3);
  else if (Q_strcmp(field, "m_fMinRange1") == 0)
    pWeapon->m_fMinRange1 = luaL_checknumber(L, 3);
  else if (Q_strcmp(field, "m_fMinRange2") == 0)
    pWeapon->m_fMinRange2 = luaL_checknumber(L, 3);
  else if (Q_strcmp(field, "m_iClip1") == 0)
    pWeapon->m_iClip1.GetForModify() = luaL_checkint(L, 3);
  else if (Q_strcmp(field, "m_iClip2") == 0)
    pWeapon->m_iClip2.GetForModify() = luaL_checkint(L, 3);
  else if (Q_strcmp(field, "m_iPrimaryAmmoType") == 0)
    pWeapon->m_iPrimaryAmmoType.GetForModify() = luaL_checkint(L, 3);
  else if (Q_strcmp(field, "m_iSecondaryAmmoType") == 0)
    pWeapon->m_iSecondaryAmmoType.GetForModify() = luaL_checkint(L, 3);
  else if (Q_strcmp(field, "m_iState") == 0)
    pWeapon->m_iState.GetForModify() = luaL_checkint(L, 3);
  else if (Q_strcmp(field, "m_iSubType") == 0)
    pWeapon->m_iSubType = luaL_checkint(L, 3);
  else if (Q_strcmp(field, "m_iViewModelIndex") == 0)
    pWeapon->m_iViewModelIndex.GetForModify() = luaL_checkint(L, 3);
  else if (Q_strcmp(field, "m_iWorldModelIndex") == 0)
    pWeapon->m_iWorldModelIndex.GetForModify() = luaL_checkint(L, 3);
  else if (Q_strcmp(field, "m_nViewModelIndex") == 0)
    pWeapon->m_nViewModelIndex.GetForModify() = luaL_checkint(L, 3);
  else {
    HL2SB_PushEntityInstanceTable( L, pWeapon );
    lua_pushvalue(L, 3);
    lua_setfield(L, -2, field);
	lua_pop(L, 1);
  }
  return 0;
}

static int CBaseCombatWeapon___eq (lua_State *L) {
  lua_pushboolean(L, lua_toweapon(L, 1) == lua_toweapon(L, 2));
  return 1;
}

static int CBaseCombatWeapon___tostring (lua_State *L) {
  CBaseCombatWeapon *pWeapon = lua_toweapon(L, 1);
  if (pWeapon == NULL)
    lua_pushstring(L, "Weapon [NULL]");
  else
    lua_pushfstring(L, "Weapon [%d][%s]", pWeapon->entindex(), pWeapon->GetClassname());
  return 1;
}


static int CBaseCombatWeapon_LastShootTime(lua_State *L) {
  lua_pushnumber(L,luaL_checkweapon(L,1)->m_flLastShootTime);
  return 1;
}

static int CBaseCombatWeapon_SetLastShootTime(lua_State *L) {
  CBaseCombatWeapon *weapon = luaL_checkweapon(L,1);
  weapon->m_flLastShootTime = lua_type(L,2) == LUA_TNUMBER ? lua_tonumber(L,2) : gpGlobals->curtime;
  return 0;
}

static int CBaseCombatWeapon_CallOnClient(lua_State *L) {
#ifndef CLIENT_DLL
  CBaseCombatWeapon *weapon = luaL_checkweapon(L,1);
  CBasePlayer *owner = ToBasePlayer(weapon->GetOwner());
  if (!owner) {
    DevMsg("ERROR! CallOnClient called on weapon without an owner!\n");
    return 0;
  }
  const char *method = luaL_checkstring(L,2);
  const char *data = lua_tostring(L,3);
  if (!data) data = "";
  // The local wire format uses a 32-bit handle and two NUL-terminated strings.
  const size_t overhead = sizeof(uint32) + 2;
  if ( Q_strlen(method) + Q_strlen(data) > MAX_USER_MSG_DATA - overhead ) {
    DevMsg("CallOnClient arguments exceed the usermessage limit\n");
    return 0;
  }
  CSingleUserRecipientFilter filter(owner);
  filter.MakeReliable();
  UserMessageBegin(filter,"SWEPCmd");
    WRITE_EHANDLE(weapon);
    WRITE_STRING(method);
    WRITE_STRING(data);
  MessageEnd();
#endif
  return 0;
}

static const luaL_Reg CBaseCombatWeaponmeta[] = {
  {"LastShootTime", CBaseCombatWeapon_LastShootTime},
  {"SetLastShootTime", CBaseCombatWeapon_SetLastShootTime},
  {"CallOnClient", CBaseCombatWeapon_CallOnClient},
  {"AbortReload", CBaseCombatWeapon_AbortReload},
  {"Activate", CBaseCombatWeapon_Activate},
  {"ActivityListCount", CBaseCombatWeapon_ActivityListCount},
  {"ActivityOverride", CBaseCombatWeapon_ActivityOverride},
  {"AddViewKick", CBaseCombatWeapon_AddViewKick},
  {"AllowsAutoSwitchFrom", CBaseCombatWeapon_AllowsAutoSwitchFrom},
  {"AllowsAutoSwitchTo", CBaseCombatWeapon_AllowsAutoSwitchTo},
  {"CalcViewmodelBob", CBaseCombatWeapon_CalcViewmodelBob},
  {"CanBePickedUpByNPCs", CBaseCombatWeapon_CanBePickedUpByNPCs},
  {"CanBeSelected", CBaseCombatWeapon_CanBeSelected},
  {"CanDeploy", CBaseCombatWeapon_CanDeploy},
  {"CanHolster", CBaseCombatWeapon_CanHolster},
  {"CanLower", CBaseCombatWeapon_CanLower},
  {"CheckReload", CBaseCombatWeapon_CheckReload},
  {"Clip1", CBaseCombatWeapon_Clip1},
  {"Clip2", CBaseCombatWeapon_Clip2},
  {"SetClip1", CBaseCombatWeapon_SetClip1},
  {"SetClip2", CBaseCombatWeapon_SetClip2},
  {"GetNextPrimaryFire", CBaseCombatWeapon_GetNextPrimaryFire},
  {"SetNextPrimaryFire", CBaseCombatWeapon_SetNextPrimaryFire},
  {"GetNextSecondaryFire", CBaseCombatWeapon_GetNextSecondaryFire},
  {"SetNextSecondaryFire", CBaseCombatWeapon_SetNextSecondaryFire},
  {"DefaultDeploy", CBaseCombatWeapon_DefaultDeploy},
  {"DefaultReload", CBaseCombatWeapon_DefaultReload},
  {"DefaultTouch", CBaseCombatWeapon_DefaultTouch},
  {"Deploy", CBaseCombatWeapon_Deploy},
  {"DisplayAltFireHudHint", CBaseCombatWeapon_DisplayAltFireHudHint},
  {"DisplayReloadHudHint", CBaseCombatWeapon_DisplayReloadHudHint},
  {"Drop", CBaseCombatWeapon_Drop},
  {"FinishReload", CBaseCombatWeapon_FinishReload},
  {"GetActivity", CBaseCombatWeapon_GetActivity},
  {"GetAnimPrefix", CBaseCombatWeapon_GetAnimPrefix},
  {"GetBulletType", CBaseCombatWeapon_GetBulletType},
  {"GetDamage", CBaseCombatWeapon_GetDamage},
  {"GetDeathNoticeName", CBaseCombatWeapon_GetDeathNoticeName},
  {"GetDeploySpeed", CBaseCombatWeapon_GetDeploySpeed},
  {"GetDefaultAnimSpeed", CBaseCombatWeapon_GetDefaultAnimSpeed},
  {"GetDefaultClip1", CBaseCombatWeapon_GetDefaultClip1},
  {"GetDefaultClip2", CBaseCombatWeapon_GetDefaultClip2},
  {"GetDrawActivity", CBaseCombatWeapon_GetDrawActivity},
  {"GetFireRate", CBaseCombatWeapon_GetFireRate},
  {"GetIdealActivity", CBaseCombatWeapon_GetIdealActivity},
  {"GetIdealSequence", CBaseCombatWeapon_GetIdealSequence},
  {"GetMaxAutoAimDeflection", CBaseCombatWeapon_GetMaxAutoAimDeflection},
  {"GetMaxBurst", CBaseCombatWeapon_GetMaxBurst},
  {"GetMaxClip1", CBaseCombatWeapon_GetMaxClip1},
  {"GetMaxClip2", CBaseCombatWeapon_GetMaxClip2},
  {"GetMaxRestTime", CBaseCombatWeapon_GetMaxRestTime},
  {"GetMinBurst", CBaseCombatWeapon_GetMinBurst},
  {"GetMinRestTime", CBaseCombatWeapon_GetMinRestTime},
  {"GetOwner", CBaseCombatWeapon_GetOwner},
  {"GetPosition", CBaseCombatWeapon_GetPosition},
  {"GetPrimaryAmmoCount", CBaseCombatWeapon_GetPrimaryAmmoCount},
  {"GetPrimaryAmmoType", CBaseCombatWeapon_GetPrimaryAmmoType},
  {"GetPrimaryAttackActivity", CBaseCombatWeapon_GetPrimaryAttackActivity},
  {"GetPrintName", CBaseCombatWeapon_GetPrintName},
  {"SetHoldType", CBaseCombatWeapon_SetHoldType},
  {"GetHoldType", CBaseCombatWeapon_GetHoldType},
  {"GetRandomBurst", CBaseCombatWeapon_GetRandomBurst},
  {"GetRumbleEffect", CBaseCombatWeapon_GetRumbleEffect},
  {"GetSecondaryAmmoCount", CBaseCombatWeapon_GetSecondaryAmmoCount},
  {"GetSecondaryAmmoType", CBaseCombatWeapon_GetSecondaryAmmoType},
  {"GetSecondaryAttackActivity", CBaseCombatWeapon_GetSecondaryAttackActivity},
  {"GetShootSound", CBaseCombatWeapon_GetShootSound},
  {"GetSlot", CBaseCombatWeapon_GetSlot},
  {"GetSlotPos", CBaseCombatWeapon_GetSlotPos},
  {"GetWeaponViewModel", CBaseCombatWeapon_GetWeaponViewModel},
  {"GetWeaponWorldModel", CBaseCombatWeapon_GetWeaponWorldModel},
  {"GetSubType", CBaseCombatWeapon_GetSubType},
  {"GetViewModelSequenceDuration", CBaseCombatWeapon_GetViewModelSequenceDuration},
  {"GetWeaponIdleTime", CBaseCombatWeapon_GetWeaponIdleTime},
  {"GetWeight", CBaseCombatWeapon_GetWeight},
  {"GetWorldModel", CBaseCombatWeapon_GetWorldModel},
  {"GetWpnData", CBaseCombatWeapon_GetWpnData},
  {"GiveDefaultAmmo", CBaseCombatWeapon_GiveDefaultAmmo},
  {"HandleFireOnEmpty", CBaseCombatWeapon_HandleFireOnEmpty},
  {"HasAmmo", CBaseCombatWeapon_HasAmmo},
  {"HasPrimaryAmmo", CBaseCombatWeapon_HasPrimaryAmmo},
  {"HasSecondaryAmmo", CBaseCombatWeapon_HasSecondaryAmmo},
  {"HasWeaponIdleTimeElapsed", CBaseCombatWeapon_HasWeaponIdleTimeElapsed},
  {"HideThink", CBaseCombatWeapon_HideThink},
  {"IsAllowedToSwitch", CBaseCombatWeapon_IsAllowedToSwitch},
#ifdef CLIENT_DLL
  {"IsCarriedByLocalPlayer", CBaseCombatWeapon_IsCarriedByLocalPlayer},
#endif
  {"IsLocked", CBaseCombatWeapon_IsLocked},
  {"IsPredicted", CBaseCombatWeapon_IsPredicted},
  {"IsScripted", CBaseCombatWeapon_IsScripted},
  {"IsViewModelSequenceFinished", CBaseCombatWeapon_IsViewModelSequenceFinished},
  {"IsWeapon", CBaseCombatWeapon_IsWeapon},
  {"IsWeaponVisible", CBaseCombatWeapon_IsWeaponVisible},
  {"IsWeaponZoomed", CBaseCombatWeapon_IsWeaponZoomed},
  {"ItemBusyFrame", CBaseCombatWeapon_ItemBusyFrame},
  {"ItemHolsterFrame", CBaseCombatWeapon_ItemHolsterFrame},
  {"ItemPostFrame", CBaseCombatWeapon_ItemPostFrame},
  {"ItemPreFrame", CBaseCombatWeapon_ItemPreFrame},
  {"Lock", CBaseCombatWeapon_Lock},
  {"Lower", CBaseCombatWeapon_Lower},
  {"MaintainIdealActivity", CBaseCombatWeapon_MaintainIdealActivity},
  {"OnActiveStateChanged", CBaseCombatWeapon_OnActiveStateChanged},
  {"OnRestore", CBaseCombatWeapon_OnRestore},
  {"Precache", CBaseCombatWeapon_Precache},
  {"Ready", CBaseCombatWeapon_Ready},
  {"Reload", CBaseCombatWeapon_Reload},
  {"ReloadOrSwitchWeapons", CBaseCombatWeapon_ReloadOrSwitchWeapons},
  {"RescindAltFireHudHint", CBaseCombatWeapon_RescindAltFireHudHint},
  {"RescindReloadHudHint", CBaseCombatWeapon_RescindReloadHudHint},
  {"SendViewModelAnim", CBaseCombatWeapon_SendViewModelAnim},
  {"SendWeaponAnim", CBaseCombatWeapon_SendWeaponAnim},
  {"SetActivity", CBaseCombatWeapon_SetActivity},
  {"SetDeploySpeed", CBaseCombatWeapon_SetDeploySpeed},
  {"SetIdealActivity", CBaseCombatWeapon_SetIdealActivity},
  {"SetPickupTouch", CBaseCombatWeapon_SetPickupTouch},
  {"SetPrimaryAmmoCount", CBaseCombatWeapon_SetPrimaryAmmoCount},
  {"SetSecondaryAmmoCount", CBaseCombatWeapon_SetSecondaryAmmoCount},
  {"SetSubType", CBaseCombatWeapon_SetSubType},
  {"SetViewModelIndex", CBaseCombatWeapon_SetViewModelIndex},
  {"SetWeaponIdleTime", CBaseCombatWeapon_SetWeaponIdleTime},
  {"SetWeaponVisible", CBaseCombatWeapon_SetWeaponVisible},
  {"ShouldDisplayAltFireHUDHint", CBaseCombatWeapon_ShouldDisplayAltFireHUDHint},
  {"ShouldDisplayReloadHUDHint", CBaseCombatWeapon_ShouldDisplayReloadHUDHint},
  {"ShouldShowControlPanels", CBaseCombatWeapon_ShouldShowControlPanels},
  {"Spawn", CBaseCombatWeapon_Spawn},
  {"StartSprinting", CBaseCombatWeapon_StartSprinting},
  {"StopSprinting", CBaseCombatWeapon_StopSprinting},
  {"StopWeaponSound", CBaseCombatWeapon_StopWeaponSound},
  {"UsesClipsForAmmo1", CBaseCombatWeapon_UsesClipsForAmmo1},
  {"UsesClipsForAmmo2", CBaseCombatWeapon_UsesClipsForAmmo2},
  {"UsesPrimaryAmmo", CBaseCombatWeapon_UsesPrimaryAmmo},
  {"UsesSecondaryAmmo", CBaseCombatWeapon_UsesSecondaryAmmo},
  {"VisibleInWeaponSelection", CBaseCombatWeapon_VisibleInWeaponSelection},
  {"WeaponAutoAimScale", CBaseCombatWeapon_WeaponAutoAimScale},
  {"WeaponState", CBaseCombatWeapon_WeaponState},
  {"__index", CBaseCombatWeapon___index},
  {"__newindex", CBaseCombatWeapon___newindex},
  {"__eq", CBaseCombatWeapon___eq},
  {"__tostring", CBaseCombatWeapon___tostring},
  {NULL, NULL}
};


/*
** Open CBaseCombatWeapon object
*/
LUALIB_API int luaopen_CBaseCombatWeapon (lua_State *L) {
  luaL_newmetatable(L, LUA_BASECOMBATWEAPONLIBNAME);
  luaL_register(L, NULL, CBaseCombatWeaponmeta);
  lua_pushstring(L, "entity");
  lua_setfield(L, -2, "__type");  /* metatable.__type = "entity" */
  return 1;
}

