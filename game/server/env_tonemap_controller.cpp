//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
//=============================================================================

#include "cbase.h"
#include "baseentity.h"
#include "entityoutput.h"
#include "convar.h"
#if defined( LUA_SDK )
#include "igamesystem.h"
#include "player.h"
#include "triggers.h"
#endif
// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

//-----------------------------------------------------------------------------
// Purpose: Entity that controls player's tonemap
//-----------------------------------------------------------------------------
class CEnvTonemapController : public CPointEntity
{
	DECLARE_CLASS( CEnvTonemapController, CPointEntity );
public:
	DECLARE_DATADESC();
	DECLARE_SERVERCLASS();

	void	Spawn( void );
	int		UpdateTransmitState( void );
	void	UpdateTonemapScaleBlend( void );

	// Inputs
	void	InputSetTonemapRate( inputdata_t &inputdata );
	void	InputSetAutoExposureMin( inputdata_t &inputdata );
	void	InputSetAutoExposureMax( inputdata_t &inputdata );
	void	InputUseDefaultAutoExposure( inputdata_t &inputdata );
	void	InputSetBloomScale( inputdata_t &inputdata );
	void	InputUseDefaultBloomScale( inputdata_t &inputdata );
	void	InputSetBloomScaleRange( inputdata_t &inputdata );

private:
	CNetworkVar( bool, m_bUseCustomAutoExposureMin );
	CNetworkVar( bool, m_bUseCustomAutoExposureMax );
	CNetworkVar( bool, m_bUseCustomBloomScale );
	CNetworkVar( float, m_flCustomAutoExposureMin );
	CNetworkVar( float, m_flCustomAutoExposureMax );
	CNetworkVar( float, m_flCustomBloomScale);
	CNetworkVar( float, m_flCustomBloomScaleMinimum);
};

LINK_ENTITY_TO_CLASS( env_tonemap_controller, CEnvTonemapController );

BEGIN_DATADESC( CEnvTonemapController )
	DEFINE_FIELD( m_bUseCustomAutoExposureMin, FIELD_BOOLEAN ),
	DEFINE_FIELD( m_bUseCustomAutoExposureMax, FIELD_BOOLEAN ),
	DEFINE_FIELD( m_flCustomAutoExposureMin, FIELD_FLOAT ),
	DEFINE_FIELD( m_flCustomAutoExposureMax, FIELD_FLOAT ),
	DEFINE_FIELD( m_flCustomBloomScale, FIELD_FLOAT ),
	DEFINE_FIELD( m_flCustomBloomScaleMinimum, FIELD_FLOAT ),
	DEFINE_FIELD( m_bUseCustomBloomScale, FIELD_BOOLEAN ),

	DEFINE_THINKFUNC( UpdateTonemapScaleBlend ),

	// Inputs
	DEFINE_INPUTFUNC( FIELD_FLOAT, "SetTonemapRate", InputSetTonemapRate ),
	DEFINE_INPUTFUNC( FIELD_FLOAT, "SetAutoExposureMin", InputSetAutoExposureMin ),
	DEFINE_INPUTFUNC( FIELD_FLOAT, "SetAutoExposureMax", InputSetAutoExposureMax ),
	DEFINE_INPUTFUNC( FIELD_VOID, "UseDefaultAutoExposure", InputUseDefaultAutoExposure ),
	DEFINE_INPUTFUNC( FIELD_VOID, "UseDefaultBloomScale", InputUseDefaultBloomScale ),
	DEFINE_INPUTFUNC( FIELD_FLOAT, "SetBloomScale", InputSetBloomScale ),
	DEFINE_INPUTFUNC( FIELD_FLOAT, "SetBloomScaleRange", InputSetBloomScaleRange ),
END_DATADESC()

IMPLEMENT_SERVERCLASS_ST( CEnvTonemapController, DT_EnvTonemapController )
	SendPropInt( SENDINFO(m_bUseCustomAutoExposureMin), 1, SPROP_UNSIGNED ),
	SendPropInt( SENDINFO(m_bUseCustomAutoExposureMax), 1, SPROP_UNSIGNED ),
	SendPropInt( SENDINFO(m_bUseCustomBloomScale), 1, SPROP_UNSIGNED ),
	SendPropFloat( SENDINFO(m_flCustomAutoExposureMin), 0, SPROP_NOSCALE),
	SendPropFloat( SENDINFO(m_flCustomAutoExposureMax), 0, SPROP_NOSCALE),
	SendPropFloat( SENDINFO(m_flCustomBloomScale), 0, SPROP_NOSCALE),
	SendPropFloat( SENDINFO(m_flCustomBloomScaleMinimum), 0, SPROP_NOSCALE),
