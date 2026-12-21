#include "cbase.h"
#include "c_baseanimating.h"
#include "client_thinklist.h"
#include "clientleafsystem.h"
#include "effect_dispatch_data.h"
#include "luamanager.h"
#include "luasrclib.h"
#include "leffect_dispatch_data.h"
#include "lbaseentity_shared.h"
#include "lvphysics_interface.h"
#include "mathlib/lvector.h"
#include "vphysics_interface.h"
#include "view.h"
#include "lua_effects.h"
#include <map>

#include "tier0/memdbgon.h"

static bool s_bLuaDOFMode = false;
static int s_nLuaEffects = 0;
static int s_nLuaEffectDepth = 0;
static std::map<unsigned int, int> s_ParentPhysicsNumbers;

bool HL2SB_LuaDOFMode()
{
	return s_bLuaDOFMode;
}

void HL2SB_ResetLuaDOFMode()
{
	s_bLuaDOFMode = false;
}

int HL2SB_LuaSetDOFMode( lua_State *state )
{
	s_bLuaDOFMode = lua_toboolean( state, 1 ) != 0;
	C_BaseEntityIterator it;
	C_BaseEntity *entity;
	while ( ( entity = it.Next() ) != NULL )
	{
		if ( entity->GetRenderHandle() != INVALID_CLIENT_RENDER_HANDLE )
			ClientLeafSystem()->SetRenderGroup( entity->GetRenderHandle(), entity->GetRenderGroup() );
	}
	return 0;
}

void HL2SB_SetClientParentPhysicsNumber( C_BaseEntity *entity, int number )
{
	if ( !entity || entity->IsMarkedForDeletion() ) return;
	const unsigned int handle = entity->GetRefEHandle().ToInt();
	if ( number < 0 ) s_ParentPhysicsNumbers.erase( handle );
	else s_ParentPhysicsNumbers[handle] = number;
	entity->InvalidatePhysicsRecursive( POSITION_CHANGED | ANGLES_CHANGED );
}

void HL2SB_ClearClientParentPhysicsNumber( C_BaseEntity *entity )
{
	if ( entity ) s_ParentPhysicsNumbers.erase( entity->GetRefEHandle().ToInt() );
}

bool HL2SB_GetClientParentPhysicsTransform( C_BaseEntity *entity, matrix3x4_t &transform )
{
	if ( !entity ) return false;
	std::map<unsigned int, int>::const_iterator entry = s_ParentPhysicsNumbers.find( entity->GetRefEHandle().ToInt() );
	if ( entry == s_ParentPhysicsNumbers.end() ) return false;
	C_BaseEntity *parent = entity->GetMoveParent();
	if ( !parent ) return false;
	IPhysicsObject *objects[VPHYSICS_MAX_OBJECT_LIST_COUNT];
	const int count = parent->VPhysicsGetObjectList( objects, ARRAYSIZE( objects ) );
	IPhysicsObject *physics = entry->second < count ? objects[entry->second] : NULL;
	if ( !physics ) return false;
	Vector position;
	QAngle angles;
	physics->GetPosition( &position, &angles );
	AngleMatrix( angles, position, transform );
	return true;
}

class CLuaNativeEffect : public C_BaseAnimating
{
public:
	DECLARE_CLASS( CLuaNativeEffect, C_BaseAnimating );

	CLuaNativeEffect() : m_nRenderRef( LUA_NOREF ), m_nThinkRef( LUA_NOREF ), m_nPhysicsCollideRef( LUA_NOREF ),
		m_nStartTouchRef( LUA_NOREF ), m_nTouchRef( LUA_NOREF ), m_nEndTouchRef( LUA_NOREF ),
		m_nInitialModelIndex( -1 ), m_nRenderingFlags( 0 ), m_bReady( false ), m_bRendering( false ) { ++s_nLuaEffects; }
	virtual ~CLuaNativeEffect()
	{
		if ( L && m_nRenderRef >= 0 ) lua_unref( L, m_nRenderRef );
		if ( L && m_nThinkRef >= 0 ) lua_unref( L, m_nThinkRef );
		if ( L && m_nPhysicsCollideRef >= 0 ) lua_unref( L, m_nPhysicsCollideRef );
		if ( L && m_nStartTouchRef >= 0 ) lua_unref( L, m_nStartTouchRef );
		if ( L && m_nTouchRef >= 0 ) lua_unref( L, m_nTouchRef );
		if ( L && m_nEndTouchRef >= 0 ) lua_unref( L, m_nEndTouchRef );
		--s_nLuaEffects;
	}

