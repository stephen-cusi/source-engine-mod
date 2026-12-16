//===== Copyright © 1996-2005, Valve Corporation, All rights reserved. ======//
//
// Purpose: The base class from which all game entities are derived.
//
//===========================================================================//

#define lbaseentity_cpp

#include "cbase.h"
#include "luamanager.h"
#include "lbaseentity_shared.h"
// HL2SB: luaL_checkplayer, for Entity/Player:PrintMessage().
#include "lbaseplayer_shared.h"
// HL2SB: lua_pushweapon, for the PlayerSwitchWeapon / PlayerDroppedWeapon hooks.
#include "lbasecombatweapon_shared.h"
#include "ltakedamageinfo.h"
#include "mathlib/lvector.h"
#include "items.h"
#include "entityoutput.h"
#include "physics_bone_follower.h"
#include "physics_prop_ragdoll.h"
#include "lvphysics_interface.h"
#include "vcollide.h"
#include "tier1/KeyValues.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

static int OPGM_RemoveInternalConstraint(lua_State *L) {
  ragdoll_t *ragdoll = Ragdoll_GetRagdoll(luaL_checkentity(L, 1));
  if (!ragdoll)
    return 0;

  const int bone = luaL_optint(L, 2, -1);
  for (int i = 0; i < ragdoll->listCount; ++i) {
    IPhysicsConstraint *&constraint = ragdoll->list[i].pConstraint;
    if (constraint && (bone < 0 || bone == i)) {
      physenv->DestroyConstraint(constraint);
      constraint = NULL;
      ragdoll->allowStretch = true;
    }
  }
  return 0;
}

static int OPGM_EnableConstraints( lua_State *L ) {
  ragdoll_t *pRagdoll = Ragdoll_GetRagdoll( luaL_checkentity( L, 1 ) );
  if ( !pRagdoll || !physenv )
    return 0;

  const bool bEnable = lua_toboolean( L, 2 ) != 0;
  for ( int i = 0; i < pRagdoll->listCount; ++i ) {
    IPhysicsConstraint *&pConstraint = pRagdoll->list[i].pConstraint;
    if ( !pConstraint )
      continue;
    if ( bEnable ) {
      pConstraint->Activate();
    } else {
      pConstraint->Deactivate();
      constraint_breakableparams_t params;
      params.Defaults();
      if ( pConstraint->GetConstraintParams( &params ) && params.isActive ) {
        physenv->DestroyConstraint( pConstraint );
        pConstraint = NULL;
        pRagdoll->allowStretch = true;
      }
    }
  }
  return 0;
}

extern bool GetConstraintAttachments( CBaseEntity *, CBaseEntity *[2], IPhysicsObject *[2] );

static int OPGM_GetConstrainedObjects( lua_State *L, bool bPhysics ) {
  CBaseEntity *pAttached[2];
  IPhysicsObject *pPhysics[2];
  if ( !GetConstraintAttachments( luaL_checkentity( L, 1 ), pAttached, pPhysics ) )
    return 0;

  for ( int i = 0; i < 2; ++i ) {
    if ( bPhysics && pPhysics[i] )
      lua_pushphysicsobject( L, pPhysics[i] );
    else if ( !bPhysics && pAttached[i] )
      lua_pushentity( L, pAttached[i] );
    else
      lua_pushnil( L );
  }
  return 2;
}

static int OPGM_GetConstrainedEntities( lua_State *L ) {
  return OPGM_GetConstrainedObjects( L, false );
}

static int OPGM_GetConstrainedPhysObjects( lua_State *L ) {
  return OPGM_GetConstrainedObjects( L, true );
}

extern bool OPGM_IsEntityLagCompensated( CBaseEntity *pEntity );
extern void OPGM_SetEntityLagCompensated( CBaseEntity *pEntity, bool bEnabled );

static int OPGM_EntityIsLagCompensated( lua_State *L ) {
  lua_pushboolean( L, OPGM_IsEntityLagCompensated( luaL_checkentity( L, 1 ) ) );
  return 1;
}

static int OPGM_EntitySetLagCompensated( lua_State *L ) {
  OPGM_SetEntityLagCompensated( luaL_checkentity( L, 1 ), lua_toboolean( L, 2 ) != 0 );
  return 0;
}

extern void HL2SB_PushEntityInstanceTable( lua_State *L, CBaseEntity *pEntity );
static char s_OPGMRagdollPoseBuilder;

bool OPGM_InvokeRagdollPoseBuilder( CRagdollProp *pRagdoll ) {
  if ( !L )
    return false;
  const int nStack = lua_gettop( L );
  HL2SB_PushEntityInstanceTable( L, pRagdoll );
  lua_pushlightuserdata( L, &s_OPGMRagdollPoseBuilder );
  lua_rawget( L, -2 );
  bool bCompleted = false;
  if ( lua_isfunction( L, -1 ) ) {
    lua_pushentity( L, pRagdoll );
    bCompleted = luasrc_pcall_named( L, 1, 0, 0, "Entity", "SetRagdollBuildFunction" ) == 0;
  }
  lua_settop( L, nStack );
  return bCompleted;
}

static int OPGM_SetRagdollBuildFunction( lua_State *L ) {
  CRagdollProp *pRagdoll = dynamic_cast<CRagdollProp *>( luaL_checkentity( L, 1 ) );
  if ( !pRagdoll )
    return 0;
  if ( !lua_isnoneornil( L, 2 ) )
    luaL_checktype( L, 2, LUA_TFUNCTION );
  const bool bEnable = lua_isfunction( L, 2 );
  HL2SB_PushEntityInstanceTable( L, pRagdoll );
  lua_pushlightuserdata( L, &s_OPGMRagdollPoseBuilder );
  if ( bEnable )
    lua_pushvalue( L, 2 );
  else
    lua_pushnil( L );
  lua_rawset( L, -3 );
  pRagdoll->OPGM_EnablePoseBuilder( bEnable );
  return 0;
}

static int OPGM_RagdollPoseBoneIndex( lua_State *L ) {
  const double index = luaL_checknumber( L, 2 );
  if ( index < 0 || index >= RAGDOLL_MAX_ELEMENTS || !IsFinite( (float)index ) )
    return -1;
  return (int)index;
}

static int OPGM_SetRagdollPos( lua_State *L ) {
  CRagdollProp *pRagdoll = dynamic_cast<CRagdollProp *>( luaL_checkentity( L, 1 ) );
  if ( pRagdoll ) {
    const int iBone = OPGM_RagdollPoseBoneIndex( L );
    pRagdoll->OPGM_SetPosePosition( iBone, luaL_checkvector( L, 3 ) );
  }
  return 0;
}

static int OPGM_SetRagdollAng( lua_State *L ) {
  CRagdollProp *pRagdoll = dynamic_cast<CRagdollProp *>( luaL_checkentity( L, 1 ) );
  if ( pRagdoll ) {
    const int iBone = OPGM_RagdollPoseBoneIndex( L );
    pRagdoll->OPGM_SetPoseAngles( iBone, luaL_checkangle( L, 3 ) );
  }
  return 0;
}

static int OPGM_RagdollSolve( lua_State *L ) {
  if ( CRagdollProp *pRagdoll = dynamic_cast<CRagdollProp *>( luaL_checkentity( L, 1 ) ) )
    pRagdoll->OPGM_SolvePose();
  return 0;
}

static int OPGM_RagdollUpdatePhysics( lua_State *L ) {
  if ( CRagdollProp *pRagdoll = dynamic_cast<CRagdollProp *>( luaL_checkentity( L, 1 ) ) )
    pRagdoll->OPGM_RequestPoseUpdate();
  return 0;
}

static int OPGM_RagdollStopControlling( lua_State *L ) {
  if ( CRagdollProp *pRagdoll = dynamic_cast<CRagdollProp *>( luaL_checkentity( L, 1 ) ) )
    pRagdoll->OPGM_StopPoseControl();
  return 0;
}

static bool OPGM_MatchEntityOutput( const char *pPattern, const char *pName ) {
  const char *pWildcard = NULL;
  const char *pWildcardMatch = NULL;
  while ( *pName ) {
    if ( *pPattern == '*' ) {
      pWildcard = ++pPattern;
      pWildcardMatch = pName;
    } else if ( *pPattern == '?' || ( *pPattern && !Q_strnicmp( pPattern, pName, 1 ) ) ) {
      ++pPattern;
      ++pName;
    } else if ( pWildcard ) {
      pPattern = pWildcard;
      pName = ++pWildcardMatch;
    } else {
      return false;
    }
  }
  while ( *pPattern == '*' )
    ++pPattern;
  return *pPattern == '\0';
}

