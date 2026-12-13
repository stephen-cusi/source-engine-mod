//========= Copyright (c) 1996-2005, Valve Corporation, All rights reserved. ============//
//
// Purpose: Native Vehicle bindings for driveable vehicles and seats.
//
//=============================================================================//
#define lvehicle_shared_cpp

#include "cbase.h"

#include "luamanager.h"
#include "luasrclib.h"
#include "lbaseentity_shared.h"
#include "lbaseplayer_shared.h"
#include "lvehicle_shared.h"
#include "lvphysics_interface.h"
#include "mathlib/lvector.h"

#ifdef CLIENT_DLL
#include "iclientvehicle.h"
#else
#include "vehicle_baseserver.h"
#include "fourwheelvehiclephysics.h"
#include "iservervehicle.h"
#endif

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"


// CFourWheelVehiclePhysics stores the wheels in a 4 entry array (m_pWheels[4] in
// fourwheelvehiclephysics.h) while IPhysicsVehicleController::GetWheelCount() can
// report up to VEHICLE_MAX_WHEEL_COUNT (8).  Every wheel accessor below clamps to
// this so a Lua call can never index past the array.
#define VEHICLE_LUA_MAX_WHEELS 4


/*
** access functions (stack -> C)
*/

static lua_Vehicle *ToVehicleFromEntity(CBaseEntity *entity);

LUA_API lua_Vehicle *lua_tovehicle (lua_State *L, int idx) {
  CBaseHandle *hEntity = dynamic_cast<CBaseHandle *>((CBaseHandle *)lua_touserdata(L, idx));
  if (hEntity == NULL)
    return NULL;
  return ToVehicleFromEntity(dynamic_cast<CBaseEntity *>(hEntity->Get()));
}

/* The single CBaseEntity base path out of lua_Vehicle. */
static CBaseEntity *VehicleToEntity (lua_Vehicle *pVehicle) {
  return pVehicle;
}

/*
** HL2SB (sbrust): the prisoner pod's camera-state trio as free functions, the
** mirror of GMod's DT slot steal on the pod (in GMod C_PropVehiclePrisonerPod
** IS a CPropVehicleDriveable, so its Vehicle:GetThirdPersonMode /
** GetCameraDistance / GetVehicleClass reach the driveable's DT vars; this
** fork's pod is a physics prop with a vehicle interface on both realms, so the
** same three values live on the pod class and arrive here through these
** exports -- the class itself is local to game/server/hl2/vehicle_prisoner_pod
** .cpp / game/client/hl2/c_vehicle_prisoner_pod.cpp).
*/
LUA_API bool         HL2SB_IsPrisonerPodEntity (CBaseEntity *pEntity);
LUA_API bool         HL2SB_PodGetThirdPerson    (CBaseEntity *pEntity);
LUA_API float        HL2SB_PodGetCameraDistance (CBaseEntity *pEntity);
LUA_API void         HL2SB_PodSetThirdPerson    (CBaseEntity *pEntity, bool bEnable);
LUA_API void         HL2SB_PodSetCameraDistance (CBaseEntity *pEntity, float flDistance);
LUA_API const char  *HL2SB_PodGetVehicleClass   (CBaseEntity *pEntity);
LUA_API void         HL2SB_PodSetVehicleClass   (CBaseEntity *pEntity, const char *pszClass);

static lua_Vehicle *ToVehicleFromEntity (CBaseEntity *pEntity) {
  if (pEntity == NULL)
    return NULL;
#ifdef CLIENT_DLL
  const bool supported = dynamic_cast<C_PropVehicleDriveable *>(pEntity) != NULL;
#else
  const bool supported = dynamic_cast<CPropVehicleDriveable *>(pEntity) != NULL;
#endif
  return supported || HL2SB_IsPrisonerPodEntity(pEntity) ? pEntity : NULL;
}


/*
** push functions (C -> stack)
*/

LUA_API void lua_pushvehicle (lua_State *L, lua_Vehicle *pVehicle) {
  if (pVehicle == NULL) {
    lua_pushentity(L, NULL);
    return;
  }

  // Lua table keys compare userdata by identity, even with a shared __eq.
  extern void HL2SB_PushCachedTypedEntityHandle( lua_State *, const CBaseHandle &, const char * );
  CBaseHandle handle;
  handle.Set(VehicleToEntity(pVehicle));
  HL2SB_PushCachedTypedEntityHandle(L, handle, LUA_VEHICLELIBNAME);
}

LUA_API bool lua_pushvehicleentity (lua_State *L, CBaseEntity *pEntity) {
  lua_Vehicle *pVehicle = ToVehicleFromEntity(pEntity);
  if (pVehicle == NULL)
    return false;

  luaL_getmetatable(L, "Vehicle");
  bool bHasMetatable = lua_istable(L, -1);
  lua_pop(L, 1);
  if (!bHasMetatable)
    return false;

  lua_pushvehicle(L, pVehicle);
  return true;
}

/* HL2SB: Entity:IsVehicle() (see lbaseentity_shared.cpp) -- same predicate, no
** stack traffic.  Chairs count: GMod's filter `!e:IsVehicle()` in GM:CalcVehicleView
** must see through the chair the camera is being pulled out of. */
LUA_API bool lua_entityisvehicle (CBaseEntity *pEntity) {
  return ToVehicleFromEntity(pEntity) != NULL;
}


/*
** Throws "Vehicle expected, got NULL entity" for a removed vehicle.  Every
** method below goes through this, so calling a Vehicle method through a stale
** Lua object raises exactly like every other entity binding in this tree does;
** it does NOT crash.
*/
LUALIB_API lua_Vehicle *luaL_checkvehicle (lua_State *L, int narg) {
  lua_Vehicle *d = lua_tovehicle(L, narg);
  if (d == NULL)  /* avoid extra test when d is not 0 */
    luaL_argerror(L, narg, "Vehicle expected, got NULL entity");
  return d;
}

LUALIB_API lua_Vehicle *luaL_optvehicle (lua_State *L, int narg,
                                                  lua_Vehicle *def) {
  return luaL_opt(L, luaL_checkvehicle, narg, def);
}


#ifndef CLIENT_DLL
static void LuaSetFloat (lua_State *L, const char *pszKey, float flValue) {
  lua_pushnumber(L, flValue);
  lua_setfield(L, -2, pszKey);
}

static void LuaSetInt (lua_State *L, const char *pszKey, int iValue) {
  lua_pushinteger(L, iValue);
  lua_setfield(L, -2, pszKey);
}

static void LuaSetBool (lua_State *L, const char *pszKey, bool bValue) {
  lua_pushboolean(L, bValue);
  lua_setfield(L, -2, pszKey);
}

static void LuaSetVector (lua_State *L, const char *pszKey, const Vector &vecValue) {
  lua_pushvector(L, vecValue);
  lua_setfield(L, -2, pszKey);
}

/* Reads table[pszKey] as a number.  Answers false when the key is absent. */
static bool LuaGetFloat (lua_State *L, int iTable, const char *pszKey, float *pflOut) {
  lua_getfield(L, iTable, pszKey);
  bool bFound = lua_isnumber(L, -1) != 0;
  if (bFound)
    *pflOut = (float)lua_tonumber(L, -1);
  lua_pop(L, 1);
  return bFound;
}

