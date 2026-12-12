//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================//

#include "cbase.h"
#include "dlight.h"
#include "iefx.h"
#ifdef HL2SB
#include "beam_shared.h"
#include "cliententitylist.h"
#endif

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

//##################################################################
//
// PlasmaBeamNode - generates plasma embers
//
//##################################################################
class C_SpotlightEnd : public C_BaseEntity
{
public:
	DECLARE_CLASS( C_SpotlightEnd, C_BaseEntity );
	DECLARE_CLIENTCLASS();
	DECLARE_INTERPOLATION();

	C_SpotlightEnd();

public:
	void	OnDataChanged(DataUpdateType_t updateType);
	bool	ShouldDraw();
	void	ClientThink( void );

	virtual bool ShouldInterpolate();


//	Vector	m_vSpotlightOrg;
//	Vector	m_vSpotlightDir;
	float	m_flLightScale;
	float	m_Radius;

private:
	dlight_t*	m_pDynamicLight;

	//dlight_t*	m_pModelLight;
};

//------------------------------------------------------------------------------
// Purpose :
// Input   :
// Output  :
//------------------------------------------------------------------------------
C_SpotlightEnd::C_SpotlightEnd(void) : /*m_pModelLight(0), */m_pDynamicLight(0)
{
	m_flLightScale	= 100;
}

//------------------------------------------------------------------------------
// Purpose :
// Input   :
// Output  :
//------------------------------------------------------------------------------
void C_SpotlightEnd::OnDataChanged(DataUpdateType_t updateType)
{
	if ( updateType == DATA_UPDATE_CREATED )
	{
		SetNextClientThink(CLIENT_THINK_ALWAYS);
	}
}

//------------------------------------------------------------------------------
// Purpose :
// Input   :
// Output  :
//------------------------------------------------------------------------------
bool C_SpotlightEnd::ShouldDraw()
{
	return false;
}

//-----------------------------------------------------------------------------
// Purpose: YWB:  This is a hack, BaseClass::Interpolate skips this entity because model == NULL
//   We could do something like model = (model_t *)0x00000001, but that's probably more evil.
// Input  : currentTime - 
// Output : Returns true on success, false on failure.
//-----------------------------------------------------------------------------
bool C_SpotlightEnd::ShouldInterpolate()
{
	return true;
}

//------------------------------------------------------------------------------
// Purpose :
// Input   :
// Output  :
//------------------------------------------------------------------------------
void C_SpotlightEnd::ClientThink(void)
{
	// If light scale is zero, don't draw light
	if ( m_flLightScale <= 0 )
		return;

	ColorRGBExp32 color;
	color.r	= m_clrRender->r * m_clrRender->a;
	color.g	= m_clrRender->g * m_clrRender->a;
	color.b	= m_clrRender->b * m_clrRender->a;
	color.exponent = 0;
	if ( color.r == 0 && color.g == 0 && color.b == 0 )
		return;

	// Deal with the environment light
	if ( !m_pDynamicLight || (m_pDynamicLight->key != index) )
	{
		m_pDynamicLight = effects->CL_AllocDlight( index );
		assert (m_pDynamicLight);
	}

	//m_pDynamicLight->flags = DLIGHT_NO_MODEL_ILLUMINATION;
	m_pDynamicLight->radius		= m_flLightScale*3.0f;
	m_pDynamicLight->origin		= GetAbsOrigin() + Vector(0,0,5);
	m_pDynamicLight->die		= gpGlobals->curtime + 0.05f;
	m_pDynamicLight->color		= color;

	/*
	// For bumped lighting
	VectorCopy (m_vSpotlightDir,  m_pDynamicLight->m_Direction);

	// Deal with the model light
 	if ( !m_pModelLight || (m_pModelLight->key != -index) )
	{
		m_pModelLight = effects->CL_AllocDlight( -index );
		assert (m_pModelLight);
	}

	m_pModelLight->radius = m_Radius;
	m_pModelLight->flags = DLIGHT_NO_WORLD_ILLUMINATION;
	m_pModelLight->color.r = m_clrRender->r * m_clrRender->a;
	m_pModelLight->color.g = m_clrRender->g * m_clrRender->a;
	m_pModelLight->color.b = m_clrRender->b * m_clrRender->a;
	m_pModelLight->color.exponent	= 1;
	m_pModelLight->origin		= m_vSpotlightOrg;
	m_pModelLight->m_InnerAngle = 6;
	m_pModelLight->m_OuterAngle = 8;
	m_pModelLight->die = gpGlobals->curtime + 0.05;
	VectorCopy( m_vSpotlightDir, m_pModelLight->m_Direction );
	*/

	SetNextClientThink( CLIENT_THINK_ALWAYS );
}

