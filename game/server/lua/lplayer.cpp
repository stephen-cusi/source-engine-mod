//===== Copyright © 1996-2005, Valve Corporation, All rights reserved. ======//
//
// Purpose: Functions dealing with the player.
//
//===========================================================================//

#define lplayer_cpp

#include "cbase.h"
#include <float.h>
#include <limits.h>
#include "luamanager.h"
#include "lbasecombatweapon_shared.h"
#include "lbaseentity_shared.h"
#include "lbaseplayer_shared.h"
#include "baseviewmodel_shared.h"
#include "ltakedamageinfo.h"
#include "mathlib/lvector.h"
#include "entitylist.h"
#include "ammodef.h"
#include "hl2sb_pickupnotice.h"	// Player:SetSuppressPickupNotices
#include "convar.h"
#include "hl2mp_player.h"
#include "hl2mp_gamerules.h"
#include "inetchannelinfo.h"
#include "player_pickup.h"
#include "opgm_iplayerlicense.h"
#include "engine/opgm_playerconsolecommand.h"
#include "tier1/KeyValues.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

void Host_Say( edict_t *pEdict, const CCommand &args, bool teamonly );
extern IOPGMPlayerLicense *g_pOPGMPlayerLicense;
const char *OPGM_GetActiveLuaBranch();
bool HL2SB_IsEntityUserdata( lua_State *L, int index );

static int OPGM_CheckPlayerInt( lua_State *L, int iArg )
{
  const lua_Number flValue = luaL_checknumber( L, iArg );
  if ( !( flValue >= INT_MIN && flValue <= INT_MAX ) )
    luaL_argerror( L, iArg, "number is outside the signed integer range" );

  return (int)flValue;
}

static float OPGM_CheckPlayerFloat( lua_State *L, int iArg )
{
  const lua_Number flValue = luaL_checknumber( L, iArg );
  if ( !( flValue >= -FLT_MAX && flValue <= FLT_MAX ) )
    luaL_argerror( L, iArg, "number is outside the finite float range" );

  return (float)flValue;
}

//-----------------------------------------------------------------------------
// Purpose: HL2SB - player.GetAll()
//
// Returns the connected players in client-slot order.
//-----------------------------------------------------------------------------
static int CBasePlayer_GetAll (lua_State *L) {
  lua_createtable( L, gpGlobals->maxClients, 0 );
  int i = 0;
  for ( int index = 1; index <= gpGlobals->maxClients; ++index )
  {
    CBasePlayer *pPlayer = UTIL_PlayerByIndex( index );
    if ( !pPlayer || pPlayer->IsMarkedForDeletion() || !pPlayer->IsConnected() )
      continue;

    lua_pushplayer( L, pPlayer );
    lua_rawseti( L, -2, ++i );
  }
  return 1;
}

static int CBasePlayer_GetHumans (lua_State *L) {
  lua_newtable( L );
  int n = 0;
  for ( int index = 1; index <= gpGlobals->maxClients; ++index ) {
    CBasePlayer *player = UTIL_PlayerByIndex( index );
    if ( !player || player->IsMarkedForDeletion() || player->IsFakeClient() ) continue;
    lua_pushinteger( L, ++n );
    lua_pushplayer( L, player );
    lua_rawset( L, -3 );
  }
  return 1;
}

static int CBasePlayer_GetBots (lua_State *L) {
  lua_newtable( L );
  int n = 0;
  for ( int index = 1; index <= gpGlobals->maxClients; ++index ) {
    CBasePlayer *player = UTIL_PlayerByIndex( index );
    if ( !player || player->IsMarkedForDeletion() || !player->IsBot() ) continue;
    lua_pushinteger( L, ++n );
    lua_pushplayer( L, player );
    lua_rawset( L, -3 );
  }
  return 1;
}

//-----------------------------------------------------------------------------
// Purpose: HL2SB - player:UniqueID()
//
// Returns a stable per-player key (the engine user ID) so undo stacks and
// other per-player tables can be keyed like GMod's ply:UniqueID().
//-----------------------------------------------------------------------------
static int CBasePlayer_UniqueID (lua_State *L) {
  lua_pushinteger( L, luaL_checkplayer( L, 1 )->GetUserID() );
  return 1;
}

//-----------------------------------------------------------------------------
// HL2SB GMod compat: Player:ChatPrint( message ) -- "Prints a string to the
// chatbox of the client" (wiki).  GMod addons announce things per-player
// through it; scp049's infection broadcast sits on line 232 right before the
// zombie spawn, so without the server binding the whole kill->infect path
// aborted there.  The client realm has the binding (lc_chat.cpp); the server
// answers through the same usermessage GMod's own C++ uses
// (ClientPrint + HUD_PRINTTALK, util.cpp:1281).
//-----------------------------------------------------------------------------
static int CBasePlayer_ChatPrint (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer( L, 1 );
  const char *pszMessage = luaL_checkstring( L, 2 );

  ClientPrint( pPlayer, HUD_PRINTTALK, pszMessage );
  return 0;
}

static int CBasePlayer_GiveAmmo (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer(L, 1);
  const int nAmount = OPGM_CheckPlayerInt(L, 2);

  // GMod gives nothing and returns no value when the amount is not positive:
  // the reference binding bails out before it reads the ammo type or hidePopup.
  if ( nAmount <= 0 )
    return 0;

  // HL2SB GMod compat (2026-09-25): GMod's GiveAmmo pops the pickup HUD
  // notification unless hidePopup is set (wiki Player:GiveAmmo, 3rd argument);
  // the notification itself is the CLIENT realm hook GM:HUDAmmoPickedUp
  // (base gamemode cl_hudpickup.lua draws it).  Relay the name across a user
  // message and let the client raise the shared hook.
  const char *pszAmmoName = NULL;
  const bool bHidePopup = luaL_optboolean(L, 4, false);
  int nGiven = 0;

  switch(lua_type(L, 3)) {
    case LUA_TNUMBER: {
      const int iAmmoId = OPGM_CheckPlayerInt(L, 3);
      nGiven = pPlayer->GiveAmmo(nAmount, iAmmoId, bHidePopup);
      // HL2SB (2026-10-02): the popup is keyed on the ammo NAME, so a numeric
      // ammo ID must be resolved back through the ammo def -- the old
      // lua_isstring gate could never fire here (lua_isstring is true for
      // numbers too), leaving pszAmmoName NULL and numeric GiveAmmo calls
      // permanently silent on the HUD.  pName lives as long as the ammo def.
      Ammo_t *pAmmo = GetAmmoDef()->GetAmmoOfIndex( iAmmoId );
      if ( pAmmo != NULL && pAmmo->pName != NULL )
        pszAmmoName = pAmmo->pName;
      break;
    }
    case LUA_TSTRING:
      pszAmmoName = luaL_checkstring(L, 3);
      nGiven = pPlayer->GiveAmmo(nAmount, pszAmmoName, bHidePopup);
      break;
    default:
      nGiven = pPlayer->GiveAmmo(nAmount, OPGM_CheckPlayerInt(L, 3), bHidePopup);
      break;
  }

#ifndef CLIENT_DLL
  if ( !bHidePopup && nGiven > 0 && pszAmmoName != NULL &&
       pszAmmoName[ 0 ] != '\0' ) {
    CSingleUserRecipientFilter filter( pPlayer );
    UserMessageBegin( filter, "HL2SB_AMMO" );
      WRITE_STRING( pszAmmoName );
      WRITE_SHORT( ( short )nGiven );
    MessageEnd();
  }
#endif

  // The reference binding returns the amount given as a Lua number.
  lua_pushnumber(L, (lua_Number)nGiven);
  return 1;
}