static bool LuaGetBool (lua_State *L, int iTable, const char *pszKey, bool *pbOut) {
  lua_getfield(L, iTable, pszKey);
  bool bFound = lua_isboolean(L, -1) != 0;
  if (bFound)
    *pbOut = lua_toboolean(L, -1) != 0;
  lua_pop(L, 1);
  return bFound;
}

/*
** Server-side accessors.  CFourWheelVehiclePhysics documents that every getter
** answers a safe value when m_pVehicle is NULL (a vehicle whose script failed to
** parse), and GetVehicleController() answers NULL in the same case.
*/

static CFourWheelVehiclePhysics *VehiclePhysics (lua_Vehicle *pVehicle) {
  CPropVehicleDriveable *driveable = dynamic_cast<CPropVehicleDriveable *>(pVehicle);
  return driveable ? driveable->GetPhysics() : NULL;
}

static IPhysicsVehicleController *VehicleController (lua_Vehicle *pVehicle) {
  IServerVehicle *vehicle = pVehicle->GetServerVehicle();
  return vehicle ? vehicle->GetVehicleController() : NULL;
}

static CBaseServerVehicle *VehicleServerVehicle (lua_Vehicle *pVehicle) {
  if (pVehicle == NULL)
    return NULL;
  /* dynamic_cast, not static_cast: the crane's IServerVehicle is a different
  ** class and must never be reinterpreted as a CBaseServerVehicle. */
  return dynamic_cast<CBaseServerVehicle *>(pVehicle->GetServerVehicle());
}

// Only the base and total height accessors index the four-wheel arrays directly.
static bool VehicleWheelIndexValid (CFourWheelVehiclePhysics *pPhysics, int iWheel) {
  if (pPhysics == NULL || iWheel < 0 || iWheel >= VEHICLE_LUA_MAX_WHEELS)
    return false;
  return iWheel < pPhysics->GetWheelCount();
}
#endif  // !CLIENT_DLL


/*
** ===========================================================================
** The methods.
** ===========================================================================
*/

#ifndef CLIENT_DLL
static int Vehicle_BoostTimeLeft (lua_State *L) {
  CFourWheelVehiclePhysics *pPhysics = VehiclePhysics(luaL_checkvehicle(L, 1));
  lua_pushinteger(L, pPhysics != NULL ? pPhysics->BoostTimeLeft() : 0);
  return 1;
}

static int Vehicle_CheckExitPoint (lua_State *L) {
  CBaseServerVehicle *vehicle = VehicleServerVehicle(luaL_checkvehicle(L, 1));
  if (vehicle == NULL) return luaL_error(L, "Tried to use a NULL vehicle!");
  Vector point = vec3_origin;
  if (!vehicle->CheckExitPoint((float)luaL_optnumber(L, 2, 0), luaL_optint(L, 3, 0), &point))
    return 0;
  lua_pushvector(L, point);
  return 1;
}

static int Vehicle_EnableEngine (lua_State *L) {
  lua_Vehicle *pVehicle = luaL_checkvehicle(L, 1);
  bool bEnable = luaL_checkboolean(L, 2) != 0;

  /* HL2SB: real engine data on the server. */
  CFourWheelVehiclePhysics *pPhysics = VehiclePhysics(pVehicle);
  if (pPhysics != NULL)
    pPhysics->SetDisableEngine(!bEnable);
  return 0;
}
#endif

#ifdef CLIENT_DLL
static int Vehicle_GetAmmo (lua_State *L) {
  IClientVehicle *vehicle = luaL_checkvehicle(L, 1)->GetClientVehicle();
  if (!vehicle)
    return 0;
#ifdef HL2_CLIENT_DLL
  lua_pushinteger(L, vehicle->GetPrimaryAmmoType());
  lua_pushinteger(L, vehicle->GetPrimaryAmmoClip());
  lua_pushinteger(L, vehicle->GetPrimaryAmmoCount());
  return 3;
#else
  return 0;
#endif
}
#endif

int Vehicle_GetCameraDistance (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity(L,1);
  lua_pushnumber(L,entity->m_GMOD_float[3]);
  return 1;
}

static int Vehicle_GetDriver (lua_State *L) {
  CBaseEntity *entity = luaL_checkvehicle(L, 1);
#ifdef CLIENT_DLL
  IVehicle *vehicle = entity->GetClientVehicle();
#else
  IVehicle *vehicle = entity->GetServerVehicle();
#endif
  if (vehicle == NULL) return luaL_error(L, "Tried to use a NULL vehicle!");
  CBaseEntity::PushLuaInstanceSafe(L, vehicle->GetPassenger(VEHICLE_ROLE_DRIVER));
  return 1;
}

#ifndef CLIENT_DLL
static int Vehicle_GetHLSpeed (lua_State *L) {
  lua_Vehicle *pVehicle = luaL_checkvehicle(L, 1);

  CFourWheelVehiclePhysics *pPhysics = VehiclePhysics(pVehicle);
  lua_pushnumber(L, pPhysics != NULL ? pPhysics->GetHLSpeed() : 0.0f);
  return 1;
}

static int Vehicle_GetMaxSpeed (lua_State *L) {
  CFourWheelVehiclePhysics *pPhysics = VehiclePhysics(luaL_checkvehicle(L, 1));
  lua_pushnumber(L, pPhysics != NULL ? (float)pPhysics->GetMaxSpeed() : 0.0f);
  return 1;
}

static int Vehicle_GetOperatingParams (lua_State *L) {
  IPhysicsVehicleController *controller = VehicleController(luaL_checkvehicle(L, 1));
  if (!controller)
    return 0;

  const vehicle_operatingparams_t &params = controller->GetOperatingParams();
  lua_newtable(L);
  LuaSetFloat(L, "speed", params.speed);
  LuaSetFloat(L, "RPM", params.engineRPM);
  LuaSetInt(L, "gear", params.gear);
  LuaSetBool(L, "isTorqueBoosting", params.isTorqueBoosting);
  LuaSetFloat(L, "steeringAngle", params.steeringAngle);
  LuaSetInt(L, "wheelsInContact", params.wheelsInContact);

  return 1;
}
#endif

static int Vehicle_GetPassenger (lua_State *L) {
  CBaseEntity *entity = luaL_checkvehicle(L, 1);
  const int role = lua_isnumber(L, 2) ? (int)lua_tonumber(L, 2) : VEHICLE_ROLE_DRIVER;
#ifdef CLIENT_DLL
  IVehicle *vehicle = entity->GetClientVehicle();
#else
  IVehicle *vehicle = entity->GetServerVehicle();
#endif
  if (vehicle == NULL) return luaL_error(L, "Tried to use a NULL vehicle!");
  CBaseEntity::PushLuaInstanceSafe(L, vehicle->GetPassenger(role));
  return 1;
}

#ifndef CLIENT_DLL
static int Vehicle_GetPassengerSeatPoint (lua_State *L) {
  lua_Vehicle *pVehicle = luaL_checkvehicle(L, 1);
  int nRole = luaL_optint(L, 2, VEHICLE_ROLE_DRIVER);

  Vector vecPoint = pVehicle->GetAbsOrigin();
  QAngle angAngles = pVehicle->GetAbsAngles();

  CBaseServerVehicle *pServerVehicle = VehicleServerVehicle(pVehicle);
  if (pServerVehicle != NULL)
    pServerVehicle->GetPassengerSeatPoint(nRole, &vecPoint, &angAngles);

  lua_pushvector(L, vecPoint);
  lua_pushangle(L, angAngles);
  return 2;
}