IMPLEMENT_CLIENTCLASS_DT(C_SpotlightEnd, DT_SpotlightEnd, CSpotlightEnd)
	RecvPropFloat	(RECVINFO(m_flLightScale)),
	RecvPropFloat	(RECVINFO(m_Radius)),
//	RecvPropVector	(RECVINFO(m_vSpotlightOrg)),
//	RecvPropVector	(RECVINFO(m_vSpotlightDir)),
END_RECV_TABLE()

#ifdef HL2SB
class C_BeamSpotlight : public C_BaseEntity
{
public:
	DECLARE_CLASS( C_BeamSpotlight, C_BaseEntity );
	DECLARE_CLIENTCLASS();

	C_BeamSpotlight();
	~C_BeamSpotlight();
	void OnDataChanged( DataUpdateType_t updateType ) OVERRIDE;
	void NotifyShouldTransmit( ShouldTransmitState_t state ) OVERRIDE;
	void ClientThink() OVERRIDE;
	bool ShouldDraw() OVERRIDE { return false; }
	bool ShouldInterpolate() OVERRIDE { return true; }

private:
	void RemoveBeam();

	int m_nHaloSprite;
	bool m_bSpotlightOn;
	bool m_bHasDynamicLight;
	float m_flSpotlightMaxLength;
	float m_flSpotlightGoalWidth;
	float m_flHDRColorScale;
	int m_nRotationAxis;
	float m_flRotationSpeed;
	float m_flRotation;
	float m_flLastThink;
	CHandle<CBeam> m_hBeam;
	dlight_t *m_pEndLight;
};

IMPLEMENT_CLIENTCLASS_DT( C_BeamSpotlight, DT_BeamSpotlight, CBeamSpotlight )
	RecvPropInt( RECVINFO( m_nHaloSprite ) ),
	RecvPropBool( RECVINFO( m_bSpotlightOn ) ),
	RecvPropBool( RECVINFO( m_bHasDynamicLight ) ),
	RecvPropFloat( RECVINFO( m_flSpotlightMaxLength ) ),
	RecvPropFloat( RECVINFO( m_flSpotlightGoalWidth ) ),
	RecvPropFloat( RECVINFO( m_flHDRColorScale ) ),
	RecvPropInt( RECVINFO( m_nRotationAxis ) ),
	RecvPropFloat( RECVINFO( m_flRotationSpeed ) ),
END_RECV_TABLE()

C_BeamSpotlight::C_BeamSpotlight()
	: m_flRotation( 0.0f ), m_flLastThink( 0.0f ), m_pEndLight( NULL )
{
}

C_BeamSpotlight::~C_BeamSpotlight()
{
	RemoveBeam();
}

void C_BeamSpotlight::OnDataChanged( DataUpdateType_t updateType )
{
	BaseClass::OnDataChanged( updateType );
	if ( m_bSpotlightOn )
	{
		SetNextClientThink( CLIENT_THINK_ALWAYS );
	}
	else
	{
		SetNextClientThink( CLIENT_THINK_NEVER );
		RemoveBeam();
	}
}

void C_BeamSpotlight::NotifyShouldTransmit( ShouldTransmitState_t state )
{
	BaseClass::NotifyShouldTransmit( state );
	if ( state == SHOULDTRANSMIT_END )
	{
		SetNextClientThink( CLIENT_THINK_NEVER );
		RemoveBeam();
	}
	else if ( state == SHOULDTRANSMIT_START && m_bSpotlightOn )
	{
		SetNextClientThink( CLIENT_THINK_ALWAYS );
	}
}

