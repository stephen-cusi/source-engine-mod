//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================//
#include "cbase.h"
#include "c_ai_basenpc.h"
#include "engine/ivdebugoverlay.h"

#if defined( HL2_DLL ) || defined( HL2_EPISODIC )
#include "c_basehlplayer.h"
#endif

#include "death_pose.h"

#ifdef LUA_SDK
#include "basescripted.h"
#include "luamanager.h"
#include "lbaseentity_shared.h"
#include "model_types.h"
#include "clientleafsystem.h"
#endif

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

#define PING_MAX_TIME	2.0

IMPLEMENT_CLIENTCLASS_DT( C_AI_BaseNPC, DT_AI_BaseNPC, CAI_BaseNPC )
	RecvPropInt( RECVINFO( m_lifeState ) ),
	RecvPropBool( RECVINFO( m_bPerformAvoidance ) ),
	RecvPropBool( RECVINFO( m_bIsMoving ) ),
	RecvPropBool( RECVINFO( m_bFadeCorpse ) ),
	RecvPropInt( RECVINFO ( m_iDeathPose) ),
	RecvPropInt( RECVINFO( m_iDeathFrame) ),
	RecvPropInt( RECVINFO( m_iSpeedModRadius ) ),
	RecvPropInt( RECVINFO( m_iSpeedModSpeed ) ),
	RecvPropInt( RECVINFO( m_bSpeedModActive ) ),
	RecvPropBool( RECVINFO( m_bImportanRagdoll ) ),
	RecvPropFloat( RECVINFO( m_flTimePingEffect ) ),
END_RECV_TABLE()

#ifdef LUA_SDK
// Scripted AI uses the ordinary NPC network state plus its Lua class name.
class C_LuaNPC : public C_AI_BaseNPC
{
public:
	DECLARE_CLASS( C_LuaNPC, C_AI_BaseNPC );
	DECLARE_CLIENTCLASS();

	bool OPGM_HasScriptName() const { return m_iScriptedClassname.Get()[0] != '\0'; }

	bool KeyValue( const char *pszKey, const char *pszValue ) override
	{
		return OPGM_ScriptKeyValue( this, m_iScriptedClassname, pszKey, pszValue ) && BaseClass::KeyValue( pszKey, pszValue );
	}

	C_LuaNPC() : m_bInitialized( false ), m_bFullUpdate( false ), m_bDrawing( false ), m_nDrawFlags( 0 ) {}
	virtual void OnDataChanged( DataUpdateType_t updateType );
	virtual void ClientThink();
	virtual int DrawModel( int flags );
	RenderGroup_t GetRenderGroup() override;
	virtual void SetDestroyedOnRecreateEntities();
	virtual void UpdateOnRemove();

private:
	bool CallScript( const char *pszMethod, bool bDraw = false, bool bRemove = false );
	CNetworkString( m_iScriptedClassname, 255 );
	bool m_bInitialized;
	bool m_bFullUpdate;
	bool m_bDrawing;
	int m_nDrawFlags;
	int m_nScriptRenderGroup = -1;
	bool m_bWantsTranslucency = false;
};

bool OPGM_ActorHasScriptName( CBaseEntity *pEntity )
{
	extern bool OPGM_IsClientLuaNextBot( CBaseEntity *pEntity );
	if ( pEntity->IsNextBot() )
		return OPGM_IsClientLuaNextBot( pEntity );
	C_LuaNPC *pNPC = dynamic_cast<C_LuaNPC *>( pEntity );
	return pNPC && pNPC->OPGM_HasScriptName();
}

bool LuaNPCDispatchesRenderOverride( C_BaseAnimating *pEntity )
{
	return dynamic_cast<C_LuaNPC *>( pEntity ) != NULL;
}

IMPLEMENT_CLIENTCLASS_DT( C_LuaNPC, DT_LuaNPC, CLuaNPC )
	RecvPropString( RECVINFO( m_iScriptedClassname ) ),
END_RECV_TABLE()

bool C_LuaNPC::CallScript( const char *pszMethod, bool bDraw, bool bRemove )
{
	if ( !L || !m_bInitialized || m_nTableReference < 0 || !lua_checkstack( L, 32 ) )
		return false;

	const int nTop = lua_gettop( L );
	lua_getref( L, m_nTableReference );
	if ( !lua_istable( L, -1 ) || !luasrc_PushScriptField( L, -1, pszMethod ) )
	{
		lua_settop( L, nTop );
		return false;
	}

	lua_pushentity( L, this );
	if ( bDraw )
		lua_pushinteger( L, m_nDrawFlags );
	else if ( bRemove )
		lua_pushboolean( L, m_bFullUpdate );
	const int nError = luasrc_pcall_named( L, ( bDraw || bRemove ) ? 2 : 1, 0, 0, "Entity", pszMethod );
	lua_settop( L, nTop );
	return nError == 0;
}

