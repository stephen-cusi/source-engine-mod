//====== Copyright © 1996-2005, Valve Corporation, All rights reserved. =======//
//
// Purpose: 
//
// $NoKeywords: $
//
//=============================================================================//

#define lvector_cpp

#include "vector.h"
#include "tier1/fmtstr.h"
#include "lua.hpp"
#include "luasrclib.h"
#include "lvector.h"
#include "mathlib.h"
#include <stdio.h>
// HL2SB: Angle:RotateAroundAxis needs MatrixBuildRotationAboutAxis( VMatrix&, ... ),
// which is an inline in vmatrix.h (mathlib.h does not pull it in).
#include "vmatrix.h"
// HL2SB: Vector:ToScreen projects through the debug overlay's world->screen
// call (client realm).
#include "engine/ivdebugoverlay.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

/*
** access functions (stack -> C)
*/


LUA_API lua_Vector &lua_tovector (lua_State *L, int idx) {
  lua_Vector *v = (lua_Vector *)luaL_checkudata(L, idx, "Vector");
  return *v;
}


LUA_API lua_QAngle &lua_toangle (lua_State *L, int idx) {
  lua_QAngle *v = (lua_QAngle *)luaL_checkudata(L, idx, LUA_QANGLELIBNAME);
  return *v;
}



/*
** push functions (C -> stack)
*/


LUA_API void lua_pushvector (lua_State *L, const lua_Vector &v) {
  lua_Vector *pVec = (lua_Vector *)lua_newuserdata(L, sizeof(lua_Vector));
  *pVec = v;
  luaL_getmetatable(L, "Vector");
  lua_setmetatable(L, -2);
}


LUA_API void lua_pushangle (lua_State *L, const lua_QAngle &v) {
  lua_QAngle *pVec = (lua_QAngle *)lua_newuserdata(L, sizeof(lua_QAngle));
  *pVec = v;
  luaL_getmetatable(L, LUA_QANGLELIBNAME);
  lua_setmetatable(L, -2);
}


LUALIB_API lua_Vector &luaL_checkvector (lua_State *L, int narg) {
  lua_Vector *d = (lua_Vector *)luaL_checkudata(L, narg, "Vector");
  return *d;
}


LUALIB_API lua_QAngle &luaL_checkangle (lua_State *L, int narg) {
  lua_QAngle *d = (lua_QAngle *)luaL_checkudata(L, narg, LUA_QANGLELIBNAME);
  return *d;
}


LUALIB_API lua_Vector &luaL_optvector (lua_State *L, int narg,
                                                     Vector *def) {
  return luaL_opt(L, luaL_checkvector, narg, *def);
}


LUALIB_API lua_QAngle &luaL_optangle (lua_State *L, int narg,
                                                     QAngle *def) {
  return luaL_opt(L, luaL_checkangle, narg, *def);
}


static int Vector_Cross (lua_State *L) {
  lua_pushvector(L, luaL_checkvector(L, 1).Cross(luaL_checkvector(L, 2)));
  return 1;
}

static void HL2SB_NormalizeLuaVector( Vector &vec ) {
  const float length = sqrtf( vec.x * vec.x + vec.y * vec.y + vec.z * vec.z );
  const float scale = 1.0f / ( length + 1.0e-10f );
  vec.x *= scale;
  vec.y *= scale;
  vec.z *= scale;
}

// HL2SB GMod compat: the Vector methods GMod scripts use that this fork never
// bound.  Vector:Angle() is the first one a ported SWEP needs:
// weapon_flechettegun/shared.lua:77 does ent:SetAngles( fwd:Angle() ) and threw
//     attempt to call a nil value (method 'Angle')
// 20 times in one session, stopping the shot before ents.Create() could run.
static int Vector_Angle (lua_State *L) {
  Vector vec = luaL_checkvector(L, 1);
  HL2SB_NormalizeLuaVector( vec );
  QAngle angAngles;
  VectorAngles( vec, angAngles );
  lua_pushangle(L, angAngles);
  return 1;
}

// HL2SB (2026-09-21): Vector:AngleEx( up ) -- wiki: "Returns the angle required
// for the vector to point in its direction, using the given up reference"
// instead of Angle()'s world-up heuristic.  scp173 turns to face its victim
// through this every think (FaceVictim / FacePoint); with the method nil the
// call raised once per think and the statue never rotated.  VectorAngles has
// the exact forward+up overload.
//
// The forward+up VectorAngles degenerates when forward is (anti)parallel to
// up: CrossProduct(up, forward) == 0 and VectorNormalizeFast hands NaN down the
// line, so the angles come back NaN -- and SetAngles(NaN) on a vphysics-solid
// entity drove the physics solver into an infinite loop (whole process frozen
// on scp173's first FaceVictim).  Fall back to the world-up form whenever the
// inputs are not finite or the cross collapses. Normalize the inputs first,
// so a small but nonzero up vector does not lose its direction.
static int Vector_AngleEx (lua_State *L) {
  Vector vecForward = luaL_checkvector(L, 1);
  Vector vecUp = luaL_checkvector(L, 2);
  QAngle angAngles;

  if ( vecForward.IsValid() && vecUp.IsValid() ) {
    HL2SB_NormalizeLuaVector( vecForward );
    HL2SB_NormalizeLuaVector( vecUp );
  }
  Vector vecLeft = vecUp.Cross(vecForward);
  if ( !vecForward.IsValid() || !vecUp.IsValid() || !vecLeft.IsValid() ||
       ( vecLeft.x == 0.0f && vecLeft.y == 0.0f && vecLeft.z == 0.0f ) )
    VectorAngles( vecForward, angAngles );
  else
    VectorAngles( vecForward, vecUp, angAngles );

  if ( !angAngles.IsValid() )
    angAngles.Init();

  lua_pushangle(L, angAngles);
  return 1;
}

