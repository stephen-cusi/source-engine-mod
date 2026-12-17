//========= Copyright HL2SB, all rights reserved. ============//
//
// Purpose: HL2SB: GMod's .pcf engine-particle Lua surface, client half.
//
//          A .pcf particle system ("CNewParticleEffect" in GMod terms) is the
//          *engine's* particle simulator -- game.AddParticles() loads the
//          file, PrecacheParticleSystem() registers a named system from it,
//          and these bindings spawn instances of it:
//
//              game.AddParticles( "particles/explosion.pcf" )
//              PrecacheParticleSystem( "ExplosionCore_wall" )
//              CreateParticleSystemNoEntity( "ExplosionCore_wall", pos )
//              CreateParticleSystem( ent, "ExplosionCore_wall", PATTACH_POINT_FOLLOW )
//              ent:CreateParticleEffect( "ExplosionCore_wall", 1 )
//
//          The shared globals ParticleEffect / ParticleEffectAttach live in
//          game/shared/lua/lparticle_system.cpp (GMod realm: Shared -- the
//          server half dispatches the "ParticleEffect" TE, which lands in
//          c_particle_system.cpp's ParticleEffectCallback) and call the
//          HL2SB_Client* helpers here on the client.
//
//          Lua wrappers hold a handle invalidated by native effect destruction.
//
// $NoKeywords: $
//===========================================================================//

#ifdef CLIENT_DLL

#include "cbase.h"
#include "luamanager.h"
#include "luasrclib.h"
#include "luabinding.h"
#include "mathlib/lvector.h"
#include "lbaseentity_shared.h"	// lua_pushentity / luaL_checkentity
#include "lnewparticle.h"
#include "particles_new.h"
#include "particle_parse.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

extern ConVar hl2sb_dev_msgs;

// ---------------------------------------------------------------------------
// The particle manager owns the effect's lifetime. Its reference list clears
// Lua handles when the effect is destroyed.
// ---------------------------------------------------------------------------
struct LuaNewParticleUD
{
	explicit LuaNewParticleUD( CNewParticleEffect *pEffect ) : m_pEffect( pEffect ) {}

	HPARTICLEFFECT m_pEffect;
};

static int LuaNewParticle_gc( lua_State *Lstate )
{
	LuaNewParticleUD *pUD = (LuaNewParticleUD *)luaL_testudata( Lstate, 1, "CNewParticleEffect" );
	if ( pUD && lua_rawlen( Lstate, 1 ) == sizeof( LuaNewParticleUD ) )
	{
		// Detach without ending the C++ lifetime if Lua calls __gc explicitly.
		pUD->m_pEffect.Set( nullptr );
	}
	return 0;
}

void HL2SB_PushNewParticleEffect( lua_State *L, CNewParticleEffect *pEffect )
{
	if ( pEffect == NULL )
	{
		lua_pushnil( L );
		return;
	}
	new ( lua_newuserdata( L, sizeof( LuaNewParticleUD ) ) ) LuaNewParticleUD( pEffect );
	luaL_getmetatable( L, "CNewParticleEffect" );
	lua_setmetatable( L, -2 );
}

static LuaNewParticleUD *LuaNewParticle_checkudata( lua_State *Lstate, int iArg )
{
	LuaNewParticleUD *pUD = (LuaNewParticleUD *)luaL_checkudata( Lstate, iArg, "CNewParticleEffect" );
	if ( pUD == NULL || lua_rawlen( Lstate, iArg ) != sizeof( LuaNewParticleUD ) )
		luaL_argerror( Lstate, iArg, "CNewParticleEffect expected" );
	return pUD;
}

static CNewParticleEffect *LuaNewParticle_getalive( lua_State *Lstate, int iArg )
{
	LuaNewParticleUD *pUD = LuaNewParticle_checkudata( Lstate, iArg );
	CNewParticleEffect *pEffect = pUD->m_pEffect();
	return ( pEffect && !pEffect->GetRemoveFlag() ) ? pEffect : NULL;
}