static int CBasePlayer_SetBodyPitch (lua_State *L) {
  luaL_checkplayer(L, 1)->SetBodyPitch(luaL_checknumber(L, 2));
  return 0;
}

static int CBasePlayer_CreateViewModel (lua_State *L) {
  luaL_checkplayer(L, 1)->CreateViewModel(luaL_optinteger(L, 2, 0));
  return 0;
}

static int CBasePlayer_HideViewModels (lua_State *L) {
  luaL_checkplayer(L, 1)->HideViewModels();
  return 0;
}

static int CBasePlayer_DestroyViewModels (lua_State *L) {
  luaL_checkplayer(L, 1)->DestroyViewModels();
  return 0;
}

static int CBasePlayer_RequiredEdictIndex (lua_State *L) {
  lua_pushinteger(L, luaL_checkplayer(L, 1)->RequiredEdictIndex());
  return 1;
}

static int CBasePlayer_LockPlayerInPlace (lua_State *L) {
  luaL_checkplayer(L, 1)->LockPlayerInPlace();
  return 0;
}

static int CBasePlayer_UnlockPlayer (lua_State *L) {
  luaL_checkplayer(L, 1)->UnlockPlayer();
  return 0;
}

static int CBasePlayer_DrawDebugGeometryOverlays (lua_State *L) {
  luaL_checkplayer(L, 1)->DrawDebugGeometryOverlays();
  return 0;
}

static int CBasePlayer_UpdateTransmitState (lua_State *L) {
  luaL_checkplayer(L, 1)->UpdateTransmitState();
  return 0;
}

static int CBasePlayer_ForceRespawn (lua_State *L) {
  luaL_checkplayer(L, 1)->ForceRespawn();
  return 0;
}

static int CBasePlayer_InitialSpawn (lua_State *L) {
  luaL_checkplayer(L, 1)->InitialSpawn();
  return 0;
}

static int CBasePlayer_InitHUD (lua_State *L) {
  luaL_checkplayer(L, 1)->InitHUD();
  return 0;
}

static int CBasePlayer_PlayerDeathThink (lua_State *L) {
  luaL_checkplayer(L, 1)->PlayerDeathThink();
  return 0;
}

static int CBasePlayer_Jump (lua_State *L) {
  luaL_checkplayer(L, 1)->Jump();
  return 0;
}

static int CBasePlayer_Duck (lua_State *L) {
  luaL_checkplayer(L, 1)->Duck();
  return 0;
}

static int CBasePlayer_ForceSimulation (lua_State *L) {
  luaL_checkplayer(L, 1)->ForceSimulation();
  return 0;
}

static int CBasePlayer_TakeHealth (lua_State *L) {
  lua_pushinteger(L, luaL_checkplayer(L, 1)->TakeHealth(luaL_checknumber(L, 2), luaL_checkinteger(L, 3)));
  return 1;
}

static int CBasePlayer_DamageEffect (lua_State *L) {
  luaL_checkplayer(L, 1)->DamageEffect(luaL_checknumber(L, 2), luaL_checkinteger(L, 3));
  return 0;
}

static int CBasePlayer_PauseBonusProgress (lua_State *L) {
  luaL_checkplayer(L, 1)->PauseBonusProgress(luaL_optboolean(L, 2, true));
  return 0;
}

static int CBasePlayer_SetBonusProgress (lua_State *L) {
  luaL_checkplayer(L, 1)->SetBonusProgress(luaL_checkinteger(L, 2));
  return 0;
}

static int CBasePlayer_SetBonusChallenge (lua_State *L) {
  luaL_checkplayer(L, 1)->SetBonusChallenge(luaL_checkinteger(L, 2));
  return 0;
}

static int CBasePlayer_GetBonusProgress (lua_State *L) {
  lua_pushinteger(L, luaL_checkplayer(L, 1)->GetBonusProgress());
  return 1;
}

static int CBasePlayer_GetBonusChallenge (lua_State *L) {
  lua_pushinteger(L, luaL_checkplayer(L, 1)->GetBonusChallenge());
  return 1;
}

static int CBasePlayer_SnapEyeAngles (lua_State *L) {
  luaL_checkplayer(L, 1)->SnapEyeAngles(luaL_checkangle(L, 2));
  return 0;
}

static int CBasePlayer_BodyAngles (lua_State *L) {
  lua_pushangle(L, luaL_checkplayer(L, 1)->BodyAngles());
  return 1;
}

static int CBasePlayer_ShouldFadeOnDeath (lua_State *L) {
  lua_pushboolean(L, luaL_checkplayer(L, 1)->ShouldFadeOnDeath());
  return 1;
}

static int CBasePlayer_OnTakeDamage_Alive (lua_State *L) {
  lua_pushinteger(L, luaL_checkplayer(L, 1)->OnTakeDamage_Alive(luaL_checkdamageinfo(L, 2)));
  return 1;
}

static int CBasePlayer_Event_Killed (lua_State *L) {
  luaL_checkplayer(L, 1)->Event_Killed(luaL_checkdamageinfo(L, 2));
  return 0;
}

static int CBasePlayer_Event_KilledOther (lua_State *L) {
  luaL_checkplayer(L, 1)->Event_KilledOther(luaL_checkentity(L, 2), luaL_checkdamageinfo(L, 3));
  return 0;
}

static int CBasePlayer_Event_Dying (lua_State *L) {
//  luaL_checkplayer(L, 1)->Event_Dying();
  return 0;
}

static int CBasePlayer_IsNetClient (lua_State *L) {
  lua_pushboolean(L, luaL_checkplayer(L, 1)->IsNetClient());
  return 1;
}

static int CBasePlayer_IsFakeClient (lua_State *L) {
  lua_pushboolean(L, luaL_checkplayer(L, 1)->IsFakeClient());
  return 1;
}

static int CBasePlayer_GetClientIndex (lua_State *L) {
  lua_pushinteger(L, luaL_checkplayer(L, 1)->GetClientIndex());
  return 1;
}

static int CBasePlayer_SetPlayerName (lua_State *L) {
  luaL_checkplayer(L, 1)->SetPlayerName(luaL_checkstring(L, 2));
  return 0;
}

static int CBasePlayer_GetNetworkIDString (lua_State *L) {
  lua_pushstring(L, luaL_checkplayer(L, 1)->GetNetworkIDString());
  return 1;
}

static int CBasePlayer_ShowViewModel (lua_State *L) {
  luaL_checkplayer(L, 1)->ShowViewModel(luaL_checkboolean(L, 2));
  return 0;
}

static int CBasePlayer_ShowCrosshair (lua_State *L) {
  luaL_checkplayer(L, 1)->ShowCrosshair(luaL_checkboolean(L, 2));
  return 0;
}

static int CBasePlayer_PackDeadPlayerItems (lua_State *L) {
  luaL_checkplayer(L, 1)->PackDeadPlayerItems();
  return 0;
}