void C_LuaNPC::OnDataChanged( DataUpdateType_t updateType )
{
	BaseClass::OnDataChanged( updateType );
	const char *pszName = m_iScriptedClassname.Get();
	if ( updateType != DATA_UPDATE_CREATED || m_bInitialized || !pszName || !pszName[0] )
		return;

	SetClassname( pszName );
	if ( !LuaNPCBindTable( this, pszName ) )
		return;

	m_bInitialized = true;
	SetNextClientThink( CLIENT_THINK_ALWAYS );
	CallScript( "Initialize" );
	if ( L && m_nTableReference >= 0 && lua_checkstack( L, 8 ) )
	{
		lua_getref( L, m_nTableReference );
		luasrc_PushScriptField( L, -1, "WantsTranslucency" );
		m_bWantsTranslucency = lua_toboolean( L, -1 ) != 0;
		lua_pop( L, 1 );
		luasrc_PushScriptField( L, -1, "RenderGroup" );
		if ( lua_isnumber( L, -1 ) )
		{
			const int group = lua_tointeger( L, -1 );
			if ( group >= 0 && group < RENDER_GROUP_COUNT )
				m_nScriptRenderGroup = group;
		}
		lua_pop( L, 2 );
	}
	if ( GetRenderHandle() != INVALID_CLIENT_RENDER_HANDLE )
	{
		ClientLeafSystem()->SetRenderGroup( GetRenderHandle(), GetRenderGroup() );
		ClientLeafSystem()->RenderableChanged( GetRenderHandle() );
	}
}

RenderGroup_t C_LuaNPC::GetRenderGroup()
{
	if ( m_nScriptRenderGroup >= 0 )
		return (RenderGroup_t)m_nScriptRenderGroup;
	const RenderGroup_t group = BaseClass::GetRenderGroup();
	return m_bWantsTranslucency && group == RENDER_GROUP_OPAQUE_ENTITY ? RENDER_GROUP_TWOPASS : group;
}

void C_LuaNPC::ClientThink()
{
	BaseClass::ClientThink();
	CallScript( "Think" );
}

int C_LuaNPC::DrawModel( int flags )
{
	// ENT:Draw can call self:DrawModel(). Preserve the outer shadow pass.
	if ( m_bDrawing || !m_bInitialized )
	{
		const int depthFlags = STUDIO_SHADOWDEPTHTEXTURE | STUDIO_SSAODEPTHTEXTURE;
		if ( m_bDrawing )
			flags |= m_nDrawFlags & depthFlags;
		return BaseClass::DrawModel( flags );
	}

	m_bDrawing = true;
	m_nDrawFlags = flags;
	const RenderGroup_t group = GetRenderGroup();
	const bool bTranslucent = group == RENDER_GROUP_TRANSLUCENT_ENTITY ||
		group == RENDER_GROUP_VIEW_MODEL_TRANSLUCENT ||
		( group == RENDER_GROUP_TWOPASS && ( flags & STUDIO_TRANSPARENCY ) );
	const bool bDrew = CallScript( "RenderOverride", true ) ||
		CallScript( bTranslucent ? "DrawTranslucent" : "Draw", true );
	m_bDrawing = false;
	return bDrew ? 1 : BaseClass::DrawModel( flags );
}

void C_LuaNPC::SetDestroyedOnRecreateEntities()
{
	m_bFullUpdate = true;
	BaseClass::SetDestroyedOnRecreateEntities();
}

void C_LuaNPC::UpdateOnRemove()
{
	CallScript( "OnRemove", false, true );
	m_bInitialized = false;
	BaseClass::UpdateOnRemove();
}
#endif

extern ConVar cl_npc_speedmod_intime;

bool NPC_IsImportantNPC( C_BaseAnimating *pAnimating )
{
	C_AI_BaseNPC *pBaseNPC = dynamic_cast < C_AI_BaseNPC* > ( pAnimating );

	if ( pBaseNPC == NULL )
		return false;

	return pBaseNPC->ImportantRagdoll();
}

C_AI_BaseNPC::C_AI_BaseNPC()
{
}

//-----------------------------------------------------------------------------
// Makes ragdolls ignore npcclip brushes
//-----------------------------------------------------------------------------
unsigned int C_AI_BaseNPC::PhysicsSolidMaskForEntity( void ) const 
{
	// This allows ragdolls to move through npcclip brushes
	if ( !IsRagdoll() )
	{
		return MASK_NPCSOLID; 
	}
	return MASK_SOLID;
}