	virtual bool ShouldDraw()
	{
		return m_bReady && !IsMarkedForDeletion() &&
			!IsEffectActive( EF_NODRAW ) && GetRenderMode() != kRenderNone;
	}

	virtual bool IsTransparent() { return true; }
	virtual RenderGroup_t GetRenderGroup() { return RENDER_GROUP_TRANSLUCENT_ENTITY; }
	virtual void GetRenderBounds( Vector &mins, Vector &maxs )
	{
		if ( HasScriptedRenderBounds() || GetModelIndex() != m_nInitialModelIndex )
		{
			BaseClass::GetRenderBounds( mins, maxs );
			return;
		}
		mins = CollisionProp()->OBBMins();
		maxs = CollisionProp()->OBBMaxs();
		if ( mins == maxs )
		{
			mins.Init( -32, -32, -32 );
			maxs.Init( 32, 32, 32 );
		}
	}

	void SetInitialModelIndex() { m_nInitialModelIndex = GetModelIndex(); }

	virtual int DrawModel( int flags )
	{
		// Render() may call DrawModel() without flags. Keep the outer render pass.
		if ( m_bRendering ) return BaseClass::DrawModel( m_nRenderingFlags );
		if ( !m_bReady || IsMarkedForDeletion() || !L ) return 0;
		const int top = lua_gettop( L );
		if ( !PushStoredCallback( m_nRenderRef ) )
		{
			lua_settop( L, top );
			return BaseClass::DrawModel( flags );
		}
		lua_pushentity( L, this );
		m_nRenderingFlags = flags;
		m_bRendering = true;
		const int result = luasrc_pcall( L, 1, 0, 0 );
		m_bRendering = false;
		lua_settop( L, top );
		return result == 0 ? 1 : 0;
	}

	virtual void ClientThink()
	{
		if ( IsMarkedForDeletion() ) return;
		if ( !L ) { QueueRemoval(); return; }
		if ( s_ParentPhysicsNumbers.find( GetRefEHandle().ToInt() ) != s_ParentPhysicsNumbers.end() )
			InvalidatePhysicsRecursive( POSITION_CHANGED | ANGLES_CHANGED );
		const int top = lua_gettop( L );
		if ( !PushStoredCallback( m_nThinkRef ) )
		{
			lua_settop( L, top );
			QueueRemoval();
			return;
		}
		lua_pushentity( L, this );
		const bool ok = luasrc_pcall( L, 1, 1, 0 ) == 0;
		const bool alive = ok && lua_toboolean( L, -1 ) != 0;
		lua_settop( L, top );
		if ( !alive ) QueueRemoval();
		else if ( !IsMarkedForDeletion() && !m_bReady )
		{
			m_bReady = true;
			UpdateVisibility();
		}
	}

	bool PushCallback( const char *name )
	{
		if ( !L || !lua_isrefvalid( L, m_nTableReference ) ) return false;
		lua_getref( L, m_nTableReference );
		if ( !lua_istable( L, -1 ) ) { lua_pop( L, 1 ); return false; }
		lua_pushstring( L, name );
		lua_rawget( L, -2 );
		lua_remove( L, -2 );
		if ( lua_isfunction( L, -1 ) ) return true;
		lua_pop( L, 1 );
		return false;
	}

	bool PushStoredCallback( int reference )
	{
		if ( !L || reference < 0 ) return false;
		lua_getref( L, reference );
		if ( lua_isfunction( L, -1 ) ) return true;
		lua_pop( L, 1 );
		return false;
	}

