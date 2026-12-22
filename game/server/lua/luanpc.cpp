#include "cbase.h"
#include "ai_baseactor.h"
#include "ai_movetypes.h"
#include "luanpc.h"
#include "luamanager.h"
#include "basescripted.h"
#include "basescriptedtrigger.h"
#include "luanextbot.h"
#include "weapon_hl2mpbase_scriptedweapon.h"
#include "lbaseentity_shared.h"
#include "mathlib/lvector.h"
#include "ltakedamageinfo.h"
#include "npcevent.h"
#include "physics_bone_follower.h"
#include "tier0/memdbgon.h"

static bool CallNPCWithResult( int arguments )
{
	if ( luasrc_pcall( L, arguments, 1, 0 ) == 0 )
		return true;

	// The protected call leaves a nil result on errors, even for recurring AI hooks.
	lua_pop( L, 1 );
	return false;
}

// Keep the actor's movement, senses and engine task implementation. Lua
// controls scheduling at the point where the actor would maintain a schedule.
class CLuaNPC : public CAI_BaseActor
{
public:
	DECLARE_CLASS( CLuaNPC, CAI_BaseActor );
	DECLARE_SERVERCLASS();
	DECLARE_DATADESC();

	void PostConstructor( const char *pszClassName ) override
	{
		// OnEntityCreated runs inside the base constructor's edict attach.
		// Expose class fields there, but defer userdata until the handle exists.
		// Recursive creation inside scripted_ents.Get must not consume
		// the edict reserved for this NPC during a restore.
		extern edict_t *g_pForceAttachEdict;
		edict_t *pReservedEdict = g_pForceAttachEdict;
		g_pForceAttachEdict = NULL;
		const bool prepared = OPGM_PrepareScriptTable( this, pszClassName );
		g_pForceAttachEdict = pReservedEdict;
		BaseClass::PostConstructor( pszClassName );
		Q_strncpy( m_iScriptedClassname.GetForModify(), GetClassname(), 255 );
		m_bBound = prepared && LuaNPCBindTable( this, NULL );
	}

	bool OPGM_HasScriptName() const { return m_iScriptedClassname.Get()[0] != '\0'; }

	bool KeyValue( const char *pszKey, const char *pszValue ) override
	{
		return OPGM_ScriptKeyValue( this, m_iScriptedClassname, pszKey, pszValue ) && BaseClass::KeyValue( pszKey, pszValue );
	}

	bool PushField( const char *pszField )
	{
		if ( !m_bBound || !L || !g_bLuaInitialized || m_nTableReference < 0 ||
			!ThreadInMainThread() || !lua_checkstack( L, 32 ) )
			return false;
		lua_getref( L, m_nTableReference );
		luasrc_PushScriptField( L, -1, pszField );
		lua_remove( L, -2 );
		return true;
	}

	bool Begin( const char *pszMethod )
	{
		if ( !PushField( pszMethod ) )
			return false;
		if ( !lua_isfunction( L, -1 ) )
		{
			lua_pop( L, 1 );
			return false;
		}
		lua_pushentity( L, this );
		return true;
	}

	void Call( const char *pszMethod )
	{
		if ( Begin( pszMethod ) )
			luasrc_pcall( L, 1, 0, 0 );
	}

	float MaxYawSpeed() override
	{
		if ( !PushField( "m_fMaxYawSpeed" ) )
			return BaseClass::MaxYawSpeed();
		const float value = lua_isnumber( L, -1 ) ? (float)lua_tonumber( L, -1 ) : 0.0f;
		lua_pop( L, 1 );
		return IsFinite( value ) ? value : 0.0f;
	}

	int SelectSchedule() override
	{
		// Release Lua's engine-schedule flag before selecting its replacement.
		Call( "EngineScheduleFinish" );
		return BaseClass::SelectSchedule();
	}

	Class_T Classify() override
	{
		if ( !PushField( "m_iClass" ) )
			return CLASS_NONE;
		const int type = lua_isnumber( L, -1 ) ? lua_tointeger( L, -1 ) : CLASS_NONE;
		lua_pop( L, 1 );
		// Native relationships index a fixed-size table with this value.
		return type >= CLASS_NONE && type < NUM_AI_CLASSES ? (Class_T)type : CLASS_NONE;
	}

