//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================//

#include "cbase.h"
#include "igamesystem.h"
#include "point_camera.h"
#ifdef HL2SB
#include "saverestore_utlvector.h"
#endif

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

#define CAM_THINK_INTERVAL 0.05

// Spawnflags
#define SF_CAMERA_START_OFF				0x01

// UNDONE: Share properly with the client code!!!
#define POINT_CAMERA_MSG_SETACTIVE		1

CEntityClassList<CPointCamera> g_PointCameraList;
template <> CPointCamera *CEntityClassList<CPointCamera>::m_pClassList = NULL;

CPointCamera* GetPointCameraList()
{
	return g_PointCameraList.m_pClassList;
}

// These are already built into CBaseEntity
//	DEFINE_KEYFIELD( m_iName, FIELD_STRING, "targetname" ),
//	DEFINE_KEYFIELD( m_iParent, FIELD_STRING, "parentname" ),
//	DEFINE_KEYFIELD( m_target, FIELD_STRING, "target" ),

LINK_ENTITY_TO_CLASS( point_camera, CPointCamera );

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
CPointCamera::~CPointCamera()
{
	g_PointCameraList.Remove( this );
}

CPointCamera::CPointCamera()
{
	// Set these to opposites so that it'll be sent the first time around.
	m_bActive = false;
	m_bIsOn = false;
	
	m_bFogEnable = false;

	g_PointCameraList.Insert( this );
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CPointCamera::Spawn( void )
{
	BaseClass::Spawn();

	if ( m_spawnflags & SF_CAMERA_START_OFF )
	{
		m_bIsOn = false;
	}
	else
	{
		m_bIsOn = true;
	}
}

//-----------------------------------------------------------------------------
// Purpose: Override ShouldTransmit since we want to be sent even though we don't have a model, etc.
//			All that matters is if we are in the pvs.
//-----------------------------------------------------------------------------
int CPointCamera::UpdateTransmitState()
{
	if ( m_bActive )
	{
		return SetTransmitState( FL_EDICT_ALWAYS );
	}
	else
	{
		return SetTransmitState( FL_EDICT_DONTSEND );
	}
}


//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CPointCamera::SetActive( bool bActive )
{
	// If the mapmaker's told the camera it's off, it enforces inactive state
	if ( !m_bIsOn )
	{
		bActive = false;
	}

	if ( m_bActive != bActive )
	{
		m_bActive = bActive;
		DispatchUpdateTransmitState();
	}
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CPointCamera::InputChangeFOV( inputdata_t &inputdata )
{
	// Parse the keyvalue data
	char parseString[255];

	Q_strncpy(parseString, inputdata.value.String(), sizeof(parseString));

	// Get FOV
	char *pszParam = strtok(parseString," ");
	if(pszParam)
	{
		m_TargetFOV = atof( pszParam );
	}
	else
	{
		// Assume no change
		m_TargetFOV = m_FOV;
	}

	// Get Time
	float flChangeTime;
	pszParam = strtok(NULL," ");
	if(pszParam)
	{
		flChangeTime = atof( pszParam );
	}
	else
	{
		// Assume 1 second.
		flChangeTime = 1.0;
	}

	m_DegreesPerSecond = ( m_TargetFOV - m_FOV ) / flChangeTime;

	SetThink( &CPointCamera::ChangeFOVThink );
	SetNextThink( gpGlobals->curtime );
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CPointCamera::ChangeFOVThink( void )
{
	SetNextThink( gpGlobals->curtime + CAM_THINK_INTERVAL );

	float newFOV = m_FOV;

	newFOV += m_DegreesPerSecond * CAM_THINK_INTERVAL;

	if( m_DegreesPerSecond < 0 )
	{
		if( newFOV <= m_TargetFOV )
		{
			newFOV = m_TargetFOV;
			SetThink( NULL );
		}
	}
	else
	{
		if( newFOV >= m_TargetFOV )
		{
			newFOV = m_TargetFOV;
			SetThink( NULL );
		}
	}

	m_FOV = newFOV;
}

//-----------------------------------------------------------------------------
// Purpose: Turn this camera on, and turn all other cameras off
//-----------------------------------------------------------------------------
void CPointCamera::InputSetOnAndTurnOthersOff( inputdata_t &inputdata )
{
	CBaseEntity *pEntity = NULL;
	while ((pEntity = gEntList.FindEntityByClassname( pEntity, "point_camera" )) != NULL)
	{
		CPointCamera *pCamera = (CPointCamera*)pEntity;
		pCamera->InputSetOff( inputdata );
	}

	// Now turn myself on
	InputSetOn( inputdata );
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CPointCamera::InputSetOn( inputdata_t &inputdata )
{
	m_bIsOn = true;
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CPointCamera::InputSetOff( inputdata_t &inputdata )
{
	m_bIsOn = false;
	SetActive( false );
}

BEGIN_DATADESC( CPointCamera )

	// Save/restore Keyvalue fields
	DEFINE_KEYFIELD( m_FOV,			FIELD_FLOAT, "FOV" ),
	DEFINE_KEYFIELD( m_Resolution,	FIELD_FLOAT, "resolution" ),
	DEFINE_KEYFIELD( m_bFogEnable,	FIELD_BOOLEAN, "fogEnable" ),
	DEFINE_KEYFIELD( m_FogColor,	FIELD_COLOR32,	"fogColor" ),
	DEFINE_KEYFIELD( m_flFogStart,	FIELD_FLOAT, "fogStart" ),
	DEFINE_KEYFIELD( m_flFogEnd,	FIELD_FLOAT, "fogEnd" ),
	DEFINE_KEYFIELD( m_flFogMaxDensity,	FIELD_FLOAT, "fogMaxDensity" ),
	DEFINE_KEYFIELD( m_bUseScreenAspectRatio, FIELD_BOOLEAN, "UseScreenAspectRatio" ),
	DEFINE_FIELD( m_bActive,		FIELD_BOOLEAN ),
	DEFINE_FIELD( m_bIsOn,			FIELD_BOOLEAN ),

	DEFINE_FIELD( m_TargetFOV,		FIELD_FLOAT ),
	DEFINE_FIELD( m_DegreesPerSecond, FIELD_FLOAT ),
	// This is re-set up in the constructor
	//DEFINE_FIELD( m_pNext, FIELD_CLASSPTR ),

	DEFINE_FUNCTION( ChangeFOVThink ),

	// Input
	DEFINE_INPUTFUNC( FIELD_STRING, "ChangeFOV", InputChangeFOV ),
	DEFINE_INPUTFUNC( FIELD_VOID, "SetOnAndTurnOthersOff", InputSetOnAndTurnOthersOff ),
	DEFINE_INPUTFUNC( FIELD_VOID, "SetOn", InputSetOn ),
	DEFINE_INPUTFUNC( FIELD_VOID, "SetOff", InputSetOff ),

END_DATADESC()

IMPLEMENT_SERVERCLASS_ST( CPointCamera, DT_PointCamera )
	SendPropFloat( SENDINFO( m_FOV ), 0, SPROP_NOSCALE ),
	SendPropFloat( SENDINFO( m_Resolution ), 0, SPROP_NOSCALE ),
	SendPropInt( SENDINFO( m_bFogEnable ), 1, SPROP_UNSIGNED ),	
	SendPropInt( SENDINFO_STRUCTELEM( m_FogColor ), 32, SPROP_UNSIGNED ),
	SendPropFloat( SENDINFO( m_flFogStart ), 0, SPROP_NOSCALE ),	
	SendPropFloat( SENDINFO( m_flFogEnd ), 0, SPROP_NOSCALE ),	
	SendPropFloat( SENDINFO( m_flFogMaxDensity ), 0, SPROP_NOSCALE ),	
	SendPropInt( SENDINFO( m_bActive ), 1, SPROP_UNSIGNED ),
	SendPropInt( SENDINFO( m_bUseScreenAspectRatio ), 1, SPROP_UNSIGNED ),
END_SEND_TABLE()

#ifdef HL2SB
class CTriggerCameraMultiplayer : public CBaseEntity
{
public:
	DECLARE_CLASS( CTriggerCameraMultiplayer, CBaseEntity );
	DECLARE_DATADESC();

	void Spawn() OVERRIDE;
	void UpdateOnRemove() OVERRIDE;
	int UpdateTransmitState() OVERRIDE;

private:
	enum { SF_DISABLE_WHEN_FINISHED = 1 };

	void InputEnable( inputdata_t &inputdata );
	void InputDisable( inputdata_t &inputdata ) { Disable(); }
	void InputAddPlayer( inputdata_t &inputdata );
	void InputRemovePlayer( inputdata_t &inputdata );
	void InputStartMovement( inputdata_t &inputdata );
	void AddPlayer( CBasePlayer *pPlayer );
	void ReleasePlayer( CBasePlayer *pPlayer );
	void Disable();
	void MoveThink();

	bool m_bEnabled = false;
	bool m_bMoving = false;
	float m_flFOV = 90.0f;
	float m_flFOVRate = 1.0f;
	float m_flInterpTime = 1.0f;
	float m_flMoveStart = 0.0f;
	int m_iTargetTeam = -1;
	string_t m_iszTargetEntity = NULL_STRING;
	EHANDLE m_hTargetEntity;
	Vector m_vecStartOrigin = vec3_origin;
	QAngle m_angStartAngles = vec3_angle;
	CUtlVector< CHandle<CBasePlayer> > m_Players;
};

LINK_ENTITY_TO_CLASS( point_viewcontrol_multiplayer, CTriggerCameraMultiplayer );

BEGIN_DATADESC( CTriggerCameraMultiplayer )
	DEFINE_KEYFIELD( m_flFOV, FIELD_FLOAT, "fov" ),
	DEFINE_KEYFIELD( m_flFOVRate, FIELD_FLOAT, "fov_rate" ),
	DEFINE_KEYFIELD( m_flInterpTime, FIELD_FLOAT, "interp_time" ),
	DEFINE_KEYFIELD( m_iTargetTeam, FIELD_INTEGER, "target_team" ),
	DEFINE_KEYFIELD( m_iszTargetEntity, FIELD_STRING, "target_entity" ),
	DEFINE_FIELD( m_hTargetEntity, FIELD_EHANDLE ),
	DEFINE_FIELD( m_bEnabled, FIELD_BOOLEAN ),
	DEFINE_FIELD( m_bMoving, FIELD_BOOLEAN ),
	DEFINE_FIELD( m_flMoveStart, FIELD_TIME ),
	DEFINE_FIELD( m_vecStartOrigin, FIELD_POSITION_VECTOR ),
	DEFINE_FIELD( m_angStartAngles, FIELD_VECTOR ),
	DEFINE_UTLVECTOR( m_Players, FIELD_EHANDLE ),
	DEFINE_THINKFUNC( MoveThink ),
	DEFINE_INPUTFUNC( FIELD_VOID, "Enable", InputEnable ),
	DEFINE_INPUTFUNC( FIELD_VOID, "Disable", InputDisable ),
	DEFINE_INPUTFUNC( FIELD_VOID, "AddPlayer", InputAddPlayer ),
	DEFINE_INPUTFUNC( FIELD_VOID, "RemovePlayer", InputRemovePlayer ),
	DEFINE_INPUTFUNC( FIELD_VOID, "StartMovement", InputStartMovement ),
END_DATADESC()

void CTriggerCameraMultiplayer::Spawn()
{
	BaseClass::Spawn();
	SetSolid( SOLID_NONE );
	SetMoveType( MOVETYPE_NOCLIP );
	SetAbsVelocity( vec3_origin );
	DispatchUpdateTransmitState();
}

void CTriggerCameraMultiplayer::UpdateOnRemove()
{
	Disable();
	BaseClass::UpdateOnRemove();
}

int CTriggerCameraMultiplayer::UpdateTransmitState()
{
	// AddPlayer can assign the camera without enabling it for the whole team.
	return SetTransmitState( m_bEnabled || m_Players.Count() ? FL_EDICT_ALWAYS : FL_EDICT_DONTSEND );
}

void CTriggerCameraMultiplayer::InputEnable( inputdata_t &inputdata )
{
	m_hTargetEntity = gEntList.FindEntityByName( NULL, m_iszTargetEntity );
	m_bEnabled = true;
	SetAbsVelocity( vec3_origin );
	DispatchUpdateTransmitState();

	if ( m_bMoving )
	{
		SetThink( &CTriggerCameraMultiplayer::MoveThink );
		SetNextThink( gpGlobals->curtime );
	}

	for ( int i = 1; i <= gpGlobals->maxClients; ++i )
	{
		CBasePlayer *pPlayer = UTIL_PlayerByIndex( i );
		if ( pPlayer && pPlayer->GetObserverMode() != OBS_MODE_FREEZECAM &&
			 ( m_iTargetTeam == -1 || pPlayer->GetTeamNumber() == m_iTargetTeam ) )
		{
			AddPlayer( pPlayer );
		}
	}
}

void CTriggerCameraMultiplayer::InputAddPlayer( inputdata_t &inputdata )
{
	if ( CBasePlayer *pPlayer = ToBasePlayer( inputdata.pActivator ) )
		AddPlayer( pPlayer );
}

void CTriggerCameraMultiplayer::InputRemovePlayer( inputdata_t &inputdata )
{
	if ( CBasePlayer *pPlayer = ToBasePlayer( inputdata.pActivator ) )
	{
		ReleasePlayer( pPlayer );
		m_Players.FindAndRemove( CHandle<CBasePlayer>( pPlayer ) );
		DispatchUpdateTransmitState();
	}
}

void CTriggerCameraMultiplayer::AddPlayer( CBasePlayer *pPlayer )
{
	CHandle<CBasePlayer> hPlayer( pPlayer );
	if ( m_Players.Find( hPlayer ) != m_Players.InvalidIndex() )
		return;

	m_Players.AddToTail( hPlayer );
	pPlayer->EnableControl( false );
	pPlayer->ShowViewModel( false );
	DispatchUpdateTransmitState();
	pPlayer->SetViewEntity( this );

	CBaseEntity *pFOVOwner = pPlayer->GetFOVOwner();
	if ( pFOVOwner == pPlayer ||
		 ( pFOVOwner && ( FClassnameIs( pFOVOwner, "point_viewcontrol_multiplayer" ) ||
							   FClassnameIs( pFOVOwner, "point_viewcontrol_survivor" ) ) ) )
	{
		pPlayer->ClearZoomOwner();
	}
	pPlayer->SetFOV( this, static_cast<int>( clamp( m_flFOV, 0.0f, 179.0f ) ), Max( 0.0f, m_flFOVRate ) );
}

void CTriggerCameraMultiplayer::ReleasePlayer( CBasePlayer *pPlayer )
{
	if ( !pPlayer || pPlayer->GetViewEntity() != this )
		return;

	pPlayer->EnableControl( true );
	pPlayer->ShowViewModel( true );
	pPlayer->SetViewEntity( NULL );
	if ( pPlayer->GetFOVOwner() == this )
		pPlayer->SetFOV( this, 0, Max( 0.0f, m_flFOVRate ) );
}

void CTriggerCameraMultiplayer::Disable()
{
	m_bEnabled = false;
	SetThink( NULL );
	SetAbsVelocity( vec3_origin );
	FOR_EACH_VEC( m_Players, i )
	{
		ReleasePlayer( m_Players[i].Get() );
	}
	m_Players.RemoveAll();
	DispatchUpdateTransmitState();
}

void CTriggerCameraMultiplayer::InputStartMovement( inputdata_t &inputdata )
{
	if ( !m_hTargetEntity )
	{
		Disable();
		return;
	}

	m_vecStartOrigin = GetAbsOrigin();
	m_angStartAngles = GetAbsAngles();
	m_flMoveStart = gpGlobals->curtime;
	m_bMoving = true;
	SetThink( &CTriggerCameraMultiplayer::MoveThink );
	MoveThink();
}

void CTriggerCameraMultiplayer::MoveThink()
{
	CBaseEntity *pTarget = m_hTargetEntity.Get();
	if ( !pTarget )
	{
		m_bMoving = false;
		Disable();
		return;
	}

	const float fraction = m_flInterpTime > 0.0f ? ( gpGlobals->curtime - m_flMoveStart ) / m_flInterpTime : 1.0f;
	if ( fraction >= 1.0f )
	{
		SetAbsOrigin( pTarget->GetAbsOrigin() );
		SetAbsAngles( pTarget->GetAbsAngles() );
		SetAbsVelocity( vec3_origin );
		m_bMoving = false;
		SetThink( NULL );
		if ( HasSpawnFlags( SF_DISABLE_WHEN_FINISHED ) )
			Disable();
		return;
	}

	const float easedFraction = 0.5f * ( 1.0f - cosf( M_PI_F * fraction ) );
	const Vector goal = m_vecStartOrigin + ( pTarget->GetAbsOrigin() - m_vecStartOrigin ) * easedFraction;
	Quaternion startRotation, targetRotation, rotation;
	AngleQuaternion( m_angStartAngles, startRotation );
	AngleQuaternion( pTarget->GetAbsAngles(), targetRotation );
	QuaternionSlerp( startRotation, targetRotation, fraction, rotation );
	QAngle angles;
	QuaternionAngles( rotation, angles );
	SetAbsAngles( angles );
	if ( gpGlobals->frametime > 0.0f )
		SetAbsVelocity( ( goal - GetAbsOrigin() ) / gpGlobals->frametime );
	SetNextThink( gpGlobals->curtime );
}
#endif
