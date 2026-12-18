#include "cbase.h"
#include "luamanager.h"
#include "lbaseentity_shared.h"
#include "mathlib/lvector.h"
#include "ammodef.h"
#include "env_wind_shared.h"
#include <limits.h>

#ifdef CLIENT_DLL
#include "c_world.h"
#else
#include "SkyCamera.h"
#include "globalstate.h"
#endif

#include "tier0/memdbgon.h"

static int lua_game_GetWorld( lua_State *state )
{
#ifdef CLIENT_DLL
  lua_pushentity(state, GetClientWorldEntity());
#else
  lua_pushentity(state, CBaseEntity::Instance(0));
#endif
  return 1;
}

static int OPGM_GameGet3DSkyboxInfo( lua_State *L )
{
#ifdef CLIENT_DLL
  C_BasePlayer *player = C_BasePlayer::GetLocalPlayer();
  if ( !player || player->m_Local.m_skybox3d.area == 255 )
    return 0;
  const sky3dparams_t &data = player->m_Local.m_skybox3d;
#else
  const CSkyCamera *camera = GetCurrentSkyCamera();
  if ( !camera )
    return 0;
  const sky3dparams_t &data = camera->m_skyboxData;
#endif
  lua_createtable( L, 0, 2 );
  lua_pushvector( L, data.origin );
  lua_setfield( L, -2, "origin" );
  lua_pushinteger( L, data.scale );
  lua_setfield( L, -2, "scale" );
  return 1;
}

// OPGM compatibility: game.GetAmmoName( ammoID ) -> string|nil.
// Wiki: "Returns the ammo name for given ammo type ID ... or nil if ammo type
// ID is invalid."  Complements Player:GiveAmmo's numeric form, whose pickup
// notification now resolves through the same ammo def.
static int OPGM_GameCheckInt( lua_State *L, int argument )
{
  const lua_Number value = luaL_checknumber( L, argument );
  if ( !(value > static_cast<lua_Number>( INT_MIN ) - 1.0
      && value < static_cast<lua_Number>( INT_MAX ) + 1.0) )
    return INT_MIN;
  return static_cast<int>( value );
}

static const Ammo_t *OPGM_GameFindAmmo( CAmmoDef *definition, int id )
{
  if ( !definition || id <= 0 || id >= definition->m_nAmmoIndex || id >= MAX_AMMO_TYPES )
    return NULL;
  const Ammo_t *ammo = definition->GetAmmoOfIndex( id );
  return ammo && ammo->pName && ammo->pName[0] ? ammo : NULL;
}

static int lua_game_GetAmmoName (lua_State *L) {
  const int iAmmoType = OPGM_GameCheckInt( L, 1 );
  const Ammo_t *pAmmo = OPGM_GameFindAmmo( GetAmmoDef(), iAmmoType );
  if ( !pAmmo ) return 0;
  lua_pushstring( L, pAmmo->pName );
  return 1;
}

// OPGM: GMod's game.GetAmmoID( string ammoName ) -> number,
// the inverse of GetAmmoName; hl1sweps' Equip() asks for
// game.GetAmmoID( "hornet" ) to clamp the hornet gun's ammo pool.
// Unknown names answer -1 (CAmmoDef::Index's own miss value).
static int lua_game_GetAmmoID (lua_State *L) {
  const char *pszName = luaL_checkstring( L, 1 );
  CAmmoDef *pAmmoDef = GetAmmoDef();
  lua_pushinteger( L, ( pAmmoDef != NULL && pszName != NULL && pszName[ 0 ] != '\0' )
    ? pAmmoDef->Index( pszName ) : -1 );
  return 1;
}

static int lua_game_GetAmmoMax (lua_State *L) {
  const int id = OPGM_GameCheckInt( L, 1 );
  CAmmoDef *definition = GetAmmoDef();
  lua_pushinteger( L, OPGM_GameFindAmmo( definition, id ) ? definition->MaxCarryForType( id ) : 0 );
  return 1;
}