	Disposition_t IRelationType( CBaseEntity *pTarget ) override
	{
		if ( pTarget && Begin( "GetRelationship" ) )
		{
			lua_pushentity( L, pTarget );
			if ( CallNPCWithResult( 2 ) )
			{
				const bool bNumber = lua_type( L, -1 ) == LUA_TNUMBER;
				const int disposition = bNumber ? lua_tointeger( L, -1 ) : D_NU;
				lua_pop( L, 1 );
				if ( bNumber )
					return (Disposition_t)disposition;
			}
		}

		// A scripted disposition takes precedence over same-model neutrality.
		if ( pTarget && pTarget->GetModelIndex() == GetModelIndex() )
			return D_NU;
		return BaseClass::IRelationType( pTarget );
	}

	bool OverrideMove( float flInterval ) override
	{
		if ( Begin( "OverrideMove" ) )
		{
			lua_pushnumber( L, flInterval );
			if ( CallNPCWithResult( 2 ) )
			{
				const bool bBoolean = lua_isboolean( L, -1 );
				const bool bOverride = lua_toboolean( L, -1 ) != 0;
				lua_pop( L, 1 );
				if ( bBoolean )
					return bOverride;
			}
		}
		return BaseClass::OverrideMove( flInterval );
	}

	bool OverrideMoveFacing( const AILocalMoveGoal_t &move, float flInterval ) override
	{
		if ( Begin( "OverrideMoveFacing" ) )
		{
			lua_pushnumber( L, flInterval );
			lua_createtable( L, 0, 10 );
			lua_pushboolean( L, move.bHasTraced );
			lua_setfield( L, -2, "hasTraced" );
			lua_pushnumber( L, move.curExpectedDist );
			lua_setfield( L, -2, "expectedDist" );
			lua_pushinteger( L, move.flags );
			lua_setfield( L, -2, "flags" );
			lua_pushnumber( L, move.maxDist );
			lua_setfield( L, -2, "maxDist" );
			lua_pushinteger( L, move.navType );
			lua_setfield( L, -2, "navType" );
			lua_pushnumber( L, move.speed );
			lua_setfield( L, -2, "speed" );
			lua_pushentity( L, move.pMoveTarget );
			lua_setfield( L, -2, "moveTarget" );
			lua_pushvector( L, move.dir );
			lua_setfield( L, -2, "dir" );
			lua_pushvector( L, move.facing );
			lua_setfield( L, -2, "facing" );
			lua_pushvector( L, move.target );
			lua_setfield( L, -2, "target" );
			if ( CallNPCWithResult( 3 ) )
			{
				const bool bBoolean = lua_isboolean( L, -1 );
				const bool bOverride = lua_toboolean( L, -1 ) != 0;
				lua_pop( L, 1 );
				if ( bBoolean )
					return bOverride;
			}
		}
		return BaseClass::OverrideMoveFacing( move, flInterval );
	}

	int GetSoundInterests() override
	{
		if ( gpGlobals->curtime >= m_flNextSoundPoll )
		{
			m_flNextSoundPoll = gpGlobals->curtime + 1.0f;
			m_iSoundMask = BaseClass::GetSoundInterests();
			if ( Begin( "GetSoundInterests" ) && CallNPCWithResult( 1 ) )
			{
				if ( lua_isnumber( L, -1 ) )
					m_iSoundMask = lua_tointeger( L, -1 );
				lua_pop( L, 1 );
			}
		}
		return m_iSoundMask;
	}

	void Touch( CBaseEntity *pOther ) override
	{
		BaseClass::Touch( pOther );
		if ( !IsMarkedForDeletion() && Begin( "Touch" ) )
		{
			lua_pushentity( L, pOther );
			luasrc_pcall( L, 2, 0, 0 );
		}
	}

	int UpdateTransmitState() override
	{
		if ( !m_bBound )
			return SetTransmitState( FL_EDICT_PVSCHECK );
		return OPGM_UpdateScriptedTransmitState( this, FL_EDICT_PVSCHECK );
	}