static int Vector_ToTable (lua_State *L) {
  Vector vec = luaL_checkvector(L, 1);

  lua_createtable(L, 3, 0);
  lua_pushnumber(L, vec.x); lua_rawseti(L, -2, 1);
  lua_pushnumber(L, vec.y); lua_rawseti(L, -2, 2);
  lua_pushnumber(L, vec.z); lua_rawseti(L, -2, 3);
  return 1;
}

static int Vector_GetNormalized (lua_State *L) {
  Vector vec = luaL_checkvector(L, 1);
  HL2SB_NormalizeLuaVector( vec );
  lua_pushvector(L, vec);
  return 1;
}

//-----------------------------------------------------------------------------
// HL2SB GMod compat: the rest of the Vector methods the wiki documents.
//
// GetNormal() matters most: it is GMod's spelling of GetNormalized(), and
// SCP-096's melee uses it to aim its knockback --
//
//     v:SetVelocity( moveAdd + ( self.Enemy:GetPos() - self:GetPos() ):GetNormal() * 100 )
//                                                                     init.lua:372
//
// so the first hit it landed raised "attempt to call a nil value (method
// 'GetNormal')", which killed the behaviour coroutine: the bot kept playing its
// run animation with no AI left behind it, i.e. running on the spot.
//-----------------------------------------------------------------------------
static int Vector_GetNormal (lua_State *L) {
  Vector vec = luaL_checkvector(L, 1);
  HL2SB_NormalizeLuaVector( vec );
  lua_pushvector(L, vec);
  return 1;
}

static int Vector_SetUnpacked (lua_State *L) {
  Vector &vec = luaL_checkvector(L, 1);
  vec.x = (float)luaL_checknumber(L, 2);
  vec.y = (float)luaL_checknumber(L, 3);
  vec.z = (float)luaL_checknumber(L, 4);
  return 0;
}

static int Vector_Unpack (lua_State *L) {
  Vector vec = luaL_checkvector(L, 1);
  lua_pushnumber(L, vec.x);
  lua_pushnumber(L, vec.y);
  lua_pushnumber(L, vec.z);
  return 3;
}

static int Vector_IsEqualTol (lua_State *L) {
  Vector vec = luaL_checkvector(L, 1);
  Vector other = luaL_checkvector(L, 2);
  float flTolerance = (float)luaL_optnumber(L, 3, 0.0);
  const float zDifference = vec.z - other.z;

  // Preserve the reference's ordered final comparison under fast-math builds.
  lua_pushboolean(L, !(fabs(vec.x - other.x) > flTolerance) &&
                     !(fabs(vec.y - other.y) > flTolerance) &&
                     FloatAbsBits(zDifference) <= 0x7f800000u &&
                     FloatAbsBits(flTolerance) <= 0x7f800000u &&
                     fabs(zDifference) <= flTolerance);
  return 1;
}

// GMod's Vector:Normalize() normalises the vector IN PLACE and answers
// nothing (the reference binding returns zero values; the length is what
// Vector:Length is for).  This used to return the normalised value without
// touching the receiver, which is visibly wrong for the canonical GMod idiom
//
//     local vel = self:GetVelocity()
//     vel:Normalize()
//     ... use vel ...
//
// (weapon_nyangun's ENT:Draw does exactly that).  The return value is gone
// too now: no caller in the tree consumed it, and a reference script testing
// the result would see a vector where the reference answers nil.
static int Vector_Normalize (lua_State *L) {
  HL2SB_NormalizeLuaVector( luaL_checkvector(L, 1) );
  return 0;
}

/*
** HL2SB: GMod's Vector:Rotate( angle ).
**
** Rotates the vector by the given angle and stores the result back in the same
** Lua vector -- it is in place in GMod, and callers depend on that:
**
**     vel:Rotate( Angle( 0, 90, 0 ) )
**     vel.z = 0
**
** (weapon_nyangun's ENT:Draw).  The angle is applied as a change of basis built
** from AngleVectors(); the rotation matrix that GMod multiplies with carries
** the NEGATED right vector in its y column (AngleMatrix + VectorRotate), so
** the y term subtracts, and the rotation is in place with no return value.
*/
static int Vector_Rotate (lua_State *L) {
  Vector &v = luaL_checkvector(L, 1);
  const QAngle ang = luaL_checkangle(L, 2);

  Vector fwd, right, up;
  AngleVectors(ang, &fwd, &right, &up);

  v = fwd * v.x - right * v.y + up * v.z;
  return 0;
}

static int Vector_Distance (lua_State *L) {
  lua_pushnumber(L, luaL_checkvector(L, 1).DistTo(luaL_checkvector(L, 2)));
  return 1;
}

