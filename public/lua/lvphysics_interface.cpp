//========= Copyright © 1996-2005, Valve Corporation, All rights reserved. ============//
//
// Purpose: Public interfaces to vphysics DLL
//
// $NoKeywords: $
//=============================================================================//

#define lvphysics_interface_cpp

#include "cbase.h"
#include "vphysics_interface.h"
#include "vphysics/performance.h"
#include "vphysics/friction.h"
#include "vphysics/opgm_physicsobject_query.h"
#include "tier1/utlvector.h"
#include "tier1/KeyValues.h"
#include "tier1/utlbuffer.h"
#include "luamanager.h"
#include "inputsystem/ButtonCode.h"
#include "luasrclib.h"
#include "lvphysics_interface.h"
#include "lbaseentity_shared.h"
#include "vphysics/lperformance.h"
#include "mathlib/lvector.h"
#include "mathlib/vmatrix.h"
#include "igamesystem.h"
#include "physics_shared.h"
#include "mathlib/lvmatrix.h"
#include "worldsize.h"
#ifndef CLIENT_DLL
#include "physics_impact_damage.h"
#include "vehicle_base.h"
#include "vphysics/vehicles.h"
#else
#include "client_class.h"
#endif
#include "tier1/utlmap.h"
#include <climits>

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

/*
** access functions (stack -> C)
*/


struct LuaPhysicsObject {
  IPhysicsObject *object;
  uint64 generation;
};

static CUtlMap<IPhysicsObject *, uint64, int> s_LuaPhysicsObjects( DefLessFunc( IPhysicsObject * ) );
static uint64 s_NextLuaPhysicsGeneration = 0;

class CLuaPhysicsObjectSystem : public CAutoGameSystem {
public:
  CLuaPhysicsObjectSystem() : CAutoGameSystem( "LuaPhysicsObjects" ) {}
  void LevelShutdownPostEntity() override { s_LuaPhysicsObjects.RemoveAll(); }
};
static CLuaPhysicsObjectSystem s_LuaPhysicsObjectSystem;

void HL2SB_InvalidateLuaPhysicsObject( IPhysicsObject *object ) {
  if (object)
    s_LuaPhysicsObjects.Remove(object);
}

static bool LuaPhysicsObjectIsLive( IPhysicsObject *object ) {
  for (int i = 0; physics && object; ++i) {
    IPhysicsEnvironment *environment = physics->GetActiveEnvironmentByIndex(i);
    if (!environment)
      return false;
    int count = 0;
    const IPhysicsObject **objects = environment->GetObjectList(&count);
    for (int n = count - 1; n >= 0; --n) {
      if (objects[n] == object)
        return true;
    }
  }
  return false;
}

LUA_API lua_IPhysicsObject *lua_tophysicsobject (lua_State *L, int idx) {
  if (lua_rawlen(L, idx) != sizeof(LuaPhysicsObject))
    return NULL;
  const LuaPhysicsObject *handle = static_cast<LuaPhysicsObject *>(luaL_testudata(L, idx, "IPhysicsObject"));
  if (!handle || !handle->object)
    return NULL;
  const int index = s_LuaPhysicsObjects.Find(handle->object);
  return s_LuaPhysicsObjects.IsValidIndex(index) &&
      s_LuaPhysicsObjects[index] == handle->generation ? handle->object : NULL;
}


LUA_API lua_surfacephysicsparams_t lua_tosurfacephysicsparams (lua_State *L, int idx) {
  luaL_checktype(L, idx, LUA_TTABLE);
  surfacephysicsparams_t physics;
  lua_getfield(L, idx, "friction");
  if (!lua_isnil(L, -1))
    physics.friction = luaL_checknumber(L, -1);
  else
    physics.friction = 0;
  lua_pop(L, 1);
  lua_getfield(L, idx, "elasticity");
  if (!lua_isnil(L, -1))
    physics.elasticity = luaL_checknumber(L, -1);
  else
    physics.elasticity = 0;
  lua_pop(L, 1);
  lua_getfield(L, idx, "density");
  if (!lua_isnil(L, -1))
    physics.density = luaL_checknumber(L, -1);
  else
    physics.density = 0;
  lua_pop(L, 1);
  lua_getfield(L, idx, "thickness");
  if (!lua_isnil(L, -1))
    physics.thickness = luaL_checknumber(L, -1);
  else
    physics.thickness = 0;
  lua_pop(L, 1);
  lua_getfield(L, idx, "dampening");
  if (!lua_isnil(L, -1))
    physics.dampening = luaL_checknumber(L, -1);
  else
    physics.dampening = 0;
  lua_pop(L, 1);
  return physics;
}


LUA_API lua_surfaceaudioparams_t lua_tosurfaceaudioparams (lua_State *L, int idx) {
  luaL_checktype(L, idx, LUA_TTABLE);
  surfaceaudioparams_t audio;
  lua_getfield(L, idx, "reflectivity");
  if (!lua_isnil(L, -1))
    audio.reflectivity = luaL_checknumber(L, -1);
  else
    audio.reflectivity = 0;
  lua_pop(L, 1);
  lua_getfield(L, idx, "hardnessFactor");
  if (!lua_isnil(L, -1))
    audio.hardnessFactor = luaL_checknumber(L, -1);
  else
    audio.hardnessFactor = 0;
  lua_pop(L, 1);
  lua_getfield(L, idx, "roughnessFactor");
  if (!lua_isnil(L, -1))
    audio.roughnessFactor = luaL_checknumber(L, -1);
  else
    audio.roughnessFactor = 0;
  lua_pop(L, 1);

  lua_getfield(L, idx, "roughThreshold");
  if (!lua_isnil(L, -1))
    audio.roughThreshold = luaL_checknumber(L, -1);
  else
    audio.roughThreshold = 0;
  lua_pop(L, 1);
  lua_getfield(L, idx, "hardThreshold");
  if (!lua_isnil(L, -1))
    audio.hardThreshold = luaL_checknumber(L, -1);
  else
    audio.hardThreshold = 0;
  lua_pop(L, 1);
  lua_getfield(L, idx, "hardVelocityThreshold");
  if (!lua_isnil(L, -1))
    audio.hardVelocityThreshold = luaL_checknumber(L, -1);
  else
    audio.hardVelocityThreshold = 0;
  lua_pop(L, 1);
  return audio;
}


LUA_API lua_surfacesoundnames_t lua_tosurfacesoundnames (lua_State *L, int idx) {
  luaL_checktype(L, idx, LUA_TTABLE);
  surfacesoundnames_t sounds;
  lua_getfield(L, idx, "stepleft");
  if (!lua_isnil(L, -1))
    sounds.stepleft = (unsigned short)luaL_checkinteger(L, -1);
  else
    sounds.stepleft = 0;
  lua_pop(L, 1);
  lua_getfield(L, idx, "stepright");
  if (!lua_isnil(L, -1))
    sounds.stepright = (unsigned short)luaL_checkinteger(L, -1);
  else
    sounds.stepright = 0;
  lua_pop(L, 1);

  lua_getfield(L, idx, "impactSoft");
  if (!lua_isnil(L, -1))
    sounds.impactSoft = (unsigned short)luaL_checkinteger(L, -1);
  else
    sounds.impactSoft = 0;
  lua_pop(L, 1);
  lua_getfield(L, idx, "impactHard");
  if (!lua_isnil(L, -1))
    sounds.impactHard = (unsigned short)luaL_checkinteger(L, -1);
  else
    sounds.impactHard = 0;
  lua_pop(L, 1);

  lua_getfield(L, idx, "scrapeSmooth");
  if (!lua_isnil(L, -1))
    sounds.scrapeSmooth = (unsigned short)luaL_checkinteger(L, -1);
  else
    sounds.scrapeSmooth = 0;
  lua_pop(L, 1);
  lua_getfield(L, idx, "scrapeRough");
  if (!lua_isnil(L, -1))
    sounds.scrapeRough = (unsigned short)luaL_checkinteger(L, -1);
  else
    sounds.scrapeRough = 0;
  lua_pop(L, 1);

  lua_getfield(L, idx, "bulletImpact");
  if (!lua_isnil(L, -1))
    sounds.bulletImpact = (unsigned short)luaL_checkinteger(L, -1);
  else
    sounds.bulletImpact = 0;
  lua_pop(L, 1);
  lua_getfield(L, idx, "rolling");
  if (!lua_isnil(L, -1))
    sounds.rolling = (unsigned short)luaL_checkinteger(L, -1);
  else
    sounds.rolling = 0;
  lua_pop(L, 1);

  lua_getfield(L, idx, "breakSound");
  if (!lua_isnil(L, -1))
    sounds.breakSound = (unsigned short)luaL_checkinteger(L, -1);
  else
    sounds.breakSound = 0;
  lua_pop(L, 1);
  lua_getfield(L, idx, "strainSound");
  if (!lua_isnil(L, -1))
    sounds.strainSound = (unsigned short)luaL_checkinteger(L, -1);
  else
    sounds.strainSound = 0;
  lua_pop(L, 1);
  return sounds;
}


LUA_API lua_surfacesoundhandles_t lua_tosurfacesoundhandles (lua_State *L, int idx) {
  luaL_checktype(L, idx, LUA_TTABLE);
  surfacesoundhandles_t soundhandles;
  lua_getfield(L, idx, "stepleft");
  if (!lua_isnil(L, -1))
    soundhandles.stepleft = (short)luaL_checkinteger(L, -1);
  else
    soundhandles.stepleft = 0;
  lua_pop(L, 1);
  lua_getfield(L, idx, "stepright");
  if (!lua_isnil(L, -1))
    soundhandles.stepright = (short)luaL_checkinteger(L, -1);
  else
    soundhandles.stepright = 0;
  lua_pop(L, 1);

  lua_getfield(L, idx, "impactSoft");
  if (!lua_isnil(L, -1))
    soundhandles.impactSoft = (short)luaL_checkinteger(L, -1);
  else
    soundhandles.impactSoft = 0;
  lua_pop(L, 1);
  lua_getfield(L, idx, "impactHard");
  if (!lua_isnil(L, -1))
    soundhandles.impactHard = (short)luaL_checkinteger(L, -1);
  else
    soundhandles.impactHard = 0;
  lua_pop(L, 1);

  lua_getfield(L, idx, "scrapeSmooth");
  if (!lua_isnil(L, -1))
    soundhandles.scrapeSmooth = (short)luaL_checkinteger(L, -1);
  else
    soundhandles.scrapeSmooth = 0;
  lua_pop(L, 1);
  lua_getfield(L, idx, "scrapeRough");
  if (!lua_isnil(L, -1))
    soundhandles.scrapeRough = (short)luaL_checkinteger(L, -1);
  else
    soundhandles.scrapeRough = 0;
  lua_pop(L, 1);

  lua_getfield(L, idx, "bulletImpact");
  if (!lua_isnil(L, -1))
    soundhandles.bulletImpact = (short)luaL_checkinteger(L, -1);
  else
    soundhandles.bulletImpact = 0;
  lua_pop(L, 1);
  lua_getfield(L, idx, "rolling");
  if (!lua_isnil(L, -1))
    soundhandles.rolling = (short)luaL_checkinteger(L, -1);
  else
    soundhandles.rolling = 0;
  lua_pop(L, 1);

  lua_getfield(L, idx, "breakSound");
  if (!lua_isnil(L, -1))
    soundhandles.breakSound = (short)luaL_checkinteger(L, -1);
  else
    soundhandles.breakSound = 0;
  lua_pop(L, 1);
  lua_getfield(L, idx, "strainSound");
  if (!lua_isnil(L, -1))
    soundhandles.strainSound = (short)luaL_checkinteger(L, -1);
  else
    soundhandles.strainSound = 0;
  lua_pop(L, 1);
  return soundhandles;
}