	void CacheCallbacks()
	{
		if ( PushCallback( "Render" ) ) m_nRenderRef = luaL_ref( L, LUA_REGISTRYINDEX );
		if ( PushCallback( "Think" ) ) m_nThinkRef = luaL_ref( L, LUA_REGISTRYINDEX );
		if ( PushCallback( "PhysicsCollide" ) ) m_nPhysicsCollideRef = luaL_ref( L, LUA_REGISTRYINDEX );
		if ( PushCallback( "StartTouch" ) ) m_nStartTouchRef = luaL_ref( L, LUA_REGISTRYINDEX );
		if ( PushCallback( "Touch" ) ) m_nTouchRef = luaL_ref( L, LUA_REGISTRYINDEX );
		if ( PushCallback( "EndTouch" ) ) m_nEndTouchRef = luaL_ref( L, LUA_REGISTRYINDEX );
	}

	void StartTouch( C_BaseEntity *pOther ) override { CallTouchHook( m_nStartTouchRef, pOther ); }
	void Touch( C_BaseEntity *pOther ) override { CallTouchHook( m_nTouchRef, pOther ); }
	void EndTouch( C_BaseEntity *pOther ) override { CallTouchHook( m_nEndTouchRef, pOther ); }

	bool HasPhysicsCollide() { return L && m_nPhysicsCollideRef >= 0 && !IsMarkedForDeletion(); }
	bool PushPhysicsCollide() { return PushStoredCallback( m_nPhysicsCollideRef ); }

	void QueueRemoval()
	{
		if ( !IsMarkedForDeletion() )
			ClientThinkList()->AddToDeleteList( GetClientHandle() );
	}

private:
	void CallTouchHook( int nReference, C_BaseEntity *pOther )
	{
		if ( IsMarkedForDeletion() || !PushStoredCallback( nReference ) )
			return;
		const int nTop = lua_gettop( L ) - 1;
		lua_pushentity( L, this );
		lua_pushentity( L, pOther );
		luasrc_pcall( L, 2, 0, 0 );
		lua_settop( L, nTop );
	}

	int m_nRenderRef;
	int m_nThinkRef;
	int m_nPhysicsCollideRef;
	int m_nStartTouchRef;
	int m_nTouchRef;
	int m_nEndTouchRef;
	int m_nInitialModelIndex;
	int m_nRenderingFlags;
	bool m_bReady;
	bool m_bRendering;
};

extern bool OPGM_HasClientPhysicsCollisionCallbacks( C_BaseEntity *entity );
extern void OPGM_RunClientPhysicsCollisionCallbacks( C_BaseEntity *entity, int dataIndex );

bool OPGM_HasClientPhysicsCollide( C_BaseEntity *entity )
{
	if ( !entity || entity->IsMarkedForDeletion() )
		return false;
	CLuaNativeEffect *effect = s_nLuaEffects ? dynamic_cast<CLuaNativeEffect *>( entity ) : NULL;
	return effect ? effect->HasPhysicsCollide() : OPGM_HasClientPhysicsCollisionCallbacks( entity );
}