static int Vector_DistTo (lua_State *L) {
  lua_pushnumber(L, luaL_checkvector(L, 1).DistTo(luaL_checkvector(L, 2)));
  return 1;
}

static int Vector_DistToSqr (lua_State *L) {
  lua_pushnumber(L, luaL_checkvector(L, 1).DistToSqr(luaL_checkvector(L, 2)));
  return 1;
}

static int Vector_Dot (lua_State *L) {
  lua_pushnumber(L, luaL_checkvector(L, 1).Dot(luaL_checkvector(L, 2)));
  return 1;
}

static int Vector_Init (lua_State *L) {
  luaL_checkvector(L, 1).Init(luaL_optnumber(L, 2, 0.0f), luaL_optnumber(L, 3, 0.0f), luaL_optnumber(L, 4, 0.0f));
  return 0;
}

static int Vector_Invalidate (lua_State *L) {
  luaL_checkvector(L, 1).Invalidate();
  return 0;
}

static int Vector_IsLengthGreaterThan (lua_State *L) {
  lua_pushboolean(L, luaL_checkvector(L, 1).IsLengthGreaterThan(luaL_checknumber(L, 2)));
  return 1;
}

static int Vector_IsLengthLessThan (lua_State *L) {
  lua_pushboolean(L, luaL_checkvector(L, 1).IsLengthLessThan(luaL_checknumber(L, 2)));
  return 1;
}

static int Vector_IsValid (lua_State *L) {
  lua_pushboolean(L, luaL_checkvector(L, 1).IsValid());
  return 1;
}

/*
** HL2SB GMod compat: Vector:IsZero().
**
** GMod's stock sent_ball.lua:79 does
**     if ( !self:GetBallColor():IsZero() ) then return end
** and GMod's Vector has IsZero; this fork only had the engine's C++ helper, so
** the call raised "attempt to call a nil value (method 'IsZero')" and aborted
** ENT:Initialize before it could pick a random colour.
**
** mathlib's Vector::IsZero() (public/mathlib/vector.h:139) is exactly the
** tolerance test GMod's does -- every component within 0.01 of zero -- so it is
** used directly rather than reimplemented.  GMod's Color has no IsZero (it is
** not in Color's method list), so none was added there; nothing needs it.
*/
static int Vector_IsZero (lua_State *L) {
  lua_pushboolean(L, luaL_checkvector(L, 1).IsZero());
  return 1;
}

static int Vector_Length (lua_State *L) {
  lua_pushnumber(L, luaL_checkvector(L, 1).Length());
  return 1;
}

static int Vector_Length2D (lua_State *L) {
  lua_pushnumber(L, luaL_checkvector(L, 1).Length2D());
  return 1;
}

static int Vector_Length2DSqr (lua_State *L) {
  lua_pushnumber(L, luaL_checkvector(L, 1).Length2DSqr());
  return 1;
}

static int Vector_LengthSqr (lua_State *L) {
  lua_pushnumber(L, luaL_checkvector(L, 1).LengthSqr());
  return 1;
}

static int Vector_Max (lua_State *L) {
  lua_pushvector(L, luaL_checkvector(L, 1).Max(luaL_checkvector(L, 2)));
  return 1;
}

static int Vector_Min (lua_State *L) {
  lua_pushvector(L, luaL_checkvector(L, 1).Min(luaL_checkvector(L, 2)));
  return 1;
}

static int Vector_MulAdd (lua_State *L) {
  luaL_checkvector(L, 1).MulAdd(luaL_checkvector(L, 2), luaL_checkvector(L, 3), luaL_checknumber(L, 4));
  return 0;
}

// ===== HL2SB GMod compat (2026-09-25): Vector:Set/Add/Sub/Mul/Div ============
// GMod's mutating vector methods (wiki: they change the original vector and
// skip object construction).  First Person Body captures them once at load
// and drives every body transform through them, so a nil here killed the
// whole draw chain.  Mul/Div accept a number or a vector, like GMod.
static int Vector_Set (lua_State *L) {
  luaL_checkvector(L, 1) = luaL_checkvector(L, 2);
  return 0;
}

static int Vector_Add (lua_State *L) {
  luaL_checkvector(L, 1) += luaL_checkvector(L, 2);
  return 0;
}

static int Vector_Sub (lua_State *L) {
  luaL_checkvector(L, 1) -= luaL_checkvector(L, 2);
  return 0;
}

static int Vector_Mul (lua_State *L) {
  if ( lua_type( L, 2 ) == LUA_TNUMBER )
    luaL_checkvector(L, 1) *= luaL_checknumber(L, 2);
  else
    luaL_checkvector(L, 1) *= luaL_checkvector(L, 2);
  return 0;
}

static int Vector_Div (lua_State *L) {
  if ( lua_type( L, 2 ) == LUA_TNUMBER )
    luaL_checkvector(L, 1) /= luaL_checknumber(L, 2);
  else
    luaL_checkvector(L, 1) /= luaL_checkvector(L, 2);
  return 0;
}

static int Vector_Negate (lua_State *L) {
  luaL_checkvector(L, 1).Negate();
  return 0;
}

static int Vector_NormalizeInPlace (lua_State *L) {
  lua_pushnumber(L, luaL_checkvector(L, 1).NormalizeInPlace());
  return 1;
}