	void Spawn() override
	{
		// Lua Remove queues the entity for a later frame. Native setup still
		// completes until the handle expires or the engine marks it for deletion.
		const EHANDLE self( this );
		const auto removed = [this, &self]() {
			return self.Get() != this || IsMarkedForDeletion();
		};

		BaseClass::Precache();
		if ( removed() )
			return;
		SetBloodColor( DONT_BLEED );
		if ( !m_bBound )
		{
			const bool bound = LuaNPCBindTable( this, GetClassname() );
			if ( removed() )
				return;
			if ( !bound )
			{
				UTIL_Remove( this );
				return;
			}
			m_bBound = true;
		}

		Call( "CreateSchedulesInternal" );
		if ( removed() )
			return;
		// A missing or failed Initialize does not cancel native AI setup.
		const bool allowPrecache = IsPrecacheAllowed();
		SetAllowPrecache( true );
		Call( "Initialize" );
		SetAllowPrecache( allowPrecache );
		if ( removed() )
			return;

		BaseClass::Spawn();
		// Scripted NPCs start with a 120-degree cone before sensing begins.
		m_flFieldOfView = 0.5f;
		NPCInit();
		if ( removed() )
			return;

		// Scripted AI owns its spawn position. The native NPCInitThink would
		// run StartNPC and drop even stationary entities to the floor.
		SetThink( &CLuaNPC::ScriptThink );
		SetNextThink( gpGlobals->curtime + 0.1f );

		// Unlike anim and NextBot, AI gives Initialize the first chance
		// to assign a model, then supplies a fallback after NPCInit.
		OPGM_EnsureScriptedModel( this );
	}

	void Precache() override
	{
		BaseClass::Precache();
		Call( "Precache" );
	}

	void ScriptThink()
	{
		if ( IsMarkedForDeletion() )
			return;

		NPCThink();
		if ( IsMarkedForDeletion() )
			return;

		// A true result preserves the time set by Entity:NextThink.
		bool scheduled = false;
		if ( Begin( "Think" ) && CallNPCWithResult( 1 ) )
		{
			scheduled = lua_toboolean( L, -1 ) != 0;
			lua_pop( L, 1 );
		}
		if ( !scheduled && !IsMarkedForDeletion() )
			SetNextThink( gpGlobals->curtime + 0.1f );
	}

	void OnRestore() override
	{
		BaseClass::OnRestore();
		if ( !m_bBound )
			m_bBound = LuaNPCBindTable( this, GetClassname() );
		Call( "OnRestore" );
	}

	void UpdateOnRemove() override
	{
		Call( "OnRemove" );
		m_bBound = false;
		m_BoneFollowerManager.DestroyBoneFollowers();
		BaseClass::UpdateOnRemove();
	}

	int OnTakeDamage( const CTakeDamageInfo &info ) override
	{
		if ( !Begin( "OnTakeDamage" ) )
			return BaseClass::OnTakeDamage( info );
		CTakeDamageInfo damage = info;
		lua_pushdamageinfo( L, damage );
		if ( !CallNPCWithResult( 2 ) )
			return 0;
		const int result = lua_tointeger( L, -1 );
		lua_pop( L, 1 );
		return result;
	}

	void HandleAnimEvent( animevent_t *pEvent ) override
	{
		if ( !pEvent )
			return;
		const EHANDLE hSelf( this );
		if ( Begin( "HandleAnimEvent" ) )
		{
			lua_pushinteger( L, pEvent->event );
			lua_pushnumber( L, pEvent->eventtime );
			lua_pushnumber( L, pEvent->cycle );
			lua_pushinteger( L, pEvent->type );
			lua_pushstring( L, pEvent->options ? pEvent->options : "" );
			if ( CallNPCWithResult( 6 ) )
			{
				const bool handled = lua_isboolean( L, -1 ) && lua_toboolean( L, -1 );
				lua_pop( L, 1 );
				if ( handled )
					return;
			}
		}
		if ( hSelf.Get() && !hSelf.Get()->IsMarkedForDeletion() )
			BaseClass::HandleAnimEvent( pEvent );
	}

	void TaskFail( AI_TaskFailureCode_t code ) override
	{
		BaseClass::TaskFail( code );
		if ( Begin( "OnTaskFailed" ) )
		{
			// Legacy custom failure strings are stored in an int. Never
			// reconstruct a pointer from a truncated value on 64-bit hosts.
			const bool known = code >= 0 && code < NUM_FAIL_CODES;
			lua_pushinteger( L, known ? code : -1 );
			lua_pushstring( L, known ? TaskFailureToString( code ) : "" );
			luasrc_pcall( L, 3, 0, 0 );
		}
	}

	void OnMovementFailed() override
	{
		BaseClass::OnMovementFailed();
		Call( "OnMovementFailed" );
	}