static int Vehicle_GetRPM (lua_State *L) {
  CFourWheelVehiclePhysics *pPhysics = VehiclePhysics(luaL_checkvehicle(L, 1));
  lua_pushinteger(L, pPhysics != NULL ? pPhysics->GetRPM() : 0);
  return 1;
}

static int Vehicle_GetSpeed (lua_State *L) {
  CFourWheelVehiclePhysics *pPhysics = VehiclePhysics(luaL_checkvehicle(L, 1));
  lua_pushinteger(L, pPhysics != NULL ? pPhysics->GetSpeed() : 0);
  return 1;
}

static int Vehicle_GetSteering (lua_State *L) {
  CFourWheelVehiclePhysics *pPhysics = VehiclePhysics(luaL_checkvehicle(L, 1));
  lua_pushnumber(L, pPhysics != NULL ? pPhysics->GetSteering() : 0.0f);
  return 1;
}

static int Vehicle_GetSteeringDegrees (lua_State *L) {
  CFourWheelVehiclePhysics *pPhysics = VehiclePhysics(luaL_checkvehicle(L, 1));
  lua_pushnumber(L, pPhysics != NULL ? pPhysics->GetSteeringDegrees() : 0.0f);
  return 1;
}
#endif

// HL2SB (sbrust): the six camera/class functions are also mirrored onto the entity
// metatable (lbaseentity_shared.cpp) so chairs -- which stay plain entities in
// this fork -- answer them.  Not static anymore; declared in lvehicle_shared.h.
int Vehicle_GetThirdPersonMode (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity(L,1);
  lua_pushboolean(L,entity->m_GMOD_bool[3]);
  return 1;
}

#ifndef CLIENT_DLL
static int Vehicle_GetThrottle (lua_State *L) {
  CFourWheelVehiclePhysics *pPhysics = VehiclePhysics(luaL_checkvehicle(L, 1));
  lua_pushnumber(L, pPhysics != NULL ? pPhysics->GetThrottle() : 0.0f);
  return 1;
}
#endif

int Vehicle_GetVehicleClass (lua_State *L) {
  CBaseEntity *entity = luaL_checkentity(L,1);
  lua_pushstring(L,entity->m_GMOD_String3.Get());
  return 1;
}


#ifndef CLIENT_DLL
static int Vehicle_HasBoost (lua_State *L) {
  CFourWheelVehiclePhysics *pPhysics = VehiclePhysics(luaL_checkvehicle(L, 1));
  lua_pushboolean(L, pPhysics != NULL ? pPhysics->HasBoost() : false);
  return 1;
}

static int Vehicle_HasBrakePedal (lua_State *L) {
  CFourWheelVehiclePhysics *pPhysics = VehiclePhysics(luaL_checkvehicle(L, 1));
  lua_pushboolean(L, pPhysics != NULL ? pPhysics->GetVehicleControls().bHasBrakePedal : false);
  return 1;
}

static int Vehicle_IsBoosting (lua_State *L) {
  CFourWheelVehiclePhysics *pPhysics = VehiclePhysics(luaL_checkvehicle(L, 1));
  lua_pushboolean(L, pPhysics != NULL ? pPhysics->IsBoosting() : false);
  return 1;
}

static int Vehicle_IsEngineEnabled (lua_State *L) {
  CFourWheelVehiclePhysics *pPhysics = VehiclePhysics(luaL_checkvehicle(L, 1));
  lua_pushboolean(L, pPhysics && !pPhysics->IsEngineDisabled());
  return 1;
}

static int Vehicle_IsEngineStarted (lua_State *L) {
  /* HL2SB: real engine data. */
  CPropVehicleDriveable *driveable = dynamic_cast<CPropVehicleDriveable *>(luaL_checkvehicle(L, 1));
  lua_pushboolean(L, driveable && driveable->IsEngineOn());
  return 1;
}
#endif

static int Vehicle_IsValidVehicle (lua_State *L) {
  CBaseEntity *entity = lua_toentity(L, 1);
#ifdef CLIENT_DLL
  lua_pushboolean(L, lua_entityisvehicle(entity));
#else
  lua_pushboolean(L, lua_entityisvehicle(entity) && entity->GetServerVehicle() != NULL);
#endif
  return 1;
}

#ifndef CLIENT_DLL
static int Vehicle_IsVehicleBodyInWater (lua_State *L) {
  /* HL2SB: real engine data for the vehicles that implement it (the jeep, the
  ** SDK jeep and the CS jeep override it with their water data; the base class
  ** answers false, see vehicle_base.h:208). */
  CPropVehicleDriveable *driveable = dynamic_cast<CPropVehicleDriveable *>(luaL_checkvehicle(L, 1));
  lua_pushboolean(L, driveable && driveable->IsVehicleBodyInWater());
  return 1;
}

static int Vehicle_ReleaseHandbrake (lua_State *L) {
  CFourWheelVehiclePhysics *pPhysics = VehiclePhysics(luaL_checkvehicle(L, 1));
  if (pPhysics != NULL)
    pPhysics->ReleaseHandbrake();
  return 0;
}

static int Vehicle_SetBoost (lua_State *L) {
  float flBoost = (float)luaL_checknumber(L, 2);

  CFourWheelVehiclePhysics *pPhysics = VehiclePhysics(luaL_checkvehicle(L, 1));
  if (pPhysics != NULL)
    pPhysics->SetBoost(flBoost);
  return 0;
}
#endif

int Vehicle_SetCameraDistance (lua_State *L) {
  float flDistance = (float)luaL_checknumber(L, 2);

  // HL2SB (sbrust): write the per-vehicle networked field (GMod's
  // SetDTFloat(3)).  Server realm: authoritative, streams to the clients.
  // Client realm (driveable or chair): mirrors locally until the networked
  // state arrives, exactly like a client-side DT write in GMod.
  CBaseEntity *pEnt = luaL_checkentity(L, 1);
  pEnt->m_GMOD_float.Set(3,flDistance);
#ifdef CLIENT_DLL
  C_PropVehicleDriveable *pDriveable = dynamic_cast<C_PropVehicleDriveable *>(pEnt);
#else
  CPropVehicleDriveable *pDriveable = dynamic_cast<CPropVehicleDriveable *>(pEnt);
#endif
  if ( pDriveable )
    pDriveable->HL2SB_SetCameraDistance(flDistance);
  else
    HL2SB_PodSetCameraDistance(pEnt, flDistance);
  return 0;
}

#ifndef CLIENT_DLL
static int Vehicle_SetHandbrake (lua_State *L) {
  bool bHandbrake = luaL_checkboolean(L, 2) != 0;

  CFourWheelVehiclePhysics *pPhysics = VehiclePhysics(luaL_checkvehicle(L, 1));
  if (pPhysics != NULL)
    pPhysics->SetHandbrake(bHandbrake);
  return 0;
}

static int Vehicle_SetHasBrakePedal (lua_State *L) {
  lua_Vehicle *pVehicle = luaL_checkvehicle(L, 1);
  bool bBrakePedal = luaL_checkboolean(L, 2) != 0;

  /* HL2SB: real engine data - vehicle_controlparams_t.bHasBrakePedal, read by the
  ** server's UpdateDriverControls (fourwheelvehiclephysics.cpp). */
  CFourWheelVehiclePhysics *pPhysics = VehiclePhysics(pVehicle);
  if (pPhysics != NULL)
    pPhysics->SetHasBrakePedal(bBrakePedal);
  return 0;
}