static int Vector_Random (lua_State *L) {
  luaL_checkvector(L, 1).Random(luaL_checknumber(L, 2), luaL_checknumber(L, 3));
  return 0;
}

static int Vector_WithinAABox (lua_State *L) {
  lua_pushboolean(L, luaL_checkvector(L, 1).WithinAABox(luaL_checkvector(L, 2), luaL_checkvector(L, 3)));
  return 1;
}

static int Vector_Zero (lua_State *L) {
  luaL_checkvector(L, 1).Zero();
  return 0;
}

/*
** HL2SB GMod compat: GMod's Vector component names.
**
** GMod's Vector accepts x/X/r/1, y/Y/g/2 and z/Z/b/3 (GMod wiki: Vector).
** This fork only accepted x/y/z, so GMod's sent_ball -- whose GetBallColor() is
** declared NetworkVar( "Vector", 0, "BallColor" ) and whose ENT:Draw reads
** c.r / c.g / c.b -- got nil for all three and died on
** "attempt to perform arithmetic on a nil value".
**
** Only the colour spelling is added here (what the entity needs); the same
** trick for QAngle's p/y/r/roll spelling is QAngle_FieldToComponent below.
*/
static int Vector_FieldToComponent (const char *field) {
  if (strcmp(field, "x") == 0 || strcmp(field, "r") == 0) return 0;
  if (strcmp(field, "y") == 0 || strcmp(field, "g") == 0) return 1;
  if (strcmp(field, "z") == 0 || strcmp(field, "b") == 0) return 2;
  return -1;
}

static int Vector___index (lua_State *L) {
  Vector v = luaL_checkvector(L, 1);
  int iComponent = -1;
  if (lua_type(L, 2) == LUA_TNUMBER) {
    // HL2SB GMod compat: v[1] / v[2] / v[3] read x / y / z (GLua standard
    // indexing; hl1sweps' CalcBob does velocity[1]*velocity[1] +
    // velocity[2]*velocity[2] every frame).  Out-of-range integer keys keep
    // falling through to the metatable below (nil for non-methods).
    // GMod truncates the number key through (int)GetNumber -- v[1.9] also
    // answers x -- and the out-of-range test is unsigned, so negatives miss.
    const int iKey = (int)lua_tonumber(L, 2);
    if (iKey >= 1 && iKey <= 3)
      iComponent = iKey - 1;
  }
  else {
    const char *field = luaL_checkstring(L, 2);
    iComponent = Vector_FieldToComponent(field);
  }
  if (iComponent == 0)
    lua_pushnumber(L, v.x);
  else if (iComponent == 1)
    lua_pushnumber(L, v.y);
  else if (iComponent == 2)
    lua_pushnumber(L, v.z);
  else {
    lua_getmetatable(L, 1);
    lua_pushvalue(L, 2);
    lua_gettable(L, -2);
  }
  return 1;
}

static int Vector___newindex (lua_State *L) {
  int iComponent = -1;
  if (lua_type(L, 2) == LUA_TNUMBER) {
    // GMod truncates the number key through (int)GetNumber -- v[1.9] also
    // answers x -- and the out-of-range test is unsigned, so negatives miss.
    const int iKey = (int)lua_tonumber(L, 2);
    if (iKey >= 1 && iKey <= 3)
      iComponent = iKey - 1;
  }
  else {
    const char *field = luaL_checkstring(L, 2);
    iComponent = Vector_FieldToComponent(field);
  }
  if (iComponent == 0)
    luaL_checkvector(L, 1).x = (vec_t)luaL_checknumber(L, 3);
  else if (iComponent == 1)
    luaL_checkvector(L, 1).y = (vec_t)luaL_checknumber(L, 3);
  else if (iComponent == 2)
    luaL_checkvector(L, 1).z = (vec_t)luaL_checknumber(L, 3);
  return 0;
}

static int Vector___tostring (lua_State *L) {
  const Vector &value = luaL_checkvector(L, 1);
  char text[128];
  Q_snprintf(text, sizeof(text), "%.3f %.3f %.3f", value.x, value.y, value.z);
  lua_pushstring(L, text);
  return 1;
}

static int Vector___eq (lua_State *L) {
  lua_pushboolean(L, luaL_checkvector(L, 1) == luaL_checkvector(L, 2));
  return 1;
}

static int Vector___add (lua_State *L) {
  lua_pushvector(L, luaL_checkvector(L, 1) + luaL_checkvector(L, 2));
  return 1;
}

static int Vector___sub (lua_State *L) {
  lua_pushvector(L, luaL_checkvector(L, 1) - luaL_checkvector(L, 2));
  return 1;
}

static int Vector___mul (lua_State *L) {
  switch(lua_type(L, 1)) {
	case LUA_TNUMBER:
      lua_pushvector(L, luaL_checknumber(L, 1) * luaL_checkvector(L, 2));
	  break;
	case LUA_TUSERDATA:
	default:
      // HL2SB (2026-10-04): Vector * Vector is component-wise in the
      // reference engine (the portalgun viewmodel bone-mod base accumulates
      // inherited bone scales with ms = ms * pscale); a Vector operand here
      // used to raise "bad argument #2 to 'mul' (number expected, got Vector)"
      // every frame.
      if ( lua_isnumber(L, 2) )
      {
        lua_pushvector(L, luaL_checkvector(L, 1) * luaL_checknumber(L, 2));
      }
      else
      {
        lua_pushvector(L, luaL_checkvector(L, 1) * luaL_checkvector(L, 2));
      }
	  break;
  }
  return 1;
}

