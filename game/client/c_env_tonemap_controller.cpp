//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
//=============================================================================
#include "cbase.h"
#if defined( LUA_SDK )
#include "c_baseplayer.h"
#include "c_env_tonemap_controller.h"
#endif

extern bool g_bUseCustomAutoExposureMin;
extern bool g_bUseCustomAutoExposureMax;
extern bool g_bUseCustomBloomScale;
extern float g_flCustomAutoExposureMin;
extern float g_flCustomAutoExposureMax;
extern float g_flCustomBloomScale;
extern float g_flCustomBloomScaleMinimum;

#if !defined( LUA_SDK )
EHANDLE g_hTonemapControllerInUse = NULL;
#endif

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
class C_EnvTonemapController : public C_BaseEntity
{
	DECLARE_CLASS( C_EnvTonemapController, C_BaseEntity );
public:
	DECLARE_CLIENTCLASS();

	C_EnvTonemapController();
#if defined( LUA_SDK )
	friend OPGMTonemapSettings OPGM_GetLocalTonemapSettings();
#else
	~C_EnvTonemapController();
	virtual void	OnDataChanged( DataUpdateType_t updateType );
#endif

private:
	bool m_bUseCustomAutoExposureMin;
	bool m_bUseCustomAutoExposureMax;
	bool m_bUseCustomBloomScale;
	float m_flCustomAutoExposureMin;
	float m_flCustomAutoExposureMax;
	float m_flCustomBloomScale;
	float m_flCustomBloomScaleMinimum;
private:
	C_EnvTonemapController( const C_EnvTonemapController & );
};

IMPLEMENT_CLIENTCLASS_DT( C_EnvTonemapController, DT_EnvTonemapController, CEnvTonemapController )
	RecvPropInt( RECVINFO(m_bUseCustomAutoExposureMin) ),
	RecvPropInt( RECVINFO(m_bUseCustomAutoExposureMax) ),
	RecvPropInt( RECVINFO(m_bUseCustomBloomScale) ),
	RecvPropFloat( RECVINFO(m_flCustomAutoExposureMin) ),
	RecvPropFloat( RECVINFO(m_flCustomAutoExposureMax) ),
	RecvPropFloat( RECVINFO(m_flCustomBloomScale) ),
	RecvPropFloat( RECVINFO(m_flCustomBloomScaleMinimum) ),
END_RECV_TABLE()

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
C_EnvTonemapController::C_EnvTonemapController( void )
{
	m_bUseCustomAutoExposureMin = false;
	m_bUseCustomAutoExposureMax = false;
	m_bUseCustomBloomScale = false;
	m_flCustomAutoExposureMin = 0;
	m_flCustomAutoExposureMax = 0;
	m_flCustomBloomScale = 0.0f;
	m_flCustomBloomScaleMinimum = 0.0f;
}

#if defined( LUA_SDK )
OPGMTonemapSettings OPGM_GetLocalTonemapSettings()
{
	OPGMTonemapSettings settings = {};
	C_BasePlayer *pPlayer = C_BasePlayer::GetLocalPlayer();
	if ( !pPlayer || pPlayer->IsMarkedForDeletion() )
		return settings;

	C_EnvTonemapController *pController = dynamic_cast<C_EnvTonemapController *>( pPlayer->GetTonemapController() );
	if ( !pController || pController->IsMarkedForDeletion() )
		return settings;

	settings.useCustomAutoExposureMin = pController->m_bUseCustomAutoExposureMin;
	settings.useCustomAutoExposureMax = pController->m_bUseCustomAutoExposureMax;
	settings.useCustomBloomScale = pController->m_bUseCustomBloomScale;
	settings.autoExposureMin = pController->m_flCustomAutoExposureMin;
	settings.autoExposureMax = pController->m_flCustomAutoExposureMax;
	settings.bloomScale = pController->m_flCustomBloomScale;
	settings.bloomScaleMinimum = pController->m_flCustomBloomScaleMinimum;
	return settings;
}

void OPGMTonemapSettings::Apply() const
{
	g_bUseCustomAutoExposureMin = useCustomAutoExposureMin;
	g_bUseCustomAutoExposureMax = useCustomAutoExposureMax;
	g_bUseCustomBloomScale = useCustomBloomScale;
	g_flCustomAutoExposureMin = autoExposureMin;
	g_flCustomAutoExposureMax = autoExposureMax;
	g_flCustomBloomScale = bloomScale;
	g_flCustomBloomScaleMinimum = bloomScaleMinimum;
}
#else
//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
C_EnvTonemapController::~C_EnvTonemapController( void )
{
	if ( g_hTonemapControllerInUse == this )
	{
		g_bUseCustomAutoExposureMin = false;
		g_bUseCustomAutoExposureMax = false;
		g_bUseCustomBloomScale = false;
	}
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void C_EnvTonemapController::OnDataChanged( DataUpdateType_t updateType )
{
	BaseClass::OnDataChanged(updateType);

	g_bUseCustomAutoExposureMin = m_bUseCustomAutoExposureMin;
	g_bUseCustomAutoExposureMax = m_bUseCustomAutoExposureMax;
	g_bUseCustomBloomScale = m_bUseCustomBloomScale;
	g_flCustomAutoExposureMin = m_flCustomAutoExposureMin;
	g_flCustomAutoExposureMax = m_flCustomAutoExposureMax;
	g_flCustomBloomScale = m_flCustomBloomScale;
	g_flCustomBloomScaleMinimum = m_flCustomBloomScaleMinimum;

	g_hTonemapControllerInUse = this;
}
#endif