static CNewParticleEffect *LuaNewParticle_checkalive( lua_State *Lstate, int iArg )
{
	CNewParticleEffect *pEffect = LuaNewParticle_getalive( Lstate, iArg );
	if ( pEffect == NULL )
		luaL_error( Lstate, "Tried to use a NULL CNewParticleEffect!" );
	return pEffect;
}

// ---------------------------------------------------------------------------
// Creation helpers shared with lparticle_system.cpp (ParticleEffect /
// ParticleEffectAttach client halves).
// ---------------------------------------------------------------------------

// CNewParticleEffect::Create with CP0/CP1 at vecPos and CP0 oriented by
// angOrient -- the exact setup ParticleEffectCallback runs for the
// entity-less "ParticleEffect" TE, so a server-dispatched effect and a locally
// created one look the same.
static CNewParticleEffect *HL2SB_CreateAt( const char *pszName,
	const Vector &vecPos, const QAngle &angOrient )
{
	CSmartPtr<CNewParticleEffect> pEffect = CNewParticleEffect::Create( NULL, pszName );
	if ( pEffect.GetObject() == NULL || !pEffect->IsValid() )
	{
		if ( hl2sb_dev_msgs.GetBool() )
			luasrc_LuaInfoMsgF( "[HL2SB] ParticleEffect('%s'): the particle system is unknown -- was it loaded with game.AddParticles and registered with PrecacheParticleSystem?\n", pszName );
		return pEffect.GetObject();   // may still be non-NULL; IsValid() answers it
	}
	pEffect->SetSortOrigin( vecPos );
	pEffect->SetControlPoint( 0, vecPos );
	pEffect->SetControlPoint( 1, vecPos );
	Vector vecForward, vecRight, vecUp;
	AngleVectors( angOrient, &vecForward, &vecRight, &vecUp );
	pEffect->SetControlPointOrientation( 0, vecForward, vecRight, vecUp );
	return pEffect.GetObject();
}

CNewParticleEffect *HL2SB_ClientCreateParticleEffect( const char *pszName,
	const Vector &vecPos, const QAngle &angOrient, CBaseEntity *pParent )
{
	if ( pParent == NULL )
		return HL2SB_CreateAt( HL2SB_ResolveImpactParticleName( pszName ), vecPos, angOrient );
	if ( pParent->IsDormant() )
		return NULL;

	// Match the custom-origin setup of the networked particle callback.
	CNewParticleEffect *pEffect = pParent->ParticleProp()->Create( pszName, PATTACH_CUSTOMORIGIN );
	if ( pEffect != NULL && pEffect->IsValid() )
	{
		pEffect->SetSortOrigin( vecPos );
		pEffect->SetControlPoint( 0, vecPos );
		pEffect->SetControlPoint( 1, vecPos );
		Vector vecForward, vecRight, vecUp;
		AngleVectors( angOrient, &vecForward, &vecRight, &vecUp );
		pEffect->SetControlPointOrientation( 0, vecForward, vecRight, vecUp );
	}
	return pEffect;
}

CNewParticleEffect *HL2SB_ClientAttachParticleEffect( const char *pszName,
	int iAttachType, CBaseEntity *pEntity, int iAttachmentPoint )
{
	if ( pEntity == NULL )
		return NULL;
	CNewParticleEffect *pEffect = pEntity->ParticleProp()->Create( pszName,
		(ParticleAttachment_t)iAttachType, iAttachmentPoint );
	if ( pEffect != NULL && !pEffect->IsValid() )
	{
		if ( hl2sb_dev_msgs.GetBool() )
			luasrc_LuaInfoMsgF( "[HL2SB] ParticleEffectAttach('%s'): the particle system is unknown -- was it loaded with game.AddParticles and registered with PrecacheParticleSystem?\n", pszName );
	}
	return pEffect;
}