static int Vehicle_SetMaxReverseThrottle (lua_State *L) {
  float flMaxReverseThrottle = (float)luaL_checknumber(L, 2);

  CFourWheelVehiclePhysics *pPhysics = VehiclePhysics(luaL_checkvehicle(L, 1));
  if (pPhysics != NULL)
    pPhysics->SetMaxReverseThrottle(flMaxReverseThrottle);
  return 0;
}

static int Vehicle_SetMaxThrottle (lua_State *L) {
  float flMaxThrottle = (float)luaL_checknumber(L, 2);

  CFourWheelVehiclePhysics *pPhysics = VehiclePhysics(luaL_checkvehicle(L, 1));
  if (pPhysics != NULL)
    pPhysics->SetMaxThrottle(flMaxThrottle);
  return 0;
}

static int Vehicle_SetSpringLength (lua_State *L) {
  int iWheel = luaL_checkint(L, 2);
  float flLength = (float)luaL_checknumber(L, 3);

  IPhysicsVehicleController *pController = VehicleController(luaL_checkvehicle(L, 1));
  if (pController && iWheel >= 0 && iWheel < pController->GetWheelCount())
    pController->SetSpringLength(iWheel, flLength);
  return 0;
}

static int Vehicle_SetSteering (lua_State *L) {
  float flFront = (float)luaL_checknumber(L, 2);
  /* GMod takes two arguments; the second is optional here so a one-argument call
  ** cannot raise (0 means "no rate", i.e. set the steering directly). */
  float flRear = (float)luaL_optnumber(L, 3, 0.0f);

  /* HL2SB: the engine's signature is SetSteering( steering, steeringRate )
  ** (fourwheelvehiclephysics.cpp:459) - there is no separate rear-wheel channel.
  ** GMod's first argument (front) maps to the steering value and its second
  ** (rear) to the rate, documented rather than silently dropped. */
  CFourWheelVehiclePhysics *pPhysics = VehiclePhysics(luaL_checkvehicle(L, 1));
  if (pPhysics != NULL)
    pPhysics->SetSteering(flFront, flRear);
  return 0;
}

static int Vehicle_SetSteeringDegrees (lua_State *L) {
  float flDegrees = (float)luaL_checknumber(L, 2);

  CFourWheelVehiclePhysics *pPhysics = VehiclePhysics(luaL_checkvehicle(L, 1));
  if (pPhysics != NULL)
    pPhysics->SetSteeringDegrees(flDegrees);
  return 0;
}
#endif

int Vehicle_SetThirdPersonMode (lua_State *L) {
  bool bEnable = luaL_checkboolean(L, 2) != 0;

  // HL2SB (sbrust): write the per-vehicle networked field (GMod's
  // SetDTBool(3)).  The server is the authoritative writer in normal play
  // (IN_DUCK press edge in HL2SB_UpdateCameraState, driveable or chair); an
  // addon call here works in both realms like a GMod DT write -- on the client
  // it is a local mirror that the next networked update replaces.
  CBaseEntity *pEnt = luaL_checkentity(L, 1);
  pEnt->m_GMOD_bool.Set(3,bEnable);
#ifdef CLIENT_DLL
  C_PropVehicleDriveable *pDriveable = dynamic_cast<C_PropVehicleDriveable *>(pEnt);
#else
  CPropVehicleDriveable *pDriveable = dynamic_cast<CPropVehicleDriveable *>(pEnt);
#endif
  if ( pDriveable )
    pDriveable->HL2SB_SetThirdPersonMode(bEnable);
  else
    HL2SB_PodSetThirdPerson(pEnt, bEnable);
  return 0;
}

#ifndef CLIENT_DLL
static int Vehicle_SetThrottle (lua_State *L) {
  float flThrottle = (float)luaL_checknumber(L, 2);

  CFourWheelVehiclePhysics *pPhysics = VehiclePhysics(luaL_checkvehicle(L, 1));
  if (pPhysics != NULL)
    pPhysics->SetThrottle(flThrottle);
  return 0;
}
#endif

int Vehicle_SetVehicleClass (lua_State *L) {
  const char *pszClass = luaL_checkstring(L, 2);

  /* HL2SB (sbrust): write the networked TABLE name on the vehicle (GMod's
  ** SetDTString(3); sandbox calls exactly this at spawn --
  ** gamemodes/sandbox/gamemode/commands.lua:1057).  Driveable or chair; other
  ** entities are a no-op (GMod would raise a DT slot error there). */
  CBaseEntity *pEnt = luaL_checkentity(L, 1);
  Q_memset(pEnt->m_GMOD_String3.GetForModify(),0,512);
  Q_strncpy(pEnt->m_GMOD_String3.GetForModify(),pszClass,512);
#ifdef CLIENT_DLL
  C_PropVehicleDriveable *pDriveable = dynamic_cast<C_PropVehicleDriveable *>(pEnt);
#else
  CPropVehicleDriveable *pDriveable = dynamic_cast<CPropVehicleDriveable *>(pEnt);
#endif
  if ( pDriveable )
    pDriveable->HL2SB_SetVehicleClass(pszClass);
  else
    HL2SB_PodSetVehicleClass(pEnt, pszClass);
  return 0;
}

#ifndef CLIENT_DLL
static int Vehicle_SetVehicleEntryAnim (lua_State *L) {
  bool bOn = luaL_checkboolean(L, 2) != 0;

  /* HL2SB: real engine data - IDrivableVehicle::SetVehicleEntryAnim
  ** (vehicle_base.h:224). */
  IDrivableVehicle *driveable = dynamic_cast<IDrivableVehicle *>(luaL_checkvehicle(L, 1));
  if (driveable) driveable->SetVehicleEntryAnim(bOn);
  return 0;
}

static int Vehicle_SetWheelFriction (lua_State *L) {
  int iWheel = luaL_checkint(L, 2);
  float flFriction = (float)luaL_checknumber(L, 3);

  IPhysicsVehicleController *pController = VehicleController(luaL_checkvehicle(L, 1));
  if (pController && iWheel >= 0 && iWheel < pController->GetWheelCount())
    pController->SetWheelFriction(iWheel, flFriction);
  return 0;
}

static int Vehicle_StartEngine (lua_State *L) {
  bool bStart = luaL_checkboolean(L, 2) != 0;

  lua_Vehicle *pVehicle = luaL_checkvehicle(L, 1);
  CFourWheelVehiclePhysics *physics = VehiclePhysics(pVehicle);
  if (physics != NULL && VehicleController(pVehicle) != NULL)
  {
    if (bStart) physics->TurnOn();
    else physics->TurnOff();
  }
  return 0;
}

/*
** ===========================================================================
** VehicleParams / OperatingParams tables.
**
** Field names follow Garry's Mod: the top level and the axle members are the
** wiki's (Structures/VehicleParams, VehicleParamsAxle, VehicleParamsEngine), the
** body and steering members are the engine's own struct member names (they are
** not nested in this structure).  The axle members carry the struct prefix GMod
** uses for them (wheels_radius, suspension_springConstant, ...).
**
** These three live in the server realm only: the whole structure is produced by
** parsing the vehicle script, which is server-side.
** ===========================================================================
*/