static int OPGM_ClearAllOutputs( lua_State *L ) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  const char *pPattern = luaL_optstring( L, 2, "" );
  for ( datamap_t *pMap = pEntity->GetDataDescMap(); pMap; pMap = pMap->baseMap ) {
    for ( int i = 0; i < pMap->dataNumFields; ++i ) {
      const typedescription_t &field = pMap->dataDesc[i];
      if ( field.fieldType != FIELD_CUSTOM || !( field.flags & FTYPEDESC_OUTPUT ) )
        continue;
      const char *pName = field.externalName ? field.externalName : field.fieldName;
      if ( *pPattern && ( !pName || !OPGM_MatchEntityOutput( pPattern, pName ) ) )
        continue;
      CBaseEntityOutput *pOutput = reinterpret_cast<CBaseEntityOutput *>(
        reinterpret_cast<char *>( pEntity ) + field.fieldOffset[TD_OFFSET_NORMAL] );
      pOutput->DeleteAllElements();
    }
  }
  return 0;
}

static int CBaseEntity_RecalcHasPlayerChildBit (lua_State *L) {
  luaL_checkentity(L, 1)->RecalcHasPlayerChildBit();
  return 0;
}

static int CBaseEntity_DoesHavePlayerChild (lua_State *L) {
  luaL_checkentity(L, 1)->DoesHavePlayerChild();
  return 1;
}

static int CBaseEntity_SetNavIgnore (lua_State *L) {
  luaL_checkentity(L, 1)->SetNavIgnore(luaL_checknumber(L, 2));
  return 0;
}

static int CBaseEntity_ClearNavIgnore (lua_State *L) {
  luaL_checkentity(L, 1)->ClearNavIgnore();
  return 0;
}

static int CBaseEntity_IsNavIgnored (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsNavIgnored());
  return 1;
}

static int CBaseEntity_SetTransmitState (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->SetTransmitState(luaL_checkinteger(L, 2)));
  return 1;
}

static int CBaseEntity_GetTransmitState (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->GetTransmitState());
  return 1;
}

static int CBaseEntity_UpdateTransmitState (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->UpdateTransmitState());
  return 1;
}

static int CBaseEntity_IncrementTransmitStateOwnedCounter (lua_State *L) {
  luaL_checkentity(L, 1)->IncrementTransmitStateOwnedCounter();
  return 0;
}

static int CBaseEntity_DecrementTransmitStateOwnedCounter (lua_State *L) {
  luaL_checkentity(L, 1)->DecrementTransmitStateOwnedCounter();
  return 0;
}

static int CBaseEntity_TestPVS (lua_State *L) {
  CBaseEntity *pViewEntity = luaL_checkentity( L, 1 );
  CBasePlayer *pPlayer = ToBasePlayer( pViewEntity );
  if ( pPlayer && pPlayer->GetViewEntity() )
    pViewEntity = pPlayer->GetViewEntity();

  unsigned char pvs[MAX_MAP_CLUSTERS / 8];
  engine->GetPVSForCluster( engine->GetClusterForOrigin( pViewEntity->EyePosition() ), sizeof( pvs ), pvs );

  const Vector *pTestPoint = static_cast<const Vector *>( luaL_testudata( L, 2, "Vector" ) );
  if ( pTestPoint ) {
    lua_pushboolean( L, engine->CheckOriginInPVS( *pTestPoint, pvs, sizeof( pvs ) ) );
  } else {
    CBaseEntity *pTarget = luaL_checkentity( L, 2 );
    Vector mins, maxs;
    pTarget->GetRootMoveParent()->CollisionProp()->WorldSpaceSurroundingBounds( &mins, &maxs );
    lua_pushboolean( L, engine->CheckBoxInPVS( mins, maxs, pvs, sizeof( pvs ) ) );
  }

  return 1;
}

static int CBaseEntity_DetectInSkybox (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->DetectInSkybox());
  return 1;
}

static int CBaseEntity_GetEntitySkybox (lua_State *L) {
  lua_pushentity(L, (CBaseEntity *)luaL_checkentity(L, 1)->GetEntitySkybox());
  return 1;
}

static int CBaseEntity_PostConstructor (lua_State *L) {
  luaL_checkentity(L, 1)->PostConstructor(luaL_checkstring(L, 2));
  return 0;
}

static int CBaseEntity_PostClientActive (lua_State *L) {
  luaL_checkentity(L, 1)->PostClientActive();
  return 0;
}

static int CBaseEntity_ValidateEntityConnections (lua_State *L) {
  luaL_checkentity(L, 1)->ValidateEntityConnections();
  return 0;
}

static int CBaseEntity_PostClientMessagesSent (lua_State *L) {
  //luaL_checkentity(L, 1)->PostClientMessagesSent();
  return 0;
}

static int CBaseEntity_SetName (lua_State *L) {
  luaL_checkentity(L, 1)->SetName(MAKE_STRING( luaL_checkstring(L, 2) ));
  return 0;
}

static int CBaseEntity_GetEntityName (lua_State *L) {
  lua_pushstring(L, STRING( luaL_checkentity(L, 1)->GetEntityName()));
  return 1;
}

static int CBaseEntity_NameMatches (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->NameMatches(luaL_checkstring(L, 2)));
  return 1;
}

static int CBaseEntity_ClassMatches (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->ClassMatches(luaL_checkstring(L, 2)));
  return 1;
}

static int CBaseEntity_GetSpawnFlags (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->GetSpawnFlags());
  return 1;
}

static int CBaseEntity_AddSpawnFlags (lua_State *L) {
  luaL_checkentity(L, 1)->AddSpawnFlags(luaL_checkinteger(L, 2));
  return 0;
}

static int CBaseEntity_RemoveSpawnFlags (lua_State *L) {
  luaL_checkentity(L, 1)->RemoveSpawnFlags(luaL_checkinteger(L, 2));
  return 0;
}

static int CBaseEntity_ClearSpawnFlags (lua_State *L) {
  luaL_checkentity(L, 1)->ClearSpawnFlags();
  return 0;
}

static int CBaseEntity_HasSpawnFlags (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->HasSpawnFlags(luaL_checkinteger(L, 2)));
  return 1;
}

static int CBaseEntity_MakeDormant (lua_State *L) {
  luaL_checkentity(L, 1)->MakeDormant();
  return 0;
}

static int CBaseEntity_RemoveDeferred (lua_State *L) {
  luaL_checkentity(L, 1)->RemoveDeferred();
  return 0;
}

static int CBaseEntity_Input (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity(L, 1);
  const char *name = luaL_checkstring(L, 2);
  CBaseEntity *activator = lua_toentity(L, 3);
  CBaseEntity *caller = lua_toentity(L, 4);
  variant_t value;
  if (lua_type(L, 5) == LUA_TNUMBER) value.SetFloat((float)lua_tonumber(L, 5));
  else if (lua_type(L, 5) == LUA_TBOOLEAN) value.SetBool(lua_toboolean(L, 5) != 0);
  else value.SetString(AllocPooledString(luaL_optstring(L, 5, "")));
  lua_pushboolean(L, entity->AcceptInput(name, activator, caller, value, 0));
  return 1;
}

static int CBaseEntity_AcceptInput (lua_State *L) {
  variant_t emptyVariant;
  lua_pushboolean(L, luaL_checkentity(L, 1)->AcceptInput(luaL_checkstring(L, 2), lua_toentity(L, 3), lua_toentity(L, 4), emptyVariant, luaL_checkint(L, 5)));
  return 1;
}

static int CBaseEntity_GetInputDispatchEffectPosition (lua_State *L) {
  Vector pVector;
  QAngle pAngle;
  luaL_checkentity(L, 1)->GetInputDispatchEffectPosition(luaL_checkstring(L, 2), pVector, pAngle);
  lua_pushvector(L, pVector);
  lua_pushangle(L, pAngle);
  return 2;
}