static int Vector___div (lua_State *L) {
  lua_pushvector(L, luaL_checkvector(L, 1) / luaL_checknumber(L, 2));
  return 1;
}

static int Vector___unm (lua_State *L) {
  lua_pushvector(L, -luaL_checkvector(L, 1));
  return 1;
}

// HL2SB GMod compat: Vector:ToScreen() (GMod wiki: projects the world point
// onto the screen; returns a table with visible / x / y).  hl1sweps' custom
// crosshair draws through it every HUD paint.  The projection is the engine
// debug overlay's own world->screen call -- the same one the engine's 3D text
// and beam debug draw paths use -- with x/y in pixels, visible meaning "in
// front of the view and on screen".  Server realm has no screen and answers
// the invisible form, which is what every shared caller needs.
static int Vector_ToScreen (lua_State *L) {
  Vector v = luaL_checkvector(L, 1);
  bool bVisible = false;
  float x = 0.0f, y = 0.0f;
#ifdef CLIENT_DLL
  extern IVDebugOverlay *debugoverlay;
  if ( debugoverlay != NULL )
  {
    Vector screen;
    if ( debugoverlay->ScreenPosition( v, screen ) == 0 )
    {
      bVisible = true;
      x = screen.x;
      y = screen.y;
    }
  }
#endif
  lua_newtable(L);
  lua_pushboolean(L, bVisible);
  lua_setfield(L, -2, "visible");
  lua_pushnumber(L, x);
  lua_setfield(L, -2, "x");
  lua_pushnumber(L, y);
  lua_setfield(L, -2, "y");
  return 1;
}


static const luaL_Reg Vectormeta[] = {
  {"Cross", Vector_Cross},
  {"Angle", Vector_Angle},
  {"AngleEx", Vector_AngleEx},
  {"ToTable", Vector_ToTable},
  {"ToScreen", Vector_ToScreen},  // HL2SB: hl1sweps crosshair projection
  {"GetNormalized", Vector_GetNormalized},
  {"GetNegated", Vector___unm},
// HL2SB GMod compat: GMod's documented Vector surface (see the definitions above).
{"GetNormal", Vector_GetNormal},
{"Unpack", Vector_Unpack},
  {"SetUnpacked", Vector_SetUnpacked},
{"IsEqualTol", Vector_IsEqualTol},
  {"Normalize", Vector_Normalize},
  {"Rotate", Vector_Rotate},
  {"Distance", Vector_Distance},
  {"DistTo", Vector_DistTo},
  {"DistToSqr", Vector_DistToSqr},
  {"Dot", Vector_Dot},
  {"DotProduct", Vector_Dot},  // HL2SB 2026-10-04: GMod's long spelling
  {"Init", Vector_Init},
  {"Invalidate", Vector_Invalidate},
  {"IsLengthGreaterThan", Vector_IsLengthGreaterThan},
  {"IsLengthLessThan", Vector_IsLengthLessThan},
  {"IsValid", Vector_IsValid},
  {"IsZero", Vector_IsZero},
  {"Length", Vector_Length},
  {"Length2D", Vector_Length2D},
  {"Length2DSqr", Vector_Length2DSqr},
  {"LengthSqr", Vector_LengthSqr},
  {"Max", Vector_Max},
  {"Min", Vector_Min},
  {"MulAdd", Vector_MulAdd},
  {"Negate", Vector_Negate},
  {"NormalizeInPlace", Vector_NormalizeInPlace},
  {"Random", Vector_Random},
  {"WithinAABox", Vector_WithinAABox},
  {"Zero", Vector_Zero},
  {"__index", Vector___index},
  {"__newindex", Vector___newindex},
  {"__tostring", Vector___tostring},
  {"__eq", Vector___eq},
  {"Add", Vector_Add},
  {"Sub", Vector_Sub},
  {"Mul", Vector_Mul},
  {"Div", Vector_Div},
  {"Set", Vector_Set},
  {"__add", Vector___add},
  {"__sub", Vector___sub},
  {"__mul", Vector___mul},
  {"__div", Vector___div},
  {"__unm", Vector___unm},
  {NULL, NULL}
};


static int luasrc_Vector (lua_State *L) {
  // HL2SB: GMod's three Vector() signatures (https://wiki.facepunch.com/gmod/Global.Vector):
  //   Vector( x, y, z )   - numbers, the original signature
  //   Vector( vector )    - a copy
  //   Vector( "x y z" )   - parsed when all three components are present
  // The string form is the one that matters for GMod Lua:
  // Vector( GetConVarString( "cl_playercolor" ) ) is written by
  // garrysmod/gamemodes/sandbox/gamemode/editor_player.lua, and here it used to raise
  // "bad argument #1 to 'Vector' (number expected, got string)".
  if ( lua_type( L, 1 ) == LUA_TSTRING )
  {
    Vector v = vec3_origin;

    if ( sscanf( lua_tostring( L, 1 ), "%f %f %f", &v.x, &v.y, &v.z ) == 3 )
    {
      lua_pushvector( L, v );
      return 1;
    }
  }

  const lua_Vector *source = (const lua_Vector *)luaL_testudata( L, 1, "Vector" );
  if ( source != NULL )
  {
    lua_pushvector( L, *source );
    return 1;
  }

  lua_pushvector( L, Vector( (vec_t)lua_tonumber( L, 1 ), (vec_t)lua_tonumber( L, 2 ), (vec_t)lua_tonumber( L, 3 ) ) );
  return 1;
}