LUA_API lua_surfacegameprops_t lua_tosurfacegameprops (lua_State *L, int idx) {
  luaL_checktype(L, idx, LUA_TTABLE);
  surfacegameprops_t game;
  lua_getfield(L, idx, "maxSpeedFactor");
  if (!lua_isnil(L, -1))
    game.maxSpeedFactor = luaL_checknumber(L, -1);
  else
    game.maxSpeedFactor = 0;
  lua_pop(L, 1);
  lua_getfield(L, idx, "jumpFactor");
  if (!lua_isnil(L, -1))
    game.jumpFactor = luaL_checknumber(L, -1);
  else
    game.jumpFactor = 0;
  lua_pop(L, 1);

  lua_getfield(L, idx, "material");
  if (!lua_isnil(L, -1))
    game.material = (unsigned short)luaL_checkinteger(L, -1);
  else
    game.material = 0;
  lua_pop(L, 1);

  lua_getfield(L, idx, "climbable");
  if (!lua_isnil(L, -1))
    game.climbable = (unsigned char)luaL_checkinteger(L, -1);
  else
    game.climbable = 0;
  lua_pop(L, 1);
  lua_getfield(L, idx, "pad");
  if (!lua_isnil(L, -1))
    game.pad = (unsigned char)luaL_checkinteger(L, -1);
  else
    game.pad = 0;
  lua_pop(L, 1);
  return game;
}


#pragma warning (disable : 4701)


LUA_API lua_surfacedata_t lua_tosurfacedata (lua_State *L, int idx) {
  luaL_checktype(L, idx, LUA_TTABLE);
  surfacedata_t surface;
  lua_getfield(L, idx, "physics");
  if (!lua_isnil(L, -1))
    surface.physics = lua_tosurfacephysicsparams(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "audio");
  if (!lua_isnil(L, -1))
    surface.audio = lua_tosurfaceaudioparams(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "sounds");
  if (!lua_isnil(L, -1))
    surface.sounds = lua_tosurfacesoundnames(L, -1);
  lua_pop(L, 1);
  lua_getfield(L, idx, "game");
  if (!lua_isnil(L, -1))
    surface.game = lua_tosurfacegameprops(L, -1);
  lua_pop(L, 1);

  lua_getfield(L, idx, "soundhandles");
  if (!lua_isnil(L, -1))
    surface.soundhandles = lua_tosurfacesoundhandles(L, -1);
  lua_pop(L, 1);
  return surface;
}


LUA_API lua_IPhysicsSurfaceProps *lua_tophysicssurfaceprops (lua_State *L, int idx) {
  lua_IPhysicsSurfaceProps **ppProps = (lua_IPhysicsSurfaceProps **)lua_touserdata(L, idx);
  return *ppProps;
}



/*
** push functions (C -> stack)
*/


LUA_API void lua_pushphysicsobject (lua_State *L, lua_IPhysicsObject *pPhysicsObject) {
  // HL2SB GMod compat (2026-09-20, Nuke Pack): a physics-less entity's
  // GetPhysicsObject() used to push NIL, so the stock addon idiom
  //     local phys = ent:GetPhysicsObject()
  //     if ( phys:IsValid() ) then ... end        -- sent_nuke/init.lua:25
  // died on "attempt to index a nil value (local 'phys')".  GMod hands back a
  // NULL physics object whose IsValid() is false and whose other methods throw
  // the classic "Tried to use a NULL physics object!" -- mirror that here.
  LuaPhysicsObject *handle = static_cast<LuaPhysicsObject *>(lua_newuserdata(L, sizeof(LuaPhysicsObject)));
  handle->object = NULL;
  handle->generation = 0;
  if (pPhysicsObject) {
    int index = s_LuaPhysicsObjects.Find(pPhysicsObject);
    if (!s_LuaPhysicsObjects.IsValidIndex(index) && LuaPhysicsObjectIsLive(pPhysicsObject))
      index = s_LuaPhysicsObjects.Insert(pPhysicsObject, ++s_NextLuaPhysicsGeneration);
    if (s_LuaPhysicsObjects.IsValidIndex(index)) {
      handle->object = pPhysicsObject;
      handle->generation = s_LuaPhysicsObjects[index];
    }
  }
  luaL_getmetatable(L, "IPhysicsObject");
  lua_setmetatable(L, -2);
}


LUA_API void lua_pushsurfacephysicsparams (lua_State *L, lua_surfacephysicsparams_t *pphysics) {
  lua_newtable(L);
  lua_pushnumber(L, pphysics->friction);
  lua_setfield(L, -2, "friction");
  lua_pushnumber(L, pphysics->elasticity);
  lua_setfield(L, -2, "elasticity");
  lua_pushnumber(L, pphysics->density);
  lua_setfield(L, -2, "density");
  lua_pushnumber(L, pphysics->thickness);
  lua_setfield(L, -2, "thickness");
  lua_pushnumber(L, pphysics->dampening);
  lua_setfield(L, -2, "dampening");
}


LUA_API void lua_pushsurfaceaudioparams (lua_State *L, lua_surfaceaudioparams_t *paudio) {
  lua_newtable(L);
  lua_pushnumber(L, paudio->reflectivity);
  lua_setfield(L, -2, "reflectivity");
  lua_pushnumber(L, paudio->hardnessFactor);
  lua_setfield(L, -2, "hardnessFactor");
  lua_pushnumber(L, paudio->roughnessFactor);
  lua_setfield(L, -2, "roughnessFactor");

  lua_pushnumber(L, paudio->roughThreshold);
  lua_setfield(L, -2, "roughThreshold");
  lua_pushnumber(L, paudio->hardThreshold);
  lua_setfield(L, -2, "hardThreshold");
  lua_pushnumber(L, paudio->hardVelocityThreshold);
  lua_setfield(L, -2, "hardVelocityThreshold");
}


LUA_API void lua_pushsurfacesoundnames (lua_State *L, lua_surfacesoundnames_t *psounds) {
  lua_newtable(L);
  lua_pushinteger(L, psounds->stepleft);
  lua_setfield(L, -2, "stepleft");
  lua_pushinteger(L, psounds->stepright);
  lua_setfield(L, -2, "stepright");

  lua_pushinteger(L, psounds->impactSoft);
  lua_setfield(L, -2, "impactSoft");
  lua_pushinteger(L, psounds->impactHard);
  lua_setfield(L, -2, "impactHard");

  lua_pushinteger(L, psounds->scrapeSmooth);
  lua_setfield(L, -2, "scrapeSmooth");
  lua_pushinteger(L, psounds->scrapeRough);
  lua_setfield(L, -2, "scrapeRough");

  lua_pushinteger(L, psounds->bulletImpact);
  lua_setfield(L, -2, "bulletImpact");
  lua_pushinteger(L, psounds->rolling);
  lua_setfield(L, -2, "rolling");

  lua_pushinteger(L, psounds->breakSound);
  lua_setfield(L, -2, "breakSound");
  lua_pushinteger(L, psounds->strainSound);
  lua_setfield(L, -2, "strainSound");
}


LUA_API void lua_pushsurfacesoundhandles (lua_State *L, lua_surfacesoundhandles_t *psoundhandles) {
  lua_newtable(L);
  lua_pushinteger(L, psoundhandles->stepleft);
  lua_setfield(L, -2, "stepleft");
  lua_pushinteger(L, psoundhandles->stepright);
  lua_setfield(L, -2, "stepright");

  lua_pushinteger(L, psoundhandles->impactSoft);
  lua_setfield(L, -2, "impactSoft");
  lua_pushinteger(L, psoundhandles->impactHard);
  lua_setfield(L, -2, "impactHard");

  lua_pushinteger(L, psoundhandles->scrapeSmooth);
  lua_setfield(L, -2, "scrapeSmooth");
  lua_pushinteger(L, psoundhandles->scrapeRough);
  lua_setfield(L, -2, "scrapeRough");

  lua_pushinteger(L, psoundhandles->bulletImpact);
  lua_setfield(L, -2, "bulletImpact");
  lua_pushinteger(L, psoundhandles->rolling);
  lua_setfield(L, -2, "rolling");

  lua_pushinteger(L, psoundhandles->breakSound);
  lua_setfield(L, -2, "breakSound");
  lua_pushinteger(L, psoundhandles->strainSound);
  lua_setfield(L, -2, "strainSound");
}


LUA_API void lua_pushsurfacegameprops (lua_State *L, lua_surfacegameprops_t *pgame) {
  lua_newtable(L);
  lua_pushnumber(L, pgame->maxSpeedFactor);
  lua_setfield(L, -2, "maxSpeedFactor");
  lua_pushnumber(L, pgame->jumpFactor);
  lua_setfield(L, -2, "jumpFactor");

  lua_pushinteger(L, pgame->material);
  lua_setfield(L, -2, "material");

  lua_pushinteger(L, pgame->climbable);
  lua_setfield(L, -2, "climbable");
  lua_pushinteger(L, pgame->pad);
  lua_setfield(L, -2, "pad");
}


LUA_API void lua_pushsurfacedata (lua_State *L, lua_surfacedata_t *psurface) {
  lua_newtable(L);
  lua_pushsurfacephysicsparams(L, &psurface->physics);
  lua_setfield(L, -2, "physics");
  lua_pushsurfaceaudioparams(L, &psurface->audio);
  lua_setfield(L, -2, "audio");
  lua_pushsurfacesoundnames(L, &psurface->sounds);
  lua_setfield(L, -2, "sounds");
  lua_pushsurfacegameprops(L, &psurface->game);
  lua_setfield(L, -2, "game");

  lua_pushsurfacesoundhandles(L, &psurface->soundhandles);
  lua_setfield(L, -2, "soundhandles");
}


LUA_API void lua_pushphysicssurfaceprops (lua_State *L, lua_IPhysicsSurfaceProps *pProps) {
  if (pProps == NULL)
    lua_pushnil(L);
  else {
    lua_IPhysicsSurfaceProps **ppProps = (lua_IPhysicsSurfaceProps **)lua_newuserdata(L, sizeof(pProps));
    *ppProps = pProps;
    luaL_getmetatable(L, "IPhysicsSurfaceProps");
    lua_setmetatable(L, -2);
  }
}


LUALIB_API lua_IPhysicsObject *luaL_checkphysicsobject (lua_State *L, int narg) {
  luaL_checkudata(L, narg, "IPhysicsObject");
  lua_IPhysicsObject *d = lua_tophysicsobject(L, narg);
  // HL2SB GMod compat: a NULL physics OBJECT (physics-less entity) is a real
  // sentinel since lua_pushphysicsobject stopped pushing nil -- anything but
  // IsValid() throws GMod's message instead of dereferencing it.
  if (d == NULL)
    luaL_error(L, "Tried to use a NULL physics object!");
  return d;
}


/*
** OpenGMod PhysObj argument helpers.
**
** GMod reads PhysObj boolean arguments by truthiness, so nil and an omitted
** argument mean false rather than raising a type error.
*/
static bool OPGM_PhysObjArgBool (lua_State *L, int narg) {
  return lua_toboolean(L, narg) != 0;
}