static int CBaseEntity_EntityText (lua_State *L) {
  luaL_checkentity(L, 1)->EntityText(luaL_checkinteger(L, 2), luaL_checkstring(L, 3), luaL_checknumber(L, 4), luaL_checkinteger(L, 5), luaL_checkinteger(L, 6), luaL_checkinteger(L, 7), luaL_checkinteger(L, 8));
  return 0;
}

static int CBaseEntity_DrawDebugGeometryOverlays (lua_State *L) {
  luaL_checkentity(L, 1)->DrawDebugGeometryOverlays();
  return 0;
}

static int CBaseEntity_DrawDebugTextOverlays (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->DrawDebugTextOverlays());
  return 1;
}

static int CBaseEntity_DrawTimedOverlays (lua_State *L) {
  luaL_checkentity(L, 1)->DrawTimedOverlays();
  return 0;
}

static int CBaseEntity_DrawBBoxOverlay (lua_State *L) {
  luaL_checkentity(L, 1)->DrawBBoxOverlay(luaL_checknumber(L, 2));
  return 0;
}

static int CBaseEntity_DrawAbsBoxOverlay (lua_State *L) {
  luaL_checkentity(L, 1)->DrawAbsBoxOverlay();
  return 0;
}

static int CBaseEntity_DrawRBoxOverlay (lua_State *L) {
  luaL_checkentity(L, 1)->DrawRBoxOverlay();
  return 0;
}

static int CBaseEntity_SendDebugPivotOverlay (lua_State *L) {
  luaL_checkentity(L, 1)->SendDebugPivotOverlay();
  return 0;
}

static int CBaseEntity_AddTimedOverlay (lua_State *L) {
  luaL_checkentity(L, 1)->AddTimedOverlay(luaL_checkstring(L, 2), luaL_checkinteger(L, 3));
  return 0;
}

static int CBaseEntity_RequiredEdictIndex (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->RequiredEdictIndex());
  return 1;
}

static int CBaseEntity_MoveDone (lua_State *L) {
  luaL_checkentity(L, 1)->MoveDone();
  return 0;
}

static int CBaseEntity_Instance (lua_State *L) {
  lua_pushentity(L, CBaseEntity::Instance(luaL_checkinteger(L, 1)));
  return 1;
}

static int CBaseEntity_AddContext (lua_State *L) {
  luaL_checkentity(L, 1)->AddContext(luaL_checkstring(L, 2));
  return 0;
}

static int CBaseEntity_DispatchResponse (lua_State *L) {
  luaL_checkentity(L, 1)->DispatchResponse(luaL_checkstring(L, 2));
  return 0;
}

static int CBaseEntity_Classify (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->Classify());
  return 1;
}

static int CBaseEntity_DeathNotice (lua_State *L) {
  luaL_checkentity(L, 1)->DeathNotice(luaL_checkentity(L, 2));
  return 0;
}

static int CBaseEntity_ShouldAttractAutoAim (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->ShouldAttractAutoAim(luaL_checkentity(L, 2)));
  return 1;
}

static int CBaseEntity_GetAutoAimRadius (lua_State *L) {
  lua_pushnumber(L, luaL_checkentity(L, 1)->GetAutoAimRadius());
  return 1;
}

static int CBaseEntity_GetAutoAimCenter (lua_State *L) {
  lua_pushvector(L, luaL_checkentity(L, 1)->GetAutoAimCenter());
  return 1;
}

static int CBaseEntity_PassesDamageFilter (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->PassesDamageFilter(luaL_checkdamageinfo(L, 2)));
  return 1;
}

static int CBaseEntity_CanBeHitByMeleeAttack (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->CanBeHitByMeleeAttack(luaL_checkentity(L, 2)));
  return 1;
}

static int CBaseEntity_OnTakeDamage (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->OnTakeDamage(luaL_checkdamageinfo(L, 2)));
  return 1;
}

// HL2SB GMod compat: GMod spells this
//
//     Entity:TakeDamage( amount, attacker, inflictor )
//
// and that is what GMod addons actually call -- SCP-096's melee is
// `v:TakeDamage( self.Damage, self )` (init.lua:365/378/855/892).  This fork's
// binding took a CTakeDamageInfo instead, so every one of those calls raised
//
//     bad argument #2 to 'TakeDamage' (CTakeDamageInfo expected, got number)
//
// from inside the behaviour coroutine: the bot could not kill anything, and the
// raise also killed the thread that drives the rest of its AI (base_nextbot's
// BehaveUpdate drops a thread that errors).  Both spellings are accepted now.
static int CBaseEntity_TakeDamage (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);

  if ( lua_isnumber( L, 2 ) ) {
    CTakeDamageInfo info;

    CBaseEntity *pAttacker = lua_toentity( L, 3 );
    CBaseEntity *pInflictor = lua_toentity( L, 4 );

    // HL2SB: GMod callers routinely pass only two arguments -- SCP-096's melee is
    // `v:TakeDamage( self.Damage, self )` -- and a NULL inflictor is not harmless
    // downstream: CHL2MPRules::DeathNotice() dereferences it when the killer is
    // not a player, which read the vtable at +0x98 and crashed the server the
    // instant the kill landed (dumps/crash_20260916_052513).  The inflictor
    // defaults to the attacker, which is also what the kill feed then names.
    if ( pInflictor == NULL )
      pInflictor = pAttacker;

    info.SetDamage( (float)lua_tonumber( L, 2 ) );
    info.SetAttacker( pAttacker );
    info.SetInflictor( pInflictor );
    info.SetDamageType( DMG_GENERIC );

    pEntity->TakeDamage( info );
    return 0;
  }

  pEntity->TakeDamage(luaL_checkdamageinfo(L, 2));
  return 0;
}

// HL2SB GMod compat: Player:PrintMessage( type, message ).
//
// Wiki: server only; prints a message to that one player's HUD/console according
// to the HUD_PRINT* type, and answers whether it was sent.  The windgrin_npc
// nextbot prints its "no more windgrin" lines with it, and without the binding
// the raise surfaced as "attempt to call a nil value (method 'PrintMessage')".
// Registered on the entity table (the player metatable walks on to it) but it
// only accepts players, like GMod's.
static int CBaseEntity_PrintMessage (lua_State *L) {
#ifndef CLIENT_DLL
  CBasePlayer *pPlayer = luaL_checkplayer(L, 1);
  int nType = luaL_checkinteger(L, 2);
  const char *pszMessage = luaL_checkstring(L, 3);

  CRecipientFilter filter;
  filter.AddRecipient(pPlayer);
  UTIL_ClientPrintFilter(filter, nType, pszMessage);

  lua_pushboolean(L, true);
#else
  (void)L;
  lua_pushboolean(L, false);
#endif

  return 1;
}

static int CBaseEntity_TakeHealth (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->TakeHealth(luaL_checkinteger(L, 2), luaL_checkinteger(L, 3)));
  return 1;
}

// HL2SB GMod compat: Entity:TakePhysicsDamage( dmginfo ).
//
// GMod's ENT:OnTakeDamage does
//     self:TakePhysicsDamage( dmginfo )
// so that a shot/blast shoves the object around physically.  CBaseEntity has that
// behaviour (baseentity.cpp:1569) but under the engine's own name,
// VPhysicsTakeDamage(); the binding was simply never written, so GMod's stock
// sent_ball's OnTakeDamage stopped on its first line and the ball never reacted
// to being shot.
static int CBaseEntity_TakePhysicsDamage (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->VPhysicsTakeDamage(luaL_checkdamageinfo(L, 2)));
  return 1;
}

static int CBaseEntity_Event_Killed (lua_State *L) {
  luaL_checkentity(L, 1)->Event_Killed(luaL_checkdamageinfo(L, 2));
  return 0;
}

static int CBaseEntity_Event_KilledOther (lua_State *L) {
  luaL_checkentity(L, 1)->Event_KilledOther(luaL_checkentity(L, 2), luaL_checkdamageinfo(L, 3));
  return 0;
}

static int CBaseEntity_IsTriggered (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsTriggered(luaL_checkentity(L, 2)));
  return 1;
}

static int CBaseEntity_IsMoving (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsMoving());
  return 1;
}