static int OPGM_GameGetAmmoTypes( lua_State *L )
{
  CAmmoDef *definition = GetAmmoDef();
  const int count = definition ? MIN( definition->m_nAmmoIndex, MAX_AMMO_TYPES ) : 0;
  lua_createtable( L, count > 0 ? count - 1 : 0, 0 );
  for ( int index = 1; index < count; ++index )
  {
    const Ammo_t *ammo = OPGM_GameFindAmmo( definition, index );
    if ( ammo )
    {
      lua_pushstring( L, ammo->pName );
      lua_rawseti( L, -2, index );
    }
  }
  return 1;
}

static void OPGM_GameSetAmmoField( lua_State *L, const char *key, int value, const ConVar *variable )
{
  if ( variable )
    lua_pushstring( L, variable->GetName() );
  else
    lua_pushinteger( L, value );
  lua_setfield( L, -2, key );
}

static int OPGM_GameGetAmmoData( lua_State *L )
{
  const int id = OPGM_GameCheckInt( L, 1 );
  CAmmoDef *definition = GetAmmoDef();
  const Ammo_t *ammo = OPGM_GameFindAmmo( definition, id );
  if ( !ammo )
    return 0;
  lua_createtable( L, 0, 10 );
  lua_pushstring( L, ammo->pName );
  lua_setfield( L, -2, "name" );
  OPGM_GameSetAmmoField( L, "dmgtype", ammo->nDamageType, NULL );
  OPGM_GameSetAmmoField( L, "tracer", ammo->eTracerType, NULL );
  OPGM_GameSetAmmoField( L, "flags", ammo->nFlags, NULL );
  OPGM_GameSetAmmoField( L, "minsplash", ammo->nMinSplashSize, NULL );
  OPGM_GameSetAmmoField( L, "maxsplash", ammo->nMaxSplashSize, NULL );
  OPGM_GameSetAmmoField( L, "plydmg", ammo->pPlrDmg, ammo->pPlrDmgCVar );
  OPGM_GameSetAmmoField( L, "npcdmg", ammo->pNPCDmg, ammo->pNPCDmgCVar );
  OPGM_GameSetAmmoField( L, "maxcarry", ammo->pMaxCarry, ammo->pMaxCarryCVar );
  lua_pushnumber( L, ammo->physicsForceImpulse );
  lua_setfield( L, -2, "force" );
  return 1;
}

template <typename T, T (CAmmoDef::*getter)( int )>
static int OPGM_GameReadAmmo( lua_State *L )
{
  const int id = OPGM_GameCheckInt( L, 1 );
  CAmmoDef *definition = GetAmmoDef();
  lua_pushnumber( L, OPGM_GameFindAmmo( definition, id ) ? (definition->*getter)( id ) : 0 );
  return 1;
}

static int OPGM_GameGetSkillLevel( lua_State *L )
{
  #ifdef CLIENT_DLL
  const ConVarRef skill( "skill", true );
  if ( !skill.IsValid() )
    return 0;
  lua_pushinteger( L, skill.GetInt() );
#else
  if ( !GameRules() )
    return 0;
  lua_pushinteger( L, GameRules()->GetSkillLevel() );
#endif
  return 1;
}

static int OPGM_GameGetWindSpeed( lua_State *L )
{
  if ( !lua_isnoneornil( L, 1 ) )
    luaL_checkvector( L, 1 );
  Vector velocity;
  GetWindspeedAtTime( gpGlobals->curtime, velocity );
  lua_pushvector( L, velocity );
  return 1;
}

#ifndef CLIENT_DLL
static int OPGM_GameGetGlobalState( lua_State *L )
{
  const int index = GlobalEntity_GetIndex( luaL_checkstring( L, 1 ) );
  lua_pushinteger( L, index < 0 ? GLOBAL_DEAD : GlobalEntity_GetState( index ) );
  return 1;
}