/*
** GMod rejects SetPos, SetAngles and UpdateShadow targets outside these
** limits and prints a message instead of moving the object. The position
** bound is eight times the map coordinate limit; the angle bound is the
** square of 360000 degrees. Comparisons fail for NaN, so NaN is rejected too.
*/
static bool OPGM_PhysObjPositionIsReasonable (const Vector &position) {
  const float limit = MAX_COORD_FLOAT * 8.0f;
  for (int i = 0; i < 3; ++i) {
    if (!(position[i] > -limit && position[i] < limit))
      return false;
  }
  return true;
}

static bool OPGM_PhysObjAnglesAreReasonable (const QAngle &angles) {
  const float limit = (float)(360000.0 * 360000.0);
  for (int i = 0; i < 3; ++i) {
    if (!(angles[i] > -limit && angles[i] < limit))
      return false;
  }
  return true;
}

/*
** The jeep and APC skip direct pose updates so the chassis and wheels
** stay together. The base prop_vehicle class does not opt into this.
*/
static bool OPGM_PhysObjOwnerHasWheelPhysics (IPhysicsObject *object) {
  CBaseEntity *owner = static_cast<CBaseEntity *>(object->GetGameData());
  if (!owner)
    return false;
#ifdef CLIENT_DLL
  ClientClass *clientClass = owner->GetClientClass();
  if (!clientClass)
    return false;
  const char *name = clientClass->GetName();
  return !Q_strcmp(name, "CPropJeep") || !Q_strcmp(name, "CPropJeepEpisodic");
#else
  CPropVehicle *vehicle = dynamic_cast<CPropVehicle *>(owner);
  return vehicle && (vehicle->GetVehicleType() & VEHICLE_TYPE_CAR_WHEELS) != 0 &&
      (vehicle->ClassMatches("prop_vehicle_jeep") ||
       vehicle->ClassMatches("prop_vehicle_jeep_old") ||
       vehicle->ClassMatches("prop_vehicle_apc"));
#endif
}


LUALIB_API lua_IPhysicsSurfaceProps *luaL_checkphysicssurfaceprops (lua_State *L, int narg) {
  lua_IPhysicsSurfaceProps **d = (lua_IPhysicsSurfaceProps **)luaL_checkudata(L, narg, "IPhysicsSurfaceProps");
  return *d;
}


static int physenv_CleanupDeleteList (lua_State *L) {
  physenv->CleanupDeleteList();
  return 0;
}

static int physenv_ClearStats (lua_State *L) {
  physenv->ClearStats();
  return 0;
}

static int physenv_DebugCheckContacts (lua_State *L) {
  physenv->DebugCheckContacts();
  return 0;
}

static int physenv_GetActiveObjectCount (lua_State *L) {
  lua_pushnumber(L, physenv->GetActiveObjectCount());
  return 1;
}

static int physenv_GetAirDensity (lua_State *L) {
  if (!physenv)
    return 0;
  lua_pushnumber(L, physenv->GetAirDensity());
  return 1;
}

static int physenv_GetGravity (lua_State *L) {
  if (!physenv)
    return 0;
  Vector pGravityVector;
  physenv->GetGravity(&pGravityVector);
  lua_pushvector(L, pGravityVector);
  return 1;
}

static int physenv_GetNextFrameTime (lua_State *L) {
  lua_pushnumber(L, physenv->GetNextFrameTime());
  return 1;
}

static const struct {
  const char *name;
  int physics_performanceparams_t::*member;
} s_PhysPerformanceInts[] = {
  {"MaxCollisionsPerObjectPerTimestep", &physics_performanceparams_t::maxCollisionsPerObjectPerTimestep},
  {"MaxCollisionChecksPerTimestep", &physics_performanceparams_t::maxCollisionChecksPerTimestep},
};

static const struct {
  const char *name;
  float physics_performanceparams_t::*member;
} s_PhysPerformanceFloats[] = {
  {"MaxVelocity", &physics_performanceparams_t::maxVelocity},
  {"MaxAngularVelocity", &physics_performanceparams_t::maxAngularVelocity},
  {"LookAheadTimeObjectsVsWorld", &physics_performanceparams_t::lookAheadTimeObjectsVsWorld},
  {"LookAheadTimeObjectsVsObject", &physics_performanceparams_t::lookAheadTimeObjectsVsObject},
  {"MinFrictionMass", &physics_performanceparams_t::minFrictionMass},
  {"MaxFrictionMass", &physics_performanceparams_t::maxFrictionMass},
};

static int physenv_GetPerformanceSettings (lua_State *L) {
  if (!physenv)
    return 0;
  physics_performanceparams_t settings;
  physenv->GetPerformanceSettings(&settings);
  lua_pushperformanceparams(L, &settings);
  // Keep lowercase keys exposed by Box and return GMod's documented keys.
  lua_pushinteger(L, settings.maxCollisionsPerObjectPerTimestep);
  lua_setfield(L, -2, "maxCollisionsPerObjectPerTimestep");
  for (const auto &field : s_PhysPerformanceInts) {
    lua_pushnumber(L, static_cast<float>(settings.*field.member));
    lua_setfield(L, -2, field.name);
  }
  for (const auto &field : s_PhysPerformanceFloats) {
    lua_pushnumber(L, settings.*field.member);
    lua_setfield(L, -2, field.name);
  }
  return 1;
}

static int physenv_GetSimulationTime (lua_State *L) {
  lua_pushnumber(L, physenv->GetSimulationTime());
  return 1;
}

static int physenv_GetSimulationTimestep (lua_State *L) {
  lua_pushnumber(L, physenv->GetSimulationTimestep());
  return 1;
}

static int physenv_IsInSimulation (lua_State *L) {
  lua_pushboolean(L, physenv->IsInSimulation());
  return 1;
}

static int physenv_PostRestore (lua_State *L) {
  physenv->PostRestore();
  return 0;
}

static int physenv_ResetSimulationClock (lua_State *L) {
  physenv->ResetSimulationClock();
  return 0;
}

static int physenv_SetAirDensity (lua_State *L) {
  if (physenv)
    physenv->SetAirDensity(luaL_checknumber(L, 1));
  return 0;
}

static int physenv_SetGravity (lua_State *L) {
  if (physenv)
    physenv->SetGravity(luaL_checkvector(L, 1));
  return 0;
}

static int physenv_SetPerformanceSettings (lua_State *L) {
  IPhysicsEnvironment *environment = physenv;
  if (!environment)
    return 0;
  luaL_checktype(L, 1, LUA_TTABLE);
  physics_performanceparams_t settings;
  environment->GetPerformanceSettings(&settings);
  for (const auto &field : s_PhysPerformanceInts) {
    lua_getfield(L, 1, field.name);
    if (lua_type(L, -1) == LUA_TNUMBER) {
      const double value = lua_tonumber(L, -1);
      // Match x64 truncation without invoking undefined C++ conversion.
      settings.*field.member = value > static_cast<double>(INT_MIN) - 1.0 &&
                                value < static_cast<double>(INT_MAX) + 1.0
                                ? static_cast<int>(value) : INT_MIN;
    }
    lua_pop(L, 1);
  }
  for (const auto &field : s_PhysPerformanceFloats) {
    lua_getfield(L, 1, field.name);
    if (lua_type(L, -1) == LUA_TNUMBER)
      settings.*field.member = static_cast<float>(lua_tonumber(L, -1));
    lua_pop(L, 1);
  }
  if (physenv == environment)
    environment->SetPerformanceSettings(&settings);
  return 0;
}

static int physenv_SetQuickDelete (lua_State *L) {
  physenv->SetQuickDelete(luaL_checkboolean(L, 1));
  return 0;
}

static int physenv_SetSimulationTimestep (lua_State *L) {
  physenv->SetSimulationTimestep(luaL_checknumber(L, 1));
  return 0;
}

static int physenv_Simulate (lua_State *L) {
  physenv->Simulate(luaL_checknumber(L, 1));
  return 0;
}

extern bool OPGM_PhysicsIsPaused();
extern void OPGM_PhysicsSetPaused(bool paused);
extern float OPGM_PhysicsGetTimeScale();
extern void OPGM_PhysicsSetTimeScale(float scale);
extern double OPGM_PhysicsGetLastSimulationTime();

static int physenv_AddSurfaceData (lua_State *L) {
  const char *data = luaL_checkstring(L, 1);
  if (!physprops)
    return 0;

  KeyValues::AutoDelete root("physenv.AddSurfaceData");
  CUtlBuffer wrapped(0, 0, CUtlBuffer::TEXT_BUFFER);
  wrapped.Printf("AddSurfaceData {%s}", data);
  wrapped.PutChar('\0');
  if (!root->LoadFromBuffer("physenv.AddSurfaceData", wrapped))
    return 0;

  CUtlBuffer surfaces(0, 0, CUtlBuffer::TEXT_BUFFER);
  for (KeyValues *surface = root->GetFirstSubKey(); surface; surface = surface->GetNextKey()) {
    surface->SetString("elasticity", surface->GetString("elasticity", "0.25"));
    surface->RecursiveSaveToFile(surfaces, 0);
  }
  surfaces.PutChar('\0');

  static unsigned int nextSurfaceFile;
  char filename[64];
  Q_snprintf(filename, sizeof(filename), "scripts/lua_surfaceproperties%u.txt", nextSurfaceFile++);
  physprops->ParseSurfaceData(filename, static_cast<const char *>(surfaces.Base()));
  return 0;
}

static int physenv_GetLastSimulationTime (lua_State *L) {
  lua_pushnumber(L, OPGM_PhysicsGetLastSimulationTime());
  return 1;
}

static int physenv_GetPhysicsPaused (lua_State *L) {
  lua_pushboolean(L, OPGM_PhysicsIsPaused());
  return 1;
}

static int physenv_SetPhysicsPaused (lua_State *L) {
  OPGM_PhysicsSetPaused(lua_toboolean(L, 1) != 0);
  return 0;
}

static int physenv_GetTimeScale (lua_State *L) {
  lua_pushnumber(L, OPGM_PhysicsGetTimeScale());
  return 1;
}

static int physenv_SetTimeScale (lua_State *L) {
  OPGM_PhysicsSetTimeScale(static_cast<float>(luaL_checknumber(L, 1)));
  return 0;
}


static const luaL_Reg physenvlib[] = {
  {"AddSurfaceData",  physenv_AddSurfaceData},
  {"CleanupDeleteList",  physenv_CleanupDeleteList},
  {"ClearStats",  physenv_ClearStats},
  {"DebugCheckContacts",  physenv_DebugCheckContacts},
  {"GetActiveObjectCount",  physenv_GetActiveObjectCount},
  {"GetAirDensity",  physenv_GetAirDensity},
  {"GetGravity",  physenv_GetGravity},
  {"GetLastSimulationTime",  physenv_GetLastSimulationTime},
  {"GetNextFrameTime",  physenv_GetNextFrameTime},
  {"GetPerformanceSettings",  physenv_GetPerformanceSettings},
  {"GetPhysicsPaused",  physenv_GetPhysicsPaused},
  {"GetSimulationTime",  physenv_GetSimulationTime},
  {"GetSimulationTimestep",  physenv_GetSimulationTimestep},
  {"GetTimeScale",  physenv_GetTimeScale},
  {"IsInSimulation",  physenv_IsInSimulation},
  {"PostRestore",  physenv_PostRestore},
  {"ResetSimulationClock",  physenv_ResetSimulationClock},
  {"SetAirDensity",  physenv_SetAirDensity},
  {"SetGravity",  physenv_SetGravity},
  {"SetPerformanceSettings",  physenv_SetPerformanceSettings},
  {"SetPhysicsPaused",  physenv_SetPhysicsPaused},
  {"SetQuickDelete",  physenv_SetQuickDelete},
  {"SetSimulationTimestep",  physenv_SetSimulationTimestep},
  {"SetTimeScale",  physenv_SetTimeScale},
  {"Simulate",  physenv_Simulate},
  {NULL, NULL}
};