static int CBaseEntity_IsWorld (lua_State *L) {
  if (lua_isnoneornil(L, 1)) { lua_pushboolean(L, false); return 1; }
  bool isEntity = false;
  if (lua_type(L, 1) == LUA_TUSERDATA && lua_getmetatable(L, 1)) {
    lua_pushliteral(L, "MetaID");
    lua_rawget(L, -2);
    isEntity = lua_isnumber(L, -1) && lua_tointeger(L, -1) == 9;
    lua_pop(L, 2);
  }
  if (!isEntity) return luaL_argerror(L, 1, "Entity expected");
  CBaseEntity *entity = lua_toentity(L, 1);
  lua_pushboolean(L, entity != NULL && entity->IsWorld());
  return 1;
}

static int CBaseEntity_AddPoints (lua_State *L) {
  luaL_checkentity(L, 1)->AddPoints(luaL_checkinteger(L, 2), luaL_checkboolean(L, 3));
  return 0;
}

static int CBaseEntity_AddPointsToTeam (lua_State *L) {
  luaL_checkentity(L, 1)->AddPointsToTeam(luaL_checkinteger(L, 2), luaL_checkboolean(L, 3));
  return 0;
}

static int CBaseEntity_OnControls (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->OnControls(luaL_checkentity(L, 2)));
  return 1;
}

static int CBaseEntity_HasTarget (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->HasTarget(MAKE_STRING( luaL_checkstring(L, 2) )));
  return 1;
}

static int CBaseEntity_IsNetClient (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsNetClient());
  return 1;
}

static int CBaseEntity_IsTemplate (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsTemplate());
  return 1;
}

static int CBaseEntity_IsViewable (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsViewable());
  return 1;
}

static int CBaseEntity_IsInAnyTeam (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsInAnyTeam());
  return 1;
}

static int CBaseEntity_TeamID (lua_State *L) {
  lua_pushstring(L, luaL_checkentity(L, 1)->TeamID());
  return 1;
}

static int CBaseEntity_CanStandOn (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->CanStandOn(luaL_checkentity(L, 2)));
  return 1;
}

// HL2SB GMod compat: Entity:Team() -- wiki: returns the team number of the
// team this entity is on (0 = no team).  scp0492base.lua:887 calls it from the
// zombie's behaviour.
static int CBaseEntity_Team (lua_State *L) {
  lua_pushinteger( L, luaL_checkentity(L, 1)->GetTeamNumber() );
  return 1;
}

static int CBaseEntity_VelocityPunch (lua_State *L) {
  luaL_checkentity(L, 1)->VelocityPunch(luaL_checkvector(L, 2));
  return 0;
}

static int CBaseEntity_GetNextTarget (lua_State *L) {
  lua_pushentity(L, luaL_checkentity(L, 1)->GetNextTarget());
  return 1;
}

static int CBaseEntity_Use (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity(L, 1);
  CBaseEntity *activator = luaL_checkentity(L, 2);
  extern bool HL2SB_IsEntityUserdata(lua_State *, int);
  CBaseEntity *caller = HL2SB_IsEntityUserdata(L, 3) ? lua_toentity(L, 3) : NULL;
  const int type = luaL_optint(L, 4, USE_ON);
  const float value = (float)luaL_optnumber(L, 5, 0);
  entity->Use(activator, caller ? caller : activator, (USE_TYPE)clamp(type, (int)USE_OFF, (int)USE_TOGGLE), value);
  return 0;
}

static int CBaseEntity_StartTouch (lua_State *L) {
  luaL_checkentity(L, 1)->StartTouch(luaL_checkentity(L, 2));
  return 0;
}

static int CBaseEntity_Touch (lua_State *L) {
  luaL_checkentity(L, 1)->Touch(luaL_checkentity(L, 2));
  return 0;
}

static int CBaseEntity_EndTouch (lua_State *L) {
  luaL_checkentity(L, 1)->EndTouch(luaL_checkentity(L, 2));
  return 0;
}

static int CBaseEntity_StartBlocked (lua_State *L) {
  luaL_checkentity(L, 1)->StartBlocked(luaL_checkentity(L, 2));
  return 0;
}

static int CBaseEntity_Blocked (lua_State *L) {
  luaL_checkentity(L, 1)->Blocked(luaL_checkentity(L, 2));
  return 0;
}

static int CBaseEntity_EndBlocked (lua_State *L) {
  luaL_checkentity(L, 1)->EndBlocked();
  return 0;
}

static int CBaseEntity_PhysicsTouchTriggers (lua_State *L) {
  luaL_checkentity(L, 1)->PhysicsTouchTriggers();
  return 0;
}

static int CBaseEntity_SUB_DoNothing (lua_State *L) {
  luaL_checkentity(L, 1)->SUB_DoNothing();
  return 0;
}

static int CBaseEntity_Dissolve (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity(L, 1);
  CBaseAnimating *anim = entity->GetBaseAnimating();
  if (!anim)
    return 0;

  const int type = clamp(luaL_optint(L, 2, 0), (int)ENTITY_DISSOLVE_NORMAL, (int)ENTITY_DISSOLVE_CORE);
  const int magnitude = (int)(float)luaL_optnumber(L, 3, 0);
  const Vector origin = lua_isnoneornil(L, 4) ? entity->GetAbsOrigin() : luaL_checkvector(L, 4);
  const float delay = (float)luaL_optnumber(L, 5, 0);
  anim->Dissolve(NULL, gpGlobals->curtime + delay, false, type, origin, magnitude);
  return 0;
}

static int CBaseEntity_SUB_StartFadeOut (lua_State *L) {
  luaL_checkentity(L, 1)->SUB_StartFadeOut(luaL_optnumber(L, 2, 10.0f), luaL_optboolean(L, 3, true));
  return 0;
}

static int CBaseEntity_SUB_StartFadeOutInstant (lua_State *L) {
  luaL_checkentity(L, 1)->SUB_StartFadeOutInstant();
  return 0;
}

static int CBaseEntity_SUB_FadeOut (lua_State *L) {
  luaL_checkentity(L, 1)->SUB_FadeOut();
  return 0;
}

static int CBaseEntity_SUB_Vanish (lua_State *L) {
  luaL_checkentity(L, 1)->SUB_Vanish();
  return 0;
}

static int CBaseEntity_SUB_CallUseToggle (lua_State *L) {
  luaL_checkentity(L, 1)->SUB_CallUseToggle();
  return 0;
}

static int CBaseEntity_SUB_PerformFadeOut (lua_State *L) {
  luaL_checkentity(L, 1)->SUB_PerformFadeOut();
  return 0;
}

static int CBaseEntity_SUB_AllowedToFade (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->SUB_AllowedToFade());
  return 1;
}

static int CBaseEntity_Teleport (lua_State *L) {
  luaL_checkentity(L, 1)->Teleport(&luaL_checkvector(L, 2), &luaL_checkangle(L, 3), &luaL_checkvector(L, 4));
  return 0;
}

static int CBaseEntity_ShouldToggle (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->ShouldToggle((USE_TYPE)luaL_checkinteger(L, 2), luaL_checkinteger(L, 3)));
  return 1;
}

static int CBaseEntity_Respawn (lua_State *L) {
  lua_pushentity(L, luaL_checkentity(L, 1)->Respawn());
  return 1;
}

static int CBaseEntity_TraceAttackToTriggers (lua_State *L) {
  luaL_checkentity(L, 1)->TraceAttackToTriggers(luaL_checkdamageinfo(L, 2), luaL_checkvector(L, 3), luaL_checkvector(L, 4), luaL_checkvector(L, 5));
  return 0;
}

static int CBaseEntity_Intersects (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->Intersects(luaL_checkentity(L, 2)));
  return 1;
}

static int CBaseEntity_IsLockedByMaster (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->IsLockedByMaster());
  return 1;
}

static int CBaseEntity_SetMaxHealth (lua_State *L) {
  luaL_checkentity(L, 1)->SetMaxHealth(luaL_checkinteger(L, 2));
  return 0;
}

static int CBaseEntity_DumpResponseCriteria (lua_State *L) {
  luaL_checkentity(L, 1)->DumpResponseCriteria();
  return 0;
}

static int CBaseEntity_Create (lua_State *L) {
  lua_pushentity(L, CBaseEntity::Create(luaL_checkstring(L, 1), luaL_checkvector(L, 2), luaL_checkangle(L, 3), luaL_optentity(L, 4, NULL)));
  return 1;
}