static int CBasePlayer_RemoveAllItems (lua_State *L) {
  luaL_checkplayer(L, 1)->RemoveAllItems(luaL_checkboolean(L, 2));
  return 0;
}

static int CBasePlayer_IsDead (lua_State *L) {
  lua_pushboolean(L, luaL_checkplayer(L, 1)->IsDead());
  return 1;
}

static int CBasePlayer_HasPhysicsFlag (lua_State *L) {
  lua_pushboolean(L, luaL_checkplayer(L, 1)->HasPhysicsFlag(luaL_checkinteger(L, 2)));
  return 1;
}

static int CBasePlayer_Weapon_CanUse (lua_State *L) {
  lua_pushboolean(L, luaL_checkplayer(L, 1)->Weapon_CanUse(luaL_checkweapon(L, 2)));
  return 1;
}

static int CBasePlayer_Weapon_Equip (lua_State *L) {
  luaL_checkplayer(L, 1)->Weapon_Equip(luaL_checkweapon(L, 2));
  return 0;
}

static int CBasePlayer_Weapon_Drop (lua_State *L) {
  luaL_checkplayer(L, 1)->Weapon_Drop(luaL_checkweapon(L, 2), &luaL_optvector(L, 3, NULL), &luaL_optvector(L, 4, NULL));
  return 0;
}

static int CBasePlayer_Weapon_DropSlot (lua_State *L) {
  luaL_checkplayer(L, 1)->Weapon_DropSlot(luaL_checkinteger(L, 2));
  return 0;
}

static int CBasePlayer_Weapon_GetLast (lua_State *L) {
  lua_pushweapon(L, luaL_checkplayer(L, 1)->Weapon_GetLast());
  return 1;
}

static int CBasePlayer_HasAnyAmmoOfType (lua_State *L) {
  lua_pushboolean(L, luaL_checkplayer(L, 1)->HasAnyAmmoOfType(luaL_checkinteger(L, 2)));
  return 1;
}

static int CBasePlayer_RumbleEffect (lua_State *L) {
  luaL_checkplayer(L, 1)->RumbleEffect(luaL_checkinteger(L, 2), luaL_checkinteger(L, 3), luaL_checkinteger(L, 4));
  return 0;
}

static int CBasePlayer_IsOnLadder (lua_State *L) {
  lua_pushboolean(L, luaL_checkplayer(L, 1)->IsOnLadder());
  return 1;
}

static int CBasePlayer_SetFlashlightEnabled (lua_State *L) {
  luaL_checkplayer(L, 1)->SetFlashlightEnabled(luaL_checkboolean(L, 2));
  return 0;
}

static int CBasePlayer_FlashlightIsOn (lua_State *L) {
  // HL2SB: GMod returns a boolean here -- a number 0 reads truthy in Lua and
  // would invert every "if not ply:FlashlightIsOn()" check addons write.
  lua_pushboolean(L, luaL_checkplayer(L, 1)->FlashlightIsOn() != 0);
  return 1;
}

static int CBasePlayer_FlashlightTurnOn (lua_State *L) {
  luaL_checkplayer(L, 1)->FlashlightTurnOn();
  return 0;
}

static int CBasePlayer_FlashlightTurnOff (lua_State *L) {
  luaL_checkplayer(L, 1)->FlashlightTurnOff();
  return 0;
}

static int CBasePlayer_Flashlight (lua_State *L) {
  // HL2SB: GMod's Player:Flashlight( bOn ) -- the named switch over the
  // engine's FlashlightTurnOn/TurnOff pair (both carry the
  // GM:PlayerSwitchFlashlight gate).  The argument decides on/off; a missing
  // argument reads false, the same branch the raw argument takes.
  CBasePlayer *pPlayer = luaL_checkplayer(L, 1);
  if (lua_toboolean(L, 2))
    pPlayer->FlashlightTurnOn();
  else
    pPlayer->FlashlightTurnOff();
  return 0;
}

static int CBasePlayer_IsIlluminatedByFlashlight (lua_State *L) {
  float flDot;
  lua_pushboolean(L, luaL_checkplayer(L, 1)->IsIlluminatedByFlashlight(luaL_checkentity(L, 2), &flDot));
  lua_pushnumber(L, flDot);
  return 2;
}

static int CBasePlayer_UpdatePlayerSound (lua_State *L) {
  luaL_checkplayer(L, 1)->UpdatePlayerSound();
  return 0;
}

static int CBasePlayer_DeathSound (lua_State *L) {
  luaL_checkplayer(L, 1)->DeathSound(luaL_checkdamageinfo(L, 2));
  return 0;
}

static int CBasePlayer_Classify (lua_State *L) {
  lua_pushinteger(L, luaL_checkplayer(L, 1)->Classify());
  return 1;
}

static int CBasePlayer_SetWeaponAnimType (lua_State *L) {
  // Huh?
  // luaL_checkplayer(L, 1)->SetWeaponAnimType(luaL_checkstring(L, 2));
  return 0;
}

static int CBasePlayer_ImpulseCommands (lua_State *L) {
  luaL_checkplayer(L, 1)->ImpulseCommands();
  return 0;
}

static int CBasePlayer_CheatImpulseCommands (lua_State *L) {
  luaL_checkplayer(L, 1)->CheatImpulseCommands(luaL_checkinteger(L, 2));
  return 0;
}

static int CBasePlayer_NotifySinglePlayerGameEnding (lua_State *L) {
  luaL_checkplayer(L, 1)->NotifySinglePlayerGameEnding();
  return 0;
}

static int CBasePlayer_IsSinglePlayerGameEnding (lua_State *L) {
  lua_pushboolean(L, luaL_checkplayer(L, 1)->IsSinglePlayerGameEnding());
  return 1;
}

static int CBasePlayer_StartObserverMode (lua_State *L) {
  lua_pushboolean(L, luaL_checkplayer(L, 1)->StartObserverMode(luaL_checkinteger(L, 2)));
  return 1;
}

static int CBasePlayer_StopObserverMode (lua_State *L) {
  luaL_checkplayer(L, 1)->StopObserverMode();
  return 0;
}

static int CBasePlayer_ModeWantsSpectatorGUI (lua_State *L) {
  lua_pushboolean(L, luaL_checkplayer(L, 1)->ModeWantsSpectatorGUI(luaL_checkinteger(L, 2)));
  return 1;
}

static int CBasePlayer_FindNextObserverTarget (lua_State *L) {
  lua_pushentity(L, luaL_checkplayer(L, 1)->FindNextObserverTarget(luaL_checkboolean(L, 2)));
  return 1;
}

static int CBasePlayer_GetNextObserverSearchStartPoint (lua_State *L) {
  lua_pushinteger(L, luaL_checkplayer(L, 1)->GetNextObserverSearchStartPoint(luaL_checkboolean(L, 2)));
  return 1;
}

static int CBasePlayer_IsValidObserverTarget (lua_State *L) {
  lua_pushboolean(L, luaL_checkplayer(L, 1)->IsValidObserverTarget(luaL_checkentity(L, 2)));
  return 1;
}

static int CBasePlayer_CheckObserverSettings (lua_State *L) {
  luaL_checkplayer(L, 1)->CheckObserverSettings();
  return 0;
}

static int CBasePlayer_JumptoPosition (lua_State *L) {
  luaL_checkplayer(L, 1)->JumptoPosition(luaL_checkvector(L, 2), luaL_checkangle(L, 3));
  return 0;
}