void C_BeamSpotlight::RemoveBeam()
{
	if ( m_hBeam )
	{
		m_hBeam->Remove();
		m_hBeam = NULL;
	}
	m_pEndLight = NULL;
	m_flLastThink = 0.0f;
}

void C_BeamSpotlight::ClientThink()
{
	const float flNow = gpGlobals->curtime;
	if ( m_flLastThink > 0.0f )
	{
		m_flRotation = AngleNormalize( m_flRotation + m_flRotationSpeed * ( flNow - m_flLastThink ) );
	}
	m_flLastThink = flNow;

	QAngle angLight = GetAbsAngles();
	angLight[clamp( m_nRotationAxis, PITCH, ROLL )] += m_flRotation;
	Vector vDirection;
	AngleVectors( angLight, &vDirection );

	const Vector vStart = GetAbsOrigin();
	const float flMaxLength = MAX( 1.0f, m_flSpotlightMaxLength );
	const float flWidth = clamp( m_flSpotlightGoalWidth, 0.0f, MAX_BEAM_WIDTH );
	trace_t trace;
	UTIL_TraceLine( vStart, vStart + vDirection * ( 2.0f * flMaxLength ), MASK_SOLID_BRUSHONLY, this, COLLISION_GROUP_NONE, &trace );
	const float flLength = ( trace.endpos - vStart ).Length();
	const float flEndWidth = clamp( flWidth * flLength / flMaxLength, 0.0f, MAX_BEAM_WIDTH );

	if ( !m_hBeam )
	{
		// CBeam::BeamCreate() only constructs the object on the client. The result
		// is never in the client entity list, so a CHandle to it resolves to NULL
		// and the beam is neither drawn nor released. Register it ourselves.
		CBeam *pBeam = CREATE_ENTITY( CBeam, "beam" );
		if ( !pBeam || !pBeam->InitializeAsClientEntity( NULL, RENDER_GROUP_TRANSLUCENT_ENTITY ) )
		{
			if ( pBeam )
				pBeam->Release();
			return;
		}

		pBeam->BeamInit( "sprites/glow_test02.vmt", flWidth );
		pBeam->SetHaloTexture( m_nHaloSprite );
		pBeam->SetHaloScale( 60.0f );
		pBeam->SetBeamFlags( FBEAM_SHADEOUT | FBEAM_NOTILE );
		pBeam->SetBrightness( 64 );
		pBeam->PointsInit( vStart, trace.endpos );
		m_hBeam = pBeam;
	}
	else if ( m_hBeam->GetAbsStartPos() != vStart || m_hBeam->GetAbsEndPos() != trace.endpos )
	{
		m_hBeam->SetStartPos( vStart );
		m_hBeam->SetEndPos( trace.endpos );
		m_hBeam->RelinkBeam();
	}

	m_hBeam->SetColor( m_clrRender->r, m_clrRender->g, m_clrRender->b );
	m_hBeam->SetHDRColorScale( m_flHDRColorScale );
	m_hBeam->SetEndWidth( flEndWidth );
	m_hBeam->SetFadeLength( MIN( flLength, flMaxLength ) );

	const float flLightFade = clamp( 2.0f - flLength / flMaxLength, 0.0f, 1.0f );
	if ( m_bHasDynamicLight && flLightFade > 0 && flEndWidth > 0 )
	{
		if ( !m_pEndLight || m_pEndLight->key != entindex() || m_pEndLight->die < flNow )
			m_pEndLight = effects->CL_AllocDlight( entindex() );
		m_pEndLight->origin = trace.endpos + Vector( 0, 0, 5 );
		m_pEndLight->radius = 5.4f * flEndWidth;
		m_pEndLight->die = flNow + 0.05f;
		m_pEndLight->color.r = m_clrRender->r * flLightFade;
		m_pEndLight->color.g = m_clrRender->g * flLightFade;
		m_pEndLight->color.b = m_clrRender->b * flLightFade;
		m_pEndLight->color.exponent = 0;
	}
}
#endif