static int luasrc_LerpVector (lua_State *L) {
  const float fraction = (float)luaL_checknumber(L, 1);
  const Vector &from = luaL_checkvector(L, 2);
  const Vector &to = luaL_checkvector(L, 3);
  lua_pushvector(L, from + (to - from) * fraction);
  return 1;
}

static const luaL_Reg Vector_funcs[] = {
  {"Vector", luasrc_Vector},
  {"LerpVector", luasrc_LerpVector},
  {NULL, NULL}
};


/*
** Open Vector object
*/
LUALIB_API int luaopen_Vector (lua_State *L) {
  luaL_newmetatable(L, LUA_VECTORLIBNAME);
  luaL_register(L, NULL, Vectormeta);
  lua_pushstring(L, "vector");
  lua_setfield(L, -2, "__type");  /* metatable.__type = "vector" */
  luaL_register(L, "_G", Vector_funcs);
  lua_pop(L, 1);
  Vector origin = vec3_origin;
  lua_pushvector(L, origin);
  lua_setglobal(L, "vec3_origin");  /* set global vec3_origin */
  Vector invalid = vec3_invalid;
  lua_pushvector(L, invalid);
  lua_setglobal(L, "vec3_invalid");  /* set global vec3_invalid */
  return 1;
}


static int QAngle_Add (lua_State *L) {
  luaL_checkangle(L, 1) += luaL_checkangle(L, 2);
  return 0;
}

static int QAngle_Sub (lua_State *L) {
  luaL_checkangle(L, 1) -= luaL_checkangle(L, 2);
  return 0;
}

static int QAngle_Mul (lua_State *L) {
  luaL_checkangle(L, 1) *= luaL_checknumber(L, 2);
  return 0;
}

static int QAngle_Div (lua_State *L) {
  luaL_checkangle(L, 1) /= luaL_checknumber(L, 2);
  return 0;
}

static int QAngle_IsEqualTol (lua_State *L) {
  const QAngle &a = luaL_checkangle(L, 1);
  const QAngle &b = luaL_checkangle(L, 2);
  const float tolerance = (float)luaL_checknumber(L, 3);
  lua_pushboolean(L, fabsf(a.x - b.x) <= tolerance && fabsf(a.y - b.y) <= tolerance && fabsf(a.z - b.z) <= tolerance);
  return 1;
}

static int QAngle_Normalize (lua_State *L) {
  QAngle &a = luaL_checkangle(L, 1);
  a.x = AngleNormalize(a.x);
  a.y = AngleNormalize(a.y);
  a.z = AngleNormalize(a.z);
  return 0;
}

static int QAngle_Zero (lua_State *L) {
  luaL_checkangle(L, 1).Init(0.0f, 0.0f, 0.0f);
  return 0;
}

static int QAngle_IsZero (lua_State *L) {
  const QAngle &a = luaL_checkangle(L, 1);
  lua_pushboolean(L, a.x == 0.0f && a.y == 0.0f && a.z == 0.0f);
  return 1;
}

static int QAngle_Unpack (lua_State *L) {
  const QAngle &a = luaL_checkangle(L, 1);
  lua_pushnumber(L, a.x);
  lua_pushnumber(L, a.y);
  lua_pushnumber(L, a.z);
  return 3;
}

static int QAngle_Random (lua_State *L) {
  QAngle &a = luaL_checkangle(L, 1);
  a.Random((vec_t)luaL_optnumber(L, 2, -360.0f), (vec_t)luaL_optnumber(L, 3, 360.0f));
  return 0;
}

static int QAngle_SetUnpacked (lua_State *L) {
  QAngle &a = luaL_checkangle(L, 1);
  a.x = (vec_t)luaL_checknumber(L, 2);
  a.y = (vec_t)luaL_checknumber(L, 3);
  a.z = (vec_t)luaL_checknumber(L, 4);
  return 0;
}

static int QAngle_ToTable (lua_State *L) {
  const QAngle &a = luaL_checkangle(L, 1);
  lua_createtable(L, 3, 0);
  lua_pushnumber(L, a.x); lua_rawseti(L, -2, 1);
  lua_pushnumber(L, a.y); lua_rawseti(L, -2, 2);
  lua_pushnumber(L, a.z); lua_rawseti(L, -2, 3);
  return 1;
}

/*
** HL2SB: GMod's QAngle component names and direction helpers.
**
** GMod spells an Angle's components p / y / r (pitch / yaw / roll), not
** x / y / z, and every GMod script that reads one -- weapon_nyangun's draw code
** does `local vz = vel:Angle().p` -- was getting nil.  Both spellings are
** accepted here; the engine's own x/y/z stays because in-tree HL2SB scripts use
** it.  Angle:Forward/Right/Up are GMod's direction helpers; HL2SB never bound
** them, so `self:GetAngles():Forward()` and `ang:Right()` / `ang:Up()` (all three
** used by weapon_nyangun) raised "attempt to call a nil value (method ...)".
*/
static bool QAngle_FieldToComponent (const char *field, int *out)
{
  if (field[0] == 'p' || field[0] == 'P' || field[0] == 'x' || field[0] == 'X') { *out = 0; return true; }
  if (field[0] == 'y' || field[0] == 'Y') { *out = 1; return true; }
  if (field[0] == 'r' || field[0] == 'R' || field[0] == 'z' || field[0] == 'Z') { *out = 2; return true; }
  return false;
}