static int CBasePlayer_ForceObserverMode (lua_State *L) {
  luaL_checkplayer(L, 1)->ForceObserverMode(luaL_checkinteger(L, 2));
  return 0;
}

static int CBasePlayer_ValidateCurrentObserverTarget (lua_State *L) {
  luaL_checkplayer(L, 1)->ValidateCurrentObserverTarget();
  return 0;
}

static int CBasePlayer_StartReplayMode (lua_State *L) {
  lua_pushboolean(L, luaL_checkplayer(L, 1)->StartReplayMode(luaL_checknumber(L, 2), luaL_checknumber(L, 3), luaL_checkinteger(L, 4)));
  return 1;
}

static int CBasePlayer_StopReplayMode (lua_State *L) {
  luaL_checkplayer(L, 1)->StopReplayMode();
  return 0;
}

static int CBasePlayer_GetDelayTicks (lua_State *L) {
  lua_pushinteger(L, luaL_checkplayer(L, 1)->GetDelayTicks());
  return 1;
}

static int CBasePlayer_GetReplayEntity (lua_State *L) {
  lua_pushinteger(L, luaL_checkplayer(L, 1)->GetReplayEntity());
  return 1;
}

static int CBasePlayer_CreateCorpse (lua_State *L) {
  luaL_checkplayer(L, 1)->CreateCorpse();
  return 0;
}

static int CBasePlayer_EntSelectSpawnPoint (lua_State *L) {
  lua_pushentity(L, luaL_checkplayer(L, 1)->EntSelectSpawnPoint());
  return 1;
}

static int CBasePlayer_GetVehicleAnalogControlBias (lua_State *L) {
  lua_pushinteger(L, luaL_checkplayer(L, 1)->GetVehicleAnalogControlBias());
  return 1;
}

static int CBasePlayer_SetVehicleAnalogControlBias (lua_State *L) {
  luaL_checkplayer(L, 1)->SetVehicleAnalogControlBias(luaL_checkinteger(L, 2));
  return 0;
}

static int CBasePlayer_OnVehicleStart (lua_State *L) {
  luaL_checkplayer(L, 1)->OnVehicleStart();
  return 0;
}

static int CBasePlayer_GetVehicleEntity (lua_State *L) {
  lua_pushentity(L, luaL_checkplayer(L, 1)->GetVehicleEntity());
  return 1;
}

static int CBasePlayer_BumpWeapon (lua_State *L) {
  lua_pushboolean(L, luaL_checkplayer(L, 1)->BumpWeapon(luaL_checkweapon(L, 2)));
  return 1;
}

static int CBasePlayer_RemovePlayerItem (lua_State *L) {
  lua_pushboolean(L, luaL_checkplayer(L, 1)->RemovePlayerItem(luaL_checkweapon(L, 2)));
  return 1;
}

static int CBasePlayer_HasNamedPlayerItem (lua_State *L) {
  lua_pushentity(L, luaL_checkplayer(L, 1)->HasNamedPlayerItem(luaL_checkstring(L, 2)));
  return 1;
}

static int CBasePlayer_HasWeapons (lua_State *L) {
  lua_pushboolean(L, luaL_checkplayer(L, 1)->HasWeapons());
  return 1;
}

static int CBasePlayer_GiveNamedItem (lua_State *L) {
  lua_pushentity(L, luaL_checkplayer(L, 1)->GiveNamedItem(luaL_checkstring(L, 2), luaL_optinteger(L, 3, 0)));
  return 1;
}

// The Give boolean controls default ammunition, independently of item subtype.
static CUtlVector<EHANDLE> s_NoAmmoRecipients;

bool HL2SB_IsGiveAmmoSuppressed(CBaseCombatCharacter *recipient) {
  for (int i = s_NoAmmoRecipients.Count() - 1; i >= 0; --i)
    if (s_NoAmmoRecipients[i].Get() == recipient) return true;
  return false;
}

static int CBasePlayer_Give(lua_State *L) {
  CBasePlayer *player = luaL_checkplayer(L, 1);
  const char *name = luaL_checkstring(L, 2);
  const bool noAmmo = lua_toboolean(L, 3) != 0;
  if (noAmmo) s_NoAmmoRecipients.AddToTail(EHANDLE(player));
  CBaseEntity *item = player->GiveNamedItem(name, 0);
  if (noAmmo) {
    s_NoAmmoRecipients.Remove(s_NoAmmoRecipients.Count() - 1);
    CBaseCombatWeapon *weapon = item ? item->MyCombatWeaponPointer() : NULL;
    if (weapon) {
      if (weapon->Clip1() >= 0) weapon->m_iClip1 = 0;
      if (weapon->Clip2() >= 0) weapon->m_iClip2 = 0;
    }
  }
  lua_pushentity(L, item);
  return 1;
}

static int CBasePlayer_StripWeapons(lua_State *L) {
  CBasePlayer *player = luaL_checkplayer(L, 1);
  player->ClearActiveWeapon();
  for (int slot = 0; slot < MAX_WEAPONS; ++slot) {
    CBaseCombatWeapon *weapon = player->GetWeapon(slot);
    if (weapon) {
      player->Weapon_Drop(weapon, NULL, NULL);
      UTIL_Remove(weapon);
    }
  }
  return 0;
}

// HL2SB GMod compat: Player:SetSuppressPickupNotices( bool bSuppress ) --
// mutes/unmutes this player's pickup HUD toasts (the NVG addon wraps its
// weapon give/strip in it so equipping the goggles doesn't spam the HUD).
// Gate lives on the item_pickup emitters, see hl2sb_pickupnotice.h.
static int CBasePlayer_SetSuppressPickupNotices (lua_State *L) {
  HL2SB_SetPickupNoticeSuppressed( luaL_checkplayer(L, 1), lua_toboolean(L, 2) != 0 );
  return 0;
}

static int CBasePlayer_EnableControl (lua_State *L) {
  luaL_checkplayer(L, 1)->EnableControl(luaL_checkboolean(L, 2));
  return 0;
}

static int CBasePlayer_CheckTrainUpdate (lua_State *L) {
  luaL_checkplayer(L, 1)->CheckTrainUpdate();
  return 0;
}

static int CBasePlayer_EquipSuit (lua_State *L) {
  luaL_checkplayer(L, 1)->EquipSuit(luaL_optboolean(L, 2, true));
  return 0;
}

static int CBasePlayer_RemoveSuit (lua_State *L) {
  luaL_checkplayer(L, 1)->RemoveSuit();
  return 0;
}


// HL2SB GMod compat: GMod's Player:LagCompensation( bool ) - "enable/disable lag
// compensation for this player's traces".  The engine already keeps exactly that
// flag (m_bLagCompensation, game/server/player.h, set from cl_lagcompensation in
// gameinterface.cpp and read by player_lagcompensation.cpp), it just had no Lua
// binding.  weapon_fists' DealDamage() opens with
//     self.Owner:LagCompensation( true )
// and threw "attempt to call a nil value (method 'LagCompensation')" 1204 times
// in one session, which aborted the melee before its TakeDamageInfo().
static int CBasePlayer_LagCompensation (lua_State *L) {
  luaL_checkplayer(L, 1)->m_bLagCompensation = luaL_checkboolean(L, 2);
  return 0;
}