static void LuaPushVehicleAxle (lua_State *L, const vehicle_axleparams_t &axle) {
  lua_newtable(L);
  LuaSetVector(L, "offset", axle.offset);
  LuaSetVector(L, "wheelOffset", axle.wheelOffset);
  LuaSetVector(L, "raytraceCenterOffset", axle.raytraceCenterOffset);
  LuaSetVector(L, "raytraceOffset", axle.raytraceOffset);
  LuaSetFloat(L, "torqueFactor", axle.torqueFactor);
  LuaSetFloat(L, "brakeFactor", axle.brakeFactor);

  LuaSetFloat(L, "wheels_radius", axle.wheels.radius);
  LuaSetFloat(L, "wheels_mass", axle.wheels.mass);
  LuaSetFloat(L, "wheels_inertia", axle.wheels.inertia);
  LuaSetFloat(L, "wheels_damping", axle.wheels.damping);
  LuaSetFloat(L, "wheels_rotdamping", axle.wheels.rotdamping);
  LuaSetFloat(L, "wheels_frictionScale", axle.wheels.frictionScale);
  LuaSetInt(L, "wheels_materialIndex", axle.wheels.materialIndex);
  LuaSetInt(L, "wheels_skidMaterialIndex", axle.wheels.skidMaterialIndex);
  LuaSetInt(L, "wheels_brakeMaterialIndex", axle.wheels.brakeMaterialIndex);
  LuaSetFloat(L, "wheels_springAdditionalLength", axle.wheels.springAdditionalLength);

  LuaSetFloat(L, "suspension_springConstant", axle.suspension.springConstant);
  LuaSetFloat(L, "suspension_springDamping", axle.suspension.springDamping);
  LuaSetFloat(L, "suspension_stabilizerConstant", axle.suspension.stabilizerConstant);
  LuaSetFloat(L, "suspension_springDampingCompression", axle.suspension.springDampingCompression);
  LuaSetFloat(L, "suspension_maxBodyForce", axle.suspension.maxBodyForce);
}

static void LuaPushVehicleParams (lua_State *L, const vehicleparams_t &params) {
  lua_newtable(L);
  LuaSetInt(L, "axleCount", params.axleCount);
  LuaSetInt(L, "wheelsPerAxle", params.wheelsPerAxle);

  lua_newtable(L);
  int nAxles = params.axleCount;
  if (nAxles < 0)
    nAxles = 0;
  if (nAxles > VEHICLE_MAX_AXLE_COUNT)
    nAxles = VEHICLE_MAX_AXLE_COUNT;
  for (int i = 0; i < nAxles; ++i) {
    LuaPushVehicleAxle(L, params.axles[i]);
    lua_rawseti(L, -2, i + 1);  /* GMod's axles table is 1-based in Lua */
  }
  lua_setfield(L, -2, "axles");

  lua_newtable(L);
  LuaSetVector(L, "massCenterOverride", params.body.massCenterOverride);
  LuaSetFloat(L, "massOverride", params.body.massOverride);
  LuaSetFloat(L, "addGravity", params.body.addGravity);
  LuaSetFloat(L, "tiltForce", params.body.tiltForce);
  LuaSetFloat(L, "tiltForceHeight", params.body.tiltForceHeight);
  LuaSetFloat(L, "counterTorqueFactor", params.body.counterTorqueFactor);
  LuaSetFloat(L, "keepUprightTorque", params.body.keepUprightTorque);
  LuaSetFloat(L, "maxAngularVelocity", params.body.maxAngularVelocity);
  lua_setfield(L, -2, "body");

  lua_newtable(L);
  LuaSetFloat(L, "horsepower", params.engine.horsepower);
  LuaSetFloat(L, "maxSpeed", params.engine.maxSpeed);
  LuaSetFloat(L, "maxRevSpeed", params.engine.maxRevSpeed);
  LuaSetFloat(L, "maxRPM", params.engine.maxRPM);
  LuaSetFloat(L, "axleRatio", params.engine.axleRatio);
  LuaSetFloat(L, "throttleTime", params.engine.throttleTime);
  LuaSetInt(L, "gearCount", params.engine.gearCount);
  lua_newtable(L);
  int nGears = params.engine.gearCount;
  if (nGears < 0)
    nGears = 0;
  if (nGears > VEHICLE_MAX_GEAR_COUNT)
    nGears = VEHICLE_MAX_GEAR_COUNT;
  for (int i = 0; i < nGears; ++i) {
    lua_pushnumber(L, params.engine.gearRatio[i]);
    lua_rawseti(L, -2, i + 1);
  }
  lua_setfield(L, -2, "gearRatio");
  LuaSetFloat(L, "shiftUpRPM", params.engine.shiftUpRPM);
  LuaSetFloat(L, "shiftDownRPM", params.engine.shiftDownRPM);
  LuaSetFloat(L, "boostForce", params.engine.boostForce);
  LuaSetFloat(L, "boostDuration", params.engine.boostDuration);
  LuaSetFloat(L, "boostDelay", params.engine.boostDelay);
  LuaSetFloat(L, "boostMaxSpeed", params.engine.boostMaxSpeed);
  LuaSetFloat(L, "autobrakeSpeedGain", params.engine.autobrakeSpeedGain);
  LuaSetFloat(L, "autobrakeSpeedFactor", params.engine.autobrakeSpeedFactor);
  LuaSetBool(L, "torqueBoost", params.engine.torqueBoost);
  LuaSetBool(L, "isAutoTransmission", params.engine.isAutoTransmission);
  lua_setfield(L, -2, "engine");

  lua_newtable(L);
  LuaSetFloat(L, "degreesSlow", params.steering.degreesSlow);
  LuaSetFloat(L, "degreesFast", params.steering.degreesFast);
  LuaSetFloat(L, "degreesBoost", params.steering.degreesBoost);
  LuaSetFloat(L, "steeringRateSlow", params.steering.steeringRateSlow);
  LuaSetFloat(L, "steeringRateFast", params.steering.steeringRateFast);
  LuaSetFloat(L, "steeringRestRateSlow", params.steering.steeringRestRateSlow);
  LuaSetFloat(L, "steeringRestRateFast", params.steering.steeringRestRateFast);
  LuaSetFloat(L, "speedSlow", params.steering.speedSlow);
  LuaSetFloat(L, "speedFast", params.steering.speedFast);
  LuaSetFloat(L, "turnThrottleReduceSlow", params.steering.turnThrottleReduceSlow);
  LuaSetFloat(L, "turnThrottleReduceFast", params.steering.turnThrottleReduceFast);
  LuaSetFloat(L, "brakeSteeringRateFactor", params.steering.brakeSteeringRateFactor);
  LuaSetFloat(L, "throttleSteeringRestRateFactor", params.steering.throttleSteeringRestRateFactor);
  LuaSetFloat(L, "powerSlideAccel", params.steering.powerSlideAccel);
  LuaSetFloat(L, "boostSteeringRestRateFactor", params.steering.boostSteeringRestRateFactor);
  LuaSetFloat(L, "boostSteeringRateFactor", params.steering.boostSteeringRateFactor);
  LuaSetFloat(L, "steeringExponent", params.steering.steeringExponent);
  LuaSetBool(L, "isSkidAllowed", params.steering.isSkidAllowed);
  LuaSetBool(L, "dustCloud", params.steering.dustCloud);
  lua_setfield(L, -2, "steering");
}