	void OnMovementComplete() override
	{
		BaseClass::OnMovementComplete();
		Call( "OnMovementComplete" );
	}

	void OnChangeActivity( Activity activity ) override
	{
		BaseClass::OnChangeActivity( activity );
		if ( Begin( "OnChangeActivity" ) )
		{
			lua_pushinteger( L, activity );
			luasrc_pcall( L, 2, 0, 0 );
		}
	}

	void OnStateChange( NPC_STATE oldState, NPC_STATE newState ) override
	{
		BaseClass::OnStateChange( oldState, newState );
		if ( Begin( "OnStateChange" ) )
		{
			lua_pushinteger( L, oldState );
			lua_pushinteger( L, newState );
			luasrc_pcall( L, 3, 0, 0 );
		}
	}

	void OnChangeActiveWeapon( CBaseCombatWeapon *pOld, CBaseCombatWeapon *pNew ) override
	{
		BaseClass::OnChangeActiveWeapon( pOld, pNew );
		if ( Begin( "OnActiveWeaponChanged" ) )
		{
			lua_pushentity( L, pOld );
			lua_pushentity( L, pNew );
			luasrc_pcall( L, 3, 0, 0 );
		}
	}

	void SetUseCaps( int caps ) { m_iUseCaps = caps; }

	int ObjectCaps() override
	{
		return BaseClass::ObjectCaps() | m_iUseCaps;
	}

	bool AcceptInput( const char *pszName, CBaseEntity *pActivator, CBaseEntity *pCaller,
		variant_t value, int outputID ) override
	{
		if ( Begin( "AcceptInput" ) )
		{
			lua_pushstring( L, pszName );
			lua_pushentity( L, pActivator );
			lua_pushentity( L, pCaller );
			switch ( value.FieldType() )
			{
			case FIELD_INTEGER: lua_pushinteger( L, value.Int() ); break;
			case FIELD_FLOAT: lua_pushnumber( L, value.Float() ); break;
			case FIELD_BOOLEAN: lua_pushboolean( L, value.Bool() ); break;
			case FIELD_STRING: lua_pushstring( L, value.String() ); break;
			default: lua_pushnil( L ); break;
			}
			if ( CallNPCWithResult( 5 ) )
			{
				const bool handled = lua_toboolean( L, -1 ) != 0;
				lua_pop( L, 1 );
				if ( handled )
					return true;
			}
		}
		return BaseClass::AcceptInput( pszName, pActivator, pCaller, value, outputID );
	}

	void Use( CBaseEntity *pActivator, CBaseEntity *pCaller, USE_TYPE type, float value ) override
	{
		if ( !Begin( "Use" ) )
			return BaseClass::Use( pActivator, pCaller, type, value );
		lua_pushentity( L, pActivator );
		lua_pushentity( L, pCaller );
		lua_pushinteger( L, type );
		lua_pushnumber( L, value );
		luasrc_pcall( L, 5, 0, 0 );
	}

private:
	CBoneFollowerManager m_BoneFollowerManager;
	bool m_bBound = false;
	int m_iUseCaps = FCAP_CONTINUOUS_USE;
	int m_iSoundMask = 0;
	float m_flNextSoundPoll = 0.0f;
	CNetworkString( m_iScriptedClassname, 255 );
};

bool OPGM_ActorHasScriptName( CBaseEntity *pEntity )
{
	if ( CLuaNPC *pNPC = dynamic_cast<CLuaNPC *>( pEntity ) )
		return pNPC->OPGM_HasScriptName();
	if ( CLuaNextBot *pBot = dynamic_cast<CLuaNextBot *>( pEntity ) )
		return pBot->m_iScriptedClassname.Get()[0] != '\0';
	return dynamic_cast<CBaseScriptedTrigger *>( pEntity ) != NULL;
}

IMPLEMENT_SERVERCLASS_ST( CLuaNPC, DT_LuaNPC )
	SendPropString( SENDINFO( m_iScriptedClassname ) ),
END_SEND_TABLE()

BEGIN_DATADESC( CLuaNPC )
	DEFINE_THINKFUNC( ScriptThink ),
	DEFINE_FIELD( m_iUseCaps, FIELD_INTEGER ),
	DEFINE_EMBEDDED( m_BoneFollowerManager ),
END_DATADESC()