// HL2SB GMod compat: Player:SetViewEntity( ent ) / Player:GetViewEntity().
// GMod wiki (Player:SetViewEntity): "Attaches the players view to the position
// and angles of the specified entity."  CBasePlayer has had the engine half all
// along (SetViewEntity/GetViewEntity, player.cpp); only the binding was missing.
// The Nuke Pack uses it for its missile camera (Owner:SetViewEntity(rocket)).
// A nil entity detaches back to the player's own view, matching GMod.
static int CBasePlayer_SetViewEntity (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer( L, 1 );
  CBaseEntity *pViewEntity = lua_toentity( L, 2 );   // NULL = detach
  pPlayer->SetViewEntity( pViewEntity );
  return 0;
}

static int CBasePlayer_GetViewEntity (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer( L, 1 );
  CBaseEntity *pViewEntity = pPlayer->GetViewEntity();
  if ( pViewEntity )
    lua_pushentity( L, pViewEntity );
  else
    lua_pushnil( L );
  return 1;
}

// HL2SB GMod compat (Nuke Pack audit 2026-09-20):
// Player:SetEyeAngles( angles ) -- snaps the player's view.  pl.v_angle is the
// networked eye-angle store the engine reads every frame.
static int CBasePlayer_SetEyeAngles (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer( L, 1 );
  const QAngle angles = luaL_checkangle( L, 2 );
  pPlayer->PlayerData()->v_angle = angles;      // PlayerData() already returns &pl
  pPlayer->SnapEyeAngles( angles );
  return 0;
}

// The ban command takes full minutes and reserves zero for a permanent ban.
static int CBasePlayer_Ban (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer( L, 1 );
  const lua_Number flMinutes = luaL_checknumber( L, 2 );
  if ( !( flMinutes >= 0 && flMinutes <= INT_MAX ) || ( flMinutes > 0 && flMinutes < 1 ) )
    return luaL_argerror( L, 2, "expected zero for a permanent ban or at least one minute" );

  const int iMinutes = (int)flMinutes;
  const bool bKick = lua_toboolean( L, 3 ) != 0;

  char szCommand[1024];
  Q_snprintf( szCommand, sizeof( szCommand ), "banid %i %d %s\n", iMinutes,
              pPlayer->GetUserID(), bKick ? "kick" : "" );
  engine->ServerCommand( szCommand );
  engine->ServerCommand( "writeid\n" );
  return 0;
}

// HL2SB GMod compat: Player:Kick( reason ) -- disconnects the player with a
// reason.  The reference build strips leading '#' characters from the reason,
// turns double quotes into apostrophes so the quoted argument stays intact and
// caps the command at 0x1fb characters before the closing quote.
static int CBasePlayer_Kick (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer( L, 1 );
  const char *pszReason = luaL_optstring( L, 2, "No reason given" );
  if ( !pszReason )
    pszReason = "";

  while ( *pszReason == '#' )
    ++pszReason;

  char szCommand[512];
  const int iPrefix = Q_snprintf( szCommand, sizeof( szCommand ), "kickid %d \"",
                                   pPlayer->GetUserID() );
  if ( iPrefix < 0 || iPrefix + 3 > (int)sizeof( szCommand ) )
    return 0;

  int iReason = 0;
  while ( pszReason[iReason] != '\0' && iPrefix + iReason < 0x1fb &&
          iPrefix + iReason + 3 <= (int)sizeof( szCommand ) )
  {
    const char cReason = pszReason[iReason];
    // The command buffer recognizes line breaks even inside quotes.
    szCommand[iPrefix + iReason] = cReason == '\n' || cReason == '\r' ? ' ' :
      ( cReason == '"' ? '\'' : cReason );
    ++iReason;
  }

  const int iEnd = iPrefix + iReason;
  szCommand[iEnd] = '"';
  szCommand[iEnd + 1] = '\n';
  szCommand[iEnd + 2] = '\0';

  engine->ServerCommand( szCommand );
  return 0;
}

//-----------------------------------------------------------------------------
// OPGM GMod compat: server Player methods that forward to existing engine
// player implementations.
//-----------------------------------------------------------------------------
static int CBasePlayer_AllowImmediateDecalPainting (lua_State *L) {
  // The reference binding ignores its Lua argument and resets the decal timer.
  luaL_checkplayer(L, 1)->AllowImmediateDecalPainting();
  return 0;
}

static int CBasePlayer_DetonateTripmines (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer(L, 1);
  CHL2MP_Player *pMPPlayer = dynamic_cast<CHL2MP_Player *>(pPlayer);
  if ( pMPPlayer != NULL )
    pMPPlayer->DetonateTripmines();
  return 0;
}

static int CBasePlayer_DropNamedWeapon (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer(L, 1);
  const char *pszClassname = luaL_checkstring(L, 2);
  CBaseCombatWeapon *pWeapon = pPlayer->Weapon_OwnsThisType(pszClassname);
  if ( pWeapon == NULL )
    return 0;

  Vector vecTarget;
  Vector vecVelocity;
  const Vector *pvecTarget = NULL;
  const Vector *pvecVelocity = NULL;

  if ( !lua_isnoneornil(L, 3) ) {
    vecTarget = luaL_checkvector(L, 3);
    pvecTarget = &vecTarget;
  }
  if ( !lua_isnoneornil(L, 4) ) {
    vecVelocity = luaL_checkvector(L, 4);
    pvecVelocity = &vecVelocity;
  }

  pPlayer->Weapon_Drop(pWeapon, pvecTarget, pvecVelocity);
  return 0;
}

static int CBasePlayer_GetPreferredCarryAngles (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer(L, 1);
  if ( !HL2SB_IsEntityUserdata(L, 2) )
    return luaL_typerror(L, 2, "Entity");
  CBaseEntity *pEntity = luaL_checkentity(L, 2);
  matrix3x4_t localToWorld = pPlayer->EntityToWorldTransform();
  QAngle vecAngles;

  if ( Pickup_GetPreferredCarryAngles(pEntity, pPlayer, localToWorld, vecAngles) ) {
    lua_pushangle(L, vecAngles);
    return 1;
  }

  lua_pushnil(L);
  return 1;
}

static int CBasePlayer_GetTimeoutSeconds (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer(L, 1);
  INetChannelInfo *pNetChannel = engine->GetPlayerNetInfo(pPlayer->entindex());
  lua_pushnumber(L, pNetChannel != NULL ? pNetChannel->GetTimeoutSeconds() : 0.0f);
  return 1;
}

static int CBasePlayer_IPAddress (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer(L, 1);
  INetChannelInfo *pNetChannel = engine->GetPlayerNetInfo(pPlayer->entindex());
  const char *pszAddress = pNetChannel != NULL ? pNetChannel->GetAddress() : NULL;
  if ( pszAddress == NULL )
    pszAddress = "Error!";

  lua_pushstring(L, pszAddress);
  return 1;
}

static int CBasePlayer_IsTimingOut (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer(L, 1);
  INetChannelInfo *pNetChannel = engine->GetPlayerNetInfo(pPlayer->entindex());
  lua_pushboolean(L, pNetChannel != NULL && pNetChannel->IsTimingOut());
  return 1;
}

static int CBasePlayer_Lock (lua_State *L) {
  luaL_checkplayer(L, 1)->LockPlayerInPlace();
  return 0;
}