// ---------------------------------------------------------------------------
// CNewParticleEffect methods (names follow the GMod wiki page).
// ---------------------------------------------------------------------------

LUA_REGISTRATION_INIT( CNewParticleEffectReg );

// IsValid()
LUA_BINDING_BEGIN( CNewParticleEffectReg, IsValid, "method", "Returns whether the particle effect is valid and not scheduled for removal.", "client" )
{
	LuaNewParticleUD *pUD = LuaNewParticle_checkudata( L, 1 );
	CNewParticleEffect *pEffect = pUD->m_pEffect();
	lua_pushboolean( L, ( pEffect != NULL && pEffect->IsValid() && !pEffect->GetRemoveFlag() ) ? 1 : 0 );
	return 1;
}
LUA_BINDING_END()

// GetEffectName()
LUA_BINDING_BEGIN( CNewParticleEffectReg, GetEffectName, "method", "Returns the particle system's name.", "client" )
{
	CNewParticleEffect *pEffect = LuaNewParticle_checkalive( L, 1 );
	const char *pszName = pEffect->GetEffectName();
	lua_pushstring( L, pszName ? pszName : "" );
	return 1;
}
LUA_BINDING_END()

// GetOwner()
LUA_BINDING_BEGIN( CNewParticleEffectReg, GetOwner, "method", "Returns the entity the particle effect is attached to, or NULL.", "client" )
{
	CNewParticleEffect *pEffect = LuaNewParticle_checkalive( L, 1 );
	lua_pushentity( L, pEffect->GetOwner() );
	return 1;
}
LUA_BINDING_END()

// The engine stores control points in fixed arrays. Its assertions are disabled in Release.
static int OPGM_ReadParticleControlPoint( lua_State *L, int argument )
{
	const lua_Integer point = luaL_checkinteger( L, argument );
	return point >= 0 && point < MAX_PARTICLE_CONTROL_POINTS ? static_cast<int>( point ) : -1;
}

// SetControlPoint( controlPoint, position )
LUA_BINDING_BEGIN( CNewParticleEffectReg, SetControlPoint, "method", "Sets the position of the given control point.", "client" )
{
	CNewParticleEffect *pEffect = LuaNewParticle_checkalive( L, 1 );
	const int nPoint = OPGM_ReadParticleControlPoint( L, 2 );
	if ( nPoint >= 0 )
		pEffect->SetControlPoint( nPoint, luaL_checkvector( L, 3 ) );
	return 0;
}
LUA_BINDING_END()

// SetControlPointEntity( controlPoint, entity )
LUA_BINDING_BEGIN( CNewParticleEffectReg, SetControlPointEntity, "method", "Makes the given control point follow the entity's origin.", "client" )
{
	CNewParticleEffect *pEffect = LuaNewParticle_checkalive( L, 1 );
	const int nPoint = OPGM_ReadParticleControlPoint( L, 2 );
	if ( nPoint >= 0 )
		pEffect->SetControlPointEntity( nPoint, luaL_checkentity( L, 3 ) );
	return 0;
}
LUA_BINDING_END()