// Update existing physical parameters without changing wheel or gear counts.
static void LuaApplyVehicleParams (lua_State *L, int iTable, vehicleparams_t &params) {
  float flValue = 0.0f;
  bool bValue = false;

  if (!lua_istable(L, iTable))
    return;

  lua_getfield(L, iTable, "body");
  if (lua_istable(L, -1)) {
    int iBody = lua_gettop(L);
    lua_getfield(L, iBody, "massCenterOverride");
    if (lua_isuserdata(L, -1)) params.body.massCenterOverride = luaL_checkvector(L, -1);
    lua_pop(L, 1);
    if (LuaGetFloat(L, iBody, "massOverride", &flValue))          params.body.massOverride = flValue;
    if (LuaGetFloat(L, iBody, "addGravity", &flValue))           params.body.addGravity = flValue;
    if (LuaGetFloat(L, iBody, "tiltForce", &flValue))            params.body.tiltForce = flValue;
    if (LuaGetFloat(L, iBody, "tiltForceHeight", &flValue))      params.body.tiltForceHeight = flValue;
    if (LuaGetFloat(L, iBody, "counterTorqueFactor", &flValue))  params.body.counterTorqueFactor = flValue;
    if (LuaGetFloat(L, iBody, "keepUprightTorque", &flValue))    params.body.keepUprightTorque = flValue;
    if (LuaGetFloat(L, iBody, "maxAngularVelocity", &flValue))   params.body.maxAngularVelocity = flValue;
  }
  lua_pop(L, 1);

  lua_getfield(L, iTable, "engine");
  if (lua_istable(L, -1)) {
    int iEngine = lua_gettop(L);
    if (LuaGetFloat(L, iEngine, "horsepower", &flValue))    params.engine.horsepower = flValue;
    if (LuaGetFloat(L, iEngine, "maxSpeed", &flValue))      params.engine.maxSpeed = flValue;
    if (LuaGetFloat(L, iEngine, "maxRevSpeed", &flValue))   params.engine.maxRevSpeed = flValue;
    if (LuaGetFloat(L, iEngine, "boostMaxSpeed", &flValue)) params.engine.boostMaxSpeed = flValue;
    if (LuaGetFloat(L, iEngine, "maxRPM", &flValue))        params.engine.maxRPM = flValue;
    if (LuaGetFloat(L, iEngine, "axleRatio", &flValue))     params.engine.axleRatio = flValue;
    if (LuaGetFloat(L, iEngine, "throttleTime", &flValue))  params.engine.throttleTime = flValue;
    if (LuaGetFloat(L, iEngine, "shiftUpRPM", &flValue))    params.engine.shiftUpRPM = flValue;
    if (LuaGetFloat(L, iEngine, "shiftDownRPM", &flValue))  params.engine.shiftDownRPM = flValue;
    if (LuaGetFloat(L, iEngine, "boostForce", &flValue))    params.engine.boostForce = flValue;
    if (LuaGetFloat(L, iEngine, "boostDuration", &flValue)) params.engine.boostDuration = flValue;
    if (LuaGetFloat(L, iEngine, "boostDelay", &flValue))    params.engine.boostDelay = flValue;
    if (LuaGetFloat(L, iEngine, "autobrakeSpeedGain", &flValue))   params.engine.autobrakeSpeedGain = flValue;
    if (LuaGetFloat(L, iEngine, "autobrakeSpeedFactor", &flValue)) params.engine.autobrakeSpeedFactor = flValue;
    if (LuaGetBool(L, iEngine, "torqueBoost", &bValue))            params.engine.torqueBoost = bValue;
    if (LuaGetBool(L, iEngine, "isAutoTransmission", &bValue))     params.engine.isAutoTransmission = bValue;

    lua_getfield(L, iEngine, "gearRatio");
    if (lua_istable(L, -1)) {
      int nGears = params.engine.gearCount;
      if (nGears < 0)
        nGears = 0;
      if (nGears > VEHICLE_MAX_GEAR_COUNT)
        nGears = VEHICLE_MAX_GEAR_COUNT;
      for (int i = 0; i < nGears; ++i) {
        lua_rawgeti(L, -1, i + 1);
        if (lua_isnumber(L, -1))
          params.engine.gearRatio[i] = (float)lua_tonumber(L, -1);
        lua_pop(L, 1);
      }
    }
    lua_pop(L, 1);
  }
  lua_pop(L, 1);

  lua_getfield(L, iTable, "steering");
  if (lua_istable(L, -1)) {
    int iSteering = lua_gettop(L);
    if (LuaGetFloat(L, iSteering, "degreesSlow", &flValue))   params.steering.degreesSlow = flValue;
    if (LuaGetFloat(L, iSteering, "degreesFast", &flValue))   params.steering.degreesFast = flValue;
    if (LuaGetFloat(L, iSteering, "degreesBoost", &flValue))  params.steering.degreesBoost = flValue;
    if (LuaGetFloat(L, iSteering, "steeringRateSlow", &flValue))          params.steering.steeringRateSlow = flValue;
    if (LuaGetFloat(L, iSteering, "steeringRateFast", &flValue))          params.steering.steeringRateFast = flValue;
    if (LuaGetFloat(L, iSteering, "steeringRestRateSlow", &flValue))      params.steering.steeringRestRateSlow = flValue;
    if (LuaGetFloat(L, iSteering, "steeringRestRateFast", &flValue))      params.steering.steeringRestRateFast = flValue;
    if (LuaGetFloat(L, iSteering, "speedSlow", &flValue))                 params.steering.speedSlow = flValue;
    if (LuaGetFloat(L, iSteering, "speedFast", &flValue))                 params.steering.speedFast = flValue;
    if (LuaGetFloat(L, iSteering, "turnThrottleReduceSlow", &flValue))    params.steering.turnThrottleReduceSlow = flValue;
    if (LuaGetFloat(L, iSteering, "turnThrottleReduceFast", &flValue))    params.steering.turnThrottleReduceFast = flValue;
    if (LuaGetFloat(L, iSteering, "brakeSteeringRateFactor", &flValue))   params.steering.brakeSteeringRateFactor = flValue;
    if (LuaGetFloat(L, iSteering, "throttleSteeringRestRateFactor", &flValue)) params.steering.throttleSteeringRestRateFactor = flValue;
    if (LuaGetFloat(L, iSteering, "powerSlideAccel", &flValue))           params.steering.powerSlideAccel = flValue;
    if (LuaGetFloat(L, iSteering, "boostSteeringRestRateFactor", &flValue)) params.steering.boostSteeringRestRateFactor = flValue;
    if (LuaGetFloat(L, iSteering, "boostSteeringRateFactor", &flValue))   params.steering.boostSteeringRateFactor = flValue;
    if (LuaGetFloat(L, iSteering, "steeringExponent", &flValue))          params.steering.steeringExponent = flValue;
    if (LuaGetBool(L, iSteering, "isSkidAllowed", &bValue))               params.steering.isSkidAllowed = bValue;
    if (LuaGetBool(L, iSteering, "dustCloud", &bValue))                   params.steering.dustCloud = bValue;
  }
  lua_pop(L, 1);

  lua_getfield(L, iTable, "axles");
  if (lua_istable(L, -1)) {
    int nAxles = params.axleCount;
    if (nAxles < 0)
      nAxles = 0;
    if (nAxles > VEHICLE_MAX_AXLE_COUNT)
      nAxles = VEHICLE_MAX_AXLE_COUNT;
    for (int i = 0; i < nAxles; ++i) {
      lua_rawgeti(L, -1, i + 1);
      if (lua_istable(L, -1)) {
        int iAxle = lua_gettop(L);
        if (LuaGetFloat(L, iAxle, "wheels_inertia", &flValue)) params.axles[i].wheels.inertia = flValue;
        if (LuaGetFloat(L, iAxle, "wheels_damping", &flValue)) params.axles[i].wheels.damping = flValue;
        if (LuaGetFloat(L, iAxle, "wheels_rotdamping", &flValue)) params.axles[i].wheels.rotdamping = flValue;
        if (LuaGetFloat(L, iAxle, "wheels_materialIndex", &flValue)) params.axles[i].wheels.materialIndex = (int)flValue;
        if (LuaGetFloat(L, iAxle, "wheels_skidMaterialIndex", &flValue)) params.axles[i].wheels.skidMaterialIndex = (int)flValue;
        if (LuaGetFloat(L, iAxle, "wheels_brakeMaterialIndex", &flValue)) params.axles[i].wheels.brakeMaterialIndex = (int)flValue;
        if (LuaGetFloat(L, iAxle, "suspension_springDampingCompression", &flValue)) params.axles[i].suspension.springDampingCompression = flValue;
        if (LuaGetFloat(L, iAxle, "torqueFactor", &flValue))               params.axles[i].torqueFactor = flValue;
        if (LuaGetFloat(L, iAxle, "brakeFactor", &flValue))                params.axles[i].brakeFactor = flValue;
        if (LuaGetFloat(L, iAxle, "wheels_frictionScale", &flValue))       params.axles[i].wheels.frictionScale = flValue;
        if (LuaGetFloat(L, iAxle, "wheels_radius", &flValue))              params.axles[i].wheels.radius = flValue;
        if (LuaGetFloat(L, iAxle, "wheels_mass", &flValue))                params.axles[i].wheels.mass = flValue;
        if (LuaGetFloat(L, iAxle, "wheels_springAdditionalLength", &flValue)) params.axles[i].wheels.springAdditionalLength = flValue;
        if (LuaGetFloat(L, iAxle, "suspension_springConstant", &flValue))  params.axles[i].suspension.springConstant = flValue;
        if (LuaGetFloat(L, iAxle, "suspension_springDamping", &flValue))   params.axles[i].suspension.springDamping = flValue;
        if (LuaGetFloat(L, iAxle, "suspension_stabilizerConstant", &flValue)) params.axles[i].suspension.stabilizerConstant = flValue;
        if (LuaGetFloat(L, iAxle, "suspension_maxBodyForce", &flValue))    params.axles[i].suspension.maxBodyForce = flValue;
      }
      lua_pop(L, 1);
    }
  }
  lua_pop(L, 1);
}

