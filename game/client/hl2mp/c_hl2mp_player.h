//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
// $NoKeywords: $
//
//=============================================================================//
#ifndef HL2MP_PLAYER_H
#define HL2MP_PLAYER_H
#pragma once

class C_HL2MP_Player;
#include "c_basehlplayer.h"
#include "hl2mp_player_shared.h"
#include "beamdraw.h"

//=============================================================================
// >> HL2MP_Player
//=============================================================================
class C_HL2MP_Player : public C_BaseHLPlayer
{
public:
	DECLARE_CLASS( C_HL2MP_Player, C_BaseHLPlayer );

	DECLARE_CLIENTCLASS();
	DECLARE_PREDICTABLE();
	DECLARE_INTERPOLATION();


	C_HL2MP_Player();
	~C_HL2MP_Player( void );

	void ClientThink( void );

	static C_HL2MP_Player* GetLocalHL2MPPlayer();
	
	virtual int DrawModel( int flags );
	virtual void AddEntity( void );

	QAngle GetAnimEyeAngles( void ) { return m_angEyeAngles; }
	Vector GetAttackSpread( CBaseCombatWeapon *pWeapon, CBaseEntity *pTarget = NULL );


	// Should this object cast shadows?
	virtual ShadowType_t		ShadowCastType( void );
	void GetShadowRenderBounds( Vector &mins, Vector &maxs, ShadowType_t shadowType ) override;
	virtual C_BaseAnimating *BecomeRagdollOnClient();
	virtual const QAngle& GetRenderAngles();
	virtual bool ShouldDraw( void );
	virtual void OnDataChanged( DataUpdateType_t type );
	virtual float GetFOV( void );
	virtual CStudioHdr *OnNewModel( void );
	virtual void TraceAttack( const CTakeDamageInfo &info, const Vector &vecDir, trace_t *ptr, CDmgAccumulator *pAccumulator );
	virtual void ItemPreFrame( void );
	virtual void ItemPostFrame( void );
	virtual float GetMinFOV()	const { return 5.0f; }
	virtual Vector GetAutoaimVector( float flDelta );
	virtual void NotifyShouldTransmit( ShouldTransmitState_t state );
	virtual void CreateLightEffects( void ) {}
	virtual bool ShouldReceiveProjectedTextures( int flags );
	virtual void PostDataUpdate( DataUpdateType_t updateType );
	virtual void ReceiveMessage( int classID, bf_read &msg );
	virtual void PlayStepSound( Vector &vecOrigin, surfacedata_t *psurface, float fvol, bool force );
	virtual void PreThink( void );
	virtual void DoImpactEffect( trace_t &tr, int nDamageType );
	IRagdoll* GetRepresentativeRagdoll() const;
    C_BaseEntity *GetRagdollEntity() const;
	virtual void CalcView( Vector &eyeOrigin, QAngle &eyeAngles, float &zNear, float &zFar, float &fov );
	virtual const QAngle& EyeAngles( void );

	
	bool	CanSprint( void );
	void	StartSprinting( void );
	void	StopSprinting( void );
	void	HandleSpeedChanges( void );
	void	UpdateLookAt( void );
	void	Initialize( void );
	int		GetIDTarget() const;
	void	UpdateIDTarget( void );
	void	PrecacheFootStepSounds( void );
	const char	*GetPlayerModelSoundPrefix( void );

	HL2MPPlayerState State_Get() const;

	// Walking
	void StartWalking( void );
	void StopWalking( void );
	bool IsWalking( void ) { return m_fIsWalking; }

	virtual void PostThink( void );

	// HL2SB: the client has to run the player animation state every frame, like
	// C_CSPlayer / C_DODPlayer / C_Portal_Player do (see the .cpp comment).
	virtual void UpdateClientSideAnimation( void );

	// HL2SB: GMod's taunt camera locks the body angles and feeds the mouse into a
	// separate orbiting camera (taunt_camera.lua CAM.CreateMove). This override does
	// exactly that while an "act" gesture plays.
	virtual bool CreateMove( float flInputSampleTime, CUserCmd *pCmd );

	CNetworkVar( float, m_flStartCharge );
	CNetworkVar( float, m_flAmmoStartCharge );
	CNetworkVar( float, m_flPlayAftershock );
	CNetworkVar( float, m_flNextAmmoBurn );

	// HL2SB (2026-09-27): GMod per-player movement speeds, networked from
	// CHL2MP_Player so client prediction (GetPlayerMaxSpeed) agrees with the
	// server-authoritative values Lua writes (Player:SetWalkSpeed etc.).
	CNetworkVar( float, m_flHL2SBWalkSpeed );
	CNetworkVar( float, m_flHL2SBRunSpeed );
	CNetworkVar( float, m_flHL2SBSlowWalkSpeed );
	CNetworkVar( float, m_flHL2SBJumpPower );

	// HL2SB (2026-09-27): GMod's replicated taunt clock (act command).  The
	// Lua taunt camera and IsPlayingTaunt() key off this on the client.
	CNetworkVar( float, m_flHL2SBTauntEnd );

	CNetworkVar( int, m_iHL2SBPlayerClassID );
	int			HL2SB_GetPlayerClassID( void ) const { return m_iHL2SBPlayerClassID; }
	void			HL2SB_SetPlayerClassID( int nClassID ) { m_iHL2SBPlayerClassID = nClassID; }

	// HL2SB (2026-09-27): recv side of GMod's hands handle (server sends the
	// gmod_hands entity; GM:PostDrawViewModel draws it from GetHands()).
	CNetworkHandle( C_BaseEntity, m_hHands );