/*
** Open physenv library
*/
LUALIB_API int luaopen_physenv (lua_State *L) {
  luaL_register(L, LUA_PHYSENVLIBNAME, physenvlib);
  return 1;
}


/*
** HL2SB GMod compat: IPhysicsObject:IsValid().
**
** GMod's global IsValid() is defined in lua/includes/util.lua as
**
**     function IsValid( object )
**         if ( !object ) then return false end
**         local isvalid = object.IsValid          -- <- needs a METHOD
**         if ( !isvalid ) then return false end
**         return isvalid( object )
**     end
**
** so a type with no IsValid method answers FALSE even when the value is a live
** object.  The IPhysicsObject metatable had no such entry (gmod_isvalid.lua
** only patches Entity and Player), and that is what broke weapon_nyangun's
** thrown bomb:
**
**     local phys = ent:GetPhysicsObject()
**     if ( IsValid( phys ) ) then phys:Wake() phys:AddVelocity( ent:GetForward() * 1337 ) end
**
** IsValid( phys ) was false, so the whole block was skipped -- no velocity, no
** parabola, and NOTHING in the log, because a false `if` is not an error.  The
** entity did have a physics object (PhysicsInitSphere ran: the log shows the
** "Late precache of models/props_c17/SuitCase001a.mdl" and the rainbow
** SpriteTrail from the same Initialize), so it just dropped out of the throw
** position.
**
** Compare the Lua handle with the tracked generation without dereferencing an
** object that may have been destroyed.
*/
static int IPhysicsObject_IsValid (lua_State *L) {
  luaL_checkudata(L, 1, "IPhysicsObject");
  lua_pushboolean(L, lua_tophysicsobject(L, 1) != NULL);
  return 1;
}

/*
** HL2SB: GMod's IPhysicsObject:AddVelocity takes ONE argument:
**
**     IPhysicsObject:AddVelocity( Vector velocity )
**
** The angular impulse is optional there.  This binding demanded a third
** argument, so once IsValid() no longer short-circuited the caller above, the
** very next line would have raised "bad argument #3 to 'AddVelocity'".
*/
static int IPhysicsObject_AddVelocity (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  Vector velocity = luaL_checkvector(L, 2);
  if (velocity.IsValid()) object->AddVelocity(&velocity, NULL);
  return 0;
}

/*
** GMod skips the call when the force or torque has a non-finite component,
** so inf or NaN never reaches the solver. ApplyForceOffset checks only the
** force, not the world position. Torque is passed straight to vphysics,
** which treats it as a world-space angular impulse.
*/
static int IPhysicsObject_ApplyForceCenter (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  const Vector force = luaL_checkvector(L, 2);
  if (force.IsValid()) object->ApplyForceCenter(force);
  return 0;
}

static int IPhysicsObject_ApplyForceOffset (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  const Vector force = luaL_checkvector(L, 2);
  if (!force.IsValid()) return 0;
  const Vector position = luaL_checkvector(L, 3);
  object->ApplyForceOffset(force, position);
  return 0;
}

static int IPhysicsObject_ApplyTorqueCenter (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  const AngularImpulse torque = luaL_checkvector(L, 2);
  if (torque.IsValid()) object->ApplyTorqueCenter(torque);
  return 0;
}

static int IPhysicsObject_BecomeHinged (lua_State *L) {
  luaL_checkphysicsobject(L, 1)->BecomeHinged(luaL_checkint(L, 2));
  return 0;
}

static int IPhysicsObject_BecomeTrigger (lua_State *L) {
  luaL_checkphysicsobject(L, 1)->BecomeTrigger();
  return 0;
}

static int IPhysicsObject_CalculateAngularDrag (lua_State *L) {
  lua_pushnumber(L, luaL_checkphysicsobject(L, 1)->CalculateAngularDrag(luaL_checkvector(L, 2)));
  return 1;
}

static int IPhysicsObject_CalculateForceOffset (lua_State *L) {
  Vector centerForce, centerTorque;
  luaL_checkphysicsobject(L, 1)->CalculateForceOffset(luaL_checkvector(L, 2), luaL_checkvector(L, 3), &centerForce, &centerTorque);
  lua_pushvector(L, centerForce);
  lua_pushvector(L, centerTorque);
  return 2;
}

static int IPhysicsObject_CalculateLinearDrag (lua_State *L) {
  lua_pushnumber(L, luaL_checkphysicsobject(L, 1)->CalculateLinearDrag(luaL_checkvector(L, 2)));
  return 1;
}

static int IPhysicsObject_CalculateVelocityOffset (lua_State *L) {
  Vector centerVelocity, centerAngularVelocity;
  luaL_checkphysicsobject(L, 1)->CalculateVelocityOffset(luaL_checkvector(L, 2), luaL_checkvector(L, 3), &centerVelocity, &centerAngularVelocity);
  lua_pushvector(L, centerVelocity);
  lua_pushvector(L, centerAngularVelocity);
  return 2;
}

static int IPhysicsObject_AlignAngles (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  QAngle source = luaL_checkangle(L, 2);
  QAngle target = luaL_checkangle(L, 3);
  Vector position;
  QAngle current;
  object->GetPosition(&position, &current);
  matrix3x4_t sourceMatrix, inverseSource, targetMatrix, currentMatrix, delta, aligned;
  AngleMatrix(source, sourceMatrix);
  MatrixInvert(sourceMatrix, inverseSource);
  AngleMatrix(target, targetMatrix);
  ConcatTransforms(targetMatrix, inverseSource, delta);
  AngleMatrix(current, currentMatrix);
  ConcatTransforms(delta, currentMatrix, aligned);
  QAngle result;
  MatrixAngles(aligned, result);
  lua_pushangle(L, result);
  return 1;
}

static int IPhysicsObject_EnableCollisions (lua_State *L) {
  luaL_checkphysicsobject(L, 1)->EnableCollisions(OPGM_PhysObjArgBool(L, 2));
  return 0;
}

static int IPhysicsObject_EnableDrag (lua_State *L) {
  luaL_checkphysicsobject(L, 1)->EnableDrag(OPGM_PhysObjArgBool(L, 2));
  return 0;
}

static int IPhysicsObject_EnableGravity (lua_State *L) {
  luaL_checkphysicsobject(L, 1)->EnableGravity(OPGM_PhysObjArgBool(L, 2));
  return 0;
}

#ifdef GAME_DLL
void HL2SB_SetPhysicsObjectMotion( IPhysicsObject *object, bool enable ) {
  // The wheel solver couples the chassis and wheels even when the chassis
  // is pinned. Change their motion state together, including on pickup.
  CBaseEntity *owner = static_cast<CBaseEntity *>(object->GetGameData());
  if (owner && lua_entityisvehicle(owner)) {
    IPhysicsObject *parts[VPHYSICS_MAX_OBJECT_LIST_COUNT];
    const int count = owner->VPhysicsGetObjectList(parts, ARRAYSIZE(parts));
    for (int i = 0; i < count; ++i) {
      if (parts[i])
        parts[i]->EnableMotion(enable);
    }
  }
  // The selected body may be absent from the list during initialization.
  object->EnableMotion(enable);
}
#endif

static int IPhysicsObject_EnableMotion (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  const bool enable = OPGM_PhysObjArgBool(L, 2);
#ifdef GAME_DLL
  HL2SB_SetPhysicsObjectMotion(object, enable);
#else
  object->EnableMotion(enable);
#endif
  return 0;
}

static int IPhysicsObject_GetCallbackFlags (lua_State *L) {
  lua_pushinteger(L, luaL_checkphysicsobject(L, 1)->GetCallbackFlags());
  return 1;
}

static int IPhysicsObject_GetContactPoint (lua_State *L) {
  Vector contactPoint;
  IPhysicsObject *contactObject;
  lua_pushboolean(L, luaL_checkphysicsobject(L, 1)->GetContactPoint(&contactPoint, &contactObject));
  lua_pushvector(L, contactPoint);
  lua_pushphysicsobject(L, contactObject);
  return 3;
}

static int IPhysicsObject_GetContents (lua_State *L) {
  lua_pushinteger(L, luaL_checkphysicsobject(L, 1)->GetContents());
  return 1;
}

static int IPhysicsObject_GetDamping (lua_State *L) {
  float speed, rot;
  luaL_checkphysicsobject(L, 1)->GetDamping(&speed, &rot);
  lua_pushnumber(L, speed);
  lua_pushnumber(L, rot);
  return 2;
}

static int IPhysicsObject_GetEnergy (lua_State *L) {
  lua_pushnumber(L, luaL_checkphysicsobject(L, 1)->GetEnergy());
  return 1;
}

static int IPhysicsObject_GetGameFlags (lua_State *L) {
  lua_pushinteger(L, luaL_checkphysicsobject(L, 1)->GetGameFlags());
  return 1;
}

static unsigned short CheckPhysicsGameFlagMask (lua_State *L) {
  const double value = luaL_checknumber(L, 2);
  // Match GMod's signed 32-bit truncation before keeping the low 16 bits.
  const int mask = value > static_cast<double>(INT_MIN) - 1.0 &&
                   value < static_cast<double>(INT_MAX) + 1.0
                   ? static_cast<int>(value) : INT_MIN;
  return static_cast<unsigned short>(mask);
}

static int IPhysicsObject_HasGameFlag (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  const unsigned short mask = CheckPhysicsGameFlagMask(L);
  lua_pushboolean(L, (object->GetGameFlags() & mask) != 0);
  return 1;
}

static int IPhysicsObject_AddGameFlag (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  PhysSetGameFlags(object, CheckPhysicsGameFlagMask(L));
  return 0;
}

static int IPhysicsObject_ClearGameFlag (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  PhysClearGameFlags(object, CheckPhysicsGameFlagMask(L));
  return 0;
}

static int IPhysicsObject_GetGameIndex (lua_State *L) {
  lua_pushinteger(L, luaL_checkphysicsobject(L, 1)->GetGameIndex());
  return 1;
}

static int IPhysicsObject_GetImplicitVelocity (lua_State *L) {
  Vector velocity, angularVelocity;
  luaL_checkphysicsobject(L, 1)->GetImplicitVelocity(&velocity, &angularVelocity);
  lua_pushvector(L, velocity);
  lua_pushvector(L, angularVelocity);
  return 2;
}

static int IPhysicsObject_GetInertia (lua_State *L) {
  lua_pushvector(L, luaL_checkphysicsobject(L, 1)->GetInertia());
  return 1;
}

static int IPhysicsObject_GetInvInertia (lua_State *L) {
  lua_pushvector(L, luaL_checkphysicsobject(L, 1)->GetInvInertia());
  return 1;
}

static int IPhysicsObject_GetInvMass (lua_State *L) {
  lua_pushnumber(L, luaL_checkphysicsobject(L, 1)->GetInvMass());
  return 1;
}

static int IPhysicsObject_GetAABB( lua_State *L ) {
  const CPhysCollide *shape = luaL_checkphysicsobject( L, 1 )->GetCollide();
  if ( shape == NULL )
    return 0;
  Vector mins, maxs;
  physcollision->CollideGetAABB( &mins, &maxs, shape, vec3_origin, vec3_angle );
  lua_pushvector( L, mins );
  lua_pushvector( L, maxs );
  return 2;
}

static int IPhysicsObject_GetMass (lua_State *L) {
  lua_pushnumber(L, luaL_checkphysicsobject(L, 1)->GetMass());
  return 1;
}