static int CBaseEntity_CreateNoSpawn (lua_State *L) {
  lua_pushentity(L, CBaseEntity::CreateNoSpawn(luaL_checkstring(L, 1), luaL_checkvector(L, 2), luaL_checkangle(L, 3), luaL_optentity(L, 4, NULL)));
  return 1;
}

static int CBaseEntity_GetDamageType (lua_State *L) {
  lua_pushinteger(L, luaL_checkentity(L, 1)->GetDamageType());
  return 1;
}

static int CBaseEntity_BodyTarget (lua_State *L) {
  lua_pushvector(L, luaL_checkentity(L, 1)->BodyTarget(luaL_checkvector(L, 2), lua_toboolean(L, 3) != 0));
  return 1;
}

static int CBaseEntity_HeadTarget (lua_State *L) {
  CBaseCombatCharacter *pCharacter = luaL_checkentity(L, 1)->MyCombatCharacterPointer();
  if (pCharacter == NULL)
    return 0;
  lua_pushvector(L, pCharacter->HeadTarget(luaL_checkvector(L, 2)));
  return 1;
}

static int CBaseEntity_GetSmoothedVelocity (lua_State *L) {
  lua_pushvector(L, luaL_checkentity(L, 1)->GetSmoothedVelocity());
  return 1;
}

static int CBaseEntity_GetVelocity (lua_State *L) {
  // GMod's Entity:GetVelocity answers ONE value (the velocity vector); the
  // angular impulse this used to push as a second return is this fork's own
  // addition.  No script in the tree or in any addon unpacks the second
  // value, but a reference script iterating the returns would see it.
  Vector vVelocity;
  AngularImpulse vAngVelocity;
  luaL_checkentity(L, 1)->GetVelocity(&vVelocity, &vAngVelocity);
  lua_pushvector(L, vVelocity);
  return 1;
}

static int CBaseEntity_GetFriction (lua_State *L) {
  lua_pushnumber(L, luaL_checkentity(L, 1)->GetFriction());
  return 1;
}

// The owning SENT embeds its manager in its save/restore data. Never
// mutate the private followers of native NPCs such as the strider.
static CBoneFollowerManager *LuaBoneFollowers (CBaseEntity *pEntity) {
  datamap_t *pFollowerMap = NULL;
  DataMapAccess((CBoneFollowerManager *)NULL, &pFollowerMap);
  for (datamap_t *pMap = pEntity->GetDataDescMap(); pMap; pMap = pMap->baseMap) {
    if (Q_strcmp(pMap->dataClassName, "CBaseScripted") &&
        Q_strcmp(pMap->dataClassName, "CLuaNPC") &&
        Q_strcmp(pMap->dataClassName, "CLuaNextBot"))
      continue;
    for (int i = 0; i < pMap->dataNumFields; ++i) {
      const typedescription_t &field = pMap->dataDesc[i];
      if (field.fieldType == FIELD_EMBEDDED && field.td == pFollowerMap && !(field.flags & FTYPEDESC_PTR))
        return (CBoneFollowerManager *)((char *)pEntity + field.fieldOffset[TD_OFFSET_NORMAL]);
    }
  }
  return NULL;
}

static int CBaseEntity_CreateBoneFollowers (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  if (pEntity->IsMarkedForDeletion())
    return 0;
  CBoneFollowerManager *pManager = LuaBoneFollowers(pEntity);
  CBaseAnimating *pAnim = pEntity->GetBaseAnimating();
  if (!pManager || pManager->GetNumBoneFollowers() || !pAnim || !pAnim->GetModelPtr())
    return 0;

  if (!lua_isnoneornil(L, 2)) {
    luaL_checktype(L, 2, LUA_TTABLE);
    CUtlVector<const char *> bones;
    lua_pushnil(L);
    while (lua_next(L, 2)) {
      if (lua_type(L, -1) == LUA_TSTRING)
        bones.AddToTail(lua_tostring(L, -1));
      lua_pop(L, 1);
    }
    if (bones.Count()) {
      for (int i = 0; i < bones.Count(); ++i)
        pManager->AddBoneFollower(pAnim, bones[i]);
      return 0;
    }
  }

  // With no whitelist use the same model metadata as prop_dynamic.
  const model_t *pModel = pAnim->GetModel();
  if (!pModel)
    return 0;
  const char *pszText = modelinfo->GetModelKeyValueText(pModel);
  if (pszText && *pszText) {
    KeyValues *pKeys = new KeyValues("");
    if (pKeys->LoadFromBuffer(modelinfo->GetModelName(pModel), pszText)) {
      KeyValues *pSection = pKeys->FindKey("bone_followers");
      for (KeyValues *pBone = pSection ? pSection->GetFirstSubKey() : NULL; pBone; pBone = pBone->GetNextKey())
        pManager->AddBoneFollower(pAnim, pBone->GetString());
    }
    pKeys->deleteThis();
  }
  if (!pManager->GetNumBoneFollowers()) {
    vcollide_t *pCollide = modelinfo->GetVCollide(pAnim->GetModelIndex());
    if (pCollide && pCollide->solidCount > 1 && pCollide->pKeyValues)
      CreateBoneFollowersFromRagdoll(pAnim, pManager, pCollide);
  }
  return 0;
}

static int CBaseEntity_GetBoneFollowers (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  CBoneFollowerManager *pManager = LuaBoneFollowers(pEntity);
  if (!pManager)
    return 0;
  int nCount = pManager->GetNumBoneFollowers();
  lua_createtable(L, nCount, 0);
  for (int i = 0; i < nCount; ++i) {
    physfollower_t *pBone = pManager->GetBoneFollower(i);
    if (!pBone)
      continue;
    lua_createtable(L, 0, 2);
    lua_pushinteger(L, pBone->boneIndex);
    lua_setfield(L, -2, "bone");
    CBaseEntity::PushLuaInstanceSafe(L, pBone->hFollower.Get());
    lua_setfield(L, -2, "follower");
    lua_rawseti(L, -2, i + 1);
  }
  return 1;
}

static int CBaseEntity_UpdateBoneFollowers (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  CBoneFollowerManager *pManager = LuaBoneFollowers(pEntity);
  CBaseAnimating *pAnim = pEntity->GetBaseAnimating();
  if (pManager && pAnim && !pEntity->IsMarkedForDeletion())
    pManager->UpdateBoneFollowers(pAnim);
  return 0;
}

static int CBaseEntity_DestroyBoneFollowers (lua_State *L) {
  CBoneFollowerManager *pManager = LuaBoneFollowers(luaL_checkentity(L, 1));
  if (pManager)
    pManager->DestroyBoneFollowers();
  return 0;
}

static int CBaseEntity_Visible (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  lua_pushboolean(L, pEntity->FVisible(luaL_checkentity(L, 2), MASK_BLOCKLOS));
  return 1;
}

static int CBaseEntity_VisibleVec (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity(L, 1);
  lua_pushboolean(L, pEntity->FVisible(luaL_checkvector(L, 2), MASK_BLOCKLOS));
  return 1;
}

static int CBaseEntity_FVisible (lua_State *L) {
  if (lua_isuserdata(L, 2) && luaL_checkudata(L, 2, "Vector"))
	lua_pushboolean(L, luaL_checkentity(L, 1)->FVisible(luaL_checkvector(L, 2), luaL_optinteger(L, 3, MASK_BLOCKLOS)));
  else
	lua_pushboolean(L, luaL_checkentity(L, 1)->FVisible(luaL_checkentity(L, 2), luaL_optinteger(L, 3, MASK_BLOCKLOS)));
  return 1;
}

static int CBaseEntity_GetReceivedDamageScale (lua_State *L) {
  lua_pushnumber(L, luaL_checkentity(L, 1)->GetReceivedDamageScale(luaL_checkentity(L, 2)));
  return 1;
}

static int CBaseEntity_GetGroundVelocityToApply (lua_State *L) {
  Vector vecGroundVel;
  luaL_checkentity(L, 1)->GetGroundVelocityToApply(vecGroundVel);
  lua_pushvector(L, vecGroundVel);
  return 1;
}

static int CBaseEntity_PhysicsSplash (lua_State *L) {
  lua_pushboolean(L, luaL_checkentity(L, 1)->PhysicsSplash(luaL_checkvector(L, 2), luaL_checkvector(L, 3), luaL_checknumber(L, 4), luaL_checknumber(L, 5)));
  return 1;
}

static int CBaseEntity_Splash (lua_State *L) {
  luaL_checkentity(L, 1)->Splash();
  return 0;
}

