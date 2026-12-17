//=============================================================================//
//
// HL2SB: the C half of GMod's `effects` library (client).
//
// GMod's lua/includes/modules/effects.lua only defines Register/Create/GetList
// in Lua.  effects.Bubbles / BubbleTrail / BeamRingPoint are C functions that
// GMod registers into the same global table BEFORE that module file runs; the
// module's module("effects") call then finds the table in package.loaded and
// merges its own Lua functions onto it.  The "effects" entry in lsrcinit.cpp's
// luasrclibs (which runs before the lua/includes dofile pass) wires this in
// exactly that way, so lua/effects/*.lua see the full GMod surface.
//
// Signatures audited against the wiki pages scraped to D:\project\wiki
// (effects_Bubbles/BubbleTrail/BeamRingPoint.txt, 2026-09):
//
//   effects.Bubbles( mins, maxs, count, height, speed = 0, delay = 0 )
//   effects.BubbleTrail( startPos, endPos, count, height, speed = 0, delay = 0 )
//   effects.BeamRingPoint( pos, lifetime, startRad, endRad, width, amplitude,
//                          color, extra )
//       extra = { speed, spread, delay, flags, framerate, material } -- all
//       optional; material defaults to "sprites/lgtning.vmt", like GMod.
//
// TracerSound uses the native near-miss distance and cooldown service.
// Its optional fourth argument replaces the selected sound script.
//
// Local effects use the client temp-entity dispatcher and its prediction
// rules. The dispatcher accepts delay, but local delivery is immediate.
//=============================================================================//

#include "cbase.h"

#include "itempents.h"
#include "c_recipientfilter.h"
#include "beam_flags.h"
#include "c_baseentity.h"			// C_BaseEntity::PrecacheModel
#include "luamanager.h"
#include "luasrclib.h"
#include "mathlib/lvector.h"
#include "lColor.h"
#include <limits.h>

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

extern ConVar hl2sb_dev_msgs;

#define HL2SB_EFFECTS_BUBBLE_MODEL "sprites/bubble.vmt"
#define HL2SB_EFFECTS_BEAM_MODEL "sprites/lgtning.vmt"

static int OPGM_EffectsInt( lua_Number value )
{
	// Match the binding's signed 32-bit truncation on every target.
	if ( !( value >= INT_MIN && value < static_cast<lua_Number>( INT_MAX ) + 1.0 ) )
		return INT_MIN;
	return static_cast<int>( value );
}

// effects.Bubbles( mins, maxs, count, height, speed = 0, delay = 0 )
//
static int leffects_Bubbles( lua_State *L )
{
	Vector &mins = luaL_checkvector( L, 1 );
	Vector &maxs = luaL_checkvector( L, 2 );
	// The native box normalizes the supplied corners in place, before it
	// validates the remaining arguments.
	const Vector orderedMins( MIN( mins.x, maxs.x ), MIN( mins.y, maxs.y ), MIN( mins.z, maxs.z ) );
	const Vector orderedMaxs( MAX( mins.x, maxs.x ), MAX( mins.y, maxs.y ), MAX( mins.z, maxs.z ) );
	mins = orderedMins;
	maxs = orderedMaxs;
	int count = OPGM_EffectsInt( luaL_checknumber( L, 3 ) );
	float height = (float)luaL_checknumber( L, 4 );
	float speed = (float)luaL_optnumber( L, 5, 0 );
	float delay = (float)luaL_optnumber( L, 6, 0 );

	int iModel = C_BaseEntity::PrecacheModel( HL2SB_EFFECTS_BUBBLE_MODEL );
	if ( iModel < 0 )
	{
		if ( hl2sb_dev_msgs.GetBool() )
			luasrc_LuaInfoMsgF( "[HL2SB] effects.Bubbles: model '%s' has no client model index\n",
				HL2SB_EFFECTS_BUBBLE_MODEL );
		return 0;
	}

	CLocalPlayerFilter filter;
	filter.SetIgnorePredictionCull( true );
	te->Bubbles( filter, delay, &mins, &maxs, height, iModel, count, speed );
	return 0;
}