static int QAngle_Forward (lua_State *L) {
  QAngle ang = luaL_checkangle(L, 1);
  Vector fwd;
  AngleVectors(ang, &fwd, NULL, NULL);
  lua_pushvector(L, fwd);
  return 1;
}

static int QAngle_Right (lua_State *L) {
  QAngle ang = luaL_checkangle(L, 1);
  Vector right;
  AngleVectors(ang, NULL, &right, NULL);
  lua_pushvector(L, right);
  return 1;
}

static int QAngle_Up (lua_State *L) {
  QAngle ang = luaL_checkangle(L, 1);
  Vector up;
  AngleVectors(ang, NULL, NULL, &up);
  lua_pushvector(L, up);
  return 1;
}

static int QAngle___index (lua_State *L) {
  QAngle v = luaL_checkangle(L, 1);

  if (lua_getmetatable(L, 1)) {
    lua_pushvalue(L, 2);
    lua_rawget(L, -2);
    if (!lua_isnil(L, -1))
      return 1;
    lua_pop(L, 2);
  }

  int component = 0;
  bool bKnown = false;
  if (lua_type(L, 2) == LUA_TNUMBER) {
    // HL2SB GMod compat: a[1] / a[2] / a[3] read pitch / yaw / roll
    // (hl1sweps' punch-angle helpers do c[1] = a[1] + b[1] on Angle objects
    // every frame through HL1_VectorAdd / HL1_VectorScale).
    // GMod truncates through (int)GetNumber -- a[1.9] also answers pitch.
    const int iKey = (int)lua_tonumber(L, 2);
    if (iKey >= 1 && iKey <= 3) {
      component = iKey - 1;
      bKnown = true;
    }
  }
  else {
    const char *field = luaL_checkstring(L, 2);
    bKnown = QAngle_FieldToComponent(field, &component);
  }
  if (bKnown)
    lua_pushnumber(L, v[component]);
  else
    lua_pushnil(L);
  return 1;
}

static int QAngle___newindex (lua_State *L) {
  int component = 0;
  bool bKnown = false;
  if (lua_type(L, 2) == LUA_TNUMBER) {
    // GMod truncates through (int)GetNumber -- a[1.9] also answers pitch.
    const int iKey = (int)lua_tonumber(L, 2);
    if (iKey >= 1 && iKey <= 3) {
      component = iKey - 1;
      bKnown = true;
    }
  }
  else {
    const char *field = luaL_checkstring(L, 2);
    bKnown = QAngle_FieldToComponent(field, &component);
  }
  if (bKnown)
    luaL_checkangle(L, 1)[component] = (vec_t)luaL_checknumber(L, 3);
  return 0;
}

static int QAngle___tostring (lua_State *L) {
  const QAngle &a = luaL_checkangle(L, 1);
  char text[128];
  Q_snprintf(text, sizeof(text), "%.3f %.3f %.3f", a.x, a.y, a.z);
  lua_pushstring(L, text);
  return 1;
}

static int QAngle___eq (lua_State *L) {
  lua_pushboolean(L, luaL_checkangle(L, 1) == luaL_checkangle(L, 2));
  return 1;
}

static int QAngle___add (lua_State *L) {
  lua_pushangle(L, luaL_checkangle(L, 1) + luaL_checkangle(L, 2));
  return 1;
}

static int QAngle___sub (lua_State *L) {
  lua_pushangle(L, luaL_checkangle(L, 1) - luaL_checkangle(L, 2));
  return 1;
}

static int QAngle___mul (lua_State *L) {
  if (lua_type(L, 1) == LUA_TNUMBER)
    lua_pushangle(L, luaL_checknumber(L, 1) * luaL_checkangle(L, 2));
  else
    lua_pushangle(L, luaL_checkangle(L, 1) * luaL_checknumber(L, 2));
  return 1;
}

static int QAngle___div (lua_State *L) {
  if (lua_type(L, 1) == LUA_TNUMBER)
    lua_pushangle(L, (1.0f / (float)luaL_checknumber(L, 1)) * luaL_checkangle(L, 2));
  else
    lua_pushangle(L, luaL_checkangle(L, 1) / luaL_checknumber(L, 2));
  return 1;
}

static int QAngle___unm (lua_State *L) {
  lua_pushangle(L, -luaL_checkangle(L, 1));
  return 1;
}