static int CBaseEntity_ClearSolidFlags (lua_State *L) {
  luaL_checkentity(L, 1)->ClearSolidFlags();
  return 0;
}

static int CBaseEntity_SetElasticity (lua_State *L) {
  CBaseEntity *pEntity = luaL_checkentity( L, 1 );
  const float flElasticity = (float)luaL_checknumber( L, 2 );
  if ( IsFinite( flElasticity ) )
    pEntity->SetElasticity( flElasticity );
  return 0;
}

static int CBaseEntity_SetShadowCastDistance (lua_State *L) {
  if (!lua_isnoneornil(L, 3))
	luaL_checkentity(L, 1)->SetShadowCastDistance(luaL_checknumber(L, 2), luaL_checknumber(L, 3));
  else
	luaL_checkentity(L, 1)->SetShadowCastDistance(luaL_checknumber(L, 2));
  return 0;
}

static int CBaseEntity_GetLocalTime (lua_State *L) {
  lua_pushnumber(L, luaL_checkentity(L, 1)->GetLocalTime());
  return 1;
}

static int CBaseEntity_IncrementLocalTime (lua_State *L) {
  luaL_checkentity(L, 1)->IncrementLocalTime(luaL_checknumber(L, 2));
  return 0;
}

static int CBaseEntity_GetMoveDoneTime (lua_State *L) {
  lua_pushnumber(L, luaL_checkentity(L, 1)->GetMoveDoneTime());
  return 1;
}

static int CBaseEntity_SetMoveDoneTime (lua_State *L) {
  luaL_checkentity(L, 1)->SetMoveDoneTime(luaL_checknumber(L, 2));
  return 0;
}

static int CBaseEntity_GetSoundEmissionOrigin (lua_State *L) {
  lua_pushvector(L, luaL_checkentity(L, 1)->GetSoundEmissionOrigin());
  return 1;
}

static int CBaseEntity_IsItem (lua_State *L) {
  CItem *pItem = dynamic_cast<CItem *>(luaL_checkentity(L, 1));

  if( pItem )
  {
    lua_pushboolean(L, true);
  }
  else
  {
    lua_pushboolean(L, false);
  }
  return 1;
}

// HL2SB: bound how deep the EntityFireBullets hook pair may re-enter itself.
// A hook that fires bullets re-enters CBaseEntity::FireBullets, which runs the
// hooks again - the same unbounded native+Lua stack growth that the FireBullets
// callback guard covers.
static int  s_nLuaFireBulletsHookDepth = 0;
static bool s_bLuaFireBulletsHookDepthWarned = false;
static const int kMaxLuaFireBulletsHookDepth = 8;

class CHL2SB_LuaFireBulletsHookDepthGuard
{
public:
  CHL2SB_LuaFireBulletsHookDepthGuard() { ++s_nLuaFireBulletsHookDepth; }
  ~CHL2SB_LuaFireBulletsHookDepthGuard()
  {
    if ( --s_nLuaFireBulletsHookDepth <= 0 )
    {
      s_nLuaFireBulletsHookDepth = 0;
      s_bLuaFireBulletsHookDepthWarned = false;
    }
  }
};

static bool HL2SB_LuaFireBulletsHookDepthExceeded()
{
  if ( s_nLuaFireBulletsHookDepth < kMaxLuaFireBulletsHookDepth )
    return false;

  if ( !s_bLuaFireBulletsHookDepthWarned )
  {
    s_bLuaFireBulletsHookDepthWarned = true;
    luasrc_LuaWarnMsgF( "[HL2SB] EntityFireBullets hook recursion limit (%d) reached - nested hooks are skipped\n",
      kMaxLuaFireBulletsHookDepth );
  }
  return true;
}

// HL2SB GMod compat (2026-10-03): hook.Run( "EntityFireBullets", ent, bullet )
// fired from CBaseEntity::FireBullets before the shot goes out.  GMod's hook
// may return a modified bullet table which replaces the shot; nothing in this
// fork's addon set uses that half - the consumer here (the portalgun's
// bullet-through-portal relay) only reads Num/Src/Dir and fires its own relay
// bullets - so the return value is currently observed and dropped.
bool HL2SB_LuaEntityFireBullets( CBaseEntity *pShooter, const FireBulletsInfo_t &info )
{
  if ( L == NULL )
    return false;

  if ( HL2SB_LuaFireBulletsHookDepthExceeded() )
    return false;

  CHL2SB_LuaFireBulletsHookDepthGuard luaFireBulletsHookDepthGuard;

  BEGIN_LUA_CALL_HOOK( "EntityFireBullets" );
    if ( pShooter && pShooter->IsPlayer() ) CBaseEntity::PushLuaInstanceSafe( L, pShooter );
    else lua_pushentity( L, pShooter );
    lua_newtable( L );
    lua_pushinteger( L, info.m_iShots );            lua_setfield( L, -2, "Num" );
    lua_pushvector( L, info.m_vecSrc );             lua_setfield( L, -2, "Src" );
    lua_pushvector( L, info.m_vecDirShooting );     lua_setfield( L, -2, "Dir" );
    lua_pushnumber( L, info.m_flDistance );         lua_setfield( L, -2, "Distance" );
    lua_pushnumber( L, info.m_flDamage );           lua_setfield( L, -2, "Damage" );
    lua_pushnumber( L, info.m_flDamageForceScale ); lua_setfield( L, -2, "Force" );
    if ( info.m_pAttacker && info.m_pAttacker->IsPlayer() ) CBaseEntity::PushLuaInstanceSafe( L, info.m_pAttacker );
    else lua_pushentity( L, info.m_pAttacker );
    lua_setfield( L, -2, "Attacker" );
    lua_pushentity( L, info.m_pAdditionalIgnoreEnt ); lua_setfield( L, -2, "IgnoreEntity" );
    lua_pushinteger( L, info.m_iAmmoType );         lua_setfield( L, -2, "AmmoType" );
  END_LUA_CALL_HOOK( 2, 1 );
  lua_pop( L, 1 );
  return true;
}


// HL2SB GMod compat (2026-10-13): hook.Run( "PostEntityFireBullets", ent, bullet )
// - the "after" half of GMod's bullet-hook pair (EntityFireBullets is the
// "before").  Fired from the tail of CBaseEntity::FireBullets.  Same bullet
// table as EntityFireBullets.
void HL2SB_LuaPostEntityFireBullets( CBaseEntity *pShooter, const FireBulletsInfo_t &info )
{
  if ( L == NULL )
    return;

  if ( HL2SB_LuaFireBulletsHookDepthExceeded() )
    return;

  CHL2SB_LuaFireBulletsHookDepthGuard luaFireBulletsHookDepthGuard;

  BEGIN_LUA_CALL_HOOK( "PostEntityFireBullets" );
    if ( pShooter && pShooter->IsPlayer() ) CBaseEntity::PushLuaInstanceSafe( L, pShooter );
    else lua_pushentity( L, pShooter );
    lua_newtable( L );
    lua_pushinteger( L, info.m_iShots );            lua_setfield( L, -2, "Num" );
    lua_pushvector( L, info.m_vecSrc );             lua_setfield( L, -2, "Src" );
    lua_pushvector( L, info.m_vecDirShooting );     lua_setfield( L, -2, "Dir" );
    lua_pushnumber( L, info.m_flDistance );         lua_setfield( L, -2, "Distance" );
    lua_pushnumber( L, info.m_flDamage );           lua_setfield( L, -2, "Damage" );
    lua_pushnumber( L, info.m_flDamageForceScale ); lua_setfield( L, -2, "Force" );
    if ( info.m_pAttacker && info.m_pAttacker->IsPlayer() ) CBaseEntity::PushLuaInstanceSafe( L, info.m_pAttacker );
    else lua_pushentity( L, info.m_pAttacker );
    lua_setfield( L, -2, "Attacker" );
    lua_pushentity( L, info.m_pAdditionalIgnoreEnt ); lua_setfield( L, -2, "IgnoreEntity" );
    lua_pushinteger( L, info.m_iAmmoType );         lua_setfield( L, -2, "AmmoType" );
  END_LUA_CALL_HOOK( 2, 0 );
}