// SetControlPointOrientation( controlPoint, orientation ) -- a GMod Quaternion
// table { x, y, z, w } -- or ( controlPoint, forward, right, up ).
LUA_BINDING_BEGIN( CNewParticleEffectReg, SetControlPointOrientation, "method", "Sets the orientation of the given control point, either from a Quaternion or from forward/right/up vectors.", "client" )
{
	CNewParticleEffect *pEffect = LuaNewParticle_checkalive( L, 1 );
	const int nPoint = OPGM_ReadParticleControlPoint( L, 2 );
	if ( nPoint < 0 )
		return 0;
	if ( lua_istable( L, 3 ) )
	{
		Quaternion q;
		lua_getfield( L, 3, "x" ); q.x = (float)luaL_optnumber( L, -1, 0 ); lua_pop( L, 1 );
		lua_getfield( L, 3, "y" ); q.y = (float)luaL_optnumber( L, -1, 0 ); lua_pop( L, 1 );
		lua_getfield( L, 3, "z" ); q.z = (float)luaL_optnumber( L, -1, 0 ); lua_pop( L, 1 );
		lua_getfield( L, 3, "w" ); q.w = (float)luaL_optnumber( L, -1, 1 ); lua_pop( L, 1 );

		QAngle ang;
		QuaternionAngles( q, ang );
		Vector vecForward, vecRight, vecUp;
		AngleVectors( ang, &vecForward, &vecRight, &vecUp );
		pEffect->SetControlPointOrientation( nPoint, vecForward, vecRight, vecUp );
	}
	else
	{
		pEffect->SetControlPointOrientation( nPoint, luaL_checkvector( L, 3 ),
			luaL_checkvector( L, 4 ), luaL_checkvector( L, 5 ) );
	}
	return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( CNewParticleEffectReg, SetControlPointForwardVector, "method", "Sets the forward vector of the given control point.", "client" )
{
	CNewParticleEffect *pEffect = LuaNewParticle_checkalive( L, 1 );
	const int nPoint = OPGM_ReadParticleControlPoint( L, 2 );
	if ( nPoint >= 0 )
		pEffect->SetControlPointForwardVector( nPoint, luaL_checkvector( L, 3 ) );
	return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( CNewParticleEffectReg, SetControlPointUpVector, "method", "Sets the up vector of the given control point.", "client" )
{
	CNewParticleEffect *pEffect = LuaNewParticle_checkalive( L, 1 );
	const int nPoint = OPGM_ReadParticleControlPoint( L, 2 );
	if ( nPoint >= 0 )
		pEffect->SetControlPointUpVector( nPoint, luaL_checkvector( L, 3 ) );
	return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( CNewParticleEffectReg, SetControlPointRightVector, "method", "Sets the right vector of the given control point.", "client" )
{
	CNewParticleEffect *pEffect = LuaNewParticle_checkalive( L, 1 );
	const int nPoint = OPGM_ReadParticleControlPoint( L, 2 );
	if ( nPoint >= 0 )
		pEffect->SetControlPointRightVector( nPoint, luaL_checkvector( L, 3 ) );
	return 0;
}
LUA_BINDING_END()

// SetControlPointParent( controlPoint, parentControlPoint )
LUA_BINDING_BEGIN( CNewParticleEffectReg, SetControlPointParent, "method", "Sets the parent control point of the given control point.", "client" )
{
	CNewParticleEffect *pEffect = LuaNewParticle_checkalive( L, 1 );
	const int nPoint = OPGM_ReadParticleControlPoint( L, 2 );
	if ( nPoint < 0 )
		return 0;
	const int nParent = OPGM_ReadParticleControlPoint( L, 3 );
	if ( nParent >= 0 )
		pEffect->SetControlPointParent( nPoint, nParent );
	return 0;
}
LUA_BINDING_END()

// AddControlPoint( controlPoint, entity, attachType, attachmentName, offset )
LUA_BINDING_BEGIN( CNewParticleEffectReg, AddControlPoint, "method", "Adds a control point that follows the given entity.", "client" )
{
	CNewParticleEffect *pEffect = LuaNewParticle_checkalive( L, 1 );
	CBaseEntity *pOwner = pEffect->GetOwner();
	if ( !pOwner )
		return 0;
	const int nPoint = OPGM_ReadParticleControlPoint( L, 2 );
	if ( nPoint < 0 )
		return 0;
	CBaseEntity *pEntity = luaL_checkentity( L, 3 );
	const ParticleAttachment_t iAttachType = static_cast<ParticleAttachment_t>(
		clamp( luaL_checkint( L, 4 ), 0, MAX_PATTACH_TYPES - 1 ) );
	const char *pszAttachment = lua_isnoneornil( L, 5 ) ? NULL : luaL_checkstring( L, 5 );
	Vector vecOffset = lua_isnoneornil( L, 6 ) ? vec3_origin : luaL_checkvector( L, 6 );

	pOwner->ParticleProp()->AddControlPoint( pEffect, nPoint, pEntity, iAttachType, pszAttachment, vecOffset );
	return 0;
}
LUA_BINDING_END()

// StartEmission( infiniteOnly )
LUA_BINDING_BEGIN( CNewParticleEffectReg, StartEmission, "method", "Restarts emission of a particle effect stopped with StopEmission.", "client" )
{
	CNewParticleEffect *pEffect = LuaNewParticle_getalive( L, 1 );
	if ( pEffect )
		pEffect->StartEmission( luaL_optboolean( L, 2, 0 ) ? true : false );
	return 0;
}
LUA_BINDING_END()

// StopEmission( infiniteOnly, removeAllParticles, wakeOnStop )
LUA_BINDING_BEGIN( CNewParticleEffectReg, StopEmission, "method", "Stops emission of the particle effect; existing particles play out unless removeAllParticles is set.", "client" )
{
	CNewParticleEffect *pEffect = LuaNewParticle_getalive( L, 1 );
	if ( pEffect && pEffect->IsValid() )
	{
		const bool bInfiniteOnly = lua_isboolean( L, 2 ) && lua_toboolean( L, 2 );
		const bool bRemoveAllParticles = lua_isboolean( L, 3 ) && lua_toboolean( L, 3 );
		const bool bWakeOnStop = lua_isboolean( L, 4 ) && lua_toboolean( L, 4 );
		pEffect->StopEmission( bInfiniteOnly, bRemoveAllParticles, bWakeOnStop );
	}
	return 0;
}
LUA_BINDING_END()

// StopEmissionAndDestroyImmediately()
LUA_BINDING_BEGIN( CNewParticleEffectReg, StopEmissionAndDestroyImmediately, "method", "Stops the particle effect and destroys it immediately.", "client" )
{
	// The particle manager can expire this handle while Lua still holds it.
	CNewParticleEffect *pEffect = LuaNewParticle_getalive( L, 1 );
	if ( !pEffect || !pEffect->IsValid() )
		return 0;
	CBaseEntity *pOwner = pEffect->GetOwner();
	if ( pOwner && pOwner->ParticleProp() )
		pOwner->ParticleProp()->StopEmissionAndDestroyImmediately( pEffect );
	else
		pEffect->StopEmission( false, true );
	return 0;
}
LUA_BINDING_END()

// IsFinished()
LUA_BINDING_BEGIN( CNewParticleEffectReg, IsFinished, "method", "Returns whether the particle effect has finished and is scheduled for removal.", "client" )
{
	LuaNewParticleUD *pUD = LuaNewParticle_checkudata( L, 1 );
	CNewParticleEffect *pEffect = pUD->m_pEffect();
	lua_pushboolean( L, ( pEffect == NULL || !pEffect->IsValid() || pEffect->GetRemoveFlag() ) ? 1 : 0 );
	return 1;
}
LUA_BINDING_END()

// SetShouldDraw( shouldDraw )
LUA_BINDING_BEGIN( CNewParticleEffectReg, SetShouldDraw, "method", "Sets whether the particle effect is drawn.", "client" )
{
	CNewParticleEffect *pEffect = LuaNewParticle_getalive( L, 1 );
	if ( pEffect )
		pEffect->SetShouldDraw( luaL_checkboolean( L, 2 ) ? true : false );
	return 0;
}
LUA_BINDING_END()

// SetShouldSimulate( shouldSimulate ) / GetShouldSimulate()
LUA_BINDING_BEGIN( CNewParticleEffectReg, SetShouldSimulate, "method", "Sets whether the particle effect is simulated.", "client" )
{
	CNewParticleEffect *pEffect = LuaNewParticle_checkalive( L, 1 );
	pEffect->SetShouldSimulate( luaL_checkboolean( L, 2 ) ? true : false );
	return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( CNewParticleEffectReg, GetShouldSimulate, "method", "Returns whether the particle effect is simulated.", "client" )
{
	CNewParticleEffect *pEffect = LuaNewParticle_checkalive( L, 1 );
	lua_pushboolean( L, pEffect->ShouldSimulate() ? 1 : 0 );
	return 1;
}
LUA_BINDING_END()

// SetSortOrigin( position )
LUA_BINDING_BEGIN( CNewParticleEffectReg, SetSortOrigin, "method", "Sets the position used to sort (depth order) the particle effect.", "client" )
{
	CNewParticleEffect *pEffect = LuaNewParticle_checkalive( L, 1 );
	pEffect->SetSortOrigin( luaL_checkvector( L, 2 ) );
	return 0;
}
LUA_BINDING_END()

// Restart() -- kill what is on screen and emit from the start again.
LUA_BINDING_BEGIN( CNewParticleEffectReg, Restart, "method", "Restarts the particle simulation from the beginning.", "client" )
{
	CNewParticleEffect *pEffect = LuaNewParticle_checkalive( L, 1 );
	pEffect->StopEmission( false, true, false );
	pEffect->StartEmission( false );
	return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( CNewParticleEffectReg, SetIsViewModelEffect, "method", "Sets whether the particle effect uses viewmodel attachment positioning.", "client" )
{
	CNewParticleEffect *pEffect = LuaNewParticle_getalive( L, 1 );
	if ( pEffect && pEffect->IsValid() )
		pEffect->SetIsViewModelEffect( lua_toboolean( L, 2 ) != 0 );
	return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( CNewParticleEffectReg, IsViewModelEffect, "method", "Returns whether the particle effect uses viewmodel attachment positioning.", "client" )
{
	CNewParticleEffect *pEffect = LuaNewParticle_getalive( L, 1 );
	if ( !pEffect || !pEffect->IsValid() )
		return 0;
	lua_pushboolean( L, pEffect->IsViewModelEffect() );
	return 1;
}
LUA_BINDING_END()

// GetAutoUpdateBBox() -- whether the render bounds are recomputed from the
// live particles every frame.
LUA_BINDING_BEGIN( CNewParticleEffectReg, GetAutoUpdateBBox, "method", "Returns whether the particle system's bounding box updates automatically.", "client" )
{
	CNewParticleEffect *pEffect = LuaNewParticle_checkalive( L, 1 );
	lua_pushboolean( L, pEffect->GetAutoUpdateBBox() ? 1 : 0 );
	return 1;
}
LUA_BINDING_END()

// GetHighestControlPoint() -- highest CP id the definition actually uses.
LUA_BINDING_BEGIN( CNewParticleEffectReg, GetHighestControlPoint, "method", "Returns the highest control point number used by the particle system.", "client" )
{
	CNewParticleEffect *pEffect = LuaNewParticle_checkalive( L, 1 );
	lua_pushnumber( L, pEffect->GetHighestControlPoint() );
	return 1;
}
LUA_BINDING_END()

// GetRenderBounds() -- the current bounding box of the system's particles.
LUA_BINDING_BEGIN( CNewParticleEffectReg, GetRenderBounds, "method", "Returns mins, maxs of the particle system's bounding box.", "client" )
{
	CNewParticleEffect *pEffect = LuaNewParticle_checkalive( L, 1 );
	Vector vecMins, vecMaxs;
	pEffect->GetRenderBounds( vecMins, vecMaxs );
	lua_pushvector( L, vecMins );
	lua_pushvector( L, vecMaxs );
	return 2;
}
LUA_BINDING_END()

// Manual rendering remains available when automatic rendering is disabled.
LUA_BINDING_BEGIN( CNewParticleEffectReg, Render, "method", "Renders the particle system using the current render context.", "client" )
{
	CNewParticleEffect *pEffect = LuaNewParticle_checkalive( L, 1 );
	CMatRenderContextPtr pRenderContext( materials );
	pEffect->Render( pRenderContext, pEffect->IsTwoPass(), NULL );
	return 0;
}
LUA_BINDING_END()

// ---------------------------------------------------------------------------
// Globals: CreateParticleSystem( ent, name, attachType, attachmentID, offset )
// and CreateParticleSystemNoEntity( name, pos, ang ).
// ---------------------------------------------------------------------------

static int LuaGlobal_CreateParticleSystem( lua_State *Lstate )
{
	CBaseEntity *pEnt = luaL_checkentity( Lstate, 1 );
	const char *pszName = luaL_checkstring( Lstate, 2 );
	int iAttachType = clamp( luaL_checkint( Lstate, 3 ), 0, MAX_PATTACH_TYPES - 1 );
	int iAttachment = luaL_optint( Lstate, 4, INVALID_PARTICLE_ATTACHMENT );
	Vector vecOffset = lua_isnoneornil( Lstate, 5 ) ? vec3_origin : luaL_checkvector( Lstate, 5 );

	CNewParticleEffect *pEffect = pEnt->ParticleProp()->Create( pszName,
		(ParticleAttachment_t)iAttachType, iAttachment, vecOffset );
	if ( pEffect == NULL || !pEffect->IsValid() )
	{
		if ( hl2sb_dev_msgs.GetBool() )
			luasrc_LuaInfoMsgF( "[HL2SB] CreateParticleSystem('%s'): the particle system is unknown -- was it loaded with game.AddParticles and registered with PrecacheParticleSystem?\n", pszName );
		return 0;
	}
	HL2SB_PushNewParticleEffect( Lstate, pEffect );
	return 1;
}

static int LuaGlobal_CreateParticleSystemNoEntity( lua_State *Lstate )
{
	const char *pszName = luaL_checkstring( Lstate, 1 );
	Vector vecPos = luaL_checkvector( Lstate, 2 );
	QAngle angOrient( 0, 0, 0 );
	if ( !lua_isnoneornil( Lstate, 3 ) )
		angOrient = luaL_checkangle( Lstate, 3 );
	CNewParticleEffect *pEffect = HL2SB_CreateAt( pszName, vecPos, angOrient );
	if ( !pEffect || !pEffect->IsValid() )
		return 0;
	HL2SB_PushNewParticleEffect( Lstate, pEffect );
	return 1;
}

static int OPGM_NewParticleToString( lua_State *L )
{
	CNewParticleEffect *pEffect = LuaNewParticle_getalive( L, 1 );
	char description[256];
	V_snprintf( description, sizeof( description ), "CNewParticleEffect [%s]",
		pEffect && pEffect->IsValid() ? pEffect->GetEffectName() : "NULL" );
	lua_pushstring( L, description );
	return 1;
}

// ---------------------------------------------------------------------------
// luaopen: the metatable + the two globals.  Registered under CLIENT_DLL in
// lsrcinit.cpp's luasrclibs table.
// ---------------------------------------------------------------------------
LUALIB_API int luaopen_CNewParticleEffect( lua_State *Lstate )
{
	luaL_newmetatable( Lstate, "CNewParticleEffect" );
	LUA_REGISTRATION_COMMIT( CNewParticleEffectReg );
	lua_pushvalue( Lstate, -1 );
	lua_setfield( Lstate, -2, "__index" );
	lua_pushcfunction( Lstate, LuaNewParticle_gc );
	lua_setfield( Lstate, -2, "__gc" );
	lua_pushcfunction( Lstate, OPGM_NewParticleToString );
	lua_setfield( Lstate, -2, "__tostring" );
	lua_pop( Lstate, 1 );

	lua_pushcfunction( Lstate, LuaGlobal_CreateParticleSystem );
	lua_setglobal( Lstate, "CreateParticleSystem" );
	lua_pushcfunction( Lstate, LuaGlobal_CreateParticleSystemNoEntity );
	lua_setglobal( Lstate, "CreateParticleSystemNoEntity" );
	return 0;
}

#endif // CLIENT_DLL