static int CBasePlayer_UnLock (lua_State *L) {
  luaL_checkplayer(L, 1)->UnlockPlayer();
  return 0;
}

static int CBasePlayer_OwnerSteamID64 (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer(L, 1);
  const uint64 nSteamID = g_pOPGMPlayerLicense != NULL ?
    g_pOPGMPlayerLicense->GetOwnerSteamID64(pPlayer->entindex()) : 0;

  char szSteamID[32];
  Q_snprintf(szSteamID, sizeof(szSteamID), "%llu", (unsigned long long)nSteamID);
  lua_pushstring(L, szSteamID);
  return 1;
}

static bool OPGM_CanForcePickupWeapon( CBasePlayer *pPlayer, CBaseCombatWeapon *pWeapon )
{
  if ( g_pGameRules == NULL )
    return false;

  // The HL2MP override runs the Lua pickup veto for normal touch and Give.
  // This API keeps the underlying multiplayer rules.
  CHL2MPRules *pRules = dynamic_cast<CHL2MPRules *>(g_pGameRules);
  return pRules != NULL ? pRules->CTeamplayRules::CanHavePlayerItem(pPlayer, pWeapon) :
    g_pGameRules->CanHavePlayerItem(pPlayer, pWeapon);
}

static int CBasePlayer_PickupWeapon (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer(L, 1);
  CBaseCombatWeapon *pWeapon = HL2SB_IsEntityUserdata(L, 2) ? lua_toweapon(L, 2) : NULL;
  const bool bAmmoOnly = lua_toboolean(L, 3) != 0;

  bool bPickedUp = false;
  if ( pWeapon != NULL && !pWeapon->IsMarkedForDeletion() && pWeapon->GetOwner() == NULL &&
       pPlayer->IsAllowedToPickupWeapons() && OPGM_CanForcePickupWeapon(pPlayer, pWeapon) &&
       pPlayer->Weapon_CanUse(pWeapon) ) {
    const bool bOwnsWeapon = pPlayer->Weapon_OwnsThisType(
        pWeapon->GetClassname(), pWeapon->GetSubType()) != NULL;

    if ( bAmmoOnly ) {
      if ( bOwnsWeapon && pPlayer->Weapon_EquipAmmoOnly(pWeapon) ) {
        pWeapon->CheckRespawn();
        UTIL_Remove(pWeapon);
        bPickedUp = true;
      }
    }
    else if ( !bOwnsWeapon ) {
      pWeapon->CheckRespawn();
      pPlayer->Weapon_Equip(pWeapon);
      bPickedUp = true;
    }
  }

  lua_pushboolean(L, bPickedUp);
  return 1;
}

// The documented dev-branch API takes one command and separately supplied arguments.
static int CBasePlayer_RunConsoleCommand (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer(L, 1);
  if ( lua_type(L, 2) != LUA_TSTRING )
    return luaL_typerror(L, 2, "string");

  size_t nNameLength = 0;
  const char *pszName = luaL_checklstring(L, 2, &nNameLength);
  if ( nNameLength < 2 || nNameLength >= (size_t)CCommand::MaxCommandLength() )
    return luaL_argerror(L, 2, "invalid command name length");
  for ( size_t i = 0; i < nNameLength; ++i ) {
    if ( !OPGM_IsPlayerCommandNameByte((unsigned char)pszName[i]) )
      return luaL_argerror(L, 2, "expected a single command name");
  }

  const int nLuaArgs = lua_gettop(L);
  if ( nLuaArgs - 1 > 64 )
    return luaL_error(L, "RunConsoleCommand: too many arguments");

  char szCommand[512];
  size_t nLength = nNameLength;
  Q_memcpy(szCommand, pszName, nNameLength);
  for ( int i = 3; i <= nLuaArgs; ++i ) {
    if ( lua_type(L, i) != LUA_TSTRING )
      return luaL_typerror(L, i, "string");

    size_t nArgLength = 0;
    const char *pszArg = luaL_checklstring(L, i, &nArgLength);
    if ( nArgLength >= sizeof(szCommand) ||
         nLength + nArgLength + 3 >= (size_t)CCommand::MaxCommandLength() )
      return luaL_error(L, "RunConsoleCommand: command is too long");

    // This tokenizer does not support an escaped quote inside a quoted argument.
    for ( size_t j = 0; j < nArgLength; ++j ) {
      if ( !OPGM_IsPlayerCommandArgumentByte((unsigned char)pszArg[j]) )
        return luaL_argerror(L, i, "command arguments cannot contain quotes or control bytes");
    }

    szCommand[nLength++] = ' ';
    szCommand[nLength++] = '"';
    Q_memcpy(szCommand + nLength, pszArg, nArgLength);
    nLength += nArgLength;
    szCommand[nLength++] = '"';
  }
  szCommand[nLength] = '\0';

  CCommand args;
  if ( !OPGM_ParsePlayerConsoleCommand(szCommand, args) || args.ArgC() != nLuaArgs - 1 )
    return luaL_error(L, "RunConsoleCommand: arguments cannot be represented by the console parser");
  for ( int i = 3; i <= nLuaArgs; ++i ) {
    if ( Q_strcmp(args[i - 2], lua_tostring(L, i)) != 0 )
      return luaL_argerror(L, i, "argument changes when parsed by the console");
  }

  if ( OPGM_IsPlayerConsoleCommandBlocked(args) )
    return luaL_error(L, "RunConsoleCommand: Command is blocked! (%s)", pszName);

  if ( pPlayer->IsFakeClient() || pPlayer->IsBot() || !pPlayer->IsConnected() || pPlayer->edict() == NULL )
    return 0;

  KeyValues *pRequest = new KeyValues(OPGM_PLAYER_CONSOLE_COMMAND_MESSAGE);
  pRequest->SetString("command", szCommand);
  engine->ClientCommandKeyValues(pPlayer->edict(), pRequest);
  return 0;
}

static int CBasePlayer_Say (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer(L, 1);
  const char *pszText = luaL_checkstring(L, 2);
  const bool bTeamOnly = luaL_optboolean(L, 3, false);

  char szCommand[256];
  Q_snprintf(szCommand, sizeof(szCommand), "%s %s",
             bTeamOnly ? "say_team" : "say", pszText);
  CCommand args;
  if ( pPlayer->edict() != NULL && args.Tokenize(szCommand) )
    Host_Say(pPlayer->edict(), args, bTeamOnly);
  return 0;
}

static int CBasePlayer_SetActiveWeapon (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer(L, 1);
  if ( !lua_isnoneornil(L, 2) && !HL2SB_IsEntityUserdata(L, 2) )
    return luaL_typerror(L, 2, "Weapon");

  CBaseCombatWeapon *pWeapon = lua_toweapon(L, 2);
  if ( pWeapon == NULL && lua_toentity(L, 2) != NULL )
    return luaL_typerror(L, 2, "Weapon");

  CBaseCombatWeapon *pOldWeapon = pPlayer->GetActiveWeapon();
  if ( pOldWeapon != NULL && pOldWeapon != pWeapon )
    pOldWeapon->SetWeaponVisible(false);
  pPlayer->SetActiveWeapon(pWeapon);
  if ( pWeapon == NULL ) {
    CBaseViewModel *pViewModel = pPlayer->GetViewModel(0);
    if ( pViewModel != NULL )
      pViewModel->SetWeaponModel(NULL, NULL);
  }
  return 0;
}