static int IPhysicsObject_GetVolume (lua_State *L) {
  const CPhysCollide *shape = luaL_checkphysicsobject(L, 1)->GetCollide();
  if ( !shape ) return 0;
  lua_pushnumber(L, physcollision->CollideVolume(const_cast<CPhysCollide *>(shape)));
  return 1;
}

static int IPhysicsObject_GetSurfaceArea (lua_State *L) {
  const CPhysCollide *pShape = luaL_checkphysicsobject( L, 1 )->GetCollide();
  if ( !pShape || !physcollision )
    return 0;
  lua_pushnumber( L, physcollision->CollideSurfaceArea( const_cast<CPhysCollide *>( pShape ) ) );
  return 1;
}

static int IPhysicsObject_GetFrictionSnapshot (lua_State *L) {
  IPhysicsObject *pObject = luaL_checkphysicsobject( L, 1 );
  IPhysicsFrictionSnapshot *pSnapshot = pObject->CreateFrictionSnapshot();
  if ( !pSnapshot ) {
    lua_newtable( L );
    return 1;
  }

  // Do not hold the physics iterator across Lua allocations or callbacks.
  struct Contact_t {
    IPhysicsObject *pOther;
    float flEnergyAbsorbed, flFrictionCoefficient, flNormalForce;
    Vector vecNormal, vecContactPoint;
    int iMaterial, iMaterialOther;
  };
  CUtlVector<Contact_t> contacts;
  for ( ; pSnapshot->IsValid(); pSnapshot->NextFrictionData() ) {
    Contact_t &contact = contacts[contacts.AddToTail()];
    contact.pOther = pSnapshot->GetObject( 1 );
    contact.flEnergyAbsorbed = pSnapshot->GetEnergyAbsorbed();
    contact.flFrictionCoefficient = pSnapshot->GetFrictionCoefficient();
    contact.flNormalForce = pSnapshot->GetNormalForce();
    pSnapshot->GetSurfaceNormal( contact.vecNormal );
    pSnapshot->GetContactPoint( contact.vecContactPoint );
    contact.iMaterial = pSnapshot->GetMaterial( 0 );
    contact.iMaterialOther = pSnapshot->GetMaterial( 1 );
  }
  pObject->DestroyFrictionSnapshot( pSnapshot );

  lua_createtable( L, contacts.Count(), 0 );
  for ( int i = 0; i < contacts.Count(); ++i ) {
    const Contact_t &contact = contacts[i];
    lua_createtable( L, 0, 8 );
    lua_pushphysicsobject( L, contact.pOther );
    lua_setfield( L, -2, "Other" );
    lua_pushnumber( L, contact.flEnergyAbsorbed );
    lua_setfield( L, -2, "EnergyAbsorbed" );
    lua_pushnumber( L, contact.flFrictionCoefficient );
    lua_setfield( L, -2, "FrictionCoefficient" );
    lua_pushnumber( L, contact.flNormalForce );
    lua_setfield( L, -2, "NormalForce" );
    lua_pushvector( L, contact.vecNormal );
    lua_setfield( L, -2, "Normal" );
    lua_pushvector( L, contact.vecContactPoint );
    lua_setfield( L, -2, "ContactPoint" );
    lua_pushinteger( L, contact.iMaterial );
    lua_setfield( L, -2, "Material" );
    lua_pushinteger( L, contact.iMaterialOther );
    lua_setfield( L, -2, "MaterialOther" );
    lua_rawseti( L, -2, i + 1 );
  }
  return 1;
}

static int IPhysicsObject_GetMassCenterLocalSpace (lua_State *L) {
  lua_pushvector(L, luaL_checkphysicsobject(L, 1)->GetMassCenterLocalSpace());
  return 1;
}

static int IPhysicsObject_GetMaterialIndex (lua_State *L) {
  lua_pushinteger(L, luaL_checkphysicsobject(L, 1)->GetMaterialIndex());
  return 1;
}

// IPhysicsObject:GetMaterial() -> the surface property name ("metal",
// "wood", ...). Addons build sound names from it, for example
// ent:EmitSound( phys:GetMaterial() .. ".ImpactHard" ). GMod returns
// "default" when the surface database has no name for the index, so the
// sound name never starts with an empty string.
static int IPhysicsObject_GetMaterial (lua_State *L) {
  IPhysicsObject *pPhysics = luaL_checkphysicsobject(L, 1);
  const char *pszName = NULL;
  if ( physprops != NULL ) {
    pszName = physprops->GetPropName( pPhysics->GetMaterialIndex() );
  }
  lua_pushstring(L, pszName ? pszName : "default");
  return 1;
}

static int IPhysicsObject_GetName (lua_State *L) {
  lua_pushstring(L, luaL_checkphysicsobject(L, 1)->GetName());
  return 1;
}

static int IPhysicsObject_GetAngles (lua_State *L) {
  QAngle angles;
  luaL_checkphysicsobject(L, 1)->GetPosition(NULL, &angles);
  lua_pushangle(L, angles);
  return 1;
}

static int IPhysicsObject_RotateAroundAxis (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  Vector axis = luaL_checkvector(L, 2);
  float degrees = (float)luaL_checknumber(L, 3);
  QAngle angles;
  object->GetPosition(NULL, &angles);
  Vector forward, right, up;
  AngleVectors(angles, &forward, &right, &up);
  VMatrix rotation;
  MatrixBuildRotationAboutAxis(rotation, axis, degrees);
  VectorAngles(rotation * forward, rotation * up, angles);
  lua_pushangle(L, angles);
  return 1;
}

static int IPhysicsObject_GetPosition (lua_State *L) {
  Vector worldPosition;
  QAngle angles;
  luaL_checkphysicsobject(L, 1)->GetPosition(&worldPosition, &angles);
  lua_pushvector(L, worldPosition);
  lua_pushangle(L, angles);
  return 2;
}

// PhysObj:SetAngles( angle ) sets only the orientation and keeps the current
// position, always as a teleport. combustible_lemon's Detonate relies on it
// before Sleep. GMod skips four-wheel vehicles and rejects unreasonable
// angles with a console message, without raising a Lua error.
static int IPhysicsObject_SetAngles (lua_State *L) {
  IPhysicsObject *pPhysics = luaL_checkphysicsobject(L, 1);
  if (OPGM_PhysObjOwnerHasWheelPhysics(pPhysics))
    return 0;
  QAngle angles = luaL_checkangle(L, 2);
  if (!OPGM_PhysObjAnglesAreReasonable(angles)) {
    Msg("PhysObj:SetAngles( %f %f %f ): Ignoring unreasonable angles.\n", angles.x, angles.y, angles.z);
    return 0;
  }
  Vector worldPosition;
  pPhysics->GetPosition(&worldPosition, NULL);
  pPhysics->SetPosition(worldPosition, angles, true);
  return 0;
}

// PhysObj:GetPos() returns the world position only. The lemon ammo bag's
// flush-align loop calls it on every ragdoll piece.
static int IPhysicsObject_GetPos (lua_State *L) {
  Vector worldPosition;
  luaL_checkphysicsobject(L, 1)->GetPosition(&worldPosition, NULL);
  lua_pushvector(L, worldPosition);
  return 1;
}

// PhysObj:SetPos( vec [, teleport] ) keeps the current angles. The optional
// teleport flag is read by truthiness. GMod skips four-wheel vehicles and
// rejects positions outside the extended map bounds with a console message.
static int IPhysicsObject_SetPos (lua_State *L) {
  IPhysicsObject *pPhysics = luaL_checkphysicsobject(L, 1);
  if (OPGM_PhysObjOwnerHasWheelPhysics(pPhysics))
    return 0;
  Vector worldPosition = luaL_checkvector(L, 2);
  const bool teleport = OPGM_PhysObjArgBool(L, 3);
  if (!OPGM_PhysObjPositionIsReasonable(worldPosition)) {
    Msg("PhysObj:SetPos( %f %f %f ): Ignoring unreasonable position.\n", worldPosition.x, worldPosition.y, worldPosition.z);
    return 0;
  }
  QAngle angles;
  pPhysics->GetPosition(NULL, &angles);
  pPhysics->SetPosition(worldPosition, angles, teleport);
  return 0;
}

static int IPhysicsObject_GetShadowPosition (lua_State *L) {
  Vector position;
  QAngle angles;
  lua_pushinteger(L, luaL_checkphysicsobject(L, 1)->GetShadowPosition(&position, &angles));
  lua_pushvector(L, position);
  lua_pushangle(L, angles);
  return 3;
}

static int IPhysicsObject_GetSphereRadius (lua_State *L) {
  lua_pushnumber(L, luaL_checkphysicsobject(L, 1)->GetSphereRadius());
  return 1;
}

static int IPhysicsObject_GetVelocity (lua_State *L) {
  Vector velocity, angularVelocity;
  luaL_checkphysicsobject(L, 1)->GetVelocity(&velocity, &angularVelocity);
  lua_pushvector(L, velocity);
  return 1;
}

static int IPhysicsObject_GetVelocityAtPoint (lua_State *L) {
  Vector pVelocity;
  luaL_checkphysicsobject(L, 1)->GetVelocityAtPoint(luaL_checkvector(L, 2), &pVelocity);
  lua_pushvector(L, pVelocity);
  return 1;
}

static int IPhysicsObject_IsAsleep (lua_State *L) {
  lua_pushboolean(L, luaL_checkphysicsobject(L, 1)->IsAsleep());
  return 1;
}

static int IPhysicsObject_IsAttachedToConstraint (lua_State *L) {
  lua_pushboolean(L, luaL_checkphysicsobject(L, 1)->IsAttachedToConstraint(luaL_checkboolean(L, 2)));
  return 1;
}

static int IPhysicsObject_IsCollisionEnabled (lua_State *L) {
  lua_pushboolean(L, luaL_checkphysicsobject(L, 1)->IsCollisionEnabled());
  return 1;
}

static int IPhysicsObject_IsDragEnabled (lua_State *L) {
  lua_pushboolean(L, luaL_checkphysicsobject(L, 1)->IsDragEnabled());
  return 1;
}

static int IPhysicsObject_IsFluid (lua_State *L) {
  lua_pushboolean(L, luaL_checkphysicsobject(L, 1)->IsFluid());
  return 1;
}

static int IPhysicsObject_IsGravityEnabled (lua_State *L) {
  lua_pushboolean(L, luaL_checkphysicsobject(L, 1)->IsGravityEnabled());
  return 1;
}

static int IPhysicsObject_IsHinged (lua_State *L) {
  lua_pushboolean(L, luaL_checkphysicsobject(L, 1)->IsHinged());
  return 1;
}

static int IPhysicsObject_IsMotionEnabled (lua_State *L) {
  lua_pushboolean(L, luaL_checkphysicsobject(L, 1)->IsMotionEnabled());
  return 1;
}

static int IPhysicsObject_IsMoveable (lua_State *L) {
  lua_pushboolean(L, luaL_checkphysicsobject(L, 1)->IsMoveable());
  return 1;
}

static int IPhysicsObject_IsStatic (lua_State *L) {
  lua_pushboolean(L, luaL_checkphysicsobject(L, 1)->IsStatic());
  return 1;
}

static int IPhysicsObject_IsTrigger (lua_State *L) {
  lua_pushboolean(L, luaL_checkphysicsobject(L, 1)->IsTrigger());
  return 1;
}