static int Vehicle_GetVehicleParams (lua_State *L) {
  IPhysicsVehicleController *controller = VehicleController(luaL_checkvehicle(L, 1));
  if (!controller)
    return 0;
  LuaPushVehicleParams(L, controller->GetVehicleParams());
  return 1;
}

static int Vehicle_SetVehicleParams (lua_State *L) {
  lua_Vehicle *pVehicle = luaL_checkvehicle(L, 1);
  luaL_checktype(L, 2, LUA_TTABLE);

  /* HL2SB: real engine data - GetVehicleParamsForChange is the vphysics entry
  ** point for live tuning (public/vphysics/vehicles.h:84). */
  IPhysicsVehicleController *pController = VehicleController(pVehicle);
  if (pController != NULL)
    LuaApplyVehicleParams(L, 2, pController->GetVehicleParamsForChange());
  return 0;
}
#endif


static int Vehicle_GetVehicleViewPosition (lua_State *L) {
  CBaseEntity *entity = luaL_checkvehicle(L, 1);
  const int role = lua_isnumber(L, 2) ? (int)lua_tonumber(L, 2) : VEHICLE_ROLE_DRIVER;
#ifdef CLIENT_DLL
  IVehicle *vehicle = entity->GetClientVehicle();
#else
  IVehicle *vehicle = entity->GetServerVehicle();
#endif
  if (vehicle == NULL) return luaL_error(L, "Tried to use a NULL vehicle!");
  Vector origin = vec3_origin;
  QAngle angles = vec3_angle;
  float fov = 0.0f;
#ifdef CLIENT_DLL
  vehicle->GetVehicleViewPosition(role, &origin, &angles, &fov);
#else
  CBaseCombatCharacter *passenger = vehicle->GetPassenger(role);
  if (passenger && passenger->IsPlayer())
    vehicle->GetVehicleViewPosition(role, &origin, &angles, &fov);
#endif
  lua_pushvector(L, origin);
  lua_pushangle(L, angles);
  lua_pushnumber(L, fov);
  return 3;
}

#ifndef CLIENT_DLL
static int Vehicle_GetWheel (lua_State *L) {
  IPhysicsVehicleController *controller = VehicleController(luaL_checkvehicle(L, 1));
  if (!controller)
    return 0;
  const int iWheel = luaL_checkint(L, 2);
  if (iWheel < 0 || iWheel >= controller->GetWheelCount())
    return 0;
  lua_pushphysicsobject(L, controller->GetWheel(iWheel));
  return 1;
}

static int Vehicle_GetWheelBaseHeight (lua_State *L) {
  int iWheel = luaL_checkint(L, 2);

  CFourWheelVehiclePhysics *pPhysics = VehiclePhysics(luaL_checkvehicle(L, 1));
  lua_pushnumber(L, VehicleWheelIndexValid(pPhysics, iWheel) ? pPhysics->GetWheelBaseHeight(iWheel) : 0.0f);
  return 1;
}

static int Vehicle_GetWheelContactPoint (lua_State *L) {
  IPhysicsVehicleController *pController = VehicleController(luaL_checkvehicle(L, 1));
  if (!pController)
    return 0;
  int iWheel = luaL_checkint(L, 2);

  Vector vecContactPoint = vec3_origin;
  int iSurfaceProps = 0;
  bool bOnGround = false;

  if (iWheel >= 0 && iWheel < pController->GetWheelCount())
    bOnGround = pController->GetWheelContactPoint(iWheel, &vecContactPoint, &iSurfaceProps);

  lua_pushvector(L, vecContactPoint);
  lua_pushinteger(L, iSurfaceProps);
  lua_pushboolean(L, bOnGround);
  return 3;
}

static int Vehicle_GetWheelCount (lua_State *L) {
  IPhysicsVehicleController *controller = VehicleController(luaL_checkvehicle(L, 1));
  lua_pushinteger(L, controller ? controller->GetWheelCount() : 0);
  return 1;
}

static int Vehicle_GetWheelTotalHeight (lua_State *L) {
  int iWheel = luaL_checkint(L, 2);

  CFourWheelVehiclePhysics *pPhysics = VehiclePhysics(luaL_checkvehicle(L, 1));
  lua_pushnumber(L, VehicleWheelIndexValid(pPhysics, iWheel) ? pPhysics->GetWheelTotalHeight(iWheel) : 0.0f);
  return 1;
}
#endif


/*
** ===========================================================================
** The metatable.
** ===========================================================================
*/