// HL2SB GMod compat (2026-10-13): hook.Run( "PlayerDroppedWeapon", ply, weapon )
// - fired from CBaseCombatWeapon::Drop with the previous owner.
void HL2SB_LuaPlayerDroppedWeapon( CBasePlayer *pPlayer, CBaseCombatWeapon *pWeapon )
{
  if ( L == NULL || pPlayer == NULL )
    return;

  BEGIN_LUA_CALL_HOOK( "PlayerDroppedWeapon" );
    lua_pushplayer( L, pPlayer );
    lua_pushweapon( L, pWeapon );
  END_LUA_CALL_HOOK( 2, 0 );
}


// HL2SB GMod compat (2026-10-13): hook.Run( "PlayerAmmoChanged", ply, type, old,
// new ) - fired when the count actually changed (the old != new gate is GMod's).
void HL2SB_LuaPlayerAmmoChanged( CBasePlayer *pPlayer, int iAmmoType, int iOld, int iNew )
{
  if ( L == NULL || pPlayer == NULL || iOld == iNew )
    return;

  BEGIN_LUA_CALL_HOOK( "PlayerAmmoChanged" );
    lua_pushplayer( L, pPlayer );
    lua_pushinteger( L, iAmmoType );
    lua_pushinteger( L, iOld );
    lua_pushinteger( L, iNew );
  END_LUA_CALL_HOOK( 4, 0 );
}


// HL2SB GMod compat (2026-10-13): hook.Run( "PlayerSwitchWeapon", ply, old, new )
// - a truthy answer vetoes the switch (GMod).  Fired from Weapon_Switch.
bool HL2SB_LuaPlayerSwitchWeapon( CBasePlayer *pPlayer, CBaseCombatWeapon *pOld, CBaseCombatWeapon *pNew )
{
  if ( L == NULL || pPlayer == NULL )
    return false;

  bool bVeto = false;

  BEGIN_LUA_CALL_HOOK( "PlayerSwitchWeapon" );
    lua_pushplayer( L, pPlayer );
    if ( pOld != NULL ) lua_pushweapon( L, pOld ); else lua_pushnil( L );
    if ( pNew != NULL ) lua_pushweapon( L, pNew ); else lua_pushnil( L );
  END_LUA_CALL_HOOK( 3, 1 );

  if ( lua_isboolean( L, -1 ) )
    bVeto = ( lua_toboolean( L, -1 ) != 0 );
  lua_pop( L, 1 );

  return bVeto;
}


// HL2SB GMod compat (2026-10-13): the gravity-gun hook family.  GMod fires
// these from the physcannon pickup / punt / release paths; a truthy return from
// PickupAllowed / Punt vetoes the action (GMod).
bool HL2SB_LuaGravGunPickupAllowed( CBasePlayer *pPlayer, CBaseEntity *pEnt )
{
  if ( L == NULL || pPlayer == NULL )
    return false;

  bool bVeto = false;

  BEGIN_LUA_CALL_HOOK( "GravGunPickupAllowed" );
    lua_pushplayer( L, pPlayer );
    lua_pushentity( L, pEnt );
  END_LUA_CALL_HOOK( 2, 1 );

  if ( lua_isboolean( L, -1 ) )
    bVeto = ( lua_toboolean( L, -1 ) == 0 );	// GMod: return false to refuse
  lua_pop( L, 1 );

  return bVeto;
}


// HL2SB GMod compat (2026-10-13): a truthy answer vetoes the punt (GMod).
bool HL2SB_LuaGravGunPunt( CBasePlayer *pPlayer, CBaseEntity *pEnt )
{
  if ( L == NULL || pPlayer == NULL )
    return false;

  bool bVeto = false;

  BEGIN_LUA_CALL_HOOK( "GravGunPunt" );
    lua_pushplayer( L, pPlayer );
    lua_pushentity( L, pEnt );
  END_LUA_CALL_HOOK( 2, 1 );

  if ( lua_isboolean( L, -1 ) )
    bVeto = ( lua_toboolean( L, -1 ) == 0 );	// GMod: return false to refuse the punt
  lua_pop( L, 1 );

  return bVeto;
}


void HL2SB_LuaGravGunOnPickedUp( CBasePlayer *pPlayer, CBaseEntity *pEnt )
{
  if ( L == NULL || pPlayer == NULL )
    return;

  BEGIN_LUA_CALL_HOOK( "GravGunOnPickedUp" );
    lua_pushplayer( L, pPlayer );
    lua_pushentity( L, pEnt );
  END_LUA_CALL_HOOK( 2, 0 );
}


void HL2SB_LuaGravGunOnDropped( CBasePlayer *pPlayer, CBaseEntity *pEnt )
{
  if ( L == NULL || pPlayer == NULL )
    return;

  BEGIN_LUA_CALL_HOOK( "GravGunOnDropped" );
    lua_pushplayer( L, pPlayer );
    lua_pushentity( L, pEnt );
  END_LUA_CALL_HOOK( 2, 0 );
}


// HL2SB GMod compat (2026-10-03): hook.Run( "SetupPlayerVisibility", ply, viewEnt )
// fired from CServerGameClients::ClientSetupVisibility before the player's PVS
// is committed.  Addons call AddOriginToPVS() inside it to widen what
// transmits (the portalgun keeps the far portal networked through the near
// one's view).
void HL2SB_LuaSetupPlayerVisibility( CBasePlayer *pPlayer, CBaseEntity *pViewEntity )
{
  if ( L == NULL )
    return;

  BEGIN_LUA_CALL_HOOK( "SetupPlayerVisibility" );
    lua_pushplayer( L, pPlayer );
    if ( pViewEntity != NULL )
      lua_pushentity( L, pViewEntity );
    else
      lua_pushnil( L );
  END_LUA_CALL_HOOK( 2, 0 );
}