static int CBasePlayer_SetDeaths (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer(L, 1);
  const int nDeaths = OPGM_CheckPlayerInt(L, 2);
  pPlayer->ResetDeathCount();
  pPlayer->IncrementDeathCount(nDeaths);
  return 0;
}

static int CBasePlayer_SetFrags (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer(L, 1);
  const int nFrags = OPGM_CheckPlayerInt(L, 2);
  pPlayer->ResetFragCount();
  pPlayer->IncrementFragCount(nFrags);
  return 0;
}

static int CBasePlayer_SetLastHitGroup (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer(L, 1);
  pPlayer->SetLastHitGroup(OPGM_CheckPlayerInt(L, 2));
  return 0;
}

static int CBasePlayer_SetSuitPower (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer(L, 1);
  const float flPower = OPGM_CheckPlayerFloat(L, 2);
  CHL2_Player *pHL2Player = dynamic_cast<CHL2_Player *>(pPlayer);
  if ( pHL2Player != NULL )
    pHL2Player->SuitPower_SetCharge(flPower);
  return 0;
}

static Vector OPGM_CheckPlayerVector( lua_State *L, int iArg )
{
  const Vector vecValue = luaL_checkvector( L, iArg );
  if ( !vecValue.IsValid() )
    luaL_argerror( L, iArg, "vector components must be finite" );
  return vecValue;
}

static int CBasePlayer_SprayDecal (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer(L, 1);
  const Vector vecEnd = OPGM_CheckPlayerVector(L, 3);
  const Vector vecStart = OPGM_CheckPlayerVector(L, 2);

  trace_t tr;
  UTIL_TraceLine(vecStart, vecEnd, MASK_SOLID_BRUSHONLY, pPlayer, COLLISION_GROUP_NONE, &tr);
  if ( tr.m_pEnt != NULL )
    UTIL_PlayerDecalTrace(&tr, pPlayer->entindex());
  return 0;
}

static int CBasePlayer_StopZooming (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer(L, 1);
  CHL2_Player *pHL2Player = dynamic_cast<CHL2_Player *>(pPlayer);
  if ( pHL2Player != NULL && pHL2Player->IsZooming() )
    pHL2Player->StopZooming();
  return 0;
}

static int CBasePlayer_TimeConnected (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer(L, 1);
  INetChannelInfo *pNetChannel = engine->GetPlayerNetInfo(pPlayer->entindex());
  lua_pushnumber(L, pNetChannel != NULL ? pNetChannel->GetTimeConnected() : 0.0f);
  return 1;
}

static int CBasePlayer_TraceHullAttack (lua_State *L) {
  CBasePlayer *pPlayer = luaL_checkplayer(L, 1);
  const float flDamageForce = OPGM_CheckPlayerFloat(L, 8);
  const int iDamageFlags = OPGM_CheckPlayerInt(L, 7);
  const int iDamage = OPGM_CheckPlayerInt(L, 6);
  const Vector vecMaxs = OPGM_CheckPlayerVector(L, 5);
  const Vector vecMins = OPGM_CheckPlayerVector(L, 4);
  const Vector vecEnd = OPGM_CheckPlayerVector(L, 3);
  const Vector vecStart = OPGM_CheckPlayerVector(L, 2);

  // The reference binding ignores the trailing Lua argument and always passes
  // bDamageAnyNPC = true.
  CBaseEntity *pHitEntity = pPlayer->CheckTraceHullAttack(
      vecStart, vecEnd, vecMins, vecMaxs, iDamage, iDamageFlags,
      flDamageForce, true);
  lua_pushentity(L, pHitEntity);
  return 1;
}

// Player:AddFrags / AddDeaths live in the shared player binding
// (lbaseplayer_shared.cpp) so both realms see the same GMod names.

