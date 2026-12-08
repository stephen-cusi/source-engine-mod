//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: GMod Legal links page in Options dialog
//
//=============================================================================//

#include "OptionsSubGModLegal.h"
#include "EngineInterface.h"

// memdbgon must be the last include file in a .cpp file!!!
#include <tier0/memdbgon.h>

using namespace vgui;

COptionsSubGModLegal::COptionsSubGModLegal( Panel *parent ) : PropertyPage( parent, "OptionsSubGModLegal" )
{
	LoadControlSettings( "Resource/OptionsSubGModLegal.res" );
}

COptionsSubGModLegal::~COptionsSubGModLegal()
{
}

void COptionsSubGModLegal::OnCommand( const char *command )
{
	if ( !Q_stricmp( command, "PrivacyPolicy" ) )
	{
		engine->ClientCmd_Unrestricted( "gmod_privacy" );
	}
	else if ( !Q_stricmp( command, "TermsOfService" ) )
	{
		engine->ClientCmd_Unrestricted( "gmod_tos" );
	}
	else if ( !Q_stricmp( command, "ServerGuidelines" ) )
	{
		engine->ClientCmd_Unrestricted( "gmod_servers" );
	}
	else if ( !Q_stricmp( command, "ModdingGuidelines" ) )
	{
		engine->ClientCmd_Unrestricted( "gmod_modding" );
	}
	else if ( !Q_stricmp( command, "ChromiumCredits" ) )
	{
		engine->ClientCmd_Unrestricted( "cef_credits" );
	}

	BaseClass::OnCommand( command );
}
