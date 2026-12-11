//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: GMod Legal links page in Options dialog
//
//=============================================================================//

#include "OptionsSubGModLegal.h"
#include "filesystem.h"
#include "vgui/ISystem.h"
#include "vgui_controls/Controls.h"

// memdbgon must be the last include file in a .cpp file!!!
#include <tier0/memdbgon.h>

using namespace vgui;

static bool GetChromiumCreditsFile( char *path, int pathSize )
{
#if defined( __ANDROID__ )
	return false;
#else
	return g_pFullFileSystem->RelativePathToFullPath( "bin/chromium/CREDITS.html",
		"BASE_PATH", path, pathSize, FILTER_CULLPACK ) && g_pFullFileSystem->FileExists( path );
#endif
}

COptionsSubGModLegal::COptionsSubGModLegal( Panel *parent ) : PropertyPage( parent, "OptionsSubGModLegal" )
{
	LoadControlSettings( "Resource/OptionsSubGModLegal.res" );
	char path[MAX_PATH];
	SetControlEnabled( "ChromiumCredits", GetChromiumCreditsFile( path, sizeof( path ) ) );
}

COptionsSubGModLegal::~COptionsSubGModLegal()
{
}

void COptionsSubGModLegal::OnCommand( const char *command )
{
	const char *url = nullptr;
	if ( !Q_stricmp( command, "PrivacyPolicy" ) )
	{
		url = "https://facepunch.com/legal/privacy";
	}
	else if ( !Q_stricmp( command, "TermsOfService" ) )
	{
		url = "https://facepunch.com/legal/tos";
	}
	else if ( !Q_stricmp( command, "ServerGuidelines" ) )
	{
		url = "https://wiki.facepunch.com/gmod/server_operator_rules";
	}
	else if ( !Q_stricmp( command, "ModdingGuidelines" ) )
	{
		url = "https://facepunch.com/legal/modding";
	}
	else if ( !Q_stricmp( command, "ChromiumCredits" ) )
	{
		// The bundled credits are independent of the active in-game browser.
		char path[MAX_PATH];
		if ( GetChromiumCreditsFile( path, sizeof( path ) ) )
			vgui::system()->ShellExecute( "open", path );
	}

	if ( url )
		vgui::system()->ShellExecute( "open", url );

	BaseClass::OnCommand( command );
}