static int Vehicle___index (lua_State *L) {
  const char *pszField = luaL_checkstring(L, 2);
  lua_Vehicle *pVehicle = lua_tovehicle(L, 1);

  if (pVehicle != NULL) {
    CBaseEntity *pEntity = VehicleToEntity(pVehicle);

    /* 1. Instance fields. */
    if (lua_isrefvalid(L, pEntity->m_nTableReference)) {
      lua_getref(L, pEntity->m_nTableReference);
      lua_getfield(L, -1, pszField);
      if (!lua_isnil(L, -1))
        return 1;
      lua_pop(L, 2);
    }

    /* 2..4. the class chain, in the same order CHL2MP_Player___index walks it:
    **       the Vehicle methods, then the CBaseAnimating ones, then the
    **       CBaseEntity ones (lua_pushentity installs CBaseEntity for every
    **       entity, so a vehicle has to reach it explicitly). */
    static const char *s_pszChain[] = {"Vehicle", "CBaseAnimating", "CBaseEntity"};
    for (int i = 0; i < ARRAYSIZE(s_pszChain); ++i) {
      luaL_getmetatable(L, s_pszChain[i]);
      if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        continue;
      }
      lua_getfield(L, -1, pszField);
      lua_remove(L, -2);
      if (!lua_isnil(L, -1))
        return 1;
      lua_pop(L, 1);
    }
  }

  /* 5. Everything else -- and every lookup on a removed vehicle -- is answered
  **    by CBaseEntity's own __index: it owns the engine field reads (m_iHealth,
  **    m_iClassname, ...) and the GMod-compatible behaviour for a NULL entity
  **    (IsValid answers false, every other key is a function answering false). */
  luaL_getmetatable(L, "CBaseEntity");
  if (!lua_istable(L, -1)) {
    lua_pop(L, 1);
    lua_pushnil(L);
    return 1;
  }
  lua_getfield(L, -1, "__index");
  lua_remove(L, -2);
  lua_pushvalue(L, 1);
  lua_pushvalue(L, 2);
  lua_call(L, 2, 1);
  return 1;
}

static int Vehicle___newindex (lua_State *L) {
  /* HL2SB: delegate to CBaseEntity's own __newindex.  It owns both halves of the
  ** behaviour a vehicle has to keep: the real engine fields (m_iHealth,
  ** m_iClassname, ...) and the per-entity fallback table. */
  luaL_getmetatable(L, "CBaseEntity");
  if (!lua_istable(L, -1)) {
    lua_pop(L, 1);
    return 0;
  }
  lua_getfield(L, -1, "__newindex");
  lua_remove(L, -2);
  lua_pushvalue(L, 1);
  lua_pushvalue(L, 2);
  lua_pushvalue(L, 3);
  lua_call(L, 3, 0);
  return 0;
}

static int Vehicle___eq (lua_State *L) {
  /* lua_toentity, not lua_tovehicle: the two operands may be a vehicle and a
  ** plain entity userdata for the same handle, and those are equal. */
  lua_pushboolean(L, lua_toentity(L, 1) == lua_toentity(L, 2));
  return 1;
}

static int Vehicle___tostring (lua_State *L) {
  lua_Vehicle *pVehicle = lua_tovehicle(L, 1);
  if (pVehicle == NULL)
    lua_pushstring(L, "NULL");
  else
    lua_pushfstring(L, "Vehicle: %d %s", pVehicle->entindex(), pVehicle->GetClassname());
  return 1;
}

// HL2SB: the reference Vehicle metatable carries its own IsVehicle
// (validates the argument, then answers true) and its own SetPos (the same
// SetAbsOrigin-based parent-aware placement the shared Entity:SetPos binding
// already implements).  Route the vehicle override to the entity handler so
// both spellings stay identical.
int CBaseEntity_SetPos (lua_State *L);

static int Vehicle_IsVehicle (lua_State *L) {
  luaL_checkvehicle(L, 1);
  lua_pushboolean( L, true );
  return 1;
}


static const luaL_Reg Vehiclemeta[] = {
  {"GetDriver", Vehicle_GetDriver},
  {"GetPassenger", Vehicle_GetPassenger},
  {"GetVehicleViewPosition", Vehicle_GetVehicleViewPosition},
  {"IsValidVehicle", Vehicle_IsValidVehicle},
  {"IsVehicle", Vehicle_IsVehicle},
#ifdef CLIENT_DLL
  {"GetAmmo", Vehicle_GetAmmo},
#endif
  {"SetPos", CBaseEntity_SetPos},
#ifndef CLIENT_DLL
  {"BoostTimeLeft", Vehicle_BoostTimeLeft},
  {"CheckExitPoint", Vehicle_CheckExitPoint},
  {"EnableEngine", Vehicle_EnableEngine},
  {"GetHLSpeed", Vehicle_GetHLSpeed},
  {"GetMaxSpeed", Vehicle_GetMaxSpeed},
  {"GetOperatingParams", Vehicle_GetOperatingParams},
  {"GetPassengerSeatPoint", Vehicle_GetPassengerSeatPoint},
  {"GetRPM", Vehicle_GetRPM},
  {"GetSpeed", Vehicle_GetSpeed},
  {"GetSteering", Vehicle_GetSteering},
  {"GetSteeringDegrees", Vehicle_GetSteeringDegrees},
  {"GetThrottle", Vehicle_GetThrottle},
  {"GetVehicleParams", Vehicle_GetVehicleParams},
  {"GetWheel", Vehicle_GetWheel},
  {"GetWheelBaseHeight", Vehicle_GetWheelBaseHeight},
  {"GetWheelContactPoint", Vehicle_GetWheelContactPoint},
  {"GetWheelCount", Vehicle_GetWheelCount},
  {"GetWheelTotalHeight", Vehicle_GetWheelTotalHeight},
  {"HasBoost", Vehicle_HasBoost},
  {"HasBrakePedal", Vehicle_HasBrakePedal},
  {"IsBoosting", Vehicle_IsBoosting},
  {"IsEngineEnabled", Vehicle_IsEngineEnabled},
  {"IsEngineStarted", Vehicle_IsEngineStarted},
  {"IsVehicleBodyInWater", Vehicle_IsVehicleBodyInWater},
  {"ReleaseHandbrake", Vehicle_ReleaseHandbrake},
  {"SetBoost", Vehicle_SetBoost},
  {"SetHandbrake", Vehicle_SetHandbrake},
  {"SetHasBrakePedal", Vehicle_SetHasBrakePedal},
  {"SetMaxReverseThrottle", Vehicle_SetMaxReverseThrottle},
  {"SetMaxThrottle", Vehicle_SetMaxThrottle},
  {"SetSpringLength", Vehicle_SetSpringLength},
  {"SetSteering", Vehicle_SetSteering},
  {"SetSteeringDegrees", Vehicle_SetSteeringDegrees},
  {"SetThrottle", Vehicle_SetThrottle},
  {"SetVehicleEntryAnim", Vehicle_SetVehicleEntryAnim},
  {"SetVehicleParams", Vehicle_SetVehicleParams},
  {"SetWheelFriction", Vehicle_SetWheelFriction},
  {"StartEngine", Vehicle_StartEngine},
#endif
  {"__index", Vehicle___index},
  {"__newindex", Vehicle___newindex},
  {"__eq", Vehicle___eq},
  {"__tostring", Vehicle___tostring},
  {NULL, NULL}
};


/*
** Open Vehicle object
*/
LUALIB_API int luaopen_Vehicle_shared (lua_State *L) {
  luaL_newmetatable(L, "Vehicle");
  luaL_register(L, NULL, Vehiclemeta);
  lua_pushstring(L, "entity");
  lua_setfield(L, -2, "__type");  /* metatable.__type = "entity" */
  return 1;
}