void LuaNPCSetUseCaps( CBaseEntity *pEntity, int caps )
{
	CLuaNPC *pNPC = dynamic_cast< CLuaNPC * >( pEntity );
	if ( pNPC )
		pNPC->SetUseCaps( caps );
}

void LuaNPCStartEngineSchedule( CAI_BaseNPC *pNPC, int scheduleID )
{
	CLuaNPC *pScript = dynamic_cast< CLuaNPC * >( pNPC );
	if ( pScript && pScript->Begin( "StartEngineSchedule" ) )
	{
		lua_pushinteger( L, scheduleID );
		luasrc_pcall( L, 2, 0, 0 );
	}
}

bool LuaNPCShouldMaintainSchedule( CAI_BaseNPC *pNPC )
{
	CLuaNPC *pScript = dynamic_cast< CLuaNPC * >( pNPC );
	if ( !pScript || !pScript->Begin( "RunAI" ) )
		return true;
	if ( !CallNPCWithResult( 1 ) )
		return false;
	const bool maintain = lua_toboolean( L, -1 ) != 0;
	lua_pop( L, 1 );
	return maintain && !pScript->IsMarkedForDeletion();
}

void LuaNPCTaskComplete( CAI_BaseNPC *pNPC )
{
	CLuaNPC *pScript = dynamic_cast< CLuaNPC * >( pNPC );
	if ( pScript )
		pScript->Call( "OnTaskComplete" );
}

void LuaNPCCondition( CAI_BaseNPC *pNPC, int condition )
{
	CLuaNPC *pScript = dynamic_cast< CLuaNPC * >( pNPC );
	if ( pScript && pScript->Begin( "OnCondition" ) )
	{
		lua_pushinteger( L, condition );
		luasrc_pcall( L, 2, 0, 0 );
	}
}

int LuaNPCTranslateActivity( CAI_BaseNPC *pNPC, int activity )
{
	CLuaNPC *pScript = dynamic_cast< CLuaNPC * >( pNPC );
	if ( !pScript || !pScript->Begin( "TranslateActivity" ) )
		return activity;
	lua_pushinteger( L, activity );
	if ( CallNPCWithResult( 2 ) )
	{
		if ( lua_isnumber( L, -1 ) )
			activity = lua_tointeger( L, -1 );
		lua_pop( L, 1 );
	}
	return activity;
}

static CUtlDict< CEntityFactory< CLuaNPC > *, unsigned short > s_NPCFactories;

// Our Lua factories share the native dictionary. GMod resolves scripts in
// Create, after FindFactory, so native-only lookups must exclude these.
bool IsLuaEntityFactory( const char *pszClassName )
{
	IEntityFactory *pFactory = EntityFactoryDictionary()->FindFactory( pszClassName );
	return pFactory && ( dynamic_cast< CEntityFactory< CLuaNPC > * >( pFactory ) ||
		dynamic_cast< CEntityFactory< CBaseScripted > * >( pFactory ) ||
		dynamic_cast< CEntityFactory< CBaseScriptedTrigger > * >( pFactory ) ||
		dynamic_cast< CEntityFactory< CLuaNextBot > * >( pFactory ) ||
		dynamic_cast< CEntityFactory< CHL2MPScriptedWeapon > * >( pFactory ) );
}

bool RegisterLuaNPC( const char *pszClassName )
{
	if ( !L || !pszClassName || !*pszClassName || Q_strlen( pszClassName ) >= 255 )
		return false;
	const int top = lua_gettop( L );
	lua_getglobal( L, "scripted_ents" );
	bool isNPC = false;
	if ( luasrc_PushScriptField( L, -1, "GetType" ) )
	{
		lua_pushstring( L, pszClassName );
		isNPC = luasrc_pcall( L, 1, 1, 0 ) == 0 && lua_isstring( L, -1 ) &&
			!Q_stricmp( lua_tostring( L, -1 ), "ai" );
	}
	lua_settop( L, top );
	if ( isNPC && !EntityFactoryDictionary()->FindFactory( pszClassName ) )
		s_NPCFactories.Insert( pszClassName, new CEntityFactory< CLuaNPC >( pszClassName ) );
	return isNPC;
}

void ResetLuaNPCFactories()
{
	for ( int i = s_NPCFactories.First(); i != s_NPCFactories.InvalidIndex(); i = s_NPCFactories.Next( i ) )
		delete s_NPCFactories[i];
	s_NPCFactories.RemoveAll();
}