void C_AI_BaseNPC::ClientThink( void )
{
	BaseClass::ClientThink();

#ifdef HL2_DLL
	C_BaseHLPlayer *pPlayer = dynamic_cast<C_BaseHLPlayer*>( C_BasePlayer::GetLocalPlayer() );

	if ( ShouldModifyPlayerSpeed() == true )
	{
		if ( pPlayer )
		{
			float flDist = (GetAbsOrigin() - pPlayer->GetAbsOrigin()).LengthSqr();

			if ( flDist <= GetSpeedModifyRadius() )
			{
				if ( pPlayer->m_hClosestNPC )
				{
					if ( pPlayer->m_hClosestNPC != this )
					{
						float flDistOther = (pPlayer->m_hClosestNPC->GetAbsOrigin() - pPlayer->GetAbsOrigin()).Length();

						//If I'm closer than the other NPC then replace it with myself.
						if ( flDist < flDistOther )
						{
							pPlayer->m_hClosestNPC = this;
							pPlayer->m_flSpeedModTime = gpGlobals->curtime + cl_npc_speedmod_intime.GetFloat();
						}
					}
				}
				else
				{
					pPlayer->m_hClosestNPC = this;
					pPlayer->m_flSpeedModTime = gpGlobals->curtime + cl_npc_speedmod_intime.GetFloat();
				}
			}
		}
	}
#endif // HL2_DLL

#ifdef HL2_EPISODIC
	C_BaseHLPlayer *pPlayer = dynamic_cast<C_BaseHLPlayer*>( C_BasePlayer::GetLocalPlayer() );

	if ( pPlayer && m_flTimePingEffect > gpGlobals->curtime )
	{
		float fPingEffectTime = m_flTimePingEffect - gpGlobals->curtime;
		
		if ( fPingEffectTime > 0.0f )
		{
			Vector vRight, vUp;
			Vector vMins, vMaxs;

			float fFade;

			if( fPingEffectTime <= 1.0f )
			{
				fFade = 1.0f - (1.0f - fPingEffectTime);
			}
			else
			{
				fFade = 1.0f;
			}

			GetRenderBounds( vMins, vMaxs );
			AngleVectors (pPlayer->GetAbsAngles(), NULL, &vRight, &vUp );
			Vector p1 = GetAbsOrigin() + vRight * vMins.x + vUp * vMins.z;
			Vector p2 = GetAbsOrigin() + vRight * vMaxs.x + vUp * vMins.z;
			Vector p3 = GetAbsOrigin() + vUp * vMaxs.z;

			int r = 0 * fFade;
			int g = 255 * fFade;
			int b = 0 * fFade;

			debugoverlay->AddLineOverlay( p1, p2, r, g, b, true, 0.05f );
			debugoverlay->AddLineOverlay( p2, p3, r, g, b, true, 0.05f );
			debugoverlay->AddLineOverlay( p3, p1, r, g, b, true, 0.05f );
		}
	}
#endif
}

void C_AI_BaseNPC::OnDataChanged( DataUpdateType_t type )
{
	BaseClass::OnDataChanged( type );

	if ( ( ShouldModifyPlayerSpeed() == true ) || ( m_flTimePingEffect > gpGlobals->curtime ) )
	{
		SetNextClientThink( CLIENT_THINK_ALWAYS );
	}
}

void C_AI_BaseNPC::GetRagdollInitBoneArrays( matrix3x4_t *pDeltaBones0, matrix3x4_t *pDeltaBones1, matrix3x4_t *pCurrentBones, float boneDt )
{
	ForceSetupBonesAtTime( pDeltaBones0, gpGlobals->curtime - boneDt );
	GetRagdollCurSequenceWithDeathPose( this, pDeltaBones1, gpGlobals->curtime, m_iDeathPose, m_iDeathFrame );
	float ragdollCreateTime = PhysGetSyncCreateTime();
	if ( ragdollCreateTime != gpGlobals->curtime )
	{
		// The next simulation frame begins before the end of this frame
		// so initialize the ragdoll at that time so that it will reach the current
		// position at curtime.  Otherwise the ragdoll will simulate forward from curtime
		// and pop into the future a bit at this point of transition
		ForceSetupBonesAtTime( pCurrentBones, ragdollCreateTime );
	}
	else
	{
		SetupBones( pCurrentBones, MAXSTUDIOBONES, BONE_USED_BY_ANYTHING, gpGlobals->curtime );
	}
}

