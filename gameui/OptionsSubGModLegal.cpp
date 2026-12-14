//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: GMod Legal links page in Options dialog
//
//=============================================================================//

#include "OptionsSubGModLegal.h"
#include "EngineInterface.h"
#include "filesystem.h"
#include "icvar.h"
#include "vgui/ISystem.h"
#include "vgui_controls/Button.h"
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
	Panel *credits = FindChildByName( "ChromiumCredits" );
	Panel *guidelines = FindChildByName( "ServerGuidelines" );
	if ( credits && guidelines )
	{
		Button *project = new Button( this, "OpenGModProject", "Open gmod project", this, "OpenGModProject" );
		int x, y, wide, tall;
		credits->GetBounds( x, y, wide, tall );
		y += ( guidelines->GetYPos() - y ) / 2;
		// EditablePanel reapplies pin offsets even for fixed-size children.
		project->SetPinCorner( PIN_TOPLEFT, x, y );
		project->SetBounds( x, y, wide, tall );
		project->SetContentAlignment( Label::a_center );
#if defined( __ANDROID__ ) && !defined( USE_SDL )
		project->SetEnabled( false );
#endif
	}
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
	else if ( !Q_stricmp( command, "ChromiumCredits" ) || !Q_stricmp( command, "OpenGModProject" ) )
	{
		const bool project = !Q_stricmp( command, "OpenGModProject" );
		if ( g_pCVar && g_pCVar->FindCommand( "hl2sb_legal_browser" ) )
		{
			engine->ClientCmd_Unrestricted( project ? "hl2sb_legal_browser project\n" : "hl2sb_legal_browser credits\n" );
			return;
		}
		char path[MAX_PATH];
		if ( project )
			vgui::system()->ShellExecute( "open", "https://github.com/stephen-cusi/source-engine-mod" );
		else if ( GetChromiumCreditsFile( path, sizeof( path ) ) )
			vgui::system()->ShellExecute( "open", path );
		return;
	}

	if ( url )
		vgui::system()->ShellExecute( "open", url );

	BaseClass::OnCommand( command );
}