/*
** HL2SB GMod compat: Angle:RotateAroundAxis( Vector axis, number degrees ).
**
** Rotates the angle around a world-space axis, in place (GMod returns nothing).  Source's
** QAngle has no such helper, so the angle's forward/up basis is rotated by a matrix built
** for that axis and the angle is rebuilt from the result (mathlib's 3-argument
** VectorAngles keeps the roll, which is what the callers need):
**
**   - cod_c4's SWEP:DrawWorldModel orients the C4 in the hand with three of these
**     (addons/cod_c4/lua/weapons/seal6-c4/shared.lua:64-66), i.e. the world model was not
**     drawn at all while the method was nil;
**   - the throw (shared.lua:238) and the door knock (cod-c4/init.lua:303) use it too.
*/
static int QAngle_RotateAroundAxis (lua_State *L) {
  QAngle &ang = luaL_checkangle(L, 1);
  Vector axis = luaL_checkvector(L, 2);
  float degrees = luaL_checknumber(L, 3);

  Vector forward, right, up;

  AngleVectors( ang, &forward, &right, &up );

  VMatrix rotation;

  MatrixBuildRotationAboutAxis( rotation, axis, degrees );

  VectorAngles( rotation * forward, rotation * up, ang );

  return 0;
}


static const luaL_Reg QAnglemeta[] = {
  {"Add", QAngle_Add},
  {"Sub", QAngle_Sub},
  {"Mul", QAngle_Mul},
  {"Div", QAngle_Div},
  {"IsEqualTol", QAngle_IsEqualTol},
  // HL2SB: GMod's Angle direction helpers.
  {"Forward", QAngle_Forward},
  {"Right", QAngle_Right},
  {"Up", QAngle_Up},
  {"RotateAroundAxis", QAngle_RotateAroundAxis},
  {"Normalize", QAngle_Normalize},
  {"Zero", QAngle_Zero},
  {"IsZero", QAngle_IsZero},
  {"Unpack", QAngle_Unpack},
  {"Random", QAngle_Random},
  {"SetUnpacked", QAngle_SetUnpacked},
  {"ToTable", QAngle_ToTable},
  {"__index", QAngle___index},
  {"__newindex", QAngle___newindex},
  {"__tostring", QAngle___tostring},
  {"__eq", QAngle___eq},
  {"__add", QAngle___add},
  {"__sub", QAngle___sub},
  {"__mul", QAngle___mul},
  {"__div", QAngle___div},
  {"__unm", QAngle___unm},
  {NULL, NULL}
};


static int luasrc_QAngle (lua_State *L) {
  const int nArgs = lua_gettop(L);
  const int firstType = lua_type(L, 1);
  QAngle value(0.0f, 0.0f, 0.0f);
  bool parsedString = false;

  if (firstType == LUA_TSTRING) {
    float pitch, yaw, roll;
    const char *text = lua_tostring(L, 1);
    if (text && sscanf(text, "%f %f %f", &pitch, &yaw, &roll) == 3) {
      value.Init(pitch, yaw, roll);
      parsedString = true;
    }
  }

  if (nArgs > 0 && firstType == LUA_TUSERDATA) {
    QAngle *source = (QAngle *)luaL_testudata(L, 1, LUA_QANGLELIBNAME);
    if (source) {
      value = *source;
      lua_pushangle(L, value);
      return 1;
    }
  }

  if (!parsedString
      && (firstType == LUA_TNUMBER || firstType == LUA_TSTRING
          || lua_type(L, 2) == LUA_TNUMBER || lua_type(L, 2) == LUA_TSTRING
          || lua_type(L, 3) == LUA_TNUMBER || lua_type(L, 3) == LUA_TSTRING)) {
    value.x = (vec_t)lua_tonumber(L, 1);
    value.y = (vec_t)lua_tonumber(L, 2);
    value.z = (vec_t)lua_tonumber(L, 3);
  }

  lua_pushangle(L, value);
  return 1;
}


// HL2SB GMod compat (2026-09-25): Angle:Set( angle ) - copies the values
// (First Person Body captures it as ANGLE.Set at load).
static int QAngle_Set (lua_State *L) {
  luaL_checkangle(L, 1) = luaL_checkangle(L, 2);
  return 0;
}

static const luaL_Reg QAnglemeta_extra[] = {
  {"Set", QAngle_Set},
  {NULL, NULL}
};

static int luasrc_LerpAngle (lua_State *L) {
  const float fraction = (float)luaL_checknumber(L, 1);
  const QAngle &from = luaL_checkangle(L, 2);
  const QAngle &to = luaL_checkangle(L, 3);
  QAngle result = from;
  if (from.x != to.x || from.y != to.y || from.z != to.z) {
    Quaternion start, end, interpolated;
    AngleQuaternion(from, start);
    AngleQuaternion(to, end);
    QuaternionBlend( start, end, fraction, interpolated );
    QuaternionAngles(interpolated, result);
  }
  lua_pushangle(L, result);
  return 1;
}

static const luaL_Reg QAngle_funcs[] = {
  {"Angle", luasrc_QAngle},
  {"LerpAngle", luasrc_LerpAngle},
  {NULL, NULL}
};


/*
** Open QAngle object
*/
LUALIB_API int luaopen_QAngle (lua_State *L) {
  luaL_newmetatable(L, LUA_QANGLELIBNAME);
  luaL_register(L, NULL, QAnglemeta);
  luaL_register(L, NULL, QAnglemeta_extra);
  lua_pushstring(L, "Angle");
  lua_setfield(L, -2, "__type");  /* metatable.__type = "Angle" */
  luaL_register(L, "_G", QAngle_funcs);
  lua_pop(L, 1);
  return 1;
}