void OPGM_DispatchClientPhysicsCollide( const vcollisionevent_t &event,
	const Vector (&preVelocity)[2], const Vector (&preAngularVelocity)[2] )
{
	if ( !L || !ThreadInMainThread() || !lua_checkstack( L, 10 ) )
		return;

	const void *firstEntity = event.pObjects[0]->GetGameData();
	const void *secondEntity = event.pObjects[1]->GetGameData();
	if ( !firstEntity || !secondEntity )
		return;
	const bool selfCollision = firstEntity == secondEntity;
	const unsigned int commonFlags = event.pObjects[0]->GetCallbackFlags() & event.pObjects[1]->GetCallbackFlags();
	if ( !selfCollision && ( commonFlags & CALLBACK_SHADOW_COLLISION ) )
		return;

	Vector hitPos = vec3_origin;
	Vector hitNormal = vec3_origin;
	Vector hitSpeed = vec3_origin;
	if ( event.pInternalData )
	{
		event.pInternalData->GetContactPoint( hitPos );
		event.pInternalData->GetSurfaceNormal( hitNormal );
		event.pInternalData->GetContactSpeed( hitSpeed );
	}

	Vector postVelocity[2];
	event.pObjects[0]->GetVelocity( &postVelocity[0], NULL );
	event.pObjects[1]->GetVelocity( &postVelocity[1], NULL );
	const int sides = selfCollision ? 1 : 2;
	for ( int i = 0; i < sides; ++i )
	{
		IPhysicsObject *ours = event.pObjects[i];
		// An earlier callback on this contact can destroy either body.
		if ( ours->GetCallbackFlags() & CALLBACK_MARKED_FOR_DELETE )
			continue;
		C_BaseEntity *entity = static_cast<C_BaseEntity *>( ours->GetGameData() );
		if ( !OPGM_HasClientPhysicsCollide( entity ) )
			continue;

		const int top = lua_gettop( L );
		CLuaNativeEffect *effect = s_nLuaEffects ? dynamic_cast<CLuaNativeEffect *>( entity ) : NULL;
		if ( effect )
		{
			if ( !effect->PushPhysicsCollide() )
				continue;
			lua_pushentity( L, effect );
		}
		const int otherIndex = 1 - i;
		IPhysicsObject *other = event.pObjects[otherIndex];
		if ( other->GetCallbackFlags() & CALLBACK_MARKED_FOR_DELETE ) other = NULL;
		C_BaseEntity *hitEntity = other ? static_cast<C_BaseEntity *>( other->GetGameData() ) : NULL;

		lua_createtable( L, 0, 16 );
		lua_pushentity( L, hitEntity ); lua_setfield( L, -2, "HitEntity" );
		lua_pushvector( L, hitPos ); lua_setfield( L, -2, "HitPos" );
		lua_pushvector( L, hitNormal ); lua_setfield( L, -2, "HitNormal" );
		lua_pushnumber( L, event.collisionSpeed ); lua_setfield( L, -2, "Speed" );
		lua_pushnumber( L, event.deltaCollisionTime ); lua_setfield( L, -2, "DeltaTime" );
		lua_pushvector( L, hitSpeed ); lua_setfield( L, -2, "HitSpeed" );
		lua_pushvector( L, preVelocity[i] ); lua_setfield( L, -2, "OurOldVelocity" );
		lua_pushvector( L, preVelocity[otherIndex] ); lua_setfield( L, -2, "TheirOldVelocity" );
		lua_pushvector( L, postVelocity[i] ); lua_setfield( L, -2, "OurNewVelocity" );
		lua_pushvector( L, postVelocity[otherIndex] ); lua_setfield( L, -2, "TheirNewVelocity" );
		lua_pushvector( L, preAngularVelocity[i] ); lua_setfield( L, -2, "OurOldAngularVelocity" );
		lua_pushvector( L, preAngularVelocity[otherIndex] ); lua_setfield( L, -2, "TheirOldAngularVelocity" );
		lua_pushinteger( L, event.surfaceProps[i] ); lua_setfield( L, -2, "OurSurfaceProps" );
		lua_pushinteger( L, event.surfaceProps[otherIndex] ); lua_setfield( L, -2, "TheirSurfaceProps" );
		lua_pushphysicsobject( L, ours ); lua_setfield( L, -2, "PhysObject" );
		lua_pushphysicsobject( L, other ); lua_setfield( L, -2, "HitObject" );
		// Both paths pass self and CollisionData.
		if ( effect )
			luasrc_pcall( L, 2, 0, 0 );
		else
			OPGM_RunClientPhysicsCollisionCallbacks( entity, top + 1 );
		lua_settop( L, top );
	}
}

bool HL2SB_RequestLuaEffectRemoval( C_BaseEntity *entity )
{
	CLuaNativeEffect *effect = dynamic_cast<CLuaNativeEffect *>( entity );
	if ( !effect ) return false;
	if ( IsCurrentViewAccessAllowed() )
		luasrc_LuaWarnMsgF( "Entity:Remove cannot be called while rendering\n" );
	else
		effect->QueueRemoval();
	return true;
}