static int OPGM_GameGetGlobalCounter( lua_State *L )
{
  const int index = GlobalEntity_GetIndex( luaL_checkstring( L, 1 ) );
  lua_pushinteger( L, index < 0 ? 0 : GlobalEntity_GetCounter( index ) );
  return 1;
}

static int OPGM_GameSetGlobalState( lua_State *L )
{
  const char *name = luaL_checkstring( L, 1 );
  const GLOBALESTATE state = static_cast<GLOBALESTATE>( clamp( OPGM_GameCheckInt( L, 2 ), 0, 2 ) );
  const int index = GlobalEntity_GetIndex( name );
  if ( index >= 0 )
    GlobalEntity_SetState( index, state );
  else
    GlobalEntity_Add( name, STRING( gpGlobals->mapname ), state );
  return 0;
}

static int OPGM_GameSetGlobalCounter( lua_State *L )
{
  const char *name = luaL_checkstring( L, 1 );
  const int value = OPGM_GameCheckInt( L, 2 );
  int index = GlobalEntity_GetIndex( name );
  if ( index < 0 )
    index = GlobalEntity_Add( name, STRING( gpGlobals->mapname ), GLOBAL_OFF );
  if ( index >= 0 )
    GlobalEntity_SetCounter( index, value );
  return 0;
}
#endif

int OPGM_GameMountGMA( lua_State *L );

void OPGM_InstallGameStateBindings( lua_State *L )
{
  lua_pushcfunction( L, OPGM_GameMountGMA ); lua_setfield( L, -2, "MountGMA" );
  lua_pushcfunction( L, lua_game_GetWorld );     lua_setfield( L, -2, "GetWorld" );
  lua_pushcfunction( L, lua_game_GetAmmoName );  lua_setfield( L, -2, "GetAmmoName" );
  lua_pushcfunction( L, lua_game_GetAmmoID );    lua_setfield( L, -2, "GetAmmoID" );
  lua_pushcfunction( L, lua_game_GetAmmoMax );   lua_setfield( L, -2, "GetAmmoMax" );
  lua_pushcfunction( L, OPGM_GameGetAmmoTypes ); lua_setfield( L, -2, "GetAmmoTypes" );
  lua_pushcfunction( L, OPGM_GameGetAmmoData );  lua_setfield( L, -2, "GetAmmoData" );
  lua_pushcfunction( L, (OPGM_GameReadAmmo<float, &CAmmoDef::DamageForce>) ); lua_setfield( L, -2, "GetAmmoForce" );
  lua_pushcfunction( L, (OPGM_GameReadAmmo<int, &CAmmoDef::DamageType>) ); lua_setfield( L, -2, "GetAmmoDamageType" );
  lua_pushcfunction( L, (OPGM_GameReadAmmo<int, &CAmmoDef::NPCDamage>) ); lua_setfield( L, -2, "GetAmmoNPCDamage" );
  lua_pushcfunction( L, (OPGM_GameReadAmmo<int, &CAmmoDef::PlrDamage>) ); lua_setfield( L, -2, "GetAmmoPlayerDamage" );
  lua_pushcfunction( L, OPGM_GameGet3DSkyboxInfo ); lua_setfield( L, -2, "Get3DSkyboxInfo" );
  lua_pushcfunction( L, OPGM_GameGetSkillLevel ); lua_setfield( L, -2, "GetSkillLevel" );
  lua_pushcfunction( L, OPGM_GameGetWindSpeed ); lua_setfield( L, -2, "GetWindSpeed" );
#ifndef CLIENT_DLL
  lua_pushcfunction( L, OPGM_GameGetGlobalState ); lua_setfield( L, -2, "GetGlobalState" );
  lua_pushcfunction( L, OPGM_GameGetGlobalCounter ); lua_setfield( L, -2, "GetGlobalCounter" );
  lua_pushcfunction( L, OPGM_GameSetGlobalState ); lua_setfield( L, -2, "SetGlobalState" );
  lua_pushcfunction( L, OPGM_GameSetGlobalCounter ); lua_setfield( L, -2, "SetGlobalCounter" );
#endif
}
