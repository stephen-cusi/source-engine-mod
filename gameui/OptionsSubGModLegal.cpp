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
	const bool hasCredits = ( g_pCVar && g_pCVar->FindCommand( "cef_credits" ) ) ||
		GetChromiumCreditsFile( path, sizeof( path ) );
	SetControlEnabled( "ChromiumCredits", hasCredits );
}

COptionsSubGModLegal::~COptionsSubGModLegal()
{
}

void COptionsSubGModLegal::OnCommand( const char *command )
{
	struct LegalCommandMap
	{
		const char *buttonCmd;
		const char *conCmd;
		const char *fallbackUrl;
	};
	static const LegalCommandMap kLegalMap[] = {
		{ "PrivacyPolicy", "gmod_privacy", "https://facepunch.com/legal/privacy" },
		{ "TermsOfService", "gmod_tos", "https://facepunch.com/legal/tos" },
		{ "ServerGuidelines", "gmod_servers", "https://wiki.facepunch.com/gmod/server_operator_rules" },
		{ "ModdingGuidelines", "gmod_modding", "https://facepunch.com/legal/modding" },
	};

	for ( size_t i = 0; i < ARRAYSIZE( kLegalMap ); ++i )
	{
		if ( !Q_stricmp( command, kLegalMap[i].buttonCmd ) )
		{
			if ( g_pCVar && g_pCVar->FindCommand( kLegalMap[i].conCmd ) )
			{
				char cmdLine[64];
				Q_snprintf( cmdLine, sizeof( cmdLine ), "%s\n", kLegalMap[i].conCmd );
				engine->ClientCmd_Unrestricted( cmdLine );
				return;
			}
			vgui::system()->ShellExecute( "open", kLegalMap[i].fallbackUrl );
			return;
		}
	}

	if ( !Q_stricmp( command, "ChromiumCredits" ) )
	{
		if ( g_pCVar && g_pCVar->FindCommand( "cef_credits" ) )
		{
			engine->ClientCmd_Unrestricted( "cef_credits\n" );
			return;
		}
		if ( g_pCVar && g_pCVar->FindCommand( "hl2sb_legal_browser" ) )
		{
			engine->ClientCmd_Unrestricted( "hl2sb_legal_browser credits\n" );
			return;
		}
		char path[MAX_PATH];
		if ( GetChromiumCreditsFile( path, sizeof( path ) ) )
			vgui::system()->ShellExecute( "open", path );
		return;
	}

	if ( !Q_stricmp( command, "OpenGModProject" ) )
	{
		if ( g_pCVar && g_pCVar->FindCommand( "hl2sb_legal_browser" ) )
		{
			engine->ClientCmd_Unrestricted( "hl2sb_legal_browser project\n" );
			return;
		}
		vgui::system()->ShellExecute( "open", "https://github.com/stephen-cusi/source-engine-mod" );
		return;
	}

	BaseClass::OnCommand( command );
}