static const luaL_Reg CBaseEntitymeta[] = {
  {"RemoveInternalConstraint", OPGM_RemoveInternalConstraint},
  {"EnableConstraints", OPGM_EnableConstraints},
  {"ClearAllOutputs", OPGM_ClearAllOutputs},
  {"GetConstrainedEntities", OPGM_GetConstrainedEntities},
  {"GetConstrainedPhysObjects", OPGM_GetConstrainedPhysObjects},
  {"IsLagCompensated", OPGM_EntityIsLagCompensated},
  {"SetLagCompensated", OPGM_EntitySetLagCompensated},
  {"SetRagdollBuildFunction", OPGM_SetRagdollBuildFunction},
  {"SetRagdollPos", OPGM_SetRagdollPos},
  {"SetRagdollAng", OPGM_SetRagdollAng},
  {"RagdollSolve", OPGM_RagdollSolve},
  {"RagdollUpdatePhysics", OPGM_RagdollUpdatePhysics},
  {"RagdollStopControlling", OPGM_RagdollStopControlling},
  {"RecalcHasPlayerChildBit", CBaseEntity_RecalcHasPlayerChildBit},
  {"DoesHavePlayerChild", CBaseEntity_DoesHavePlayerChild},
  {"SetNavIgnore", CBaseEntity_SetNavIgnore},
  {"ClearNavIgnore", CBaseEntity_ClearNavIgnore},
  {"IsNavIgnored", CBaseEntity_IsNavIgnored},
  {"SetTransmitState", CBaseEntity_SetTransmitState},
  {"GetTransmitState", CBaseEntity_GetTransmitState},
  {"UpdateTransmitState", CBaseEntity_UpdateTransmitState},
  {"IncrementTransmitStateOwnedCounter", CBaseEntity_IncrementTransmitStateOwnedCounter},
  {"DecrementTransmitStateOwnedCounter", CBaseEntity_DecrementTransmitStateOwnedCounter},
  {"TestPVS", CBaseEntity_TestPVS},
  {"DetectInSkybox", CBaseEntity_DetectInSkybox},
  {"GetEntitySkybox", CBaseEntity_GetEntitySkybox},
  {"PostConstructor", CBaseEntity_PostConstructor},
  {"PostClientActive", CBaseEntity_PostClientActive},
  {"ValidateEntityConnections", CBaseEntity_ValidateEntityConnections},
  {"PostClientMessagesSent", CBaseEntity_PostClientMessagesSent},
  {"SetName", CBaseEntity_SetName},
  {"GetEntityName", CBaseEntity_GetEntityName},
  {"NameMatches", CBaseEntity_NameMatches},
  {"ClassMatches", CBaseEntity_ClassMatches},
  {"GetSpawnFlags", CBaseEntity_GetSpawnFlags},
  {"AddSpawnFlags", CBaseEntity_AddSpawnFlags},
  {"RemoveSpawnFlags", CBaseEntity_RemoveSpawnFlags},
  {"ClearSpawnFlags", CBaseEntity_ClearSpawnFlags},
  {"HasSpawnFlags", CBaseEntity_HasSpawnFlags},
  {"MakeDormant", CBaseEntity_MakeDormant},
  {"RemoveDeferred", CBaseEntity_RemoveDeferred},
  {"Input", CBaseEntity_Input},
  {"AcceptInput", CBaseEntity_AcceptInput},
  // HL2SB GMod compat: Player:PrintMessage( type, message ) (see the definition).
  {"PrintMessage", CBaseEntity_PrintMessage},
  {"GetInputDispatchEffectPosition", CBaseEntity_GetInputDispatchEffectPosition},
  {"EntityText", CBaseEntity_EntityText},
  {"DrawDebugGeometryOverlays", CBaseEntity_DrawDebugGeometryOverlays},
  {"DrawDebugTextOverlays", CBaseEntity_DrawDebugTextOverlays},
  {"DrawTimedOverlays", CBaseEntity_DrawTimedOverlays},
  {"DrawBBoxOverlay", CBaseEntity_DrawBBoxOverlay},
  {"DrawAbsBoxOverlay", CBaseEntity_DrawAbsBoxOverlay},
  {"DrawRBoxOverlay", CBaseEntity_DrawRBoxOverlay},
  {"SendDebugPivotOverlay", CBaseEntity_SendDebugPivotOverlay},
  {"AddTimedOverlay", CBaseEntity_AddTimedOverlay},
  {"RequiredEdictIndex", CBaseEntity_RequiredEdictIndex},
  {"MoveDone", CBaseEntity_MoveDone},
  {"Instance", CBaseEntity_Instance},
  {"AddContext", CBaseEntity_AddContext},
  {"DispatchResponse", CBaseEntity_DispatchResponse},
  {"Classify", CBaseEntity_Classify},
  {"DeathNotice", CBaseEntity_DeathNotice},
  {"ShouldAttractAutoAim", CBaseEntity_ShouldAttractAutoAim},
  {"GetAutoAimRadius", CBaseEntity_GetAutoAimRadius},
  {"GetAutoAimCenter", CBaseEntity_GetAutoAimCenter},
  {"PassesDamageFilter", CBaseEntity_PassesDamageFilter},
  {"CanBeHitByMeleeAttack", CBaseEntity_CanBeHitByMeleeAttack},
  {"OnTakeDamage", CBaseEntity_OnTakeDamage},
  {"TakeDamage", CBaseEntity_TakeDamage},
  {"TakeHealth", CBaseEntity_TakeHealth},
  {"TakePhysicsDamage", CBaseEntity_TakePhysicsDamage},
  {"Event_Killed", CBaseEntity_Event_Killed},
  {"Event_KilledOther", CBaseEntity_Event_KilledOther},
  {"IsTriggered", CBaseEntity_IsTriggered},
  {"IsMoving", CBaseEntity_IsMoving},
  {"IsWorld", CBaseEntity_IsWorld},
  {"AddPoints", CBaseEntity_AddPoints},
  {"AddPointsToTeam", CBaseEntity_AddPointsToTeam},
  {"OnControls", CBaseEntity_OnControls},
  {"HasTarget", CBaseEntity_HasTarget},
  {"IsNetClient", CBaseEntity_IsNetClient},
  {"IsTemplate", CBaseEntity_IsTemplate},
  {"IsViewable", CBaseEntity_IsViewable},
  {"IsInAnyTeam", CBaseEntity_IsInAnyTeam},
  {"TeamID", CBaseEntity_TeamID},
  {"CanStandOn", CBaseEntity_CanStandOn},
  {"Team", CBaseEntity_Team},
  {"VelocityPunch", CBaseEntity_VelocityPunch},
  {"GetNextTarget", CBaseEntity_GetNextTarget},
  {"Use", CBaseEntity_Use},
  {"StartTouch", CBaseEntity_StartTouch},
  {"Touch", CBaseEntity_Touch},
  {"EndTouch", CBaseEntity_EndTouch},
  {"StartBlocked", CBaseEntity_StartBlocked},
  {"Blocked", CBaseEntity_Blocked},
  {"EndBlocked", CBaseEntity_EndBlocked},
  {"PhysicsTouchTriggers", CBaseEntity_PhysicsTouchTriggers},
  {"SUB_DoNothing", CBaseEntity_SUB_DoNothing},
  {"Dissolve", CBaseEntity_Dissolve},
  {"SUB_StartFadeOut", CBaseEntity_SUB_StartFadeOut},
  {"SUB_StartFadeOutInstant", CBaseEntity_SUB_StartFadeOutInstant},
  {"SUB_FadeOut", CBaseEntity_SUB_FadeOut},
  {"SUB_Vanish", CBaseEntity_SUB_Vanish},
  {"SUB_CallUseToggle", CBaseEntity_SUB_CallUseToggle},
  {"SUB_PerformFadeOut", CBaseEntity_SUB_PerformFadeOut},
  {"SUB_AllowedToFade", CBaseEntity_SUB_AllowedToFade},
  {"Teleport", CBaseEntity_Teleport},
  {"ShouldToggle", CBaseEntity_ShouldToggle},
  {"Respawn", CBaseEntity_Respawn},
  {"TraceAttackToTriggers", CBaseEntity_TraceAttackToTriggers},
  {"Intersects", CBaseEntity_Intersects},
  {"IsLockedByMaster", CBaseEntity_IsLockedByMaster},
  {"SetMaxHealth", CBaseEntity_SetMaxHealth},
  {"DumpResponseCriteria", CBaseEntity_DumpResponseCriteria},
  {"Create", CBaseEntity_Create},
  {"CreateNoSpawn", CBaseEntity_CreateNoSpawn},
  {"GetDamageType", CBaseEntity_GetDamageType},
  {"BodyTarget", CBaseEntity_BodyTarget},
  {"HeadTarget", CBaseEntity_HeadTarget},
  {"GetSmoothedVelocity", CBaseEntity_GetSmoothedVelocity},
  {"GetVelocity", CBaseEntity_GetVelocity},
  {"GetFriction", CBaseEntity_GetFriction},
  {"CreateBoneFollowers", CBaseEntity_CreateBoneFollowers},
  {"GetBoneFollowers", CBaseEntity_GetBoneFollowers},
  {"UpdateBoneFollowers", CBaseEntity_UpdateBoneFollowers},
  {"DestroyBoneFollowers", CBaseEntity_DestroyBoneFollowers},
  {"Visible", CBaseEntity_Visible},
  {"VisibleVec", CBaseEntity_VisibleVec},
  {"FVisible", CBaseEntity_FVisible},
  {"GetReceivedDamageScale", CBaseEntity_GetReceivedDamageScale},
  {"GetGroundVelocityToApply", CBaseEntity_GetGroundVelocityToApply},
  {"PhysicsSplash", CBaseEntity_PhysicsSplash},
  {"Splash", CBaseEntity_Splash},
  {"ClearSolidFlags", CBaseEntity_ClearSolidFlags},
  {"SetElasticity", CBaseEntity_SetElasticity},
  {"SetShadowCastDistance", CBaseEntity_SetShadowCastDistance},
  {"GetLocalTime", CBaseEntity_GetLocalTime},
  {"IncrementLocalTime", CBaseEntity_IncrementLocalTime},
  {"GetMoveDoneTime", CBaseEntity_GetMoveDoneTime},
  {"SetMoveDoneTime", CBaseEntity_SetMoveDoneTime},
  {"GetSoundEmissionOrigin", CBaseEntity_GetSoundEmissionOrigin},
  {"IsItem", CBaseEntity_IsItem},
  {NULL, NULL}
};


/*
** Open CBaseEntity object
*/
LUALIB_API int luaopen_CBaseEntity (lua_State *L) {
  luaL_getmetatable(L, "CBaseEntity");
  if (lua_isnoneornil(L, -1)) {
    lua_pop(L, 1);
    luaL_newmetatable(L, "CBaseEntity");
  }
  luaL_register(L, NULL, CBaseEntitymeta);
  return 1;
}