static int IPhysicsObject_LocalToWorld (lua_State *L) {
  Vector worldPosition;
  luaL_checkphysicsobject(L, 1)->LocalToWorld(&worldPosition, luaL_checkvector(L, 2));
  lua_pushvector(L, worldPosition);
  return 1;
}

static int IPhysicsObject_LocalToWorldVector (lua_State *L) {
  Vector worldVector;
  luaL_checkphysicsobject(L, 1)->LocalToWorldVector(&worldVector, luaL_checkvector(L, 2));
  lua_pushvector(L, worldVector);
  return 1;
}

static int IPhysicsObject_OutputDebugInfo (lua_State *L) {
  luaL_checkphysicsobject(L, 1)->OutputDebugInfo();
  return 0;
}

static int IPhysicsObject_RecheckCollisionFilter (lua_State *L) {
  luaL_checkphysicsobject(L, 1)->RecheckCollisionFilter();
  return 0;
}

static int IPhysicsObject_RecheckContactPoints (lua_State *L) {
  luaL_checkphysicsobject(L, 1)->RecheckContactPoints();
  return 0;
}

static int IPhysicsObject_RemoveHinged (lua_State *L) {
  luaL_checkphysicsobject(L, 1)->RemoveHinged();
  return 0;
}

static int IPhysicsObject_RemoveShadowController (lua_State *L) {
  luaL_checkphysicsobject(L, 1)->RemoveShadowController();
  return 0;
}

static int IPhysicsObject_RemoveTrigger (lua_State *L) {
  luaL_checkphysicsobject(L, 1)->RemoveTrigger();
  return 0;
}

static int IPhysicsObject_SetBuoyancyRatio (lua_State *L) {
  luaL_checkphysicsobject(L, 1)->SetBuoyancyRatio(luaL_checknumber(L, 2));
  return 0;
}

static int IPhysicsObject_SetCallbackFlags (lua_State *L) {
  luaL_checkphysicsobject(L, 1)->SetCallbackFlags(luaL_checkint(L, 2));
  return 0;
}

static int IPhysicsObject_SetContents (lua_State *L) {
  luaL_checkphysicsobject(L, 1)->SetContents(luaL_checkint(L, 2));
  return 0;
}

static int IPhysicsObject_SetDamping (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  float linear = (float)luaL_checknumber(L, 2);
  float angular = (float)luaL_checknumber(L, 3);
  object->SetDamping(&linear, &angular);
  return 0;
}

static int IPhysicsObject_SetDragCoefficient (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  float pDrag = luaL_checknumber(L, 2);
  object->SetDragCoefficient(&pDrag, NULL);
  return 0;
}

static int IPhysicsObject_SetGameFlags (lua_State *L) {
  luaL_checkphysicsobject(L, 1)->SetGameFlags(luaL_checkint(L, 2));
  return 0;
}

static int IPhysicsObject_SetGameIndex (lua_State *L) {
  luaL_checkphysicsobject(L, 1)->SetGameIndex(luaL_checkint(L, 2));
  return 0;
}

static int IPhysicsObject_SetInertia (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  Vector inertia = luaL_checkvector(L, 2);
  if (!inertia.IsValid()) return 0;
  for (int i = 0; i < 3; ++i)
    if (inertia[i] == 0.0f) inertia[i] = 1.0f;

  const bool frozen = !object->IsMotionEnabled();
  if (frozen) object->EnableMotion(true);
  object->SetInertia(inertia);
  if (frozen) object->EnableMotion(false);
  return 0;
}

#ifndef CLIENT_DLL
static int IPhysicsObject_GetStress (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  CBaseEntity *owner = static_cast<CBaseEntity *>(object->GetGameData());
  vphysics_objectstress_t stress = {};
  if (owner && physenv) CalculateObjectStress(object, owner, &stress);
  lua_pushnumber(L, stress.exertedStress);
  lua_pushnumber(L, stress.receivedStress);
  return 2;
}
#endif

static int IPhysicsObject_SetMass (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  float mass = (float)luaL_checknumber(L, 2);
  // GMod compares the float-converted value with the double constant 0.1;
  // values at or below that threshold (including NaN) become 1 kg.
  if (!((double)mass > 0.1)) mass = 1.0f;
  if (mass > VPHYSICS_MAX_MASS) mass = VPHYSICS_MAX_MASS;
  object->SetMass(mass);
  return 0;
}

static int IPhysicsObject_SetMaterial (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  const char *name = luaL_checkstring(L, 2);
  const int index = physprops ? physprops->GetSurfaceIndex(name) : -1;
  if (index > 0) object->SetMaterialIndex(index);
  return 0;
}

static int IPhysicsObject_SetMaterialIndex (lua_State *L) {
  luaL_checkphysicsobject(L, 1)->SetMaterialIndex(luaL_checkint(L, 2));
  return 0;
}

static int IPhysicsObject_SetShadow (lua_State *L) {
  luaL_checkphysicsobject(L, 1)->SetShadow(luaL_checknumber(L, 2), luaL_checknumber(L, 3), luaL_checkboolean(L, 4), luaL_checkboolean(L, 5));
  return 0;
}

/* Preserve the current angular velocity when setting linear velocity. */
static int IPhysicsObject_SetVelocity (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  Vector velocity = luaL_checkvector(L, 2);
  if (velocity.IsValid()) {
#ifndef CLIENT_DLL
    // Collision response still owns the angular velocity until the step ends.
    extern bool HL2SB_InLuaPhysicsCollide();
    if (HL2SB_InLuaPhysicsCollide()) {
      PhysCallbackSetVelocity(object, velocity);
      return 0;
    }
#endif
    Vector oldVelocity, angularVelocity;
    object->GetVelocity(&oldVelocity, &angularVelocity);
    object->SetVelocity(&velocity, &angularVelocity);
  }
  return 0;
}

/*
** PhysObj:UpdateShadow( position, angle, frameTime ).
**
** Moves a physics shadow (or any object driven by a shadow controller) toward
** a target pose while keeping collision response -- what the physgun, the
** +use carry and the crane use instead of SetPos.  The vphysics entry takes
** (pos, ang, tempDisableGravity, timeOffset); GMod passes the frame time as
** the time offset and never disables gravity, and has no fifth argument.
** Unreasonable targets are rejected with a console message, as in SetPos.
*/
static int IPhysicsObject_UpdateShadow (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  Vector position = luaL_checkvector(L, 2);
  QAngle angles = luaL_checkangle(L, 3);
  if (!OPGM_PhysObjPositionIsReasonable(position)) {
    Msg("PhysObj:UpdateShadow( %f %f %f ): Ignoring unreasonable position.\n", position.x, position.y, position.z);
    return 0;
  }
  if (!OPGM_PhysObjAnglesAreReasonable(angles)) {
    Msg("PhysObj:UpdateShadow( %f %f %f ): Ignoring unreasonable angles.\n", angles.x, angles.y, angles.z);
    return 0;
  }
  float frameTime = (float)luaL_checknumber(L, 4);
  object->UpdateShadow(position, angles, false, frameTime);
  return 0;
}

/*
** PhysObj:ComputeShadowControl( params ).
**
** Drives ANY physics object (shadow or not) toward params.pos / params.angle.
** The table members and their defaults are the ShadowControlParams structure
** from the wiki. GMod reads only the table: delta defaults to 0.1 and
** secondstoarrive to two ticks. A secondstoarrive of exactly zero raises a
** Lua error; other values, including negative ones, reach vphysics as given.
*/
static int IPhysicsObject_ComputeShadowControl (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  luaL_checktype(L, 2, LUA_TTABLE);

  hlshadowcontrol_params_t params;

  lua_getfield(L, 2, "pos");
  params.targetPosition = lua_isnil(L, -1) ? vec3_origin : luaL_checkvector(L, -1);
  lua_pop(L, 1);

  lua_getfield(L, 2, "angle");
  params.targetRotation = lua_isnil(L, -1) ? vec3_angle : luaL_checkangle(L, -1);
  lua_pop(L, 1);

  lua_getfield(L, 2, "maxangular");
  params.maxAngular = lua_isnil(L, -1) ? 1.0f : (float)luaL_checknumber(L, -1);
  lua_pop(L, 1);

  lua_getfield(L, 2, "maxangulardamp");
  params.maxDampAngular = lua_isnil(L, -1) ? 1.0f : (float)luaL_checknumber(L, -1);
  lua_pop(L, 1);

  lua_getfield(L, 2, "maxspeed");
  params.maxSpeed = lua_isnil(L, -1) ? 1.0f : (float)luaL_checknumber(L, -1);
  lua_pop(L, 1);

  lua_getfield(L, 2, "maxspeeddamp");
  params.maxDampSpeed = lua_isnil(L, -1) ? 1.0f : (float)luaL_checknumber(L, -1);
  lua_pop(L, 1);

  lua_getfield(L, 2, "dampfactor");
  params.dampFactor = lua_isnil(L, -1) ? 1.0f : (float)luaL_checknumber(L, -1);
  lua_pop(L, 1);

  lua_getfield(L, 2, "teleportdistance");
  params.teleportDistance = lua_isnil(L, -1) ? 0.0f : (float)luaL_checknumber(L, -1);
  lua_pop(L, 1);

  float secondsToArrive = 0.0f;
  lua_getfield(L, 2, "secondstoarrive");
  secondsToArrive = lua_isnil(L, -1) ? (TICK_INTERVAL * 2.0f) : (float)luaL_checknumber(L, -1);
  lua_pop(L, 1);

  float deltaTime = 0.1f;
  lua_getfield(L, 2, "delta");
  if (!lua_isnil(L, -1))
    deltaTime = (float)luaL_checknumber(L, -1);
  lua_pop(L, 1);

  // Wiki: "Cannot be 0! Will give errors if you do." GMod raises this error
  // instead of calling the controller, which would divide by zero.
  if (secondsToArrive == 0.0f)
    return luaL_error(L, "ComputeShadowControl Error! secondstoarrive cannot be 0!\n");

  object->ComputeShadowControl(params, secondsToArrive, deltaTime);
  return 0;
}

/* Preserve the current angular velocity when setting linear velocity. */
static int IPhysicsObject_SetVelocityInstantaneous (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  Vector velocity = luaL_checkvector(L, 2);
  if (velocity.IsValid()) {
    Vector oldVelocity, angularVelocity;
    object->GetVelocity(&oldVelocity, &angularVelocity);
    object->SetVelocityInstantaneous(&velocity, &angularVelocity);
  }
  return 0;
}

/*
** HL2SB: GMod's angular-velocity trio.
**
**     PhysObj:SetAngleVelocity( Vector angVel )   -- set ONLY the angular part
**     PhysObj:AddAngleVelocity( Vector angVel )   -- add ONLY the angular part
**     PhysObj:GetAngleVelocity() -> Vector
**
** IPhysicsObject has no standalone angular setter: the angular velocity is the second
** parameter of SetVelocity / AddVelocity / GetVelocity (public/vphysics_interface.h:775-788),
** and neither spelling ("Angle" or "Angular") was bound - the metatable went straight from
** AddVelocity to ApplyForceCenter.  cod_c4 needs it after a throw
** (addons/cod_c4/lua/weapons/seal6-c4/shared.lua:252 "phys:SetAngleVelocity(Vector(...))"),
** where the nil method aborted the throw before ents.Create() ran.
**
** AddVelocity supports null pointers for components that are not being changed.
*/
static int IPhysicsObject_SetAngleVelocity (lua_State *L) {
  IPhysicsObject *pObject = luaL_checkphysicsobject(L, 1);
  AngularImpulse angularVelocity = luaL_checkvector(L, 2);
  if (angularVelocity.IsValid()) {
    Vector velocity, ignoredAngular;
    pObject->GetVelocity(&velocity, &ignoredAngular);
    pObject->SetVelocity(&velocity, &angularVelocity);
  }
  return 0;
}

