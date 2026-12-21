#define leffects_cpp

#include "cbase.h"
#include "luamanager.h"
#include "lbaseentity_shared.h"
#include "mathlib/lvector.h"
#include "explode.h"
#include "EntityDissolve.h"
#include "beam_shared.h"
#include "itempents.h"
#include "recipientfilter.h"
#include "lColor.h"
#include <limits.h>

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

static float BeamRingOption( lua_State *L, const char *pszName, float flDefault )
{
	lua_getfield( L, 8, pszName );
	float flValue = lua_isnumber( L, -1 ) ? (float)lua_tonumber( L, -1 ) : flDefault;
	lua_pop( L, 1 );
	return flValue;
}

static int Effect_BeamRingPoint( lua_State *L )
{
	const Vector vecOrigin = luaL_checkvector( L, 1 );
	float flLife = (float)luaL_checknumber( L, 2 );
	const float flStart = (float)luaL_checknumber( L, 3 );
	const float flEnd = (float)luaL_checknumber( L, 4 );
	const float flWidth = (float)luaL_checknumber( L, 5 );
	const float flAmplitude = (float)luaL_checknumber( L, 6 );
	lua_Color color = luaL_checkcolor( L, 7 );

	int nSpeed = 0, nSpread = 0, nFlags = FBEAM_FADEOUT, nFrameRate = 0;
	float flDelay = 0.0f;
	char szMaterial[MAX_PATH] = "sprites/lgtning.vmt";
	if ( lua_istable( L, 8 ) )
	{
		nSpeed = (int)BeamRingOption( L, "speed", 0 );
		nSpread = (int)BeamRingOption( L, "spread", 0 );
		flDelay = BeamRingOption( L, "delay", 0 );
		nFlags = (int)BeamRingOption( L, "flags", FBEAM_FADEOUT );
		nFrameRate = (int)BeamRingOption( L, "framerate", 0 );
		lua_getfield( L, 8, "material" );
		if ( lua_isstring( L, -1 ) )
		{
			Q_strncpy( szMaterial, lua_tostring( L, -1 ), sizeof( szMaterial ) );
			const int nLength = Q_strlen( szMaterial );
			if ( nLength < 4 || Q_stricmp( szMaterial + nLength - 4, ".vmt" ) )
				Q_strncat( szMaterial, ".vmt", sizeof( szMaterial ) );
		}
		lua_pop( L, 1 );
	}

	if ( flLife <= 0.0f )
		flLife = 1.0f;

	const int nModel = CBaseEntity::PrecacheModel( szMaterial );
	if ( nModel <= 0 )
		return 0;

	CPVSFilter filter( vecOrigin );
	filter.SetIgnorePredictionCull( true );
	te->BeamRingPoint( filter, flDelay, vecOrigin, flStart, flEnd, nModel, 0, 0, nFrameRate,
		flLife, flWidth, nSpread, flAmplitude, color.r(), color.g(), color.b(), color.a(), nSpeed, nFlags );
	return 0;
}

static int OPGM_BubbleEffect( lua_State *L, bool trail )
{
	Vector &start = luaL_checkvector( L, 1 );
	Vector &end = luaL_checkvector( L, 2 );
	if ( !trail )
	{
		// The box updates both Lua vectors even if a later argument fails.
		const Vector mins( MIN( start.x, end.x ), MIN( start.y, end.y ), MIN( start.z, end.z ) );
		const Vector maxs( MAX( start.x, end.x ), MAX( start.y, end.y ), MAX( start.z, end.z ) );
		start = mins;
		end = maxs;
	}

	// Match signed truncation on all targets, including out-of-range inputs.
	const lua_Number value = luaL_checknumber( L, 3 );
	const int count = value >= INT_MIN && value < static_cast<lua_Number>( INT_MAX ) + 1.0
		? static_cast<int>( value ) : INT_MIN;
	const float height = (float)luaL_checknumber( L, 4 );
	const float speed = (float)luaL_optnumber( L, 5, 0 );
	const float delay = (float)luaL_optnumber( L, 6, 0 );

	// W_Precache refreshes the bubble sprite index for each map.
	extern short g_sModelIndexBubbles;
	const int model = g_sModelIndexBubbles;
	if ( model <= 0 )
		return 0;

	CPVSFilter filter( start );
	filter.SetIgnorePredictionCull( true );
	if ( trail )
		te->BubbleTrail( filter, delay, &start, &end, height, model, count, speed );
	else
		te->Bubbles( filter, delay, &start, &end, height, model, count, speed );
	return 0;
}

static int OPGM_Effect_Bubbles( lua_State *L )
{
	return OPGM_BubbleEffect( L, false );
}

static int OPGM_Effect_BubbleTrail( lua_State *L )
{
	return OPGM_BubbleEffect( L, true );
}

static const luaL_Reg server_effects[] = {
	{"BeamRingPoint", Effect_BeamRingPoint},
	{"Bubbles", OPGM_Effect_Bubbles},
	{"BubbleTrail", OPGM_Effect_BubbleTrail},
	{NULL, NULL}
};

static int Effect_Disslove( lua_State *L )
{
	CEntityDissolve::Create(luaL_checkentity(L, 1), luaL_checkstring(L, 2), luaL_checknumber(L, 3), luaL_checkint(L, 4), NULL );
	return 1;
}

static int Effect_Explosion( lua_State *L )
{
	ExplosionCreate(luaL_checkvector(L, 1), luaL_checkangle(L, 2), luaL_checkentity(L, 3), luaL_checkint(L, 4), luaL_checkint(L, 5), 
	luaL_checkboolean(L, 6), luaL_optnumber(L, 7, 0.0f ), luaL_optboolean(L, 8, false), luaL_optboolean(L, 9, false), luaL_optint(L, 10, -1));
	return 0;
}

static const luaL_Reg effects_funcs[] = {
	{"Dissolve", Effect_Disslove},
	{"ExplosionCreate", Effect_Explosion},
	{NULL, NULL}
};

LUALIB_API int luaopen_Effects (lua_State *L ) {
	luaL_register( L, "effects", server_effects );
	lua_pop( L, 1 );
	luaL_register( L, "effect", effects_funcs );
	return 1;
}