// effects.BubbleTrail( startPos, endPos, count, height, speed = 0, delay = 0 )
static int leffects_BubbleTrail( lua_State *L )
{
	const Vector start = luaL_checkvector( L, 1 );
	const Vector end = luaL_checkvector( L, 2 );
	int count = OPGM_EffectsInt( luaL_checknumber( L, 3 ) );
	float height = (float)luaL_checknumber( L, 4 );
	float speed = (float)luaL_optnumber( L, 5, 0 );
	float delay = (float)luaL_optnumber( L, 6, 0 );

	int iModel = C_BaseEntity::PrecacheModel( HL2SB_EFFECTS_BUBBLE_MODEL );
	if ( iModel < 0 )
	{
		if ( hl2sb_dev_msgs.GetBool() )
			luasrc_LuaInfoMsgF( "[HL2SB] effects.BubbleTrail: model '%s' has no client model index\n",
				HL2SB_EFFECTS_BUBBLE_MODEL );
		return 0;
	}

	CLocalPlayerFilter filter;
	filter.SetIgnorePredictionCull( true );
	te->BubbleTrail( filter, delay, &start, &end, height, iModel, count, speed );
	return 0;
}

// effects.BeamRingPoint( pos, lifetime, startRad, endRad, width, amplitude,
//                        color, extra )
static int leffects_BeamRingPoint( lua_State *L )
{
	Vector pos = luaL_checkvector( L, 1 );
	float life = (float)luaL_checknumber( L, 2 );
	float startRadius = (float)luaL_checknumber( L, 3 );
	float endRadius = (float)luaL_checknumber( L, 4 );
	float width = (float)luaL_checknumber( L, 5 );
	float amplitude = (float)luaL_checknumber( L, 6 );
	lua_Color color = luaL_checkcolor( L, 7 );

	// wiki: extra table, every key optional.
	int speed = 0;
	int framerate = 0;
	int spread = 0;
	int flags = 0;
	float delay = 0;
	const char *material = HL2SB_EFFECTS_BEAM_MODEL;

	if ( lua_istable( L, 8 ) )
	{
		flags = FBEAM_FADEOUT;
		lua_getfield( L, 8, "speed" );
		if ( lua_isnumber( L, -1 ) ) speed = OPGM_EffectsInt( lua_tonumber( L, -1 ) );
		lua_pop( L, 1 );

		lua_getfield( L, 8, "spread" );
		if ( lua_isnumber( L, -1 ) ) spread = OPGM_EffectsInt( lua_tonumber( L, -1 ) );
		lua_pop( L, 1 );

		lua_getfield( L, 8, "delay" );
		if ( lua_isnumber( L, -1 ) ) delay = (float)lua_tonumber( L, -1 );
		lua_pop( L, 1 );

		lua_getfield( L, 8, "flags" );
		if ( lua_isnumber( L, -1 ) ) flags = OPGM_EffectsInt( lua_tonumber( L, -1 ) );
		lua_pop( L, 1 );

		lua_getfield( L, 8, "framerate" );
		if ( lua_isnumber( L, -1 ) ) framerate = OPGM_EffectsInt( lua_tonumber( L, -1 ) );
		lua_pop( L, 1 );

		lua_getfield( L, 8, "material" );
		if ( lua_isstring( L, -1 ) ) material = lua_tostring( L, -1 );
		lua_pop( L, 1 );
	}

	int iModel = C_BaseEntity::PrecacheModel( material );
	if ( iModel < 0 )
	{
		if ( hl2sb_dev_msgs.GetBool() )
			luasrc_LuaInfoMsgF( "[HL2SB] effects.BeamRingPoint: material '%s' has no client model index\n",
				material );
		return 0;
	}

	CLocalPlayerFilter filter;
	filter.SetIgnorePredictionCull( true );
	te->BeamRingPoint( filter, delay, pos, startRadius, endRadius, iModel, 0, 0, framerate,
		life, width, spread, amplitude, color.r(), color.g(), color.b(), color.a(), speed, flags );
	return 0;
}

extern void FX_TracerSound( const Vector &start, const Vector &end, int type, const char *soundOverride );

static int leffects_TracerSound( lua_State *L )
{
    const Vector &start = luaL_checkvector( L, 1 );
    const Vector &end = luaL_checkvector( L, 2 );
    const int type = OPGM_EffectsInt( luaL_optnumber( L, 3, 1 ) );
    const char *soundOverride = luaL_optstring( L, 4, NULL );
    FX_TracerSound( start, end, type, soundOverride );
    return 0;
}

static const luaL_Reg leffects_funcs[] = {
	{ "TracerSound", leffects_TracerSound },
	{ "Bubbles", leffects_Bubbles },
	{ "BubbleTrail", leffects_BubbleTrail },
	{ "BeamRingPoint", leffects_BeamRingPoint },
	{ NULL, NULL }
};

LUALIB_API int luaopen_HL2SBClientEffects (lua_State *L )
{
	// Lowercase "effects" -- the global table GMod's
	// lua/includes/modules/effects.lua merges onto via package.loaded.
	luaL_register( L, "effects", leffects_funcs );
	return 1;
}