static int IPhysicsObject_SetAngleVelocityInstantaneous (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  AngularImpulse angularVelocity = luaL_checkvector(L, 2);
  if (angularVelocity.IsValid()) {
    Vector velocity, ignoredAngular;
    object->GetVelocity(&velocity, &ignoredAngular);
    object->SetVelocityInstantaneous(&velocity, &angularVelocity);
  }
  return 0;
}

static int IPhysicsObject_AddAngleVelocity (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  AngularImpulse angularVelocity = luaL_checkvector(L, 2);
  if (angularVelocity.IsValid()) object->AddVelocity(NULL, &angularVelocity);
  return 0;
}

static int IPhysicsObject_GetAngleVelocity (lua_State *L) {
  Vector velocity, angularVelocity;

  luaL_checkphysicsobject(L, 1)->GetVelocity(&velocity, &angularVelocity);
  lua_pushvector(L, angularVelocity);
  return 1;
}

static int IPhysicsObject_Sleep (lua_State *L) {
  luaL_checkphysicsobject(L, 1)->Sleep();
  return 0;
}

static int IPhysicsObject_Wake (lua_State *L) {
  luaL_checkphysicsobject(L, 1)->Wake();
  return 0;
}

static int IPhysicsObject_WorldToLocal (lua_State *L) {
  Vector localPosition;
  luaL_checkphysicsobject(L, 1)->WorldToLocal(&localPosition, luaL_checkvector(L, 2));
  lua_pushvector(L, localPosition);
  return 1;
}

static int IPhysicsObject_WorldToLocalVector (lua_State *L) {
  Vector localVector;
  luaL_checkphysicsobject(L, 1)->WorldToLocalVector(&localVector, luaL_checkvector(L, 2));
  lua_pushvector(L, localVector);
  return 1;
}

/*
** GMod formats a live handle as "PhysObject [<name>][Entity <index>]", using
** -1 when the object has no owning entity, and a dead or NULL handle as
** "[NULL PhysObject]".
*/
static int IPhysicsObject___tostring (lua_State *L) {
  luaL_checkudata(L, 1, "IPhysicsObject");
  IPhysicsObject *object = lua_tophysicsobject(L, 1);
  if (!object) {
    lua_pushstring(L, "[NULL PhysObject]");
    return 1;
  }
  int index = -1;
  CBaseEntity *owner = static_cast<CBaseEntity *>(object->GetGameData());
  if (owner) {
#ifndef CLIENT_DLL
    index = owner->edict() ? owner->entindex() : 0;
#else
    index = owner->entindex();
#endif
  }
  const char *name = object->GetName();
  char buffer[256];
  Q_snprintf(buffer, sizeof(buffer), "PhysObject [%s][Entity %d]", name ? name : "", index);
  lua_pushstring(L, buffer);
  return 1;
}

/*
** Every push creates a new userdata, so equality compares the physics
** objects. GMod raises the NULL physics object error when either side is
** NULL or no longer alive. LuaJIT only calls __eq when both operands share
** it; Lua 5.4 also calls it for mixed operands such as phys == NULL, which
** must stay false rather than raise a type error.
*/
static int IPhysicsObject___eq (lua_State *L) {
  if (!luaL_testudata(L, 1, LUA_PHYSICSOBJECTLIBNAME) || !luaL_testudata(L, 2, LUA_PHYSICSOBJECTLIBNAME)) {
    lua_pushboolean(L, 0);
    return 1;
  }
  IPhysicsObject *left = luaL_checkphysicsobject(L, 1);
  IPhysicsObject *right = luaL_checkphysicsobject(L, 2);
  lua_pushboolean(L, left == right);
  return 1;
}

/* GMod's game index accessor, the same value vphysics stores per object. */
static int IPhysicsObject_GetIndex (lua_State *L) {
  lua_pushinteger(L, luaL_checkphysicsobject(L, 1)->GetGameIndex());
  return 1;
}

/* GMod reads the buoyancy ratio that vphysics keeps after SetBuoyancyRatio or
** material changes. */
static int IPhysicsObject_GetBuoyancyRatio (lua_State *L) {
  const IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  const IOPGMPhysicsObjectQuery *query = physics ? static_cast<IOPGMPhysicsObjectQuery *>(
      physics->QueryInterface(OPGM_PHYSICSOBJECT_QUERY_VERSION)) : NULL;
  if (!query)
    return 0;
  lua_pushnumber(L, query->GetBuoyancyRatio(object));
  return 1;
}

static int IPhysicsObject_GetSpeedDamping (lua_State *L) {
  float speed = 0.0f, rot = 0.0f;
  luaL_checkphysicsobject(L, 1)->GetDamping(&speed, &rot);
  lua_pushnumber(L, speed);
  return 1;
}

static int IPhysicsObject_GetRotDamping (lua_State *L) {
  float speed = 0.0f, rot = 0.0f;
  luaL_checkphysicsobject(L, 1)->GetDamping(&speed, &rot);
  lua_pushnumber(L, rot);
  return 1;
}

/* Sets only the angular drag coefficient, leaving linear drag unchanged. */
static int IPhysicsObject_SetAngleDragCoefficient (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  float angularDrag = (float)luaL_checknumber(L, 2);
  object->SetDragCoefficient(NULL, &angularDrag);
  return 0;
}

/* The shadow target pose, read through GetShadowPosition. */
static int IPhysicsObject_GetShadowPos (lua_State *L) {
  Vector position(0, 0, 0);
  luaL_checkphysicsobject(L, 1)->GetShadowPosition(&position, NULL);
  lua_pushvector(L, position);
  return 1;
}

static int IPhysicsObject_GetShadowAngles (lua_State *L) {
  QAngle angles(0, 0, 0);
  luaL_checkphysicsobject(L, 1)->GetShadowPosition(NULL, &angles);
  lua_pushangle(L, angles);
  return 1;
}

/* World transform as a VMatrix whose last row is 0 0 0 1. */
static int IPhysicsObject_GetPositionMatrix (lua_State *L) {
  matrix3x4_t transform;
  luaL_checkphysicsobject(L, 1)->GetPositionMatrix(&transform);
  VMatrix matrix(transform);
  lua_pushvmatrix(L, matrix);
  return 1;
}

/* GMod reports the FVPHYSICS_PENETRATING game flag. */
static int IPhysicsObject_IsPenetrating (lua_State *L) {
  lua_pushboolean(L, (luaL_checkphysicsobject(L, 1)->GetGameFlags() & FVPHYSICS_PENETRATING) != 0);
  return 1;
}

/*
** Collision mesh vertices in the object's local space, three per triangle,
** each as { pos = Vector }. GMod returns no value when the object has no
** collision model or vphysics creates no vertex list.
*/
static int IPhysicsObject_GetMesh (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  const CPhysCollide *collide = object->GetCollide();
  if (!collide || !physcollision)
    return 0;
  Vector *vertices = NULL;
  const int count = physcollision->CreateDebugMesh(collide, &vertices);
  if (!vertices)
    return 0;
  lua_createtable(L, count > 0 ? count : 0, 0);
  for (int i = 0; i < count; ++i) {
    lua_createtable(L, 0, 1);
    lua_pushvector(L, vertices[i]);
    lua_setfield(L, -2, "pos");
    lua_rawseti(L, -2, i + 1);
  }
  physcollision->DestroyDebugMesh(count, vertices);
  return 1;
}

/*
** One array per convex piece, each holding the triangle vertices of that
** piece as { pos = Vector } in local space. No value when there is no
** collision model or query model.
*/
static int IPhysicsObject_GetMeshConvexes (lua_State *L) {
  IPhysicsObject *object = luaL_checkphysicsobject(L, 1);
  const CPhysCollide *collide = object->GetCollide();
  if (!collide || !physcollision)
    return 0;
  ICollisionQuery *query = physcollision->CreateQueryModel(const_cast<CPhysCollide *>(collide));
  if (!query)
    return 0;
  const int convexCount = query->ConvexCount();
  lua_createtable(L, convexCount > 0 ? convexCount : 0, 0);
  for (int convex = 0; convex < convexCount; ++convex) {
    const int triangleCount = query->TriangleCount(convex);
    lua_createtable(L, triangleCount > 0 ? triangleCount * 3 : 0, 0);
    for (int triangle = 0; triangle < triangleCount; ++triangle) {
      Vector verts[3];
      query->GetTriangleVerts(convex, triangle, verts);
      for (int corner = 0; corner < 3; ++corner) {
        lua_createtable(L, 0, 1);
        lua_pushvector(L, verts[corner]);
        lua_setfield(L, -2, "pos");
        lua_rawseti(L, -2, triangle * 3 + corner + 1);
      }
    }
    lua_rawseti(L, -2, convex + 1);
  }
  physcollision->DestroyQueryModel(query);
  return 1;
}


static int IPhysicsObject_GetEntity( lua_State *L ) {
  IPhysicsObject *physics = luaL_checkphysicsobject( L, 1 );
  CBaseEntity::PushLuaInstanceSafe( L, static_cast<CBaseEntity *>( physics->GetGameData() ) );
  return 1;
}