// The original effects module keeps its registered definitions in an upvalue.
// Unknown or replaced implementations fall back to calling effects.Create.
static int HL2SB_LuaEffectRegistered( lua_State *state, const char *name )
{
	const int top = lua_gettop( state );
	lua_getglobal( state, "effects" );
	if ( !lua_istable( state, -1 ) ) { lua_settop( state, top ); return 0; }
	lua_getfield( state, -1, "Create" );
	if ( !lua_isfunction( state, -1 ) ) { lua_settop( state, top ); return 0; }
	for ( int i = 1; ; ++i )
	{
		const char *upvalue = lua_getupvalue( state, -1, i );
		if ( !upvalue ) break;
		if ( !Q_strcmp( upvalue, "EffectList" ) && lua_istable( state, -1 ) )
		{
			lua_pushstring( state, name );
			lua_rawget( state, -2 );
			const bool found = !lua_isnil( state, -1 );
			lua_settop( state, top );
			return found ? 1 : 0;
		}
		lua_pop( state, 1 );
	}
	lua_settop( state, top );
	return -1;
}

bool HL2SB_HasLuaEffect( const char *name )
{
	if ( !L || !name || !name[0] ) return false;
	char lower[128];
	if ( Q_strlen( name ) >= sizeof( lower ) ) return false;
	Q_strncpy( lower, name, sizeof( lower ) );
	Q_strlower( lower );
	const int registered = HL2SB_LuaEffectRegistered( L, lower );
	if ( registered >= 0 ) return registered != 0;
	const int top = lua_gettop( L );
	lua_getglobal( L, "effects" );
	lua_getfield( L, -1, "Create" );
	lua_pushstring( L, lower );
	const bool found = luasrc_pcall( L, 1, 1, 0 ) == 0 && !lua_isnil( L, -1 );
	lua_settop( L, top );
	return found;
}

bool HL2SB_CreateLuaEffect( const char *name, const CEffectData &data )
{
	if ( !L || !name || !name[0] || Q_strlen( name ) >= 128 ) return false;
	char lower[128];
	Q_strncpy( lower, name, sizeof( lower ) );
	Q_strlower( lower );
	if ( HL2SB_LuaEffectRegistered( L, lower ) == 0 ) return false;
	if ( s_nLuaEffectDepth >= 20 || s_nLuaEffects >= 2048 )
	{
		luasrc_LuaWarnMsgF( "Cannot create Lua effect '%s': effect limit reached\n", lower );
		return true;
	}

	++s_nLuaEffectDepth;
	const int top = lua_gettop( L );
	CLuaNativeEffect *effect = new CLuaNativeEffect();
	if ( modelinfo->GetModelIndex( "models/error.mdl" ) == -1 )
	{
		engine->LoadModel( "models/error.mdl", true );
		modelinfo->RegisterDynamicModel( "models/error.mdl", true );
	}
	if ( !effect->InitializeAsClientEntity( "models/error.mdl", RENDER_GROUP_TRANSLUCENT_ENTITY ) )
	{
		delete effect;
		--s_nLuaEffectDepth;
		return true;
	}
	effect->SetClassname( lower );
	effect->SetInitialModelIndex();
	effect->SetAbsOrigin( data.m_vOrigin );
	effect->SetNextClientThink( CLIENT_THINK_ALWAYS );

	lua_getglobal( L, "effects" );
	lua_getfield( L, -1, "Create" );
	lua_remove( L, -2 );
	lua_pushstring( L, lower );
	lua_pushentity( L, effect );
	const bool created = luasrc_pcall( L, 2, 1, 0 ) == 0 && !lua_isnil( L, -1 );
	lua_settop( L, top );
	if ( !created )
	{
		effect->QueueRemoval();
		--s_nLuaEffectDepth;
		return false;
	}

	// Effects publish their legacy entity reference before Init runs.
	lua_pushentity( L, effect );
	lua_pushvalue( L, -1 );
	lua_setfield( L, -2, "Entity" );
	lua_pop( L, 1 );

	if ( effect->PushCallback( "Init" ) )
	{
		lua_pushentity( L, effect );
		CEffectData copy = data;
		lua_pusheffect( L, copy );
		luasrc_pcall( L, 2, 0, 0 );
	}
	effect->CacheCallbacks();
	if ( effect->GetRenderHandle() != INVALID_CLIENT_RENDER_HANDLE )
		ClientLeafSystem()->RenderableChanged( effect->GetRenderHandle() );
	lua_settop( L, top );
	--s_nLuaEffectDepth;
	return true;
}