	bool			HL2SB_IsPlayingTaunt( void );
	void			HL2SB_RestartActGesture( Activity activity );
	C_BaseEntity	*HL2SB_GetHandsEntity( void ) { return m_hHands; }
	void			HL2SB_SetHandsEntity( C_BaseEntity *pEnt ) { m_hHands = pEnt; }

	// HL2SB (2026-10-02): client-local gesture layers (GMod TE_PlayerAnimEvent
	// architecture - overlay_vars is excluded from the player send table, so
	// every client builds the layers itself; implementations in
	// hl2mp_player_shared.cpp, driven by C_TEPlayerAnimEvent in
	// c_hl2mp_player.cpp and the Lua Anim* bindings).
	void	HL2SB_ClientRestartGesture( int iSlot, Activity activity, bool bAutoKill );
	void	HL2SB_ClientSetLayerSequence( int iSlot, int iSequence, Activity activity, bool bAutoKill, float flPlaybackRate );
	void	HL2SB_ClientResetGestureSlot( int iSlot );
	void	HL2SB_ClientDoAnimationEvent( int event, int nData );
	void	HL2SB_ClientAdvanceGestures( void );

	// HL2SB: remaining GMod Player knobs, stored for the Lua bindings (see the
	// server header for the v1 scope note).
	float			m_flHL2SBCrouchedWalkSpeed;
	float			m_flHL2SBDuckSpeed;
	float			m_flHL2SBUnDuckSpeed;
	float			m_flHL2SBLadderClimbSpeed;
	float			m_flHL2SBStepSize;
	bool			m_bHL2SBAllowWeaponsInVehicle;

	virtual float GetPlayerMaxSpeed( void );
	virtual float GetHL2SBJumpPower( void ) const { return m_flHL2SBJumpPower; }
private:
	
	C_HL2MP_Player( const C_HL2MP_Player & );

	CPlayerAnimState m_PlayerAnimState;

	QAngle	m_angEyeAngles;

	CInterpolatedVar< QAngle >	m_iv_angEyeAngles;

	EHANDLE	m_hRagdoll;

	int	m_headYawPoseParam;
	int	m_headPitchPoseParam;
	float m_headYawMin;
	float m_headYawMax;
	float m_headPitchMin;
	float m_headPitchMax;

	bool m_isInit;
	Vector m_vLookAtTarget;

	float m_flLastBodyYaw;
	float m_flCurrentHeadYaw;
	float m_flCurrentHeadPitch;

	int	  m_iIDEntIndex;

	CountdownTimer m_blinkTimer;

	int	  m_iSpawnInterpCounter;
	int	  m_iSpawnInterpCounterCache;

	int	  m_iPlayerSoundType;

	void ReleaseFlashlight( void );
	Beam_t	*m_pFlashlightBeam;

	CNetworkVar( HL2MPPlayerState, m_iPlayerState );	

	bool m_fIsWalking;

public:
	CNetworkVar( int, m_iHL2SBPlayerFlags );
	bool HL2SB_GetAvoidPlayers() const { return ( m_iHL2SBPlayerFlags & 8 ) != 0; }
	void HL2SB_SetAvoidPlayers( bool enabled ) { m_iHL2SBPlayerFlags = enabled ? ( m_iHL2SBPlayerFlags | 8 ) : ( m_iHL2SBPlayerFlags & ~8 ); }
	bool HL2SB_GetNoCollideWithTeammates() const { return ( m_iHL2SBPlayerFlags & 2 ) != 0; }
	void HL2SB_SetNoCollideWithTeammates( bool enabled ) { m_iHL2SBPlayerFlags = enabled ? ( m_iHL2SBPlayerFlags | 2 ) : ( m_iHL2SBPlayerFlags & ~2 ); }
	virtual bool ShouldCollide( int collisionGroup, int contentsMask ) const;
};

inline C_HL2MP_Player *ToHL2MPPlayer( CBaseEntity *pEntity )
{
	if ( !pEntity || !pEntity->IsPlayer() )
		return NULL;

	return dynamic_cast<C_HL2MP_Player*>( pEntity );
}


class C_HL2MPRagdoll : public C_BaseAnimatingOverlay
{
public:
	DECLARE_CLASS( C_HL2MPRagdoll, C_BaseAnimatingOverlay );
	DECLARE_CLIENTCLASS();
	
	C_HL2MPRagdoll();
	~C_HL2MPRagdoll();

	virtual void OnDataChanged( DataUpdateType_t type );

	int GetPlayerEntIndex() const;
	C_BaseEntity *OPGM_GetRagdollSource() const { return m_hPlayer.Get(); }
	IRagdoll* GetIRagdoll() const;

	void ImpactTrace( trace_t *pTrace, int iDamageType, const char *pCustomImpactName );
	void UpdateOnRemove( void );
	virtual void SetupWeights( const matrix3x4_t *pBoneToWorld, int nFlexWeightCount, float *pFlexWeights, float *pFlexDelayedWeights );
	
private:
	
	C_HL2MPRagdoll( const C_HL2MPRagdoll & ) {}

	void Interp_Copy( C_BaseAnimatingOverlay *pDestinationEntity );
	void CreateHL2MPRagdoll( void );

private:

	EHANDLE	m_hPlayer;
	CNetworkVector( m_vecRagdollVelocity );
	CNetworkVector( m_vecRagdollOrigin );
};

#endif //HL2MP_PLAYER_H