static const luaL_Reg IPhysicsObjectmeta[] = {
  {"GetEntity", IPhysicsObject_GetEntity},
  {"AlignAngles", IPhysicsObject_AlignAngles},
  {"AddVelocity", IPhysicsObject_AddVelocity},
  {"AddAngleVelocity", IPhysicsObject_AddAngleVelocity},
  {"AddGameFlag", IPhysicsObject_AddGameFlag},
  {"ApplyForceCenter", IPhysicsObject_ApplyForceCenter},
  {"ApplyForceOffset", IPhysicsObject_ApplyForceOffset},
  {"ApplyTorqueCenter", IPhysicsObject_ApplyTorqueCenter},
  {"BecomeHinged", IPhysicsObject_BecomeHinged},
  {"ClearGameFlag", IPhysicsObject_ClearGameFlag},
  {"BecomeTrigger", IPhysicsObject_BecomeTrigger},
  {"CalculateAngularDrag", IPhysicsObject_CalculateAngularDrag},
  {"CalculateForceOffset", IPhysicsObject_CalculateForceOffset},
  {"CalculateLinearDrag", IPhysicsObject_CalculateLinearDrag},
  {"CalculateVelocityOffset", IPhysicsObject_CalculateVelocityOffset},
  {"EnableCollisions", IPhysicsObject_EnableCollisions},
  {"EnableDrag", IPhysicsObject_EnableDrag},
  {"EnableGravity", IPhysicsObject_EnableGravity},
  {"EnableMotion", IPhysicsObject_EnableMotion},
  {"GetAngleVelocity", IPhysicsObject_GetAngleVelocity},
  {"GetAngles", IPhysicsObject_GetAngles},
  {"RotateAroundAxis", IPhysicsObject_RotateAroundAxis},
  {"GetCallbackFlags", IPhysicsObject_GetCallbackFlags},
  {"GetContactPoint", IPhysicsObject_GetContactPoint},
  {"GetContents", IPhysicsObject_GetContents},
  {"GetDamping", IPhysicsObject_GetDamping},
  {"GetEnergy", IPhysicsObject_GetEnergy},
  {"GetGameFlags", IPhysicsObject_GetGameFlags},
  {"HasGameFlag", IPhysicsObject_HasGameFlag},
  {"GetGameIndex", IPhysicsObject_GetGameIndex},
  {"GetImplicitVelocity", IPhysicsObject_GetImplicitVelocity},
  {"GetInertia", IPhysicsObject_GetInertia},
  {"GetInvInertia", IPhysicsObject_GetInvInertia},
  {"GetInvMass", IPhysicsObject_GetInvMass},
  {"GetAABB", IPhysicsObject_GetAABB},
  {"GetMass", IPhysicsObject_GetMass},
  {"GetVolume", IPhysicsObject_GetVolume},
  {"GetSurfaceArea", IPhysicsObject_GetSurfaceArea},
#ifndef CLIENT_DLL
  {"GetStress", IPhysicsObject_GetStress},
#endif
  {"GetFrictionSnapshot", IPhysicsObject_GetFrictionSnapshot},
  {"GetMassCenterLocalSpace", IPhysicsObject_GetMassCenterLocalSpace},
  {"GetMassCenter", IPhysicsObject_GetMassCenterLocalSpace},  /* HL2SB: GMod's name (local-space center of mass) */
  {"GetMaterialIndex", IPhysicsObject_GetMaterialIndex},
  {"GetMaterial", IPhysicsObject_GetMaterial},
  {"GetName", IPhysicsObject_GetName},
  {"GetPosition", IPhysicsObject_GetPosition},
  {"SetAngles", IPhysicsObject_SetAngles},
  {"GetPos", IPhysicsObject_GetPos},
  {"SetPos", IPhysicsObject_SetPos},
  {"GetShadowPosition", IPhysicsObject_GetShadowPosition},
  {"GetSphereRadius", IPhysicsObject_GetSphereRadius},
  {"GetVelocity", IPhysicsObject_GetVelocity},
  {"GetVelocityAtPoint", IPhysicsObject_GetVelocityAtPoint},
  {"IsAsleep", IPhysicsObject_IsAsleep},
  {"IsAttachedToConstraint", IPhysicsObject_IsAttachedToConstraint},
  {"IsCollisionEnabled", IPhysicsObject_IsCollisionEnabled},
  {"IsDragEnabled", IPhysicsObject_IsDragEnabled},
  {"IsFluid", IPhysicsObject_IsFluid},
  {"IsGravityEnabled", IPhysicsObject_IsGravityEnabled},
  {"IsHinged", IPhysicsObject_IsHinged},
  {"IsMotionEnabled", IPhysicsObject_IsMotionEnabled},
  {"IsMoveable", IPhysicsObject_IsMoveable},
  {"IsStatic", IPhysicsObject_IsStatic},
  {"IsTrigger", IPhysicsObject_IsTrigger},
  {"IsValid", IPhysicsObject_IsValid},
  {"LocalToWorld", IPhysicsObject_LocalToWorld},
  {"LocalToWorldVector", IPhysicsObject_LocalToWorldVector},
  {"OutputDebugInfo", IPhysicsObject_OutputDebugInfo},
  {"RecheckCollisionFilter", IPhysicsObject_RecheckCollisionFilter},
  {"RecheckContactPoints", IPhysicsObject_RecheckContactPoints},
  {"RemoveHinged", IPhysicsObject_RemoveHinged},
  {"RemoveShadowController", IPhysicsObject_RemoveShadowController},
  {"RemoveTrigger", IPhysicsObject_RemoveTrigger},
  {"SetAngleVelocity", IPhysicsObject_SetAngleVelocity},
  {"SetAngleVelocityInstantaneous", IPhysicsObject_SetAngleVelocityInstantaneous},
  {"SetBuoyancyRatio", IPhysicsObject_SetBuoyancyRatio},
  {"SetCallbackFlags", IPhysicsObject_SetCallbackFlags},
  {"SetContents", IPhysicsObject_SetContents},
  {"SetDamping", IPhysicsObject_SetDamping},
  {"SetDragCoefficient", IPhysicsObject_SetDragCoefficient},
  {"SetGameFlags", IPhysicsObject_SetGameFlags},
  {"SetGameIndex", IPhysicsObject_SetGameIndex},
  {"SetMass", IPhysicsObject_SetMass},
  {"SetInertia", IPhysicsObject_SetInertia},
  {"SetMaterial", IPhysicsObject_SetMaterial},
  {"SetMaterialIndex", IPhysicsObject_SetMaterialIndex},
  {"SetShadow", IPhysicsObject_SetShadow},
  {"UpdateShadow", IPhysicsObject_UpdateShadow},
  {"ComputeShadowControl", IPhysicsObject_ComputeShadowControl},
  {"SetVelocity", IPhysicsObject_SetVelocity},
  {"SetVelocityInstantaneous", IPhysicsObject_SetVelocityInstantaneous},
  {"Sleep", IPhysicsObject_Sleep},
  {"Wake", IPhysicsObject_Wake},
  {"WorldToLocal", IPhysicsObject_WorldToLocal},
  {"WorldToLocalVector", IPhysicsObject_WorldToLocalVector},
  {"GetIndex", IPhysicsObject_GetIndex},
  {"GetBuoyancyRatio", IPhysicsObject_GetBuoyancyRatio},
  {"GetSpeedDamping", IPhysicsObject_GetSpeedDamping},
  {"GetRotDamping", IPhysicsObject_GetRotDamping},
  {"SetAngleDragCoefficient", IPhysicsObject_SetAngleDragCoefficient},
  {"GetShadowPos", IPhysicsObject_GetShadowPos},
  {"GetShadowAngles", IPhysicsObject_GetShadowAngles},
  {"GetPositionMatrix", IPhysicsObject_GetPositionMatrix},
  {"IsPenetrating", IPhysicsObject_IsPenetrating},
  {"GetMesh", IPhysicsObject_GetMesh},
  {"GetMeshConvexes", IPhysicsObject_GetMeshConvexes},
  {"__tostring", IPhysicsObject___tostring},
  {"__eq", IPhysicsObject___eq},
  {NULL, NULL}
};


/*
** Open IPhysicsObject object
*/
LUALIB_API int luaopen_IPhysicsObject (lua_State *L) {
  lua_pushinteger(L, IMotionEvent::SIM_NOTHING); lua_setglobal(L, "SIM_NOTHING");
  lua_pushinteger(L, IMotionEvent::SIM_LOCAL_ACCELERATION); lua_setglobal(L, "SIM_LOCAL_ACCELERATION");
  lua_pushinteger(L, IMotionEvent::SIM_LOCAL_ACCELERATION); lua_setglobal(L, "SIM_PHYSICS");
  lua_pushinteger(L, IMotionEvent::SIM_LOCAL_FORCE); lua_setglobal(L, "SIM_LOCAL_FORCE");
  lua_pushinteger(L, IMotionEvent::SIM_GLOBAL_ACCELERATION); lua_setglobal(L, "SIM_GLOBAL_ACCELERATION");
  lua_pushinteger(L, IMotionEvent::SIM_GLOBAL_FORCE); lua_setglobal(L, "SIM_GLOBAL_FORCE");
  luaL_newmetatable(L, LUA_PHYSICSOBJECTLIBNAME);
  luaL_register(L, NULL, IPhysicsObjectmeta);
  lua_pushvalue(L, -1);  /* push metatable */
  lua_setfield(L, -2, "__index");  /* metatable.__index = metatable */
  lua_pushstring(L, "physicsobject");
  lua_setfield(L, -2, "__type");  /* metatable.__type = "physicsobject" */
  return 1;
}


static int IPhysicsSurfaceProps_GetPhysicsParameters (lua_State *L) {
  surfacephysicsparams_t pParamsOut;
  luaL_checkphysicssurfaceprops(L, 1)->GetPhysicsParameters(luaL_checkint(L, 2), &pParamsOut);
  lua_pushsurfacephysicsparams(L, &pParamsOut);
  return 1;
}

static int IPhysicsSurfaceProps_GetPhysicsProperties (lua_State *L) {
  float density, thickness, friction, elasticity;
  luaL_checkphysicssurfaceprops(L, 1)->GetPhysicsProperties(luaL_checkint(L, 2), &density, &thickness, &friction, &elasticity);
  lua_pushnumber(L, density);
  lua_pushnumber(L, thickness);
  lua_pushnumber(L, friction);
  lua_pushnumber(L, elasticity);
  return 4;
}

static int IPhysicsSurfaceProps_GetPropName (lua_State *L) {
  lua_pushstring(L, luaL_checkphysicssurfaceprops(L, 1)->GetPropName(luaL_checkint(L, 2)));
  return 1;
}

static int IPhysicsSurfaceProps_GetString (lua_State *L) {
  lua_pushstring(L, luaL_checkphysicssurfaceprops(L, 1)->GetString((unsigned short)luaL_checkinteger(L, 2)));
  return 1;
}

static int IPhysicsSurfaceProps_GetSurfaceData (lua_State *L) {
  lua_pushsurfacedata(L, luaL_checkphysicssurfaceprops(L, 1)->GetSurfaceData(luaL_checkint(L, 2)));
  return 1;
}

static int IPhysicsSurfaceProps_GetSurfaceIndex (lua_State *L) {
  lua_pushinteger(L, luaL_checkphysicssurfaceprops(L, 1)->GetSurfaceIndex(luaL_checkstring(L, 2)));
  return 1;
}

static int IPhysicsSurfaceProps_ParseSurfaceData (lua_State *L) {
  lua_pushinteger(L, luaL_checkphysicssurfaceprops(L, 1)->ParseSurfaceData(luaL_checkstring(L, 2), luaL_checkstring(L, 3)));
  return 1;
}

static int IPhysicsSurfaceProps_SurfacePropCount (lua_State *L) {
  lua_pushinteger(L, luaL_checkphysicssurfaceprops(L, 1)->SurfacePropCount());
  return 1;
}

static int IPhysicsSurfaceProps___tostring (lua_State *L) {
  lua_pushfstring(L, "IPhysicsSurfaceProps: %p", luaL_checkudata(L, 1, "IPhysicsSurfaceProps"));
  return 1;
}


static const luaL_Reg IPhysicsSurfacePropsmeta[] = {
  {"GetPhysicsParameters", IPhysicsSurfaceProps_GetPhysicsParameters},
  {"GetPhysicsProperties", IPhysicsSurfaceProps_GetPhysicsProperties},
  {"GetPropName", IPhysicsSurfaceProps_GetPropName},
  {"GetString", IPhysicsSurfaceProps_GetString},
  {"GetSurfaceData", IPhysicsSurfaceProps_GetSurfaceData},
  {"GetSurfaceIndex", IPhysicsSurfaceProps_GetSurfaceIndex},
  {"ParseSurfaceData", IPhysicsSurfaceProps_ParseSurfaceData},
  {"SurfacePropCount", IPhysicsSurfaceProps_SurfacePropCount},
  {"__tostring", IPhysicsSurfaceProps___tostring},
  {NULL, NULL}
};


/*
** Open IPhysicsSurfaceProps object
*/
LUALIB_API int luaopen_IPhysicsSurfaceProps (lua_State *L) {
  luaL_newmetatable(L, LUA_PHYSICSSURFACEPROPSLIBNAME);
  luaL_register(L, NULL, IPhysicsSurfacePropsmeta);
  lua_pushvalue(L, -1);  /* push metatable */
  lua_setfield(L, -2, "__index");  /* metatable.__index = metatable */
  lua_pushstring(L, "physicssurfaceprops");
  lua_setfield(L, -2, "__type");  /* metatable.__type = "physicssurfaceprops" */
  lua_pushphysicssurfaceprops(L, physprops);
  lua_setglobal(L, "physprops");  /* set global physprops */
  return 1;
}