END_SEND_TABLE()

#if defined( LUA_SDK )
class CTonemapSystem : public CAutoGameSystem
{
public:
	CTonemapSystem() : CAutoGameSystem( "TonemapSystem" ) {}

	void LevelInitPreEntity() OVERRIDE { m_hMaster = NULL; }
	void LevelInitPostEntity() OVERRIDE { SelectMaster(); }

	CEnvTonemapController *GetMaster() const
	{
		CEnvTonemapController *pController = m_hMaster.Get();
		return pController && !pController->IsMarkedForDeletion() ? pController : NULL;
	}

	void SelectMaster()
	{
		// Use the first live controller unless the map specifies a master.
		m_hMaster = NULL;
		CBaseEntity *pEnt = NULL;
		while ( ( pEnt = gEntList.FindEntityByClassname( pEnt, "env_tonemap_controller" ) ) != NULL )
		{
			CEnvTonemapController *pController = dynamic_cast<CEnvTonemapController *>( pEnt );
			if ( !pController || pController->IsMarkedForDeletion() )
				continue;

			if ( !m_hMaster.Get() || pController->HasSpawnFlags( 1 ) )
				m_hMaster = pController;
		}
	}

private:
	CHandle<CEnvTonemapController> m_hMaster;
};

static CTonemapSystem s_TonemapSystem;

class CTonemapTrigger : public CBaseTrigger
{
	DECLARE_CLASS( CTonemapTrigger, CBaseTrigger );
public:
	DECLARE_DATADESC();

	void Spawn() OVERRIDE;
	void StartTouch( CBaseEntity *pOther ) OVERRIDE;
	void EndTouch( CBaseEntity *pOther ) OVERRIDE;
	void UpdateOnRemove() OVERRIDE;
	void InputDisableAndEndTouch( inputdata_t & ) { DisableAndEndTouch(); }
	CEnvTonemapController *GetController() const { return m_hController.Get(); }

private:
	void DisableAndEndTouch();
	string_t m_tonemapControllerName;
	CHandle<CEnvTonemapController> m_hController;
};

LINK_ENTITY_TO_CLASS( trigger_tonemap, CTonemapTrigger );

BEGIN_DATADESC( CTonemapTrigger )
	DEFINE_KEYFIELD( m_tonemapControllerName, FIELD_STRING, "TonemapName" ),
	DEFINE_INPUTFUNC( FIELD_VOID, "DisableAndEndTouch", InputDisableAndEndTouch ),
END_DATADESC()

void CTonemapTrigger::Spawn()
{
	AddSpawnFlags( SF_TRIGGER_ALLOW_CLIENTS );
	BaseClass::Spawn();
	InitTrigger();
	m_hController = dynamic_cast<CEnvTonemapController *>( gEntList.FindEntityByName( NULL, m_tonemapControllerName ) );
}

void CTonemapTrigger::StartTouch( CBaseEntity *pOther )
{
	if ( !pOther || !PassesTriggerFilters( pOther ) )
		return;

	EHANDLE hOther = pOther;
	BaseClass::StartTouch( pOther );
	CBasePlayer *pPlayer = ToBasePlayer( hOther.Get() );
	if ( !pPlayer || pPlayer->IsMarkedForDeletion() || IsMarkedForDeletion() )
		return;

	// Re-entering an overlapping trigger moves it to the top of the stack.
	CUtlVector<EHANDLE> &triggers = pPlayer->m_hTonemapTriggers;
	const EHANDLE hTrigger = this;
	triggers.FindAndRemove( hTrigger );
	triggers.AddToTail( hTrigger );
}

void CTonemapTrigger::EndTouch( CBaseEntity *pOther )
{
	if ( !pOther || !PassesTriggerFilters( pOther ) )
		return;

	EHANDLE hOther = pOther;
	BaseClass::EndTouch( pOther );
	CBasePlayer *pPlayer = ToBasePlayer( hOther.Get() );
	if ( pPlayer )
		pPlayer->m_hTonemapTriggers.FindAndRemove( EHANDLE( this ) );
}

