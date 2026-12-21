//===== Copyright © 1996-2005, Valve Corporation, All rights reserved. ======//
//
// Purpose: The base class from which all game entities are derived.
//
//===========================================================================//

#define lbaseentity_shared_cpp

#include "cbase.h"
#ifdef CLIENT_DLL
#include "c_recipientfilter.h"
#include "prediction.h"
#include "client_factorylist.h"
#define CRecipientFilter C_RecipientFilter
#else
#include "init_factory.h"
#include "recipientfilter.h"
#endif
#include "takedamageinfo.h"
#include "luamanager.h"
extern ConVar hl2sb_dev_msgs;
#include "luasrclib.h"
#include "gamestringpool.h"
#include "materialsystem/imaterial.h"
#include "materialsystem/limaterial.h"
#include "engine/ibrushsurfaceinfo.h"
#include "model_types.h"
#include "lbaseentity_shared.h"
#include "lua_sound_hook.h"
#include "soundenvelope.h"
#include "basescripted.h"
#include "opgm_motioncontroller.h"
#include "hl2sb_transmit_parent.h"
#include "mathlib/vmatrix.h"	// HL2SB: VMatrix for the transform matrix getters
#include "mathlib/lvmatrix.h"	// HL2SB: lua_pushvmatrix for Entity:GetWorldTransformMatrix
#ifdef CLIENT_DLL
#include "lc_baseanimating.h"
#include "lc_recipientfilter.h"
#include "c_baseplayer.h"			// HL2SB: Entity:GetViewEntity (C_BasePlayer::GetLocalPlayer)
#include "physpropclientside.h"
#include "view.h"					// CurrentViewOrigin - the global EyePos()
#include "materialsystem/imaterial.h"
#include "materialsystem/imaterialsystem.h"
#include "materialsystem/MaterialSystemUtil.h"
#else
#include "lbaseanimating.h"
#include "physconstraint.h"
#include "physconstraint_lua.h"
#include "luanpc.h"
#include "Sprite.h"
#include "world.h"
#include "rope.h"
#include "player.h"					// HL2SB: Entity:GetViewEntity (CBasePlayer::m_hViewEntity)
#ifdef CLIENT_DLL
#include "c_baseflex.h"
#else
#include "baseflex.h"
#include "sceneentity.h"
#endif
#include "lrecipientfilter.h"
#include "ai_basenpc.h"				// HL2SB: NPC:AddEntityRelationship (CAI_BaseNPC::AddEntityRelationship)
#include "ai_speechfilter.h"
#include "filters.h"
#include "locksounds.h"
#include "buttons.h"
#include "eventqueue.h"				// HL2SB: Entity:Fire's delay argument (g_EventQueue.AddEvent)
#include "particle_parse.h"			// HL2SB: Entity:StopParticles (StopParticleEffects)
#endif
#include "lbaseplayer_shared.h"
#include "lvehicle_shared.h"
#include "lbasecombatweapon_shared.h"
#include "lgametrace.h"
#include "SoundEmitterSystem/lisoundemittersystembase.h"
#include "engine/IEngineSound.h"
#include "lshareddefs.h"
#include "ltakedamageinfo.h"
// HL2SB: lua_pushcolor / lua_Color, for GMod's Entity:GetColor / SetColor.
#include <lColor.h>
#include "mathlib/lvector.h"
#include "lvphysics_interface.h"
#include "vcollide_parse.h"
#include "physics_shared.h"
#include "props_shared.h"
#ifndef CLIENT_DLL
#include "enginecallback.h"
#include "hl2mp/weapon_physcannon.h"
#endif

// memdbgon must be the last include file in a .cpp file!!!
#include "lua/hl2sb_flexmanipulator.h"
#include "tier0/memdbgon.h"


/*
** access functions (stack -> C)
*/


LUA_API lua_CBaseEntity *lua_toentity (lua_State *L, int idx) {
  CBaseHandle *hEntity = dynamic_cast<CBaseHandle *>((CBaseHandle *)lua_touserdata(L, idx));
  if (hEntity == NULL)
    return NULL;
  return dynamic_cast<lua_CBaseEntity *>(hEntity->Get());
}



/*
** push functions (C -> stack)
*/


// HL2SB (2026-09-21): per-state cache of entity userdata, keyed by the
// CBaseHandle's index+serial.  GMod hands Lua the SAME userdata for the same
// entity forever -- every push of "the player" yields one identical object --
// and GMod addons rely on it: scp173's util.TraceLineEx polyfill deduplicates
// trace hits with `tracedEnts[result.Entity]`, which never matched here
// because lua_newuserdata made a fresh object per push (the world was "new"
// on every trace) and its while-loop spun forever: hard freeze on spawn.
// Keyed by serial so a recycled edict slot gets a fresh entry.
static int s_iEntityCacheKey = 0;
#ifdef CLIENT_DLL
static int s_OPGMFullUpdatePlayerCacheKey = 0;

static bool OPGM_PushFullUpdatePlayerCache( lua_State *L, bool create )
{
  lua_pushlightuserdata( L, &s_OPGMFullUpdatePlayerCacheKey );
  lua_rawget( L, LUA_REGISTRYINDEX );
  if ( lua_istable( L, -1 ) )
    return true;
  lua_pop( L, 1 );
  if ( !create )
    return false;

  lua_newtable( L );
  lua_pushlightuserdata( L, &s_OPGMFullUpdatePlayerCacheKey );
  lua_pushvalue( L, -2 );
  lua_rawset( L, LUA_REGISTRYINDEX );
  return true;
}

void OPGM_RestoreFullUpdatePlayer( lua_State *L, CBaseEntity *pEntity, const CBaseHandle &handle )
{
  if ( !L || !lua_checkstack( L, 6 ) || !OPGM_PushFullUpdatePlayerCache( L, false ) )
    return;

  const int slot = handle.GetEntryIndex();
  lua_rawgeti( L, -1, slot );
  lua_pushnil( L );
  lua_rawseti( L, -3, slot );
  lua_remove( L, -2 );
  if ( !lua_istable( L, -1 ) || !pEntity->IsPlayer() )
  {
    lua_pop( L, 1 );
    return;
  }

  lua_rawgeti( L, -1, 1 );
  const bool samePlayer = lua_isnumber( L, -1 ) && lua_tointeger( L, -1 ) == handle.ToInt();
  lua_pop( L, 1 );
  if ( samePlayer )
  {
    lua_pushlightuserdata( L, &s_iEntityCacheKey );
    lua_rawget( L, LUA_REGISTRYINDEX );
    if ( lua_istable( L, -1 ) )
    {
      lua_rawgeti( L, -2, 2 );
      if ( lua_type( L, -1 ) == LUA_TUSERDATA )
        lua_rawseti( L, -2, handle.ToInt() );
      else
        lua_pop( L, 1 );
    }
    lua_pop( L, 1 );

    lua_rawgeti( L, -1, 3 );
    if ( lua_istable( L, -1 ) && pEntity->m_nTableReference <= 0 )
      pEntity->m_nTableReference = luaL_ref( L, LUA_REGISTRYINDEX );
    else
      lua_pop( L, 1 );
  }
  lua_pop( L, 1 );
}
#endif

// Keep one handle userdata across generic and typed Lua lookups.
void HL2SB_PushCachedTypedEntityHandle( lua_State *L, const CBaseHandle &handle, const char *metatable )
{
  if (!handle.IsValid()) {
    CopyConstruct((CBaseHandle *)lua_newuserdata(L, sizeof(CBaseHandle)), handle);
    luaL_getmetatable(L, metatable);
    lua_setmetatable(L, -2);
    return;
  }

  const int key = handle.ToInt();
  // OnEntityCreated can expose a model before its constructor returns.
  // Keep that userdata alive until the client entity list releases its handle.
  void *cacheKey = &s_iEntityCacheKey;
  lua_pushlightuserdata(L, cacheKey);
  lua_rawget(L, LUA_REGISTRYINDEX);
  if (lua_isnil(L, -1)) {
    lua_pop(L, 1);
    lua_newtable(L);
    lua_pushlightuserdata(L, cacheKey);
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (lua_isnil(L, -1)) {
      lua_pop(L, 1);
      lua_pushlightuserdata(L, cacheKey);
      lua_pushvalue(L, -2);
      lua_rawset(L, LUA_REGISTRYINDEX);
    } else {
      lua_remove(L, -2);
    }
  }

  lua_rawgeti(L, -1, key);
  if (lua_isnil(L, -1)) {
    lua_pop(L, 1);
    CopyConstruct((CBaseHandle *)lua_newuserdata(L, sizeof(CBaseHandle)), handle);

    // A finalizer may have pushed this handle during allocation. Only the
    // adopted userdata may own the CSEnt finalizer.
    lua_rawgeti(L, -2, key);
    if (lua_isnil(L, -1)) {
      lua_pop(L, 1);
      luaL_getmetatable(L, metatable);
      lua_setmetatable(L, -2);
      if (handle.Get()) {
        lua_pushvalue(L, -1);
        lua_rawseti(L, -3, key);
      }
      lua_remove(L, -2);
      return;
    }
    lua_remove(L, -2);
  }
  bool promote = Q_strcmp(metatable, LUA_BASEENTITYLIBNAME) != 0 && luaL_testudata(L, -1, LUA_BASEENTITYLIBNAME);
#ifdef CLIENT_DLL
  // Only the explicit model, ragdoll and scene constructors request CSEnt.
  if (!Q_strcmp(metatable, "CSEnt") && luaL_testudata(L, -1, LUA_CBASEFLEXLIBNAME))
    promote = true;
#endif
  if (promote) {
    // Preserve a handle first seen before its typed metatable was available.
    luaL_getmetatable(L, metatable);
    lua_setmetatable(L, -2);
  }
  lua_remove(L, -2);
}

void HL2SB_PushCachedEntityHandle( lua_State *L, const CBaseHandle &handle, bool isPlayer )
{
  HL2SB_PushCachedTypedEntityHandle( L, handle, isPlayer ? LUA_BASEPLAYERLIBNAME : LUA_BASEENTITYLIBNAME );
}

// IDs increase for the life of the Lua state. Keep only active patches so
// delayed StopLoopingSound calls cannot stop a newer sound in a reused slot.
struct LuaLoopingSound
{
  int id;
  CBaseHandle owner;
  CSoundPatch *patch;
};
static CUtlVector<LuaLoopingSound> s_LuaLoopingSounds;
static int s_NextLoopingSoundID;

static void DestroyLuaLoopingSound( int index )
{
  CSoundPatch *patch = s_LuaLoopingSounds[index].patch;
  s_LuaLoopingSounds.FastRemove(index);
  CSoundEnvelopeController::GetController().SoundDestroy(patch);
}

void HL2SB_ShutdownLoopingSounds()
{
  while (s_LuaLoopingSounds.Count())
    DestroyLuaLoopingSound(s_LuaLoopingSounds.Count() - 1);
  s_LuaLoopingSounds.Purge();
  s_NextLoopingSoundID = 0;
}

#ifdef CLIENT_DLL
void OPGM_ReleaseClientLuaEntityHandle( lua_State *L, const CBaseHandle &handle, CBaseEntity *pPreservedPlayer )
#else
void HL2SB_ReleaseLuaEntityHandle( lua_State *L, const CBaseHandle &handle )
#endif
{
  for (int i = s_LuaLoopingSounds.Count() - 1; i >= 0; --i)
    if (s_LuaLoopingSounds[i].owner.ToInt() == handle.ToInt())
      DestroyLuaLoopingSound(i);

  if (!L || !handle.IsValid() || !lua_checkstack(L, 2))
    return;

  lua_pushlightuserdata(L, &s_iEntityCacheKey);
  lua_rawget(L, LUA_REGISTRYINDEX);
#ifdef CLIENT_DLL
  if ( handle.GetEntryIndex() > 0 && handle.GetEntryIndex() <= gpGlobals->maxClients &&
       lua_checkstack( L, 6 ) && OPGM_PushFullUpdatePlayerCache( L, pPreservedPlayer != NULL ) )
  {
    if ( pPreservedPlayer )
    {
      // The next snapshot can restore this player with the original serial.
      // One record per slot preserves both Lua objects through the rebuild.
      lua_createtable( L, 3, 0 );
      lua_pushinteger( L, handle.ToInt() );
      lua_rawseti( L, -2, 1 );
      if ( lua_istable( L, -3 ) )
      {
        lua_rawgeti( L, -3, handle.ToInt() );
        lua_rawseti( L, -2, 2 );
      }
      if ( pPreservedPlayer->m_nTableReference > 0 )
      {
        lua_getref( L, pPreservedPlayer->m_nTableReference );
        lua_rawseti( L, -2, 3 );
      }
    }
    else
      lua_pushnil( L );
    lua_rawseti( L, -2, handle.GetEntryIndex() );
    lua_pop( L, 1 );
  }
#endif
  if (lua_istable(L, -1)) {
    lua_pushnil(L);
    lua_rawseti(L, -2, handle.ToInt());
  }
  lua_pop(L, 1);
}

/* HL2SB GMod compat: the NPC / NextBot entity-level dispatch, same contract
** as the Vehicle pair declared in lbaseentity_shared.h.  Defined in
** lnpc_shared.cpp; declared here as LOCAL prototypes so this header-heavy
** translation unit does not pull the AI headers, and so lbaseentity_shared.h
** -- which dozens of files include -- stays untouched (a header change would
** force a whole-tree rebuild). */
LUA_API bool lua_pushnpcentity (lua_State *L, CBaseEntity *pEntity);
LUA_API bool lua_pushnextbotentity (lua_State *L, CBaseEntity *pEntity);
#ifdef CLIENT_DLL
bool HL2SB_PushClientsideFlex( lua_State *L, CBaseEntity *pEntity );
#endif

/* Defined further down in this file; forward-declared so the weapon branch of
** lua_pushentity can guard on the metatable actually existing (the game Lua
** state may not have opened the weapon library). */
static bool lua_hasmetatable (lua_State *L, const char *pszMetatableName);

LUA_API void lua_pushentity (lua_State *L, CBaseEntity *pEntity) {
  if (pEntity != NULL && pEntity->IsPlayer() && lua_hasmetatable(L, "CBasePlayer")) {
    lua_pushplayer(L, ToBasePlayer(pEntity));
    return;
  }
  /* HL2SB: GMod hands each entity class family its own metatable, and that
  ** has to happen for EVERY entity push -- ents.FindByClass, trace results,
  ** Player:GetVehicle(), any binding that returns an entity -- not only for
  ** the ones that go through PushLuaInstanceSafe().  Each dispatcher below
  ** answers false (stack untouched) for everything that is not theirs, and
  ** for states that never opened the matching library, so the plain push at
  ** the bottom is still what every other entity gets.  NextBot is tested
  ** before NPC because a Lua nextbot also reports IsNPC(). */
  if (lua_pushnextbotentity(L, pEntity))
    return;
  if (lua_pushnpcentity(L, pEntity))
    return;
  if (lua_pushvehicleentity(L, pEntity))
    return;
  /* HL2SB (2026-10-07): same contract for weapons -- GMod pushes a
  ** CBaseCombatWeapon with the Weapon metatable from every generic path
  ** (hl1sweps' muzzle-flash EFFECT reads data:GetEntity() and calls
  ** Weapon:IsCarriedByLocalPlayer() on it).  The Weapon __index chains down
  ** to the CBaseAnimating / CBaseEntity metatables, so entity methods stay
  ** reachable. */
  if (pEntity != NULL && pEntity->IsWeapon() && lua_hasmetatable(L, "CBaseCombatWeapon")) {
    lua_pushweapon(L, static_cast<CBaseCombatWeapon *>(pEntity));
    return;
  }
#ifdef CLIENT_DLL
  if (HL2SB_PushClientsideFlex(L, pEntity))
    return;
#endif

  CBaseHandle handle;
  handle.Set(pEntity);
  HL2SB_PushCachedEntityHandle(L, handle, false);
}


/* True when luaopen_* for that class has already installed its metatable. */
static bool lua_hasmetatable (lua_State *L, const char *pszMetatableName) {
  luaL_getmetatable(L, pszMetatableName);
  bool bExists = lua_istable(L, -1);
  lua_pop(L, 1);
  return bExists;
}


/*
** Experiment: Source entry point for pushing an entity to Lua (see
** lbaseentity_shared.h and the declaration on CBaseEntity).  It resolves the
** metatable from the dynamic type, so a player or a weapon that reaches Lua through
** a generic API still carries the methods of its own class.  Falls back to the plain
** entity push, which is also what NULL needs.
*/
#ifdef LUA_SDK
void CBaseEntity::PushLuaInstanceSafe (lua_State *L, CBaseEntity *pEntity) {
  if (pEntity == NULL) {
    lua_pushentity(L, NULL);
    return;
  }

  /* HL2SB GMod compat: NPC / NextBot keep their own metatables -- type() and
  ** FindMetaTable() must answer "NPC" / "NextBot".  NextBot first: a Lua
  ** nextbot also reports IsNPC(). */
  if (lua_pushnextbotentity(L, pEntity))
    return;
  if (lua_pushnpcentity(L, pEntity))
    return;

  if (pEntity->IsPlayer()) {
    CBasePlayer *pPlayer = ToBasePlayer(pEntity);
    if (pPlayer != NULL && lua_hasmetatable(L, "CBasePlayer")) {
      lua_pushplayer(L, pPlayer);
      return;
    }
  }
  else if (pEntity->IsWeapon()) {
    if (lua_hasmetatable(L, "CBaseCombatWeapon")) {
      lua_pushweapon(L, static_cast<CBaseCombatWeapon *>(pEntity));
      return;
    }
  }
  else if (lua_pushvehicleentity(L, pEntity)) {
    /* HL2SB: a drivable vehicle IS a CBaseAnimating (CPropVehicleDriveable ->
    ** CPropVehicle -> CBaseProp), so without this branch it would be pushed with
    ** the CBaseAnimating metatable and never reach lua_pushentity()'s own
    ** dispatch.  GMod gives vehicles the Vehicle metatable here. */
    return;
  }
  else if (pEntity->GetBaseAnimating() != NULL) {
    if (lua_hasmetatable(L, "CBaseAnimating")) {
      lua_pushanimating(L, pEntity->GetBaseAnimating());
      return;
    }
  }

  lua_pushentity(L, pEntity);
}
#endif  // LUA_SDK


LUALIB_API lua_CBaseEntity *luaL_checkentity (lua_State *L, int narg) {
  lua_CBaseEntity *d = lua_toentity(L, narg);
#ifdef CLIENT_DLL
  if (!d && luaL_testudata(L, narg, "CSEnt"))
    luaL_error(L, "Tried to use a NULL entity!");
#endif
  if (d == NULL)  /* avoid extra test when d is not 0 */
    luaL_argerror(L, narg, "CBaseEntity expected, got NULL entity");
  return d;
}


LUALIB_API lua_CBaseEntity *luaL_optentity (lua_State *L, int narg,
                                                          CBaseEntity *def) {
  return luaL_opt(L, luaL_checkentity, narg, def);
}


static void HL2SB_SoundTableField( lua_State *L, const char *name ) {
  lua_pushstring( L, name );
  lua_rawget( L, -2 );
}

bool HL2SB_LuaEntityEmitSound( HL2SB_SoundHookData &sound ) {
  // Lua states are owned by the game thread. Sound emission may also be
  // reached from engine subsystems for which that ownership is not guaranteed.
  if ( !ThreadInMainThread() || !L ) return true;
  static int depth = 0;
  if ( depth >= 100 ) return true;
  ++depth;
  const int top = lua_gettop( L );
  lua_checkstack( L, 32 );
  lua_newtable( L );
  lua_pushstring( L, sound.soundName.Get() ); lua_setfield( L, -2, "SoundName" );
  lua_pushstring( L, sound.originalSoundName.Get() ); lua_setfield( L, -2, "OriginalSoundName" );
  lua_pushentity( L, sound.entity ); lua_setfield( L, -2, "Entity" );
  lua_pushinteger( L, sound.channel ); lua_setfield( L, -2, "Channel" );
  lua_pushinteger( L, sound.soundLevel ); lua_setfield( L, -2, "SoundLevel" );
  lua_pushinteger( L, sound.flags ); lua_setfield( L, -2, "Flags" );
  lua_pushinteger( L, sound.pitch ); lua_setfield( L, -2, "Pitch" );
  lua_pushinteger( L, sound.dsp ); lua_setfield( L, -2, "DSP" );
  lua_pushnumber( L, sound.volume ); lua_setfield( L, -2, "Volume" );
  lua_pushnumber( L, sound.soundTime ); lua_setfield( L, -2, "SoundTime" );
  if ( sound.hasPosition ) { lua_pushvector( L, sound.position ); lua_setfield( L, -2, "Pos" ); }
  const int table = lua_gettop( L );
  BEGIN_LUA_CALL_HOOK( "EntityEmitSound" );
    lua_pushvalue( L, table );
  END_LUA_CALL_HOOK( 1, 1 );
  const bool isBoolean = lua_isboolean( L, -1 );
  const bool apply = isBoolean && lua_toboolean( L, -1 );
  const bool proceed = !isBoolean || lua_toboolean( L, -1 );
  lua_pop( L, 1 );
  if ( apply ) {
    HL2SB_SoundTableField( L, "SoundName" );
    if ( lua_type( L, -1 ) == LUA_TSTRING ) sound.soundName = lua_tostring( L, -1 );
    lua_pop( L, 1 );
#define HL2SB_SOUND_NUMBER(field, member, type) \
    HL2SB_SoundTableField( L, field ); \
    if ( lua_isnumber( L, -1 ) ) sound.member = (type)lua_tonumber( L, -1 ); \
    lua_pop( L, 1 )
    HL2SB_SOUND_NUMBER( "Channel", channel, int );
    HL2SB_SOUND_NUMBER( "SoundLevel", soundLevel, int );
    HL2SB_SOUND_NUMBER( "Flags", flags, int );
    HL2SB_SOUND_NUMBER( "Pitch", pitch, int );
    HL2SB_SOUND_NUMBER( "DSP", dsp, int );
    HL2SB_SOUND_NUMBER( "Volume", volume, float );
    HL2SB_SOUND_NUMBER( "SoundTime", soundTime, float );
#undef HL2SB_SOUND_NUMBER
    HL2SB_SoundTableField( L, "Pos" );
    if ( luaL_testudata( L, -1, "Vector" ) ) {
      sound.position = lua_tovector( L, -1 );
      sound.hasPosition = true;
    }
    lua_pop( L, 1 );
  }
  lua_settop( L, top );
  --depth;
  return proceed;
}

// Keep handles live for script callbacks until each realm drains its queue.
// In particular, OnEntityCreated can request removal during initialization.
static CUtlVector<EHANDLE> s_LuaEntityRemovals;

void HL2SB_ClearLuaEntityRemovals()
{
  s_LuaEntityRemovals.Purge();
}

#ifdef CLIENT_DLL
// Transfer before Think so requests from Think and EntityRemoved stay pending
// until the next pass. The think list owns EFL_KILLME and clears it on release.
void OPGM_TransferClientEntityRemovals()
{
  FOR_EACH_VEC( s_LuaEntityRemovals, i )
  {
    CBaseEntity *entity = s_LuaEntityRemovals[i].Get();
    if ( entity && entity->entindex() == -1 )
      ClientThinkList()->AddToDeleteList( entity->GetClientHandle() );
  }
  s_LuaEntityRemovals.RemoveAll();
}
#else
void HL2SB_ProcessLuaEntityRemovals()
{
  // OnRemove can append more entities. Read the count again after each call.
  for ( int i = 0; i < s_LuaEntityRemovals.Count(); ++i )
  {
    CBaseEntity *pEntity = s_LuaEntityRemovals[i].Get();
    if ( pEntity && !pEntity->IsMarkedForDeletion() )
      UTIL_Remove( pEntity );
  }
  s_LuaEntityRemovals.RemoveAll();
}
#endif

static bool LuaEntityPendingRemoval( CBaseEntity *pEntity )
{
  if ( pEntity->IsMarkedForDeletion() )
    return true;
  for ( int i = 0; i < s_LuaEntityRemovals.Count(); ++i )
  {
    if ( s_LuaEntityRemovals[i].Get() == pEntity )
      return true;
  }
  return false;
}

#ifndef CLIENT_DLL
bool OPGM_IsLuaEntityPendingRemoval( CBaseEntity *pEntity )
{
  return pEntity != NULL && LuaEntityPendingRemoval( pEntity );
}
#endif

static int CBaseEntity_Activate (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  if ( !LuaEntityPendingRemoval( pEntity ) )
    pEntity->Activate();
  return 0;
}

static int CBaseEntity_Alive (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsAlive());
  return 1;
}

static int CBaseEntity_AddDataObjectType (lua_State *L) {
  luaL_checkentity(L, 1)->AddDataObjectType(luaL_checkint(L, 2));
  return 0;
}

// The GMod bindings truncate toward zero and use INT_MIN if the result
// cannot be represented. Guard the range before the C++ conversion.
static int HL2SB_EntityNumberToInt( double value ) {
  return value > -2147483649.0 && value < 2147483648.0
       ? static_cast<int>(value) : (-2147483647 - 1);
}

static int CBaseEntity_AddEffects (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity(L, 1);
  entity->AddEffects(HL2SB_EntityNumberToInt(luaL_checknumber(L, 2)));
  return 0;
}

/*
** HL2SB GMod compat: Entity:SetNoDraw( bool ) and Entity:DrawShadow( bool ).
**
** Both are effect flags in Source - EF_NODRAW (public/const.h:288) and EF_NOSHADOW
** (public/const.h:287) - which is how GMod itself implements them.
**
** cod_c4 calls them in ENT:Initialize (addons/cod_c4/lua/entities/cod-c4/init.lua:29)
** and in ENT:Draw (cl_init.lua:6).  As nil methods they did not merely print an error:
** Initialize aborted half way, so self.Hit / self.ExplodedViaWorld / the two SetDTFloat
** light timings and SetNWBool("CanUse") were never set, and every Draw stopped before
** self:DrawModel() - the planted C4 was invisible and unusable.
*/
static int CBaseEntity_SetNoDraw (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);

  if (lua_toboolean(L, 2))
    pEntity->AddEffects(EF_NODRAW);
  else
    pEntity->RemoveEffects(EF_NODRAW);

  return 0;
}

static int CBaseEntity_DrawShadow (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);

  if (lua_toboolean(L, 2))
    pEntity->RemoveEffects(EF_NOSHADOW);
  else
    pEntity->AddEffects(EF_NOSHADOW);

  return 0;
}

static int CBaseEntity_AddEFlags (lua_State *L) {
  luaL_checkentity(L, 1)->AddEFlags(luaL_checkint(L, 2));
  return 0;
}

static int CBaseEntity_AddFlag (lua_State *L) {
  luaL_checkentity(L, 1)->AddFlag(luaL_checkint(L, 2));
  return 0;
}

// HL2SB (2026-09-27): GMod's Entity:IsFlagSet( flag ).  The fork only had
// Add/Remove/GetFlags, so GMod Lua (and the ported base-gamemode
// animations.lua HandlePlayerDucking, which tests FL_ANIMDUCKING) died with
// "attempt to call a nil value (method 'IsFlagSet')".
static int CBaseEntity_IsFlagSet (lua_State *L) {
  lua_pushboolean(L, ( luaL_checkentity(L, 1)->GetFlags() & luaL_checkint(L, 2) ) != 0);
  return 1;
}

static int CBaseEntity_AddSolidFlags (lua_State *L) {
  luaL_checkentity(L, 1)->AddSolidFlags(luaL_checkint(L, 2));
  return 0;
}

static int CBaseEntity_ApplyAbsVelocityImpulse (lua_State *L) {
  luaL_checkentity(L, 1)->ApplyAbsVelocityImpulse(luaL_checkvector(L, 2));
  return 0;
}

static int CBaseEntity_SetEyeTarget (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  CBaseAnimating *pAnimating = pEntity->GetBaseAnimating();
  if ( pAnimating && !LuaEntityPendingRemoval( pEntity ) )
    pAnimating->OPGM_SetEyeTarget( luaL_checkvector( L, 2 ) );
  return 0;
}

static int CBaseEntity_ApplyLocalAngularVelocityImpulse (lua_State *L) {
  luaL_checkentity(L, 1)->ApplyLocalAngularVelocityImpulse((AngularImpulse &)luaL_checkvector(L, 2));
  return 0;
}

static int CBaseEntity_BlocksLOS (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->BlocksLOS());
  return 1;
}

static int CBaseEntity_BoundingRadius (lua_State *L) {
  lua_pushnumber(L, luaL_checkentity(L, 1)->BoundingRadius());
  return 1;
}

static int CBaseEntity_ChangeTeam (lua_State *L) {
  luaL_checkentity(L, 1)->ChangeTeam(luaL_checkint(L, 2));
  return 0;
}

static int CBaseEntity_ClearEffects (lua_State *L) {
  luaL_checkentity(L, 1)->ClearEffects();
  return 0;
}

static int CBaseEntity_ClearFlags (lua_State *L) {
  luaL_checkentity(L, 1)->ClearFlags();
  return 0;
}

// The reference keeps this bit in its entity network state. Keep entity
// handles here rather than reusing engine EFlags, whose corresponding bit has
// a different meaning in this branch.
static CUtlVector<EHANDLE> s_CustomCollisionEntities;
static CThreadFastMutex s_CustomCollisionMutex;

void HL2SB_ClearCustomCollisionChecks() {
  AUTO_LOCK( s_CustomCollisionMutex );
  s_CustomCollisionEntities.Purge();
}

bool HL2SB_HasCustomCollisionCheck( CBaseEntity *entity ) {
  AUTO_LOCK( s_CustomCollisionMutex );
  for ( int i = s_CustomCollisionEntities.Count() - 1; i >= 0; --i ) {
    CBaseEntity *current = s_CustomCollisionEntities[i].Get();
    if ( !current ) s_CustomCollisionEntities.Remove( i );
    else if ( current == entity ) return true;
  }
  return false;
}

void HL2SB_SetCustomCollisionCheck( CBaseEntity *entity, bool enabled ) {
  if ( !entity ) return;
  {
    AUTO_LOCK( s_CustomCollisionMutex );
    for ( int i = s_CustomCollisionEntities.Count() - 1; i >= 0; --i )
      if ( !s_CustomCollisionEntities[i].Get() ) s_CustomCollisionEntities.Remove( i );
    int found = -1;
    for ( int i = 0; i < s_CustomCollisionEntities.Count(); ++i )
      if ( s_CustomCollisionEntities[i].Get() == entity ) { found = i; break; }
    if ( ( found >= 0 ) == enabled ) return;
    if ( enabled ) {
      EHANDLE handle = entity;
      s_CustomCollisionEntities.AddToTail( handle );
    } else {
      s_CustomCollisionEntities.Remove( found );
    }
  }
#ifndef CLIENT_DLL
  entity->NetworkStateChanged();
#endif
}

bool HL2SB_CustomCollisionAllows( CBaseEntity *first, CBaseEntity *second ) {
  if ( !first || !second || !ThreadInMainThread() || !L ) return true;
  const bool firstEnabled = HL2SB_HasCustomCollisionCheck( first );
  if ( !firstEnabled && !HL2SB_HasCustomCollisionCheck( second ) ) return true;
  CBaseEntity *marked = firstEnabled ? first : second;
  CBaseEntity *other = firstEnabled ? second : first;
  bool allow = true;
  BEGIN_LUA_CALL_HOOK( "ShouldCollide" );
    CBaseEntity::PushLuaInstanceSafe( L, marked );
    CBaseEntity::PushLuaInstanceSafe( L, other );
  END_LUA_CALL_HOOK( 2, 1 );
  if ( lua_isboolean( L, -1 ) ) allow = lua_toboolean( L, -1 ) != 0;
  lua_pop( L, 1 );
  return allow;
}

static int CBaseEntity_SetCustomCollisionCheck( lua_State *L ) {
  CBaseEntity *entity = luaL_checkentity( L, 1 );
  HL2SB_SetCustomCollisionCheck( entity, lua_toboolean( L, 2 ) != 0 );
  return 0;
}

static int CBaseEntity_GetCustomCollisionCheck( lua_State *L ) {
  lua_pushboolean( L, HL2SB_HasCustomCollisionCheck( luaL_checkentity( L, 1 ) ) );
  return 1;
}

static int CBaseEntity_CollisionRulesChanged (lua_State *L) {
  luaL_checkentity(L, 1)->CollisionRulesChanged();
  return 0;
}

static int CBaseEntity_ComputeAbsDirection (lua_State *L) {
  luaL_checkentity(L, 1)->ComputeAbsDirection(luaL_checkvector(L, 2), &luaL_checkvector(L, 3));
  return 0;
}

static int CBaseEntity_ComputeAbsPosition (lua_State *L) {
  luaL_checkentity(L, 1)->ComputeAbsPosition(luaL_checkvector(L, 2), &luaL_checkvector(L, 3));
  return 0;
}

static int CBaseEntity_ComputeWorldSpaceSurroundingBox (lua_State *L) {
  luaL_checkentity(L, 1)->ComputeWorldSpaceSurroundingBox(&luaL_checkvector(L, 2), &luaL_checkvector(L, 3));
  return 0;
}

static int CBaseEntity_CreateDataObject (lua_State *L) {
  luaL_checkentity(L, 1)->CreateDataObject(luaL_checkint(L, 2));
  return 0;
}

static int CBaseEntity_CreatePredictedEntityByName (lua_State *L) {
  lua_pushentity(L, CBaseEntity::CreatePredictedEntityByName(luaL_checkstring(L, 2), luaL_checkstring(L, 3), luaL_checkint(L, 4), luaL_optboolean(L, 5, 0)));
  return 1;
}

static int CBaseEntity_CreateVPhysics (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->CreateVPhysics());
  return 1;
}

static int CBaseEntity_DamageDecal (lua_State *L) {
  lua_pushstring(L, luaL_checkentity(L, 1)->DamageDecal(luaL_checkint(L, 2), luaL_checkint(L, 3)));
  return 1;
}

static int CBaseEntity_DecalTrace (lua_State *L) {
  luaL_checkentity(L, 1)->DecalTrace(&luaL_checktrace(L, 2), luaL_checkstring(L, 3));
  return 0;
}

static int CBaseEntity_DestroyAllDataObjects (lua_State *L) {
  luaL_checkentity(L, 1)->DestroyAllDataObjects();
  return 0;
}

static int CBaseEntity_DestroyDataObject (lua_State *L) {
  luaL_checkentity(L, 1)->DestroyDataObject(luaL_checkint(L, 2));
  return 0;
}

bool HL2SB_IsEntityUserdata(lua_State *L, int index);

static CBaseEntity *OPGM_CheckEntityReceiver( lua_State *L )
{
  if ( !HL2SB_IsEntityUserdata( L, 1 ) )
  {
    luaL_typerror( L, 1, "Entity" );
    return NULL;
  }
  CBaseEntity *entity = lua_toentity( L, 1 );
  if ( !entity )
    luaL_error( L, "Tried to use a NULL entity!" );
  return entity;
}

// Convert a GMod TraceResult to a native trace. Keep HitTexture on the Lua
// stack until the attack and its callbacks have completed.
static void ReadTraceAttackResult( lua_State *L, int index, trace_t &trace )
{
  const auto pushField = [L, index]( const char *field ) {
    lua_pushstring( L, field );
    lua_rawget( L, index );
  };
  const auto readInteger = [L, &pushField]( const char *field ) {
    pushField( field );
    const int value = lua_tointeger( L, -1 );
    lua_pop( L, 1 );
    return value;
  };
  const auto readFloat = [L, &pushField]( const char *field ) {
    pushField( field );
    const float value = lua_tonumber( L, -1 );
    lua_pop( L, 1 );
    return value;
  };
  const auto readVector = [L, &pushField]( const char *field, const Vector &fallback ) {
    pushField( field );
    const Vector value = luaL_testudata( L, -1, "Vector" ) ? luaL_checkvector( L, -1 ) : fallback;
    lua_pop( L, 1 );
    return value;
  };

  trace.startpos = readVector( "StartPos", vec3_origin );
  trace.endpos = readVector( "HitPos", vec3_origin );
  trace.plane.normal = readVector( "HitNormal", Vector( 0.0f, 0.0f, 1.0f ) );
  trace.plane.dist = DotProduct( trace.plane.normal, trace.endpos );
  trace.fraction = readFloat( "Fraction" );
  trace.fractionleftsolid = readFloat( "FractionLeftSolid" );
  trace.contents = readInteger( "Contents" );
  trace.dispFlags = readInteger( "DispFlags" );
  trace.hitgroup = readInteger( "HitGroup" );
  trace.hitbox = readInteger( "HitBox" );
  trace.physicsbone = readInteger( "PhysicsBone" );
  trace.surface.flags = readInteger( "SurfaceFlags" );
  trace.surface.surfaceProps = readInteger( "SurfaceProps" );

  // GMod's decoder uses StartsSolid, while TraceLine exports StartSolid.
  pushField( "StartsSolid" );
  if ( lua_isnil( L, -1 ) )
  {
    lua_pop( L, 1 );
    pushField( "StartSolid" );
  }
  trace.startsolid = !lua_isboolean( L, -1 ) || lua_toboolean( L, -1 );
  lua_pop( L, 1 );
  trace.allsolid = trace.startsolid && trace.fractionleftsolid == 0.0f;

  pushField( "Entity" );
  trace.m_pEnt = HL2SB_IsEntityUserdata( L, -1 ) ? lua_toentity( L, -1 ) : NULL;
  lua_pop( L, 1 );

  pushField( "HitTexture" );
  trace.surface.name = lua_type( L, -1 ) == LUA_TSTRING ? lua_tostring( L, -1 ) : "";
}

static int CBaseEntity_DispatchTraceAttack (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  CTakeDamageInfo &info = luaL_checkdamageinfo(L, 2);
  if ( lua_istable( L, 3 ) )
  {
    const bool hasDirection = luaL_testudata( L, 4, "Vector" ) != NULL;
    trace_t tr{};
    ReadTraceAttackResult( L, 3, tr );
    Vector direction = hasDirection ? luaL_checkvector( L, 4 ) : tr.endpos - tr.startpos;
    if ( !hasDirection )
      VectorNormalize( direction );

    ClearMultiDamage();
    pEntity->DispatchTraceAttack( info, direction, &tr );
    ApplyMultiDamage();
    lua_pop( L, 1 ); // HitTexture
    return 0;
  }

  // Keep the trace userdata overload for native callers.
  if (luaL_testudata(L, 3, "CGameTrace") != NULL) {
    CGameTrace &tr = luaL_checktrace(L, 3);
    /* HL2SB (2026-10-07): GMod's full signature is
    ** (dmginfo, trace[, dir]) -- the optional dir overrides the trace-derived
    ** direction (hl1sweps' egon and grenade pass the shot direction here for
    ** the blood/force path).  Without the slot-4 read the override was
    ** silently ignored. */
    Vector vecDir;
    if (luaL_testudata(L, 4, "Vector") != NULL) {
      vecDir = luaL_checkvector(L, 4);
      VectorNormalize(vecDir);
    } else {
      vecDir = tr.endpos - tr.startpos;
      if (VectorNormalize(vecDir) < 0.001f) {
        // Degenerate (hull trace that started inside the hit): GMod trace
        // tables answer Normal with -plane.normal in this exact case, so the
        // force/blood direction matches that fallback.
        vecDir = -tr.plane.normal;
      }
    }
    ClearMultiDamage();
    pEntity->DispatchTraceAttack(info, vecDir, &tr);
    ApplyMultiDamage();
    return 0;
  }
  // HL2SB (2026-09-22): GMod's signature takes a CGameTrace, but cf_beast's
  // melee passes two VECTORS -- the trace start and end (DispatchTraceAttack(
  // dmg, sp, ran )).  Tolerate that shape by running the trace here instead
  // of throwing; the knife then lands its damage the way it does in GMod.
  if (luaL_testudata(L, 4, "CGameTrace") == NULL) {
#ifdef GAME_DLL
    Vector vecStart = luaL_checkvector(L, 3);
    Vector vecEnd = luaL_checkvector(L, 4);
    trace_t tr;
    UTIL_TraceLine(vecStart, vecEnd, MASK_SHOT, pEntity, COLLISION_GROUP_NONE, &tr);
    // HL2SB (2026-09-22): every engine caller brackets DispatchTraceAttack
    // with Clear/ApplyMultiDamage (gamerules.cpp pattern) - without the
    // Clear, stale pending damage from an earlier batch rides along into
    // this apply and the hit lands far above the script's damage.  Also
    // pass a normalized FORWARD direction (the old vecStart-vecEnd pointed
    // backwards and unnormalized, misplacing blood/decals).
    Vector vecDir = vecEnd - vecStart;
    VectorNormalize(vecDir);
    ClearMultiDamage();
    pEntity->DispatchTraceAttack(info, vecDir, &tr);
    ApplyMultiDamage();
#endif
    return 0;
  }
  pEntity->DispatchTraceAttack(info, luaL_checkvector(L, 3), &luaL_checktrace(L, 4));
  return 0;
}

static int CBaseEntity_DoImpactEffect (lua_State *L) {
  luaL_checkentity(L, 1)->DoImpactEffect(luaL_checktrace(L, 2), luaL_checkint(L, 3));
  return 1;
}

static int CBaseEntity_EarPosition (lua_State *L) {
  lua_pushvector(L, luaL_checkentity(L, 1)->EarPosition());
  return 1;
}

static int CBaseEntity_EmitAmbientSound (lua_State *L) {
  float duration = luaL_optnumber(L, 6, 0);
  CBaseEntity::EmitAmbientSound(luaL_checkint(L, 1), luaL_checkvector(L, 2), luaL_checkstring(L, 3), luaL_optint(L, 4, 0), luaL_optnumber(L, 5, 0.0f), &duration);
  return 0;
}

static CBaseEntity *GetLuaEntitySoundSource( CBaseEntity *pEntity, CBaseCombatWeapon *pWeapon )
{
    CBaseEntity *pOwner = pWeapon ? pWeapon->GetOwner() : NULL;
    return pOwner ? pOwner : pEntity;
}

#ifndef CLIENT_DLL
bool HL2SB_PrecacheLuaSoundFile( const char *soundName );
#endif

static int CBaseEntity_StartLoopingSound (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity(L, 1);
  const char *name = luaL_checkstring(L, 2);
  if (!*name || s_NextLoopingSoundID == INT_MAX) {
    lua_pushinteger(L, -1);
    return 1;
  }

#ifndef CLIENT_DLL
  if (!HL2SB_PrecacheLuaSoundFile(name) && HL2SB_PrecacheOnce(name))
    CBaseEntity::PrecacheScriptSound(name);
#endif
  CPASAttenuationFilter filter(entity, ATTN_NORM);
  CSoundEnvelopeController &controller = CSoundEnvelopeController::GetController();
  CSoundPatch *patch = controller.SoundCreate(filter, entity->entindex(), CHAN_STATIC, name, ATTN_NORM);
  if (!patch) {
    lua_pushinteger(L, -1);
    return 1;
  }

  LuaLoopingSound sound;
  sound.owner.Set(entity);
  sound.patch = patch;
  controller.Play(patch, 1.0f, PITCH_NORM);
  sound.id = s_NextLoopingSoundID++;
  s_LuaLoopingSounds.AddToTail(sound);
  lua_pushinteger(L, sound.id);
  return 1;
}

static int CBaseEntity_StopLoopingSound (lua_State *L) {
  const int id = luaL_checkint(L, 2);
  for (int i = 0; i < s_LuaLoopingSounds.Count(); ++i) {
    if (s_LuaLoopingSounds[i].id == id) {
      DestroyLuaLoopingSound(i);
      break;
    }
  }
  return 0;
}

#ifdef CLIENT_DLL
bool OPGM_IsGeneratedSound( const char *pName );
#endif

static int CBaseEntity_EmitSound (lua_State *L) {
  if (HL2SB_IsEntityUserdata(L, 1)) {
	CBaseEntity *pSoundEnt = luaL_checkentity(L, 1);
	const char *pszSoundName = luaL_checkstring(L, 2);
	if ( !pszSoundName[0] )
		return 0;

	CBaseCombatWeapon *pWeapon = pSoundEnt->MyCombatWeaponPointer();
	CBaseEntity *pSoundSource = GetLuaEntitySoundSource( pSoundEnt, pWeapon );
	// A client-only entity has entindex -1, which audio treats as the local
	// player. Keep its own source slot so its sounds stay at the effect and
	// cannot replace the player's sounds on the same channel.
	const int nSoundSource = pSoundSource->GetSoundSourceIndex();
	bool bUsePredictionRules = pWeapon && pWeapon->IsPredicted();
#ifdef CLIENT_DLL
	bUsePredictionRules = bUsePredictionRules && prediction->InPrediction();
#endif

	const int nSoundLevelArg = luaL_optint(L, 3, -1);
	const int nPitchArg      = luaL_optint(L, 4, -1);
	const float flVolumeArg  = (float)luaL_optnumber(L, 5, -1.0f);
	const int nChannelArg    = luaL_optint(L, 6, -1);
	const int nFlags         = luaL_optint(L, 7, 0);
	const int nDSP           = luaL_optint(L, 8, 0);
	const bool bHasFilter = luaL_testudata( L, 9, "CRecipientFilter" ) ||
	                        luaL_testudata( L, 9, "CPASFilter" );
	lua_CRecipientFilter soundFilter;
	if ( bHasFilter )
		soundFilter.CopyFrom( luaL_checkrecipientfilter( L, 9 ) );

#ifndef CLIENT_DLL
	if ( pszSoundName[0] != '!' && pszSoundName[0] != '?' &&
	     !HL2SB_PrecacheLuaSoundFile( pszSoundName ) && HL2SB_PrecacheOnce( pszSoundName ) )
	{
		CBaseEntity::PrecacheScriptSound( pszSoundName );
		enginesound->PrecacheSound( pszSoundName, true );
	}
#endif

	// A predicted weapon uses prediction rules for its default recipient filter.
	CSoundParameters params;
	if ( CBaseEntity::GetParametersForSound( pszSoundName, params, NULL ) )
	{
		EmitSound_t emit;
		emit.m_pSoundName      = pszSoundName;
		emit.m_flVolume        = params.volume;
		emit.m_SoundLevel      = params.soundlevel;
		emit.m_nPitch          = params.pitch;
		emit.m_nChannel        = ( params.channel != CHAN_AUTO || !pWeapon ) ? params.channel : CHAN_WEAPON;
		emit.m_nFlags          = nFlags;
		emit.m_nSpecialDSP     = nDSP;

		// Leave the default attenuation for unsupported compatibility levels.
		if ( nSoundLevelArg >= 0 && nSoundLevelArg < 256 ) emit.m_SoundLevel = (soundlevel_t)nSoundLevelArg;
		if ( nPitchArg >= 0 )      emit.m_nPitch = nPitchArg;
		if ( flVolumeArg >= 0.0f ) emit.m_flVolume = flVolumeArg;
		if ( nChannelArg >= 0 )    emit.m_nChannel = nChannelArg;

		if ( !bHasFilter )
		{
			soundFilter.CopyFrom( CPASAttenuationFilter( pSoundSource, emit.m_SoundLevel ) );
			if ( bUsePredictionRules )
				soundFilter.UsePredictionRules();
		}
		if ( hl2sb_dev_msgs.GetBool() && !Q_stricmp( pSoundEnt->GetClassname(), "gmod_tool" ) )
		{
			static int soundDiagnostics = 0;
			if (soundDiagnostics++ < 3)
				Msg("[HL2SB tool sound] script=%s wave=%s entity=%d recipients=%d volume=%.2f level=%d\n",
					pszSoundName, params.soundname, nSoundSource, soundFilter.GetRecipientCount(),
					emit.m_flVolume, (int)emit.m_SoundLevel);
		}
		pSoundSource->EmitSound( soundFilter, nSoundSource, emit );
	}
	else
	{
		// HL2SB: this branch means "not a sound script", i.e. the caller is
		// expected to be naming a .wav.  A GMod script that passes a
		// sound-script name -- "HealthKit.Touch", which weapon_medkit does --
		// lands here whenever the script tables are not loaded, and then the
		// engine refuses the sound at play time with no clue as to why.  One
		// line per distinct name makes that visible; a name with neither a
		// slash nor a .wav extension has no business being a raw wave.
		if ( pszSoundName[0] != '!' && pszSoundName[0] != '?' &&
#ifdef CLIENT_DLL
		     !OPGM_IsGeneratedSound( pszSoundName ) &&
#endif
		     V_stristr( pszSoundName, ".wav" ) == NULL &&
		     V_stristr( pszSoundName, "/" ) == NULL &&
		     V_stristr( pszSoundName, "\\" ) == NULL )
		{
			char szKey[ 192 ];
			Q_snprintf( szKey, sizeof( szKey ), "emitsound-no-script:%s", pszSoundName );
			HL2SB_WarnOnce( szKey,
				"EmitSound '%s': no sound script with that name is loaded, treated as a raw wave (it will be dropped)\n",
				pszSoundName );
		}

		// Raw wave, no sound script.  Build the EmitSound_t by hand instead of
		// using CBaseEntity::EmitSound( name, time, duration ) -- that overload
		// leaves m_nChannel at CHAN_AUTO.  Everything else (volume, sound level,
		// pitch, and the attenuation filter built from the sound name) is left
		// exactly as that overload had it, so only the channel changes.
		EmitSound_t emit;
		emit.m_pSoundName      = pszSoundName;
		emit.m_bWarnOnDirectWaveReference = true;
		emit.m_nChannel        = pWeapon ? CHAN_WEAPON : CHAN_AUTO;
		emit.m_nFlags          = nFlags;
		emit.m_nSpecialDSP     = nDSP;

		// HL2SB: GMod's explicit arguments (see the top of this function).
		// Same goldsrc-space rule as the script branch above: >=256 is ignored.
		if ( nSoundLevelArg >= 0 && nSoundLevelArg < 256 ) emit.m_SoundLevel = (soundlevel_t)nSoundLevelArg;
		if ( nPitchArg >= 0 )      emit.m_nPitch = nPitchArg;
		if ( flVolumeArg >= 0.0f ) emit.m_flVolume = flVolumeArg;
		if ( nChannelArg >= 0 )    emit.m_nChannel = nChannelArg;

		if ( !bHasFilter )
		{
			soundFilter.CopyFrom( CPASAttenuationFilter( pSoundSource, emit.m_SoundLevel ) );
			if ( bUsePredictionRules )
				soundFilter.UsePredictionRules();
		}
		pSoundSource->EmitSound( soundFilter, nSoundSource, emit );
	}
	// GMod Entity:EmitSound does not return the duration. Avoid a redundant sound query.
	return 0;
  } else if (luaL_testudata(L, 1, "CRecipientFilter") || luaL_testudata(L, 1, "CPASFilter")) {
    switch(lua_type(L, 3)) {
      case LUA_TSTRING:
        {
          if (lua_gettop(L) <= 3)
            CBaseEntity::EmitSound(luaL_checkrecipientfilter(L, 1), luaL_checkint(L, 2), luaL_checkstring(L, 3));
          else {
            float duration = 0;
            CBaseEntity::EmitSound(luaL_checkrecipientfilter(L, 1), luaL_checkint(L, 2), luaL_checkstring(L, 3), &luaL_checkvector(L, 4), luaL_optnumber(L, 5, 0.0f), &duration);
            lua_pushnumber(L, duration);
            return 1;
          }
          break;
        }
      case LUA_TTABLE:
        {
          EmitSound_t ep;
		  lua_toemitsound(L, 3, ep);

          CBaseEntity::EmitSound(luaL_checkrecipientfilter(L, 1), luaL_checkint(L, 2), ep);
          break;
        }
      default:
        luaL_typerror(L, 3, "string or CRecipientFilter");
        break;
    }
  } else
    luaL_typerror(L, 1, "CBaseEntity or CRecipientFilter");
  return 0;
}

static int CBaseEntity_EndGroundContact (lua_State *L) {
  luaL_checkentity(L, 1)->EndGroundContact(luaL_checkentity(L, 2));
  return 0;
}

static int CBaseEntity_EndTouch (lua_State *L) {
  luaL_checkentity(L, 1)->EndTouch(luaL_checkentity(L, 2));
  return 0;
}

static int CBaseEntity_entindex (lua_State *L) {
  if (!lua_isnil(L, 1) && !HL2SB_IsEntityUserdata(L, 1))
    return luaL_typerror(L, 1, "Entity");
  CBaseEntity *entity = lua_isnil(L, 1) ? NULL : lua_toentity(L, 1);
  lua_pushinteger(L, entity ? entity->entindex() : 0);
  return 1;
}

static int CBaseEntity_EntityToWorldSpace (lua_State *L) {
  luaL_checkentity(L, 1)->EntityToWorldSpace(luaL_checkvector(L, 2), &luaL_checkvector(L, 3));
  return 0;
}

QAngle HL2SB_GetLuaEyeAngles( CBaseEntity *pEntity )
{
#ifdef CLIENT_DLL
  // The local Lua getter reads the same camera state that SetEyeAngles writes.
  if ( pEntity == C_BasePlayer::GetLocalPlayer() )
  {
    QAngle angles;
    engine->GetViewAngles( angles );
    return angles;
  }
#endif
  return pEntity->EyeAngles();
}

static int CBaseEntity_EyeAngles (lua_State *L) {
  lua_pushangle(L, HL2SB_GetLuaEyeAngles(luaL_checkentity(L, 1)));
  return 1;
}

static int CBaseEntity_EyePosition (lua_State *L) {
  lua_pushvector(L, luaL_checkentity(L, 1)->EyePosition());
  return 1;
}

// HL2SB GMod compat: per-call Lua FireBullets options (Callback + Inflictor).
// Published immediately before CBaseEntity::FireBullets() and consumed at the
// very top of FireBullets() onto its call stack, so recursive FireBullets()
// calls inside Callback (ricochet/penetration) or C++ FireBullets() calls
// (e.g. triggered by util.BlastDamage) never overwrite or leak callbacks.
struct HL2SB_PendingLuaBullet_t
{
  lua_State *pState;
  int nCallbackRef;
  EHANDLE hInflictor;
};

static HL2SB_PendingLuaBullet_t s_PendingLuaBullet = { NULL, LUA_NOREF, EHANDLE() };

class CHL2SB_PendingLuaBulletGuard
{
public:
  CHL2SB_PendingLuaBulletGuard( lua_State *pState, int nCallbackRef, CBaseEntity *pInflictor )
  {
    s_PendingLuaBullet.pState = pState;
    s_PendingLuaBullet.nCallbackRef = nCallbackRef;
    s_PendingLuaBullet.hInflictor = pInflictor;
  }

  ~CHL2SB_PendingLuaBulletGuard()
  {
    if ( s_PendingLuaBullet.nCallbackRef >= 0 )
    {
      lua_unref( s_PendingLuaBullet.pState, s_PendingLuaBullet.nCallbackRef );
    }
    s_PendingLuaBullet.pState = NULL;
    s_PendingLuaBullet.nCallbackRef = LUA_NOREF;
    s_PendingLuaBullet.hInflictor = NULL;
  }
};

void HL2SB_ConsumeLuaBulletOptions( lua_State **ppCallbackState, int *pnCallbackRef, EHANDLE *phInflictor )
{
  *ppCallbackState = s_PendingLuaBullet.pState;
  *pnCallbackRef = s_PendingLuaBullet.nCallbackRef;
  *phInflictor = s_PendingLuaBullet.hInflictor;
  s_PendingLuaBullet.pState = NULL;
  s_PendingLuaBullet.nCallbackRef = LUA_NOREF;
  s_PendingLuaBullet.hInflictor = NULL;
}

void HL2SB_ReleaseLuaBulletCallback( lua_State *L, int nCallbackRef )
{
  if ( nCallbackRef >= 0 )
  {
    lua_unref( L, nCallbackRef );
  }
}

// HL2SB: bound how deep a Lua FireBullets callback may re-enter itself.
// A callback is allowed to call Entity:FireBullets again (ricochet /
// penetration), but nothing limited the depth: a script that keeps firing
// bullets from its own callback recursed a few hundred levels deep, each level
// costing native + Lua stack, until the thread stack was exhausted
// (STATUS_STACK_OVERFLOW, 0xC00000FD, seen in the log write at the bottom of
// the chain).  Past the limit the nested callback is skipped and the bullet
// keeps the C++ damage/effects defaults.
static int  s_nLuaBulletCallbackDepth = 0;
static bool s_bLuaBulletCallbackDepthWarned = false;
static const int kMaxLuaBulletCallbackDepth = 8;

class CHL2SB_LuaBulletCallbackDepthGuard
{
public:
  CHL2SB_LuaBulletCallbackDepthGuard() { ++s_nLuaBulletCallbackDepth; }
  ~CHL2SB_LuaBulletCallbackDepthGuard()
  {
    if ( --s_nLuaBulletCallbackDepth <= 0 )
    {
      s_nLuaBulletCallbackDepth = 0;
      s_bLuaBulletCallbackDepthWarned = false;
    }
  }
};

void HL2SB_InvokeLuaBulletCallback(
  lua_State *L,
  int nCallbackRef,
  CBaseEntity *pAttacker,
  trace_t &tr,
  CTakeDamageInfo &dmgInfo,
  bool *pbDoDamage,
  bool *pbDoEffects )
{
  if ( L == NULL || nCallbackRef < 0 )
    return;

  if ( !lua_checkstack( L, 32 ) )
    return;

  if ( s_nLuaBulletCallbackDepth >= kMaxLuaBulletCallbackDepth )
  {
    // Warn once per runaway chain, then leave *pbDoDamage / *pbDoEffects as the
    // caller set them so the shot still resolves.
    if ( !s_bLuaBulletCallbackDepthWarned )
    {
      s_bLuaBulletCallbackDepthWarned = true;
      luasrc_LuaWarnMsgF( "[HL2SB] FireBullets Callback recursion limit (%d) reached - nested callbacks are skipped\n",
        kMaxLuaBulletCallbackDepth );
    }
    return;
  }

  CHL2SB_LuaBulletCallbackDepthGuard luaBulletCallbackDepthGuard;

  // Anchor the mutable CTakeDamageInfo userdata below the call so edits made
  // by Lua (e.g. dmgInfo:SetDamageType / SetDamage) propagate back into
  // DispatchTraceAttack, even if the callback invokes recursive FireBullets.
  const bool bHadAttacker = dmgInfo.GetAttacker() != NULL;
  const bool bHadInflictor = dmgInfo.GetInflictor() != NULL;

  lua_pushdamageinfo( L, dmgInfo );
  const int nDamageIndex = lua_gettop( L );

  lua_getref( L, nCallbackRef );
  if ( lua_isfunction( L, -1 ) )
  {
    if ( pAttacker && pAttacker->IsPlayer() )
      CBaseEntity::PushLuaInstanceSafe( L, pAttacker );
    else
      lua_pushentity( L, pAttacker );

    // GMod callbacks receive a regular TraceResult table, including for each pellet.
    lua_newtable( L );
    lua_writetraceresult( L, lua_gettop( L ), tr );
    lua_pushvalue( L, nDamageIndex );

    const int iError = luasrc_pcall_named( L, 3, 1, 0, "FireBullets", "Callback" );
    if ( iError == 0 && lua_istable( L, -1 ) )
    {
      lua_pushliteral( L, "damage" );
      lua_rawget( L, -2 );
      if ( !lua_isnil( L, -1 ) )
        *pbDoDamage = ( lua_toboolean( L, -1 ) != 0 );
      lua_pop( L, 1 );

      lua_pushliteral( L, "effects" );
      lua_rawget( L, -2 );
      if ( !lua_isnil( L, -1 ) )
        *pbDoEffects = ( lua_toboolean( L, -1 ) != 0 );
      lua_pop( L, 1 );
    }
    lua_pop( L, 1 ); // pop return value (table, nil, or error placeholder nil)
  }
  else
  {
    lua_pop( L, 1 );
  }

  dmgInfo = lua_todamageinfo( L, nDamageIndex );
  lua_pop( L, 1 ); // pop anchored CTakeDamageInfo

  if ( ( bHadAttacker && dmgInfo.GetAttacker() == NULL ) ||
       ( bHadInflictor && dmgInfo.GetInflictor() == NULL ) )
  {
#ifdef GAME_DLL
    CBaseEntity *pFallback = GetWorldEntity();
    if ( pFallback && !pFallback->IsMarkedForDeletion() )
    {
      if ( bHadAttacker && dmgInfo.GetAttacker() == NULL )
        dmgInfo.SetAttacker( pFallback );
      if ( bHadInflictor && dmgInfo.GetInflictor() == NULL )
        dmgInfo.SetInflictor( pFallback );
    }
#endif
  }
}

static int CBaseEntity_FireBullets (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  // Parse the bullet table first so any type error throws before allocating a
  // Callback registry ref or publishing TracerName/pending options.
  FireBulletsInfo_t info = lua_tofirebulletsinfo(L, 2);

  /*
  ** HL2SB GMod compat: GMod's bullet tables carry TracerName
  ** (weapon_nyangun: bullet.TracerName = "rb655_nyan_tracer"), but this engine's
  ** tracer path never looks at the bullet table -- both CBaseEntity::MakeTracer()
  ** (baseentity_shared.cpp:2257) and the server's TE_HL2MPFireBullets handler
  ** (c_te_hl2mp_shotgun_shot.cpp:101) ask the WEAPON for GetTracerType().
  **
  ** So publish it onto the firing weapon's own Lua table, where
  ** CHL2MPScriptedWeapon::GetTracerType() reads it.  Both realms run this call
  ** (the client in prediction), so each realm's weapon instance learns the name,
  ** which is also what makes the client's TE_HL2MPFireBullets path work.
  */
  // HL2SB: hand this shot's tracer name to the engine (see
  // HL2SB_SetNextBulletTracerName in baseentity_shared.h/.cpp).  Cleared first,
  // so a shot with no TracerName cannot inherit the previous shot's name.
  HL2SB_SetNextBulletTracerName( NULL );

  int nCallbackRef = LUA_NOREF;
  CBaseEntity *pInflictor = NULL;

  if (lua_istable(L, 2)) {
    lua_getfield(L, 2, "TracerName");
    if (lua_type(L, -1) == LUA_TSTRING) {
      const char *pszTracerName = lua_tostring(L, -1);

      HL2SB_SetNextBulletTracerName( pszTracerName );

#ifdef CLIENT_DLL
      const char *pszRealm = "client";
#else
      const char *pszRealm = "server";
#endif

      CBaseCombatWeapon *pWeapon = NULL;
      CBasePlayer *pOwner = ToBasePlayer(pEntity);
      if (pOwner != NULL)
        pWeapon = pOwner->GetActiveWeapon();

      if (pWeapon != NULL && pWeapon->m_nTableReference >= 0) {
        bool bPublished = false;

        lua_getref(L, pWeapon->m_nTableReference);
        if (lua_istable(L, -1)) {
          lua_getfield(L, -1, "Primary");
          if (lua_istable(L, -1)) {
            lua_pushstring(L, pszTracerName);
            lua_setfield(L, -2, "TracerName");
            bPublished = true;
          }
          lua_pop(L, 1);
        }
        lua_pop(L, 1);

        /*
        ** HL2SB diagnostic (AGENTS.md 9.7): one line per realm, so the log says
        ** WHICH realm learned bullet.TracerName.  The client's copy is the one
        ** that matters -- C_TEHL2MPFireBullets::CreateEffects() draws the tracer
        ** on the client and needs the name there -- and it only exists if this
        ** realm ran the Lua FireBullets() itself, i.e. if the shot was predicted
        ** here (a ported SWEP gates that on IsFirstTimePredicted()).  A missing
        ** "client" line = the rainbow tracer had no name to draw with.
        */
        if (hl2sb_dev_msgs.GetBool()) {
          if (bPublished) {
            // Keyed by weapon class: with one key for everything, a shot fired
            // with another weapon in hand hid the interesting line (measured).
            char szKey[160];
            Q_snprintf(szKey, sizeof(szKey), "firebullets-tracername-ok:%s", pWeapon->GetClassname());
            HL2SB_WarnOnce(szKey,
              "FireBullets: %s learned TracerName '%s' for '%s'\n",
              pszRealm, pszTracerName, pWeapon->GetClassname());
          } else {
            HL2SB_WarnOnce("firebullets-tracername-noprimary",
              "FireBullets: %s could not publish TracerName '%s' on '%s' (no Primary subtable)\n",
              pszRealm, pszTracerName, pWeapon->GetClassname());
          }
        }
      } else if (hl2sb_dev_msgs.GetBool()) {
        HL2SB_WarnOnce("firebullets-tracername-skip",
          "FireBullets: %s could not publish TracerName '%s' (weapon=%s, lua table ref=%d)\n",
          pszRealm, pszTracerName,
          (pWeapon != NULL) ? pWeapon->GetClassname() : "none",
          (pWeapon != NULL) ? (int)pWeapon->m_nTableReference : -1000);
      }
    }
    lua_pop(L, 1);

    lua_getfield(L, 2, "Callback");
    if (lua_isfunction(L, -1))
      nCallbackRef = luaL_ref(L, LUA_REGISTRYINDEX);
    else
      lua_pop(L, 1);

    lua_getfield(L, 2, "Inflictor");
    if (!lua_isnil(L, -1))
      pInflictor = lua_toentity(L, -1);
    lua_pop(L, 1);
  }

  CHL2SB_PendingLuaBulletGuard pendingBullet(L, nCallbackRef, pInflictor);
  pEntity->FireBullets(info);
  return 0;
}

static int CBaseEntity_FirstMoveChild (lua_State *L) {
  lua_pushentity(L, luaL_checkentity(L, 1)->FirstMoveChild());
  return 1;
}

static int CBaseEntity_GetChildren (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  lua_newtable(L);
  int index = 1;
  for (CBaseEntity *pChild = pEntity->FirstMoveChild(); pChild != NULL; pChild = pChild->NextMovePeer()) {
    CBaseEntity::PushLuaInstanceSafe(L, pChild);
    lua_rawseti(L, -2, index++);
  }
  return 1;
}

static int CBaseEntity_FollowEntity (lua_State *L) {
  luaL_checkentity(L, 1)->FollowEntity(luaL_checkentity(L, 2), luaL_checkboolean(L, 3));
  return 0;
}

static int CBaseEntity_GenderExpandString (lua_State *L) {
  char out[128];
  out[0] = '\0';
  luaL_checkentity(L, 1)->GenderExpandString(luaL_checkstring(L, 2), out, sizeof( out ));
  lua_pushstring(L, out);
  return 1;
}

static int CBaseEntity_GetAbsAngles (lua_State *L) {
  QAngle v = luaL_checkentity(L, 1)->GetAbsAngles();
  lua_pushangle(L, v);
  return 1;
}

static int CBaseEntity_GetAbsOrigin (lua_State *L) {
  Vector v = luaL_checkentity(L, 1)->GetAbsOrigin();
  lua_pushvector(L, v);
  return 1;
}

static int CBaseEntity_GetAbsVelocity (lua_State *L) {
  // GMod exposes the local velocity through this historical API name.
  Vector v = luaL_checkentity(L, 1)->GetLocalVelocity();
  lua_pushvector(L, v);
  return 1;
}

static int CBaseEntity_GetAnimTime (lua_State *L) {
  lua_pushnumber(L, luaL_checkentity(L, 1)->GetAnimTime());
  return 1;
}

static int CBaseEntity_GetBaseAnimating (lua_State *L) {
  lua_pushanimating(L, luaL_checkentity(L, 1)->GetBaseAnimating());
  return 1;
}

static int CBaseEntity_MuzzleFlash (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  if ( CBaseCombatCharacter *pCharacter = pEntity->MyCombatCharacterPointer() )
    pCharacter->DoMuzzleFlash();
  return 0;
}

static int CBaseEntity_SetAnimation (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  if ( CBasePlayer *pPlayer = ToBasePlayer( pEntity ) )
    pPlayer->SetAnimation( (PLAYER_ANIM)luaL_checkint( L, 2 ) );
  return 0;
}

static int CBaseEntity_LookupBone (lua_State *L) {
  CBaseEntity *pEntity = lua_toentity( L, 1 );
  CBaseAnimating *pAnimating = pEntity ? pEntity->GetBaseAnimating() : NULL;
  if ( pAnimating == NULL )
    return 0;
  const int iBone = pAnimating->LookupBone( luaL_checkstring( L, 2 ) );
  if ( iBone < 0 )
    return 0;
  lua_pushinteger( L, iBone );
  return 1;
}

static int CBaseEntity_GetBaseEntity (lua_State *L) {
  lua_pushentity(L, luaL_checkentity(L, 1)->GetBaseEntity());
  return 1;
}

static int CBaseEntity_GetBaseVelocity (lua_State *L) {
  Vector v = luaL_checkentity(L, 1)->GetBaseVelocity();
  lua_pushvector(L, v);
  return 1;
}

static int CBaseEntity_GetCheckUntouch (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->GetCheckUntouch());
  return 1;
}

static int CBaseEntity_GetClassname (lua_State *L) {
  lua_pushstring(L, luaL_checkentity(L, 1)->GetClassname());
  return 1;
}

static int CBaseEntity_GetCollisionGroup (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->GetCollisionGroup());
  return 1;
}

static int CBaseEntity_GetDataObject (lua_State *L) {
  luaL_checkentity(L, 1)->GetDataObject(luaL_checkint(L, 2));
  return 0;
}

static int CBaseEntity_GetDebugName (lua_State *L) {
  lua_pushstring(L, luaL_checkentity(L, 1)->GetDebugName());
  return 1;
}

static int CBaseEntity_GetDLLType (lua_State *L) {
  lua_pushstring(L, CBaseEntity::GetDLLType());
  return 1;
}

static int CBaseEntity_GetEffectEntity (lua_State *L) {
  lua_pushentity(L, luaL_checkentity(L, 1)->GetEffectEntity());
  return 1;
}

static int CBaseEntity_GetEffects (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->GetEffects());
  return 1;
}

static int CBaseEntity_GetEFlags (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->GetEFlags());
  return 1;
}

static int CBaseEntity_GetElasticity (lua_State *L) {
  lua_pushnumber(L, luaL_checkentity(L, 1)->GetElasticity());
  return 1;
}

static int CBaseEntity_GetFirstThinkTick (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->GetFirstThinkTick());
  return 1;
}

#ifndef CLIENT_DLL
static int CBaseEntity_GetPhysicsAttacker (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity(L, 1);
  lua_pushentity(L, HL2SB_GetPhysicsAttacker(entity, (float)luaL_optnumber(L, 2, 1.0)));
  return 1;
}

static int CBaseEntity_IsPlayerHolding (lua_State *L) {
  IPhysicsObject *phys = luaL_checkentity(L, 1)->VPhysicsGetObject();
  lua_pushboolean(L, phys && (phys->GetGameFlags() & FVPHYSICS_PLAYER_HELD));
  return 1;
}
#endif

static int CBaseEntity_GetFlags (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->GetFlags());
  return 1;
}

static int CBaseEntity_GetFollowedEntity (lua_State *L) {
  lua_pushentity(L, luaL_checkentity(L, 1)->GetFollowedEntity());
  return 1;
}

static int CBaseEntity_GetGravity (lua_State *L) {
  lua_pushnumber(L, luaL_checkentity(L, 1)->GetGravity());
  return 1;
}

static int CBaseEntity_GetGroundChangeTime (lua_State *L) {
  lua_pushnumber(L, luaL_checkentity(L, 1)->GetGroundChangeTime());
  return 1;
}

static int CBaseEntity_GetGroundEntity (lua_State *L) {
  lua_pushentity(L, luaL_checkentity(L, 1)->GetGroundEntity());
  return 1;
}

static int CBaseEntity_GetHealth (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity(L, 1);
#ifdef CLIENT_DLL
  if (!entity->IsPlayer() && !dynamic_cast<C_PhysPropClientside *>(entity)) {
    lua_pushinteger(L, entity->m_iHealth);
    return 1;
  }
#endif
  lua_pushinteger(L, entity->GetHealth());
  return 1;
}

// HL2SB GMod compat: Entity:Health(), GMod's spelling of GetHealth().
//
// GMod's stock sent_ball.lua:161 does
//     local health = activator:Health()
//     activator:SetHealth( health + 5 )
// when the ball is eaten.  This fork only registered GetHealth/SetHealth, so
// the read raised "attempt to call a nil value (method 'Health')" and the free
// health (and everything after it in ENT:Use) never happened.  GMod has both
// spellings; this keeps the alias on both realms where GetHealth already is.
static int CBaseEntity_Health (lua_State *L) {
  return CBaseEntity_GetHealth( L );
}

//-----------------------------------------------------------------------------
// HL2SB GMod compat: Entity:GetInternalVariable( name ).
//
// GMod reads one of an entity's declared datamap fields by name and hands back
// its value.  weapon_medkit's CanHeal() is the caller that matters here:
//
//     local takedamage = ent:GetInternalVariable( "m_takedamage" )
//     -- Don't heal turrets and helicopters
//     return takedamage == nil or takedamage == DAMAGE_YES   -- 2
//
// CanHeal runs on every heal attempt, and the trace entity is only NULL when the
// trace hit nothing -- so healing a live player or NPC reached this call with no
// binding and threw "attempt to call a nil value (method 'GetInternalVariable')",
// which the heal path swallowed (DoHeal's pcall-free caller just aborted).
//
// The walk is the one CBaseEntity::GetKeyValue / ParseKeyValue already uses:
// GetDataDescMap() and then the baseMap chain.  An unknown name yields nil, which
// is exactly the "not a damageable entity" answer the script asks for, and a
// field the Lua side cannot represent (array, embedded class, function pointer)
// yields nil rather than a wrong number.
//-----------------------------------------------------------------------------
#if defined( CLIENT_DLL )
static bool HL2SB_PushClientFieldFallback (lua_State *L, CBaseEntity *pEntity, const char *pszName);
#endif

static int CBaseEntity_GetInternalVariable (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);

  for ( datamap_t *pMap = pEntity->GetDataDescMap(); pMap != NULL; pMap = pMap->baseMap )
  {
    for ( int i = 0; i < pMap->dataNumFields; ++i )
    {
      typedescription_t &desc = pMap->dataDesc[i];

      // GMod answers a lookup by the datamap member name OR by the keyvalue
      // name (typedescription_t::externalName, the DEFINE_KEYFIELD string).
      // Doors are the caller that needs the external names: the interactive
      // doors addon reads "opendir", "distance", "spawnpos", "noise1" and
      // "closesound" -- all keyvalue names that no member is called -- and
      // func_door setup multiplies the spawnpos answer, so nil there is a
      // script error, not a graceful default.
      bool bNameMatch =
        ( desc.externalName != NULL && Q_stricmp( desc.externalName, pszName ) == 0 ) ||
        ( desc.fieldName != NULL && Q_stricmp( desc.fieldName, pszName ) == 0 );

      if ( !bNameMatch )
        continue;

      if ( desc.flags & FTYPEDESC_PTR )
      {
        lua_pushnil(L);
        return 1;
      }

      const char *pField = (const char *)pEntity + desc.fieldOffset[0];

      // A single scalar, vector or engine string can be handed to Lua.  Arrays
      // (fieldSize > 1) and everything else cannot, so answer nil.
      switch ( desc.fieldType )
      {
        case FIELD_BOOLEAN:
          lua_pushboolean(L, *reinterpret_cast<const bool *>(pField) != 0);
          return 1;

        case FIELD_CHARACTER:
          lua_pushinteger(L, *reinterpret_cast<const char *>(pField));
          return 1;

        case FIELD_SHORT:
          lua_pushinteger(L, *reinterpret_cast<const short *>(pField));
          return 1;

        case FIELD_INTEGER:
        case FIELD_TICK:
        case FIELD_MODELINDEX:
        case FIELD_MATERIALINDEX:
          if ( desc.fieldSize != 1 )
            break;
          lua_pushinteger(L, *reinterpret_cast<const int *>(pField));
          return 1;

        case FIELD_INTEGER64:
          if ( desc.fieldSize != 1 )
            break;
          lua_pushinteger(L, (lua_Integer)*reinterpret_cast<const int64 *>(pField));
          return 1;

        case FIELD_FLOAT:
        case FIELD_TIME:
          if ( desc.fieldSize != 1 )
            break;
          lua_pushnumber(L, *reinterpret_cast<const float *>(pField));
          return 1;

        case FIELD_VECTOR:
        case FIELD_POSITION_VECTOR:
          lua_pushvector(L, *reinterpret_cast<const Vector *>(pField));
          return 1;

        case FIELD_COLOR32: {
          const color32 &color = *reinterpret_cast<const color32 *>(pField);
          lua_pushfstring(L, "%d %d %d %d", color.r, color.g, color.b, color.a);
          return 1;
        }

        case FIELD_STRING:
        case FIELD_MODELNAME:
        case FIELD_SOUNDNAME:
          lua_pushstring(L, STRING( *reinterpret_cast<const string_t *>(pField) ));
          return 1;

        case FIELD_EHANDLE:
          CBaseEntity::PushLuaInstanceSafe(L, reinterpret_cast<const CHandle<CBaseEntity> *>(pField)->Get());
          return 1;

        default:
          break;
      }

      lua_pushnil(L);
      return 1;
    }
  }

#if defined( CLIENT_DLL )
  // No data description had it: the client may still answer it from its own
  // accessors (defined further down, next to GetSaveTable).
  if ( HL2SB_PushClientFieldFallback( L, pEntity, pszName ) )
    return 1;
#endif

  lua_pushnil(L);
  return 1;
}

static int CBaseEntity_GetKeyValue (lua_State *L) {
  char szValue[256];
  szValue[0] = '\0';
  lua_pushboolean(L, luaL_checkentity(L, 1)->GetKeyValue(luaL_checkstring(L, 2), szValue, sizeof( szValue )));
  lua_pushstring(L, szValue);
  return 2;
}

static int CBaseEntity_GetLastThink (lua_State *L) {
  lua_pushnumber(L, luaL_checkentity(L, 1)->GetLastThink(luaL_optstring(L, 2, 0)));
  return 1;
}

static int CBaseEntity_GetLastThinkTick (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->GetLastThinkTick(luaL_checkstring(L, 2)));
  return 1;
}

static int CBaseEntity_GetLocalAngles (lua_State *L) {
  // Create an angle object, then push a copy of the angle
  QAngle dst;
  VectorCopy(luaL_checkentity(L, 1)->GetLocalAngles(), dst);
  lua_pushangle(L, dst);
  return 1;
}

static int CBaseEntity_GetLocalAngularVelocity (lua_State *L) {
  QAngle v = luaL_checkentity(L, 1)->GetLocalAngularVelocity();
  lua_pushangle(L, v);
  return 1;
}

static int CBaseEntity_GetLocalOrigin (lua_State *L) {
  Vector v = luaL_checkentity(L, 1)->GetLocalOrigin();
  lua_pushvector(L, v);
  return 1;
}

static int CBaseEntity_GetLocalVelocity (lua_State *L) {
  Vector v = luaL_checkentity(L, 1)->GetLocalVelocity();
  lua_pushvector(L, v);
  return 1;
}

static int CBaseEntity_GetMaxHealth (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->GetMaxHealth());
  return 1;
}

#ifndef CLIENT_DLL
static int CBaseEntity_GetWorkshopID (lua_State *L) {
  (void)L;
  return 0;
}
#endif

static int CBaseEntity_GetModelIndex (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->GetModelIndex());
  return 1;
}

static int CBaseEntity_GetModelName (lua_State *L) {
  lua_pushstring(L, STRING( luaL_checkentity(L, 1)->GetModelName() ));
  return 1;
}

// HL2SB GMod compat: Entity:GetClass() and Entity:GetModel().
//
// GMod's names for what this fork only ever exposed as GetClassname() and
// GetModelName(), and NOTHING in the tree defined them -- neither the engine nor
// a game-Lua shim.  They sit on SCP-096's hottest paths:
//
//     if v:GetClass() == "func_door" then        -- init.lua:270, every chase frame
//     if v:GetClass() == "prop_physics" then     -- init.lua:835
//     if v:GetClass() == "func_breakable" then   -- init.lua:878
//     if ent:GetModel() == v and ...             -- init.lua:162
//     door:SetModel( v:GetModel() )              -- init.lua:314
//
// and they were unreachable before only because ents.FindInSphere() came back
// empty (its flag mask, fixed separately): an empty loop hides a nil method.
static int CBaseEntity_GetClass (lua_State *L) {
  CBaseEntity *entity = OPGM_CheckEntityReceiver( L );
  const char *pszClass = entity->GetClassname();
#ifdef CLIENT_DLL
  // Lua sees the Win64 RTTI name for local ragdolls, not their save/restore key.
  if ( pszClass && Q_strcmp( pszClass, "client_ragdoll" ) == 0 && dynamic_cast<C_ClientRagdoll *>( entity ) )
    pszClass = "class C_ClientRagdoll";
#endif
  if ( pszClass == NULL )
    pszClass = "";
  if ( Q_strcmp( pszClass, "prop_vehicle_jeep_old" ) == 0 )
    pszClass = "prop_vehicle_jeep";
  else if ( Q_strncmp( pszClass, "ai_", 3 ) == 0 )
    pszClass += 3;
  lua_pushstring( L, pszClass );
  return 1;
}

//-----------------------------------------------------------------------------
// HL2SB GMod compat: Entity:SetNotSolid( notSolid ).
//
// The minecraft addon toggles collision on signs and special blocks through it
// (entities/minecraft_block/init.lua:91, minecraft_sign, waterized).  "Restore"
// answers SOLID_VPHYSICS because that is what every consumer of this fork's
// addon set in their own Initialize.
//-----------------------------------------------------------------------------
static int CBaseEntity_SetNotSolid (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  // GMod's SetNotSolid toggles the FSOLID_NOT_SOLID solid flag, it does not
  // swap the solid type: GetSolid() keeps answering SOLID_VPHYSICS (or
  // whatever the entity was) after SetNotSolid(true), and SetNotSolid(false)
  // restores collision without forcing any particular type.  The old
  // SOLID_NONE/SOLID_VPHYSICS swap here made GetSolid() lie about the
  // entity's type after a round trip.
  int nSolidFlags = pEntity->GetSolidFlags();
  if ( lua_toboolean(L, 2) )
    nSolidFlags |= FSOLID_NOT_SOLID;
  else
    nSolidFlags &= ~FSOLID_NOT_SOLID;
  pEntity->SetSolidFlags( nSolidFlags );
  return 0;
}

static int CBaseEntity_GetModel (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  CBaseCombatWeapon *pWeapon = pEntity->MyCombatWeaponPointer();
  const char *pszModelName = pWeapon ? pWeapon->GetWorldModel() : STRING( pEntity->GetModelName() );
#ifdef CLIENT_DLL
  // The client can receive the model index before its name.
  if ( !pWeapon && ( !pszModelName || !*pszModelName ) )
  {
    const model_t *pModel = pEntity->GetModel();
    if ( pModel )
      pszModelName = modelinfo->GetModelName( pModel );
  }
#endif
  // An empty string is truthy in Lua. Model-less entities return no values
  // so Initialize can choose a default model. Weapons always return a string.
  if ( !pWeapon && ( !pszModelName || !*pszModelName ) )
    return 0;
  char normalizedModelName[512];
  Q_strncpy( normalizedModelName, pszModelName ? pszModelName : "", sizeof( normalizedModelName ) );
#ifdef CLIENT_DLL
  // SetModel stores an explicit Lua name, including the caller's separators.
  if ( pWeapon || pEntity->GetModelName() == NULL_STRING )
#endif
    Q_FixSlashes( normalizedModelName, '/' );
  Q_strlower( normalizedModelName );
  lua_pushstring(L, normalizedModelName);
  return 1;
}

#ifdef CLIENT_DLL
static int OPGM_SnatchModelInstance( lua_State *L )
{
  CBaseEntity *pTarget = luaL_checkentity( L, 1 );
  CBaseEntity *pSource = luaL_checkentity( L, 2 );
  lua_pushboolean( L, pSource->SnatchModelInstance( pTarget ) );
  return 1;
}
#endif

static int CBaseEntity_GetMoveParent (lua_State *L) {
  lua_pushentity(L, luaL_checkentity(L, 1)->GetMoveParent());
  return 1;
}

static int CBaseEntity_GetModelRenderBounds (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity(L, 1);
  const model_t *model = entity->GetModel();
  Vector mins(0, 0, 0), maxs(0, 0, 0);
  if (model && modelinfo) modelinfo->GetModelRenderBounds(model, mins, maxs);
  lua_pushvector(L, mins);
  lua_pushvector(L, maxs);
  return 2;
}

static int CBaseEntity_GetMoveCollide (lua_State *L) {
  lua_pushinteger( L, luaL_checkentity( L, 1 )->GetMoveCollide() );
  return 1;
}

static int CBaseEntity_GetMoveType (lua_State *L) {
  lua_pushinteger(L, (MoveType_t)luaL_checkentity(L, 1)->GetMoveType());
  return 1;
}

static int CBaseEntity_GetOwnerEntity (lua_State *L) {
  // HL2SB (2026-10-19): same contract as GetOwner() above -- nil when there is
  // no owner, never the NULL sentinel.
  CBaseEntity *pOwner = luaL_checkentity( L, 1 )->GetOwnerEntity();
  if ( pOwner == NULL )
    lua_pushnil( L );
  else
    lua_pushentity( L, pOwner );
  return 1;
}

static int CBaseEntity_GetParametersForSound (lua_State *L) {
  CSoundParameters params;
  lua_pushboolean(L, CBaseEntity::GetParametersForSound(luaL_checkstring(L, 1), params, luaL_optstring(L, 2, NULL)));
  lua_pushsoundparameters(L, params);
  return 2;
}

static int CBaseEntity_GetPredictionPlayer (lua_State *L) {
  lua_pushplayer(L, CBaseEntity::GetPredictionPlayer());
  return 1;
}

static int CBaseEntity_GetPredictionRandomSeed (lua_State *L) {
  lua_pushinteger(L, CBaseEntity::GetPredictionRandomSeed());
  return 1;
}

/* HL2SB: GMod's Entity:GetRangeTo( target ) -- the target being either another
** entity or a world position -- returns the distance between the two.  This
** engine only ever had INextBot::GetRangeTo, and GMod addons use the entity
** method freely: SCP-096's nextbot drives its target tracking and its melee
** ranges with self:GetRangeTo( pos ), so without this binding every one of
** those lines raised "attempt to call a nil value (method 'GetRangeTo')".
**
** The second argument has to be read with lua_toentity(), not luaL_optentity():
** the latter calls luaL_checkentity() for anything that is neither none nor nil,
** so a Vector argument -- which is the common case -- would raise a bogus
** "CBaseEntity expected" error instead of being used as the position. */
static int CBaseEntity_GetRangeTo (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  CBaseEntity *pTarget = lua_toentity(L, 2);
  Vector vTarget = (pTarget != NULL) ? pTarget->GetAbsOrigin() : luaL_checkvector(L, 2);

  lua_pushnumber(L, pEntity->GetAbsOrigin().DistTo(vTarget));
  return 1;
}

// Only the table belongs to this entity. A recycled slot may now hold a
// different Lua object, so never unref a slot that failed the type check.
void HL2SB_PushEntityInstanceTable( lua_State *L, CBaseEntity *pEntity )
{
  if ( pEntity->m_nTableReference > 0 )
  {
    lua_getref( L, pEntity->m_nTableReference );
    if ( lua_istable( L, -1 ) )
      return;
    lua_pop( L, 1 );
  }

  lua_newtable( L );
  lua_pushvalue( L, -1 );
  pEntity->m_nTableReference = luaL_ref( L, LUA_REGISTRYINDEX );
}

static int CBaseEntity_GetRefTable (lua_State *L) {
  if (lua_isnoneornil(L, 1)) return 0;
  bool isEntity = false;
  if (lua_type(L, 1) == LUA_TUSERDATA && lua_getmetatable(L, 1)) {
    lua_pushliteral(L, "MetaID");
    lua_rawget(L, -2);
    isEntity = lua_isnumber(L, -1) && lua_tointeger(L, -1) == 9;
    lua_pop(L, 2);
  }
  if (!isEntity) return luaL_argerror(L, 1, "Entity expected");
  CBaseEntity *pEntity = lua_toentity(L, 1);
  if (!pEntity) return 0;
  HL2SB_PushEntityInstanceTable( L, pEntity );
  return 1;
}

static int CBaseEntity_SetTable(lua_State *L)
{
  CBaseEntity *entity = luaL_checkentity(L, 1);
  luaL_checktype(L, 2, LUA_TTABLE);
  lua_pushvalue(L, 2);
  int reference = luaL_ref(L, LUA_REGISTRYINDEX);
  if ( entity->m_nTableReference > 0 && entity->m_nTableReference != reference && lua_isrefvalid( L, entity->m_nTableReference ) )
    luaL_unref( L, LUA_REGISTRYINDEX, entity->m_nTableReference );
  entity->m_nTableReference = reference;
  lua_pushvalue(L, 1);
  lua_setfield(L, 2, "Entity");
  return 0;
}

// Keep angle callbacks in the realm registry so replacing an entity's Lua
// table does not discard them. The entity destructor removes its entry.
#ifndef CLIENT_DLL
static char s_AngleCallbackRegistryKey;
static char s_OPGMPhysicsCallbackRegistryKey;

static void *OPGM_ServerCallbackRegistryKey( const char *event )
{
  if ( !Q_strcmp( event, "OnAngleChange" ) )
    return &s_AngleCallbackRegistryKey;
  if ( !Q_strcmp( event, "PhysicsCollide" ) )
    return &s_OPGMPhysicsCallbackRegistryKey;
  return NULL;
}

static bool OPGM_PushCallbackRegistry( lua_State *L, void *key, bool create )
{
  if ( !key )
    return false;
  lua_pushlightuserdata( L, key );
  lua_rawget( L, LUA_REGISTRYINDEX );
  if ( lua_istable( L, -1 ) )
    return true;
  lua_pop( L, 1 );
  if ( !create )
    return false;

  lua_newtable( L );
  lua_pushlightuserdata( L, key );
  lua_pushvalue( L, -2 );
  lua_rawset( L, LUA_REGISTRYINDEX );
  return true;
}

static bool OPGM_PushServerCallbacks( lua_State *L, CBaseEntity *entity, void *key, bool create )
{
  if ( !OPGM_PushCallbackRegistry( L, key, create ) )
    return false;
  lua_pushlightuserdata( L, entity );
  lua_rawget( L, -2 );
  if ( !lua_istable( L, -1 ) && create )
  {
    lua_pop( L, 1 );
    lua_newtable( L );
    lua_pushlightuserdata( L, entity );
    lua_pushvalue( L, -2 );
    lua_rawset( L, -4 );
  }
  lua_remove( L, -2 );
  if ( lua_istable( L, -1 ) )
    return true;
  lua_pop( L, 1 );
  return false;
}

static int CBaseEntity_AddCallback( lua_State *L )
{
  CBaseEntity *entity = luaL_checkentity( L, 1 );
  const char *event = luaL_checkstring( L, 2 );
  if ( !lua_isfunction( L, 3 ) || !OPGM_PushServerCallbacks( L, entity, OPGM_ServerCallbackRegistryKey( event ), true ) )
    return 0;

  lua_rawgeti( L, -1, -1 );  // Next ID. Callback IDs start at zero.
  const int id = lua_tointeger( L, -1 );
  lua_pop( L, 1 );
  lua_pushinteger( L, id + 1 );
  lua_rawseti( L, -2, -1 );
  lua_pushvalue( L, 3 );
  lua_rawseti( L, -2, id );
  lua_pushinteger( L, id );
  return 1;
}

static int OPGM_EntityGetCallbacks( lua_State *L )
{
  CBaseEntity *entity = luaL_checkentity( L, 1 );
  const char *event = luaL_checkstring( L, 2 );
  lua_newtable( L );
  const int result = lua_gettop( L );
  if ( !OPGM_PushServerCallbacks( L, entity, OPGM_ServerCallbackRegistryKey( event ), false ) )
    return 1;

  lua_pushnil( L );
  while ( lua_next( L, -2 ) )
  {
    if ( lua_isfunction( L, -1 ) )
    {
      lua_pushvalue( L, -2 );
      lua_pushvalue( L, -2 );
      lua_rawset( L, result );
    }
    lua_pop( L, 1 );
  }
  lua_pop( L, 1 );
  return 1;
}

static int OPGM_EntityRemoveCallback( lua_State *L )
{
  CBaseEntity *entity = luaL_checkentity( L, 1 );
  const char *event = luaL_checkstring( L, 2 );
  const double id = luaL_checknumber( L, 3 );
  if ( !( id >= 0.0 && id < 2147483648.0 ) ||
       !OPGM_PushServerCallbacks( L, entity, OPGM_ServerCallbackRegistryKey( event ), false ) )
    return 0;

  lua_pushnil( L );
  lua_rawseti( L, -2, (int)id );
  return 0;
}

void HL2SB_EntityClearAngleCallbacks( CBaseEntity *entity )
{
  if ( !L )
    return;
  void *const keys[] = { &s_AngleCallbackRegistryKey, &s_OPGMPhysicsCallbackRegistryKey };
  for ( int i = 0; i < ARRAYSIZE( keys ); ++i )
  {
    if ( !OPGM_PushCallbackRegistry( L, keys[i], false ) )
      continue;
    lua_pushlightuserdata( L, entity );
    lua_pushnil( L );
    lua_rawset( L, -3 );
    lua_pop( L, 1 );
  }
}

bool OPGM_HasPhysicsCollisionCallbacks( CBaseEntity *entity )
{
  if ( !OPGM_PushServerCallbacks( L, entity, &s_OPGMPhysicsCallbackRegistryKey, false ) )
    return false;
  lua_pop( L, 1 );
  return true;
}

static void OPGM_RunServerCallbacks( CBaseEntity *entity, void *key, const char *event, int dataIndex )
{
  if ( !L || !ThreadInMainThread() || !lua_checkstack( L, 8 ) ||
       !OPGM_PushServerCallbacks( L, entity, key, false ) )
    return;

  const int callbacks = lua_gettop( L );
  EHANDLE handle = entity;
  // Source visits the live list, including callbacks appended during dispatch.
  for ( int id = 0; handle.Get() == entity; ++id )
  {
    lua_rawgeti( L, callbacks, -1 );
    const int nextID = lua_tointeger( L, -1 );
    lua_pop( L, 1 );
    if ( id >= nextID )
      break;

    lua_rawgeti( L, callbacks, id );
    if ( !lua_isfunction( L, -1 ) )
    {
      lua_pop( L, 1 );
      continue;
    }
    CBaseEntity::PushLuaInstanceSafe( L, entity );
    if ( dataIndex )
      lua_pushvalue( L, dataIndex );
    else
      lua_pushangle( L, entity->GetLocalAngles() );
    luasrc_pcall_named( L, 2, 0, 0, "Entity callback", event );
    lua_settop( L, callbacks );
  }
  lua_settop( L, callbacks - 1 );
}

void HL2SB_EntityOnAngleChange( CBaseEntity *entity )
{
  OPGM_RunServerCallbacks( entity, &s_AngleCallbackRegistryKey, "OnAngleChange", 0 );
}

void OPGM_RunPhysicsCollisionCallbacks( CBaseEntity *entity, int dataIndex )
{
  OPGM_RunServerCallbacks( entity, &s_OPGMPhysicsCallbackRegistryKey, "PhysicsCollide", dataIndex );
}
#endif

static int CBaseEntity_SetEntity(lua_State *L)
{
  CBaseEntity *entity = luaL_checkentity(L, 1);
  const char *field = luaL_checkstring(L, 2);
  CBaseEntity *target = lua_toentity(L, 3);
#ifndef CLIENT_DLL
  CRopeKeyframe *rope = dynamic_cast<CRopeKeyframe *>(entity);
  if (rope) {
    if (!Q_stricmp(field, "StartEntity")) rope->SetLuaEndpoint(true, target);
    else if (!Q_stricmp(field, "EndEntity")) rope->SetLuaEndpoint(false, target);
  }
#endif
  return 0;
}

#ifndef CLIENT_DLL
static int CBaseEntity_SetPhysConstraintObjects(lua_State *L)
{
  CBaseEntity *entity = luaL_checkentity(L, 1);
  if (entity->IsMarkedForDeletion())
    return 0;

  IPhysicsObject *first = luaL_checkphysicsobject(L, 2);
  IPhysicsObject *second = luaL_checkphysicsobject(L, 3);
  HL2SB_SetPhysConstraintObjects(entity, first, second);
  return 0;
}
#endif

#ifdef CLIENT_DLL
extern bool PhysIsInCallback();
#endif

static int CBaseEntity_StartMotionController(lua_State *L)
{
  CBaseEntity *entity = luaL_checkentity(L, 1);
  if (PhysIsInCallback()) return luaL_error(L, "Cannot start a motion controller during a physics callback");
  OPGM_StartMotionController(entity);
  return 0;
}

static int CBaseEntity_StopMotionController(lua_State *L)
{
  CBaseEntity *entity = luaL_checkentity(L, 1);
  if (PhysIsInCallback()) return luaL_error(L, "Cannot stop a motion controller during a physics callback");
  OPGM_StopMotionController(entity);
  return 0;
}

static int CBaseEntity_AddToMotionController(lua_State *L)
{
  CBaseEntity *entity = luaL_checkentity(L, 1);
  IPhysicsObject *object = luaL_checkphysicsobject(L, 2);
  if (PhysIsInCallback()) return luaL_error(L, "Cannot change a motion controller during a physics callback");
  OPGM_EditMotionController(entity, object, true);
  return 0;
}

static int CBaseEntity_RemoveFromMotionController(lua_State *L)
{
  CBaseEntity *entity = luaL_checkentity(L, 1);
  IPhysicsObject *object = luaL_checkphysicsobject(L, 2);
  if (PhysIsInCallback()) return luaL_error(L, "Cannot change a motion controller during a physics callback");
  OPGM_EditMotionController(entity, object, false);
  return 0;
}

static int Lua_SetPhysConstraintSystem(lua_State *L)
{
#ifndef CLIENT_DLL
  HL2SB_SetPhysConstraintSystem(lua_toentity(L, 1));
#endif
  return 0;
}

static int CBaseEntity_GetSimulatingPlayer (lua_State *L) {
  lua_pushplayer(L, luaL_checkentity(L, 1)->GetSimulatingPlayer());
  return 1;
}

static int CBaseEntity_GetSimulationTime (lua_State *L) {
  lua_pushnumber(L, luaL_checkentity(L, 1)->GetSimulationTime());
  return 1;
}

static int CBaseEntity_GetSolid (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->GetSolid());
  return 1;
}

static int CBaseEntity_GetSolidFlags (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->GetSolidFlags());
  return 1;
}

// HL2SB GMod compat: Entity:GetViewEntity() -- the entity the player is
// seeing through when a camera entity overrides their eyes. GMod falls back to
// the player itself when no view override is available.
static int CBaseEntity_GetViewEntity (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
#ifdef CLIENT_DLL
  C_BasePlayer *pLocal = C_BasePlayer::GetLocalPlayer();
  if ( pLocal != NULL && pEntity == pLocal )
  {
      CBaseEntity *pCamera = cl_entitylist->GetEnt( render->GetViewEntity() );
      lua_pushentity( L, pCamera ? pCamera : pEntity );
      return 1;
  }
  lua_pushentity( L, pEntity->IsPlayer() ? pEntity : NULL );
  return 1;
#else
  if ( pEntity->IsPlayer() )
  {
      CBaseEntity *pCamera = static_cast< CBasePlayer * >( pEntity )->GetViewEntity();
      lua_pushentity( L, pCamera ? pCamera : pEntity );
      return 1;
  }
  lua_pushentity( L, NULL );
  return 1;
#endif
}

static int CBaseEntity_GetSoundDuration (lua_State *L) {
  lua_pushnumber(L, CBaseEntity::GetSoundDuration(luaL_checkstring(L, 1), luaL_checkstring(L, 2)));
  return 1;
}

static int CBaseEntity_GetSoundSourceIndex (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->GetSoundSourceIndex());
  return 1;
}

static int CBaseEntity_GetTeamNumber (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->GetTeamNumber());
  return 1;
}

static int CBaseEntity_GetTextureFrameIndex (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->GetTextureFrameIndex());
  return 1;
}

static int CBaseEntity_GetTouchTrace (lua_State *L) {
  trace_t tr = CBaseEntity::GetTouchTrace();
  lua_createtable( L, 0, 24 );
  lua_writetraceresult( L, lua_gettop( L ), tr );
  return 1;
}

static int CBaseEntity_GetTracerAttachment (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->GetTracerAttachment());
  return 1;
}

static int CBaseEntity_GetTracerType (lua_State *L) {
  lua_pushstring(L, luaL_checkentity(L, 1)->GetTracerType());
  return 1;
}

static int CBaseEntity_GetVectors (lua_State *L) {
  Vector forward, right, up;
  luaL_checkentity(L, 1)->GetVectors(&forward, &right, &up);
  lua_pushvector(L, forward);
  lua_pushvector(L, right);
  lua_pushvector(L, up);
  return 3;
}

static int CBaseEntity_GetViewOffset (lua_State *L) {
  Vector v = luaL_checkentity(L, 1)->GetViewOffset();
  lua_pushvector(L, v);
  return 1;
}

static int CBaseEntity_GetWaterLevel (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->GetWaterLevel());
  return 1;
}

static int CBaseEntity_WaterLevel (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity(L, 1);
  // Player movement owns its water level. Physics touch events only track contact.
  bool refresh = !entity->IsPlayer();
#ifndef CLIENT_DLL
  // UpdateWaterState calls SetWaterLevel at each sample. A nested query must
  // read the current sample rather than restart sampling from dry.
  if (refresh && entity->IsDispatchingWaterLevelChange())
    refresh = false;
#endif
  if (refresh)
    entity->UpdateWaterState();
  lua_pushinteger(L, entity->GetWaterLevel());
  return 1;
}

static int CBaseEntity_GetWaterType (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->GetWaterType());
  return 1;
}

static int CBaseEntity_HasDataObjectType (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->HasDataObjectType(luaL_checkint(L, 2)));
  return 1;
}

static int CBaseEntity_HasNPCsOnIt (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->HasNPCsOnIt());
  return 1;
}

static int CBaseEntity_ImpactTrace (lua_State *L) {
  luaL_checkentity(L, 1)->ImpactTrace(&luaL_checktrace(L, 2), luaL_checkint(L, 3), (char *)luaL_optstring(L, 4, 0));
  return 0;
}

static int CBaseEntity_InSameTeam (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->InSameTeam(luaL_checkentity(L, 2)));
  return 1;
}

static int CBaseEntity_IsAbsQueriesValid (lua_State *L) {
  lua_pushboolean(L, CBaseEntity::IsAbsQueriesValid());
  return 1;
}

static int CBaseEntity_IsAIWalkable (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsAIWalkable());
  return 1;
}

static int CBaseEntity_IsAlive (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsAlive());
  return 1;
}

// HL2SB GMod compat: Entity:IsOnGround().
//
// GMod's predicate -- "is this entity standing on something" -- and the only
// spelling this fork had was ILocomotion:IsOnGround() for nextbots, so an ENTITY
// answered nil.  SCP-096's melee asks it of the player it is hitting:
//
//     local moveAdd = Vector( 0, 0, 150 )
//     if not v:IsOnGround() then moveAdd = Vector( 0, 0, 0 ) end   -- init.lua:369
//
// and the nil-method raise killed its behaviour coroutine mid-attack, which is
// what "still not working normally" looked like once the kill itself stopped
// crashing the server.
static int CBaseEntity_IsOnGround (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);

  lua_pushboolean(L, (pEntity->GetFlags() & FL_ONGROUND) != 0);
  return 1;
}

// HL2SB GMod compat (2026-09-24): Entity:OnGround() - the First Person Body
// addon captures ENTITY.OnGround (this fork only had IsOnGround; GMod
// community addons use both spellings).  Same predicate, second name.
static int CBaseEntity_PhysicsDestroy (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity(L, 1);
  CBaseAnimating *anim = entity->GetBaseAnimating();
  if ( entity->IsWorld() || ( anim && anim->IsRagdoll() ) ) return 0;
  if ( entity->VPhysicsGetObject() && PhysIsInCallback() ) {
    Warning( "Cannot destroy physics in a physics callback!\n" );
    lua_pushboolean( L, false );
    return 1;
  }
  entity->VPhysicsDestroyObject();
  return 0;
}

static int CBaseEntity_OnGround (lua_State *L) {
  lua_pushboolean(L, (luaL_checkentity(L, 1)->GetFlags() & FL_ONGROUND) != 0);
  return 1;
}

// Entity:SetIK( useIK = false ).
static int CBaseEntity_SetIK (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  const bool bUseIK = lua_toboolean( L, 2 ) != 0;
#ifdef CLIENT_DLL
  // GMod changes the entity flag. Existing IK state is reset by a model change.
  if ( bUseIK )
    pEntity->m_EntClientFlags &= ~ENTCLIENTFLAG_DONTUSEIK;
  else
    pEntity->m_EntClientFlags |= ENTCLIENTFLAG_DONTUSEIK;
#else
  CBaseAnimating *pAnimating = pEntity->GetBaseAnimating();
  if ( !pAnimating || pEntity->IsMarkedForDeletion() )
    return 0;

  if ( bUseIK )
    pAnimating->EnableServerIK();
  else
    pAnimating->DisableServerIK();
#endif
  return 0;
}

//-----------------------------------------------------------------------------
// HL2SB GMod compat batch: the API surface a stock GMod addon assumes and this
// fork never had.  Measured against the "windgrin_npc" nextbot (an obfuscated
// addon that names every API it uses in a string dictionary) - see
// ACCOUNT/AGENTS notes.  Each one is a plain GMod name for something the engine
// already does under another spelling.
//-----------------------------------------------------------------------------

// Entity:SetRenderMode( mode ) -- kRenderTransAlpha & friends (RENDER_MODE in _E).
static int CBaseEntity_SetRenderMode (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  const RenderMode_t nMode = (RenderMode_t)(int)clamp( luaL_checknumber( L, 2 ),
      (lua_Number)kRenderNormal, (lua_Number)kRenderNone );
  if ( pEntity->GetRenderMode() != nMode )
    pEntity->SetRenderMode( nMode );
  return 0;
}

static int CBaseEntity_GetRenderMode (lua_State *L) {
  lua_pushinteger(L, (int)luaL_checkentity(L, 1)->GetRenderMode());
  return 1;
}

static int CBaseEntity_GetFlexNum (lua_State *L)
{
  CBaseAnimating *anim = luaL_checkentity(L, 1)->GetBaseAnimating();
  lua_pushinteger(L, anim ? anim->GetNumFlexControllers() : 0);
  return 1;
}

static int CBaseEntity_GetFlexType (lua_State *L)
{
  CBaseAnimating *anim = luaL_checkentity(L, 1)->GetBaseAnimating();
  const int index = luaL_checkint(L, 2);
  if (!anim || index < 0 || index >= anim->GetNumFlexControllers())
    return 0;
  lua_pushstring(L, anim->GetFlexControllerType((LocalFlexController_t)index));
  return 1;
}

static int CBaseEntity_HasFlexManipulatior (lua_State *L)
{
  lua_pushboolean(L, HL2SB_HasFlexManipulator(luaL_checkentity(L, 1)));
  return 1;
}

static int CBaseEntity_GetFlexScale (lua_State *L)
{
  lua_pushnumber(L, HL2SB_GetFlexScale(luaL_checkentity(L, 1)));
  return 1;
}

static int CBaseEntity_SetFlexScale (lua_State *L)
{
  HL2SB_SetFlexScale(luaL_checkentity(L, 1), (float)luaL_checknumber(L, 2));
  return 0;
}

// Entity:SetModelScale( scale, duration ) / Entity:GetModelScale().
// The engine keeps model scale on CBaseAnimating, reached the same way SetSkin
// reaches it (lua_toanimating() RTTI-casts the handle and answers NULL for
// entities that are not animating, e.g. a brush).
static int CBaseEntity_SetModelScale (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  lua_CBaseAnimating *pAnimating = pEntity->GetBaseAnimating();

  if (pAnimating != NULL && !pEntity->IsMarkedForDeletion())
    pAnimating->SetModelScale((float)luaL_checknumber(L, 2),
      lua_type(L, 3) == LUA_TNUMBER ? (float)lua_tonumber(L, 3) : 0.0f);

  return 0;
}

static int CBaseEntity_GetModelScale (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  lua_CBaseAnimating *pAnimating = pEntity->GetBaseAnimating();

  if (pAnimating == NULL || pEntity->IsMarkedForDeletion())
    return 0;
  lua_pushnumber(L, pAnimating->GetModelScale());
  return 1;
}

// Entity:OBBMins() / Entity:OBBMaxs() -- GMod returns the entity-space OBB.
// These two were missing entirely, so any GMod-derived script calling them
// (SpawnIcon's camera fit, addon code) errored with "attempt to call a nil
// value (method 'OBBMins')" on every call.
static int CBaseEntity_OBBMins (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);

  lua_pushvector(L, pEntity->CollisionProp()->OBBMins());
  return 1;
}

static int CBaseEntity_OBBMaxs (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);

  lua_pushvector(L, pEntity->CollisionProp()->OBBMaxs());
  return 1;
}

// HL2SB GMod compat (2026-09-24): Entity:GetMaterialType() -- wiki
// Entity:GetMaterialType (server realm, harmless shared).  "Internally, all
// this does is return gamematerial of the surface property on the first
// physics object of the entity."  The gamematerial IS the byte GMod's MAT_
// globals carry (MAT_GLASS == 'Y' == 89), so push it raw.
static int CBaseEntity_GetMaterialType (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);

  IPhysicsObject *pPhysics = pEntity->VPhysicsGetObject();
  if ( pPhysics == NULL )
  {
    lua_pushnumber( L, 0 );
    return 1;
  }

  surfacedata_t *pSurface = physprops->GetSurfaceData( pPhysics->GetMaterialIndex() );
  lua_pushnumber( L, pSurface ? (lua_Number)(unsigned char)pSurface->game.material : 0 );
  return 1;
}

#ifndef CLIENT_DLL
// Entity:Ignite( duration, radius ) uses the entity's virtual fire behavior.
static int CBaseEntity_Ignite (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  CBaseAnimating *pAnim = pEntity->GetBaseAnimating();
  if ( pAnim == NULL )
    return 0;
  const float flDuration = (float)luaL_checknumber( L, 2 );
  const float flRadius = lua_type( L, 3 ) == LUA_TNUMBER ? (float)lua_tonumber( L, 3 ) : 0.0f;
  pAnim->Ignite( flDuration, false, flRadius, false );
  return 0;
}
#endif

// Entity:GetCollisionBounds() -- GMod returns mins and maxs.
static int CBaseEntity_GetCollisionBounds (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);

  lua_pushvector(L, pEntity->CollisionProp()->OBBMins());
  lua_pushvector(L, pEntity->CollisionProp()->OBBMaxs());
  return 2;
}

// Entity:IsLineOfSightClear( target ) -- target is an entity or a position.
// Blocks on world geometry and other NPCs, which is what a nextbot means by it.
static int CBaseEntity_IsLineOfSightClear (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  CBaseEntity *pTarget = lua_toentity(L, 2);

  Vector vecTarget = (pTarget != NULL) ? pTarget->WorldSpaceCenter() : luaL_checkvector(L, 2);
  trace_t tr;

  UTIL_TraceLine(pEntity->EyePosition(), vecTarget, MASK_BLOCKLOS, pEntity, COLLISION_GROUP_NONE, &tr);

  lua_pushboolean(L, tr.fraction == 1.0f);
  return 1;
}

static bool OPGM_CanReplaceEntityPhysics( CBaseEntity *pEntity );

static int CBaseEntity_PhysicsInit( lua_State *L ) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  if ( !OPGM_CanReplaceEntityPhysics( pEntity ) ) {
    lua_pushboolean( L, false );
    return 1;
  }

  solid_t solid;
  if ( !PhysModelParseSolid( solid, pEntity, pEntity->GetModelIndex() ) ) {
    lua_pushboolean( L, false );
    return 1;
  }

  const double solidType = luaL_checknumber( L, 2 );
  if ( !IsFinite( (float)solidType ) ) {
    lua_pushboolean( L, false );
    return 1;
  }
  const SolidType_t nSolid = (SolidType_t)(int)clamp( solidType, (double)SOLID_NONE, (double)SOLID_VPHYSICS );
  Vector massCenter;
  if ( !lua_isnoneornil( L, 3 ) ) {
    massCenter = luaL_checkvector( L, 3 );
    solid.params.massCenterOverride = &massCenter;
  }

  pEntity->VPhysicsDestroyObject();
  IPhysicsObject *pObject = pEntity->VPhysicsInitNormal( nSolid, 0, true, &solid );
  lua_pushboolean( L, pObject != NULL || nSolid == SOLID_NONE );
  return 1;
}

// Entity:KillSilent() lived here for a moment and was WRONG: the GMod wiki has
// no such page (it 404s), while Player:KillSilent() is documented -- it is a
// player method, server only, and it goes through GM:PlayerSilentDeath instead of
// GM:PlayerDeath.  See CBasePlayer_KillSilent in lbaseplayer_shared.cpp.
// HL2SB GMod compat: Entity:OBBCenter() and Entity:StopSound( name ).
//
// StopSound is CBaseEntity::StopSound().  Both were originally bound because
// the windgrin_npc nextbot calls them on its hot paths.
//
// OBBCenter: GMod returns the LOCAL OBB center (mins + 0.5 * (maxs - mins),
// no rotation, no origin added) -- which is why every GMod addon wraps it as
//     ent:LocalToWorld( ent:OBBCenter() )
// and that pattern runs throughout this tree (scp173's attack trace, path
// check and FaceVictim, hitnumbers, nukepack, npc_verity, the waterizer,
// properties).  This binding used to answer WorldSpaceCenter() (absolute
// world) instead, so all of those calls rotated and re-added the origin onto
// an already-world point: scp173's Attack aimed its trace at garbage, hit the
// world, and the addon's "if (not tr.Hit)" gate then silently ate every kill
// attempt -- players and NPCs alike, with no error anywhere.
static int CBaseEntity_OBBCenter (lua_State *L) {
  lua_pushvector(L, luaL_checkentity(L, 1)->CollisionProp()->OBBCenter());
  return 1;
}

static int CBaseEntity_StopSound (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszSound = luaL_checkstring(L, 2);

  CBaseEntity *pSoundSource = GetLuaEntitySoundSource( pEntity, pEntity->MyCombatWeaponPointer() );
  if ( pSoundSource != pEntity )
  {
    CBaseEntity::StopSound( pSoundSource->GetSoundSourceIndex(), CHAN_WEAPON, pszSound );
  }
  else if ( Q_stristr( pszSound, ".wav" ) || Q_stristr( pszSound, ".mp3" ) ||
#ifdef CLIENT_DLL
    OPGM_IsGeneratedSound( pszSound ) ||
#endif
    Q_stristr( pszSound, ".ogg" ) || pszSound[0] == '!' )
  {
    // Raw sounds have no script entry to identify the channel they played on.
    const int nSource = pEntity->GetSoundSourceIndex();
    for ( int nChannel = CHAN_REPLACE; nChannel < CHAN_VOICE_BASE; ++nChannel )
      CBaseEntity::StopSound( nSource, nChannel, pszSound );
  }
  else
  {
    pEntity->StopSound( pszSound );
  }

  return 0;
}

// The server keeps the logical parent separate from the movement hierarchy.
// Only the movement parent is networked to clients.
static int CBaseEntity_GetParent (lua_State *L) {
#ifdef CLIENT_DLL
  lua_pushentity(L, luaL_checkentity(L, 1)->GetMoveParent());
#else
  lua_pushentity(L, luaL_checkentity(L, 1)->GetParent());
#endif
  return 1;
}

static int CBaseEntity_LocalToWorld (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);

  Vector vecLocal = luaL_checkvector(L, 2);
  Vector vecWorld;

  pEntity->EntityToWorldSpace( vecLocal, &vecWorld );

  lua_pushvector(L, vecWorld);
  return 1;
}

// HL2SB GMod compat (2026-10-04): Entity:WorldToLocal( vec ) and the angle
// pair Entity:WorldToLocalAngles( ang ) / Entity:LocalToWorldAngles( ang ).
// The portalgun transforms every portal teleport through these
// (GetPortalPosOffsets / GetPortalAngleOffsets / PlayerWithinBounds), so with
// them missing the enter-path died on "attempt to call a nil value
// (method 'WorldToLocal')" the moment a player touched a portal.
static int CBaseEntity_WorldToLocal (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);

  Vector vecWorld = luaL_checkvector(L, 2);
  Vector vecLocal;

  matrix3x4_t mEntity;
  AngleMatrix( pEntity->GetAbsAngles(), pEntity->GetAbsOrigin(), mEntity );
  VectorITransform( vecWorld, mEntity, vecLocal );

  lua_pushvector(L, vecLocal);
  return 1;
}

static int CBaseEntity_WorldToLocalAngles (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);

  QAngle angWorld = luaL_checkangle(L, 2);
  QAngle angLocal;

  matrix3x4_t mEntity, mEntityInv, mWorld, mLocal;
  AngleMatrix( pEntity->GetAbsAngles(), pEntity->GetAbsOrigin(), mEntity );
  MatrixInvert( mEntity, mEntityInv );
  AngleMatrix( angWorld, mWorld );
  ConcatTransforms( mEntityInv, mWorld, mLocal );
  MatrixAngles( mLocal, angLocal );

  lua_pushangle(L, angLocal);
  return 1;
}

static int CBaseEntity_LocalToWorldAngles (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);

  QAngle angLocal = luaL_checkangle(L, 2);
  QAngle angWorld;

  matrix3x4_t mLocal, mWorld;
  AngleMatrix( angLocal, mLocal );
  ConcatTransforms( pEntity->EntityToWorldTransform(), mLocal, mWorld );
  MatrixAngles( mWorld, angWorld );

  lua_pushangle(L, angWorld);
  return 1;
}

static int CBaseEntity_SetTrigger (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);

  if (lua_toboolean(L, 2))
    pEntity->AddSolidFlags(FSOLID_TRIGGER);
  else
    pEntity->RemoveSolidFlags(FSOLID_TRIGGER);

  pEntity->CollisionRulesChanged();
  return 0;
}

// Keep the networked spawn and creation state outside the entity layout.
struct HL2SBSpawnEffectState
{
  bool enabled;
  float created;
  int creationID;
  bool serverRagdoll;
  bool hasRagdollOverride;
  bool networkCreationNotified;
  int mapCreationID;
  EHANDLE nextMapEntity;
#ifndef CLIENT_DLL
  unsigned short realClassName;
#endif
};
static CUtlDict<HL2SBSpawnEffectState, unsigned short> s_SpawnEffects;
#ifndef CLIENT_DLL
static int s_nHL2SBCreationID = 0;
#endif

static HL2SBSpawnEffectState *HL2SB_SpawnEffectState(CBaseEntity *entity, bool create) {
  if (!entity || !entity->GetRefEHandle().IsValid()) return NULL;
  char key[32];
  Q_snprintf(key, sizeof(key), "%u", entity->GetRefEHandle().ToInt());
  unsigned short index = s_SpawnEffects.Find(key);
  if (index == s_SpawnEffects.InvalidIndex()) {
    if (!create) return NULL;
    int creationID = 0;
#ifndef CLIENT_DLL
    ++s_nHL2SBCreationID;
    if ( s_nHL2SBCreationID > 10000000 )
      s_nHL2SBCreationID = 1;
    creationID = s_nHL2SBCreationID;
#endif
    HL2SBSpawnEffectState initial = {false, static_cast<float>(gpGlobals->curtime), creationID, false, false, false, -1, EHANDLE()};
    index = s_SpawnEffects.Insert(key, initial);
  }
  return &s_SpawnEffects[index];
}

#ifndef CLIENT_DLL
void HL2SB_RecordEntityCreation( CBaseEntity *entity, unsigned short realClassName )
{
  HL2SBSpawnEffectState *state = HL2SB_SpawnEffectState( entity, true );
  // A creation listener may already have renamed the entity.
  if ( state && !state->realClassName )
    state->realClassName = realClassName;
}

unsigned short OPGM_GetRealClassNameID( CBaseEntity *entity )
{
  const HL2SBSpawnEffectState *state = HL2SB_SpawnEffectState( entity, false );
  return state ? state->realClassName : 0;
}

void OPGM_SetRealClassNameID( CBaseEntity *entity, unsigned short id )
{
  HL2SBSpawnEffectState *state = HL2SB_SpawnEffectState( entity, true );
  if ( state && state->realClassName != id )
  {
    state->realClassName = id;
    entity->NetworkStateChanged();
  }
}
#endif

bool OPGM_GetShouldServerRagdoll( CBaseEntity *entity ) {
  HL2SBSpawnEffectState *state = HL2SB_SpawnEffectState( entity, false );
#ifndef CLIENT_DLL
  if ( !state || !state->hasRagdollOverride ) {
    extern bool HL2SB_NPCShouldKeepCorpse( const CBaseEntity *entity );
    return HL2SB_NPCShouldKeepCorpse( entity );
  }
#endif
  return state && state->serverRagdoll;
}

void OPGM_SetShouldServerRagdoll( CBaseEntity *entity, bool enabled ) {
  HL2SBSpawnEffectState *state = HL2SB_SpawnEffectState( entity, true );
  if ( state && ( !state->hasRagdollOverride || state->serverRagdoll != enabled ) ) {
    state->hasRagdollOverride = true;
    state->serverRagdoll = enabled;
#ifndef CLIENT_DLL
    entity->NetworkStateChanged();
#endif
  }
}

static int OPGM_EntitySetShouldServerRagdoll( lua_State *L ) {
  OPGM_SetShouldServerRagdoll( luaL_checkentity( L, 1 ), lua_toboolean( L, 2 ) != 0 );
  return 0;
}

static int OPGM_EntityGetShouldServerRagdoll( lua_State *L ) {
  lua_pushboolean( L, OPGM_GetShouldServerRagdoll( luaL_checkentity( L, 1 ) ) );
  return 1;
}

bool HL2SB_GetSpawnEffect(CBaseEntity *entity) {
  HL2SBSpawnEffectState *state = HL2SB_SpawnEffectState(entity, false);
  return state && state->enabled;
}

float HL2SB_GetSpawnEffectTime(CBaseEntity *entity) {
  HL2SBSpawnEffectState *state = HL2SB_SpawnEffectState(entity, false);
  return state ? state->created : 0.0f;
}

void HL2SB_ReceiveSpawnEffect(CBaseEntity *entity, bool enabled) {
  HL2SBSpawnEffectState *state = HL2SB_SpawnEffectState(entity, true);
  if (state) state->enabled = enabled;
}

void HL2SB_ReceiveSpawnEffectTime(CBaseEntity *entity, float created) {
  HL2SBSpawnEffectState *state = HL2SB_SpawnEffectState(entity, true);
  if (state) state->created = created;
}

int HL2SB_GetCreationID(CBaseEntity *entity) {
#ifndef CLIENT_DLL
  HL2SBSpawnEffectState *state = HL2SB_SpawnEffectState(entity, true);
#else
  HL2SBSpawnEffectState *state = HL2SB_SpawnEffectState(entity, false);
#endif
  return state ? state->creationID : 0;
}

void HL2SB_ReceiveCreationID(CBaseEntity *entity, int creationID) {
  HL2SBSpawnEffectState *state = HL2SB_SpawnEffectState(entity, true);
  if (state) state->creationID = creationID;
}

// Index only IDs supplied by the map parser or the network. Most IDs have one
// live handle. A respawned pickup can share an ID with its held predecessor.
static CUtlVector<EHANDLE> s_OPGMMapEntities;

static int OPGM_MapEntityIndex( int mapID )
{
#ifdef CLIENT_DLL
  // The wire value is a signed short. Do not wrap out-of-range Lua queries.
  if ( mapID < SHRT_MIN || mapID > SHRT_MAX || mapID == -1 )
    return -1;
  return static_cast<unsigned short>( mapID );
#else
  return mapID;
#endif
}

int HL2SB_MapCreationID( CBaseEntity *entity )
{
  const HL2SBSpawnEffectState *state = HL2SB_SpawnEffectState( entity, false );
  return state ? state->mapCreationID : -1;
}

CBaseEntity *OPGM_FindMapCreatedEntity( int mapID )
{
  const int index = OPGM_MapEntityIndex( mapID );
  if ( !s_OPGMMapEntities.IsValidIndex( index ) )
    return NULL;

  CBaseEntity *entity = s_OPGMMapEntities[index].Get();
  while ( entity )
  {
    const HL2SBSpawnEffectState *state = HL2SB_SpawnEffectState( entity, false );
    if ( !state || state->mapCreationID != mapID )
      return NULL;
    if ( !entity->IsMarkedForDeletion() )
      return entity;
    entity = state->nextMapEntity.Get();
  }
  return NULL;
}

static void OPGM_UnlinkMapCreatedEntity( CBaseEntity *entity )
{
  HL2SBSpawnEffectState *state = HL2SB_SpawnEffectState( entity, false );
  if ( !state || state->mapCreationID == -1 )
    return;

  const int index = OPGM_MapEntityIndex( state->mapCreationID );
  if ( !s_OPGMMapEntities.IsValidIndex( index ) )
    return;

  EHANDLE *link = &s_OPGMMapEntities[index];
  while ( CBaseEntity *current = link->Get() )
  {
    if ( current == entity )
    {
      *link = state->nextMapEntity;
      state->nextMapEntity = NULL;
      break;
    }
    HL2SBSpawnEffectState *previous = HL2SB_SpawnEffectState( current, false );
    if ( !previous || previous->mapCreationID != state->mapCreationID )
      break;
    link = &previous->nextMapEntity;
  }
}

void OPGM_SetMapCreationID( CBaseEntity *entity, int mapID )
{
  HL2SBSpawnEffectState *state = HL2SB_SpawnEffectState( entity, true );
  if ( !state || state->mapCreationID == mapID )
    return;

  if ( state->mapCreationID != -1 )
    OPGM_UnlinkMapCreatedEntity( entity );
  state->mapCreationID = mapID;
  const int index = OPGM_MapEntityIndex( mapID );
  if ( index >= 0 )
  {
    while ( s_OPGMMapEntities.Count() <= index )
      s_OPGMMapEntities.AddToTail( EHANDLE() );
    EHANDLE *link = &s_OPGMMapEntities[index];
    while ( CBaseEntity *current = link->Get() )
    {
      HL2SBSpawnEffectState *previous = HL2SB_SpawnEffectState( current, false );
      if ( !previous || previous == state || previous->mapCreationID != mapID )
        break;
      link = &previous->nextMapEntity;
    }
    *link = entity;
  }
#ifndef CLIENT_DLL
  entity->NetworkStateChanged();
#endif
}

#ifdef CLIENT_DLL
void OPGM_NotifyNetworkEntityCreated( CBaseEntity *entity )
{
  HL2SBSpawnEffectState *state = HL2SB_SpawnEffectState( entity, true );
  if ( !state || state->networkCreationNotified )
    return;
  state->networkCreationNotified = true;
  if ( L )
  {
    BEGIN_LUA_CALL_HOOK( "OnEntityCreated" );
      lua_pushentity( L, entity );
    END_LUA_CALL_HOOK( 1, 0 );
  }
}
#else
void HL2SB_InheritMapCreationID( CBaseEntity *original, CBaseEntity *replacement )
{
  const int mapID = HL2SB_MapCreationID( original );
  if ( mapID != -1 )
    OPGM_SetMapCreationID( replacement, mapID );
}
#endif

void HL2SB_ClearSpawnEffect(CBaseEntity *entity) {
  if (!entity) return;
  OPGM_UnlinkMapCreatedEntity( entity );
  char key[32];
  Q_snprintf(key, sizeof(key), "%u", entity->GetRefEHandle().ToInt());
  s_SpawnEffects.Remove(key);
}

static int CBaseEntity_SetSpawnEffect (lua_State *L) {
#ifndef CLIENT_DLL
  CBaseEntity *entity = luaL_checkentity(L, 1);
  bool enabled = lua_toboolean(L, 2) != 0;
  HL2SBSpawnEffectState *state = HL2SB_SpawnEffectState(entity, true);
  if (state && state->enabled != enabled) {
    state->enabled = enabled;
    entity->NetworkStateChanged();
  }
#endif
  return 0;
}

static int CBaseEntity_GetSpawnEffect (lua_State *L) {
  lua_pushboolean(L, HL2SB_GetSpawnEffect(luaL_checkentity(L, 1)));
  return 1;
}

static int CBaseEntity_GetCreationTime (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity(L, 1);
  HL2SBSpawnEffectState *state = HL2SB_SpawnEffectState(entity, false);
#ifdef CLIENT_DLL
  lua_pushnumber(L, state ? state->created : entity->SpawnTime());
#else
  lua_pushnumber(L, state ? state->created : 0.0f);
#endif
  return 1;
}

// HL2SB GMod compat: Entity:SetBloodColor( BLOOD_COLOR ).
//
// Wiki: server only, "sets the blood colour this entity uses".  The engine keeps
// it on CBaseCombatCharacter, so anything that is not one is left alone (GMod
// behaves the same way).  The windgrin_npc nextbot calls it in its spawn path.
static int CBaseEntity_SetBloodColor (lua_State *L) {
#ifndef CLIENT_DLL
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  int nBloodColor = luaL_checkinteger(L, 2);

  CBaseCombatCharacter *pCharacter = pEntity->MyCombatCharacterPointer();

  if (pCharacter != NULL)
    pCharacter->SetBloodColor(nBloodColor);
#else
  (void)L;
#endif

  return 0;
}

static int CBaseEntity_IsAnimatedEveryTick (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsAnimatedEveryTick());
  return 1;
}

static int CBaseEntity_IsBaseObject (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsBaseObject());
  return 1;
}

static int CBaseEntity_IsBaseTrain (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsBaseTrain());
  return 1;
}

static int CBaseEntity_IsBSPModel (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsBSPModel());
  return 1;
}

static int CBaseEntity_IsClient (lua_State *L) {
  lua_pushboolean(L, CBaseEntity::IsClient());
  return 1;
}

static int CBaseEntity_IsCurrentlyTouching (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsCurrentlyTouching());
  return 1;
}

static int CBaseEntity_IsDormant (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsDormant());
  return 1;
}

static int OPGM_EntityEmitStepSound( lua_State *L )
{
  CBaseEntity *entity = luaL_checkentity( L, 1 );
  const bool left = lua_toboolean( L, 2 ) != 0;
  const float volume = (float)luaL_optnumber( L, 3, 1.0 );
  if ( !IsFinite( volume ) || entity->IsMarkedForDeletion() || !physprops )
    return 0;

  Vector foot = entity->GetAbsOrigin();
  CBaseAnimating *animating = entity->GetBaseAnimating();
  if ( animating && animating->GetModelPtr() )
  {
    const int attachment = animating->LookupAttachment( left ? "LeftFoot" : "RightFoot" );
    QAngle angles;
    if ( attachment <= 0 || !animating->GetAttachment( attachment, foot, angles ) )
    {
      const int bone = animating->LookupBone( left ? "ValveBiped.Bip01_L_Foot" : "ValveBiped.Bip01_R_Foot" );
      if ( bone >= 0 )
        animating->GetBonePosition( bone, foot, angles );
      else
        foot = entity->GetAbsOrigin();
    }
  }

  trace_t trace;
  UTIL_TraceLine( foot, foot - Vector( 0.0f, 0.0f, 48.0f ), MASK_SHOT_HULL, entity, COLLISION_GROUP_NONE, &trace );
  if ( !trace.DidHit() || !trace.m_pEnt || trace.surface.surfaceProps < 0 )
    return 0;
  const surfacedata_t *surface = physprops->GetSurfaceData( trace.surface.surfaceProps );
  if ( !surface )
    return 0;
  const char *sound = physprops->GetString( left ? surface->sounds.stepleft : surface->sounds.stepright );
  if ( !sound || !sound[0] )
    return 0;

  CPASAttenuationFilter filter( foot, sound );
  EmitSound_t emit;
  emit.m_pSoundName = sound;
  emit.m_nChannel = CHAN_BODY;
  emit.m_flVolume = clamp( volume, 0.0f, 1.0f );
  emit.m_pOrigin = &foot;
  CBaseEntity::EmitSound( filter, entity->entindex(), emit );
  return 0;
}

static int CBaseEntity_IsEffectActive (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsEffectActive(luaL_checkint(L, 2)));
  return 1;
}

static int CBaseEntity_IsEFlagSet (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsEFlagSet(luaL_checkint(L, 2)));
  return 1;
}

static int CBaseEntity_IsFloating (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsFloating());
  return 1;
}

static int CBaseEntity_IsFollowingEntity (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsFollowingEntity());
  return 1;
}

static int CBaseEntity_IsInWorld (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsInWorld());
  return 1;
}

static int CBaseEntity_IsMarkedForDeletion (lua_State *L) {
  lua_pushboolean( L, LuaEntityPendingRemoval( luaL_checkentity( L, 1 ) ) );
  return 1;
}

// GMod's base Entity predicates return false for NULL while still rejecting
// non-entity arguments. Keep that distinction for the shared metatable.
static bool CBaseEntity_IsExpiredHandle (lua_State *L, int nArg) {
  return HL2SB_IsEntityUserdata(L, nArg) &&
         lua_toentity(L, nArg) == NULL;
}

static int CBaseEntity_IsNPC (lua_State *L) {
  if (CBaseEntity_IsExpiredHandle(L, 1)) {
    lua_pushboolean(L, false);
    return 1;
  }
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsNPC());
  return 1;
}

/* HL2SB GMod compat: Entity:IsNextBot -- shared, returns whether the entity
** belongs to the NextBot family (GMod wiki).  SNPCs are not NextBots and
** answer false, same as GMod. */
static int CBaseEntity_IsNextBot (lua_State *L) {
  if (CBaseEntity_IsExpiredHandle(L, 1)) {
    lua_pushboolean(L, false);
    return 1;
  }
#ifdef CLIENT_DLL
  /* Client realm answers through the IsNextBot() virtual: C_BaseEntity
  ** returns false, C_NextBotCombatCharacter overrides true (Lua nextbots
  ** network as C_NextBotCombatCharacter). */
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsNextBot());
#else
  /* Server realm has no IsNextBot() virtual on CBaseEntity; every bot class
  ** answers through MyNextBotPointer() -- the same test the NextBot entity
  ** push uses in lnpc_shared.cpp. */
  lua_pushboolean(L, luaL_checkentity(L, 1)->MyNextBotPointer() != NULL);
#endif
  return 1;
}

/* HL2SB GMod compat: Entity:UseTriggerBounds( bool enable, number bloat = 0 )
** (GMod wiki).  GMod forwards to the same CollisionProperty helper Valve's
** world pickup items use (SetSolid(SOLID_BSP) + SetTrigger(true) +
** UseTriggerBounds(true, 24) in item_world.cpp).  The trigger box extends
** the entity's world-aligned bounding box by bloat in x/y and bloat * 0.5
** upward, regardless of the entity's solidity. */
static int CBaseEntity_UseTriggerBounds (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  bool bEnable = lua_toboolean(L, 2) ? true : false;
  float flBloat = 0.0f;
  if ( lua_isnumber(L, 3) )
    flBloat = (float)lua_tonumber(L, 3);
  pEntity->CollisionProp()->UseTriggerBounds( bEnable, flBloat );
  return 0;
}

static int CBaseEntity_CreatedByMap (lua_State *L) {
  lua_pushboolean( L, HL2SB_MapCreationID( OPGM_CheckEntityReceiver( L ) ) != -1 );
  return 1;
}

static int CBaseEntity_MapCreationID (lua_State *L) {
  lua_pushinteger( L, HL2SB_MapCreationID( OPGM_CheckEntityReceiver( L ) ) );
  return 1;
}

static int CBaseEntity_GetCreationID (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  lua_pushinteger(L, HL2SB_GetCreationID(pEntity));
  return 1;
}

/* Entity:GetModelBounds returns the unscaled bounds of the model itself. */
#include "animation.h"

static int CBaseEntity_GetModelRadius (lua_State *L) {
  const model_t *pModel = luaL_checkentity(L, 1)->GetModel();
  if (!pModel)
    return 0;
  lua_pushnumber(L, modelinfo->GetModelRadius(pModel));
  return 1;
}

static int CBaseEntity_GetBloodColor (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
#ifdef GAME_DLL
  CBaseCombatCharacter *pCharacter = pEntity->MyCombatCharacterPointer();
  if (!pCharacter)
    return 0;
  pEntity = pCharacter;
#endif
  lua_pushinteger(L, pEntity->BloodColor());
  return 1;
}

#ifndef CLIENT_DLL
static int CBaseEntity_GetHitboxBone (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  CBaseAnimating *pAnimating = pEntity->GetBaseAnimating();
  if (!pAnimating)
    return 0;

  // The server-only spelling uses the entity's current hitbox set.
  const double hitbox = luaL_checknumber(L, 2);
  int bone = 0;
  if (hitbox > -1.0 && hitbox < 2147483648.0 && !pEntity->IsMarkedForDeletion()) {
    const CStudioHdr *pHeader = pAnimating->GetModelPtr();
    const int set = pAnimating->GetHitboxSet();
    if (pHeader && set >= 0 && set < pHeader->numhitboxsets())
      bone = pAnimating->GetHitboxBone(static_cast<int>(hitbox));
  }
  lua_pushinteger(L, bone);
  return 1;
}
#endif

static int CBaseEntity_GetModelBounds (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const model_t *pModel = pEntity->GetModel();
  if ( !pModel || !modelinfo )
    return 0;
  Vector mins, maxs;
  modelinfo->GetModelBounds( pModel, mins, maxs );
  lua_pushvector(L, mins);
  lua_pushvector(L, maxs);
  return 2;
}

/* Entity:SetRenderFX and GetRenderFX use the render-fx byte in both realms. */
static int CBaseEntity_SetRenderFX (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  int iRenderFX = (int)luaL_checknumber(L, 2);
  pEntity->m_nRenderFX = (unsigned char)iRenderFX;
  return 0;
}

static int CBaseEntity_GetRenderFX (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->m_nRenderFX);
  return 1;
}

/* HL2SB GMod compat: Entity:SetWeaponModel( model, weapon ) (GMod wiki: sets
** a viewmodel's model and binds the weapon, used for c_model viewmodels).
** The engine method is CBaseViewModel::SetWeaponModel, shared across both
** realms; a non-viewmodel entity answers nothing, like GMod's. */
static int CBaseEntity_SetWeaponModel (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszModel = luaL_checkstring(L, 2);
  CBaseEntity *pWeaponEnt = lua_toentity(L, 3);
  CBaseViewModel *pViewModel = dynamic_cast<CBaseViewModel *>( pEntity );
  CBaseCombatWeapon *pWeapon = dynamic_cast<CBaseCombatWeapon *>( pWeaponEnt );
  if ( pViewModel != NULL )
  {
    pViewModel->SetWeaponModel( pszModel, pWeapon );
  }
  return 0;
}

static int CBaseEntity_IsPlayer (lua_State *L) {
  if (CBaseEntity_IsExpiredHandle(L, 1)) {
    lua_pushboolean(L, false);
    return 1;
  }
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsPlayer());
  return 1;
}

// HL2SB GMod compat: GMod exposes SendViewModelMatchingSequence on Entity (its
// weapons call it on the viewmodel to force the animation frame matching the
// world model's sequence).  weapon_fists uses it for its punch animations:
//     vm:SendViewModelMatchingSequence( vm:LookupSequence( anim ) )
// and threw "attempt to call a nil value (method 'SendViewModelMatchingSequence')"
// without it.  The engine owns the real method (CBaseViewModel).
// Also needed by Entity:SetWeaponModel below, so the include moved up here.
#include "baseviewmodel_shared.h"

static int CBaseEntity_SendViewModelMatchingSequence (lua_State *L) {
  CBaseViewModel *pViewModel = dynamic_cast<CBaseViewModel *>( luaL_checkentity(L, 1) );

  if ( pViewModel != NULL ) {
    pViewModel->SendViewModelMatchingSequence( luaL_checkint(L, 2) );
  }

  return 0;
}

static int CBaseEntity_IsPlayerSimulated (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsPlayerSimulated());
  return 1;
}

static int CBaseEntity_IsPointSized (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsPointSized());
  return 1;
}

static int CBaseEntity_IsPrecacheAllowed (lua_State *L) {
  lua_pushboolean(L, CBaseEntity::IsPrecacheAllowed());
  return 1;
}

static int CBaseEntity_IsServer (lua_State *L) {
  lua_pushboolean(L, CBaseEntity::IsServer());
  return 1;
}

static int CBaseEntity_IsSimulatedEveryTick (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsSimulatedEveryTick());
  return 1;
}

static int CBaseEntity_IsSimulatingOnAlternateTicks (lua_State *L) {
  lua_pushboolean(L, CBaseEntity::IsSimulatingOnAlternateTicks());
  return 1;
}

static int CBaseEntity_IsSolid (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsSolid());
  return 1;
}

static int CBaseEntity_IsSolidFlagSet (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsSolidFlagSet(luaL_checkint(L, 2)));
  return 1;
}

static int CBaseEntity_IsStandable (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsStandable());
  return 1;
}

static int CBaseEntity_IsTransparent (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsTransparent());
  return 1;
}

static int CBaseEntity_IsWeapon (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsWeapon());
  return 1;
}

// Compare the effective key, including Source's duplicate-key suffix syntax.
static bool OPGM_EntityKeyMatches( const char *pszKey, const char *pszName )
{
  const int nLength = Q_strlen( pszName );
  return !Q_strnicmp( pszKey, pszName, nLength ) && ( !pszKey[nLength] || pszKey[nLength] == '#' );
}

static bool OPGM_ApplyEntityKeyValue( lua_State *L, bool bLegacy )
{
  CBaseEntity *pEntity = bLegacy ? luaL_checkentity( L, 1 ) : OPGM_CheckEntityReceiver( L );
  if ( LuaEntityPendingRemoval( pEntity ) )
    return false;

  const char *pszKey = luaL_checkstring( L, 2 );
  if ( OPGM_EntityKeyMatches( pszKey, "classname" ) )
    return false;

  // Only the KeyValue extension uses typed overloads. For flags, check
  // exactly the same string the integer field parser will receive.
  const bool bFlags = OPGM_EntityKeyMatches( pszKey, "m_iEFlags" );
  const int nType = bLegacy && !bFlags ? lua_type( L, 3 ) : LUA_TSTRING;
  const Vector *pVector = nType == LUA_TUSERDATA ? &luaL_checkvector( L, 3 ) : NULL;
  const char *pszValue = nType == LUA_TNUMBER || pVector ? NULL : luaL_checkstring( L, 3 );
  if ( bFlags && ( atoi( pszValue ) & EFL_KILLME ) )
    return false;

  // Let script handlers see the suffix. Base KeyValue strips it in place,
  // so give it a writable copy instead of modifying an interned Lua string.
  CUtlString keyStorage;
  if ( strchr( pszKey, '#' ) )
  {
    keyStorage.Set( pszKey );
    pszKey = keyStorage.GetForModify();
  }

  if ( nType == LUA_TNUMBER )
    return pEntity->KeyValue( pszKey, (float)lua_tonumber( L, 3 ) );
  if ( pVector )
    return pEntity->KeyValue( pszKey, *pVector );

#ifndef CLIENT_DLL
  if ( !bLegacy )
  {
    char szPrevious[256] = {};
    const bool bChanged = !pEntity->GetKeyValue( pszKey, szPrevious, sizeof( szPrevious ) ) ||
                          Q_strcmp( szPrevious, pszValue ) != 0;
    // Even identical writes must reach the handler, which may remove the entity.
    const EHANDLE hEntity( pEntity );
    const bool bAccepted = pEntity->KeyValue( pszKey, pszValue );
    if ( bAccepted && bChanged && hEntity.Get() == pEntity && !LuaEntityPendingRemoval( pEntity ) )
      pEntity->NetworkStateChanged();
    return bAccepted;
  }
#endif
  return pEntity->KeyValue( pszKey, pszValue );
}

static int CBaseEntity_KeyValue (lua_State *L) {
  lua_pushboolean( L, OPGM_ApplyEntityKeyValue( L, true ) );
  return 1;
}

static int CBaseEntity_SetKeyValue (lua_State *L) {
  OPGM_ApplyEntityKeyValue( L, false );
  return 0;
}

#ifndef CLIENT_DLL
static int CBaseEntity_Fire (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *szInput = luaL_checkstring(L, 2);
  variant_t valueData;
  // Empty input parameters are strings so typed inputs can convert them.
  const int nType = lua_type(L, 3);
  if ( nType == LUA_TNUMBER )
    valueData.SetFloat( (float)lua_tonumber(L, 3) );
  else if ( nType == LUA_TBOOLEAN )
    valueData.SetBool( lua_toboolean(L, 3) != 0 );
  else
    valueData.SetString( AllocPooledString( nType == LUA_TSTRING ? lua_tostring(L, 3) : "" ) );
  float flDelay = luaL_optnumber( L, 4, 0 );
  CBaseEntity *pActivator = lua_isnoneornil(L, 5) ? NULL : lua_toentity(L, 5);
  CBaseEntity *pCaller = lua_isnoneornil(L, 6) ? NULL : lua_toentity(L, 6);

  // Fire queues even zero-delay inputs. Entity:Input is the synchronous path.
  // AddEvent stores the name by pointer, so it must outlive the Lua string.
  g_EventQueue.AddEvent( pEntity, STRING( AllocPooledString( szInput ) ), valueData, flDelay, pActivator, pCaller );
  return 0;
}
#endif

static int CBaseEntity_LocalEyeAngles (lua_State *L) {
  QAngle v = luaL_checkentity(L, 1)->LocalEyeAngles();
  lua_pushangle(L, v);
  return 1;
}

static int CBaseEntity_NextMovePeer (lua_State *L) {
  lua_pushentity(L, luaL_checkentity(L, 1)->NextMovePeer());
  return 1;
}

static int CBaseEntity_ObjectCaps (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->ObjectCaps());
  return 1;
}

static int CBaseEntity_OnRestore (lua_State *L) {
  luaL_checkentity(L, 1)->OnRestore();
  return 0;
}

static int CBaseEntity_PhysicsCheckForEntityUntouch (lua_State *L) {
  luaL_checkentity(L, 1)->PhysicsCheckForEntityUntouch();
  return 0;
}

static int CBaseEntity_PhysicsCheckWater (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->PhysicsCheckWater());
  return 1;
}

static int CBaseEntity_PhysicsCheckWaterTransition (lua_State *L) {
  luaL_checkentity(L, 1)->PhysicsCheckWaterTransition();
  return 0;
}

static int CBaseEntity_PhysicsImpact (lua_State *L) {
  luaL_checkentity(L, 1)->PhysicsImpact(luaL_checkentity(L, 2), luaL_checktrace(L, 3));
  return 0;
}

static int CBaseEntity_PhysicsMarkEntitiesAsTouching (lua_State *L) {
  luaL_checkentity(L, 1)->PhysicsMarkEntitiesAsTouching(luaL_checkentity(L, 2), luaL_checktrace(L, 3));
  return 0;
}

static int CBaseEntity_PhysicsNotifyOtherOfGroundRemoval (lua_State *L) {
  CBaseEntity::PhysicsNotifyOtherOfGroundRemoval(luaL_checkentity(L, 1), luaL_checkentity(L, 2));
  return 0;
}

static int CBaseEntity_PhysicsNotifyOtherOfUntouch (lua_State *L) {
  CBaseEntity::PhysicsNotifyOtherOfUntouch(luaL_checkentity(L, 1), luaL_checkentity(L, 2));
  return 0;
}

static int CBaseEntity_PhysicsRemoveGroundList (lua_State *L) {
  CBaseEntity::PhysicsRemoveGroundList(luaL_checkentity(L, 1));
  return 0;
}

static int CBaseEntity_PhysicsRemoveTouchedList (lua_State *L) {
  CBaseEntity::PhysicsRemoveTouchedList(luaL_checkentity(L, 1));
  return 0;
}

static int CBaseEntity_PhysicsSolidMaskForEntity (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->PhysicsSolidMaskForEntity());
  return 1;
}

static int CBaseEntity_PhysicsStartGroundContact (lua_State *L) {
  luaL_checkentity(L, 1)->PhysicsStartGroundContact(luaL_checkentity(L, 2));
  return 0;
}

static int CBaseEntity_Precache (lua_State *L) {
  luaL_checkentity(L, 1)->Precache();
  return 0;
}

static int CBaseEntity_PrecacheModel (lua_State *L) {
  lua_pushinteger(L, CBaseEntity::PrecacheModel(luaL_checkstring(L, 1)));
  return 1;
}

static int CBaseEntity_PrecacheScriptSound (lua_State *L) {
  lua_pushinteger(L, CBaseEntity::PrecacheScriptSound(luaL_checkstring(L, 1)));
  return 1;
}

static int CBaseEntity_PrecacheSound (lua_State *L) {
  lua_pushboolean(L, CBaseEntity::PrecacheSound(luaL_checkstring(L, 1)));
  return 1;
}

static int CBaseEntity_PrefetchScriptSound (lua_State *L) {
  CBaseEntity::PrefetchScriptSound(luaL_checkstring(L, 1));
  return 0;
}

static int CBaseEntity_PrefetchSound (lua_State *L) {
  CBaseEntity::PrefetchSound(luaL_checkstring(L, 1));
  return 0;
}

static int CBaseEntity_RegisterThinkContext (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->RegisterThinkContext(luaL_checkstring(L, 2)));
  return 1;
}

#ifdef CLIENT_DLL
void OPGM_QueueClientEntityRemoval( CBaseEntity *entity, bool bCSEnt )
{
  extern bool OPGM_IsDispatchingEntityRemoved( C_BaseEntity *entity );
  extern bool OPGM_DetectCrazyPhysics( C_BaseEntity *entity, IPhysicsObject *object );
  if ( entity->IsMarkedForDeletion() || OPGM_IsDispatchingEntityRemoved( entity ) )
    return;
  if ( entity->entindex() != -1 )
  {
    luasrc_LuaErrorMsgF( "Trying to remove server entity %s#%d on client!", entity->GetClassname(), entity->entindex() );
    return;
  }

  // CSEnt:Remove still stops a staged entity until the engine sets EFL_KILLME.
  // Entity:Remove only changes visibility on the initial request.
  if ( !LuaEntityPendingRemoval( entity ) )
    s_LuaEntityRemovals.AddToTail( EHANDLE( entity ) );
  else if ( !bCSEnt )
    return;

  // Solid flags trigger a collision filter update on a live body. Avoid
  // re-entering VPhysics in callbacks or touching a malformed body.
  IPhysicsObject *object = entity->VPhysicsGetObject();
  if ( !object || ( !PhysIsInCallback() && ( bCSEnt || !OPGM_DetectCrazyPhysics( entity, object ) ) ) )
    entity->AddSolidFlags( FSOLID_NOT_SOLID );

  // The method invoked selects the behavior, even on a borrowed receiver.
  if ( bCSEnt )
    entity->SetMoveType( MOVETYPE_NONE );
  else
    entity->AddEffects( EF_NODRAW );
}
#endif

static int CBaseEntity_Remove (lua_State *L) {
#ifdef CLIENT_DLL
  extern bool OPGM_IsRenderingFrame();
  extern bool HL2SB_RequestLuaEffectRemoval( C_BaseEntity *entity );
  if ( OPGM_IsRenderingFrame() )
  {
    luasrc_LuaErrorMsg( "Entity:Remove cannot be called while rendering" );
    return 0;
  }
  if ( !HL2SB_IsEntityUserdata( L, 1 ) )
    return luaL_typerror( L, 1, "Entity" );
  CBaseEntity *entity = lua_toentity( L, 1 );
  if ( !entity )
    return luaL_error( L, "Tried to use a NULL entity!" );
  if ( HL2SB_RequestLuaEffectRemoval( entity ) || entity->entindex() == 0 || entity->IsPlayer() )
#else
  CBaseEntity *entity = luaL_checkentity(L, 1);
  if (entity == GetWorldEntity() || entity->IsPlayer())
#endif
    return 0;
  static const char *const protectedClasses[] = {
    "worldspawn", "player", "gm_bot", "gmod_gamerules", "soundent",
    "ai_ally_speech_manager", "ai_network_build_helper", "scene_manager",
    "ai_network", "player_manager", "instanced_scripted_scene", "npc_barnacle_tongue_tip"
  };
  for (int i = 0; i < ARRAYSIZE(protectedClasses); ++i)
    if (Q_strcmp(entity->GetClassname(), protectedClasses[i]) == 0)
      return 0;
#ifdef CLIENT_DLL
  OPGM_QueueClientEntityRemoval( entity, false );
#else
  if ( !LuaEntityPendingRemoval( entity ) )
  {
    s_LuaEntityRemovals.AddToTail( EHANDLE( entity ) );
    if ( !entity->VPhysicsGetObject() || !PhysIsInCallback() )
      entity->AddSolidFlags( FSOLID_NOT_SOLID );
    entity->AddEffects( EF_NODRAW );
  }
#endif
  return 0;
}

static int CBaseEntity_RemoveAllDecals (lua_State *L) {
  luaL_checkentity(L, 1)->RemoveAllDecals();
  return 0;
}

static int CBaseEntity_RemoveDataObjectType (lua_State *L) {
  luaL_checkentity(L, 1)->RemoveDataObjectType(luaL_checkint(L, 2));
  return 0;
}

static int CBaseEntity_RemoveEffects (lua_State *L) {
  luaL_checkentity(L, 1)->RemoveEffects(luaL_checkint(L, 2));
  return 0;
}

static int CBaseEntity_RemoveEFlags (lua_State *L) {
  luaL_checkentity(L, 1)->RemoveEFlags(luaL_checkint(L, 2));
  return 0;
}

static int CBaseEntity_RemoveFlag (lua_State *L) {
  luaL_checkentity(L, 1)->RemoveFlag(luaL_checkint(L, 2));
  return 0;
}

static int CBaseEntity_RemoveSolidFlags (lua_State *L) {
  luaL_checkentity(L, 1)->RemoveSolidFlags(luaL_checkint(L, 2));
  return 0;
}

static int CBaseEntity_SetAbsAngles (lua_State *L) {
  luaL_checkentity(L, 1)->SetAbsAngles(luaL_checkangle(L, 2));
  return 0;
}

static int CBaseEntity_SetAbsOrigin (lua_State *L) {
  luaL_checkentity(L, 1)->SetAbsOrigin(luaL_checkvector(L, 2));
  return 0;
}

/*
** HL2SB (2026-10-16) GMod compat: Entity:GetNetworkOrigin() /
** Entity:SetNetworkOrigin( pos ).
**
** Reference behavior (GMod win64):
**   the server getter pushes the entity's abs-origin vector;
**   the server setter reads the position argument and calls the same setter
**     body SetAbsOrigin uses (the "SetAbsOrigin( %f %f %f ): Ignoring
**     unreasonable position" function);
**   the client getter/setter read and write the entity's networked-origin
**     vector, i.e. the real m_vecNetworkOrigin-style field.
**
** This engine carries the same split: the server CBaseEntity has no separate
** network origin (its networked origin IS the abs origin), while the client
** C_BaseEntity has m_vecNetworkOrigin with the inline accessors
** (c_baseentity.h:1647/1817).  The drive system reads
** Entity:GetNetworkOrigin() every StartMove and writes SetNetworkOrigin from
** FinishMove (lua/drive/drive_sandbox.lua:89/195, drive_noclip.lua:29/108) --
** without the pair every drive-mode move died on the missing method.
*/
static int CBaseEntity_GetNetworkOrigin (lua_State *L) {
#ifdef CLIENT_DLL
  lua_pushvector(L, luaL_checkentity(L, 1)->GetNetworkOrigin());
#else
  lua_pushvector(L, luaL_checkentity(L, 1)->GetAbsOrigin());
#endif
  return 1;
}

// HL2SB: the reference publishes Entity:SetNetworkOrigin as a TWO-step write on
// the client -- the networked origin field AND the absolute position (which
// runs CalcAbsolutePosition, clears the dirty-transform flag, updates the
// coordinate frame and transforms into the parent's local space).  Writing
// only the network field leaves the networked coordinate and the actually
// DRAWN position out of sync, which shows as an entity that is visible one
// frame and not the next while it is being moved.  Kept inside this binding on
// purpose: the engine's own SetNetworkOrigin is reached from the network
// receive path, where the second write does not belong.
static int CBaseEntity_SetNetworkOrigin (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const Vector &vecOrigin = luaL_checkvector(L, 2);
#ifdef CLIENT_DLL
  pEntity->SetNetworkOrigin(vecOrigin);
  pEntity->SetAbsOrigin(vecOrigin);
#else
  pEntity->SetAbsOrigin(vecOrigin);
#endif
  return 0;
}

/*
** HL2SB (2026-10-16) GMod compat: Entity:GetParentAttachment().
**
** Reference behavior: the GMod server binding answers the entity's
** m_iParentAttachment byte.  This engine has the same
** field with the same inline accessor on both realms
** (baseentity.h:1983 / c_baseentity.h:2115) and already exposes
** Entity:SetParent( parent, attachment ) with the -1 "keep current" default
** (lbaseentity_shared.cpp, GMod parity pass).  The GMod bone-manipulation
** widget axis script reads the attachment back off its parent
** (widget_bonemanip_*'s CalcAbsolutePosition / OnArrowDragged).
*/
static int CBaseEntity_GetParentAttachment (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->GetParentAttachment());
  return 1;
}

static CBaseEntity *OPGM_CheckTransformEntity( lua_State *L )
{
#ifdef CLIENT_DLL
  if ( !HL2SB_IsEntityUserdata( L, 1 ) )
  {
    luaL_typerror( L, 1, "Entity" );
    return NULL;
  }
  CBaseEntity *pEntity = lua_toentity( L, 1 );
  if ( !pEntity )
    luaL_error( L, "Tried to use a NULL entity!" );
  return pEntity;
#else
  return luaL_checkentity( L, 1 );
#endif
}

#ifdef CLIENT_DLL
static IPhysicsObject *OPGM_ClientTransformBody( CBaseEntity *pEntity )
{
  if ( pEntity->GetMoveType() == MOVETYPE_NONE )
    return NULL;
  IPhysicsObject *pObject = pEntity->VPhysicsGetObject();
  if ( !pObject || dynamic_cast<C_ClientRagdoll *>( pEntity ) )
    return NULL;

  // Moving the first body alone would break a ragdoll or a wheeled vehicle.
  ClientClass *pClass = pEntity->GetClientClass();
  const char *pszName = pClass ? pClass->GetName() : NULL;
  if ( pszName && ( !Q_strcmp( pszName, "CRagdollProp" ) ||
                    !Q_strcmp( pszName, "CRagdollPropAttached" ) ||
                    !Q_strcmp( pszName, "CHL2MPRagdoll" ) ||
                    !Q_strcmp( pszName, "CPropJeep" ) ||
                    !Q_strcmp( pszName, "CPropJeepEpisodic" ) ) )
    return NULL;
  return pObject;
}
#endif

// HL2SB (2026-09-21): GMod's Entity:SetPos moves the entity's PHYSICS OBJECT
// with it (wiki: everything except ragdolls).  This was a bare SetAbsOrigin,
// which leaves the vphysics object at the old position -- and for a
// PhysicsInit(SOLID_VPHYSICS) scripted entity like scp173 the physics shadow
// then dragged the entity straight back every tick, so TeleportToPos's
// SetPos could never move it: the statue stood still forever.  Route through
// Teleport(), which moves both the networked origin and the vphysics object.
// HL2SB: non-static - the Vehicle metatable overrides SetPos with this same
// parent-aware handler (see lvehicle_shared.cpp).
int CBaseEntity_SetPos (lua_State *L) {
  CBaseEntity *pEntity = OPGM_CheckTransformEntity( L );
  const Vector &vecOrigin = luaL_checkvector(L, 2);
#ifdef GAME_DLL
  if ( pEntity->GetMoveParent() )
  {
    // GMod's binding additionally runs Teleport after SetAbsOrigin for a
    // parented child (the entity-vtable Teleport call), and the fork's
    // TeleportEntity physics branch is what re-seats the vphysics shadow at
    // the new abs transform.  SetAbsOrigin alone only fixes the logical
    // origin - the physical box stayed where the throw landed (inside the
    // NPC), and the NPC then walks into its own stuck C4 and stops: the
    // "stuck to NPC, cannot move" report.  Replicate the shadow move here;
    // the full Teleport cannot be used (its UTIL_SetOrigin writes parent-
    // LOCAL, undoing the conversion above).
    pEntity->SetAbsOrigin( vecOrigin );
    IPhysicsObject *pPhys = pEntity->VPhysicsGetObject();
    if ( pPhys && !pPhys->IsStatic() )
      pPhys->SetPosition( pEntity->GetAbsOrigin(), pEntity->GetAbsAngles(), true );
  }
  else
  {
    // Set the origin before Teleport snapshots it. Moving one constrained
    // part (e.g. a wheel during assembly) must not translate the whole rig.
    if ( pEntity->GetMoveType() == MOVETYPE_VPHYSICS && pEntity->VPhysicsGetObject() && !lua_entityisvehicle( pEntity ) )
    {
      CBaseAnimating *animating = pEntity->GetBaseAnimating();
      if ( !animating || !animating->IsRagdoll() )
        pEntity->SetAbsOrigin( vecOrigin );
    }
    pEntity->Teleport( &vecOrigin, NULL, NULL );
  }
#else
  const float flLimit = k_flMaxEntityPosCoord * 8.0f;
  for ( int i = 0; i < 3; ++i )
  {
    if ( !( vecOrigin[i] > -flLimit && vecOrigin[i] < flLimit ) )
    {
      Warning( "%s[%i]:SetPos( %f %f %f ): Ignoring unreasonable position.\n",
               pEntity->GetDebugName(), pEntity->entindex(), vecOrigin.x, vecOrigin.y, vecOrigin.z );
      return 0;
    }
  }

  pEntity->SetAbsOrigin( vecOrigin );
  // A frozen body still moves explicitly. Its rotation may already differ
  // from the entity's, so preserve the physics transform's other component.
  if ( IPhysicsObject *pObject = OPGM_ClientTransformBody( pEntity ) )
  {
    QAngle angPhysics;
    pObject->GetPosition( NULL, &angPhysics );
    pObject->SetPosition( vecOrigin, angPhysics, true );
  }
#endif
  return 0;
}

static int CBaseEntity_GetPos (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity(L, 1);
#ifdef CLIENT_DLL
  // Follow the Lua override, without applying subclass-specific render transforms.
  lua_pushvector(L, entity->CBaseEntity::GetRenderOrigin());
#else
  lua_pushvector(L, entity->GetAbsOrigin());
#endif
  return 1;
}

static int CBaseEntity_SetAbsQueriesValid (lua_State *L) {
  CBaseEntity::SetAbsQueriesValid(luaL_checkboolean(L, 1));
  return 0;
}

static int CBaseEntity_SetAbsVelocity (lua_State *L) {
  luaL_checkentity(L, 1)->SetAbsVelocity(luaL_checkvector(L, 2));
  return 0;
}

static int CBaseEntity_SetAIWalkable (lua_State *L) {
  luaL_checkentity(L, 1)->SetAIWalkable(luaL_checkboolean(L, 2));
  return 0;
}

static int CBaseEntity_SetAllowPrecache (lua_State *L) {
  CBaseEntity::SetAllowPrecache(luaL_checkboolean(L, 1));
  return 0;
}

static int CBaseEntity_SetAnimatedEveryTick (lua_State *L) {
  luaL_checkentity(L, 1)->SetAnimatedEveryTick(luaL_checkboolean(L, 2));
  return 0;
}

static int CBaseEntity_SetAnimTime (lua_State *L) {
  luaL_checkentity(L, 1)->SetAnimTime(luaL_checknumber(L, 2));
  return 0;
}

static int CBaseEntity_SetBaseVelocity (lua_State *L) {
  luaL_checkentity(L, 1)->SetBaseVelocity(luaL_checkvector(L, 2));
  return 0;
}

static int CBaseEntity_SetBlocksLOS (lua_State *L) {
  luaL_checkentity(L, 1)->SetBlocksLOS(luaL_checkboolean(L, 2));
  return 0;
}

static int CBaseEntity_SetCheckUntouch (lua_State *L) {
  luaL_checkentity(L, 1)->SetCheckUntouch(luaL_checkboolean(L, 2));
  return 0;
}

static int CBaseEntity_SetClassname (lua_State *L) {
  luaL_checkentity(L, 1)->SetClassname(luaL_checkstring(L, 2));
  return 0;
}

static int SetLuaCollisionBounds( lua_State *L, bool bWorldSpace ) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  Vector vecFirst = luaL_checkvector( L, 2 );
  Vector vecSecond = luaL_checkvector( L, 3 );
  // World-space bounds are axis-aligned. Only translate their origin.
  if ( bWorldSpace )
  {
    vecFirst -= pEntity->GetAbsOrigin();
    vecSecond -= pEntity->GetAbsOrigin();
  }

  // Lua accepts opposite corners in either order on each axis.
  Vector vecMins, vecMaxs;
  VectorMin( vecFirst, vecSecond, vecMins );
  VectorMax( vecFirst, vecSecond, vecMaxs );
  if ( luaL_testudata( L, 4, "Vector" ) )
  {
    const Vector &vecOffset = luaL_checkvector( L, 4 );
    vecMins -= vecOffset;
    vecMaxs -= vecOffset;
  }
  pEntity->SetCollisionBounds( vecMins, vecMaxs );
  return 0;
}

static int CBaseEntity_SetCollisionBounds (lua_State *L) {
  return SetLuaCollisionBounds( L, false );
}

static int CBaseEntity_SetCollisionBoundsWS (lua_State *L) {
  return SetLuaCollisionBounds( L, true );
}

static int CBaseEntity_SetCollisionGroup (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity(L, 1);
  const int group = HL2SB_EntityNumberToInt(luaL_checknumber(L, 2));
  // GMod clamps to 33, but Box transmits m_CollisionGroup in five unsigned
  // bits. Keep the value representable on both sides of that send table.
  entity->SetCollisionGroup(clamp(group, static_cast<int>(COLLISION_GROUP_NONE), 31));
  return 0;
}

static int CBaseEntity_SetEffectEntity (lua_State *L) {
  luaL_checkentity(L, 1)->SetEffectEntity(luaL_checkentity(L, 2));
  return 0;
}

static int CBaseEntity_SetEffects (lua_State *L) {
  luaL_checkentity(L, 1)->SetEffects(luaL_checkint(L, 2));
  return 0;
}

static int CBaseEntity_SetEFlags (lua_State *L) {
  luaL_checkentity(L, 1)->SetEFlags(luaL_checkint(L, 2));
  return 0;
}

static int CBaseEntity_SetFriction (lua_State *L) {
  luaL_checkentity(L, 1)->SetFriction(luaL_checknumber(L, 2));
  return 0;
}

#ifdef CLIENT_DLL
static int OPGM_EntityGetFriction( lua_State *L ) {
  lua_pushnumber( L, luaL_checkentity( L, 1 )->GetFriction() );
  return 1;
}

static int OPGM_EntitySetElasticity( lua_State * ) {
  // Only the server changes the networked elasticity.
  return 0;
}
#endif

static int CBaseEntity_SetGravity (lua_State *L) {
  luaL_checkentity(L, 1)->SetGravity(luaL_checknumber(L, 2));
  return 0;
}

static int CBaseEntity_SetGroundChangeTime (lua_State *L) {
  luaL_checkentity(L, 1)->SetGroundChangeTime(luaL_checknumber(L, 2));
  return 0;
}

static int CBaseEntity_SetGroundEntity (lua_State *L) {
  /* HL2SB (2026-10-04): GMod accepts the NULL sentinel here and the
  ** portalgun clears carried props with ent:SetGroundEntity( NULL ) - the
  ** old luaL_checkentity rejected it with "CBaseEntity expected, got NULL
  ** entity" and killed the portal Touch callback every time. */
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  CBaseEntity *pGround = lua_isnil(L, 2) ? NULL : lua_toentity(L, 2);
  pEntity->SetGroundEntity( pGround );
  return 0;
}

static int CBaseEntity_SetHealth (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity(L, 1);
  const double value = luaL_checknumber(L, 2);
  const int health = value >= -2147483648.0 && value < 2147483648.0 ? (int)value : (-2147483647 - 1);
#ifdef CLIENT_DLL
  entity->m_iHealth = health;
#endif
  entity->SetHealth(health);
  return 0;
}

static int CBaseEntity_SetLocalAngles (lua_State *L) {
  luaL_checkentity(L, 1)->SetLocalAngles(luaL_checkangle(L, 2));
  return 0;
}

static int CBaseEntity_SetLocalAngularVelocity (lua_State *L) {
  luaL_checkentity(L, 1)->SetLocalAngularVelocity(luaL_checkangle(L, 2));
  return 0;
}

static int CBaseEntity_SetLocalOrigin (lua_State *L) {
  luaL_checkentity(L, 1)->SetLocalOrigin(luaL_checkvector(L, 2));
  return 0;
}

static int CBaseEntity_SetLocalVelocity (lua_State *L) {
  luaL_checkentity(L, 1)->SetLocalVelocity(luaL_checkvector(L, 2));
  return 0;
}

static int CBaseEntity_SetModel (lua_State *L) {
#ifdef CLIENT_DLL
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszModel = luaL_checkstring(L, 2);
  // Never pass map filenames or unknown inline brush indices to LoadModel.
  if ( !pszModel[0] || pszModel[0] == ' ' || !pszModel[1] || V_stristr( pszModel, ".bsp" ) ||
       ( pszModel[0] == '*' && modelinfo->GetModelIndex( pszModel ) == -1 ) )
    return 0;

  extern bool OPGM_SetClientsideModel( C_BaseEntity *entity, const char *name, bool bClientProp );
  const bool bClientProp = dynamic_cast<C_PhysPropClientside *>( pEntity ) != NULL;
  if ( ( bClientProp || luaL_testudata( L, 1, "CSEnt" ) ) &&
       OPGM_SetClientsideModel( pEntity, pszModel, bClientProp ) )
    return 0;

  // HL2SB: make the model actually loadable first.  The minecraft SWEP
  // re-models its viewmodel in the same frame the weapon deploys -- the server
  // already precached the block model, but the client's model dictionary may
  // not have the string-table entry yet, GetModelIndex() is -1 and
  // C_BaseAnimating::SetModel fails, leaving the VM modelless. Load on demand like
  // the ClientsideModel path (lbaseflex_shared.cpp) does.
  if ( pszModel != NULL && pszModel[0] != '\0' && modelinfo->GetModelIndex( pszModel ) == -1 )
  {
    model_t *pModel = ( model_t * )engine->LoadModel( pszModel, true );
    if ( pModel != NULL )
      modelinfo->RegisterDynamicModel( pszModel, true );
  }

  lua_pushboolean(L, pEntity->SetModel(pszModel));
  return 1;
#else
  // HL2SB GMod compat: GMod's Entity:SetModel( model ) may name a model the map
  // never precached, and GMod copes with that; this fork's UTIL_SetModel() path
  // raises a fatal Engine Error instead:
  //     110/ - ent_nyan_bomb: UTIL_SetModel: not precached:
  //     models/props_c17/SuitCase001a.mdl
  // which is exactly what happened when the Nyan Gun's R threw its bomb.
  // GMod only precaches unregistered models. Already indexed models can
  // skip the repeated model sound and animation event scan.
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszModel = luaL_checkstring(L, 2);

  if ( pszModel != NULL && pszModel[0] != '\0' && modelinfo->GetModelIndex( pszModel ) == -1 )
  {
    pEntity->PrecacheModel( pszModel );
  }

  pEntity->SetModel( pszModel );
  return 0;
#endif
}

static int CBaseEntity_SetModelIndex (lua_State *L) {
  luaL_checkentity(L, 1)->SetModelIndex(luaL_checkint(L, 2));
  return 0;
}

static int CBaseEntity_SetModelName (lua_State *L) {
  string_t name = AllocPooledString( luaL_checkstring( L, 2 ) );
  luaL_checkentity(L, 1)->SetModelName(name);
  return 0;
}

static int CBaseEntity_SetMoveCollide (lua_State *L) {
  luaL_checkentity(L, 1)->SetMoveCollide((MoveCollide_t)luaL_checkint(L, 2));
  return 0;
}

static int CBaseEntity_SetMoveType (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity(L, 1);
  const int value = HL2SB_EntityNumberToInt(luaL_checknumber(L, 2));
  const MoveType_t moveType = static_cast<MoveType_t>(
    clamp(value, static_cast<int>(MOVETYPE_NONE), static_cast<int>(MOVETYPE_LAST)));
  // The optional move-collision argument is a Box extension.
  entity->SetMoveType(moveType, static_cast<MoveCollide_t>(luaL_optint(L, 3, MOVECOLLIDE_DEFAULT)));
  return 0;
}

static int CBaseEntity_SetNextThink (lua_State *L) {
  luaL_checkentity(L, 1)->SetNextThink(luaL_checknumber(L, 2));
  return 0;
}

static int CBaseEntity_SetOwnerEntity (lua_State *L) {
  luaL_checkentity(L, 1)->SetOwnerEntity(luaL_checkentity(L, 2));
  return 0;
}

// HL2SB GMod SWEP compat: GMod names this SetOwner.
//
// GMod accepts NULL here - "Entity:SetOwner( nil )" clears the owner, which is exactly what
// cod_c4 does when a thrown charge sticks to a surface
// (addons/cod_c4/lua/entities/cod-c4/init.lua:306 self:SetOwner( nil )).  Demanding a real
// entity made that call raise "bad argument #1 to 'SetOwner' (CBaseEntity expected, got NULL
// entity)" from inside the collision timer, once per collision.
static int CBaseEntity_SetOwner (lua_State *L) {
  // GMod's SetOwner takes a player or an entity; both are accepted here, and NULL clears it.
  CBaseEntity *pOwner = lua_toplayer(L, 2);

  if (pOwner == NULL)
    pOwner = lua_toentity(L, 2);

  luaL_checkentity(L, 1)->SetOwnerEntity(pOwner);
  return 0;
}

// Check the proposed hierarchy before any mutation. Existing parent links
// may also come from maps, so reject a cycle anywhere in the chain.
static bool HL2SB_CanSetParent( CBaseEntity *entity, CBaseEntity *parent ) {
  if ( entity->entindex() == 0 )
    return false;

  CBaseEntity *fast = parent;
  for ( CBaseEntity *ancestor = parent; ancestor; ancestor = ancestor->GetMoveParent() ) {
    if ( ancestor == entity )
      return false;
    if ( fast ) {
      fast = fast->GetMoveParent();
      if ( fast )
        fast = fast->GetMoveParent();
    }
    if ( fast && fast == ancestor->GetMoveParent() )
      return false;
  }
  return true;
}

static int OPGM_EntitySetAttachment( lua_State *L )
{
#ifndef CLIENT_DLL
  CSprite *sprite = dynamic_cast< CSprite * >( luaL_checkentity( L, 1 ) );
  if ( !sprite )
    return 0;

  if ( !lua_isnoneornil( L, 2 ) && !HL2SB_IsEntityUserdata( L, 2 ) )
    return luaL_typerror( L, 2, "Entity" );
  CBaseEntity *parent = lua_toentity( L, 2 );
  if ( !parent || !HL2SB_CanSetParent( sprite, parent ) )
    return 0;

  const double index = lua_type( L, 3 ) == LUA_TNUMBER ? lua_tonumber( L, 3 ) : 0.0;
  if ( !( index > -2.0 && index < 256.0 ) )
    return luaL_argerror( L, 3, "attachment index out of range" );

  sprite->SetAttachment( parent, (int)index );
#endif
  return 0;
}

static int OPGM_EntityIsScripted( lua_State *L )
{
  CBaseEntity *entity = luaL_checkentity( L, 1 );
  CBaseCombatWeapon *weapon = entity->MyCombatWeaponPointer();
  const CBaseScripted *scripted = dynamic_cast< const CBaseScripted * >( entity );
  bool isScripted = scripted != NULL || ( weapon && weapon->IsScripted() );
#ifdef CLIENT_DLL
  extern bool LuaNPCDispatchesRenderOverride( C_BaseAnimating *entity );
  if ( !isScripted && entity->IsNPC() )
    isScripted = LuaNPCDispatchesRenderOverride( entity->GetBaseAnimating() );
#else
  isScripted = isScripted || IsLuaEntityFactory( entity->GetClassname() );
#endif
  lua_pushboolean( L, isScripted );
  return 1;
}

// Change the movement hierarchy without recomputing the local transform.
static int OPGM_EntitySetMoveParent( lua_State *L ) {
#ifndef CLIENT_DLL
  CBaseEntity *entity = luaL_checkentity( L, 1 );
  CBaseEntity *parent = luaL_checkentity( L, 2 );
  if ( !HL2SB_CanSetParent( entity, parent ) )
    return 0;
  if ( CBaseEntity *oldParent = entity->GetMoveParent() )
    UnlinkChild( oldParent, entity );
  LinkChild( parent, entity );
#endif
  return 0;
}

// HL2SB: GMod's Entity:SetParent( parent = NULL, attachment = 0 ) - a missing or nil
// parent CLEARS the parent instead of raising.  cod_c4 opens its explosion with
//     if IsValid( self:GetParent() ) then self:SetParent() end
// (addons/cod_c4/lua/entities/cod-c4/init.lua:83-85), i.e. a no-argument call, and the
// charge sticks to walls by re-parenting it (same file:266/334).
static int CBaseEntity_SetParent (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  if ( !lua_isnoneornil( L, 2 ) && !HL2SB_IsEntityUserdata( L, 2 ) )
    return luaL_typerror( L, 2, "Entity" );
  CBaseEntity *pParent = lua_toentity(L, 2);
  if ( !HL2SB_CanSetParent( pEntity, pParent ) )
    return 0;

  // The client and server use different defaults for an omitted attachment.
#ifdef CLIENT_DLL
  int iAttachment = 0;
  if ( lua_type( L, 3 ) == LUA_TNUMBER )
    iAttachment = HL2SB_EntityNumberToInt( lua_tonumber( L, 3 ) );
#else
  int iAttachment = -1;
  if ( lua_isnumber( L, 3 ) )
    iAttachment = HL2SB_EntityNumberToInt( lua_tonumber( L, 3 ) );
#endif
  if ( iAttachment < -1 || iAttachment > 255 )
    return luaL_argerror( L, 3, "attachment index out of range" );

  pEntity->SetParent(pParent, iAttachment);
  return 0;
}

// Bone length is measured between the current bone and its studio parent.
static int CBaseEntity_BoneLength (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity( L, 1 );
  CBaseAnimating *animating = entity->GetBaseAnimating();
  if ( animating == NULL )
    return 0;
  const int bone = luaL_checkint( L, 2 );
  CStudioHdr *hdr = animating->GetModelPtr();
  if ( hdr == NULL || bone < 0 || bone >= hdr->numbones() )
    return 0;
  const int parent = hdr->pBone( bone )->parent;
  if ( parent < 1 )
  {
    lua_pushnumber( L, 0 );
    return 1;
  }
  Vector position, parentPosition;
  QAngle angles;
  animating->GetBonePosition( bone, position, angles );
  animating->GetBonePosition( parent, parentPosition, angles );
  lua_pushnumber( L, position.DistTo( parentPosition ) );
  return 1;
}

static int CBaseEntity_EnableCustomCollisions (lua_State *L) {
  luaL_checkentity( L, 1 )->AddSolidFlags( FSOLID_CUSTOMRAYTEST | FSOLID_CUSTOMBOXTEST );
  return 0;
}

static int CBaseEntity_FollowBone (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);

  if ( !lua_isnoneornil( L, 2 ) && !HL2SB_IsEntityUserdata( L, 2 ) )
    return luaL_typerror( L, 2, "Entity" );
  CBaseEntity *pParent = lua_toentity(L, 2);
  if ( !HL2SB_CanSetParent( pEntity, pParent ) )
    return 0;

  if (pParent == NULL)
  {
    pEntity->RemoveEffects( EF_FOLLOWBONE );
    pEntity->SetParent( NULL, -1 );
    return 0;
  }

  int iBone = HL2SB_EntityNumberToInt( luaL_optnumber( L, 3, 0 ) );
  if ( iBone < 0 || iBone > 255 )
  {
    luasrc_LuaWarnMsgF( "FollowBone: bone index %d out of range (0-255)\n", iBone );
    iBone = 0;
  }

  pEntity->AddEffects( EF_FOLLOWBONE );
  pEntity->SetParent( pParent, iBone );
  return 0;
}

static int CBaseEntity_SetPlayerSimulated (lua_State *L) {
  luaL_checkentity(L, 1)->SetPlayerSimulated(luaL_checkplayer(L, 2));
  return 0;
}

static int CBaseEntity_SetPredictionEligible (lua_State *L) {
  luaL_checkentity(L, 1)->SetPredictionEligible(luaL_checkboolean(L, 2));
  return 0;
}

static int CBaseEntity_SetPredictionPlayer (lua_State *L) {
  CBaseEntity::SetPredictionPlayer(luaL_checkplayer(L, 1));
  return 0;
}

static int CBaseEntity_SetRenderColor (lua_State *L) {
  luaL_checkentity(L, 1)->SetRenderColor(luaL_checknumber(L, 2), luaL_checknumber(L, 3), luaL_checknumber(L, 4), luaL_optnumber(L, 5, 255));
  return 0;
}

// HL2SB GMod compat: Entity:GetRenderColor().
//
// GMod's sent_ball stores its colour through NetworkVar( "Vector", 0, "BallColor" )
// and its CLIENT-side ENT:Draw reads it back with GetBallColor().  The engine-side
// shim maps that onto m_clrRender (see HL2SB_EntityNetworkVar in lsrcinit.cpp),
// and this is the read half -- it returns GMod's 0..1 Vector (the same units
// SetRenderColor takes), not the 0..255 color32.
static int CBaseEntity_GetRenderColor (lua_State *L) {
  color32 clr = luaL_checkentity(L, 1)->GetRenderColor();
  lua_pushvector(L, Vector( clr.r / 255.0f, clr.g / 255.0f, clr.b / 255.0f ));
  return 1;
}

// HL2SB GMod compat: Entity:GetColor() / Entity:SetColor( Color ).
//
// GMod's pair.  In-tree GMod Lua already calls them (duplicator.lua:207/299,
// constraint.lua's ropes) and they were nil, and SCP-096's door-breaking tail
// copies a door's look onto the debris prop it spawns:
//
//     door:SetSkin( v:GetSkin() ); door:SetColor( v:GetColor() );
//     door:SetMaterial( v:GetMaterial() )
//
// so the first broken door killed the bot's AI thread with "attempt to call a nil
// value (method 'GetColor')".  GetRenderColor() above stays as it is on purpose:
// it answers a normalised Vector for the sent_ball NetworkVar shim, this one
// answers GMod's 0..255 Color.
static int CBaseEntity_GetColor (lua_State *L) {
  color32 clr = luaL_checkentity(L, 1)->GetRenderColor();
  lua_pushcolor(L, lua_Color( clr.r, clr.g, clr.b, clr.a ));
  return 1;
}

static int CBaseEntity_GetCycle (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  lua_CBaseAnimating *pAnimating = pEntity->GetBaseAnimating();
  lua_pushnumber( L, pAnimating && !pEntity->IsMarkedForDeletion() ? pAnimating->GetCycle() : 0 );
  return 1;
}

static int CBaseEntity_GetSequence (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  lua_CBaseAnimating *pAnimating = pEntity->GetBaseAnimating();
  lua_pushinteger( L, pAnimating && !pEntity->IsMarkedForDeletion() ? pAnimating->GetSequence() : 0 );
  return 1;
}

static int CBaseEntity_GetSequenceName (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  lua_CBaseAnimating *pAnimating = pEntity->GetBaseAnimating();
  if ( !pAnimating || pEntity->IsMarkedForDeletion() ) {
    lua_pushstring( L, "" );
    return 1;
  }
  lua_pushstring( L, pAnimating->GetSequenceName( luaL_checkint( L, 2 ) ) );
  return 1;
}

static IHL2SBBrushSurfaceInfo *s_pBrushSurfaceInfo = NULL;

void HL2SB_BrushSurfaceConnect( CreateInterfaceFn factory ) {
  s_pBrushSurfaceInfo = factory ? static_cast<IHL2SBBrushSurfaceInfo *>( factory( HL2SB_BRUSH_SURFACE_INFO_VERSION, NULL ) ) : NULL;
}

static int OPGM_EntityGetBrushPlaneCount( lua_State *L )
{
  CBaseEntity *entity = luaL_checkentity( L, 1 );
  const model_t *model = entity->GetModel();
  lua_pushnumber( L, modelinfo && model ? modelinfo->GetBrushModelPlaneCount( model ) : 0 );
  return 1;
}

static int OPGM_EntityGetBrushPlane( lua_State *L )
{
  CBaseEntity *entity = luaL_checkentity( L, 1 );
  const double index = luaL_checknumber( L, 2 );
  const model_t *model = entity->GetModel();
  if ( !modelinfo || !model || modelinfo->GetModelType( model ) != mod_brush ||
       !( index > -1.0 && index < 2147483648.0 ) )
    return 0;

  const int planeIndex = (int)index;
  if ( planeIndex >= modelinfo->GetBrushModelPlaneCount( model ) )
    return 0;

  Vector origin;
  cplane_t plane;
  modelinfo->GetBrushModelPlane( model, planeIndex, plane, &origin );
  lua_pushvector( L, origin );
  lua_pushvector( L, plane.normal );
  lua_pushnumber( L, plane.dist );
  return 3;
}

static int HL2SB_SurfaceIndex( lua_State *L ) {
  return *static_cast<int *>( luaL_checkudata( L, 1, "SurfaceInfo" ) );
}

static int HL2SB_SurfaceGetMaterial( lua_State *L ) {
  const int surface = HL2SB_SurfaceIndex( L );
  lua_pushmaterial( L, s_pBrushSurfaceInfo ? s_pBrushSurfaceInfo->GetMaterial( surface ) : NULL );
  return 1;
}

static int HL2SB_SurfaceGetVertices( lua_State *L ) {
  const int surface = HL2SB_SurfaceIndex( L );
  const int count = s_pBrushSurfaceInfo ? s_pBrushSurfaceInfo->GetVertexCount( surface ) : 0;
  lua_createtable( L, count, 0 );
  for ( int i = 0; i < count; ++i ) {
    Vector position;
    if ( s_pBrushSurfaceInfo->GetVertex( surface, i, position ) ) {
      lua_pushvector( L, position );
      lua_rawseti( L, -2, i + 1 );
    }
  }
  return 1;
}

static int HL2SB_SurfaceHasFlag( lua_State *L, unsigned int flag ) {
  const int surface = HL2SB_SurfaceIndex( L );
  lua_pushboolean( L, s_pBrushSurfaceInfo && ( s_pBrushSurfaceInfo->GetFlags( surface ) & flag ) != 0 );
  return 1;
}
static int HL2SB_SurfaceIsNoDraw( lua_State *L ) { return HL2SB_SurfaceHasFlag( L, 0x10 ); }
static int HL2SB_SurfaceIsSky( lua_State *L ) { return HL2SB_SurfaceHasFlag( L, 0x04 ); }
static int HL2SB_SurfaceIsWater( lua_State *L ) { return HL2SB_SurfaceHasFlag( L, 0x10000 ); }

static const luaL_Reg HL2SB_SurfaceMethods[] = {
  { "GetMaterial", HL2SB_SurfaceGetMaterial },
  { "GetVertices", HL2SB_SurfaceGetVertices },
  { "IsNoDraw", HL2SB_SurfaceIsNoDraw },
  { "IsSky", HL2SB_SurfaceIsSky },
  { "IsWater", HL2SB_SurfaceIsWater },
  { NULL, NULL }
};

static int CBaseEntity_GetBrushSurfaces( lua_State *L ) {
  CBaseEntity *entity = luaL_checkentity( L, 1 );
  if ( entity->IsMarkedForDeletion() || !s_pBrushSurfaceInfo ) return 0;
  const model_t *model = entity->GetModel();
  const int count = s_pBrushSurfaceInfo->GetSurfaceCount( model );
  if ( count < 0 ) return 0;
  lua_createtable( L, count, 0 );
  for ( int i = 0; i < count; ++i ) {
    int *surface = static_cast<int *>( lua_newuserdata( L, sizeof( int ) ) );
    *surface = s_pBrushSurfaceInfo->GetSurfaceIndex( model, i );
    luaL_getmetatable( L, "SurfaceInfo" );
    lua_setmetatable( L, -2 );
    lua_rawseti( L, -2, i + 1 );
  }
  return 1;
}

int HL2SB_EntityGetMaterials (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  const model_t *pModel = pEntity->GetModel();
  lua_newtable( L );
  if ( pModel == NULL || modelinfo == NULL )
    return 1;

  const int modelType = modelinfo->GetModelType( pModel );
  if ( modelType != mod_studio && modelType != mod_brush )
    return 1;
  if ( modelType == mod_studio && modelinfo->GetStudiomodel( pModel ) == NULL )
    return 1;
  int count = modelType == mod_studio ? 128 : modelinfo->GetModelMaterialCount( pModel );
  count = clamp( count, 0, 128 );
  if ( count == 0 )
    return 1;
  CUtlVector<IMaterial *> materials;
  materials.SetCount( count + 1 );
  for ( int i = 0; i <= count; ++i )
    materials[i] = NULL;
  modelinfo->GetModelMaterials( pModel, count, materials.Base() );
  for ( int i = 0; i < count && materials[i] != NULL; ++i ) {
    lua_pushstring( L, materials[i]->GetName() );
    lua_rawseti( L, -2, i + 1 );
  }
  return 1;
}

static int CBaseEntity_SetColor (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  lua_Color clr = luaL_checkcolor(L, 2);

  pEntity->SetRenderColor( clr.r(), clr.g(), clr.b(), clr.a() );
  return 0;
}

static int CBaseEntity_GetColor4Part (lua_State *L) {
  color32 clr = luaL_checkentity(L, 1)->GetRenderColor();
  lua_pushinteger(L, clr.r);
  lua_pushinteger(L, clr.g);
  lua_pushinteger(L, clr.b);
  lua_pushinteger(L, clr.a);
  return 4;
}

static int CBaseEntity_SetColor4Part (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  pEntity->SetRenderColor(
    (int)luaL_checknumber(L, 2),
    (int)luaL_checknumber(L, 3),
    (int)luaL_checknumber(L, 4),
    (int)luaL_optnumber(L, 5, 255) );
  return 0;
}

// Material accessors share the entity variable transport defined below.
static int CBaseEntity_GetMaterial( lua_State *L );
static int CBaseEntity_SetMaterial( lua_State *L );

// HL2SB GMod compat: Entity:SetSkin( n ) / Entity:GetSkin().
//
// GMod's Lua entities declare skin as a plain property; this fork only had the
// CBaseAnimating:SetSkin panel-side binding, which is unreachable from an entity
// userdata (its metatable is CBaseEntity).  GMod's sent_ball pitches its
// NetworkVar( "Float", 0, "BallSize" ) on m_nSkin -- a sprite entity never reads
// the skin -- so these go through lua_toanimating(), which dynamic_casts the
// handle's entity to C_BaseAnimating/CBaseAnimating and returns NULL for an
// entity that is not one.  That cast is done in game/*/lua/lbaseanimating.cpp
// with real RTTI, so this never produces a bogus pointer.
//
// m_nSkin lives on CBaseAnimating as a CNetworkVar, so writing it here is what
// carries the value to the other realm.
static lua_CBaseAnimating *HL2SB_EntityAsAnimating (lua_State *L, int narg) {
  return lua_toanimating( L, narg );
}

int HL2SB_EntitySetSkin( lua_State *L ) {
  luaL_checkentity( L, 1 );
  lua_CBaseAnimating *pAnimating = HL2SB_EntityAsAnimating( L, 1 );
  if ( pAnimating != NULL ) {
    const double skin = luaL_checknumber( L, 2 );
    if ( skin > -2147483649.0 && skin < 2147483648.0 )
      pAnimating->m_nSkin = static_cast<int>( skin );
  }
  return 0;
}

static int CBaseEntity_GetSkin (lua_State *L) {
  lua_CBaseAnimating *pAnimating = HL2SB_EntityAsAnimating( L, 1 );
  lua_pushinteger( L, ( pAnimating != NULL ) ? pAnimating->m_nSkin : 0 );
  return 1;
}

static int CBaseEntity_SetRenderColorA (lua_State *L) {
  luaL_checkentity(L, 1)->SetRenderColorA(luaL_checknumber(L, 2));
  return 0;
}

static int CBaseEntity_SetRenderColorB (lua_State *L) {
  luaL_checkentity(L, 1)->SetRenderColorB(luaL_checknumber(L, 2));
  return 0;
}

static int CBaseEntity_SetRenderColorG (lua_State *L) {
  luaL_checkentity(L, 1)->SetRenderColorG(luaL_checknumber(L, 2));
  return 0;
}

static int CBaseEntity_SetRenderColorR (lua_State *L) {
  luaL_checkentity(L, 1)->SetRenderColorR(luaL_checknumber(L, 2));
  return 0;
}

static int CBaseEntity_SetSimulatedEveryTick (lua_State *L) {
  luaL_checkentity(L, 1)->SetSimulatedEveryTick(luaL_checkboolean(L, 2));
  return 0;
}

static int CBaseEntity_SetSimulationTime (lua_State *L) {
  luaL_checkentity(L, 1)->SetSimulationTime(luaL_checknumber(L, 2));
  return 0;
}

static int CBaseEntity_SetSolid (lua_State *L) {
  // GMod clamps the solid type into the enum's range instead of handing raw
  // script numbers to SetSolid.
  int nSolidType = luaL_checkint(L, 2);
  if ( nSolidType < 0 )
    nSolidType = 0;
  else if ( nSolidType > 6 )
    nSolidType = 6;
  luaL_checkentity(L, 1)->SetSolid((SolidType_t)nSolidType);
  return 0;
}

static int CBaseEntity_SetSolidFlags (lua_State *L) {
  luaL_checkentity(L, 1)->SetSolidFlags(luaL_checkint(L, 2));
  return 0;
}

static int CBaseEntity_SetTextureFrameIndex (lua_State *L) {
  luaL_checkentity(L, 1)->SetTextureFrameIndex(luaL_checkint(L, 2));
  return 0;
}

static int CBaseEntity_SetViewOffset (lua_State *L) {
  luaL_checkentity(L, 1)->SetViewOffset(luaL_checkvector(L, 2));
  return 0;
}

static int CBaseEntity_SetWaterLevel (lua_State *L) {
  luaL_checkentity(L, 1)->SetWaterLevel(luaL_checkint(L, 2));
  return 0;
}

static int CBaseEntity_SetWaterType (lua_State *L) {
  luaL_checkentity(L, 1)->SetWaterType(luaL_checkint(L, 2));
  return 0;
}

static int CBaseEntity_ShouldCollide (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->ShouldCollide(luaL_checkint(L, 2), luaL_checkint(L, 3)));
  return 1;
}

static int CBaseEntity_ShouldSavePhysics (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->ShouldSavePhysics());
  return 1;
}

static int CBaseEntity_Spawn (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  if ( LuaEntityPendingRemoval( pEntity ) )
    return 0;
#ifdef CLIENT_DLL
  pEntity->Spawn();
#else
  DispatchSpawn( pEntity );
#endif
  return 0;
}

static int CBaseEntity_StartGroundContact (lua_State *L) {
  luaL_checkentity(L, 1)->StartGroundContact(luaL_checkentity(L, 2));
  return 0;
}

static int CBaseEntity_StartTouch (lua_State *L) {
  luaL_checkentity(L, 1)->StartTouch(luaL_checkentity(L, 2));
  return 0;
}

static int CBaseEntity_StopFollowingEntity (lua_State *L) {
  luaL_checkentity(L, 1)->StopFollowingEntity();
  return 0;
}

static int CBaseEntity_SUB_Remove (lua_State *L) {
  luaL_checkentity(L, 1)->SUB_Remove();
  return 0;
}

static int CBaseEntity_Touch (lua_State *L) {
  luaL_checkentity(L, 1)->Touch(luaL_checkentity(L, 2));
  return 0;
}

static int CBaseEntity_TraceBleed (lua_State *L) {
  luaL_checkentity(L, 1)->TraceBleed(luaL_checknumber(L, 2), luaL_checkvector(L, 3), &luaL_checktrace(L, 4), luaL_checkint(L, 5));
  return 0;
}

static int CBaseEntity_UnsetPlayerSimulated (lua_State *L) {
  luaL_checkentity(L, 1)->UnsetPlayerSimulated();
  return 0;
}

static int CBaseEntity_UpdateOnRemove (lua_State *L) {
  luaL_checkentity(L, 1)->UpdateOnRemove();
  return 0;
}

static int CBaseEntity_VPhysicsDestroyObject (lua_State *L) {
  luaL_checkentity(L, 1)->VPhysicsDestroyObject();
  return 0;
}

static int CBaseEntity_VPhysicsGetObject (lua_State *L) {
  lua_pushphysicsobject(L, luaL_checkentity(L, 1)->VPhysicsGetObject());
  return 1;
}

// The server's static world body belongs to the physics environment, not
// worldspawn's object list. Expose it to constraints without changing the list.
static int CBaseEntity_GetPhysicsObject (lua_State *L) {
#ifndef CLIENT_DLL
  CBaseEntity *entity = luaL_checkentity(L, 1);
  lua_pushphysicsobject(L, entity->IsWorld() ? g_PhysWorldObject : entity->VPhysicsGetObject());
  return 1;
#else
  return CBaseEntity_VPhysicsGetObject( L );
#endif
}

// HL2SB GMod compat (2026-09-22 physgun audit): Entity:GetPhysicsObjectCount()
// -- how many physics bodies the entity owns (1 for plain props, one per
// physics bone for ragdolls).
static int CBaseEntity_GetPhysicsObjectCount (lua_State *L) {
  IPhysicsObject *pList[VPHYSICS_MAX_OBJECT_LIST_COUNT];
  int count = luaL_checkentity(L, 1)->VPhysicsGetObjectList( pList, ARRAYSIZE(pList) );
  lua_pushinteger(L, count);
  return 1;
}

// HL2SB GMod compat: Entity:GetPhysicsObjectNum( physNum ) -> PhysObj|nil.
// GMod hands back the body of physics bone #n; the ragdoll's object list is
// in physics-bone order, so indexing the list is the same mapping GMod uses.
static int CBaseEntity_GetPhysicsObjectNum (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
#ifndef CLIENT_DLL
  // World constraints use the same body regardless of the bone argument.
  if (pEntity->IsWorld()) {
    lua_pushphysicsobject(L, g_PhysWorldObject);
    return 1;
  }
#endif
  int nNum = (int)luaL_checknumber(L, 2);
  IPhysicsObject *pList[VPHYSICS_MAX_OBJECT_LIST_COUNT];
  int count = pEntity->VPhysicsGetObjectList( pList, ARRAYSIZE(pList) );
  if ( nNum < 0 || nNum >= count || nNum >= ARRAYSIZE(pList) )
    return 0;
  lua_pushphysicsobject(L, pList[nNum]);
  return 1;
}

// HL2SB GMod compat: Entity:MakePhysicsObjectAShadow( allowMove=true, allowRot=true ).
//
// Puts the entity's EXISTING physics object under a shadow controller -- the
// wiki notes it (unlike PhysicsInitShadow) keeps the current body.  This is
// the machinery player/NPC/carry shadows use: the controller pulls the body
// toward whatever UpdateShadow is fed while collisions stay live.
static int CBaseEntity_MakePhysicsObjectAShadow (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  bool bAllowMovement = luaL_optboolean(L, 2, 1) ? true : false;
  bool bAllowRotation = luaL_optboolean(L, 3, 1) ? true : false;

  IPhysicsObject *pPhys = pEntity->VPhysicsGetObject();
  if ( pPhys == NULL )
  {
    lua_pushboolean(L, 0);
    return 1;
  }

  // Soft-shadow budget: bounded speed so the controller never launches the
  // body, collisions still push it around.
  pPhys->SetShadow( 30.0f, 20.0f, bAllowMovement, bAllowRotation );
  pPhys->UpdateShadow( pEntity->GetAbsOrigin(), pEntity->GetAbsAngles(), bAllowMovement, TICK_INTERVAL );
  pPhys->Wake();

  lua_pushboolean(L, 1);
  return 1;
}

// HL2SB GMod compat: Entity:PhysWake().
//
// GMod's stock sent_ball.lua:100 calls self:PhysWake() at the end of
// RebuildPhysics(), which ENT:Initialize() calls -- so without this binding
// ENT:Initialize threw on that line (after PhysicsInitSphere/SetCollisionBounds
// had already run, leaving a half-built ball).  GMod's PhysWake is
// "VPhysicsGetObject():Wake()"; there was no entity-level binding anywhere in
// this tree (only IPhysicsObject:Wake, public/lua/lvphysics_interface.cpp:1159).
//
// Bound in this shared file for both realms, matching GMod, and guarding the
// NULL case the same way PhysSleep/other physics bindings here do: an entity
// with no physics object (not yet initialised, or a static/none solid) is a
// no-op rather than a throw.  In practice only the SERVER reaches it for this
// entity, because ENT:Initialize returns immediately under CLIENT and
// OnBallSizeChanged is inside `if ( SERVER )` (sent_ball.lua:104).
static int CBaseEntity_PhysWake (lua_State *L) {
  IPhysicsObject *pPhysics = luaL_checkentity(L, 1)->VPhysicsGetObject();
  if (pPhysics != NULL) {
    pPhysics->Wake();
  }
  return 0;
}

static int CBaseEntity_VPhysicsGetObjectList (lua_State *L) {
  IPhysicsObject *pList[VPHYSICS_MAX_OBJECT_LIST_COUNT];
  int count = luaL_checkentity(L, 1)->VPhysicsGetObjectList( pList, ARRAYSIZE(pList) );
  lua_pushinteger(L, count);
  lua_newtable(L);
  for( int i = 0 ; i < count ; i++ )
  {
	  lua_pushinteger(L, i);
	  lua_pushphysicsobject(L, pList[i]);
	  lua_settable(L, -3);
  }
  return 2;
}

static int CBaseEntity_VPhysicsInitNormal (lua_State *L) {
  // TODO: Implement a Lua solid_t object.
  lua_pushphysicsobject(L, luaL_checkentity(L, 1)->VPhysicsInitNormal((SolidType_t)luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_checkboolean(L, 4)));
  return 1;
}

static int CBaseEntity_VPhysicsInitStatic (lua_State *L) {
  lua_pushphysicsobject(L, luaL_checkentity(L, 1)->VPhysicsInitStatic());
  return 1;
}

static int CBaseEntity_VPhysicsIsFlesh (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->VPhysicsIsFlesh());
  return 1;
}

static int CBaseEntity_VPhysicsSetObject (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity(L, 1);
  IPhysicsObject *object = luaL_checkphysicsobject(L, 2);
#ifndef CLIENT_DLL
  // VPhysicsSetObject transfers ownership and the entity can destroy the body.
  if (object == g_PhysWorldObject || entity->IsWorld())
    return 0;
#endif
  entity->VPhysicsSetObject(object);
  return 0;
}

static int CBaseEntity_VPhysicsUpdate (lua_State *L) {
  luaL_checkentity(L, 1)->VPhysicsUpdate(luaL_checkphysicsobject(L, 2));
  return 0;
}

static int CBaseEntity_WakeRestingObjects (lua_State *L) {
  luaL_checkentity(L, 1)->WakeRestingObjects();
  return 0;
}


static int CBaseEntity_PhysicsInitSphere (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity( L, 1 );
  CBaseAnimating *anim = entity->GetBaseAnimating();
  if ( !physenv || !physprops || entity->IsWorld() || entity->IsPlayer() ||
#ifndef CLIENT_DLL
       dynamic_cast<CPropVehicleDriveable *>( entity ) ||
#endif
       ( anim && anim->IsRagdoll() ) )
  {
    lua_pushboolean( L, false );
    return 1;
  }
  if ( entity->VPhysicsGetObject() && PhysIsInCallback() )
  {
    Warning( "Cannot destroy physics in a physics callback!\n" );
    lua_pushboolean( L, false );
    return 1;
  }

  const float radius = luaL_checknumber( L, 2 );
  if ( !(radius > 0.0f) || !IsFinite( radius ) )
  {
    lua_pushboolean( L, false );
    return 1;
  }

  // Wheel constraints use the sphere's initial local axes. PhysSphereCreate
  // resets these to world axes. Keep the caller's bounds and wake state policy.
  const int material = lua_isnoneornil( L, 3 ) ? -1 : physprops->GetSurfaceIndex( luaL_checkstring( L, 3 ) );
  objectparams_t params = g_PhysDefaultObjectParams;
  params.pName = "PhysicsInitSphere";
  params.pGameData = entity;
  IPhysicsObject *object = physenv->CreateSphereObject( radius, material, entity->GetAbsOrigin(),
    entity->GetAbsAngles(), &params, false );
  if ( object )
  {
    entity->SetMoveType( MOVETYPE_VPHYSICS );
    entity->SetSolid( SOLID_VPHYSICS );
    entity->VPhysicsDestroyObject();
    entity->VPhysicsSetObject( object );
  }
  lua_pushboolean( L, object != NULL );
  return 1;
}

// Explicit physics attribution is independent of ownership and expires on the server.
static int CBaseEntity_SetPhysicsAttacker (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  if (!lua_isnoneornil(L, 2) && !HL2SB_IsEntityUserdata(L, 2))
    return luaL_typerror(L, 2, "Entity");
  const double duration = luaL_optnumber(L, 3, 0.0f);
#ifndef CLIENT_DLL
  HL2SB_SetLuaPhysicsAttacker(pEntity, ToBasePlayer(lua_toentity(L, 2)), duration);
#endif

  return 0;
}

//-----------------------------------------------------------------------------
// HL2SB GMod compat: NW variables. Server writes replicate on change and
// during sign-on; client writes stay local until the next server update.
//-----------------------------------------------------------------------------
// The struct, the wire tags and the two family dicts live in
// lbaseentity_shared.h (lsrcinit.cpp's transport reads them).  GMod keeps NW
// and NW2 in two independent tables, so the same key written through
// SetNWInt and SetNW2Int must be two independent values - two dicts, not a
// key prefix.
CUtlDict<HL2SB_NWValue, unsigned short> g_HL2SB_NWVars;
CUtlDict<HL2SB_NWValue, unsigned short> g_HL2SB_NW2Vars;

#ifdef CLIENT_DLL
extern bool HL2SB_NWReplicatedString( int iFamily, int entindex, const char *pszName, CUtlString &value );
extern void HL2SB_NWReplicatedFreeEntityVars( int entindex );
#endif

static HL2SB_NWValue *NWVarGetOrCreateIn( CUtlDict<HL2SB_NWValue, unsigned short> &dict,
                                          CBaseEntity *pEntity, const char *pszName, bool bCreate )
{
  if ( !pEntity || !pszName || !pszName[0] )
    return NULL;

  char szKey[256];
  Q_snprintf( szKey, sizeof( szKey ), "%d_%s", pEntity->entindex(), pszName );

  unsigned short idx = dict.Find( szKey );
  if ( dict.IsValidIndex( idx ) )
    return &dict[idx];

  if ( !bCreate )
    return NULL;

  idx = dict.Insert( szKey );
  if ( !dict.IsValidIndex( idx ) )
    return NULL;

  HL2SB_NWValue &v = dict[idx];
  v.i = 0; v.f = 0.0f; v.b = false;
  v.v.Init(); v.a.Init(); v.tag = 0;
  return &v;
}

static HL2SB_NWValue *NWVarGetOrCreate( CBaseEntity *pEntity, const char *pszName, bool bCreate )
{
  return NWVarGetOrCreateIn( g_HL2SB_NWVars, pEntity, pszName, bCreate );
}

static HL2SB_NWValue *NW2VarGetOrCreate( CBaseEntity *pEntity, const char *pszName, bool bCreate )
{
  return NWVarGetOrCreateIn( g_HL2SB_NW2Vars, pEntity, pszName, bCreate );
}

// Keep material names in the native variable store so server changes and
// sign-on resends use the same transport as other entity state.
static const char *s_pszEntityMaterialKey = "__hl2sb_material";

static void HL2SB_EntityMaterialKey( CBaseEntity *pEntity, char *key, size_t size )
{
#ifdef CLIENT_DLL
  // Client-only models share entindex -1 but have distinct entity handles.
  if ( pEntity->entindex() < 0 )
  {
    Q_snprintf( key, size, "%s_%u", s_pszEntityMaterialKey, pEntity->GetRefEHandle().ToInt() );
    return;
  }
#endif
  Q_strncpy( key, s_pszEntityMaterialKey, size );
}

static void HL2SB_EntityMaterialName( CBaseEntity *pEntity, CUtlString &name )
{
  name = "";
  char key[64];
  HL2SB_EntityMaterialKey( pEntity, key, sizeof( key ) );
  HL2SB_NWValue *p = NW2VarGetOrCreate( pEntity, key, false );
  if ( p && p->tag == HL2SB_NWTAG_STRING )
    name = p->s;
#ifdef CLIENT_DLL
  else if ( pEntity->entindex() >= 0 )
    HL2SB_NWReplicatedString( HL2SB_NWFAMILY_NW2, pEntity->entindex(), s_pszEntityMaterialKey, name );
#endif
}

#ifdef CLIENT_DLL
// Entries are default-constructed; initialized references stay with their entity.
static CUtlDict<CMaterialReference, unsigned short> s_EntityMaterialRefs;

static void HL2SB_EntityMaterialRefKey( CBaseEntity *pEntity, char *key, size_t size )
{
  Q_snprintf( key, size, "%u", pEntity->GetRefEHandle().ToInt() );
}

IMaterial *HL2SB_EntityMaterialOverride( CBaseEntity *pEntity )
{
  CUtlString name;
  HL2SB_EntityMaterialName( pEntity, name );
  char key[32];
  HL2SB_EntityMaterialRefKey( pEntity, key, sizeof( key ) );
  IMaterial *pMaterial = name.IsEmpty() ? NULL :
    materials->FindMaterial( name.Get(), TEXTURE_GROUP_MODEL, false );
  if ( !pMaterial || pMaterial->IsErrorMaterial() )
  {
    s_EntityMaterialRefs.Remove( key );
    return NULL;
  }
  unsigned short idx = s_EntityMaterialRefs.Find( key );
  if ( !s_EntityMaterialRefs.IsValidIndex( idx ) )
    idx = s_EntityMaterialRefs.Insert( key );
  s_EntityMaterialRefs[idx].Init( pMaterial );
  return s_EntityMaterialRefs[idx];
}
#endif

static int CBaseEntity_GetMaterial( lua_State *L )
{
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
#ifdef CLIENT_DLL
  IMaterial *pMaterial = HL2SB_EntityMaterialOverride( pEntity );
  lua_pushstring( L, pMaterial ? pMaterial->GetName() : "" );
#else
  CUtlString name;
  HL2SB_EntityMaterialName( pEntity, name );
  lua_pushstring( L, name.Get() );
#endif
  return 1;
}

static int CBaseEntity_SetMaterial( lua_State *L )
{
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  const char *pszMaterial = luaL_optstring( L, 2, "" );
  char szMaterial[256];
  Q_strncpy( szMaterial, pszMaterial, sizeof( szMaterial ) );
#ifdef CLIENT_DLL
  if ( szMaterial[0] )
  {
    IMaterial *pMaterial = materials->FindMaterial( szMaterial, TEXTURE_GROUP_MODEL, false );
    if ( !pMaterial || pMaterial->IsErrorMaterial() )
      szMaterial[0] = '\0';
    else
      Q_strncpy( szMaterial, pMaterial->GetName(), sizeof( szMaterial ) );
  }
#endif
  char key[64];
  HL2SB_EntityMaterialKey( pEntity, key, sizeof( key ) );
  HL2SB_NWValue *p = NW2VarGetOrCreate( pEntity, key, true );
  if ( p )
  {
#ifndef CLIENT_DLL
    bool bChanged = p->tag != HL2SB_NWTAG_STRING || Q_strcmp( p->s.Get(), szMaterial ) != 0;
#endif
    p->s = szMaterial;
    p->tag = HL2SB_NWTAG_STRING;
#ifndef CLIENT_DLL
    if ( bChanged )
    {
      lua_pushstring( L, szMaterial );
      HL2SB_NWReplicateValue( HL2SB_NWFAMILY_NW2, pEntity, s_pszEntityMaterialKey,
        HL2SB_NWTAG_STRING, L, -1 );
      lua_pop( L, 1 );
    }
#endif
  }
#ifdef CLIENT_DLL
  HL2SB_EntityMaterialOverride( pEntity );
#endif
  return 0;
}

// HL2SB (2026-11-05) GMod compat: Entity:SetSubMaterial( index, material ).
// Reference behavior / GMod does: a non-numeric index clears all 32 slots,
// only slots 0..31 are writable (out-of-range indices are ignored), and an
// empty material clears the slot.  Keep the names in the same native NW2 store
// as Entity:SetMaterial so a server write is replicated to clients.
static void HL2SB_EntitySubMaterialKey( CBaseEntity *pEntity, int nSlot, char *key, size_t size )
{
#ifdef CLIENT_DLL
  // Client-only models share entindex -1 but have distinct entity handles.
  if ( pEntity->entindex() < 0 )
  {
    Q_snprintf( key, size, "__hl2sb_submat_%d_%u", nSlot, pEntity->GetRefEHandle().ToInt() );
    return;
  }
#endif
  Q_snprintf( key, size, "__hl2sb_submat_%d", nSlot );
}

static void HL2SB_EntitySubMaterialName( CBaseEntity *pEntity, int nSlot, CUtlString &name )
{
  name = "";
  if ( nSlot < 0 || nSlot > 31 )
    return;
  char key[64];
  HL2SB_EntitySubMaterialKey( pEntity, nSlot, key, sizeof( key ) );
  HL2SB_NWValue *p = NW2VarGetOrCreate( pEntity, key, false );
  if ( p && p->tag == HL2SB_NWTAG_STRING )
  {
    name = p->s;
    return;
  }
#ifdef CLIENT_DLL
  if ( pEntity->entindex() >= 0 )
  {
    char replicatedKey[64];
    Q_snprintf( replicatedKey, sizeof( replicatedKey ), "__hl2sb_submat_%d", nSlot );
    HL2SB_NWReplicatedString( HL2SB_NWFAMILY_NW2, pEntity->entindex(), replicatedKey, name );
  }
#endif
}

#ifdef CLIENT_DLL
static CUtlDict<CMaterialReference, unsigned short> s_EntitySubMaterialRefs;

IMaterial *HL2SB_EntitySubMaterialOverride( CBaseEntity *pEntity, int nSlot )
{
  CUtlString name;
  HL2SB_EntitySubMaterialName( pEntity, nSlot, name );
  char key[64];
  Q_snprintf( key, sizeof( key ), "%u_%d", pEntity->GetRefEHandle().ToInt(), nSlot );
  IMaterial *pMaterial = name.IsEmpty() ? NULL : materials->FindMaterial( name.Get(), TEXTURE_GROUP_MODEL, false );
  if ( !pMaterial || pMaterial->IsErrorMaterial() ) {
    s_EntitySubMaterialRefs.Remove( key );
    return NULL;
  }
  unsigned short index = s_EntitySubMaterialRefs.Find( key );
  if ( !s_EntitySubMaterialRefs.IsValidIndex( index ) )
    index = s_EntitySubMaterialRefs.Insert( key );
  s_EntitySubMaterialRefs[index].Init( pMaterial );
  return pMaterial;
}
#endif

// Reference behavior / GMod does: GetSubMaterial returns the override name for
// the slot, or an empty string when the slot is not overridden.
static int CBaseEntity_GetSubMaterial( lua_State *L )
{
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  const int nSlot = (int)luaL_checknumber( L, 2 );
  CUtlString name;
  HL2SB_EntitySubMaterialName( pEntity, nSlot, name );
  lua_pushstring( L, name.Get() );
  return 1;
}

static int CBaseEntity_SetSubMaterial( lua_State *L )
{
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  const bool bClearAll = lua_isnoneornil( L, 2 ) || !lua_isnumber( L, 2 );
  const int nSlot = bClearAll ? -1 : (int)lua_tonumber( L, 2 );
  // GMod compares the index as unsigned against 31; negative indices are ignored.
  if ( !bClearAll && (unsigned int)nSlot > 31u )
    return 0;
  const char *pszMaterial = bClearAll ? "" : luaL_optstring( L, 3, "" );
  char szMaterial[256];
  Q_strncpy( szMaterial, pszMaterial ? pszMaterial : "", sizeof( szMaterial ) );

  const int nFirst = bClearAll ? 0 : nSlot;
  const int nLast = bClearAll ? 31 : nSlot;
  for ( int i = nFirst; i <= nLast; ++i )
  {
    char key[64];
    HL2SB_EntitySubMaterialKey( pEntity, i, key, sizeof( key ) );
    HL2SB_NWValue *p = NW2VarGetOrCreate( pEntity, key, true );
    if ( !p )
      continue;
#ifndef CLIENT_DLL
    const bool bChanged = p->tag != HL2SB_NWTAG_STRING || Q_strcmp( p->s.Get(), szMaterial ) != 0;
#endif
    p->s = szMaterial;
    p->tag = HL2SB_NWTAG_STRING;
#ifndef CLIENT_DLL
    if ( bChanged )
    {
      char replicatedKey[64];
      Q_snprintf( replicatedKey, sizeof( replicatedKey ), "__hl2sb_submat_%d", i );
      lua_pushstring( L, szMaterial );
      HL2SB_NWReplicateValue( HL2SB_NWFAMILY_NW2, pEntity, replicatedKey,
        HL2SB_NWTAG_STRING, L, -1 );
      lua_pop( L, 1 );
    }
#endif
  }
  return 0;
}

#ifdef CLIENT_DLL
void HL2SB_EntityMaterialReleased( CBaseEntity *pEntity )
{
  char refKey[32];
  HL2SB_EntityMaterialRefKey( pEntity, refKey, sizeof( refKey ) );
  s_EntityMaterialRefs.Remove( refKey );
  for ( int slot = 0; slot < 32; ++slot ) {
    char subKey[64];
    Q_snprintf( subKey, sizeof( subKey ), "%u_%d", pEntity->GetRefEHandle().ToInt(), slot );
    s_EntitySubMaterialRefs.Remove( subKey );
    if ( pEntity->entindex() < 0 ) {
      char key[64];
      HL2SB_EntitySubMaterialKey( pEntity, slot, key, sizeof( key ) );
      HL2SB_NWDropLocalVar( HL2SB_NWFAMILY_NW2, pEntity->entindex(), key );
    }
  }
  if ( pEntity->entindex() >= 0 )
    HL2SB_NWFreeEntityVars( pEntity->entindex() );
  else
  {
    char key[64];
    HL2SB_EntityMaterialKey( pEntity, key, sizeof( key ) );
    HL2SB_NWDropLocalVar( HL2SB_NWFAMILY_NW2, pEntity->entindex(), key );
  }
}
#endif

void HL2SB_NWDropLocalVar( int iFamily, int entindex, const char *pszName )
{
  if ( !pszName || !pszName[0] )
    return;

  CUtlDict<HL2SB_NWValue, unsigned short> &dict =
      ( iFamily == HL2SB_NWFAMILY_NW2 ) ? g_HL2SB_NW2Vars : g_HL2SB_NWVars;
  char szKey[256];
  Q_snprintf( szKey, sizeof( szKey ), "%d_%s", entindex, pszName );
  dict.Remove( szKey );
#ifdef CLIENT_DLL
  if ( iFamily == HL2SB_NWFAMILY_NW2 && Q_strcmp( pszName, s_pszEntityMaterialKey ) == 0 )
  {
    CBaseEntity *pEntity = CBaseEntity::Instance( entindex );
    if ( pEntity )
      HL2SB_EntityMaterialOverride( pEntity );
  }
#endif
}

void HL2SB_NWFreeEntityVars( int entindex )
{
#ifdef CLIENT_DLL
  HL2SB_NWReplicatedFreeEntityVars( entindex );
#endif
  // Collect matching keys first: Remove() invalidates the iterator mid-walk.
  CUtlVector<CUtlString> kill;
  char szPrefix[32];
  Q_snprintf( szPrefix, sizeof( szPrefix ), "%d_", entindex );

  CUtlDict<HL2SB_NWValue, unsigned short> *dicts[2] = { &g_HL2SB_NWVars, &g_HL2SB_NW2Vars };
  for ( int d = 0; d < 2; ++d )
  {
    for ( unsigned short idx = dicts[d]->First();
          dicts[d]->IsValidIndex( idx );
          idx = dicts[d]->Next( idx ) )
    {
      const char *pszKey = dicts[d]->GetElementName( idx );
      if ( pszKey && Q_strnicmp( pszKey, szPrefix, Q_strlen( szPrefix ) ) == 0 )
        kill.AddToTail( pszKey );
    }
    for ( int k = 0; k < kill.Count(); ++k )
      dicts[d]->Remove( kill[k].Get() );
    kill.RemoveAll();
  }
}

// Server-side Set* broadcast on change; a client-side Set stays realm-local
// (the same split GMod has: a client SetNW2* only sets the local copy).  The
// wire is the shared "HL2SB_NW" user message with a family byte.
static void HL2SB_NWSetterReplicate( int iFamily, CBaseEntity *pEntity,
                                     const char *pszName, char tag, lua_State *L, bool bChanged )
{
#ifndef CLIENT_DLL
  if ( pEntity && bChanged )
    HL2SB_NWReplicateValue( iFamily, pEntity, pszName, tag, L, 3 );
#else
  (void)iFamily; (void)pEntity; (void)pszName; (void)tag; (void)L; (void)bChanged;
#endif
}

// Getter fallback: when the local store has no entry for the key, consult the
// replicated copy (client realm only).  The receiver drops the local entry on
// every server update, so after that drop this path is what answers.
static bool HL2SB_NWGetterFallback( lua_State *L, int iFamily,
                                    CBaseEntity *pEntity, const char *pszName )
{
#ifdef CLIENT_DLL
  if ( pEntity )
    return HL2SB_NWReplicatedPushFamily( L, iFamily, pEntity->entindex(), pszName );
  return false;
#else
  (void)L; (void)iFamily; (void)pEntity; (void)pszName;
  return false;
#endif
}

static const char *const OPGM_NWProxyField = "__opgm_nw1_proxies";

static bool OPGM_PushNW1Proxy( lua_State *L, CBaseEntity *pEntity, const char *name )
{
  if ( !pEntity || !lua_isrefvalid( L, pEntity->m_nTableReference ) )
    return false;
  const int top = lua_gettop( L );
  lua_getref( L, pEntity->m_nTableReference );
  if ( lua_istable( L, -1 ) )
  {
    lua_pushstring( L, OPGM_NWProxyField );
    lua_rawget( L, -2 );
    if ( lua_istable( L, -1 ) )
    {
      lua_pushstring( L, name );
      lua_rawget( L, -2 );
      if ( lua_isfunction( L, -1 ) )
      {
        lua_remove( L, top + 1 );
        lua_remove( L, top + 1 );
        return true;
      }
    }
  }
  lua_settop( L, top );
  return false;
}

static int OPGM_EntitySetNWVarProxy( lua_State *L )
{
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  const char *name = luaL_checkstring( L, 2 );
  if ( !lua_isnil( L, 3 ) )
    luaL_checktype( L, 3, LUA_TFUNCTION );
  HL2SB_PushEntityInstanceTable( L, pEntity );
  lua_pushstring( L, OPGM_NWProxyField );
  lua_rawget( L, -2 );
  if ( !lua_istable( L, -1 ) )
  {
    lua_pop( L, 1 );
    if ( lua_isnil( L, 3 ) )
      return 0;
    lua_newtable( L );
    lua_pushstring( L, OPGM_NWProxyField );
    lua_pushvalue( L, -2 );
    lua_rawset( L, -4 );
  }
  lua_pushstring( L, name );
  lua_pushvalue( L, 3 );
  lua_rawset( L, -3 );
  return 0;
}

static bool OPGM_PushNWStoredValue( lua_State *L, const HL2SB_NWValue *pValue )
{
  if ( !pValue )
    return false;
  switch ( pValue->tag )
  {
    case HL2SB_NWTAG_FLOAT: lua_pushnumber( L, pValue->f ); return true;
    case HL2SB_NWTAG_INT: lua_pushinteger( L, pValue->i ); return true;
    case HL2SB_NWTAG_BOOL: lua_pushboolean( L, pValue->b ); return true;
    case HL2SB_NWTAG_STRING: lua_pushstring( L, pValue->s.Get() ); return true;
    case HL2SB_NWTAG_ENTITY: lua_pushentity( L, pValue->hEnt.Get() ); return true;
    case HL2SB_NWTAG_VECTOR: lua_pushvector( L, pValue->v ); return true;
    case HL2SB_NWTAG_ANGLE: lua_pushangle( L, pValue->a ); return true;
    default: return false;
  }
}

int OPGM_BeginNW1Proxy( lua_State *L, CBaseEntity *pEntity, const char *name )
{
  if ( !OPGM_PushNW1Proxy( L, pEntity, name ) )
    return 0;
  lua_pop( L, 1 );
  const HL2SB_NWValue *pValue = NWVarGetOrCreate( pEntity, name, false );
  if ( !OPGM_PushNWStoredValue( L, pValue ) &&
       ( pValue || !HL2SB_NWGetterFallback( L, HL2SB_NWFAMILY_NW, pEntity, name ) ) )
    lua_pushnil( L );
  return lua_gettop( L );
}

struct OPGM_NWProxyFrame
{
  EHANDLE entity;
  const char *key;
  const OPGM_NWProxyFrame *parent;
};

static const OPGM_NWProxyFrame *s_pOPGMNWProxyFrame;

void OPGM_EndNW1Proxy( lua_State *L, CBaseEntity *pEntity, const char *name, int oldSlot )
{
  if ( !oldSlot )
    return;
  int depth = 0;
  for ( const OPGM_NWProxyFrame *pFrame = s_pOPGMNWProxyFrame; pFrame; pFrame = pFrame->parent )
  {
    if ( ++depth >= 32 || ( pFrame->entity.Get() == pEntity && Q_strcmp( pFrame->key, name ) == 0 ) )
    {
      lua_settop( L, oldSlot - 1 );
      return;
    }
  }
  if ( OPGM_PushNW1Proxy( L, pEntity, name ) )
  {
    const HL2SB_NWValue *pValue = NWVarGetOrCreate( pEntity, name, false );
    if ( !OPGM_PushNWStoredValue( L, pValue ) &&
         ( pValue || !HL2SB_NWGetterFallback( L, HL2SB_NWFAMILY_NW, pEntity, name ) ) )
      lua_pushnil( L );
    const int newSlot = lua_gettop( L );
    bool changed = !lua_rawequal( L, oldSlot, newSlot );
    if ( changed && lua_type( L, oldSlot ) == LUA_TUSERDATA && lua_type( L, newSlot ) == LUA_TUSERDATA )
    {
      const Vector *pOldVector = static_cast<const Vector *>( luaL_testudata( L, oldSlot, "Vector" ) );
      const Vector *pNewVector = static_cast<const Vector *>( luaL_testudata( L, newSlot, "Vector" ) );
      const QAngle *pOldAngle = static_cast<const QAngle *>( luaL_testudata( L, oldSlot, "Angle" ) );
      const QAngle *pNewAngle = static_cast<const QAngle *>( luaL_testudata( L, newSlot, "Angle" ) );
      if ( pOldVector && pNewVector )
        changed = *pOldVector != *pNewVector;
      else if ( pOldAngle && pNewAngle )
        changed = *pOldAngle != *pNewAngle;
      else if ( HL2SB_IsEntityUserdata( L, oldSlot ) && HL2SB_IsEntityUserdata( L, newSlot ) )
        changed = lua_toentity( L, oldSlot ) != lua_toentity( L, newSlot );
    }
    if ( changed )
    {
      CBaseEntity::PushLuaInstanceSafe( L, pEntity );
      lua_pushstring( L, name );
      lua_pushvalue( L, oldSlot );
      lua_pushvalue( L, newSlot );
      lua_remove( L, newSlot );
      OPGM_NWProxyFrame frame = { pEntity, name, s_pOPGMNWProxyFrame };
      s_pOPGMNWProxyFrame = &frame;
      luasrc_pcall_named( L, 4, 0, 0, "Entity callback", "SetNWVarProxy" );
      s_pOPGMNWProxyFrame = frame.parent;
    }
  }
  lua_settop( L, oldSlot - 1 );
}


static int CBaseEntity_SetNWString (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  const char *pszValue = luaL_optstring(L, 3, "");
  const int oldSlot = OPGM_BeginNW1Proxy( L, pEntity, pszName );
  HL2SB_NWValue *p = NWVarGetOrCreate( pEntity, pszName, true );
  if (p) {
    const bool bChanged = ( p->tag != HL2SB_NWTAG_STRING ) ||
                          ( Q_strcmp( p->s.Get(), pszValue ) != 0 );
    p->s = pszValue;
    p->tag = HL2SB_NWTAG_STRING;
    HL2SB_NWSetterReplicate( HL2SB_NWFAMILY_NW, pEntity, pszName, HL2SB_NWTAG_STRING, L, bChanged );
  }
  OPGM_EndNW1Proxy( L, pEntity, pszName, oldSlot );
  return 0;
}

static int CBaseEntity_GetNWString (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  const char *pszDefault = luaL_optstring(L, 3, "");
  HL2SB_NWValue *p = NWVarGetOrCreate( pEntity, pszName, false );
  if ( p && p->tag == HL2SB_NWTAG_STRING ) {
    lua_pushstring( L, p->s.Get() );
    return 1;
  }
  if ( !p && HL2SB_NWGetterFallback( L, HL2SB_NWFAMILY_NW, pEntity, pszName ) )
    return 1;
  lua_pushstring( L, pszDefault );
  return 1;
}

static int CBaseEntity_SetNWInt (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  int iValue = (int)luaL_checknumber(L, 3);
  const int oldSlot = OPGM_BeginNW1Proxy( L, pEntity, pszName );
  HL2SB_NWValue *p = NWVarGetOrCreate( pEntity, pszName, true );
  if (p) {
    const bool bChanged = ( p->tag != HL2SB_NWTAG_INT ) || ( p->i != iValue );
    p->i = iValue;
    p->tag = HL2SB_NWTAG_INT;
    HL2SB_NWSetterReplicate( HL2SB_NWFAMILY_NW, pEntity, pszName, HL2SB_NWTAG_INT, L, bChanged );
  }
  OPGM_EndNW1Proxy( L, pEntity, pszName, oldSlot );
  return 0;
}

static int CBaseEntity_GetNWInt (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  int iDefault = (int)luaL_optnumber(L, 3, 0);
  HL2SB_NWValue *p = NWVarGetOrCreate( pEntity, pszName, false );
  if ( p ) {
    lua_pushinteger( L, p->i );
    return 1;
  }
  if ( HL2SB_NWGetterFallback( L, HL2SB_NWFAMILY_NW, pEntity, pszName ) )
    return 1;
  lua_pushinteger( L, iDefault );
  return 1;
}

static int CBaseEntity_SetNWFloat (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  float flValue = (float)luaL_checknumber(L, 3);
  const int oldSlot = OPGM_BeginNW1Proxy( L, pEntity, pszName );
  HL2SB_NWValue *p = NWVarGetOrCreate( pEntity, pszName, true );
  if (p) {
    const bool bChanged = ( p->tag != HL2SB_NWTAG_FLOAT ) || ( p->f != flValue );
    p->f = flValue;
    p->tag = HL2SB_NWTAG_FLOAT;
    HL2SB_NWSetterReplicate( HL2SB_NWFAMILY_NW, pEntity, pszName, HL2SB_NWTAG_FLOAT, L, bChanged );
  }
  OPGM_EndNW1Proxy( L, pEntity, pszName, oldSlot );
  return 0;
}

static int CBaseEntity_GetNWFloat (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  float flDefault = (float)luaL_optnumber(L, 3, 0.0f);
  HL2SB_NWValue *p = NWVarGetOrCreate( pEntity, pszName, false );
  if ( p ) {
    lua_pushnumber( L, p->f );
    return 1;
  }
  if ( HL2SB_NWGetterFallback( L, HL2SB_NWFAMILY_NW, pEntity, pszName ) )
    return 1;
  lua_pushnumber( L, flDefault );
  return 1;
}

static int CBaseEntity_SetNWBool (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  bool bValue = lua_toboolean(L, 3) != 0;
  const int oldSlot = OPGM_BeginNW1Proxy( L, pEntity, pszName );
  HL2SB_NWValue *p = NWVarGetOrCreate( pEntity, pszName, true );
  if (p) {
    const bool bChanged = ( p->tag != HL2SB_NWTAG_BOOL ) || ( p->b != bValue );
    p->b = bValue;
    p->tag = HL2SB_NWTAG_BOOL;
    HL2SB_NWSetterReplicate( HL2SB_NWFAMILY_NW, pEntity, pszName, HL2SB_NWTAG_BOOL, L, bChanged );
  }
  OPGM_EndNW1Proxy( L, pEntity, pszName, oldSlot );
  return 0;
}

static int CBaseEntity_GetNWBool (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  bool bDefault = lua_toboolean(L, 3) != 0;
  HL2SB_NWValue *p = NWVarGetOrCreate( pEntity, pszName, false );
  if ( p ) {
    lua_pushboolean( L, p->b );
    return 1;
  }
  if ( HL2SB_NWGetterFallback( L, HL2SB_NWFAMILY_NW, pEntity, pszName ) )
    return 1;
  lua_pushboolean( L, bDefault );
  return 1;
}

static int CBaseEntity_SetNWEntity (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  CBaseEntity *pValue = lua_toentity(L, 3);
  const int oldSlot = OPGM_BeginNW1Proxy( L, pEntity, pszName );
  HL2SB_NWValue *p = NWVarGetOrCreate( pEntity, pszName, true );
  if (p) {
    const bool bChanged = ( p->tag != HL2SB_NWTAG_ENTITY ) ||
                          ( p->hEnt.Get() != pValue );
    p->hEnt = pValue;
    p->tag = HL2SB_NWTAG_ENTITY;
    HL2SB_NWSetterReplicate( HL2SB_NWFAMILY_NW, pEntity, pszName, HL2SB_NWTAG_ENTITY, L, bChanged );
  }
  OPGM_EndNW1Proxy( L, pEntity, pszName, oldSlot );
  return 0;
}

static int CBaseEntity_GetNWEntity (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  HL2SB_NWValue *p = NWVarGetOrCreate( pEntity, pszName, false );
  CBaseEntity *pResult = p ? p->hEnt.Get() : NULL;
  if ( pResult ) {
    lua_pushentity( L, pResult );
    return 1;
  }
  if ( !p && HL2SB_NWGetterFallback( L, HL2SB_NWFAMILY_NW, pEntity, pszName ) )
    return 1;
  if ( lua_gettop( L ) >= 3 && !lua_isnil( L, 3 ) )
    lua_pushvalue( L, 3 );
  else
    /* HL2SB (2026-10-03): GMod answers an unset (or invalid) entity var with
    ** the NULL sentinel, never Lua nil - the portalgun reads
    ** owner:GetNWEntity("Portal:Blue", nil) and then indexes EntToUse.Sides
    ** off the result unconditionally, so a nil here raised
    ** "attempt to index a nil value (local 'EntToUse')" and killed every shot
    ** before a portal could exist.  A non-nil third argument is the default
    ** and is passed through (GetNWEntity("Potal:Other", NULL)). */
    lua_pushentity( L, NULL );
  return 1;
}

static int CBaseEntity_SetNWVector (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  Vector vecValue = luaL_checkvector(L, 3);
  const int oldSlot = OPGM_BeginNW1Proxy( L, pEntity, pszName );
  HL2SB_NWValue *p = NWVarGetOrCreate( pEntity, pszName, true );
  if (p) {
    const bool bChanged = ( p->tag != HL2SB_NWTAG_VECTOR ) || ( p->v != vecValue );
    p->v = vecValue;
    p->tag = HL2SB_NWTAG_VECTOR;
    HL2SB_NWSetterReplicate( HL2SB_NWFAMILY_NW, pEntity, pszName, HL2SB_NWTAG_VECTOR, L, bChanged );
  }
  OPGM_EndNW1Proxy( L, pEntity, pszName, oldSlot );
  return 0;
}

static int CBaseEntity_GetNWVector (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  Vector vecDefault( 0, 0, 0 );
  if ( lua_gettop(L) >= 3 && luaL_testudata(L, 3, "Vector") )
    vecDefault = *(Vector *)luaL_testudata(L, 3, "Vector");
  HL2SB_NWValue *p = NWVarGetOrCreate( pEntity, pszName, false );
  if ( p ) {
    lua_pushvector( L, p->v );
    return 1;
  }
  if ( HL2SB_NWGetterFallback( L, HL2SB_NWFAMILY_NW, pEntity, pszName ) )
    return 1;
  lua_pushvector( L, vecDefault );
  return 1;
}

static int CBaseEntity_SetNWAngle (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  QAngle angValue = luaL_checkangle(L, 3);
  const int oldSlot = OPGM_BeginNW1Proxy( L, pEntity, pszName );
  HL2SB_NWValue *p = NWVarGetOrCreate( pEntity, pszName, true );
  if (p) {
    const bool bChanged = ( p->tag != HL2SB_NWTAG_ANGLE ) || ( p->a != angValue );
    p->a = angValue;
    p->tag = HL2SB_NWTAG_ANGLE;
    HL2SB_NWSetterReplicate( HL2SB_NWFAMILY_NW, pEntity, pszName, HL2SB_NWTAG_ANGLE, L, bChanged );
  }
  OPGM_EndNW1Proxy( L, pEntity, pszName, oldSlot );
  return 0;
}

static int CBaseEntity_GetNWAngle (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  QAngle angDefault( 0, 0, 0 );
  if ( lua_gettop(L) >= 3 && luaL_testudata(L, 3, "Angle") )
    angDefault = *(QAngle *)luaL_testudata(L, 3, "Angle");
  HL2SB_NWValue *p = NWVarGetOrCreate( pEntity, pszName, false );
  if ( p ) {
    lua_pushangle( L, p->a );
    return 1;
  }
  if ( HL2SB_NWGetterFallback( L, HL2SB_NWFAMILY_NW, pEntity, pszName ) )
    return 1;
  lua_pushangle( L, angDefault );
  return 1;
}

static int CBaseEntity_SetNWValue (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity(L, 1);
  const char *name = luaL_checkstring(L, 2);
  switch (lua_type(L, 3)) {
    case LUA_TNIL: {
      const int oldSlot = OPGM_BeginNW1Proxy(L, entity, name);
      HL2SB_NWValue *value = NWVarGetOrCreate(entity, name, true);
      if (value) {
        bool changed = value->tag != 'N';
        value->tag = 'N';
        HL2SB_NWSetterReplicate(HL2SB_NWFAMILY_NW, entity, name, 'N', L, changed);
      }
      OPGM_EndNW1Proxy(L, entity, name, oldSlot);
      return 0;
    }
    case LUA_TNUMBER: return CBaseEntity_SetNWFloat(L);
    case LUA_TBOOLEAN: return CBaseEntity_SetNWBool(L);
    case LUA_TSTRING: return CBaseEntity_SetNWString(L);
    case LUA_TUSERDATA:
      if (luaL_testudata(L, 3, "Vector")) return CBaseEntity_SetNWVector(L);
      if (luaL_testudata(L, 3, "Angle")) return CBaseEntity_SetNWAngle(L);
      if (HL2SB_IsEntityUserdata(L, 3)) return CBaseEntity_SetNWEntity(L);
      break;
    default: break;
  }
  return luaL_error(L, "SetNetworkedVar: Non-networkable type '%s' encountered!", luaL_typename(L, 3));
}

static int CBaseEntity_SetNetworkedNumber (lua_State *L) {
  luaL_checkentity(L, 1);
  luaL_checkstring(L, 2);
  const float value = (float)luaL_checknumber(L, 3);
  lua_pushnumber(L, value);
  lua_replace(L, 3);
  return CBaseEntity_SetNWFloat(L);
}

static int CBaseEntity_GetNWValue (lua_State *L, char defaultTag, int family = HL2SB_NWFAMILY_NW) {
  CBaseEntity *entity = luaL_checkentity(L, 1);
  const char *name = luaL_checkstring(L, 2);
  HL2SB_NWValue *value = family == HL2SB_NWFAMILY_NW2 ?
      NW2VarGetOrCreate(entity, name, false) : NWVarGetOrCreate(entity, name, false);
  if (value && value->tag != 'N') {
    switch (value->tag) {
      case HL2SB_NWTAG_FLOAT: lua_pushnumber(L, value->f); return 1;
      case HL2SB_NWTAG_INT: lua_pushinteger(L, value->i); return 1;
      case HL2SB_NWTAG_BOOL: lua_pushboolean(L, value->b); return 1;
      case HL2SB_NWTAG_STRING: lua_pushstring(L, value->s.Get()); return 1;
      case HL2SB_NWTAG_ENTITY: lua_pushentity(L, value->hEnt.Get()); return 1;
      case HL2SB_NWTAG_VECTOR: lua_pushvector(L, value->v); return 1;
      case HL2SB_NWTAG_ANGLE: lua_pushangle(L, value->a); return 1;
    }
  }
  if (!value && HL2SB_NWGetterFallback(L, family, entity, name)) return 1;
  if (!lua_isnoneornil(L, 3)) { lua_pushvalue(L, 3); return 1; }
  switch (defaultTag) {
    case HL2SB_NWTAG_BOOL: lua_pushboolean(L, false); break;
    case HL2SB_NWTAG_STRING: lua_pushliteral(L, ""); break;
    case HL2SB_NWTAG_ENTITY: lua_pushentity(L, NULL); break;
    case HL2SB_NWTAG_VECTOR: lua_pushvector(L, Vector(0, 0, 0)); break;
    case HL2SB_NWTAG_ANGLE: lua_pushangle(L, QAngle(0, 0, 0)); break;
    case 'N': lua_pushnil(L); break;
    default: lua_pushnumber(L, 0); break;
  }
  return 1;
}

static int CBaseEntity_GetNWNumberValue(lua_State *L) { return CBaseEntity_GetNWValue(L, HL2SB_NWTAG_FLOAT); }
static int CBaseEntity_GetNWBoolValue(lua_State *L) { return CBaseEntity_GetNWValue(L, HL2SB_NWTAG_BOOL); }
static int CBaseEntity_GetNWStringValue(lua_State *L) { return CBaseEntity_GetNWValue(L, HL2SB_NWTAG_STRING); }
static int CBaseEntity_GetNWEntityValue(lua_State *L) { return CBaseEntity_GetNWValue(L, HL2SB_NWTAG_ENTITY); }
static int CBaseEntity_GetNWVectorValue(lua_State *L) { return CBaseEntity_GetNWValue(L, HL2SB_NWTAG_VECTOR); }
static int CBaseEntity_GetNWAngleValue(lua_State *L) { return CBaseEntity_GetNWValue(L, HL2SB_NWTAG_ANGLE); }
static int CBaseEntity_GetNetworkedVar(lua_State *L) { return CBaseEntity_GetNWValue(L, 'N'); }
static int OPGM_EntityGetNW2Var(lua_State *L) { return CBaseEntity_GetNWValue(L, 'N', HL2SB_NWFAMILY_NW2); }

#ifdef CLIENT_DLL
extern void HL2SB_NWPushReplicatedTable(lua_State *L, int family, int entindex, int tableIndex);
#endif

static int OPGM_EntityGetNWTable(lua_State *L, int family, lua_CFunction getter) {
  CBaseEntity *entity = luaL_checkentity(L, 1);
  lua_newtable(L);
  const int table = lua_gettop(L);
#ifdef CLIENT_DLL
  HL2SB_NWPushReplicatedTable(L, family, entity->entindex(), table);
#endif
  CUtlDict<HL2SB_NWValue, unsigned short> &dict =
      family == HL2SB_NWFAMILY_NW2 ? g_HL2SB_NW2Vars : g_HL2SB_NWVars;
  char prefix[32];
  Q_snprintf(prefix, sizeof(prefix), "%d_", entity->entindex());
  const size_t length = Q_strlen(prefix);
  for (unsigned short i = dict.First(); dict.IsValidIndex(i); i = dict.Next(i)) {
    const char *key = dict.GetElementName(i);
    if (Q_strncmp(key, prefix, length) != 0) continue;
    const char *name = key + length;
    lua_pushcfunction(L, getter);
    lua_pushvalue(L, 1);
    lua_pushstring(L, name);
    lua_call(L, 2, 1);
    lua_setfield(L, table, name);
  }
  return 1;
}

static int CBaseEntity_GetNWVarTable(lua_State *L) {
  return OPGM_EntityGetNWTable(L, HL2SB_NWFAMILY_NW, CBaseEntity_GetNetworkedVar);
}

static int OPGM_EntityGetNW2VarTable(lua_State *L) {
  return OPGM_EntityGetNWTable(L, HL2SB_NWFAMILY_NW2, OPGM_EntityGetNW2Var);
}

//-----------------------------------------------------------------------------
// HL2SB GMod compat: the NW2 family (SetNW2*/GetNW2*).  GMod keeps NW and NW2
// in separate tables, so the same key written through SetNWInt and SetNW2Int
// is two independent values; storage otherwise mirrors the NW1 family above
// (per-realm dict, keyed by entindex + name).  Issue #47 adds these
// interfaces so scripts like sv_vrnvgs stop dying on
// "attempt to call a nil value (method 'SetNW2Bool')".  Cross-realm sync runs
// over the shared "HL2SB_NW" user message with the NW2 family byte: the
// server broadcast on change, the client receiver stores into the replicated
// copy and drops the local one, and a joining client gets a full resend from
// the sign-on resync (HL2SB_NWResyncClient).
//-----------------------------------------------------------------------------

static int CBaseEntity_SetNW2String (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  const char *pszValue = luaL_optstring(L, 3, "");
  HL2SB_NWValue *p = NW2VarGetOrCreate( pEntity, pszName, true );
  if (p) {
    const bool bChanged = ( p->tag != HL2SB_NWTAG_STRING ) ||
                          ( Q_strcmp( p->s.Get(), pszValue ) != 0 );
    p->s = pszValue;
    p->tag = HL2SB_NWTAG_STRING;
    HL2SB_NWSetterReplicate( HL2SB_NWFAMILY_NW2, pEntity, pszName, HL2SB_NWTAG_STRING, L, bChanged );
  }
  return 0;
}

static int CBaseEntity_GetNW2String (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  const char *pszDefault = luaL_optstring(L, 3, "");
  HL2SB_NWValue *p = NW2VarGetOrCreate( pEntity, pszName, false );
  if ( p && p->tag != 'N' ) {
    // GMod answers a SET key with the stored value as-is: an explicitly
    // written empty string is "", not the default.
    lua_pushstring( L, p->s.Get() );
    return 1;
  }
  if ( !p && HL2SB_NWGetterFallback( L, HL2SB_NWFAMILY_NW2, pEntity, pszName ) )
    return 1;
  lua_pushstring( L, pszDefault );
  return 1;
}

static int CBaseEntity_SetNW2Int (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  int iValue = (int)luaL_checknumber(L, 3);
  HL2SB_NWValue *p = NW2VarGetOrCreate( pEntity, pszName, true );
  if (p) {
    const bool bChanged = ( p->tag != HL2SB_NWTAG_INT ) || ( p->i != iValue );
    p->i = iValue;
    p->tag = HL2SB_NWTAG_INT;
    HL2SB_NWSetterReplicate( HL2SB_NWFAMILY_NW2, pEntity, pszName, HL2SB_NWTAG_INT, L, bChanged );
  }
  return 0;
}

static int CBaseEntity_GetNW2Int (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  int iDefault = (int)luaL_optnumber(L, 3, 0);
  HL2SB_NWValue *p = NW2VarGetOrCreate( pEntity, pszName, false );
  if ( p && p->tag != 'N' ) {
    lua_pushinteger( L, p->i );
    return 1;
  }
  if ( !p && HL2SB_NWGetterFallback( L, HL2SB_NWFAMILY_NW2, pEntity, pszName ) )
    return 1;
  lua_pushinteger( L, iDefault );
  return 1;
}

static int CBaseEntity_SetNW2Float (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  float flValue = (float)luaL_checknumber(L, 3);
  HL2SB_NWValue *p = NW2VarGetOrCreate( pEntity, pszName, true );
  if (p) {
    const bool bChanged = ( p->tag != HL2SB_NWTAG_FLOAT ) || ( p->f != flValue );
    p->f = flValue;
    p->tag = HL2SB_NWTAG_FLOAT;
    HL2SB_NWSetterReplicate( HL2SB_NWFAMILY_NW2, pEntity, pszName, HL2SB_NWTAG_FLOAT, L, bChanged );
  }
  return 0;
}

static int CBaseEntity_GetNW2Float (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  float flDefault = (float)luaL_optnumber(L, 3, 0.0f);
  HL2SB_NWValue *p = NW2VarGetOrCreate( pEntity, pszName, false );
  if ( p && p->tag != 'N' ) {
    lua_pushnumber( L, p->f );
    return 1;
  }
  if ( !p && HL2SB_NWGetterFallback( L, HL2SB_NWFAMILY_NW2, pEntity, pszName ) )
    return 1;
  lua_pushnumber( L, flDefault );
  return 1;
}

static int CBaseEntity_SetNW2Bool (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  bool bValue = lua_toboolean(L, 3) != 0;
  HL2SB_NWValue *p = NW2VarGetOrCreate( pEntity, pszName, true );
  if (p) {
    const bool bChanged = ( p->tag != HL2SB_NWTAG_BOOL ) || ( p->b != bValue );
    p->b = bValue;
    p->tag = HL2SB_NWTAG_BOOL;
    HL2SB_NWSetterReplicate( HL2SB_NWFAMILY_NW2, pEntity, pszName, HL2SB_NWTAG_BOOL, L, bChanged );
  }
  return 0;
}

static int CBaseEntity_GetNW2Bool (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  bool bDefault = lua_toboolean(L, 3) != 0;
  HL2SB_NWValue *p = NW2VarGetOrCreate( pEntity, pszName, false );
  if ( p && p->tag != 'N' ) {
    lua_pushboolean( L, p->b );
    return 1;
  }
  if ( !p && HL2SB_NWGetterFallback( L, HL2SB_NWFAMILY_NW2, pEntity, pszName ) )
    return 1;
  lua_pushboolean( L, bDefault );
  return 1;
}

static int CBaseEntity_SetNW2Entity (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  CBaseEntity *pValue = lua_toentity(L, 3);
  HL2SB_NWValue *p = NW2VarGetOrCreate( pEntity, pszName, true );
  if (p) {
    const bool bChanged = ( p->tag != HL2SB_NWTAG_ENTITY ) ||
                          ( p->hEnt.Get() != pValue );
    p->hEnt = pValue;
    p->tag = HL2SB_NWTAG_ENTITY;
    HL2SB_NWSetterReplicate( HL2SB_NWFAMILY_NW2, pEntity, pszName, HL2SB_NWTAG_ENTITY, L, bChanged );
  }
  return 0;
}

static int CBaseEntity_GetNW2Entity (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  HL2SB_NWValue *p = NW2VarGetOrCreate( pEntity, pszName, false );
  if ( p && p->tag != 'N' ) {
    // Key exists: an invalid handle answers the NULL sentinel and never the
    // default (GMod's GetNW2Entity does not fall back for a dead entity).
    lua_pushentity( L, p->hEnt.Get() );
    return 1;
  }
  if ( !p && HL2SB_NWGetterFallback( L, HL2SB_NWFAMILY_NW2, pEntity, pszName ) )
    return 1;
  // Key missing: a non-nil third argument is the default, else the NULL
  // sentinel (same shape as GetNWEntity).
  if ( lua_gettop( L ) >= 3 && !lua_isnil( L, 3 ) )
    lua_pushvalue( L, 3 );
  else
    lua_pushentity( L, NULL );
  return 1;
}

static int CBaseEntity_SetNW2Vector (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  Vector vecValue = luaL_checkvector(L, 3);
  HL2SB_NWValue *p = NW2VarGetOrCreate( pEntity, pszName, true );
  if (p) {
    const bool bChanged = ( p->tag != HL2SB_NWTAG_VECTOR ) || ( p->v != vecValue );
    p->v = vecValue;
    p->tag = HL2SB_NWTAG_VECTOR;
    HL2SB_NWSetterReplicate( HL2SB_NWFAMILY_NW2, pEntity, pszName, HL2SB_NWTAG_VECTOR, L, bChanged );
  }
  return 0;
}

static int CBaseEntity_GetNW2Vector (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  Vector vecDefault( 0, 0, 0 );
  if ( lua_gettop(L) >= 3 && luaL_testudata(L, 3, "Vector") )
    vecDefault = *(Vector *)luaL_testudata(L, 3, "Vector");
  HL2SB_NWValue *p = NW2VarGetOrCreate( pEntity, pszName, false );
  if ( p && p->tag != 'N' ) {
    lua_pushvector( L, p->v );
    return 1;
  }
  if ( !p && HL2SB_NWGetterFallback( L, HL2SB_NWFAMILY_NW2, pEntity, pszName ) )
    return 1;
  lua_pushvector( L, vecDefault );
  return 1;
}

static int CBaseEntity_SetNW2Angle (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  QAngle angValue = luaL_checkangle(L, 3);
  HL2SB_NWValue *p = NW2VarGetOrCreate( pEntity, pszName, true );
  if (p) {
    const bool bChanged = ( p->tag != HL2SB_NWTAG_ANGLE ) || ( p->a != angValue );
    p->a = angValue;
    p->tag = HL2SB_NWTAG_ANGLE;
    HL2SB_NWSetterReplicate( HL2SB_NWFAMILY_NW2, pEntity, pszName, HL2SB_NWTAG_ANGLE, L, bChanged );
  }
  return 0;
}

static int CBaseEntity_GetNW2Angle (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  QAngle angDefault( 0, 0, 0 );
  if ( lua_gettop(L) >= 3 && luaL_testudata(L, 3, "Angle") )
    angDefault = *(QAngle *)luaL_testudata(L, 3, "Angle");
  HL2SB_NWValue *p = NW2VarGetOrCreate( pEntity, pszName, false );
  if ( p && p->tag != 'N' ) {
    lua_pushangle( L, p->a );
    return 1;
  }
  if ( !p && HL2SB_NWGetterFallback( L, HL2SB_NWFAMILY_NW2, pEntity, pszName ) )
    return 1;
  lua_pushangle( L, angDefault );
  return 1;
}

static int OPGM_EntitySetNW2Var(lua_State *L) {
  CBaseEntity *entity = luaL_checkentity(L, 1);
  const char *name = luaL_checkstring(L, 2);
  switch (lua_type(L, 3)) {
    case LUA_TNIL: {
      HL2SB_NWValue *value = NW2VarGetOrCreate(entity, name, true);
      if (value) {
        const bool changed = value->tag != 'N';
        value->tag = 'N';
        HL2SB_NWSetterReplicate(HL2SB_NWFAMILY_NW2, entity, name, 'N', L, changed);
      }
      return 0;
    }
    case LUA_TNUMBER: {
      const double number = lua_tonumber(L, 3);
      if (!(number >= -FLT_MAX && number <= FLT_MAX))
        return luaL_argerror(L, 3, "networked number out of range");
      return CBaseEntity_SetNW2Float(L);
    }
    case LUA_TBOOLEAN: return CBaseEntity_SetNW2Bool(L);
    case LUA_TSTRING: return CBaseEntity_SetNW2String(L);
    case LUA_TUSERDATA:
      if (luaL_testudata(L, 3, "Vector")) return CBaseEntity_SetNW2Vector(L);
      if (luaL_testudata(L, 3, "Angle")) return CBaseEntity_SetNW2Angle(L);
      if (HL2SB_IsEntityUserdata(L, 3)) return CBaseEntity_SetNW2Entity(L);
      break;
    default: break;
  }
  return luaL_error(L, "SetNW2Var: Non-networkable type '%s' encountered!", luaL_typename(L, 3));
}

//-----------------------------------------------------------------------------
// HL2SB GMod compat: Entity:SetVar( name, value ) / Entity:GetVar( name
// [, default] ).  GMod stores these on the entity for scripts to stash their
// own state (the Nuke Pack: nuke:SetVar("variation", n)).  We keep the values
// in the entity's own scripted-variable table under a dedicated sub-table, so
// any Lua value round-trips and cross-entity reads work, and the table dies
// with the entity (no entindex-keyed dict to clean up).
// Only scripted entities have a table; on anything else SetVar stores nothing
// and GetVar returns the default.
//-----------------------------------------------------------------------------
static const char *HL2SB_VARS_SUBTABLE = "__hl2sb_vars";

// HL2SB (2026-10-08): shared with the per-class __index copies - the ENT
// method dispatchers push self with the CBaseAnimating metatable, whose
// __index lives in lbaseanimating.cpp / lc_baseanimating.cpp, and those need
// the same SetVar read-back bridge CBaseEntity___index has.
bool HL2SB_EntityPushVarsTable( lua_State *L, CBaseEntity *pEntity, bool bCreate )
{
  if ( pEntity == NULL || pEntity->m_nTableReference < 0 ||
       !lua_isrefvalid( L, pEntity->m_nTableReference ) )
    return false;

  lua_getref( L, pEntity->m_nTableReference );          // [.., enttable]
  if ( !lua_istable( L, -1 ) )
  {
    lua_pop( L, 1 );
    return false;
  }

  lua_pushstring( L, HL2SB_VARS_SUBTABLE );             // [.., enttable, key]
  lua_rawget( L, -2 );                                  // [.., enttable, vartab?]
  if ( !lua_istable( L, -1 ) )
  {
    lua_pop( L, 1 );                                    // [.., enttable]
    if ( !bCreate )
    {
      lua_pop( L, 1 );
      return false;
    }
    lua_newtable( L );                                  // [.., enttable, vartab]
    lua_pushstring( L, HL2SB_VARS_SUBTABLE );
    lua_pushvalue( L, -2 );
    lua_rawset( L, -4 );                                // enttable[key] = vartab
  }
  lua_remove( L, -2 );                                  // [.., vartab]
  return true;
}

static int CBaseEntity_WorldAlignMaxs (lua_State *L) {
  Vector v = luaL_checkentity(L, 1)->WorldAlignMaxs();
  lua_pushvector(L, v);
  return 1;
}

static int CBaseEntity_WorldAlignMins (lua_State *L) {
  Vector v = luaL_checkentity(L, 1)->WorldAlignMins();
  lua_pushvector(L, v);
  return 1;
}

static int CBaseEntity_WorldAlignSize (lua_State *L) {
  Vector v = luaL_checkentity(L, 1)->WorldAlignSize();
  lua_pushvector(L, v);
  return 1;
}

static int CBaseEntity_WorldSpaceCenter (lua_State *L) {
  Vector v = luaL_checkentity(L, 1)->WorldSpaceCenter();
  lua_pushvector(L, v);
  return 1;
}

// HL2SB GMod compat (2026-09-29): Entity:WorldSpaceAABB() -> MINs, MAXs of the
// COLLISION bounds in world space, returned as the two vectors GMod's binding
// returns (the Minecraft SWEP's ENT:RemoveSpecial destructures
// "local aabb_min, aabb_max = self:WorldSpaceAABB()" and the whole remove
// chain aborted with "attempt to call a nil value (method 'WorldSpaceAABB')"
// while it was unbound).  Both realms: CBaseEntity / C_BaseEntity expose the
// same CollisionProp()->WorldSpaceAABB.
static int CBaseEntity_WorldSpaceAABB (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  Vector vMins, vMaxs;
  pEntity->CollisionProp()->WorldSpaceAABB( &vMins, &vMaxs );
  lua_pushvector( L, vMins );
  lua_pushvector( L, vMaxs );
  return 2;
}

static int CBaseEntity_GetSurroundingBounds (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  Vector vecMins, vecMaxs;
  pEntity->CollisionProp()->WorldSpaceSurroundingBounds( &vecMins, &vecMaxs );
  lua_pushvector( L, vecMins );
  lua_pushvector( L, vecMaxs );
  return 2;
}

static int CBaseEntity_SetSurroundingBounds (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  const Vector &vecFirst = luaL_checkvector( L, 2 );
  const Vector &vecSecond = luaL_checkvector( L, 3 );
  Vector vecMins, vecMaxs;
  VectorMin( vecFirst, vecSecond, vecMins );
  VectorMax( vecFirst, vecSecond, vecMaxs );
  pEntity->CollisionProp()->SetSurroundingBoundsType( USE_SPECIFIED_BOUNDS, &vecMins, &vecMaxs );
  return 0;
}

static int CBaseEntity_SetSurroundingBoundsType (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  const int iType = luaL_checkint( L, 2 );
  // Explicit bounds require both vectors and are only set by SetSurroundingBounds.
  if ( iType == USE_OBB_COLLISION_BOUNDS || iType == USE_HITBOXES )
    pEntity->CollisionProp()->SetSurroundingBoundsType( static_cast<SurroundingBoundsType_t>( iType ) );
  return 0;
}

static int CBaseEntity_WorldToEntitySpace (lua_State *L) {
  luaL_checkentity(L, 1)->WorldToEntitySpace(luaL_checkvector(L, 2), &luaL_checkvector(L, 3));
  return 0;
}

// HL2SB: what a NULL entity answers to any method call.  See the NULL branch of
// CBaseEntity___index(): GMod's NULL sentinel returns false for every method, and
// scripts depend on it (weapon_medkit's CanHeal() calls ent:IsPlayer() on a trace
// entity that is NULL whenever the trace hit nothing).
static int HL2SB_NullEntityMethod (lua_State *L) {
  lua_pushboolean(L, false);
  return 1;
}

// HL2SB (2026-10-07): one class-metatable lookup for the dynamic-type fallback
// at the bottom of CBaseEntity___index.  Answers false and leaves the stack
// untouched when the class has no metatable in this Lua state or the key is
// absent from it; on true the value sits alone on top of the stack.
static bool HL2SB_PushClassField (lua_State *L, const char *pszMetatable, const char *pszField)
{
  if (!lua_hasmetatable(L, pszMetatable))
    return false;

  luaL_getmetatable(L, pszMetatable);
  lua_pushstring(L, pszField);
  lua_rawget(L, -2);                       /* [meta, value|nil] */
  if (lua_isnil(L, -1))
  {
    lua_pop(L, 2);
    return false;
  }
  lua_remove(L, -2);                       /* [value] */
  return true;
}

// HL2SB: the shared NULL branch for every entity-class __index (Player,
// CHL2MP_Player, CBaseCombatWeapon, NPC/NextBot, CBaseAnimating on both
// realms).  Reference behavior for the NULL sentinel, settled against the
// reference binary (2026-10-12, portalgun spam round):
//
//   known class method key -> the method resolves (weapon_medkit's CanHeal()
//     calls ent:IsPlayer() on a trace miss and gets false back);
//   any other key          -> nil, and nothing raises.
//
// Two past failures sit at the two ends of this rule.  Raising made the
// global IsValid() (util.lua:318, `object.IsValid`) throw on every hook that
// probes a player who has already left.  Stubbing EVERY key with the
// false-returning method went too far the other way: data-field probes read
// truthy, so the portalgun HUDPaint hook did
//     IsValid( LocalPlayer():GetActiveWeapon().ViewModelOverride )
// on an unarmed player, got the stub FUNCTION where the reference yields nil,
// and util.lua:318 died indexing a function ("attempt to index a function
// value") every frame.  Known keys still get the stub rather than the real
// binding: the reference hands out the real function (its bindings tolerate a
// NULL self), fork bindings assume a live C++ pointer and would crash on one
// -- and the stub keeps the 2026-09-20 fix (NULL:IsValid() must be callable,
// never the literal false).
void HL2SB_PushNullEntityIndex (lua_State *L, const char *pszField) {
  if (pszField == NULL) {
    lua_pushnil(L);
    return;
  }

  bool bKnown = false;

  // The receiver's own class metatable rides along on the NULL sentinel
  // userdata; then the same parent chain the live path walks (each class
  // keeps its own level, CBaseAnimating/CBaseEntity are the shared bases).
  if ( lua_getmetatable( L, 1 ) ) {
    lua_pushstring( L, pszField );
    lua_rawget( L, -2 );
    if ( !lua_isnil( L, -1 ) ) {
      lua_remove( L, -2 );
      bKnown = true;
    } else {
      lua_pop( L, 2 );
    }
  }

  // These methods handle expired receivers themselves. Only players
  // inherit the nickname aliases, even after the native entity is gone.
  if ( !Q_strcmp( pszField, "GetName" ) || !Q_strcmp( pszField, "SetName" ) ||
       !Q_strcmp( pszField, "Name" ) || !Q_strcmp( pszField, "SetKeyValue" ) ) {
    if ( bKnown )
      return;
    if ( luaL_testudata( L, 1, "CHL2MP_Player" ) && HL2SB_PushClassField( L, LUA_BASEPLAYERLIBNAME, pszField ) )
      return;
    if ( !HL2SB_PushClassField( L, LUA_BASEENTITYLIBNAME, pszField ) )
      lua_pushnil( L );
    return;
  }

  static const char *const s_pszNullIndexParents[] = {
    "CBasePlayer", "CHL2MP_Player", "CBaseCombatWeapon",
    "NPC", "NextBot", "CBaseAnimating", "CBaseEntity"
  };
  for ( int i = 0; !bKnown && i < (int)ARRAYSIZE( s_pszNullIndexParents ); i++ )
    bKnown = HL2SB_PushClassField( L, s_pszNullIndexParents[i], pszField );

  if ( bKnown ) {
    // These methods handle NULL receivers themselves.
    if (lua_isfunction(L,-1) && (!Q_strncmp(pszField,"GetDT",5) || !Q_strncmp(pszField,"SetDT",5) || !Q_strcmp(pszField,"EntIndex") || !Q_strcmp(pszField,"entindex"))) return;
    lua_pop( L, 1 );   /* drop the looked-up value; answer the call-safe stub */
    lua_pushcfunction( L, HL2SB_NullEntityMethod );
  } else {
    lua_pushnil( L );
  }
}

static int CBaseEntity___index (lua_State *L) {
  CBaseEntity *pEntity = lua_toentity(L, 1);
  if (pEntity == NULL) {
    /* HL2SB: delegate to the shared NULL branch -- see the rule and both
    ** past failures (raise vs. stub-everything) on HL2SB_PushNullEntityIndex
    ** above.  Reference behavior: known method keys resolve, unknown keys
    ** read as nil, nothing raises.
    */
    HL2SB_PushNullEntityIndex( L, lua_tostring( L, 2 ) );
    return 1;
  }
  // Match the shared Entity lookup even before extensions/entity.lua loads.
  lua_getmetatable(L, 1);
  lua_pushvalue(L, 2);
  lua_rawget(L, -2);
  if (!lua_isnil(L, -1))
    return 1;
  lua_pop(L, 2);
  const char *field = luaL_checkstring(L, 2);
  if (Q_strcmp(field, "m_bAllowPrecache") == 0)
    lua_pushboolean(L, pEntity->m_bAllowPrecache);
  else if (Q_strcmp(field, "Owner") == 0) {
    // Explicit script fields take precedence over the legacy entity owner.
    if ( lua_isrefvalid( L, pEntity->m_nTableReference ) )
    {
      lua_getref( L, pEntity->m_nTableReference );
      lua_getfield( L, -1, "Owner" );
      if ( !lua_isnil( L, -1 ) )
      {
        lua_remove( L, -2 );   // instance table out, the value stays on top
        return 1;
      }
      lua_pop( L, 2 );         // no script Owner -- fall through to the C entity
    }
    CBaseEntity::PushLuaInstanceSafe(L, pEntity->GetOwnerEntity());
  }
  else if (Q_strcmp(field, "m_flAnimTime") == 0)
    lua_pushnumber(L, pEntity->m_flAnimTime);
  else if (Q_strcmp(field, "m_flSimulationTime") == 0)
    lua_pushnumber(L, pEntity->m_flSimulationTime);
  else if (Q_strcmp(field, "m_flSpeed") == 0)
    lua_pushnumber(L, pEntity->m_flSpeed);
  else if (Q_strcmp(field, "m_iClassname") == 0)
    lua_pushstring(L, STRING( pEntity->m_iClassname ));
  else if (Q_strcmp(field, "m_iHealth") == 0)
    lua_pushinteger(L, pEntity->m_iHealth);
  else if (Q_strcmp(field, "m_nLastThinkTick") == 0)
    lua_pushinteger(L, pEntity->m_nLastThinkTick);
  else if (Q_strcmp(field, "m_nModelIndex") == 0)
    lua_pushinteger(L, pEntity->m_nModelIndex);
  else if (Q_strcmp(field, "touchStamp") == 0)
    lua_pushinteger(L, pEntity->touchStamp);
  // The client still allows script functions to override shared methods.
  else if (lua_isrefvalid(L, pEntity->m_nTableReference)) {
    lua_getref(L, pEntity->m_nTableReference);
    lua_getfield(L, -1, field);
    if (lua_isnil(L, -1)) {
      /* HL2SB GMod compat (2026-10-08): Entity:SetVar( name, value ) stores
      ** under the instance table's vars subtable ("__hl2sb_vars") while GMod
      ** stores on the script table itself - so the standard addon idiom
      **     bomb:SetVar( "DetTime", 20 ) ... later self.DetTime
      ** read nil here, timer.Simple(nil, ...) raised "number expected, got
      ** nil", and nukepack's timed detonation pack never armed its fuse (the
      ** planted C4 sat forever).  Same precedence as top-level instance
      ** data: a C method beats a non-function data field, a script function
      ** beats everything.  Slots below the returned answer are discarded by
      ** the VM, so the early returns need no cleanup. */
      lua_pop(L, 1);   /* the nil; instance table stays */
      if (HL2SB_EntityPushVarsTable(L, pEntity, false)) {
        lua_getfield(L, -1, field);                /* [inst, vartab, val] */
        if (lua_isnil(L, -1)) {
          lua_pop(L, 3);                           /* nothing in vars -> meta */
          lua_getmetatable(L, 1);
          lua_getfield(L, -1, field);
        } else if (!lua_isfunction(L, -1)) {
          lua_getmetatable(L, 1);                  /* [inst, vartab, val, meta] */
          lua_getfield(L, -1, field);              /* [inst, vartab, val, meta, cval] */
          if (lua_isfunction(L, -1))
            return 1;                              /* C method wins */
          lua_pop(L, 2);                           /* meta + cval */
          return 1;                                /* the stored value answers */
        } else {
          return 1;                                /* script function wins */
        }
      } else {
        lua_pop(L, 1);                             /* no instance vartab -> meta */
        lua_getmetatable(L, 1);
        lua_getfield(L, -1, field);
      }
    } else if (!lua_isfunction(L, -1)) {
      /* data field in the table -- but does a C method own the name?  If it
      ** does, the method is already on top and is the answer; otherwise drop
      ** the meta lookup and return the table's value. */
      lua_getmetatable(L, 1);
      lua_getfield(L, -1, field);
      if (lua_isfunction(L, -1))
        return 1;            /* C method wins over a data field */
      lua_pop(L, 2);         /* meta + nil -- table value back on top */
    }
  }
  else {
    lua_getmetatable(L, 1);
    lua_getfield(L, -1, field);
  }

  /* HL2SB (2026-10-07): dynamic-type class fallback.  An entity that reached
  ** Lua through this plain metatable -- a trace result, EffectData:GetEntity,
  ** SWEP:Equip's new owner, any binding that pushes with lua_pushentity --
  ** used to answer only the CBaseEntity method set: Player:GetAmmoCount,
  ** Player:GetShootPos, Weapon:IsCarriedByLocalPlayer-style class methods and
  ** the CBaseAnimating sequence set were all nil here, because this fork
  ** splits one method set per class where GMod keeps a single entity class
  ** table.  When nothing above answered, look the key up in the metatable of
  ** the entity's REAL class (most specific first, then the animating base).
  ** Only reached on the nil path, so the common per-field read cost is
  ** unchanged. */
  if ( lua_isnil( L, -1 ) )
  {
    lua_pop( L, 1 );                       /* drop the nil; scratch below */

    bool bAnswered = false;
    if ( pEntity->IsPlayer() )
      bAnswered = HL2SB_PushClassField( L, "CBasePlayer", field );
    else if ( pEntity->IsWeapon() )
      bAnswered = HL2SB_PushClassField( L, "CBaseCombatWeapon", field );

    if ( !bAnswered && ( pEntity->GetBaseAnimating() != NULL ||
         !Q_strcmp( field, "GetBoneCount" ) || !Q_strcmp( field, "GetBoneName" ) ||
         !Q_strcmp( field, "GetBodyGroups" ) ) )
      bAnswered = HL2SB_PushClassField( L, "CBaseAnimating", field );

    if ( !bAnswered )
      lua_pushnil( L );
  }

  /* HL2SB GMod compat: GMod's deprecated entity self-reference fields.
  ** A large share of old addons open ENT:Initialize with
  **     self.Entity:SetModel( "models/..." )
  ** (mk-82_sent_he_missile/init.lua:13, npc_scp_049.lua:98, ...) and SWEPs
  ** spell the weapon the same way: self.Weapon.  GMod answers both with the
  ** entity itself.  Unimplemented, the lookup was nil and the first
  ** Initialize line raised "attempt to index a nil value (field 'Entity')"
  ** -- before SetModel ran, so the server never precached a model and every
  ** such entity reached the client invisible (2026-09-21).
  ** Lowest priority: only when neither the script table nor the C bindings
  ** answered the key. */
  if ( lua_isnil( L, -1 ) &&
       ( Q_stricmp( field, "Entity" ) == 0 || Q_stricmp( field, "Weapon" ) == 0 ) )
  {
    lua_pop( L, 1 );
    lua_pushvalue( L, 1 );       /* self.Entity == self, like GMod */
  }
  return 1;
}

static int CBaseEntity___newindex (lua_State *L) {
  CBaseEntity *pEntity = lua_toentity(L, 1);
  if (pEntity == NULL) {
    /* HL2SB (2026-10-03): a field WRITE on the NULL sentinel is silently
    ** discarded.  GMod's Entity metatable __newindex is a plain (empty)
    ** table, so `ent:GetActiveWeapon().UseReleased = true` on an unarmed
    ** player lands in that table without any error - this branch used to
    ** raise "attempt to index a NULL entity" and killed the portalgun's
    ** Think pump once per unarmed player per tick.  Reads stay soft too
    ** (see CBaseEntity___index). */
    return 0;
  }
  const char *field = luaL_checkstring(L, 2);
#ifdef CLIENT_DLL
  pEntity->UpdateScriptedRenderTransform( L, field, 3 );
#endif
  if (Q_strcmp(field, "m_bAllowPrecache") == 0)
    pEntity->m_bAllowPrecache = luaL_checkboolean(L, 3);
  else if (Q_strcmp(field, "m_flAnimTime") == 0)
    pEntity->m_flAnimTime = luaL_checknumber(L, 3);
  else if (Q_strcmp(field, "m_flSimulationTime") == 0)
    pEntity->m_flSimulationTime = luaL_checknumber(L, 3);
  else if (Q_strcmp(field, "m_flSpeed") == 0)
    pEntity->m_flSpeed = luaL_checknumber(L, 3);
  else if (Q_strcmp(field, "m_iClassname") == 0)
    pEntity->m_iClassname = MAKE_STRING( luaL_checkstring(L, 3) );
  else if (Q_strcmp(field, "m_iHealth") == 0)
    pEntity->m_iHealth = luaL_checkint(L, 3);
  else if (Q_strcmp(field, "m_nLastThinkTick") == 0)
    pEntity->m_nLastThinkTick = luaL_checkint(L, 3);
  else if (Q_strcmp(field, "m_nModelIndex") == 0)
    pEntity->m_nModelIndex = luaL_checkint(L, 3);
  else if (Q_strcmp(field, "touchStamp") == 0)
    pEntity->touchStamp = luaL_checkint(L, 3);
  else {
    HL2SB_PushEntityInstanceTable( L, pEntity );
    lua_pushvalue( L, 3 );
    lua_setfield( L, -2, field );
	lua_pop( L, 1 );
  }
  return 0;
}

static int CBaseEntity___eq (lua_State *L) {
  const bool equal = HL2SB_IsEntityUserdata(L, 1) &&
                     HL2SB_IsEntityUserdata(L, 2) &&
                     lua_toentity(L, 1) == lua_toentity(L, 2);
  lua_pushboolean(L, equal);
  return 1;
}

#ifdef CLIENT_DLL
// OnEntityCreated sees the ordinary Entity wrapper before CSEnt promotion.
void OPGM_PushLocalEntityString( lua_State *L, C_BaseEntity *entity )
{
  const char *name = dynamic_cast<C_ClientRagdoll *>( entity ) ? "class C_ClientRagdoll" : entity->GetClassname();
  lua_pushfstring( L, "Entity [-1][%s]", name );
}
#endif

static int CBaseEntity___tostring (lua_State *L) {
  CBaseEntity *pEntity = lua_toentity(L, 1);
  if (pEntity == NULL)
    lua_pushstring(L, "NULL");
#ifdef CLIENT_DLL
  else if (pEntity->entindex() == -1)
    OPGM_PushLocalEntityString( L, pEntity );
#endif
  else
    lua_pushfstring(L, "CBaseEntity: %d %s", pEntity->entindex(), pEntity->GetClassname());
  return 1;
}

static int OPGM_EntityConcat( lua_State *L )
{
  for ( int i = 1; i <= 2; ++i )
  {
    if ( lua_isstring( L, i ) )
    {
      lua_pushvalue( L, i );
      continue;
    }

    if ( !lua_isnil( L, i ) && !HL2SB_IsEntityUserdata( L, i ) )
      return luaL_typerror( L, i, "Entity or string" );
    CBaseEntity *entity = lua_toentity( L, i );
    if ( entity )
      lua_pushfstring( L, "[Entity [%d][%s]]", entity->entindex(), entity->GetClassname() );
    else
      lua_pushliteral( L, "[[NULL ENTITY]]" );
  }
  lua_concat( L, 2 );
  return 1;
}


//-----------------------------------------------------------------------------
// Purpose: HL2SB - Entity:IsValid()
//
// GMod's lua/includes/util.lua:314 defines the global IsValid() as
//
//     local isvalid = object.IsValid
//     if ( !isvalid ) then return false end
//     return isvalid( object )
//
// and this engine bound no such method, so IsValid() answered FALSE for every
// entity and every player -- including LocalPlayer().  That one wrong answer
// broke two GMod HUDs:
//   * lua/game/client/hl2sb_cl_hudpickup.lua gates every pickup on
//     IsValid/Alive of the local player, so the pickup list never filled;
//   * lua/includes/modules/undo.lua gates AddEntity/SetPlayer/Finish on
//     "if ( !IsValid( x ) ) then return end", so every undo was dropped and the
//     undo command always answered "no undo entry recorded".
//
// Reaching this method means the userdata resolved to the metatable, i.e. the
// engine pointer is non-NULL -- a removed entity is a NULL entity userdata whose
// field lookup now yields nil instead (see CBaseEntity___index).
//-----------------------------------------------------------------------------
static int CBaseEntity_IsValid (lua_State *L) {
  CBaseEntity *entity = lua_toentity(L, 1);
#ifdef CLIENT_DLL
  lua_pushboolean(L, entity != NULL && entity->entindex() != 0);
#else
  lua_pushboolean(L, entity != NULL && entity != GetWorldEntity());
#endif
  return 1;
}


//-----------------------------------------------------------------------------
// Purpose: HL2SB GMod compat - Entity:IsVehicle().
//
// GMod answers whether the entity is a vehicle, and shipped HL2SB content calls
// it: lua/includes/modules/properties.lua:142 gates the hovered-entity filter on
//
//     if ( veh:IsValid() && ( !veh:IsVehicle() || !veh:GetThirdPersonMode() ) ) then
//
// so without it that whole client path raised "attempt to call a nil value
// (method 'IsVehicle')".  lua_entityisvehicle() is the same predicate the
// "Vehicle" metatable is handed out by (lvehicle_shared.cpp), so the two can
// never disagree.
//-----------------------------------------------------------------------------
static int CBaseEntity_IsVehicle (lua_State *L) {
  lua_pushboolean(L, lua_entityisvehicle(lua_toentity(L, 1)));
  return 1;
}


// HL2SB GMod compat: GMod's Entity:SetAngles / GetAngles / SetVelocity, which
// this fork only had as SetLocalAngles and (on the physics object only)
// SetVelocity.  The ported flechette gun arms its projectile with
//     ent:SetAngles( fwd:Angle() )
//     ent:SetVelocity( fwd * 2000 )
// so without them the shot still stops before the entity is spawned.
static int CBaseEntity_SetAngles (lua_State *L) {
  CBaseEntity *pEntity = OPGM_CheckTransformEntity( L );
  QAngle angWorld = luaL_checkangle(L, 2);
  const float limit = 360000.0f * 360000.0f;
  for ( int i = 0; i < 3; ++i )
  {
    if ( !( angWorld[i] > -limit && angWorld[i] < limit ) )
    {
#ifdef CLIENT_DLL
      Warning( "%s[%i]:SetAngles( %f %f %f ): Ignoring unreasonable angles.\n",
               pEntity->GetDebugName(), pEntity->entindex(), angWorld.x, angWorld.y, angWorld.z );
#else
      Warning( "Entity:SetAngles: ignoring unreasonable angles (%g, %g, %g)\n",
               angWorld.x, angWorld.y, angWorld.z );
#endif
      return 0;
    }
  }

#ifdef GAME_DLL
  // SetAbsAngles converts to parent-local angles and may run OnAngleChange.
  EHANDLE handle = pEntity;
  pEntity->SetAbsAngles( angWorld );
  if ( !handle.Get() || pEntity->IsMarkedForDeletion() )
    return 0;
  // The native vehicle teleport branch is narrower than the Lua Vehicle
  // metatable, which also includes parented prisoner pods used as seats.
  if ( lua_entityisvehicle( pEntity ) &&
       ( pEntity->ClassMatches( "prop_vehicle_jeep" ) ||
         pEntity->ClassMatches( "prop_vehicle_jeep_old" ) ||
         pEntity->ClassMatches( "prop_vehicle_apc" ) ) )
  {
    pEntity->Teleport( NULL, &angWorld, NULL );
    return 0;
  }

  // A frozen steering reference still needs its physics rotation updated.
  // During a simulation step the physics position can lead the entity origin.
  IPhysicsObject *physics = pEntity->VPhysicsGetObject();
  if ( physics && pEntity->GetMoveType() != MOVETYPE_NONE )
  {
    CBaseAnimating *animating = pEntity->GetBaseAnimating();
    if ( animating && animating->IsRagdoll() )
      return 0;
    Vector position;
    physics->GetPosition( &position, NULL );
    physics->SetPosition( position, angWorld, true );
  }
#else
  pEntity->SetAbsAngles( angWorld );
  if ( IPhysicsObject *pObject = OPGM_ClientTransformBody( pEntity ) )
  {
    Vector vecPhysics;
    pObject->GetPosition( &vecPhysics, NULL );
    pObject->SetPosition( vecPhysics, angWorld, true );
  }
#endif
  return 0;
}

static int CBaseEntity_GetAngles (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity(L, 1);
#ifdef CLIENT_DLL
  lua_pushangle(L, entity->CBaseEntity::GetRenderAngles());
#else
  lua_pushangle(L, entity->GetAbsAngles());
#endif
  return 1;
}

static int CBaseEntity_SetVelocity (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  pEntity->SetBaseVelocity(luaL_checkvector(L, 2));
  return 0;
}

static int CBaseEntity_GetVelocity (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity(L, 1);
  Vector velocity = vec3_origin;
  const MoveType_t moveType = entity->GetMoveType();
#ifdef CLIENT_DLL
  // Networked props may have only interpolated origins on the client.
  if (moveType == MOVETYPE_FLY || moveType == MOVETYPE_FLYGRAVITY ||
      (entity->IsPlayer() && moveType != MOVETYPE_NONE))
    velocity = entity->GetAbsVelocity();
  else
    entity->EstimateAbsVelocity(velocity);
#else
  if (moveType != MOVETYPE_VPHYSICS)
    velocity = entity->GetAbsVelocity();
#endif
  if (moveType == MOVETYPE_VPHYSICS) {
    IPhysicsObject *physics = entity->VPhysicsGetObject();
    if (physics) physics->GetVelocity(&velocity, NULL);
  }
  lua_pushvector(L, velocity);
  return 1;
}

// HL2SB GMod compat: the direction vectors GMod exposes on every entity.  GMod
// weapon scripts build their knockback from them - weapon_fists/shared.lua:127
//     dmginfo:SetDamageForce( self.Owner:GetRight() * 4912 + self.Owner:GetForward() * 9998 )
// and threw "attempt to call a nil value (method 'GetRight')" 185 times in one
// run, which aborted DealDamage() before it could apply anything.
static void lua_pushdirection (lua_State *L, CBaseEntity *pEntity, int nWhich) {
  Vector vecForward, vecRight, vecUp;
  pEntity->GetVectors( &vecForward, &vecRight, &vecUp );

  switch ( nWhich ) {
    case 0:  lua_pushvector( L, vecForward ); break;
    case 1:  lua_pushvector( L, vecRight ); break;
    case 2:  lua_pushvector( L, -vecRight ); break;   // GetLeft
    default: lua_pushvector( L, vecUp ); break;
  }
}

static int CBaseEntity_GetForward (lua_State *L) { lua_pushdirection( L, luaL_checkentity(L, 1), 0 ); return 1; }
static int CBaseEntity_GetRight (lua_State *L) { lua_pushdirection( L, luaL_checkentity(L, 1), 1 ); return 1; }
static int CBaseEntity_GetLeft (lua_State *L) { lua_pushdirection( L, luaL_checkentity(L, 1), 2 ); return 1; }
static int CBaseEntity_GetUp (lua_State *L) { lua_pushdirection( L, luaL_checkentity(L, 1), 3 ); return 1; }

// HL2SB GMod compat: GMod's Entity:TakeDamageInfo( dmginfo ) - the call GMod
// weapons make to actually apply a hit (weapon_fists/shared.lua:136).  It was
// missing entirely: grepping "TakeDamageInfo" only finds the metatable alias in
// lsrcinit.cpp, not a binding.  The server applies it through the same
// CBaseEntity::TakeDamage() the existing TakeDamage binding uses; the client has
// no damage authority, so it accepts and ignores the call.
static int CBaseEntity_TakeDamageInfo (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  CTakeDamageInfo info = luaL_checkdamageinfo(L, 2);

#ifndef CLIENT_DLL
  pEntity->TakeDamage( info );
#else
  (void)pEntity;
  (void)info;
#endif

  return 0;
}

//-----------------------------------------------------------------------------
// HL2SB GMod compat: Entity:GetOwner() -- the m_hOwnerEntity every GMod spawn
// script reads back (cod_c4 asks dmginfo:GetInflictor():GetOwner(); undo.lua's
// carried-weapon check asks ent:GetOwner()).  The WEAPON metatable already had
// a GetOwner (its owner is a CBaseCombatCharacter); the generic entity had
// nothing, so those reads raised "attempt to call a nil value".  The shared
// C++ accessor for the same field is GetOwnerEntity().
//-----------------------------------------------------------------------------
static int CBaseEntity_GetOwner (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity( L, 1 );
  CBaseViewModel *viewModel = dynamic_cast<CBaseViewModel *>( entity );
  CBaseEntity *owner = viewModel ? viewModel->GetOwner() : entity->GetOwnerEntity();
  CBaseEntity::PushLuaInstanceSafe( L, owner );
  return 1;
}

// HL2SB (2026-09-22): Entity:GetNoDraw() -- the EF_NODRAW flag read side.
// GMod's halo library ducks these; our halo.lua's RT path calls GetNoDraw
// directly on every halo entity every frame, and a scripted entity without
// the method raised "attempt to call a nil value (method 'GetNoDraw')"
// 160+ times per session.  SetNoDraw already exists near the top of this
// file (cod_c4 fix) -- do not redefine it here (C2084).
static int CBaseEntity_GetNoDraw (lua_State *L) {
  lua_pushboolean( L, ( luaL_checkentity( L, 1 )->GetEffects() & EF_NODRAW ) != 0 );
  return 1;
}

#ifdef GAME_DLL
static int CBaseEntity_GetName (lua_State *L) {
  CBaseEntity *pEntity = OPGM_CheckEntityReceiver( L );
  lua_pushstring( L, STRING( pEntity->GetEntityName() ) );
  return 1;
}

static int CBaseEntity_SetName (lua_State *L) {
  CBaseEntity *pEntity = OPGM_CheckEntityReceiver( L );
  const char *pszName = luaL_checkstring( L, 2 );
  // The target name must outlive the Lua string that supplied it.
  pEntity->SetName( AllocPooledString( pszName ) );
  return 0;
}

//-----------------------------------------------------------------------------
// HL2SB GMod compat: NPC:AddEntityRelationship( target, disposition, priority ).
// scp049's targeting scheme makes every AI NPC love or hate the bot's hidden
// npc_bullseye through this call; without it stock NPCs never fight nextbots.
// Disposition is the D_ enum, whose values are Source's own Disposition_t
// (D_HT=1 hate, D_FR=2 fear, D_LI=3 like, D_NU=4 neutral) -- addons pass raw
// numbers.
//-----------------------------------------------------------------------------
static int CBaseEntity_AddEntityRelationship (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  CBaseEntity *pTarget = lua_toentity( L, 2 );
  int nDisposition = luaL_checkint( L, 3 );
  int nPriority = luaL_optint( L, 4, 0 );

  CAI_BaseNPC *pNPC = pEntity->MyNPCPointer();
  if ( pNPC == NULL || pTarget == NULL )
    return 0;

  pNPC->AddEntityRelationship( pTarget, (Disposition_t)nDisposition, nPriority );
  return 0;
}

//-----------------------------------------------------------------------------
// HL2SB GMod compat: NPC:GetNPCState() (wiki: returns the NPC_STATE enum,
// server realm).  scp173 keys "can anyone see me" on
//     currVictim:GetNPCState() != NPC_STATE_DEAD
// With no binding the call errored inside its think coroutine every tick and
// the statue never moved.  Non-NPC entities answer NPC_STATE_NONE the same
// way CBaseEntity::MyNPCPointer() answers NULL.
//-----------------------------------------------------------------------------
static int CBaseEntity_GetNPCState (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  CAI_BaseNPC *pNPC = pEntity->MyNPCPointer();
  lua_pushinteger( L, pNPC ? (int)pNPC->GetState() : NPC_STATE_NONE );
  return 1;
}

//-----------------------------------------------------------------------------
// HL2SB GMod compat: NPC:AddRelationship( relationstring ) (wiki: single
// string "npc_class D_FR 9999", server realm).  scp173's OnEntityCreated hook
// calls ent:AddRelationship("npc_scp173 D_FR 9999") so every stock NPC fears
// the statue.  The string goes straight to CAI_BaseNPC::AddRelationship, the
// same parser the ai_addrelationship console command uses.  Non-NPC entities
// are silently ignored (the GMod call is also an NPC-only no-op there).
//-----------------------------------------------------------------------------
static int CBaseEntity_AddRelationship (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  const char *pszRelationship = luaL_checkstring( L, 2 );
  CAI_BaseNPC *pNPC = pEntity->MyNPCPointer();
  if ( pNPC == NULL )
    return 0;
  pNPC->AddRelationship( pszRelationship, NULL );
  return 0;
}
#endif

//-----------------------------------------------------------------------------
// HL2SB GMod compat: Entity:GetRenderGroup() (wiki: returns the RENDERGROUP
// enum).  scp173's clientside coroutine asks EVERY entity for its render
// group and reports it to the server, whose line-of-sight check then tells
// "watched through a window" from "watched through a wall".  Scripted
// entities answer ENT.RenderGroup (CBaseScripted::GetRenderGroup already
// resolves it, both realms). CSEnt models use their live material group.
// World props and doors retain the usual opaque group for solid geometry.
// The one lie: a translucent-material prop also reads opaque here, which
// makes the statue more conservative (it freezes), never less.
//-----------------------------------------------------------------------------
static int CBaseEntity_GetRenderGroup (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  CBaseScripted *pScripted = dynamic_cast< CBaseScripted * >( pEntity );
#ifdef CLIENT_DLL
  const bool useModelGroup = luaL_testudata( L, 1, "CSEnt" ) && pEntity->GetModel();
  lua_pushinteger( L, pScripted || useModelGroup ? (int)pEntity->GetRenderGroup() : RENDER_GROUP_OPAQUE_ENTITY );
#else
  // Only the client ever asks (scp173's settings coroutine is autorun/client),
  // and CBaseScripted::GetRenderGroup / RenderGroup_t are client-only too.
  // Answer GMod's opaque group (7) for anything a server-side script asks.
  (void)pScripted;
  lua_pushinteger( L, 7 );  // RENDER_GROUP_OPAQUE_ENTITY
#endif
  return 1;
}

//-----------------------------------------------------------------------------
// HL2SB GMod compat: Entity:NextThink( time ) (wiki: shared, ENT:Think only).
// GMod scripted entities drive their think rate through it -- scp173's
// ENT:Think ends in self:NextThink( CurTime() ) and every call died with
// "attempt to call a nil value (method 'NextThink')", so the statue thought
// exactly never.  Server routes into SetNextThink; the client has no
// server-think clock and routes into SetNextClientThink (the same split
// CBaseScripted::Spawn already makes).  GMod returns true so scripts can
// tail-call it; we do the same.
//-----------------------------------------------------------------------------
static int CBaseEntity_NextThink (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  float flTime = (float)luaL_checknumber( L, 2 );
#ifdef CLIENT_DLL
  pEntity->SetNextClientThink( flTime );
#else
  pEntity->SetNextThink( flTime );
#endif
  lua_pushboolean( L, true );
  return 1;
}

#ifdef GAME_DLL
//-----------------------------------------------------------------------------
// HL2SB GMod compat: the small slice of GMod's NPC scripting API npc_scp173
// uses.  All are CAI_BaseNPC calls through MyNPCPointer(); non-NPC entities
// are silently ignored, matching how GMod's own NPC methods behave on
// non-NPC entities (the calls come from ENT code that can also run on the
// plain scripted "anim" variant).
//
//   SetHullType( hull ) / SetHullSizeNormal()   -- npc_scp173 Initialize
//   CapabilitiesAdd( caps )                     -- bit.bor of the CAP_* globals
//   SetCondition( cond )                       -- the chase-enemy path
//   SetSchedule( sched )                        -- SCHED_* ids; resolves through
//                                                 GetScheduleOfType, the same
//                                                 translation Source's own
//                                                 ai_schedule tasks use
//   StopMoving()                                -- the freeze path
//-----------------------------------------------------------------------------
static int CBaseEntity_SetHullType (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  CAI_BaseNPC *pNPC = pEntity->MyNPCPointer();
  if ( pNPC == NULL )
    return 0;
  pNPC->SetHullType( (Hull_t)luaL_checkint( L, 2 ) );
  return 0;
}

static int CBaseEntity_SetHullSizeNormal (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  CAI_BaseNPC *pNPC = pEntity->MyNPCPointer();
  if ( pNPC == NULL )
    return 0;
  pNPC->SetHullSizeNormal();
  return 0;
}

static int CBaseEntity_CapabilitiesAdd (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  CAI_BaseNPC *pNPC = pEntity->MyNPCPointer();
  if ( pNPC == NULL )
    return 0;
  pNPC->CapabilitiesAdd( luaL_checkint( L, 2 ) );
  return 0;
}

static int CBaseEntity_SetCondition (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  CAI_BaseNPC *pNPC = pEntity->MyNPCPointer();
  if ( pNPC == NULL )
    return 0;
  pNPC->SetCondition( luaL_checkint( L, 2 ) );
  return 0;
}

static int CBaseEntity_SetSchedule (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  CAI_BaseNPC *pNPC = pEntity->MyNPCPointer();
  if ( pNPC == NULL )
    return 0;
  int nSched = luaL_checkint( L, 2 );
  pNPC->SetSchedule( nSched );
  return 0;
}

static int CBaseEntity_StopMoving (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  CAI_BaseNPC *pNPC = pEntity->MyNPCPointer();
  if ( pNPC == NULL )
    return 0;
  pNPC->GetNavigator()->StopMoving();
  return 0;
}
#endif

//-----------------------------------------------------------------------------
// HL2SB GMod compat: Entity:PhysicsInitShadow( allowMovement, allowRotation )
// (wiki).  scp049-2's CollisionSetup calls it while booting; without the
// binding the whole Initialize aborted and the zombie never got up.  Both
// realms' entity classes carry VPhysicsInitShadow.
//-----------------------------------------------------------------------------
static int CBaseEntity_PhysicsInitShadow (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  bool bAllowMovement = luaL_optboolean( L, 2, true );
  bool bAllowRotation = luaL_optboolean( L, 3, false );

  pEntity->VPhysicsInitShadow( bAllowMovement, bAllowRotation );
  return 0;
}

//-----------------------------------------------------------------------------
// Entity:IsConstraint is a server-side type check. The client retains its
// existing class-name compatibility behavior.
//-----------------------------------------------------------------------------
#ifdef CLIENT_DLL
static const char *s_pHL2SB_ConstraintClasses[] = {
  "phys_constraint",
  "phys_constraintsystem",
  "phys_hinge",
  "phys_ballsocket",
  "phys_slideconstraint",
  "phys_lengthconstraint",
  "phys_pulleyconstraint",
  "phys_ragdollconstraint",
  "phys_axisconstraint",
  "phys_rotateconstraint",
  "phys_weld",
  "phys_spring",
  "phys_keepupright",
};

static bool HL2SB_IsConstraintClass (const char *pszClass) {
  if (pszClass == NULL)
    return false;

  for (int i = 0; i < ARRAYSIZE(s_pHL2SB_ConstraintClasses); ++i) {
    if (!Q_stricmp(pszClass, s_pHL2SB_ConstraintClasses[i]))
      return true;
  }

  return false;
}
#endif

static int CBaseEntity_IsConstraint (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
#ifdef CLIENT_DLL
  lua_pushboolean(L, pEntity != NULL && HL2SB_IsConstraintClass(pEntity->GetClassname()));
#else
  const bool isConstraint = dynamic_cast<CPhysConstraint *>(pEntity) != NULL &&
      Q_stricmp(pEntity->GetClassname(), "phys_slideconstraint") != 0;
  lua_pushboolean(L, isConstraint);
#endif
  return 1;
}

//-----------------------------------------------------------------------------
// HL2SB GMod compat: Entity:SendLua( code ).
//
// SendLua and BroadcastLua share the same per-recipient transport.
//-----------------------------------------------------------------------------
#ifndef CLIENT_DLL
void HL2SB_SendLuaCommand( CBasePlayer *player, const char *code );
#endif

static int CBaseEntity_SendLua (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);

#ifndef CLIENT_DLL
  if (pEntity == NULL || !pEntity->IsPlayer())
    return luaL_error(L, "Player entity is NULL or not a player (!?)");

  const char *pszCode = luaL_checkstring(L, 2);

  // Reference anti-freeze: code containing this substring never gets sent.
  if (strstr( pszCode, "while true do end" ) != NULL)
    return 0;

  if (engine != NULL)
    HL2SB_SendLuaCommand( ToBasePlayer( pEntity ), pszCode );
#endif

  return 0;
}

//-----------------------------------------------------------------------------
// HL2SB GMod compat: BroadcastLua( code ).
//
// Server realm sends to every connected player, the same transport as
// SendLua above.  Client realm keeps the name as a no-op - the reference
// registers the binding on both realms and the client half does nothing,
// so plugins that call it there keep working instead of dying on a nil.
//-----------------------------------------------------------------------------
static int luasrc_BroadcastLua (lua_State *L) {
#ifndef CLIENT_DLL
  const char *pszCode = luaL_checkstring(L, 1);
  if (pszCode == NULL || engine == NULL)
    return 0;

  for (int i = 1; i <= gpGlobals->maxClients; ++i) {
    CBasePlayer *pPlayer = ToBasePlayer(CBaseEntity::Instance(i));
    if (pPlayer != NULL)
      HL2SB_SendLuaCommand( pPlayer, pszCode );
  }
#endif
  return 0;
}

//-----------------------------------------------------------------------------
// HL2SB GMod compat: Entity:GetSaveTable(), Entity:GetInternalVariable( name )
// and Entity:SetSaveValue( name, value ).
//
// All three read the entity's own data descriptions: CBaseEntity::GetDataDescMap()
// plus its ->baseMap chain.  That chain starts at the MOST DERIVED class, so the
// first match is the one the engine itself would use - and it is also why the save
// table contains inherited fields like m_iHealth / m_vecOrigin, exactly like GMod's.
//
// Reading uses the field's declared type and offset (the same pair the engine's own
// Save/Restore path uses) and only the types we can name; writing goes through
// ParseKeyvalue(), i.e. the field's own parse hook, so no offset is ever computed
// by hand here.  Anything we cannot type-check is left out rather than guessed at:
// a plugin gets a missing key, never a wrong value or a bad write.
//
// Deliberate, reported limits (see AGENTS.md section 15):
//   * ParseKeyvalue is defined in game/server/saverestore_gamedll.cpp, so on the
//     client SetSaveValue returns false instead of writing what it cannot validate.
//   * FIELD_CUSTOM (pSaveRestoreOps), FIELD_COLOR32 and arrays (fieldSize > 1) are
//     not pushed, and neither is anything reached through a pointer field
//     (FTYPEDESC_PTR).  Everything scalar, Vector, engine-string and EHANDLE is -
//     with the SAME type list as CBaseEntity_GetInternalVariable above, so the two
//     can never disagree about what a field means.
//   * A realm only sees the data descriptions its own classes declare, so an entity
//     without one yields an empty table / nil - same answer as "no such field".
//-----------------------------------------------------------------------------

#include "datamap.h"			// datamap_t / typedescription_t / FIELD_* / TD_OFFSET_NORMAL
#include "mathlib/lvector.h"	// lua_pushvector / luaL_checkvector / luaL_checkangle
// HL2SB (sbrust): the six camera-state / vehicle-table-name accessors that the
// Vehicle metatable also carries -- mirrored onto the entity metatable (the
// registration at the Entitymeta table below) so chairs (prisoner pods, which
// stay plain entities in this fork) answer them.
#include "lvehicle_shared.h"

// Push one data-description field as its Lua value.  Returns false for the field
// kinds we do not expose (embedded classes, function pointers, arrays), so every
// caller skips them in one place and never guesses a layout.
//
// The type list mirrors CBaseEntity_GetInternalVariable above on purpose - same
// engine, same answer for the same field.
static bool HL2SB_PushDataDescField (lua_State *L, CBaseEntity *pEntity, const typedescription_t *pField) {
  if ( pField->fieldName == NULL || pField->fieldSize != 1 )
    return false;

  if ( pField->flags & FTYPEDESC_PTR )
    return false;

  const char *pMember = (const char *)pEntity + pField->fieldOffset[ TD_OFFSET_NORMAL ];

  switch ( pField->fieldType ) {
  case FIELD_BOOLEAN:
    lua_pushboolean( L, *reinterpret_cast< const bool * >( pMember ) != 0 );
    break;
  case FIELD_CHARACTER:
    lua_pushinteger( L, *reinterpret_cast< const char * >( pMember ) );
    break;
  case FIELD_SHORT:
    lua_pushinteger( L, *reinterpret_cast< const short * >( pMember ) );
    break;
  case FIELD_INTEGER:
  case FIELD_TICK:
  case FIELD_MODELINDEX:
  case FIELD_MATERIALINDEX:
    lua_pushinteger( L, *reinterpret_cast< const int * >( pMember ) );
    break;
  case FIELD_INTEGER64:
    lua_pushinteger( L, (lua_Integer)*reinterpret_cast< const int64 * >( pMember ) );
    break;
  case FIELD_FLOAT:
  case FIELD_TIME:
    lua_pushnumber( L, *reinterpret_cast< const float * >( pMember ) );
    break;
  case FIELD_VECTOR:
  case FIELD_POSITION_VECTOR:
    lua_pushvector( L, *reinterpret_cast< const Vector * >( pMember ) );
    break;
  case FIELD_STRING:
  case FIELD_MODELNAME:
  case FIELD_SOUNDNAME:
    lua_pushstring( L, STRING( *reinterpret_cast< const string_t * >( pMember ) ) );
    break;
  case FIELD_EHANDLE:
    CBaseEntity::PushLuaInstanceSafe( L, reinterpret_cast< const CHandle< CBaseEntity > * >( pMember )->Get() );
    break;
  default:
    return false;
  }

  return true;
}

// The first (most derived) data description that declares pszName, or NULL.
// Used by GetSaveTable's dedup check indirectly (it walks the same chain); kept
// because SetSaveValue validates a name before it lets ParseKeyvalue near it.
static const typedescription_t *HL2SB_FindDataDescField (CBaseEntity *pEntity, const char *pszName) {
  if ( pEntity == NULL || pszName == NULL )
    return NULL;

  for ( datamap_t *pMap = pEntity->GetDataDescMap(); pMap != NULL; pMap = pMap->baseMap ) {
    for ( int i = 0; i < pMap->dataNumFields; ++i ) {
      const typedescription_t *pField = &pMap->dataDesc[ i ];
      // Same dual-name rule as the reader: the interactive doors addon writes
      // "opendir", "distance" and "speed" -- keyvalue names -- through
      // Entity:SetSaveValue, alongside member names like "m_eDoorState".
      if ( pField->externalName != NULL && !Q_stricmp( pField->externalName, pszName ) )
        return pField;
      if ( pField->fieldName != NULL && !Q_stricmp( pField->fieldName, pszName ) )
        return pField;
    }
  }

  return NULL;
}

// Render a Lua value the way the engine's keyvalue parser wants to read it.
// Returns false for anything we refuse to coerce (nil, entities, functions...).
static bool HL2SB_ValueToSaveString (lua_State *L, int nArg, char *pOut, int nOut) {
  switch ( lua_type( L, nArg ) ) {
  case LUA_TSTRING:
    Q_strncpy( pOut, lua_tostring( L, nArg ), nOut );
    return true;

  case LUA_TBOOLEAN:
    Q_strncpy( pOut, lua_toboolean( L, nArg ) ? "1" : "0", nOut );
    return true;

  case LUA_TNUMBER: {
    const lua_Number v = lua_tonumber( L, nArg );
    if ( v == (lua_Number)(int)v )
      Q_snprintf( pOut, nOut, "%d", (int)v );
    else
      Q_snprintf( pOut, nOut, "%.6f", v );
    return true;
  }

  case LUA_TUSERDATA: {
    // GMod accepts a real Vector/Angle object here.
    if ( luaL_testudata( L, nArg, "Vector" ) != NULL ) {
      const Vector &v = luaL_checkvector( L, nArg );
      Q_snprintf( pOut, nOut, "%.6f %.6f %.6f", v.x, v.y, v.z );
      return true;
    }
    if ( luaL_testudata( L, nArg, "Angle" ) != NULL ) {
      const QAngle &a = luaL_checkangle( L, nArg );
      Q_snprintf( pOut, nOut, "%.6f %.6f %.6f", a.x, a.y, a.z );
      return true;
    }
    return false;
  }

  case LUA_TTABLE: {
    // { x=, y=, z= } or { [1], [2], [3] }, which is how GMod's vectors look.
    float vOut[ 3 ] = { 0.0f, 0.0f, 0.0f };

    for ( int i = 0; i < 3; ++i ) {
      lua_rawgeti( L, nArg, i + 1 );
      if ( lua_isnumber( L, -1 ) ) {
        vOut[ i ] = (float)lua_tonumber( L, -1 );
        lua_pop( L, 1 );
        continue;
      }
      lua_pop( L, 1 );

      lua_getfield( L, nArg, (i == 0) ? "x" : (i == 1) ? "y" : "z" );
      if ( lua_isnumber( L, -1 ) ) {
        vOut[ i ] = (float)lua_tonumber( L, -1 );
        lua_pop( L, 1 );
        continue;
      }
      lua_pop( L, 1 );
      return false;
    }

    Q_snprintf( pOut, nOut, "%.6f %.6f %.6f", vOut[ 0 ], vOut[ 1 ], vOut[ 2 ] );
    return true;
  }

  default:
    return false;
  }
}

#if defined( CLIENT_DLL )
//-----------------------------------------------------------------------------
// HL2SB: the client half of the save-table trio.
//
// The client's classes declare almost no data descriptions (a player came back
// with THREE keys), so GetSaveTable / GetInternalVariable would answer nil for
// exactly the fields addons read on the client - health, origin, angles, flags -
// even though GMod hands those back on both realms.  Answer them from the
// client-side accessors that already carry the networked value, and only when
// the datamap has no such field: a real declared field (m_fFlags is one) and the
// whole server path keep priority untouched.
//-----------------------------------------------------------------------------
static const char *const s_pHL2SB_ClientFields[] = {
  "m_iHealth", "m_iMaxHealth", "m_vecOrigin", "m_angRotation", "m_vecVelocity", "m_fFlags",
#ifndef NO_ENTITY_PREDICTION
  "m_hNetworkMoveParent",
#endif
};

#ifndef NO_ENTITY_PREDICTION
// The network handle remains available when the local move hierarchy is unlinked.
typedescription_t *FindFieldByName( const char *fieldname, datamap_t *dmap );
#endif

static bool HL2SB_PushClientFieldFallback (lua_State *L, CBaseEntity *pEntity, const char *pszName) {
  if ( pEntity == NULL || pszName == NULL )
    return false;

  if ( !Q_strcmp( pszName, "m_iHealth" ) ) {
    lua_pushinteger( L, pEntity->GetHealth() );
    return true;
  }
  if ( !Q_strcmp( pszName, "m_iMaxHealth" ) ) {
    lua_pushinteger( L, pEntity->GetMaxHealth() );
    return true;
  }
  if ( !Q_strcmp( pszName, "m_vecOrigin" ) ) {
    lua_pushvector( L, pEntity->GetAbsOrigin() );
    return true;
  }
  if ( !Q_strcmp( pszName, "m_angRotation" ) ) {
    lua_pushangle( L, pEntity->GetAbsAngles() );
    return true;
  }
  if ( !Q_strcmp( pszName, "m_vecVelocity" ) ) {
    lua_pushvector( L, pEntity->GetAbsVelocity() );
    return true;
  }
  if ( !Q_strcmp( pszName, "m_fFlags" ) ) {
    lua_pushinteger( L, pEntity->GetFlags() );
    return true;
  }
#ifndef NO_ENTITY_PREDICTION
  if ( !Q_stricmp( pszName, "m_hNetworkMoveParent" ) ) {
    datamap_t *pPrediction = pEntity->GetPredDescMap();
    const typedescription_t *pField = pPrediction ? FindFieldByName( pszName, pPrediction ) : NULL;
    return pField && pField->fieldType == FIELD_EHANDLE && pField->fieldSize == 1 &&
           HL2SB_PushDataDescField( L, pEntity, pField );
  }
#endif

  return false;
}
#endif // CLIENT_DLL

#if defined( GAME_DLL )
static int CBaseEntity_GetKeyValues (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  lua_newtable( L );

  for ( datamap_t *pMap = pEntity->GetDataDescMap(); pMap != NULL; pMap = pMap->baseMap ) {
    for ( int i = 0; i < pMap->dataNumFields; ++i ) {
      const char *pName = pMap->dataDesc[i].externalName;
      variant_t value;
      if ( pName == NULL || !pEntity->ReadKeyField( pName, &value ) )
        continue;

      switch ( value.FieldType() ) {
      case FIELD_VOID:
        continue;
      case FIELD_FLOAT:
        lua_pushnumber( L, value.Float() );
        break;
      case FIELD_STRING:
      case FIELD_SOUNDNAME:
        lua_pushstring( L, value.String() );
        break;
      case FIELD_INTEGER:
      case FIELD_SHORT:
      case FIELD_CHARACTER:
        lua_pushnumber( L, value.Int() );
        break;
      case FIELD_BOOLEAN:
        lua_pushnumber( L, value.Bool() ? 1 : 0 );
        break;
      case FIELD_COLOR32: {
        color32 color = value.Color32();
        char text[32];
        Q_snprintf( text, sizeof( text ), "%d %d %d %d", color.r, color.g, color.b, color.a );
        lua_pushstring( L, text );
        break;
      }
      case FIELD_EHANDLE:
        CBaseEntity::PushLuaInstanceSafe( L, value.Entity().Get() );
        break;
      case FIELD_VECTOR:
      case FIELD_POSITION_VECTOR: {
        Vector vector;
        value.Vector3D( vector );
        lua_pushvector( L, vector );
        break;
      }
      default:
        lua_pushstring( L, "<UNHANDLED>" );
        break;
      }
      lua_setfield( L, -2, pName );
    }
  }
  return 1;
}
#endif

static int CBaseEntity_GetSaveTable (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );

  lua_newtable( L );

  if ( pEntity == NULL )
    return 1;

  for ( datamap_t *pMap = pEntity->GetDataDescMap(); pMap != NULL; pMap = pMap->baseMap ) {
    if ( pMap->dataDesc == NULL || pMap->dataNumFields <= 0 )
      continue;

    for ( int i = 0; i < pMap->dataNumFields; ++i ) {
      const typedescription_t *pField = &pMap->dataDesc[ i ];

      if ( pField->fieldName == NULL )
        continue;

      // Most derived wins: only fill a key nothing closer already set.
      // Stack discipline: lua_pushstring gives [t,key]; lua_rawget REPLACES the
      // key with the value it read, so afterwards it is [t,val] and exactly ONE
      // item may be popped.  Popping two drops the table itself, and the next
      // lua_rawset(-3) then writes through a non-table index - that is what
      // crashed the client as soon as a name repeated in the base chain.
      lua_pushstring( L, pField->fieldName );				// [ t, key ]
      lua_rawget( L, -2 );
      bool bAlreadySet = !lua_isnil( L, -1 );	// [ t, val ]
      lua_pop( L, 1 );											// [ t ]

      if ( bAlreadySet )
        continue;

      if ( !HL2SB_PushDataDescField( L, pEntity, pField ) )
        continue;												// [ t ] still

      lua_pushstring( L, pField->fieldName );					// [ t, val, key ]
      lua_insert( L, -2 );										// [ t, key, val ]
      lua_rawset( L, -3 );										// [ t ]
    }
  }

#if defined( CLIENT_DLL )
  // Then the client-only stand-ins, for names the datamap did not declare.
  // Stack notes: after lua_rawget the key has been REPLACED by what it read, so
  // the stack is [t, val] and only one item may be popped; the fallback pushes
  // its value straight on top of the key we re-push, giving [t, key, val].
  for ( int i = 0; i < ARRAYSIZE( s_pHL2SB_ClientFields ); ++i ) {
    lua_pushstring( L, s_pHL2SB_ClientFields[ i ] );				// [ t, key ]
    lua_rawget( L, -2 );
    bool bPresent = !lua_isnil( L, -1 );			// [ t, val ]
    lua_pop( L, 1 );												// [ t ]

    if ( bPresent )
      continue;

    if ( !HL2SB_PushClientFieldFallback( L, pEntity, s_pHL2SB_ClientFields[ i ] ) )
      continue;													// nothing to answer: leave the key out

    lua_pushstring( L, s_pHL2SB_ClientFields[ i ] );				// [ t, val, key ]
    lua_insert( L, -2 );											// [ t, key, val ]
    lua_rawset( L, -3 );											// [ t ]
  }
#endif

  return 1;
}

#if defined( GAME_DLL )
static bool HL2SB_SetSaveEntityHandle( lua_State *L, CBaseEntity *pEntity,
                                     const typedescription_t *pField, int nValueArg ) {
  const char *name = pField->fieldName;
  const bool isFilter = !Q_stricmp( name, "m_hFilter" ) ||
                        !Q_stricmp( name, "m_hDamageFilter" ) ||
                        !Q_stricmp( name, "m_hEnemyFilter" );
  const bool isSpeechFilter = !Q_stricmp( name, "m_hSpeechFilter" );
  const bool isZoomOwner = !Q_stricmp( name, "m_hZoomOwner" );
  if ( !isFilter && !isSpeechFilter && !isZoomOwner &&
       Q_stricmp( name, "m_hInflictor" ) && Q_stricmp( name, "m_hKiller" ) &&
       Q_stricmp( name, "m_hHackTarget" ) && Q_stricmp( name, "m_hPhysicsEnt" ) &&
       Q_stricmp( name, "m_hGoalEnt" ) && Q_stricmp( name, "m_hStoredPathTarget" ) )
    return false;

  char *member = (char *)pEntity + pField->fieldOffset[ TD_OFFSET_NORMAL ];
  if ( pField->fieldSize > 1 ) {
    // Only filter_multi declares an array among the supported fields.
    if ( Q_stricmp( name, "m_hFilter" ) || !lua_istable( L, nValueArg ) )
      return false;

    EHANDLE *filters = reinterpret_cast<EHANDLE *>( member );
    bool changed = false;
    for ( int i = 0; i < pField->fieldSize; ++i ) {
      lua_rawgeti( L, nValueArg, i + 1 );
      if ( HL2SB_IsEntityUserdata( L, -1 ) ) {
        CBaseEntity *filter = lua_toentity( L, -1 );
        if ( !filter || dynamic_cast<CBaseFilter *>( filter ) ) {
          filters[i] = filter;
          changed = true;
        }
      }
      lua_pop( L, 1 );
    }
    return changed;
  }

  if ( !lua_isnil( L, nValueArg ) && !HL2SB_IsEntityUserdata( L, nValueArg ) )
    return false;

  CBaseEntity *target = lua_toentity( L, nValueArg );
  if ( target && ( ( isFilter && !dynamic_cast<CBaseFilter *>( target ) ) ||
                   ( isSpeechFilter && !dynamic_cast<CAI_SpeechFilter *>( target ) ) ) )
    return false;

  if ( isZoomOwner ) {
    CBasePlayer *player = dynamic_cast<CBasePlayer *>( pEntity );
    if ( !player )
      return false;
    player->SetFOVOwnerFromSaveValue( target );
    return true;
  }

  // EHANDLE and the typed CHandle<T> both store a CBaseHandle at offset zero.
  *reinterpret_cast<CBaseHandle *>( member ) = target;
  return true;
}

//-----------------------------------------------------------------------------
// Write one data-description field from the Lua value at nValueArg.
//
// Deliberately NOT ParseKeyvalue(): that helper is the map/FGD keyvalue path, so
// it only accepts the EXTERNAL name of a DEFINE_KEYFIELD and refuses a plain
// DEFINE_FIELD - which is exactly what GMod's SetSaveValue happily writes (and
// why m_iHealth came back false from it).  This mirrors HL2SB_PushDataDescField
// in reverse, so the two agree on what every type means, and it writes the
// member directly - the same "you know what you are doing" contract GMod has
// (no SetHealth() clamping or OnHealthChanged side effects; that is the point of
// a save-value write).
//-----------------------------------------------------------------------------
static bool HL2SB_SetDataDescField (lua_State *L, CBaseEntity *pEntity, typedescription_t *pField, int nValueArg) {
  if ( pField->fieldName == NULL || pField->fieldSize < 1 )
    return false;

  if ( pField->flags & FTYPEDESC_PTR )
    return false;

  if ( pField->fieldType == FIELD_EHANDLE )
    return HL2SB_SetSaveEntityHandle( L, pEntity, pField, nValueArg );

  if ( pField->fieldSize != 1 )
    return false;

  char *pMember = (char *)pEntity + pField->fieldOffset[ TD_OFFSET_NORMAL ];

  switch ( pField->fieldType ) {
  case FIELD_FLOAT:
  case FIELD_TIME:
    if ( !lua_isnumber( L, nValueArg ) )
      return false;
    *(float *)pMember = (float)lua_tonumber( L, nValueArg );
    return true;

  case FIELD_INTEGER:
  case FIELD_TICK:
  case FIELD_MODELINDEX:
  case FIELD_MATERIALINDEX:
    if ( !lua_isnumber( L, nValueArg ) )
      return false;
    *(int *)pMember = (int)lua_tointeger( L, nValueArg );
    return true;

  case FIELD_BOOLEAN:
    if ( !lua_isboolean( L, nValueArg ) && !lua_isnumber( L, nValueArg ) )
      return false;
    *(bool *)pMember = lua_toboolean( L, nValueArg ) != 0;
    return true;

  case FIELD_STRING:
  case FIELD_MODELNAME:
  case FIELD_SOUNDNAME:
    if ( lua_type( L, nValueArg ) != LUA_TSTRING )
      return false;
    *(string_t *)pMember = AllocPooledString( lua_tostring( L, nValueArg ) );
    return true;

  case FIELD_SHORT:
    if ( !lua_isnumber( L, nValueArg ) )
      return false;
    *(short *)pMember = (short)lua_tointeger( L, nValueArg );
    return true;

  case FIELD_CHARACTER:
    if ( !lua_isnumber( L, nValueArg ) )
      return false;
    *(char *)pMember = (char)lua_tointeger( L, nValueArg );
    return true;

  case FIELD_INTEGER64:
    if ( !lua_isnumber( L, nValueArg ) )
      return false;
    *(int64 *)pMember = (int64)lua_tointeger( L, nValueArg );
    return true;

  case FIELD_VECTOR:
  case FIELD_POSITION_VECTOR: {
    // GMod takes a Vector (or an x/y/z table) for these.
    if ( luaL_testudata( L, nValueArg, "Vector" ) != NULL ) {
      *(Vector *)pMember = luaL_checkvector( L, nValueArg );
      return true;
    }
    if ( lua_istable( L, nValueArg ) ) {
      Vector vNew;
      float *pFl = (float *)&vNew;
      for ( int i = 0; i < 3; ++i ) {
        lua_rawgeti( L, nValueArg, i + 1 );
        if ( !lua_isnumber( L, -1 ) ) {
          lua_pop( L, 1 );
          lua_getfield( L, nValueArg, (i == 0) ? "x" : (i == 1) ? "y" : "z" );
          if ( !lua_isnumber( L, -1 ) ) {
            lua_pop( L, 1 );
            return false;
          }
        }
        pFl[ i ] = (float)lua_tonumber( L, -1 );
        lua_pop( L, 1 );
      }
      *(Vector *)pMember = vNew;
      return true;
    }
    return false;
  }

  default:
    // Unsupported field types must not be written with a guessed layout.
    return false;
  }
}
#endif // GAME_DLL

static int CBaseEntity_SetSaveValue (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  const char *pszName = luaL_checkstring( L, 2 );

  bool bDone = false;

#if defined( GAME_DLL )
  if ( pEntity != NULL ) {
    // Resolve the name the same way the readers do (most derived declaration
    // wins), then write it by its declared type.
    typedescription_t *pField =
      const_cast< typedescription_t * >( HL2SB_FindDataDescField( pEntity, pszName ) );

    if ( pField != NULL )
      bDone = HL2SB_SetDataDescField( L, pEntity, pField, 3 );
  }
#else
  // Predicted SWEP deploys can clear their owner's attack delay on the client.
  if ( !Q_stricmp( pszName, "m_flNextAttack" ) ) {
    CBaseCombatCharacter *pCharacter = dynamic_cast<CBaseCombatCharacter *>( pEntity );
    if ( pCharacter != NULL && lua_isnumber( L, 3 ) ) {
      pCharacter->SetNextAttack( (float)lua_tonumber( L, 3 ) );
      bDone = true;
    }
  }
  else {
    HL2SB_WarnOnce( "entity-setsavevalue-client",
      "Entity:SetSaveValue does not support this field on the client, returning false\n" );
  }
#endif

  lua_pushboolean( L, bDone ? 1 : 0 );
  return 1;
}

//-----------------------------------------------------------------------------
// HL2SB GMod compat: Entity:PhysicsInitBox( mins, maxs ).
//
// The minecraft addon builds water/lava blocks with an explicit box.  The
// entity's model is always set before the call, so building the vphysics
// object from the model's own collision (which for the block models IS the
// full box) is behaviourally identical and avoids wiring a new box-collide
// creation path.
//-----------------------------------------------------------------------------
// HL2SB GMod compat (mc_swep audit): Player:SetDSP( dsp, fast = false ).
// The engine's IEngineSound::SetPlayerDSP already handles both directions --
// the client writes its local dsp_player preset directly, the server forwards
// a "dsp_player N" console command to the filtered players -- so the binding
// only routes the player and the preset through it.  The waterized block
// script resets the local player's preset this way (LocalPlayer():SetDSP(0)),
// which used to die on a nil method.
static int CBaseEntity_SetDSP (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  int nDSP = (int)luaL_checknumber(L, 2);
  bool bFastReset = luaL_optboolean(L, 3, 0);

  CBasePlayer *pPlayer = dynamic_cast<CBasePlayer *>(pEntity);
  if ( pPlayer == NULL )
    return 0;

  CRecipientFilter filter;
  filter.AddRecipient( pPlayer );
  enginesound->SetPlayerDSP( filter, nDSP, bFastReset );
  return 0;
}

#ifndef CLIENT_DLL
extern void HL2SB_SetScriptedUseCaps( CBaseScripted *entity, int caps );
extern bool OPGM_SetNextBotUseCaps( CBaseEntity *entity, int caps );
static int CBaseEntity_SetUseType (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const int type = (int)luaL_checknumber(L, 2);
  CBaseScripted *pScripted = dynamic_cast<CBaseScripted *>(pEntity);
  int caps = FCAP_CONTINUOUS_USE;
  if ( type == 1 ) caps = FCAP_ONOFF_USE;
  else if ( type == 2 ) caps = FCAP_DIRECTIONAL_USE;
  else if ( type == 3 ) caps = FCAP_IMPULSE_USE;
  if ( pScripted )
    HL2SB_SetScriptedUseCaps( pScripted, caps );
  else if ( !OPGM_SetNextBotUseCaps( pEntity, caps ) )
    LuaNPCSetUseCaps( pEntity, caps );
  return 0;
}
#endif

static int CBaseEntity_PhysicsInitBox (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  CBaseAnimating *pAnimating = pEntity->GetBaseAnimating();
  if ( pEntity->IsWorld() || pEntity->IsPlayer() || ( pAnimating && pAnimating->IsRagdoll() ) )
  {
    lua_pushboolean( L, false );
    return 1;
  }
  if ( pEntity->VPhysicsGetObject() && PhysIsInCallback() )
  {
    Warning( "Cannot destroy physics in a physics callback!\n" );
    lua_pushboolean( L, false );
    return 1;
  }

  Vector mins = luaL_checkvector( L, 2 );
  Vector maxs = luaL_checkvector( L, 3 );
  for ( int i = 0; i < 3; ++i )
  {
    if ( mins[i] > maxs[i] )
    {
      const float flMin = maxs[i];
      maxs[i] = mins[i];
      mins[i] = flMin;
    }
  }
  if ( mins == maxs )
  {
    mins.Init( -1.0f, -1.0f, -1.0f );
    maxs.Init( 1.0f, 1.0f, 1.0f );
  }

  CPhysCollide *pCollide = PhysCreateBbox( mins, maxs );
  if ( !pCollide )
  {
    lua_pushboolean( L, false );
    return 1;
  }

  solid_t solid;
  solid.params = g_PhysDefaultObjectParams;
  const Vector size = maxs - mins;
  solid.params.volume = size.x * size.y * size.z;
  Q_strncpy( solid.surfaceprop, luaL_optstring( L, 4, "default" ), sizeof( solid.surfaceprop ) );
  Vector massCenter;
  if ( !lua_isnoneornil( L, 5 ) )
  {
    massCenter = luaL_checkvector( L, 5 );
    solid.params.massCenterOverride = &massCenter;
  }

  pEntity->SetMoveType( MOVETYPE_VPHYSICS );
  pEntity->SetSolid( SOLID_BBOX );
  IPhysicsObject *pObject = PhysModelCreateCustom( pEntity, pCollide, pEntity->GetAbsOrigin(),
    pEntity->GetAbsAngles(), STRING( pEntity->GetModelName() ), false, &solid );
  if ( pObject != NULL )
  {
    // Keep the previous body if creating the replacement fails.
    pEntity->VPhysicsDestroyObject();
    pEntity->VPhysicsSetObject( pObject );
    pEntity->SetCollisionBounds( mins, maxs );
    pObject->SetMass( solid.params.volume * 0.01f );
  }

  lua_pushboolean( L, pObject != NULL );
  return 1;
}

// GMod builds a hollow triangle soup and leaves the entity's solid and move
// types to the caller. Accept either vectors or MeshVertex tables.
static bool HL2SB_InitPhysicsFromMesh( lua_State *L, CBaseEntity *entity )
{
  CBaseAnimating *animating = entity->GetBaseAnimating();
  if ( !physenv || !physcollision || !physprops || entity->IsWorld() ||
       entity->IsPlayer() || ( animating && animating->IsRagdoll() ) )
    return false;

  if ( entity->VPhysicsGetObject() && PhysIsInCallback() )
  {
    Warning( "Cannot destroy physics in a physics callback!\n" );
    return false;
  }

  factorylist_t factories;
  FactoryList_Retrieve( factories );
  if ( !factories.physicsFactory ||
       factories.physicsFactory( VPHYSICS_COLLISION_POLYSOUP_REFS_VERSION, NULL ) != physcollision )
    return false;

  luaL_checktype( L, 2, LUA_TTABLE );
  const char *surface = luaL_optstring( L, 3, "default" );
  solid_t solid;
  solid.params = g_PhysDefaultObjectParams;
  Q_strncpy( solid.surfaceprop, surface, sizeof( solid.surfaceprop ) );
  Vector massCenter;
  if ( !lua_isnoneornil( L, 4 ) )
  {
    massCenter = luaL_checkvector( L, 4 );
    if ( !massCenter.IsValid() )
      return false;
    solid.params.massCenterOverride = &massCenter;
  }

  if ( !lua_checkstack( L, 3 ) )
    return false;
  lua_pushliteral( L, "pos" );
  const int posKey = lua_gettop( L );
  CPhysPolysoup *soup = physcollision->PolysoupCreate();
  const int triangleMaterial = clamp( physprops->GetSurfaceIndex( "metal" ), 0, 127 );
  Vector triangle[3];
  Vector mins = vec3_origin;
  Vector maxs = vec3_origin;
  int vertex = 0;
  bool hasTriangle = false;
  bool finite = true;
  const size_t count = MIN( lua_rawlen( L, 2 ), static_cast<size_t>( INT_MAX ) );
  for ( size_t index = 0; index < count; ++index )
  {
    lua_rawgeti( L, 2, static_cast<int>( index + 1 ) );
    if ( lua_istable( L, -1 ) )
    {
      lua_pushvalue( L, posKey );
      lua_rawget( L, -2 );
      lua_remove( L, -2 );
    }
    const Vector *value = static_cast<const Vector *>( luaL_testudata( L, -1, "Vector" ) );
    if ( value )
    {
      triangle[vertex] = *value;
      finite = value->IsValid();
    }
    lua_pop( L, 1 );
    if ( !value || !finite )
      break;

    VectorMin( mins, triangle[vertex], mins );
    VectorMax( maxs, triangle[vertex], maxs );
    if ( ++vertex == 3 )
    {
      physcollision->PolysoupAddTriangle( soup, triangle[0], triangle[1], triangle[2], triangleMaterial );
      hasTriangle = true;
      vertex = 0;
    }
  }
  lua_pop( L, 1 );

  // Match the reference's pre-conversion validation and console diagnostic.
  if ( !hasTriangle || !finite || ( maxs - mins ).LengthSqr() < 0.1f )
  {
    Warning( "CreatePolysoupObjectFromTableOfVerts: Invalid vertices\n" );
    physcollision->PolysoupDestroy( soup );
    return false;
  }
  CPhysCollide *collide = physcollision->ConvertPolysoupToCollide( soup, false );
  physcollision->PolysoupDestroy( soup );
  if ( !collide )
    return false;

  physcollision->CollideGetAABB( &mins, &maxs, collide, vec3_origin, vec3_angle );
  IPhysicsObject *object = PhysModelCreateCustom( entity, collide, entity->GetAbsOrigin(),
    entity->GetAbsAngles(), STRING( entity->GetModelName() ), false, &solid );
  physcollision->DestroyCollide( collide );
  if ( !object )
    return false;

  entity->VPhysicsDestroyObject();
  entity->VPhysicsSetObject( object );
  entity->SetCollisionBounds( mins, maxs );
  return true;
}

static int CBaseEntity_PhysicsFromMesh( lua_State *L )
{
  lua_pushboolean( L, HL2SB_InitPhysicsFromMesh( L, luaL_checkentity( L, 1 ) ) );
  return 1;
}

static bool OPGM_CanReplaceEntityPhysics( CBaseEntity *pEntity ) {
  if ( !physenv || pEntity->IsWorld() || pEntity->IsPlayer() )
    return false;
  CBaseAnimating *pAnimating = pEntity->GetBaseAnimating();
  if ( pAnimating && pAnimating->IsRagdoll() )
    return false;
  if ( pEntity->VPhysicsGetObject() && PhysIsInCallback() ) {
    Warning( "Cannot destroy physics in a physics callback!\n" );
    return false;
  }
  return true;
}

static int OPGM_PhysicsInitStatic( lua_State *L ) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  const double solidType = luaL_checknumber( L, 2 );
  if ( !OPGM_CanReplaceEntityPhysics( pEntity ) || !IsFinite( (float)solidType ) ) {
    lua_pushboolean( L, false );
    return 1;
  }
  const SolidType_t nSolid = (SolidType_t)(int)clamp( solidType, (double)SOLID_NONE, (double)SOLID_VPHYSICS );
  pEntity->VPhysicsDestroyObject();
  pEntity->SetSolid( nSolid );
  IPhysicsObject *pObject = pEntity->VPhysicsInitStatic();
  lua_pushboolean( L, pObject != NULL || nSolid == SOLID_NONE );
  return 1;
}

static CPhysConvex *OPGM_ConvexFromLuaPoints( lua_State *L, int iTable ) {
  if ( !lua_istable( L, iTable ) )
    return NULL;
  const size_t count = lua_rawlen( L, iTable );
  if ( count < 4 || count > INT_MAX / sizeof( Vector ) )
    return NULL;
  CUtlVector<Vector> points;
  CUtlVector<Vector *> addresses;
  points.SetCount( (int)count );
  addresses.SetCount( (int)count );
  for ( int i = 0; i < (int)count; ++i ) {
    lua_rawgeti( L, iTable, i + 1 );
    const Vector *pPoint = static_cast<const Vector *>( luaL_testudata( L, -1, "Vector" ) );
    const bool bValid = pPoint && pPoint->IsValid();
    if ( bValid )
      points[i] = *pPoint;
    lua_pop( L, 1 );
    if ( !bValid )
      return NULL;
    addresses[i] = &points[i];
  }
  return physcollision->ConvexFromVerts( addresses.Base(), addresses.Count() );
}

static bool OPGM_InitEntityConvexes( lua_State *L, CBaseEntity *pEntity, bool bMulti ) {
  luaL_checktype( L, 2, LUA_TTABLE );
  const char *pszSurface = luaL_optstring( L, 3, "default" );
  Vector massCenter;
  const bool bMassCenter = !lua_isnoneornil( L, 4 );
  if ( bMassCenter ) {
    massCenter = luaL_checkvector( L, 4 );
    if ( !massCenter.IsValid() )
      return false;
  }
  if ( !physcollision || !physprops || !OPGM_CanReplaceEntityPhysics( pEntity ) ||
       !lua_checkstack( L, 2 ) )
    return false;

  factorylist_t factories;
  FactoryList_Retrieve( factories );
  if ( !factories.physicsFactory ||
       factories.physicsFactory( VPHYSICS_COLLISION_POLYSOUP_REFS_VERSION, NULL ) != physcollision )
    return false;

  const size_t count = bMulti ? lua_rawlen( L, 2 ) : 1;
  if ( !count || count > INT_MAX / sizeof( CPhysConvex * ) )
    return false;
  CUtlVector<CPhysConvex *> convexes;
  for ( int i = 0; i < (int)count; ++i ) {
    if ( bMulti )
      lua_rawgeti( L, 2, i + 1 );
    CPhysConvex *pConvex = OPGM_ConvexFromLuaPoints( L, bMulti ? lua_gettop( L ) : 2 );
    if ( bMulti )
      lua_pop( L, 1 );
    if ( !pConvex ) {
      FOR_EACH_VEC( convexes, j )
        physcollision->ConvexFree( convexes[j] );
      return false;
    }
    convexes.AddToTail( pConvex );
  }

  CPhysCollide *pCollide = physcollision->ConvertConvexToCollide( convexes.Base(), convexes.Count() );
  if ( !pCollide )
    return false;
  solid_t solid;
  solid.params = g_PhysDefaultObjectParams;
  Q_strncpy( solid.surfaceprop, pszSurface, sizeof( solid.surfaceprop ) );
  if ( bMassCenter )
    solid.params.massCenterOverride = &massCenter;

  Vector mins, maxs;
  physcollision->CollideGetAABB( &mins, &maxs, pCollide, vec3_origin, vec3_angle );
  IPhysicsObject *pObject = PhysModelCreateCustom( pEntity, pCollide, pEntity->GetAbsOrigin(),
    pEntity->GetAbsAngles(), STRING( pEntity->GetModelName() ), false, &solid );
  physcollision->DestroyCollide( pCollide );
  if ( !pObject )
    return false;

  pEntity->VPhysicsDestroyObject();
  pEntity->VPhysicsSetObject( pObject );
  pEntity->SetCollisionBounds( mins, maxs );
  return true;
}

#ifndef CLIENT_DLL
extern bool OPGM_PhysgunIsHoldingEntity( CBaseCombatWeapon *pWeapon, CBaseEntity *pEntity );
#endif

static int OPGM_EntityForcePlayerDrop( lua_State *L ) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
#ifndef CLIENT_DLL
  if ( !pEntity->IsWorld() ) {
    EHANDLE target = pEntity;
    // Each player's native drop routine filters against the actual held entity.
    for ( int i = 1; i <= gpGlobals->maxClients && target.Get(); ++i ) {
      CBasePlayer *pPlayer = UTIL_PlayerByIndex( i );
      if ( pPlayer &&
           ( PlayerPickupControllerIsHoldingEntity( pPlayer->GetUseEntity(), target.Get() ) ||
             PhysCannonGetHeldEntity( pPlayer->GetActiveWeapon() ) == target.Get() ||
             OPGM_PhysgunIsHoldingEntity( pPlayer->GetActiveWeapon(), target.Get() ) ) )
        pPlayer->ForceDropOfCarriedPhysObjects( target.Get() );
    }
  }
#else
  (void)pEntity; // Holds on network entities are released authoritatively.
#endif
  return 0;
}

static void OPGM_SpawnEntityGibs( int nModel, int nSkin, const Vector &origin,
  const QAngle &angles, const Vector &force, CBaseEntity *pOwner, const Color *pColor ) {
  if ( nModel == 0 || nModel == -1 || !modelinfo->GetModel( nModel ) ||
       !origin.IsValid() || !angles.IsValid() || !force.IsValid() )
    return;
  CUtlVector<breakmodel_t> list;
  BuildGibList( list, nModel, 0.0f, COLLISION_GROUP_DEBRIS );
  if ( !list.Count() )
    return;

  breakablepropparams_t params( origin, angles, force, vec3_origin );
  params.nDefaultSkin = nSkin;
  params.defCollisionGroup = COLLISION_GROUP_DEBRIS;
  CUtlVector<EHANDLE> gibs;
  CreateGibsFromList( list, nModel, NULL, params, pOwner, list.Count(), false, true,
    pColor ? &gibs : NULL );
  if ( pColor ) {
    FOR_EACH_VEC( gibs, i ) {
      if ( CBaseEntity *pGib = gibs[i].Get() )
        pGib->SetRenderColor( pColor->r(), pColor->g(), pColor->b(), pColor->a() );
    }
  }
}

#ifdef CLIENT_DLL
void OPGM_ReceiveEntityGibs( bf_read &message ) {
  char szModel[MAX_PATH];
  if ( !message.ReadString( szModel, sizeof( szModel ) ) )
    return;
  const int nModel = modelinfo->GetModelIndex( szModel );
  const int nSkin = message.ReadShort();
  Vector origin, force;
  QAngle angles;
  for ( int i = 0; i < 3; ++i )
    origin[i] = message.ReadFloat();
  for ( int i = 0; i < 3; ++i )
    angles[i] = message.ReadFloat();
  for ( int i = 0; i < 3; ++i )
    force[i] = message.ReadFloat();
  const int r = message.ReadByte();
  const int g = message.ReadByte();
  const int b = message.ReadByte();
  const int a = message.ReadByte();
  if ( message.IsOverflowed() )
    return;
  const Color color( r, g, b, a );
  OPGM_SpawnEntityGibs( nModel, nSkin, origin, angles, force, NULL, &color );
}
#endif

static int OPGM_EntityGibBreakClient( lua_State *L ) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  const Vector &force = luaL_checkvector( L, 2 );
  if ( pEntity->IsWorld() || !force.IsValid() )
    return 0;
  const color32 rgba = pEntity->GetRenderColor();
  const Color color = luaL_optcolor( L, 3, Color( rgba.r, rgba.g, rgba.b, rgba.a ) );
  CBaseAnimating *pAnimating = pEntity->GetBaseAnimating();
  const int nSkin = pAnimating ? (int)pAnimating->m_nSkin : 0;
  const Vector &origin = pEntity->GetAbsOrigin();
  const QAngle &angles = pEntity->GetAbsAngles();
#ifdef CLIENT_DLL
  OPGM_SpawnEntityGibs( pEntity->GetModelIndex(), nSkin, origin, angles, force, pEntity, &color );
#else
  const string_t model = pEntity->GetModelName();
  // Two skin bytes, nine 32-bit floats and four color bytes follow the model string.
  const int nFixedBytes = 2 + 9 * 4 + 4;
  if ( model == NULL_STRING || Q_strlen( STRING( model ) ) + 1 + nFixedBytes > MAX_USER_MSG_DATA )
    return 0;
  CRecipientFilter filter;
  filter.AddAllPlayers();
  UserMessageBegin( filter, "OPGMEntityGibs" );
  WRITE_STRING( STRING( model ) );
  WRITE_SHORT( nSkin );
  for ( int i = 0; i < 3; ++i )
    WRITE_FLOAT( origin[i] );
  for ( int i = 0; i < 3; ++i )
    WRITE_FLOAT( angles[i] );
  for ( int i = 0; i < 3; ++i )
    WRITE_FLOAT( force[i] );
  WRITE_BYTE( color.r() );
  WRITE_BYTE( color.g() );
  WRITE_BYTE( color.b() );
  WRITE_BYTE( color.a() );
  MessageEnd();
#endif
  return 0;
}

static int OPGM_EntityGibBreakServer( lua_State *L ) {
#ifndef CLIENT_DLL
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  const Vector &force = luaL_checkvector( L, 2 );
  if ( !pEntity->IsWorld() && !PhysIsInCallback() ) {
    CBaseAnimating *pAnimating = pEntity->GetBaseAnimating();
    OPGM_SpawnEntityGibs( pEntity->GetModelIndex(), pAnimating ? (int)pAnimating->m_nSkin : 0,
      pEntity->GetAbsOrigin(), pEntity->GetAbsAngles(), force, pEntity, NULL );
  }
#else
  (void)L; // Synchronized gib creation is server-side.
#endif
  return 0;
}

#ifndef CLIENT_DLL
extern int PropBreakablePrecacheAll( string_t modelName );

static int OPGM_EntityPrecacheGibs( lua_State *L ) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  const string_t model = pEntity->GetModelName();
  lua_pushinteger( L, model != NULL_STRING ? PropBreakablePrecacheAll( model ) : 0 );
  return 1;
}
#endif

static int OPGM_PhysicsInitConvex( lua_State *L ) {
  lua_pushboolean( L, OPGM_InitEntityConvexes( L, luaL_checkentity( L, 1 ), false ) );
  return 1;
}

static int OPGM_PhysicsInitMultiConvex( lua_State *L ) {
  lua_pushboolean( L, OPGM_InitEntityConvexes( L, luaL_checkentity( L, 1 ), true ) );
  return 1;
}

//-----------------------------------------------------------------------------
// HL2SB GMod compat: Entity:IsPointInside( point ).
//
// Point-in-OBB test in the entity's own frame.  The minecraft waterizer walks
// props/swimmers through its water entities with this.
//-----------------------------------------------------------------------------
static int CBaseEntity_IsPointInside (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  Vector point = luaL_checkvector(L, 2);

  Vector local;
  matrix3x4_t world;
  AngleMatrix( pEntity->GetAbsAngles(), pEntity->GetAbsOrigin(), world );
  VectorITransform( point, world, local );

  const Vector &mins = pEntity->CollisionProp()->OBBMins();
  const Vector &maxs = pEntity->CollisionProp()->OBBMaxs();

  bool bInside = local.x >= mins.x && local.y >= mins.y && local.z >= mins.z
              && local.x <= maxs.x && local.y <= maxs.y && local.z <= maxs.z;
  lua_pushboolean( L, bInside );
  return 1;
}

// HL2SB (2026-09-21): Entity:StopParticles() -- GMod realm: shared.  Both
// realms run the stock StopParticleEffects() helper (game/shared/
// particle_parse.cpp): it fills CEffectData with the entity and dispatches the
// "ParticleEffectStop" TE, whose client callback calls
// ParticleProp()->StopEmission() -- so server callers clean up every client,
// client callers clean up locally.
static int CBaseEntity_StopParticles (lua_State *L) {
  StopParticleEffects( luaL_checkentity(L, 1) );
  return 0;
}

// HL2SB GMod compat: Entity:GetAttachment( id ) (wiki: Entity:GetAttachment).
// The CS_MuzzleFlash effect resolves the muzzle with
// ent:GetAttachment( data:GetAttachment() ); with the method missing, every
// CS-style muzzle flash fell through to EffectData origin (0,0,0) and drew at
// world origin - invisible at the gun.  1-based ids (0 == none); returns the
// AngPos table { Ang, Pos, Bone } or nil when the attachment does not exist.
static int CBaseEntity_GetAttachments (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  CBaseAnimating *pAnim = pEntity ? pEntity->GetBaseAnimating() : NULL;
  CStudioHdr *pHdr = pAnim ? pAnim->GetModelPtr() : NULL;
  lua_newtable(L);
  if ( !pHdr )
    return 1;
  for ( int i = 0; i < pHdr->GetNumAttachments(); ++i ) {
    lua_createtable(L, 0, 2);
    lua_pushstring(L, pHdr->pAttachment(i).pszName());
    lua_setfield(L, -2, "name");
    lua_pushinteger(L, i + 1);
    lua_setfield(L, -2, "id");
    lua_rawseti(L, -2, i + 1);
  }
  return 1;
}

int CBaseEntity_GetAttachment (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const int nAttachment = (int)luaL_checknumber(L, 2);
  CBaseAnimating *pAnim = pEntity ? dynamic_cast<CBaseAnimating *>( pEntity ) : NULL;
  Vector vecPos;
  QAngle angPos;
  CStudioHdr *pHdr = pAnim ? pAnim->GetModelPtr() : NULL;
  if ( pHdr == NULL || nAttachment < 1 || nAttachment > pHdr->GetNumAttachments()
       || !pAnim->GetAttachment( nAttachment, vecPos, angPos ) ) {
    return 0;
  }
  lua_newtable(L);
  lua_pushvector(L, vecPos);
  lua_setfield(L, -2, "Pos");
  lua_pushangle(L, angPos);
  lua_setfield(L, -2, "Ang");
  lua_pushinteger(L, pHdr->GetAttachmentBone(nAttachment - 1));
  lua_setfield(L, -2, "Bone");
  return 1;
}

// HL2SB GMod compat: Entity:LookupAttachment( name ) -> 1-based id, 0 when the
// attachment does not exist (wiki example: `if obj > 0`).  Pairs with
// GetAttachment above - the standard GMod muzzle idiom is
// ent:LookupAttachment( "muzzle" ) then ent:GetAttachment( id ).
static int CBaseEntity_LookupAttachment (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  const char *szName = luaL_checkstring(L, 2);
  CBaseAnimating *pAnim = pEntity ? dynamic_cast<CBaseAnimating *>( pEntity ) : NULL;
  lua_pushinteger(L, pAnim ? pAnim->LookupAttachment( szName ) : 0);
  return 1;
}

//-----------------------------------------------------------------------------
// HL2SB GMod compat: the pose/flex methods are ENTITY methods on the reference
// (GM:UpdateAnimation calls ply:GetPoseParameter( "vehicle_steer" ) on the
// player, which never reaches the animating-only registrations here).  These
// entity-level forms accept the pose/flex NAME like the reference does.
//-----------------------------------------------------------------------------
static int CBaseEntity_GetNumPoseParameters (lua_State *L) {
  CBaseAnimating *pAnim = luaL_checkentity(L, 1)->GetBaseAnimating();
  CStudioHdr *pHdr = pAnim && !pAnim->IsMarkedForDeletion() ? pAnim->GetModelPtr() : NULL;
  lua_pushinteger(L, pHdr ? pHdr->GetNumPoseParameters() : 0);
  return 1;
}

static int CBaseEntity_GetPoseParameterName (lua_State *L) {
  CBaseAnimating *pAnim = luaL_checkentity(L, 1)->GetBaseAnimating();
  CStudioHdr *pHdr = pAnim && !pAnim->IsMarkedForDeletion() ? pAnim->GetModelPtr() : NULL;
  int nIndex = pHdr ? (int)luaL_checknumber(L, 2) : -1;
  lua_pushstring(L, pHdr && nIndex >= 0 && nIndex < pHdr->GetNumPoseParameters()
    ? pHdr->pPoseParameter(nIndex).pszName() : "");
  return 1;
}

static int CBaseEntity_ClearPoseParameters (lua_State *L) {
  CBaseAnimating *pAnim = luaL_checkentity(L, 1)->GetBaseAnimating();
  CStudioHdr *pHdr = pAnim && !pAnim->IsMarkedForDeletion() ? pAnim->GetModelPtr() : NULL;
  if (pHdr) {
    const int nCount = pHdr->GetNumPoseParameters();
    for (int i = 0; i < nCount; ++i)
      pAnim->SetPoseParameter(pHdr, i, 0.0f);
  }
  return 0;
}

static int CBaseEntity_GetPoseParameter (lua_State *L) {
  CBaseAnimating *pAnim = luaL_checkentity(L, 1)->GetBaseAnimating();
  int nIndex = ( lua_type(L, 2) == LUA_TSTRING )
    ? ( pAnim ? pAnim->LookupPoseParameter( lua_tostring(L, 2) ) : -1 )
    : (int)luaL_checknumber(L, 2);
  if ( pAnim == NULL || nIndex < 0 )
  {
    lua_pushnumber( L, 0 );
    return 1;
  }
  lua_pushnumber( L, pAnim->GetPoseParameter( nIndex ) );
  return 1;
}

static int CBaseEntity_SetPoseParameter (lua_State *L) {
  CBaseAnimating *pAnim = luaL_checkentity(L, 1)->GetBaseAnimating();
  int nIndex = ( lua_type(L, 2) == LUA_TSTRING )
    ? ( pAnim ? pAnim->LookupPoseParameter( lua_tostring(L, 2) ) : -1 )
    : (int)luaL_checknumber(L, 2);
  float flValue = (float)luaL_checknumber(L, 3);
  if ( pAnim == NULL || nIndex < 0 )
    return 0;
  // Keep an already built pose for this frame, as CBaseAnimating does.
  // CalcView may have read an attachment before a later Lua pose write.
  pAnim->SetPoseParameter( nIndex, flValue );
  return 0;
}

static int CBaseEntity_LookupPoseParameter (lua_State *L) {
  CBaseAnimating *pAnim = luaL_checkentity(L, 1)->GetBaseAnimating();
  if ( pAnim == NULL )
  {
    lua_pushinteger( L, -1 );
    return 1;
  }
  lua_pushinteger( L, pAnim->LookupPoseParameter( luaL_checkstring(L, 2) ) );
  return 1;
}

int OPGM_GetFlexIDByName (lua_State *L) {
  CBaseAnimating *anim = luaL_checkentity(L, 1)->GetBaseAnimating();
  CStudioHdr *hdr = anim && !anim->IsMarkedForDeletion() ? anim->GetModelPtr() : NULL;
  if (!hdr)
    return 0;

  // GMod compares the requested prefix case-sensitively. Index zero is valid.
  const char *name = luaL_checkstring(L, 2);
  const int length = Q_strlen(name);
  for (int i = 0; i < hdr->numflexcontrollers(); ++i) {
    const char *controller = anim->GetFlexControllerName((LocalFlexController_t)i);
    if (controller && Q_strncmp(controller, name, length) == 0) {
      lua_pushinteger(L, i);
      return 1;
    }
  }
  return 0;
}

static int CBaseEntity_SetFlexWeight (lua_State *L) {
  HL2SB_SetFlexWeight(luaL_checkentity(L, 1), luaL_checkint(L, 2), (float)luaL_checknumber(L, 3));
  return 0;
}

static int CBaseEntity_GetFlexWeight (lua_State *L) {
  lua_pushnumber(L, HL2SB_GetFlexWeight(luaL_checkentity(L, 1), luaL_checkint(L, 2)));
  return 1;
}

static CUtlMap<CBaseEntity *, bool> s_TransmitWithParent( DefLessFunc(CBaseEntity *) );

bool HL2SB_GetTransmitWithParent( CBaseEntity *entity )
{
  const unsigned short index = s_TransmitWithParent.Find( entity );
  return index != s_TransmitWithParent.InvalidIndex();
}

void HL2SB_SetTransmitWithParent( CBaseEntity *entity, bool enabled )
{
  if ( !entity ) return;
  const unsigned short index = s_TransmitWithParent.Find( entity );
  if ( enabled && index == s_TransmitWithParent.InvalidIndex() )
    s_TransmitWithParent.Insert( entity, true );
  else if ( !enabled && index != s_TransmitWithParent.InvalidIndex() )
    s_TransmitWithParent.RemoveAt( index );
}

static int CBaseEntity_SetTransmitWithParent (lua_State *L) {
  CBaseEntity *pEnt = luaL_checkentity(L, 1);
  if ( lua_isnone(L, 2) )
  {
    lua_pushboolean( L, HL2SB_GetTransmitWithParent( pEnt ) );
    return 1;
  }
  HL2SB_SetTransmitWithParent( pEnt, lua_toboolean(L, 2) != 0 );
#ifdef GAME_DLL
  pEnt->DispatchUpdateTransmitState();
#endif
  return 0;
}

static int CBaseEntity_GetTransmitWithParent (lua_State *L) {
  CBaseEntity *pEnt = luaL_checkentity(L, 1);
  lua_pushboolean( L, HL2SB_GetTransmitWithParent( pEnt ) );
  return 1;
}

#ifndef CLIENT_DLL

static CUtlMap<CBaseEntity *, int> s_OPGMParentPhysNums( DefLessFunc(CBaseEntity *) );

void OPGM_ClearServerParentPhysNum( CBaseEntity *entity )
{
  s_OPGMParentPhysNums.Remove( entity );
}

static int OPGM_EntitySetParentPhysNum( lua_State *L )
{
  CBaseEntity *entity = luaL_checkentity( L, 1 );
  if ( entity->IsWorld() || entity->IsMarkedForDeletion() )
    return 0;

  const double index = luaL_checknumber( L, 2 );
  if ( index > -2147483649.0 && index < 2147483648.0 )
    s_OPGMParentPhysNums.InsertOrReplace( entity, (int)index );
  return 0;
}

static int OPGM_EntityGetParentPhysNum( lua_State *L )
{
  CBaseEntity *entity = luaL_checkentity( L, 1 );
  const unsigned short index = s_OPGMParentPhysNums.Find( entity );
  lua_pushnumber( L, index == s_OPGMParentPhysNums.InvalidIndex() ? -1 : s_OPGMParentPhysNums[index] );
  return 1;
}

struct OPGM_TransmitExclusions
{
  CUtlVector<EHANDLE> entities;
};

static CUtlMap<CBaseEntity *, OPGM_TransmitExclusions *> s_OPGMTransmitExclusions( DefLessFunc(CBaseEntity *) );

void OPGM_ClearTransmitExclusions( CBaseEntity *recipient )
{
  const unsigned short index = s_OPGMTransmitExclusions.Find( recipient );
  if ( index != s_OPGMTransmitExclusions.InvalidIndex() )
  {
    delete s_OPGMTransmitExclusions[index];
    s_OPGMTransmitExclusions.RemoveAt( index );
  }
}

static void OPGM_SetTransmitExcluded( CBaseEntity *entity, CBaseEntity *recipient, bool excluded )
{
  if ( !recipient || !recipient->IsPlayer() || recipient == entity )
    return;

  unsigned short index = s_OPGMTransmitExclusions.Find( recipient );
  if ( index == s_OPGMTransmitExclusions.InvalidIndex() )
  {
    if ( !excluded )
      return;
    index = s_OPGMTransmitExclusions.Insert( recipient, new OPGM_TransmitExclusions );
  }

  CUtlVector<EHANDLE> &entities = s_OPGMTransmitExclusions[index]->entities;
  const EHANDLE handle( entity );
  for ( int i = entities.Count(); --i >= 0; )
  {
    if ( entities[i] == handle )
    {
      if ( !excluded )
      {
        entities.FastRemove( i );
        if ( entities.Count() == 0 )
          OPGM_ClearTransmitExclusions( recipient );
      }
      return;
    }
  }
  if ( excluded )
    entities.AddToTail( handle );
}

void OPGM_FilterExcludedTransmits( CCheckTransmitInfo *info, CBaseEntity *recipient )
{
  if ( s_OPGMTransmitExclusions.Count() == 0 )
    return;
  const unsigned short index = s_OPGMTransmitExclusions.Find( recipient );
  if ( index == s_OPGMTransmitExclusions.InvalidIndex() )
    return;

  CUtlVector<EHANDLE> &entities = s_OPGMTransmitExclusions[index]->entities;
  for ( int i = entities.Count(); --i >= 0; )
  {
    CBaseEntity *entity = entities[i].Get();
    edict_t *edict = entity ? entity->edict() : NULL;
    if ( !edict || edict->IsFree() )
    {
      entities.FastRemove( i );
      continue;
    }
    const int entityIndex = entity->entindex();
    info->m_pTransmitEdict->Clear( entityIndex );
    if ( info->m_pTransmitAlways )
      info->m_pTransmitAlways->Clear( entityIndex );
  }
  if ( entities.Count() == 0 )
    OPGM_ClearTransmitExclusions( recipient );
}

static int OPGM_EntitySetPreventTransmit( lua_State *L )
{
  CBaseEntity *entity = luaL_checkentity( L, 1 );
  const bool excluded = luaL_checkboolean( L, 3 );
  if ( entity->IsWorld() || entity->IsMarkedForDeletion() )
    return 0;

  if ( lua_istable( L, 2 ) )
  {
    const size_t count = lua_objlen( L, 2 );
    for ( size_t i = 1; i <= count && i <= 2147483647u; ++i )
    {
      lua_rawgeti( L, 2, (int)i );
      OPGM_SetTransmitExcluded( entity, lua_toentity( L, -1 ), excluded );
      lua_pop( L, 1 );
    }
  }
  else if ( HL2SB_IsEntityUserdata( L, 2 ) )
  {
    OPGM_SetTransmitExcluded( entity, luaL_checkplayer( L, 2 ), excluded );
  }
  else
  {
    CRecipientFilter **filter = static_cast<CRecipientFilter **>( luaL_checkudata( L, 2, "CRecipientFilter" ) );
    if ( filter && *filter )
      for ( int i = 0; i < (*filter)->GetRecipientCount(); ++i )
        OPGM_SetTransmitExcluded( entity, UTIL_PlayerByIndex( (*filter)->GetRecipientIndex( i ) ), excluded );
  }
  return 0;
}

static int OPGM_EntityPassesFilter( lua_State *L )
{
  CBaseFilter *filter = dynamic_cast<CBaseFilter *>( luaL_checkentity( L, 1 ) );
  if ( !filter )
    return 0;
  CBaseEntity *caller = luaL_checkentity( L, 2 );
  CBaseEntity *target = luaL_checkentity( L, 3 );
  lua_pushboolean( L, filter->PassesFilter( caller, target ) );
  return 1;
}

static int OPGM_EntityGetMomentaryRotButtonPos( lua_State *L )
{
  CMomentaryRotButton *button = dynamic_cast<CMomentaryRotButton *>( luaL_checkentity( L, 1 ) );
  if ( !button )
    return 0;
  const QAngle angles = luaL_checkangle( L, 2 );
  if ( !angles.IsValid() )
    return 0;
  lua_pushnumber( L, button->GetPos( angles ) );
  return 1;
}

// DeleteOnRemove and DontDeleteOnRemove manage server-side owner/victim
// handles. CNotifyList::OnEntityDeleted drains the owner's entries before
// EntityRemoved, and DontDeleteOnRemove removes just the requested pair.
struct HL2SB_DeleteOnRemoveEntry_t
{
  EHANDLE m_hOwner;
  EHANDLE m_hVictim;
};

static CUtlVector<HL2SB_DeleteOnRemoveEntry_t> s_HL2SBDeleteOnRemove;

static int CBaseEntity_DeleteOnRemove (lua_State *L) {
  CBaseEntity *pEnt = luaL_checkentity(L, 1);
  CBaseEntity *pVictim = lua_toentity(L, 2);
  if ( pVictim == NULL )
    luaL_typerror(L, 2, "Entity");
  if ( pVictim == NULL )
    return 0;

  int i = s_HL2SBDeleteOnRemove.AddToTail();
  s_HL2SBDeleteOnRemove[i].m_hOwner = pEnt;
  s_HL2SBDeleteOnRemove[i].m_hVictim = pVictim;
  return 0;
}

static int OPGM_EntityDontDeleteOnRemove( lua_State *L )
{
  EHANDLE owner( luaL_checkentity( L, 1 ) );
  EHANDLE victim( luaL_checkentity( L, 2 ) );
  for ( int i = s_HL2SBDeleteOnRemove.Count(); --i >= 0; )
  {
    const HL2SB_DeleteOnRemoveEntry_t &entry = s_HL2SBDeleteOnRemove[i];
    if ( entry.m_hOwner == owner && entry.m_hVictim == victim )
      s_HL2SBDeleteOnRemove.FastRemove( i );
  }
  return 0;
}

void HL2SB_ProcessDeleteOnRemove( CBaseEntity *pGone )
{
  for ( int i = s_HL2SBDeleteOnRemove.Count(); --i >= 0; )
  {
    if ( s_HL2SBDeleteOnRemove[i].m_hOwner.Get() != pGone )
      continue;

    CBaseEntity *pVictim = s_HL2SBDeleteOnRemove[i].m_hVictim.Get();
    s_HL2SBDeleteOnRemove.FastRemove( i );
    if ( pVictim != NULL && !pVictim->IsMarkedForDeletion() )
      UTIL_Remove( pVictim );
  }
}

#endif

// HL2SB GMod compat: Entity:GetWorldTransformMatrix() - the entity's position
// and angle as a 3x4 matrix returned as a VMatrix (the fourth row is
// 0,0,0,1).  EntityToWorldTransform() refreshes the cached transform before
// handing it over, which is what the reference binding does.  Registered on
// both realms, like the reference.
static int CBaseEntity_GetWorldTransformMatrix (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  VMatrix vm;
  vm.CopyFrom3x4( pEntity->EntityToWorldTransform() );
  lua_pushvmatrix( L, vm );
  return 1;
}

// HL2SB GMod compat: Entity:GetParentWorldTransformMatrix() - the move
// parent's transform as a VMatrix.  Reference behaviour: no move parent ->
// identity matrix; parented to an attachment (or to an entity that cannot
// supply that attachment) -> that attachment's transform; otherwise the move
// parent's own world transform.  GetParentToWorldTransform() is exactly that
// three-way rule but asserts when there is no parent, so the parentless case
// is answered here instead.
static int CBaseEntity_GetParentWorldTransformMatrix (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  matrix3x4_t parentToWorld;
  if ( pEntity->GetMoveParent() )
    pEntity->GetParentToWorldTransform( parentToWorld );
  else
    SetIdentityMatrix( parentToWorld );

  VMatrix vm;
  vm.CopyFrom3x4( parentToWorld );
  lua_pushvmatrix( L, vm );
  return 1;
}


bool HL2SB_IsEntityUserdata(lua_State *L, int index) {
  if (lua_type(L,index) != LUA_TUSERDATA || lua_rawlen(L,index) != sizeof(CBaseHandle)) return false;
  static const char *const metatables[] = {
#ifdef CLIENT_DLL
    "CSEnt",
#endif
    "CBaseEntity", "CBaseAnimating", "CBaseFlex", "CBaseCombatCharacter",
    "CBasePlayer", "CHL2MP_Player", "CBaseCombatWeapon", "Vehicle", "NPC", "NextBot"
  };
  for (int i = 0; i < ARRAYSIZE(metatables); ++i)
    if (luaL_testudata(L,index,metatables[i])) return true;
  return false;
}

static CBaseEntity *HL2SB_DTEntity(lua_State *L) {
  if (!HL2SB_IsEntityUserdata(L,1)) { luaL_typerror(L,1,"Entity"); return NULL; }
  CBaseEntity *entity = lua_toentity(L,1);
  if (!entity) luaL_error(L,"Tried to use a NULL entity!");
  return entity;
}

// Slot indices use the same integer conversion for both realms.
static int HL2SB_DTInteger( double value ) {
  return value >= -2147483648.0 && value < 2147483648.0 ? (int)value : (-2147483647 - 1);
}

static int HL2SB_DTIndex( lua_State *L, int count, bool setter ) {
  const int index = HL2SB_DTInteger( luaL_checknumber(L, 2) );
  if ( index < 0 || index >= count ) return setter ? -1 : 0;
  return index;
}

extern int Vehicle_GetThirdPersonMode(lua_State *L);
extern int Vehicle_SetThirdPersonMode(lua_State *L);
extern int Vehicle_GetCameraDistance(lua_State *L);
extern int Vehicle_SetCameraDistance(lua_State *L);
extern int Vehicle_GetVehicleClass(lua_State *L);
extern int Vehicle_SetVehicleClass(lua_State *L);

static int CBaseEntity_GetDTBool(lua_State *L) {
  CBaseEntity *entity = HL2SB_DTEntity(L);
  const int index = HL2SB_DTIndex(L,32,false);
  if (index == 3 && lua_entityisvehicle(entity)) return Vehicle_GetThirdPersonMode(L);
  lua_pushboolean(L,entity->m_GMOD_bool[index]);
  return 1;
}

static int CBaseEntity_SetDTBool(lua_State *L) {
  CBaseEntity *entity = HL2SB_DTEntity(L);
  const bool value = lua_toboolean(L,3) != 0;
  const int index = HL2SB_DTIndex(L,32,true);
  if (index < 0) return 0;
  if (index == 3 && lua_entityisvehicle(entity)) { lua_settop(L,1); lua_pushboolean(L,value); return Vehicle_SetThirdPersonMode(L); }
  entity->m_GMOD_bool.Set(index,value);
  return 0;
}

static int CBaseEntity_GetDTFloat(lua_State *L) {
  CBaseEntity *entity = HL2SB_DTEntity(L);
  const int index = HL2SB_DTIndex(L,32,false);
  if (index == 3 && lua_entityisvehicle(entity)) return Vehicle_GetCameraDistance(L);
  lua_pushnumber(L,entity->m_GMOD_float[index]);
  return 1;
}

static int CBaseEntity_SetDTFloat(lua_State *L) {
  CBaseEntity *entity = HL2SB_DTEntity(L);
  const float value = (float)luaL_checknumber(L,3);
  const int index = HL2SB_DTIndex(L,32,true);
  if (index < 0) return 0;
  if (index == 3 && lua_entityisvehicle(entity)) { lua_remove(L,2); return Vehicle_SetCameraDistance(L); }
  entity->m_GMOD_float.Set(index,value);
  return 0;
}

static int CBaseEntity_GetDTInt(lua_State *L) {
  CBaseEntity *entity = HL2SB_DTEntity(L);
  const int index = HL2SB_DTIndex(L,32,false);
  lua_pushinteger(L,entity->m_GMOD_int[index]);
  return 1;
}

static int CBaseEntity_SetDTInt(lua_State *L) {
  CBaseEntity *entity = HL2SB_DTEntity(L);
  const int value = HL2SB_DTInteger(luaL_checknumber(L,3));
  const int index = HL2SB_DTIndex(L,32,true);
  if (index < 0) return 0;
  entity->m_GMOD_int.Set(index,value);
  return 0;
}

static int CBaseEntity_GetDTVector(lua_State *L) {
  CBaseEntity *entity = HL2SB_DTEntity(L);
  const int index = HL2SB_DTIndex(L,32,false);
  lua_pushvector(L,entity->m_GMOD_vector[index]);
  return 1;
}

static int CBaseEntity_SetDTVector(lua_State *L) {
  CBaseEntity *entity = HL2SB_DTEntity(L);
  const Vector value = luaL_checkvector(L,3);
  const int index = HL2SB_DTIndex(L,32,true);
  if (index < 0) return 0;
  entity->m_GMOD_vector.Set(index,value);
  return 0;
}

static int CBaseEntity_GetDTAngle(lua_State *L) {
  CBaseEntity *entity = HL2SB_DTEntity(L);
  const int index = HL2SB_DTIndex(L,32,false);
  lua_pushangle(L,entity->m_GMOD_angle[index]);
  return 1;
}

static int CBaseEntity_SetDTAngle(lua_State *L) {
  CBaseEntity *entity = HL2SB_DTEntity(L);
  const QAngle value = luaL_checkangle(L,3);
  const int index = HL2SB_DTIndex(L,32,true);
  if (index < 0) return 0;
  entity->m_GMOD_angle.Set(index,value);
  return 0;
}

static int CBaseEntity_GetDTEntity(lua_State *L) {
  CBaseEntity *entity = HL2SB_DTEntity(L);
  const int index = HL2SB_DTIndex(L,32,false);
  CBaseEntity *value = entity->m_GMOD_entity[index].Get();
  if (value && value->IsPlayer())
    CBaseEntity::PushLuaInstanceSafe(L,value);
  else
    lua_pushentity(L,value);
  return 1;
}

static int CBaseEntity_SetDTEntity(lua_State *L) {
  CBaseEntity *entity = HL2SB_DTEntity(L);
  CBaseEntity *value = NULL;
  if (lua_isnone(L,3)) return luaL_typerror(L,3,"Entity");
  if (!lua_isnil(L,3)) {
    if (!HL2SB_IsEntityUserdata(L,3)) return luaL_typerror(L,3,"Entity");
    value = lua_toentity(L,3);
  }
  const int index = HL2SB_DTIndex(L,32,true);
  if (index >= 0) entity->m_GMOD_entity.Set(index,EHANDLE(value));
  return 0;
}

static int CBaseEntity_GetDTString(lua_State *L) {
  CBaseEntity *entity = HL2SB_DTEntity(L);
  const int index = HL2SB_DTIndex(L,4,false);
  if (index == 3 && lua_entityisvehicle(entity)) return Vehicle_GetVehicleClass(L);
  const char *value = "";
  switch(index) {
    case 0: value = entity->m_GMOD_String0.Get(); break;
    case 1: value = entity->m_GMOD_String1.Get(); break;
    case 2: value = entity->m_GMOD_String2.Get(); break;
    case 3: value = entity->m_GMOD_String3.Get(); break;
  }
  lua_pushstring(L,value);
  return 1;
}

static int CBaseEntity_SetDTString(lua_State *L) {
  CBaseEntity *entity = HL2SB_DTEntity(L);
  const char *value = luaL_checkstring(L,3);
  const int index = HL2SB_DTIndex(L,4,true);
  if (index < 0) return 0;
  if (index == 3 && lua_entityisvehicle(entity)) { lua_remove(L,2); return Vehicle_SetVehicleClass(L); }
  char *target = NULL;
  switch(index) {
    case 0: target = entity->m_GMOD_String0.GetForModify(); break;
    case 1: target = entity->m_GMOD_String1.GetForModify(); break;
    case 2: target = entity->m_GMOD_String2.GetForModify(); break;
    case 3: target = entity->m_GMOD_String3.GetForModify(); break;
  }
  Q_memset(target,0,512);
  Q_strncpy(target,value,512);
  return 0;
}

#ifdef CLIENT_DLL
void HL2SB_ReceiveDTVar(CBaseEntity *entity, const char *type, int index, const void *value) {
  if (!L || !g_bLuaInitialized) return;
  const int top = lua_gettop(L);
  lua_getglobal(L,"DTVar_ReceiveProxyGL");
  if (lua_isfunction(L,-1)) {
    lua_pushentity(L,entity);
    lua_pushstring(L,type);
    lua_pushinteger(L,index);
    if (!Q_strcmp(type,"Bool")) lua_pushboolean(L,*(const bool *)value);
    else if (!Q_strcmp(type,"Float")) lua_pushnumber(L,*(const float *)value);
    else if (!Q_strcmp(type,"Int")) lua_pushinteger(L,*(const int *)value);
    else if (!Q_strcmp(type,"Vector")) lua_pushvector(L,*(const Vector *)value);
    else if (!Q_strcmp(type,"Angle")) lua_pushangle(L,*(const QAngle *)value);
    else if (!Q_strcmp(type,"Entity")) lua_pushentity(L,((const EHANDLE *)value)->Get());
    else lua_pushstring(L,(const char *)value);
    luasrc_pcall(L,4,0,0);
  }
  lua_settop(L,top);
}
#endif

void HL2SB_InstallScriptDataTables(lua_State *L, CBaseEntity *entity) {
  const int top = lua_gettop(L);
  lua_pushentity(L,entity);
  const int self = lua_gettop(L);
  lua_getfield(L,self,"SetupDataTables");
  const bool hasSetup = lua_isfunction(L,-1);
  lua_pop(L,1);
  if (hasSetup) {
    const char *methods[] = {"InstallDataTable", "SetupDataTables"};
    for (int i = 0; i < 2; ++i) {
      lua_getfield(L,self,methods[i]);
      if (!lua_isfunction(L,-1)) {
        luasrc_LuaWarnMsgF("Missing entity data-table method %s\n",methods[i]);
        break;
      }
      lua_pushvalue(L,self);
      if (luasrc_pcall(L,1,0,0) != 0) break;
    }
  }
  lua_settop(L,top);
}

static int CBaseEntity_NearestPoint( lua_State *L ) {
  CBaseEntity *entity = luaL_checkentity( L, 1 );
  const Vector &point = luaL_checkvector( L, 2 );
  Vector nearest;
  entity->CollisionProp()->CalcNearestPoint( point, &nearest );
  lua_pushvector( L, nearest );
  return 1;
}

#ifdef GAME_DLL
static int CBaseEntity_DropToFloor( lua_State *L ) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  const unsigned int mask = luaL_optinteger( L, 2, MASK_SOLID );
  CBaseEntity *pIgnore = luaL_optentity( L, 3, NULL );
  const float flMaxDist = (float)luaL_optnumber( L, 4, 256.0 );
  if ( pEntity->IsWorld() || !IsFinite( flMaxDist ) )
    return 0;

  pEntity->SetGroundEntity( NULL );
  const Vector start = pEntity->GetAbsOrigin();
  const Vector end = start - Vector( 0, 0, flMaxDist );
  if ( !end.IsValid() )
    return 0;

  const int nCollisionGroup = pEntity->GetCollisionGroup();
  trace_t trace;
  UTIL_TraceEntity( pEntity, start, start, mask, pIgnore, nCollisionGroup, &trace );
  if ( trace.fraction == 0.0f )
    return 0;

  UTIL_TraceEntity( pEntity, start, end, mask, pIgnore, nCollisionGroup, &trace );
  if ( trace.allsolid || trace.fraction == 1.0f || !trace.endpos.IsValid() )
    return 0;

  pEntity->SetAbsOrigin( trace.endpos );
  pEntity->SetGroundEntity( trace.m_pEnt );
  if ( IPhysicsObject *pPhysics = pEntity->VPhysicsGetObject() )
    pPhysics->SetPosition( trace.endpos, pEntity->GetAbsAngles(), true );
  return 0;
}
#endif

static int CBaseEntity_BoneMethod( lua_State *L, const char *name, bool isName ) {
  CBaseEntity *entity = luaL_checkentity( L, 1 );
  if ( !entity->GetBaseAnimating() ) {
    if ( isName ) lua_pushstring( L, "__INVALIDBONE__" );
    else lua_pushinteger( L, 0 );
    return 1;
  }
  const int args = lua_gettop( L );
  if ( !HL2SB_PushClassField( L, "CBaseAnimating", name ) )
    return luaL_error( L, "missing animation method %s", name );
  lua_insert( L, 1 );
  lua_call( L, args, 1 );
  return 1;
}

static int CBaseEntity_GetBoneCount( lua_State *L ) {
  return CBaseEntity_BoneMethod( L, "GetBoneCount", false );
}

static int CBaseEntity_GetBoneName( lua_State *L ) {
  return CBaseEntity_BoneMethod( L, "GetBoneName", true );
}

static int CBaseEntity_SetBodyGroups( lua_State *L ) {
  CBaseAnimating *anim = luaL_checkentity( L, 1 )->GetBaseAnimating();
  if ( !anim ) return 0;
  const char *groups = lua_tostring( L, 2 );
  if ( !groups ) return 0;
  const int count = MIN( Q_strlen( groups ), anim->GetNumBodyGroups() );
  for ( int i = 0; i < count; ++i ) {
    const char c = groups[i];
    int value = -1;
    if ( c >= '0' && c <= '9' ) value = c - '0';
    else if ( c >= 'a' && c <= 'z' ) value = c - 'a' + 10;
    else if ( c >= 'A' && c <= 'Z' ) value = c - 'A' + 10;
    if ( value >= 0 ) anim->SetBodygroup( i, value );
  }
  return 0;
}

static int CBaseEntity_GetPersistent( lua_State *L ) {
  CBaseEntity *entity = luaL_checkentity( L, 1 );
  lua_pushboolean( L, entity->m_GMOD_bool[31] );
  return 1;
}

static int CBaseEntity_SetPersistent( lua_State *L ) {
  CBaseEntity *entity = luaL_checkentity( L, 1 );
  entity->m_GMOD_bool.Set( 31, lua_toboolean( L, 2 ) != 0 );
  return 0;
}

#ifndef CLIENT_DLL
static int CBaseEntity_PlayScene( lua_State *L )
{
  CBaseEntity *entity = luaL_checkentity( L, 1 );
  CBaseFlex *actor = dynamic_cast<CBaseFlex *>( entity->GetBaseAnimating() );
  if ( !actor )
    return 0;

  const char *sceneName = luaL_checkstring( L, 2 );
  const float delay = lua_type( L, 3 ) == LUA_TNUMBER ? lua_tonumber( L, 3 ) : 0.0f;
  EHANDLE scene;
  const float duration = InstancedScriptedScene( actor, sceneName, &scene, delay );
  lua_pushnumber( L, duration );
  lua_pushentity( L, scene.Get() );
  return 2;
}

extern int HL2SB_EntitySetLightingOriginEntity(lua_State *L);
extern int HL2SB_EntitySetLayerLooping( lua_State *L );
#endif
extern int HL2SB_EntityGetLayerDuration( lua_State *L );
extern int HL2SB_EntitySetLayerDuration( lua_State *L );

static int OPGM_EntityGetLightingOriginEntity( lua_State *L )
{
  CBaseAnimating *entity = luaL_checkentity( L, 1 )->GetBaseAnimating();
  lua_pushentity( L, entity ? entity->GetLightingOrigin() : NULL );
  return 1;
}

static int OPGM_EntityAlignAngles( lua_State *L )
{
  lua_CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  const QAngle from = luaL_checkangle( L, 2 );
  const QAngle to = luaL_checkangle( L, 3 );
  if ( !from.IsValid() || !to.IsValid() )
    return luaL_error( L, "AlignAngles requires finite angles" );

  matrix3x4_t inverseFrom, target, current, delta, aligned;
  AngleIMatrix( from, inverseFrom );
  AngleMatrix( to, target );
  AngleMatrix( pEntity->GetAbsAngles(), current );
  ConcatTransforms( target, inverseFrom, delta );
  ConcatTransforms( delta, current, aligned );
  QAngle result;
  MatrixAngles( aligned, result );
  lua_pushangle( L, result );
  return 1;
}

static int OPGM_EntityGetRotatedAABB( lua_State *L )
{
  lua_CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  const Vector mins = luaL_checkvector( L, 2 );
  const Vector maxs = luaL_checkvector( L, 3 );
  if ( !mins.IsValid() || !maxs.IsValid() )
    return luaL_error( L, "GetRotatedAABB requires finite bounds" );

  matrix3x4_t rotation;
  AngleMatrix( pEntity->GetAbsAngles(), rotation );
  Vector rotatedMins, rotatedMaxs;
  RotateAABB( rotation, mins, maxs, rotatedMins, rotatedMaxs );
  lua_pushvector( L, rotatedMins );
  lua_pushvector( L, rotatedMaxs );
  return 2;
}

static int OPGM_EntityIsPointInBounds( lua_State *L )
{
  lua_CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  const Vector point = luaL_checkvector( L, 2 );
  lua_pushboolean( L, point.IsValid() && pEntity->CollisionProp()->IsPointInBounds( point ) );
  return 1;
}

#ifndef CLIENT_DLL
static int OPGM_EntityPointAtEntity( lua_State *L )
{
  lua_CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  lua_CBaseEntity *pTarget = luaL_checkentity( L, 2 );
  if ( !pEntity->IsMarkedForDeletion() && !pTarget->IsMarkedForDeletion() )
    UTIL_PointAtEntity( pEntity, pTarget );
  return 0;
}
#endif

static const luaL_Reg CBaseEntitymeta[] = {
  {"AlignAngles", OPGM_EntityAlignAngles},
  {"GetRotatedAABB", OPGM_EntityGetRotatedAABB},
  {"IsPointInBounds", OPGM_EntityIsPointInBounds},
#ifndef CLIENT_DLL
  {"PointAtEntity", OPGM_EntityPointAtEntity},
#endif
#ifndef CLIENT_DLL
  {"PlayScene", CBaseEntity_PlayScene},
  {"SetLightingOriginEntity", HL2SB_EntitySetLightingOriginEntity},
  {"SetLayerLooping", HL2SB_EntitySetLayerLooping},
#endif
  {"GetLayerDuration", HL2SB_EntityGetLayerDuration},
  {"SetLayerDuration", HL2SB_EntitySetLayerDuration},
  {"GetDTBool", CBaseEntity_GetDTBool},
  {"SetDTBool", CBaseEntity_SetDTBool},
  {"GetDTFloat", CBaseEntity_GetDTFloat},
  {"SetDTFloat", CBaseEntity_SetDTFloat},
  {"GetDTInt", CBaseEntity_GetDTInt},
  {"SetDTInt", CBaseEntity_SetDTInt},
  {"GetDTString", CBaseEntity_GetDTString},
  {"SetDTString", CBaseEntity_SetDTString},
  {"GetDTEntity", CBaseEntity_GetDTEntity},
  {"SetDTEntity", CBaseEntity_SetDTEntity},
  {"GetDTVector", CBaseEntity_GetDTVector},
  {"SetDTVector", CBaseEntity_SetDTVector},
  {"GetDTAngle", CBaseEntity_GetDTAngle},
  {"SetDTAngle", CBaseEntity_SetDTAngle},

  {"GetWorldTransformMatrix", CBaseEntity_GetWorldTransformMatrix},
  {"GetParentWorldTransformMatrix", CBaseEntity_GetParentWorldTransformMatrix},
  {"GetForward", CBaseEntity_GetForward},
  {"GetRight", CBaseEntity_GetRight},
  {"GetLeft", CBaseEntity_GetLeft},
  {"GetUp", CBaseEntity_GetUp},
  {"IsConstraint", CBaseEntity_IsConstraint},
  {"SendLua", CBaseEntity_SendLua},
  {"GetSaveTable", CBaseEntity_GetSaveTable},
  {"GetCycle", CBaseEntity_GetCycle},
  {"GetSequence", CBaseEntity_GetSequence},
  {"GetSequenceName", CBaseEntity_GetSequenceName},
  {"GetMaterials", HL2SB_EntityGetMaterials},
#ifdef GAME_DLL
  {"GetKeyValues", CBaseEntity_GetKeyValues},
  {"GetName", CBaseEntity_GetName},
  {"SetName", CBaseEntity_SetName},
#endif
  {"SetSaveValue", CBaseEntity_SetSaveValue},
  {"TakeDamageInfo", CBaseEntity_TakeDamageInfo},
  {"GetOwner", CBaseEntity_GetOwner},
  // HL2SB (2026-09-22): the EF_NODRAW flag, GMod's names -- halo.lua reads
  // GetNoDraw on every halo entity every frame.
  {"GetNoDraw", CBaseEntity_GetNoDraw},
  {"SetNoDraw", CBaseEntity_SetNoDraw},
#ifdef GAME_DLL
  {"AddEntityRelationship", CBaseEntity_AddEntityRelationship},
  {"GetNPCState", CBaseEntity_GetNPCState},
  {"AddRelationship", CBaseEntity_AddRelationship},
#endif
  {"GetRenderGroup", CBaseEntity_GetRenderGroup},
  {"NextThink", CBaseEntity_NextThink},
#ifdef GAME_DLL
  {"SetHullType", CBaseEntity_SetHullType},
  {"SetHullSizeNormal", CBaseEntity_SetHullSizeNormal},
  {"CapabilitiesAdd", CBaseEntity_CapabilitiesAdd},
  {"SetCondition", CBaseEntity_SetCondition},
  {"SetSchedule", CBaseEntity_SetSchedule},
  {"StopMoving", CBaseEntity_StopMoving},
#endif
  {"PhysicsInitShadow", CBaseEntity_PhysicsInitShadow},
  {"SetAngles", CBaseEntity_SetAngles},
  {"GetAngles", CBaseEntity_GetAngles},
  {"SetVelocity", CBaseEntity_SetVelocity},
  {"IsValid", CBaseEntity_IsValid},
  {"IsVehicle", CBaseEntity_IsVehicle},
  // HL2SB (sbrust): GMod hands chairs (prisoner pods) the same vehicle state
  // methods it hands driveables -- here through the shared entity metatable
  // (the functions themselves dispatch: driveable field / exported pod access /
  // default). GM:CalcVehicleView's `Vehicle.GetThirdPersonMode == nil` guard
  // relies on this for the seat camera; the Vehicle metatable keeps its copy.
  {"Get_HL2SBThirdPersonMode", Vehicle_GetThirdPersonMode},
  {"Set_HL2SBThirdPersonMode", Vehicle_SetThirdPersonMode},
  {"Get_HL2SBCameraDistance", Vehicle_GetCameraDistance},
  {"Set_HL2SBCameraDistance", Vehicle_SetCameraDistance},
  {"Get_HL2SBVehicleClass", Vehicle_GetVehicleClass},
  {"Set_HL2SBVehicleClass", Vehicle_SetVehicleClass},
  {"Activate", CBaseEntity_Activate},
#ifndef CLIENT_DLL
  {"AddCallback", CBaseEntity_AddCallback},
  {"GetCallbacks", OPGM_EntityGetCallbacks},
  {"RemoveCallback", OPGM_EntityRemoveCallback},
#endif
  {"Alive", CBaseEntity_Alive},
  {"AddDataObjectType", CBaseEntity_AddDataObjectType},
  {"AddEffects", CBaseEntity_AddEffects},
  {"AddEFlags", CBaseEntity_AddEFlags},
  {"AddFlags", CBaseEntity_AddFlag},
  {"IsFlagSet", CBaseEntity_IsFlagSet},
  {"AddSolidFlags", CBaseEntity_AddSolidFlags},
  {"ApplyAbsVelocityImpulse", CBaseEntity_ApplyAbsVelocityImpulse},
  {"ApplyLocalAngularVelocityImpulse", CBaseEntity_ApplyLocalAngularVelocityImpulse},
  {"BlocksLOS", CBaseEntity_BlocksLOS},
  {"GetBloodColor", CBaseEntity_GetBloodColor},
  {"BoundingRadius", CBaseEntity_BoundingRadius},
  {"ChangeTeam", CBaseEntity_ChangeTeam},
  {"ClearEffects", CBaseEntity_ClearEffects},
  {"ClearFlags", CBaseEntity_ClearFlags},
  {"CollisionRulesChanged", CBaseEntity_CollisionRulesChanged},
  {"SetCustomCollisionCheck", CBaseEntity_SetCustomCollisionCheck},
  {"GetCustomCollisionCheck", CBaseEntity_GetCustomCollisionCheck},
  {"ComputeAbsDirection", CBaseEntity_ComputeAbsDirection},
  {"ComputeAbsPosition", CBaseEntity_ComputeAbsPosition},
  {"ComputeWorldSpaceSurroundingBox", CBaseEntity_ComputeWorldSpaceSurroundingBox},
  {"CreateDataObject", CBaseEntity_CreateDataObject},
  {"CreatePredictedEntityByName", CBaseEntity_CreatePredictedEntityByName},
  {"CreateVPhysics", CBaseEntity_CreateVPhysics},
  {"DamageDecal", CBaseEntity_DamageDecal},
  {"DecalTrace", CBaseEntity_DecalTrace},
  {"DestroyAllDataObjects", CBaseEntity_DestroyAllDataObjects},
  {"DestroyDataObject", CBaseEntity_DestroyDataObject},
  {"DispatchTraceAttack", CBaseEntity_DispatchTraceAttack},
  {"DoImpactEffect", CBaseEntity_DoImpactEffect},
  {"DrawShadow", CBaseEntity_DrawShadow},
  {"EarPosition", CBaseEntity_EarPosition},
  {"EmitSound", CBaseEntity_EmitSound},
  {"EmitAmbientSound", CBaseEntity_EmitAmbientSound},
  {"EndGroundContact", CBaseEntity_EndGroundContact},
  {"EndTouch", CBaseEntity_EndTouch},
  {"entindex", CBaseEntity_entindex},
  // HL2SB: the reference publishes this under EntIndex (capitalized) -- every
  // original GMod script spells it that way (lua_run.lua's chunk name, the
  // properties/persistence system, undo).  Both spellings answer the same
  // binding now.
  {"EntIndex", CBaseEntity_entindex},
  {"EntityToWorldSpace", CBaseEntity_EntityToWorldSpace},
  {"EyeAngles", CBaseEntity_EyeAngles},
  {"EyePosition", CBaseEntity_EyePosition},
  // HL2SB: GMod's public spelling is EyePos (wiki: Entity:EyePos, client and
  // server), and Team Sandbox only ever published the C++ name EyePosition.  So
  // every GMod script that asks an entity for its view position died with
  //
  //     attempt to call a nil value (method 'EyePos')
  //
  // -- lua/autorun/server/hl2sb_spawn_undo.lua:88 (the prop spawner) was one.
  // Same function; both names stay.
  {"EyePos", CBaseEntity_EyePosition},
  {"FireBullets", CBaseEntity_FireBullets},
  {"CreatedByMap", CBaseEntity_CreatedByMap},
  {"MapCreationID", CBaseEntity_MapCreationID},
  {"GetCreationID", CBaseEntity_GetCreationID},
  {"GetModelBounds", CBaseEntity_GetModelBounds},
  {"GetModelRadius", CBaseEntity_GetModelRadius},
#ifndef CLIENT_DLL
  {"GetHitboxBone", CBaseEntity_GetHitboxBone},
#endif
  {"GetRenderFX", CBaseEntity_GetRenderFX},
  {"SetRenderFX", CBaseEntity_SetRenderFX},
  {"SetWeaponModel", CBaseEntity_SetWeaponModel},
  {"FirstMoveChild", CBaseEntity_FirstMoveChild},
  {"GetChildren", CBaseEntity_GetChildren},
  {"FollowEntity", CBaseEntity_FollowEntity},
  {"GenderExpandString", CBaseEntity_GenderExpandString},
  {"GetAbsAngles", CBaseEntity_GetAbsAngles},
  {"GetAbsOrigin", CBaseEntity_GetAbsOrigin},
  {"GetAbsVelocity", CBaseEntity_GetAbsVelocity},
  {"GetNetworkOrigin", CBaseEntity_GetNetworkOrigin},
  {"SetNetworkOrigin", CBaseEntity_SetNetworkOrigin},
  {"GetParentAttachment", CBaseEntity_GetParentAttachment},
  // HL2SB GMod compat: Entity:GetVelocity() is the spelling GMod scripts and
  // the wiki use (Entity:GetAbsVelocity is the rarer twin).  ent_nyan_bomb's
  // ENT:Draw opens with self:GetVelocity() -- without this the draw died on
  // its first line every frame and the flying cat rendered as nothing at all.
  {"GetVelocity", CBaseEntity_GetVelocity},
  {"GetAttachment", CBaseEntity_GetAttachment},
  {"GetAttachments", CBaseEntity_GetAttachments},
  {"GetAnimTime", CBaseEntity_GetAnimTime},
  {"GetNumPoseParameters", CBaseEntity_GetNumPoseParameters},
  {"GetPoseParameterName", CBaseEntity_GetPoseParameterName},
  {"ClearPoseParameters", CBaseEntity_ClearPoseParameters},
  {"GetPoseParameter", CBaseEntity_GetPoseParameter},
  {"SetPoseParameter", CBaseEntity_SetPoseParameter},
  {"LookupPoseParameter", CBaseEntity_LookupPoseParameter},
  {"GetFlexIDByName", OPGM_GetFlexIDByName},
  {"SetFlexWeight", CBaseEntity_SetFlexWeight},
  {"GetFlexWeight", CBaseEntity_GetFlexWeight},
  {"GetBaseAnimating", CBaseEntity_GetBaseAnimating},
  {"MuzzleFlash", CBaseEntity_MuzzleFlash},
  {"SetAnimation", CBaseEntity_SetAnimation},
  {"GetBaseEntity", CBaseEntity_GetBaseEntity},
  {"GetBaseVelocity", CBaseEntity_GetBaseVelocity},
  {"GetCheckUntouch", CBaseEntity_GetCheckUntouch},
  {"GetClassname", CBaseEntity_GetClassname},
  // HL2SB GMod compat: GMod's spellings (see the note at the definitions).
  {"GetClass", CBaseEntity_GetClass},
  {"GetBrushSurfaces", CBaseEntity_GetBrushSurfaces},
  {"GetCollisionGroup", CBaseEntity_GetCollisionGroup},
  {"GetDataObject", CBaseEntity_GetDataObject},
  {"GetDebugName", CBaseEntity_GetDebugName},
  {"GetDLLType", CBaseEntity_GetDLLType},
  {"GetEffectEntity", CBaseEntity_GetEffectEntity},
  {"GetEffects", CBaseEntity_GetEffects},
  {"GetEFlags", CBaseEntity_GetEFlags},
  {"GetElasticity", CBaseEntity_GetElasticity},
  {"GetFirstThinkTick", CBaseEntity_GetFirstThinkTick},
  {"GetFlags", CBaseEntity_GetFlags},
#ifndef CLIENT_DLL
  {"GetPhysicsAttacker", CBaseEntity_GetPhysicsAttacker},
  {"IsPlayerHolding", CBaseEntity_IsPlayerHolding},
#endif
  {"GetFollowedEntity", CBaseEntity_GetFollowedEntity},
  {"GetGravity", CBaseEntity_GetGravity},
  {"GetGroundChangeTime", CBaseEntity_GetGroundChangeTime},
  {"GetGroundEntity", CBaseEntity_GetGroundEntity},
  {"GetHealth", CBaseEntity_GetHealth},
  {"Health", CBaseEntity_Health},
  {"GetInternalVariable", CBaseEntity_GetInternalVariable},
  {"GetKeyValue", CBaseEntity_GetKeyValue},
  {"GetLastThink", CBaseEntity_GetLastThink},
  {"GetLastThinkTick", CBaseEntity_GetLastThinkTick},
  {"GetLocalAngles", CBaseEntity_GetLocalAngles},
  {"GetLocalAngularVelocity", CBaseEntity_GetLocalAngularVelocity},
  {"GetLocalOrigin", CBaseEntity_GetLocalOrigin},
  {"GetLocalPos", CBaseEntity_GetLocalOrigin},
  {"GetLocalVelocity", CBaseEntity_GetLocalVelocity},
  {"GetMaxHealth", CBaseEntity_GetMaxHealth},
#ifndef CLIENT_DLL
  {"GetWorkshopID", CBaseEntity_GetWorkshopID},
#endif
  {"GetModelIndex", CBaseEntity_GetModelIndex},
  {"GetModelName", CBaseEntity_GetModelName},
  {"GetModel", CBaseEntity_GetModel},
  {"GetModelRenderBounds", CBaseEntity_GetModelRenderBounds},
  {"GetLightingOriginEntity", OPGM_EntityGetLightingOriginEntity},
  {"GetBrushPlane", OPGM_EntityGetBrushPlane},
  {"GetBrushPlaneCount", OPGM_EntityGetBrushPlaneCount},
  {"EmitStepSound", OPGM_EntityEmitStepSound},
#ifdef CLIENT_DLL
  {"SnatchModelInstance", OPGM_SnatchModelInstance},
#endif
  {"GetMoveParent", CBaseEntity_GetMoveParent},
  {"GetMoveCollide", CBaseEntity_GetMoveCollide},
  {"GetMoveType", CBaseEntity_GetMoveType},
  {"GetOwnerEntity", CBaseEntity_GetOwnerEntity},
  {"GetMaterialType", CBaseEntity_GetMaterialType},
  {"GetParametersForSound", CBaseEntity_GetParametersForSound},
  {"GetPredictionPlayer", CBaseEntity_GetPredictionPlayer},
  {"GetPredictionRandomSeed", CBaseEntity_GetPredictionRandomSeed},
  {"GetRangeTo", CBaseEntity_GetRangeTo},
  // HL2SB: Entity:GetTable - the per-entity Lua field table, the same table the
  // engine __newindex writes.  The C function existed here for a while but was
  // never registered, so extensions/gmod_compat.lua's "GetTable = GetRefTable"
  // alias (and player.lua's __index fallback) saw nil.  Everything that indexes
  // ent:GetTable() (construct.lua, saverestore.lua, player.lua) depends on it.
  //
  // HL2SB (2026-10-05): register the GMod spelling as well - gmod_compat.lua
  // is not in any load path (no include, no folder pass), so the alias never
  // installed and every ent:GetTable() caller saw nil.  animations.lua's
  // CalcMainActivity chain dies on it on the first dispatch, and once
  // hook.lua's error path removes the gamemode method, every later dispatch
  // answers nothing.
  {"GetRefTable", CBaseEntity_GetRefTable},
  {"GetTable", CBaseEntity_GetRefTable},
  {"SetTable", CBaseEntity_SetTable},
  {"StartMotionController", CBaseEntity_StartMotionController},
  {"StopMotionController", CBaseEntity_StopMotionController},
  {"AddToMotionController", CBaseEntity_AddToMotionController},
  {"RemoveFromMotionController", CBaseEntity_RemoveFromMotionController},
  {"SetEntity", CBaseEntity_SetEntity},
#ifndef CLIENT_DLL
  {"SetPhysConstraintObjects", CBaseEntity_SetPhysConstraintObjects},
#endif
  {"GetRenderColor", CBaseEntity_GetRenderColor},
  // HL2SB GMod compat: GMod's spellings of the same idea (a Color rather than a
  // normalised Vector), plus a material name that has no engine-side override.
  {"GetColor", CBaseEntity_GetColor},
  {"GetPersistent", CBaseEntity_GetPersistent},
  {"GetBoneCount", CBaseEntity_GetBoneCount},
  {"GetBoneName", CBaseEntity_GetBoneName},
  {"GetColor4Part", CBaseEntity_GetColor4Part},
  {"GetMaterial", CBaseEntity_GetMaterial},
  {"GetSimulatingPlayer", CBaseEntity_GetSimulatingPlayer},
  {"GetSimulationTime", CBaseEntity_GetSimulationTime},
  {"GetSkin", CBaseEntity_GetSkin},
  {"GetSolid", CBaseEntity_GetSolid},
  {"GetSolidFlags", CBaseEntity_GetSolidFlags},
  {"GetSoundDuration", CBaseEntity_GetSoundDuration},
  {"GetSoundSourceIndex", CBaseEntity_GetSoundSourceIndex},
  {"GetTeamNumber", CBaseEntity_GetTeamNumber},
  {"GetTextureFrameIndex", CBaseEntity_GetTextureFrameIndex},
  {"GetTouchTrace", CBaseEntity_GetTouchTrace},
  {"GetTracerAttachment", CBaseEntity_GetTracerAttachment},
  {"GetTracerType", CBaseEntity_GetTracerType},
  {"GetVectors", CBaseEntity_GetVectors},
  {"GetViewEntity", CBaseEntity_GetViewEntity},
  {"GetViewOffset", CBaseEntity_GetViewOffset},
  {"GetWaterLevel", CBaseEntity_GetWaterLevel},
  {"WaterLevel", CBaseEntity_WaterLevel},
#ifndef CLIENT_DLL
  // HL2SB GMod compat (2026-09-25): Entity:Ignite( duration ) on the SHARED
  // entity level.  CBaseAnimating binds Ignite for animating-class userdata,
  // but an entity-agnostic caller (combustible_lemon's IgniteEntitiesNear
  // loops ents.FindInSphere and calls :Ignite on players/ragdolls too) hit
  // metas without the method and errored every tick the fire was alive.
  {"Ignite", CBaseEntity_Ignite},
#endif
  {"GetWaterType", CBaseEntity_GetWaterType},
  {"HasDataObjectType", CBaseEntity_HasDataObjectType},
  {"HasNPCsOnIt", CBaseEntity_HasNPCsOnIt},
  {"ImpactTrace", CBaseEntity_ImpactTrace},
  {"InSameTeam", CBaseEntity_InSameTeam},
  {"IsAbsQueriesValid", CBaseEntity_IsAbsQueriesValid},
  {"IsAIWalkable", CBaseEntity_IsAIWalkable},
  {"IsAlive", CBaseEntity_IsAlive},
  // HL2SB: GMod spells it Entity:Alive() (the player half is Player:Alive(), and
  // it is the same question).  Only the IsAlive spelling existed, and a missing
  // method is silent where an error is not: SCP-096's nextbot asks
  //
  //     for k,v in pairs( ents.FindInSphere( self:GetPos(), 100 ) ) do
  //         if ( v:IsPlayer() && v:Alive() ) then        -- init.lua:684, and 741
  //
  // inside SeeMe()/SeeMe2(), i.e. the two functions that decide "a player is
  // looking at me" and trigger the whole chase.  v:Alive() raised, the raise
  // killed the RunBehaviour coroutine (base_nextbot's BehaveUpdate drops the
  // thread on error), and the bot spent the rest of its life standing still -
  // it reacted to nothing, not even to being shot.
  {"Alive", CBaseEntity_IsAlive},
  {"IsAnimatedEveryTick", CBaseEntity_IsAnimatedEveryTick},
  {"IsOnGround", CBaseEntity_IsOnGround},
  {"OnGround", CBaseEntity_OnGround},
  {"PhysicsDestroy", CBaseEntity_PhysicsDestroy},
  {"SetIK", CBaseEntity_SetIK},
  // HL2SB GMod compat batch (see the definitions above).
  {"SetRenderMode", CBaseEntity_SetRenderMode},
  {"GetRenderMode", CBaseEntity_GetRenderMode},
  {"GetFlexNum", CBaseEntity_GetFlexNum},
  {"GetFlexType", CBaseEntity_GetFlexType},
  {"HasFlexManipulatior", CBaseEntity_HasFlexManipulatior},
  {"GetFlexScale", CBaseEntity_GetFlexScale},
  {"SetFlexScale", CBaseEntity_SetFlexScale},
  {"SetModelScale", CBaseEntity_SetModelScale},
  {"GetModelScale", CBaseEntity_GetModelScale},
  {"GetCollisionBounds", CBaseEntity_GetCollisionBounds},
  {"OBBMins", CBaseEntity_OBBMins},
  {"OBBMaxs", CBaseEntity_OBBMaxs},
  {"IsLineOfSightClear", CBaseEntity_IsLineOfSightClear},
  {"PhysicsInit", CBaseEntity_PhysicsInit},
  {"OBBCenter", CBaseEntity_OBBCenter},
  {"StopSound", CBaseEntity_StopSound},
  {"StartLoopingSound", CBaseEntity_StartLoopingSound},
  {"StopLoopingSound", CBaseEntity_StopLoopingSound},
  {"GetParent", CBaseEntity_GetParent},
  {"LocalToWorld", CBaseEntity_LocalToWorld},
  {"WorldToLocal", CBaseEntity_WorldToLocal},
  {"WorldToLocalAngles", CBaseEntity_WorldToLocalAngles},
  {"LocalToWorldAngles", CBaseEntity_LocalToWorldAngles},
  {"LookupAttachment", CBaseEntity_LookupAttachment},
  {"LookupBone", CBaseEntity_LookupBone},
  {"SetTrigger", CBaseEntity_SetTrigger},
  {"SetSpawnEffect", CBaseEntity_SetSpawnEffect},
  {"GetSpawnEffect", CBaseEntity_GetSpawnEffect},
  {"GetCreationTime", CBaseEntity_GetCreationTime},
  {"SetBloodColor", CBaseEntity_SetBloodColor},
  {"IsBaseObject", CBaseEntity_IsBaseObject},
  {"IsBaseTrain", CBaseEntity_IsBaseTrain},
  {"IsBSPModel", CBaseEntity_IsBSPModel},
  {"IsClient", CBaseEntity_IsClient},
  {"IsCurrentlyTouching", CBaseEntity_IsCurrentlyTouching},
  {"IsDormant", CBaseEntity_IsDormant},
  {"IsEffectActive", CBaseEntity_IsEffectActive},
  {"IsEFlagSet", CBaseEntity_IsEFlagSet},
  {"IsFloating", CBaseEntity_IsFloating},
  {"IsFollowingEntity", CBaseEntity_IsFollowingEntity},
  {"IsInWorld", CBaseEntity_IsInWorld},
  {"IsMarkedForDeletion", CBaseEntity_IsMarkedForDeletion},
  {"IsNPC", CBaseEntity_IsNPC},
  {"IsNextBot", CBaseEntity_IsNextBot},
  {"UseTriggerBounds", CBaseEntity_UseTriggerBounds},
  {"IsPlayer", CBaseEntity_IsPlayer},
  {"IsPlayerSimulated", CBaseEntity_IsPlayerSimulated},
  {"IsPointSized", CBaseEntity_IsPointSized},
  {"IsPrecacheAllowed", CBaseEntity_IsPrecacheAllowed},
  {"IsServer", CBaseEntity_IsServer},
  {"IsSimulatedEveryTick", CBaseEntity_IsSimulatedEveryTick},
  {"IsSimulatingOnAlternateTicks", CBaseEntity_IsSimulatingOnAlternateTicks},
  {"IsSolid", CBaseEntity_IsSolid},
  {"IsSolidFlagSet", CBaseEntity_IsSolidFlagSet},
  {"IsStandable", CBaseEntity_IsStandable},
  {"IsTransparent", CBaseEntity_IsTransparent},
  {"IsWeapon", CBaseEntity_IsWeapon},
  {"KeyValue", CBaseEntity_KeyValue},
#ifndef CLIENT_DLL
  {"Fire", CBaseEntity_Fire},
#endif
  {"LocalEyeAngles", CBaseEntity_LocalEyeAngles},
  {"NextMovePeer", CBaseEntity_NextMovePeer},
  {"ObjectCaps", CBaseEntity_ObjectCaps},
  {"OnRestore", CBaseEntity_OnRestore},
  {"PhysicsCheckForEntityUntouch", CBaseEntity_PhysicsCheckForEntityUntouch},
  {"PhysicsCheckWater", CBaseEntity_PhysicsCheckWater},
  {"PhysicsCheckWaterTransition", CBaseEntity_PhysicsCheckWaterTransition},
  {"PhysicsImpact", CBaseEntity_PhysicsImpact},
  {"PhysicsMarkEntitiesAsTouching", CBaseEntity_PhysicsMarkEntitiesAsTouching},
  {"PhysicsNotifyOtherOfGroundRemoval", CBaseEntity_PhysicsNotifyOtherOfGroundRemoval},
  {"PhysicsNotifyOtherOfUntouch", CBaseEntity_PhysicsNotifyOtherOfUntouch},
  {"PhysicsRemoveGroundList", CBaseEntity_PhysicsRemoveGroundList},
  {"PhysicsRemoveTouchedList", CBaseEntity_PhysicsRemoveTouchedList},
  {"PhysicsSolidMaskForEntity", CBaseEntity_PhysicsSolidMaskForEntity},
  {"PhysicsStartGroundContact", CBaseEntity_PhysicsStartGroundContact},
  {"Precache", CBaseEntity_Precache},
  {"PrecacheModel", CBaseEntity_PrecacheModel},
  {"PrecacheScriptSound", CBaseEntity_PrecacheScriptSound},
  {"PrecacheSound", CBaseEntity_PrecacheSound},
  {"PrefetchScriptSound", CBaseEntity_PrefetchScriptSound},
  {"PrefetchSound", CBaseEntity_PrefetchSound},
  {"RegisterThinkContext", CBaseEntity_RegisterThinkContext},
  {"Remove", CBaseEntity_Remove},
  {"RemoveAllDecals", CBaseEntity_RemoveAllDecals},
  {"RemoveDataObjectType", CBaseEntity_RemoveDataObjectType},
  {"RemoveEffects", CBaseEntity_RemoveEffects},
  {"RemoveEFlags", CBaseEntity_RemoveEFlags},
  {"RemoveFlags", CBaseEntity_RemoveFlag},
  {"RemoveSolidFlags", CBaseEntity_RemoveSolidFlags},
  {"SendViewModelMatchingSequence", CBaseEntity_SendViewModelMatchingSequence},
{"SetAbsAngles", CBaseEntity_SetAbsAngles},
  {"SetAbsOrigin", CBaseEntity_SetAbsOrigin},
  {"SetPos", CBaseEntity_SetPos},
  {"SetKeyValue", CBaseEntity_SetKeyValue},
  {"GetPos", CBaseEntity_GetPos},
  {"SetAbsQueriesValid", CBaseEntity_SetAbsQueriesValid},
  {"SetAbsVelocity", CBaseEntity_SetAbsVelocity},
  {"SetAIWalkable", CBaseEntity_SetAIWalkable},
  {"SetAllowPrecache", CBaseEntity_SetAllowPrecache},
  {"SetAnimatedEveryTick", CBaseEntity_SetAnimatedEveryTick},
  {"SetAnimTime", CBaseEntity_SetAnimTime},
  {"SetBaseVelocity", CBaseEntity_SetBaseVelocity},
  {"SetBlocksLOS", CBaseEntity_SetBlocksLOS},
  {"SetCheckUntouch", CBaseEntity_SetCheckUntouch},
  {"SetClassname", CBaseEntity_SetClassname},
  {"SetCollisionBounds", CBaseEntity_SetCollisionBounds},
  {"SetCollisionBoundsWS", CBaseEntity_SetCollisionBoundsWS},
  {"SetCollisionGroup", CBaseEntity_SetCollisionGroup},
  {"SetEffectEntity", CBaseEntity_SetEffectEntity},
  {"SetEffects", CBaseEntity_SetEffects},
  {"SetEFlags", CBaseEntity_SetEFlags},
  {"SetFriction", CBaseEntity_SetFriction},
#ifdef CLIENT_DLL
  {"GetFriction", OPGM_EntityGetFriction},
  {"SetElasticity", OPGM_EntitySetElasticity},
#endif
  {"SetGravity", CBaseEntity_SetGravity},
#ifndef CLIENT_DLL
  {"SetUseType", CBaseEntity_SetUseType},
#endif
  {"SetDSP", CBaseEntity_SetDSP},
  {"PhysicsInitBox", CBaseEntity_PhysicsInitBox},
  {"PhysicsFromMesh", CBaseEntity_PhysicsFromMesh},
  {"PhysicsInitConvex", OPGM_PhysicsInitConvex},
  {"PhysicsInitMultiConvex", OPGM_PhysicsInitMultiConvex},
  {"PhysicsInitStatic", OPGM_PhysicsInitStatic},
  {"ForcePlayerDrop", OPGM_EntityForcePlayerDrop},
  {"GibBreakClient", OPGM_EntityGibBreakClient},
  {"GibBreakServer", OPGM_EntityGibBreakServer},
#ifndef CLIENT_DLL
  {"PrecacheGibs", OPGM_EntityPrecacheGibs},
#endif
  {"IsPointInside", CBaseEntity_IsPointInside},
  {"SetGroundChangeTime", CBaseEntity_SetGroundChangeTime},
  {"SetGroundEntity", CBaseEntity_SetGroundEntity},
  {"SetHealth", CBaseEntity_SetHealth},
  {"SetLocalAngles", CBaseEntity_SetLocalAngles},
  {"SetLocalAngularVelocity", CBaseEntity_SetLocalAngularVelocity},
  {"SetLocalPos", CBaseEntity_SetLocalOrigin},
  {"SetLocalOrigin", CBaseEntity_SetLocalOrigin},
  {"SetLocalVelocity", CBaseEntity_SetLocalVelocity},
  {"SetModel", CBaseEntity_SetModel},
  {"SetModelIndex", CBaseEntity_SetModelIndex},
  {"SetModelName", CBaseEntity_SetModelName},
  {"SetMoveCollide", CBaseEntity_SetMoveCollide},
  {"SetMoveType", CBaseEntity_SetMoveType},
  {"SetNotSolid", CBaseEntity_SetNotSolid},
  {"SetNoDraw", CBaseEntity_SetNoDraw},
  {"SetNextThink", CBaseEntity_SetNextThink},
  {"SetOwnerEntity", CBaseEntity_SetOwnerEntity},
  {"SetOwner", CBaseEntity_SetOwner},
  {"SetMoveParent", OPGM_EntitySetMoveParent},
  {"SetShouldServerRagdoll", OPGM_EntitySetShouldServerRagdoll},
  {"GetShouldServerRagdoll", OPGM_EntityGetShouldServerRagdoll},
  {"SetParent", CBaseEntity_SetParent},
  {"SetAttachment", OPGM_EntitySetAttachment},
  {"IsScripted", OPGM_EntityIsScripted},
  {"FollowBone", CBaseEntity_FollowBone},
  {"BoneLength", CBaseEntity_BoneLength},
  {"EnableCustomCollisions", CBaseEntity_EnableCustomCollisions},
  {"SetPlayerSimulated", CBaseEntity_SetPlayerSimulated},
  {"SetPredictionEligible", CBaseEntity_SetPredictionEligible},
  {"SetPredictionPlayer", CBaseEntity_SetPredictionPlayer},
  {"SetRenderColor", CBaseEntity_SetRenderColor},
  {"SetColor", CBaseEntity_SetColor},
  {"SetPersistent", CBaseEntity_SetPersistent},
  {"NearestPoint", CBaseEntity_NearestPoint},
#ifdef GAME_DLL
  {"DropToFloor", CBaseEntity_DropToFloor},
#endif
  {"SetBodyGroups", CBaseEntity_SetBodyGroups},
  {"SetColor4Part", CBaseEntity_SetColor4Part},
  {"SetMaterial", CBaseEntity_SetMaterial},
  {"SetSubMaterial", CBaseEntity_SetSubMaterial},
  {"GetSubMaterial", CBaseEntity_GetSubMaterial},
  {"SetSkin", HL2SB_EntitySetSkin},
  {"SetRenderColorA", CBaseEntity_SetRenderColorA},
  {"SetRenderColorB", CBaseEntity_SetRenderColorB},
  {"SetRenderColorG", CBaseEntity_SetRenderColorG},
  {"SetRenderColorR", CBaseEntity_SetRenderColorR},
  {"SetSimulatedEveryTick", CBaseEntity_SetSimulatedEveryTick},
  {"SetSimulationTime", CBaseEntity_SetSimulationTime},
  {"SetSolid", CBaseEntity_SetSolid},
  {"SetSolidFlags", CBaseEntity_SetSolidFlags},
  {"SetTextureFrameIndex", CBaseEntity_SetTextureFrameIndex},
  {"SetViewOffset", CBaseEntity_SetViewOffset},
  {"SetWaterLevel", CBaseEntity_SetWaterLevel},
  {"SetWaterType", CBaseEntity_SetWaterType},
  {"ShouldCollide", CBaseEntity_ShouldCollide},
  {"ShouldSavePhysics", CBaseEntity_ShouldSavePhysics},
  {"Spawn", CBaseEntity_Spawn},
  {"StartGroundContact", CBaseEntity_StartGroundContact},
  {"StartTouch", CBaseEntity_StartTouch},
  {"StopFollowingEntity", CBaseEntity_StopFollowingEntity},
  {"SUB_Remove", CBaseEntity_SUB_Remove},
  {"Touch", CBaseEntity_Touch},
  {"TraceBleed", CBaseEntity_TraceBleed},
  {"UnsetPlayerSimulated", CBaseEntity_UnsetPlayerSimulated},
  {"UpdateOnRemove", CBaseEntity_UpdateOnRemove},
  {"VPhysicsDestroyObject", CBaseEntity_VPhysicsDestroyObject},
  {"VPhysicsGetObject", CBaseEntity_VPhysicsGetObject},
{"GetPhysicsObject", CBaseEntity_GetPhysicsObject},
{"GetPhysicsObjectCount", CBaseEntity_GetPhysicsObjectCount},
{"GetPhysicsObjectNum", CBaseEntity_GetPhysicsObjectNum},
{"MakePhysicsObjectAShadow", CBaseEntity_MakePhysicsObjectAShadow},
  {"PhysWake", CBaseEntity_PhysWake},
  {"VPhysicsGetObjectList", CBaseEntity_VPhysicsGetObjectList},
  {"VPhysicsInitNormal", CBaseEntity_VPhysicsInitNormal},
  // HL2SB GMod compat: PhysicsInitSphere + SetPhysicsAttacker (see the
  // definitions above for why they had to be added).
  {"PhysicsInitSphere", CBaseEntity_PhysicsInitSphere},
  {"SetPhysicsAttacker", CBaseEntity_SetPhysicsAttacker},
  {"VPhysicsInitStatic", CBaseEntity_VPhysicsInitStatic},
  {"VPhysicsIsFlesh", CBaseEntity_VPhysicsIsFlesh},
  {"VPhysicsSetObject", CBaseEntity_VPhysicsSetObject},  {"VPhysicsUpdate", CBaseEntity_VPhysicsUpdate},
  {"WakeRestingObjects", CBaseEntity_WakeRestingObjects},
  {"WorldAlignMaxs", CBaseEntity_WorldAlignMaxs},
  {"WorldAlignMins", CBaseEntity_WorldAlignMins},
  {"WorldAlignSize", CBaseEntity_WorldAlignSize},
  {"GetSurroundingBounds", CBaseEntity_GetSurroundingBounds},
  {"SetSurroundingBounds", CBaseEntity_SetSurroundingBounds},
  {"SetSurroundingBoundsType", CBaseEntity_SetSurroundingBoundsType},
  {"WorldSpaceAABB", CBaseEntity_WorldSpaceAABB},
  {"WorldSpaceCenter", CBaseEntity_WorldSpaceCenter},
  {"WorldToEntitySpace", CBaseEntity_WorldToEntitySpace},
  // HL2SB GMod compat: NW variable family.  GMod's NW vars are real networked
  // variables; this is a local-per-realm store keyed by entindex + name so
  // scripts that call SetNWString/GetNWString (player_auth.lua's UserGroup)
  // stop crashing.  Values do NOT sync between client and server yet.
  {"SetNWString", CBaseEntity_SetNWValue},
  {"GetNWString", CBaseEntity_GetNWStringValue},
  {"SetNWInt", CBaseEntity_SetNWValue},
  {"GetNWInt", CBaseEntity_GetNWNumberValue},
  {"SetNWFloat", CBaseEntity_SetNWValue},
  {"GetNWFloat", CBaseEntity_GetNWNumberValue},
  {"SetNWBool", CBaseEntity_SetNWValue},
  {"GetNWBool", CBaseEntity_GetNWBoolValue},
  {"SetNWEntity", CBaseEntity_SetNWValue},
  {"GetNWEntity", CBaseEntity_GetNWEntityValue},
  {"SetNetworkedInt", CBaseEntity_SetNetworkedNumber},
  {"GetNetworkedInt", CBaseEntity_GetNWNumberValue},
  {"SetNetworkedFloat", CBaseEntity_SetNetworkedNumber},
  {"GetNetworkedFloat", CBaseEntity_GetNWNumberValue},
  {"SetNetworkedBool", CBaseEntity_SetNWValue},
  {"GetNetworkedBool", CBaseEntity_GetNWBoolValue},
  {"SetNetworkedString", CBaseEntity_SetNWValue},
  {"GetNetworkedString", CBaseEntity_GetNWStringValue},
  {"SetNetworkedEntity", CBaseEntity_SetNWValue},
  {"GetNetworkedEntity", CBaseEntity_GetNWEntityValue},
  {"SetNWVector", CBaseEntity_SetNWValue},
  {"GetNWVector", CBaseEntity_GetNWVectorValue},
  {"SetNWAngle", CBaseEntity_SetNWValue},
  {"GetNWAngle", CBaseEntity_GetNWAngleValue},
  {"SetNetworkedVector", CBaseEntity_SetNWValue},
  {"GetNetworkedVector", CBaseEntity_GetNWVectorValue},
  {"SetNetworkedAngle", CBaseEntity_SetNWValue},
  {"GetNetworkedAngle", CBaseEntity_GetNWAngleValue},
  {"SetNetworkedVar", CBaseEntity_SetNWValue},
  {"GetNetworkedVar", CBaseEntity_GetNetworkedVar},
  {"GetNWVarTable", CBaseEntity_GetNWVarTable},
  {"GetNetworkedVarTable", CBaseEntity_GetNWVarTable},
  // HL2SB GMod compat: NW2 family (issue #47) - separate store, same local
  // per-realm semantics as the NW1 entries above.
  {"SetNW2String", CBaseEntity_SetNW2String},
  {"GetNW2String", CBaseEntity_GetNW2String},
  {"SetNW2Int", CBaseEntity_SetNW2Int},
  {"GetNW2Int", CBaseEntity_GetNW2Int},
  {"SetNW2Float", CBaseEntity_SetNW2Float},
  {"GetNW2Float", CBaseEntity_GetNW2Float},
  {"SetNW2Bool", CBaseEntity_SetNW2Bool},
  {"GetNW2Bool", CBaseEntity_GetNW2Bool},
  {"SetNW2Entity", CBaseEntity_SetNW2Entity},
  {"GetNW2Entity", CBaseEntity_GetNW2Entity},
  {"SetNW2Vector", CBaseEntity_SetNW2Vector},
  {"GetNW2Vector", CBaseEntity_GetNW2Vector},
  {"SetNW2Angle", CBaseEntity_SetNW2Angle},
  {"GetNW2Angle", CBaseEntity_GetNW2Angle},
  {"GetNetworked2Angle", CBaseEntity_GetNW2Angle},
  {"SetNetworked2Angle", CBaseEntity_SetNW2Angle},
  {"GetNetworked2Bool", CBaseEntity_GetNW2Bool},
  {"SetNetworked2Bool", CBaseEntity_SetNW2Bool},
  {"GetNetworked2Entity", CBaseEntity_GetNW2Entity},
  {"SetNetworked2Entity", CBaseEntity_SetNW2Entity},
  {"GetNetworked2Float", CBaseEntity_GetNW2Float},
  {"SetNetworked2Float", CBaseEntity_SetNW2Float},
  {"GetNetworked2Int", CBaseEntity_GetNW2Int},
  {"SetNetworked2Int", CBaseEntity_SetNW2Int},
  {"GetNetworked2String", CBaseEntity_GetNW2String},
  {"SetNetworked2String", CBaseEntity_SetNW2String},
  {"GetNetworked2Vector", CBaseEntity_GetNW2Vector},
  {"SetNetworked2Vector", CBaseEntity_SetNW2Vector},
  {"GetNW2Var", OPGM_EntityGetNW2Var},
  {"SetNW2Var", OPGM_EntitySetNW2Var},
  {"GetNetworked2Var", OPGM_EntityGetNW2Var},
  {"SetNetworked2Var", OPGM_EntitySetNW2Var},
  {"GetNW2VarTable", OPGM_EntityGetNW2VarTable},
  {"GetNetworked2VarTable", OPGM_EntityGetNW2VarTable},
  {"SetNetworkedNumber", CBaseEntity_SetNetworkedNumber},
  {"SetNWVarProxy", OPGM_EntitySetNWVarProxy},
  {"SetNetworkedVarProxy", OPGM_EntitySetNWVarProxy},
  {"SetEyeTarget", CBaseEntity_SetEyeTarget},
  // HL2SB (2026-09-21): GMod's Entity:StopParticles -- shared realm.  On the
  // server it broadcasts the "ParticleEffectStop" TE (see particle_parse.cpp),
  // which lands in c_particle_system.cpp's ParticleEffectStopCallback on every
  // client; on the client it stops locally through the same TE path.
  {"StopParticles", CBaseEntity_StopParticles},
  {"SetTransmitWithParent", CBaseEntity_SetTransmitWithParent},
  {"GetTransmitWithParent", CBaseEntity_GetTransmitWithParent},
#ifndef CLIENT_DLL
  {"DeleteOnRemove", CBaseEntity_DeleteOnRemove},
  {"DontDeleteOnRemove", OPGM_EntityDontDeleteOnRemove},
  {"GetParentPhysNum", OPGM_EntityGetParentPhysNum},
  {"SetParentPhysNum", OPGM_EntitySetParentPhysNum},
  {"SetPreventTransmit", OPGM_EntitySetPreventTransmit},
  {"PassesFilter", OPGM_EntityPassesFilter},
  {"GetMomentaryRotButtonPos", OPGM_EntityGetMomentaryRotButtonPos},
#endif
  {"__index", CBaseEntity___index},
  {"__newindex", CBaseEntity___newindex},
  {"__eq", CBaseEntity___eq},
  {"__tostring", CBaseEntity___tostring},
  {"__concat", OPGM_EntityConcat},
  {NULL, NULL}
};


static int luasrc_CreateEntityByName (lua_State *L) {
  lua_pushentity(L, CreateEntityByName(luaL_checkstring(L, 1)));
  return 1;
}

// HL2SB GMod SWEP compat: expose an `ents` library with Create / GetByIndex so
// GMod scripts calling ents.Create("class") / ents.GetByIndex(i) work.  Create
// maps to CreateEntityByName; GetByIndex maps to CBaseEntity::Instance.
#ifndef CLIENT_DLL
bool OPGM_RegisterRuntimeNextBot( lua_State *L, const char *pszClassName );
#endif

static bool HL2SB_EnsureScriptedEntityFactory( lua_State *L, const char *pszClassName )
{
#ifndef CLIENT_DLL
  if ( EntityFactoryDictionary()->FindFactory( pszClassName ) || OPGM_RegisterRuntimeNextBot( L, pszClassName ) )
    return true;
#endif

  const int top = lua_gettop( L );
  lua_getglobal( L, "scripted_ents" );
  if ( !lua_istable( L, -1 ) ) { lua_settop( L, top ); return false; }
  lua_getfield( L, -1, "GetStored" );
  if ( !lua_isfunction( L, -1 ) ) { lua_settop( L, top ); return false; }
  lua_pushstring( L, pszClassName );
  if ( luasrc_pcall( L, 1, 1, 0 ) != 0 || !lua_istable( L, -1 ) )
  { lua_settop( L, top ); return false; }

  lua_getfield( L, -1, "type" );
  const bool bNextBot = lua_isstring( L, -1 ) &&
    !Q_stricmp( lua_tostring( L, -1 ), "nextbot" );
  lua_settop( L, top );
  if ( bNextBot ) return false;

  RegisterScriptedEntity( pszClassName );
  return true;
}

#ifndef CLIENT_DLL
CBaseEntity *OPGM_CreateEntityForRestore( const char *className )
{
  // A fresh Lua realm can know the class before it has needed its engine factory.
  if ( L && !EntityFactoryDictionary()->FindFactory( className ) )
    HL2SB_EnsureScriptedEntityFactory( L, className );
  return CreateEntityByName( className );
}
#endif

static int luasrc_ents_Create (lua_State *L) {
  const char *pszClassName = luaL_checkstring(L, 1);
  const bool bRuntimeFactory = HL2SB_EnsureScriptedEntityFactory( L, pszClassName );
  CBaseEntity *pEntity = CreateEntityByName(pszClassName);

  // GMod's entity factory falls back to classes registered at runtime through
  // scripted_ents.Register. The normal loader installs factories for files in
  // lua/entities, but runtime registrations such as widget subclasses have no
  // file of their own. Install the generic scripted factory lazily and retry.
  if ( pEntity == NULL && !bRuntimeFactory && HL2SB_EnsureScriptedEntityFactory( L, pszClassName ) )
    pEntity = CreateEntityByName( pszClassName );

  /* HL2SB (2026-10-07): the push below is a plain lua_pushentity -- see the
  ** comment before it for why this must NOT become PushLuaInstanceSafe.
  ** The class methods that used to be lost with the plain metatable are
  ** answered by the dynamic-type fallback in CBaseEntity___index instead:
  ** the hl1sweps grenade's ShootTimed called self:SetSequence(0) (a
  ** CBaseAnimating method) through a plain-metatable userdata and raised
  ** "attempt to call a nil value" right in the middle of the setup --
  ** self.dmg / self.m_flNextAttack were never written, Think walked into
  ** Explode on every tick, and the self:Remove() tail never ran: the
  ** grenade was immortal and the thrower piled up a new one every 0.5s
  ** while held. */

  // HL2SB: diagnostics + GMod create-time class binding.  This is the binding
  // actually registered as ents.Create (the Entities.CreateByName one is a
  // second, older path) -- and it used to be a bare CreateEntityByName: no
  // factory diagnostics, and the Lua class table only ever appeared in
  // CBaseScripted::Spawn, so any addon configuring an entity between
  // ents.Create and :Spawn() (the minecraft SWEP's SpawnMinecraftBlock:
  // SetPlayer/SetBlockID/SetRotation) hit "attempt to call a nil value
  // (method ...)".  GMod answers ENT methods immediately after ents.Create.
  if ( pEntity == NULL )
  {
    luasrc_LuaErrorMsgF( "[HL2SB] ents.Create('%s'): no entity factory registered\n", pszClassName );
  }
  else
  {
    CBaseScripted *pScripted = dynamic_cast< CBaseScripted * >( pEntity );
    if ( pScripted != NULL )
    {
      // Bind the Lua class now, but do NOT dispatch ENT:Initialize -- GMod runs
      // Initialize inside :Spawn(), after the script has set a model.  Running
      // it here made minecraft_block's PhysicsInit fail (no model yet) and
      // GetPhysicsObject() answer nil inside its own Initialize.
      pScripted->InitScriptedEntity( false );
    }
    else
    {
#ifndef CLIENT_DLL
      if ( hl2sb_dev_msgs.GetBool() && !IsLuaEntityFactory( pszClassName ) ) luasrc_LuaWarnMsgF( "[HL2SB] ents.Create('%s'): created a non-scripted '%s' - no Lua class will be bound\n",
        pszClassName, pEntity->GetClassname() );
#endif
    }
  }

  /* HL2SB (2026-10-07): deliberately the PLAIN push (CBaseEntity metatable),
  ** not PushLuaInstanceSafe.  A scripted entity that answers through
  ** CBaseEntity___index keeps the full special-case set (script instance
  ** fields first, self.Owner, the deprecated Entity/Weapon fields) that the
  ** CBaseAnimating___index copy does not have -- cod_c4/minecraft self.Owner
  ** reads depend on it.  The class methods the plain metatable lacks
  ** (CBaseAnimating's sequence set, the Player/Weapon sets) are answered by
  ** the dynamic-type fallback at the bottom of CBaseEntity___index, so
  ** hl1sweps' ents.Create("ent_hl1_grenade") -> self:SetSequence(0) chain
  ** now completes without switching metatables. */
  lua_pushentity(L, pEntity);
  return 1;
}

static int luasrc_ents_GetByIndex (lua_State *L) {
  // HL2SB (2026-10-14): bounds-gate the index.  The reference answers an
  // invalid or out-of-range index with NULL, never a wild read -- addons
  // feed this from network data where a desynced stream must degrade to
  // nil, not crash the client.
  int iIndex = luaL_checkint( L, 1 );
  if ( iIndex < 0 || iIndex >= NUM_ENT_ENTRIES )
  {
    lua_pushnil( L );
    return 1;
  }
  CBaseEntity *pEnt = CBaseEntity::Instance(iIndex);
  // HL2SB (2026-09-22 physgun audit): push with the DYNAMIC metatable.  The
  // plain lua_pushentity stamps "CBaseEntity" on everything, so Entity(1) on
  // the server answered to zero Player methods (GetEyeTrace/GetActiveWeapon/
  // AddFrozenPhysicsObject all nil) even though they are registered on the
  // CBasePlayer metatable.  PushLuaInstanceSafe resolves the metatable from
  // the dynamic type -- which is exactly GMod's Entity( index ) contract.
  CBaseEntity::PushLuaInstanceSafe( L, pEnt );
  return 1;
}

static int luasrc_GlobalEntity (lua_State *L) {
  double number = luaL_checknumber( L, 1 );
  CBaseEntity *entity = NULL;
  if ( IsFinite( number ) && number > -1.0 && number < NUM_ENT_ENTRIES ) {
    int index = (int)number;
#ifdef CLIENT_DLL
    entity = CBaseEntity::Instance( index );
#else
    edict_t *edict = INDEXENT( index );
    if ( edict ) entity = GetContainingEntity( edict );
#endif
  }
  if ( entity )
    CBaseEntity::PushLuaInstanceSafe( L, entity );
  else
    lua_getglobal( L, "NULL" );
  return 1;
}

//-----------------------------------------------------------------------------
// Purpose: HL2SB GMod compat - the global EyePos(), answering the origin of the
// current render context exactly as the wiki documents it ("Vector EyePos()", no
// arguments, "the origin of the current render context, calculated by
// GM:CalcView").
//
// This one hook is what makes npc_verity visible.  Its ENT:DrawTranslucent()
// builds the billboard orientation from
//
//     local normal = EyePos() - pos
//
// so with EyePos missing the hook raised "attempt to call a nil value (global
// 'EyePos')" once per frame (234 in one session) and drew nothing -- while the
// bot, its script, its render group and its render bounds were all correct.
//
// The current render view is available only in the client realm.
//-----------------------------------------------------------------------------
#ifdef CLIENT_DLL
static int luasrc_EyePos( lua_State *L )
{
	static Vector cached = vec3_origin;
	if ( IsCurrentViewAccessAllowed() ) cached = CurrentViewOrigin();
	lua_pushvector( L, cached );
	return 1;
}

static int luasrc_EyeAngles( lua_State *L )
{
	static QAngle cached = vec3_angle;
	if ( IsCurrentViewAccessAllowed() ) cached = CurrentViewAngles();
	lua_pushangle( L, cached );
	return 1;
}

static int luasrc_EyeVector( lua_State *L )
{
	static Vector cached = vec3_origin;
	if ( IsCurrentViewAccessAllowed() ) cached = CurrentViewForward();
	lua_pushvector( L, cached );
	return 1;
}

static int luasrc_MainEyePos( lua_State *L )
{
	lua_pushvector( L, MainViewOrigin() );
	return 1;
}

static int luasrc_MainEyeAngles( lua_State *L )
{
	lua_pushangle( L, MainViewAngles() );
	return 1;
}
#endif

static const luaL_Reg ents_funcs[] = {
  {"Create", luasrc_ents_Create},
  {"GetByIndex", luasrc_ents_GetByIndex},
  {NULL, NULL}
};


static const luaL_Reg CBaseEntity_funcs[] = {
  {"Entity", luasrc_GlobalEntity},
  {"CreateEntityByName", luasrc_CreateEntityByName},
  {"SetPhysConstraintSystem", Lua_SetPhysConstraintSystem},
#ifdef CLIENT_DLL
  {"EyePos", luasrc_EyePos},
  {"EyeAngles", luasrc_EyeAngles},
  {"EyeVector", luasrc_EyeVector},
  {"MainEyePos", luasrc_MainEyePos},
  {"MainEyeAngles", luasrc_MainEyeAngles},
#endif
  // HL2SB: GMod's BroadcastLua( code ) -- server realm broadcasts to every
  // connected player through the same transport as SendLua; client realm
  // is a no-op (see the function above).
  {"BroadcastLua", luasrc_BroadcastLua},
  {NULL, NULL}
};


/*
** Open CBaseEntity object
*/
LUALIB_API int luaopen_CBaseEntity_shared (lua_State *L) {
  luaL_newmetatable( L, "SurfaceInfo" );
  luaL_register( L, NULL, HL2SB_SurfaceMethods );
  lua_pushvalue( L, -1 );
  lua_setfield( L, -2, "__index" );
  lua_pushinteger( L, 43 );
  lua_setfield( L, -2, "MetaID" );
  lua_pushstring( L, "SurfaceInfo" );
  lua_setfield( L, -2, "MetaName" );
  lua_pushstring( L, "SurfaceInfo" );
  lua_setfield( L, -2, "__type" );
  lua_pop( L, 1 );
  luaL_getmetatable(L, LUA_BASEENTITYLIBNAME);
  if (lua_isnoneornil(L, -1)) {
    lua_pop(L, 1);
    luaL_newmetatable(L, LUA_BASEENTITYLIBNAME);
  }
  luaL_register(L, NULL, CBaseEntitymeta);
  lua_pushstring(L, "entity");
  lua_setfield(L, -2, "__type");  /* metatable.__type = "entity" */
  luaL_register(L, "_G", CBaseEntity_funcs);
  lua_pop(L, 1);
  luaL_register(L, "ents", ents_funcs);  /* HL2SB GMod SWEP compat: ents.Create/GetByIndex */
  lua_pop(L, 1);
  lua_pushentity(L, NULL);
  lua_setglobal(L, "NULL");  /* set global NULL */
  return 1;
}