static const luaL_Reg CBasePlayermeta[] = {
  {"GiveAmmo", CBasePlayer_GiveAmmo},
  {"SetBodyPitch", CBasePlayer_SetBodyPitch},
  {"CreateViewModel", CBasePlayer_CreateViewModel},
  {"HideViewModels", CBasePlayer_HideViewModels},
  {"DestroyViewModels", CBasePlayer_DestroyViewModels},
  {"RequiredEdictIndex", CBasePlayer_RequiredEdictIndex},
  {"LockPlayerInPlace", CBasePlayer_LockPlayerInPlace},
  {"UnlockPlayer", CBasePlayer_UnlockPlayer},
  {"DrawDebugGeometryOverlays", CBasePlayer_DrawDebugGeometryOverlays},
  {"UpdateTransmitState", CBasePlayer_UpdateTransmitState},
  {"ForceRespawn", CBasePlayer_ForceRespawn},
{"LagCompensation", CBasePlayer_LagCompensation},
  {"InitialSpawn", CBasePlayer_InitialSpawn},
  {"InitHUD", CBasePlayer_InitHUD},
  {"PlayerDeathThink", CBasePlayer_PlayerDeathThink},
  {"Jump", CBasePlayer_Jump},
  {"Duck", CBasePlayer_Duck},
  {"ForceSimulation", CBasePlayer_ForceSimulation},
  {"TakeHealth", CBasePlayer_TakeHealth},
  {"DamageEffect", CBasePlayer_DamageEffect},
  {"PauseBonusProgress", CBasePlayer_PauseBonusProgress},
  {"SetBonusProgress", CBasePlayer_SetBonusProgress},
  {"SetBonusChallenge", CBasePlayer_SetBonusChallenge},
  {"GetBonusProgress", CBasePlayer_GetBonusProgress},
  {"GetBonusChallenge", CBasePlayer_GetBonusChallenge},
  {"SnapEyeAngles", CBasePlayer_SnapEyeAngles},
  {"BodyAngles", CBasePlayer_BodyAngles},
  {"ShouldFadeOnDeath", CBasePlayer_ShouldFadeOnDeath},
  {"OnTakeDamage_Alive", CBasePlayer_OnTakeDamage_Alive},
  {"Event_Killed", CBasePlayer_Event_Killed},
  {"Event_KilledOther", CBasePlayer_Event_KilledOther},
  {"Event_Dying", CBasePlayer_Event_Dying},
  {"IsNetClient", CBasePlayer_IsNetClient},
  {"IsFakeClient", CBasePlayer_IsFakeClient},
  {"GetClientIndex", CBasePlayer_GetClientIndex},
  {"SetPlayerName", CBasePlayer_SetPlayerName},
  {"GetNetworkIDString", CBasePlayer_GetNetworkIDString},
  {"ShowViewModel", CBasePlayer_ShowViewModel},
  {"ShowCrosshair", CBasePlayer_ShowCrosshair},
  {"PackDeadPlayerItems", CBasePlayer_PackDeadPlayerItems},
  {"RemoveAllItems", CBasePlayer_RemoveAllItems},
  {"IsDead", CBasePlayer_IsDead},
  {"HasPhysicsFlag", CBasePlayer_HasPhysicsFlag},
  {"Weapon_CanUse", CBasePlayer_Weapon_CanUse},
  {"Weapon_Equip", CBasePlayer_Weapon_Equip},
  {"Weapon_Drop", CBasePlayer_Weapon_Drop},
  {"Weapon_DropSlot", CBasePlayer_Weapon_DropSlot},
  {"Weapon_GetLast", CBasePlayer_Weapon_GetLast},
  {"HasAnyAmmoOfType", CBasePlayer_HasAnyAmmoOfType},
  {"RumbleEffect", CBasePlayer_RumbleEffect},
  {"IsOnLadder", CBasePlayer_IsOnLadder},
  {"SetFlashlightEnabled", CBasePlayer_SetFlashlightEnabled},
  {"FlashlightIsOn", CBasePlayer_FlashlightIsOn},
  {"FlashlightTurnOn", CBasePlayer_FlashlightTurnOn},
  {"FlashlightTurnOff", CBasePlayer_FlashlightTurnOff},
  {"Flashlight", CBasePlayer_Flashlight},
  {"IsIlluminatedByFlashlight", CBasePlayer_IsIlluminatedByFlashlight},
  {"UpdatePlayerSound", CBasePlayer_UpdatePlayerSound},
  {"DeathSound", CBasePlayer_DeathSound},
  {"Classify", CBasePlayer_Classify},
  {"SetWeaponAnimType", CBasePlayer_SetWeaponAnimType},
  {"ImpulseCommands", CBasePlayer_ImpulseCommands},
  {"CheatImpulseCommands", CBasePlayer_CheatImpulseCommands},
  {"NotifySinglePlayerGameEnding", CBasePlayer_NotifySinglePlayerGameEnding},
  {"IsSinglePlayerGameEnding", CBasePlayer_IsSinglePlayerGameEnding},
  {"StartObserverMode", CBasePlayer_StartObserverMode},
  {"StopObserverMode", CBasePlayer_StopObserverMode},
  {"ModeWantsSpectatorGUI", CBasePlayer_ModeWantsSpectatorGUI},
  {"FindNextObserverTarget", CBasePlayer_FindNextObserverTarget},
  {"GetNextObserverSearchStartPoint", CBasePlayer_GetNextObserverSearchStartPoint},
  {"IsValidObserverTarget", CBasePlayer_IsValidObserverTarget},
  {"CheckObserverSettings", CBasePlayer_CheckObserverSettings},
  {"JumptoPosition", CBasePlayer_JumptoPosition},
  {"ForceObserverMode", CBasePlayer_ForceObserverMode},
  {"ValidateCurrentObserverTarget", CBasePlayer_ValidateCurrentObserverTarget},
  {"StartReplayMode", CBasePlayer_StartReplayMode},
  {"StopReplayMode", CBasePlayer_StopReplayMode},
  {"GetDelayTicks", CBasePlayer_GetDelayTicks},
  {"GetReplayEntity", CBasePlayer_GetReplayEntity},
  {"CreateCorpse", CBasePlayer_CreateCorpse},
  {"EntSelectSpawnPoint", CBasePlayer_EntSelectSpawnPoint},
  {"GetVehicleAnalogControlBias", CBasePlayer_GetVehicleAnalogControlBias},
  {"SetVehicleAnalogControlBias", CBasePlayer_SetVehicleAnalogControlBias},
  {"OnVehicleStart", CBasePlayer_OnVehicleStart},
  {"GetVehicleEntity", CBasePlayer_GetVehicleEntity},
  {"BumpWeapon", CBasePlayer_BumpWeapon},
  {"RemovePlayerItem", CBasePlayer_RemovePlayerItem},
  {"HasNamedPlayerItem", CBasePlayer_HasNamedPlayerItem},
  {"HasWeapons", CBasePlayer_HasWeapons},
  {"GiveNamedItem", CBasePlayer_GiveNamedItem},
  {"Give", CBasePlayer_Give},
  {"StripWeapons", CBasePlayer_StripWeapons},
  {"SetSuppressPickupNotices", CBasePlayer_SetSuppressPickupNotices},
  {"EnableControl", CBasePlayer_EnableControl},
  {"CheckTrainUpdate", CBasePlayer_CheckTrainUpdate},
  {"EquipSuit", CBasePlayer_EquipSuit},
  {"RemoveSuit", CBasePlayer_RemoveSuit},
  {"UniqueID", CBasePlayer_UniqueID},
  {"ChatPrint", CBasePlayer_ChatPrint},
  {"SetViewEntity", CBasePlayer_SetViewEntity},
  {"SetEyeAngles", CBasePlayer_SetEyeAngles},
  {"GetViewEntity", CBasePlayer_GetViewEntity},
  {"Ban", CBasePlayer_Ban},
  {"Kick", CBasePlayer_Kick},
  {"AllowImmediateDecalPainting", CBasePlayer_AllowImmediateDecalPainting},
  {"DetonateTripmines", CBasePlayer_DetonateTripmines},
  {"DropNamedWeapon", CBasePlayer_DropNamedWeapon},
  {"GetPreferredCarryAngles", CBasePlayer_GetPreferredCarryAngles},
  {"GetTimeoutSeconds", CBasePlayer_GetTimeoutSeconds},
  {"IPAddress", CBasePlayer_IPAddress},
  {"IsTimingOut", CBasePlayer_IsTimingOut},
  {"Lock", CBasePlayer_Lock},
  {"OwnerSteamID64", CBasePlayer_OwnerSteamID64},
  {"PickupWeapon", CBasePlayer_PickupWeapon},
  {"Say", CBasePlayer_Say},
  {"SetActiveWeapon", CBasePlayer_SetActiveWeapon},
  {"SetDeaths", CBasePlayer_SetDeaths},
  {"SetFrags", CBasePlayer_SetFrags},
  {"SetLastHitGroup", CBasePlayer_SetLastHitGroup},
  {"SetSuitPower", CBasePlayer_SetSuitPower},
  {"SprayDecal", CBasePlayer_SprayDecal},
  {"StopZooming", CBasePlayer_StopZooming},
  {"TimeConnected", CBasePlayer_TimeConnected},
  {"TraceHullAttack", CBasePlayer_TraceHullAttack},
  {"UnLock", CBasePlayer_UnLock},
  {NULL, NULL}
};


/*
** Open CBasePlayer object
*/
LUALIB_API int luaopen_CBasePlayer (lua_State *L) {
  luaL_getmetatable(L, "CBasePlayer");
  if (lua_isnoneornil(L, -1)) {
    lua_pop(L, 1);
    luaL_newmetatable(L, "CBasePlayer");
  }
  luaL_register(L, NULL, CBasePlayermeta);
  if ( !Q_strcmp(OPGM_GetActiveLuaBranch(), "dev") ) {
    lua_pushcfunction(L, CBasePlayer_RunConsoleCommand);
    lua_setfield(L, -2, "RunConsoleCommand");
  }

  // HL2SB: expose a global player.GetAll() so scripts can iterate players.
  lua_getglobal( L, "player" );
  if ( lua_isnil( L, -1 ) )
  {
    lua_pop( L, 1 );
    lua_newtable( L );
  }
  lua_pushcfunction( L, CBasePlayer_GetAll );
  lua_setfield( L, -2, "GetAll" );
  lua_pushcfunction( L, CBasePlayer_GetHumans );
  lua_setfield( L, -2, "GetHumans" );
  lua_pushcfunction( L, CBasePlayer_GetBots );
  lua_setfield( L, -2, "GetBots" );
  lua_setglobal( L, "player" );

  return 1;
}