void CTonemapTrigger::DisableAndEndTouch()
{
	// Map I/O can begin a touch without a physics contact to end it.
	while ( m_hTouchingEntities.Count() )
	{
		const EHANDLE hOther = m_hTouchingEntities.Tail();
		if ( hOther.Get() )
			EndTouch( hOther.Get() );

		// EndTouch can be filtered out or can prune several expired handles.
		if ( m_hTouchingEntities.Count() && m_hTouchingEntities.Tail().ToInt() == hOther.ToInt() )
		{
			if ( CBasePlayer *pPlayer = ToBasePlayer( hOther.Get() ) )
				pPlayer->m_hTonemapTriggers.FindAndRemove( EHANDLE( this ) );
			m_hTouchingEntities.Remove( m_hTouchingEntities.Count() - 1 );
		}
	}
	Disable();
}

void CTonemapTrigger::UpdateOnRemove()
{
	DisableAndEndTouch();
	BaseClass::UpdateOnRemove();
}

void CBasePlayer::UpdateTonemapController()
{
	CEnvTonemapController *pController = s_TonemapSystem.GetMaster();
	if ( m_hTonemapTriggers.Count() )
	{
		// A live trigger with a missing target explicitly selects default exposure.
		CTonemapTrigger *pTrigger = dynamic_cast<CTonemapTrigger *>( m_hTonemapTriggers.Tail().Get() );
		if ( pTrigger && !pTrigger->IsMarkedForDeletion() )
			pController = pTrigger->GetController();
	}
	m_hTonemapController = pController && !pController->IsMarkedForDeletion() ? pController : NULL;
}
#endif

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CEnvTonemapController::Spawn( void )
{
	SetSolid( SOLID_NONE );
	SetMoveType( MOVETYPE_NONE );
#if defined( LUA_SDK )
	// Map cleanup recreates these entities without running a new level init.
	if ( !s_TonemapSystem.GetMaster() )
		s_TonemapSystem.SelectMaster();
#endif
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
int CEnvTonemapController::UpdateTransmitState()
{
	return SetTransmitState( FL_EDICT_ALWAYS );
}

//-----------------------------------------------------------------------------
// Purpose: GMod registers this input as FIELD_FLOAT. A single value cannot
//          supply both endpoints, so warn and leave the bloom settings intact.
//-----------------------------------------------------------------------------
void CEnvTonemapController::InputSetBloomScaleRange( inputdata_t & )
{
	Warning( "%s (%s) received SetBloomScaleRange input without 2 arguments. Syntax: <max bloom> <min bloom>\n", GetClassname(), GetDebugName() );
}

//-----------------------------------------------------------------------------
// Purpose:
//-----------------------------------------------------------------------------
void CEnvTonemapController::InputSetTonemapRate( inputdata_t &inputdata )
{
	// TODO: There should be a better way to do this.
	ConVarRef mat_hdr_manual_tonemap_rate( "mat_hdr_manual_tonemap_rate" );
	if ( mat_hdr_manual_tonemap_rate.IsValid() )
	{
		float flTonemapRate = inputdata.value.Float();
		mat_hdr_manual_tonemap_rate.SetValue( flTonemapRate );
	}
}

// Keep the think name for saves made during an active tonemap blend.
void CEnvTonemapController::UpdateTonemapScaleBlend( void )
{
	SetThink( NULL );
}

//-----------------------------------------------------------------------------
// Purpose: Set the auto exposure min to the specified value
//-----------------------------------------------------------------------------
void CEnvTonemapController::InputSetAutoExposureMin( inputdata_t &inputdata )
{
	m_flCustomAutoExposureMin = inputdata.value.Float();
	m_bUseCustomAutoExposureMin = true;
}

//-----------------------------------------------------------------------------
// Purpose: Set the auto exposure max to the specified value
//-----------------------------------------------------------------------------
void CEnvTonemapController::InputSetAutoExposureMax( inputdata_t &inputdata )
{
	m_flCustomAutoExposureMax = inputdata.value.Float();
	m_bUseCustomAutoExposureMax = true;
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CEnvTonemapController::InputUseDefaultAutoExposure( inputdata_t &inputdata )
{
	m_bUseCustomAutoExposureMin = false;
	m_bUseCustomAutoExposureMax = false;
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CEnvTonemapController::InputSetBloomScale( inputdata_t &inputdata )
{
	m_flCustomBloomScale = inputdata.value.Float();
	m_flCustomBloomScaleMinimum = m_flCustomBloomScale;
	m_bUseCustomBloomScale = true;
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CEnvTonemapController::InputUseDefaultBloomScale( inputdata_t &inputdata )
{
	m_bUseCustomBloomScale = false;
}
