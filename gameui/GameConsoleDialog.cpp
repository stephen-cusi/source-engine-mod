//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
// $NoKeywords: $
//===========================================================================//

#if defined( WIN32 ) && !defined( _X360 )
#include <windows.h>
#endif

#include "GameConsoleDialog.h"
#include "GameUI_Interface.h"
#include "KeyValues.h"
#include "vgui/IInput.h"
#include "vgui/IScheme.h"
#include "vgui/ISurface.h"
#include "vgui/KeyCode.h"
#include "vgui_controls/Button.h"
#include "vgui_controls/CheckButton.h"
#include "vgui_controls/MenuButton.h"
#include "vgui_controls/TextEntry.h"
#include "LoadingDialog.h"
#include "IGameUIFuncs.h"
#include "tier0/icommandline.h"
#include "tier1/convar.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

using namespace vgui;

namespace
{
enum ConsoleToolGroup
{
	ConsoleDiagnostics,
	ConsoleRendering,
	ConsoleInspectors,
	ConsoleReports,
	ConsoleToolGroupCount
};

enum ConsoleToolMode
{
	RunCommand,
	ToggleVariable,
	SetVariable
};

struct ConsoleTool
{
	ConsoleToolGroup group;
	const char *label;
	const char *name;
	ConsoleToolMode mode;
	int value;
};

const ConsoleTool kConsoleTools[] =
{
	{ ConsoleDiagnostics, "Developer messages", "developer", ToggleVariable, 1 },
	{ ConsoleDiagnostics, "Verbose developer messages and map I/O", "developer", ToggleVariable, 2 },
	{ ConsoleDiagnostics, "Active sounds (cheats)", "snd_show", ToggleVariable, 1 },
	{ ConsoleDiagnostics, "Sound playback log (cheats)", "snd_showstart", ToggleVariable, 1 },
	{ ConsoleDiagnostics, "Detailed network graph", "net_graph", ToggleVariable, 4 },
	{ ConsoleDiagnostics, "Player position and velocity", "cl_showpos", ToggleVariable, 1 },
	{ ConsoleDiagnostics, "Prediction errors", "cl_showerror", ToggleVariable, 2 },
	{ ConsoleDiagnostics, "Server cheats", "sv_cheats", ToggleVariable, 1 },
	{ ConsoleRendering, "Particle bounds (cheats)", "cl_particle_show_bbox", ToggleVariable, 1 },
	{ ConsoleRendering, "Collision models (cheats)", "vcollide_wireframe", ToggleVariable, 1 },
	{ ConsoleRendering, "Model light origins (cheats)", "r_drawmodellightorigin", ToggleVariable, 1 },
	{ ConsoleRendering, "GUI layout", "vgui_visualizelayout", ToggleVariable, 1 },
	{ ConsoleRendering, "Bullet impacts", "sv_showimpacts", ToggleVariable, 1 },
	{ ConsoleRendering, "Client hitboxes (cheats)", "cl_showhitboxes", ToggleVariable, 1 },
	{ ConsoleInspectors, "Color correction", "colorcorrectionui", RunCommand, 0 },
	{ ConsoleInspectors, "Fog controls", "fogui", RunCommand, 0 },
	{ ConsoleInspectors, "Texture list", "mat_texture_list", SetVariable, 1 },
	{ ConsoleInspectors, "Derma icon browser", "derma_icon_browser", RunCommand, 0 },
	{ ConsoleReports, "Used materials", "mat_dumpmaterials", RunCommand, 0 },
	{ ConsoleReports, "Used textures", "mat_dumptextures", RunCommand, 0 },
	{ ConsoleReports, "Used models", "listmodels", RunCommand, 0 },
	{ ConsoleReports, "String table usage", "dumpstringtables_new", RunCommand, 0 },
	{ ConsoleReports, "Entity classes on this map", "report_entities", RunCommand, 0 },
};

const char *const kConsoleToolGroups[] =
{
	"Diagnostics", "Rendering overlays", "Inspectors", "Print reports",
};

class CConsoleToolsButton : public MenuButton
{
public:
	explicit CConsoleToolsButton( Panel *parent )
		: MenuButton( parent, "ConsoleTools", "Developer tools" )
	{
		Menu *menu = new Menu( this, "ConsoleToolsMenu" );
		SetMenu( menu );
		for ( int group = 0; group < ConsoleToolGroupCount; ++group )
		{
			m_pGroups[group] = new Menu( menu, kConsoleToolGroups[group] );
			menu->AddCascadingMenuItem( kConsoleToolGroups[group], parent, m_pGroups[group] );
		}

		for ( int i = 0; i < ARRAYSIZE( kConsoleTools ); ++i )
		{
			const ConsoleTool &tool = kConsoleTools[i];
			Menu *group = m_pGroups[tool.group];
			KeyValues *message = new KeyValues( "ConsoleTool", "tool", i );
			m_ItemIds[i] = tool.mode == ToggleVariable
				? group->AddCheckableMenuItem( tool.label, message, parent )
				: group->AddMenuItem( tool.label, message, parent );
		}
	}

	void OnShowMenu( Menu * ) OVERRIDE
	{
		for ( int i = 0; i < ARRAYSIZE( kConsoleTools ); ++i )
		{
			const ConsoleTool &tool = kConsoleTools[i];
			Menu *group = m_pGroups[tool.group];
			if ( tool.mode == RunCommand )
			{
				group->SetItemEnabled( m_ItemIds[i], g_pCVar->FindCommand( tool.name ) != NULL );
			}
			else
			{
				ConVarRef var( tool.name, true );
				group->SetItemEnabled( m_ItemIds[i], var.IsValid() );
				if ( tool.mode == ToggleVariable )
					group->SetMenuItemChecked( m_ItemIds[i], var.IsValid() && var.GetInt() == tool.value );
			}
		}
	}

private:
	Menu *m_pGroups[ConsoleToolGroupCount];
	int m_ItemIds[ARRAYSIZE( kConsoleTools )];
};

bool IsSteamLoginCommand( const char *command )
{
	while ( V_isspace( *command ) )
		++command;

	const char name[] = "loginsteam";
	if ( V_strnicmp( command, name, sizeof( name ) - 1 ) != 0 )
		return false;
	command += sizeof( name ) - 1;

	while ( V_isspace( *command ) )
		++command;
	return !*command;
}

#if defined( WIN32 ) && !defined( _X360 )
struct SteamLoginProcess
{
	HANDLE handle = NULL;
	~SteamLoginProcess()
	{
		if ( handle )
			CloseHandle( handle );
	}
};
#endif

void StartSteamLogin()
{
#if defined( WIN32 ) && !defined( _X360 )
	static SteamLoginProcess login;
	if ( login.handle )
	{
		if ( WaitForSingleObject( login.handle, 0 ) == WAIT_TIMEOUT )
		{
			Msg( "Steam sign-in is already open. Finish or close the existing login.\n" );
			return;
		}
		CloseHandle( login.handle );
		login.handle = NULL;
	}

	const DWORD processID = GetCurrentProcessId();
	const HWND window = GetForegroundWindow();
	DWORD windowProcessID = 0;
	GetWindowThreadProcessId( window, &windowProcessID );
	if ( windowProcessID != processID )
	{
		Msg( "Switch to the game window before starting Steam sign-in.\n" );
		return;
	}

	char gameRoot[MAX_PATH];
	V_strncpy( gameRoot, engine->GetGameDirectory(), sizeof( gameRoot ) );
	V_StripTrailingSlash( gameRoot );
	const char *modFolder = V_UnqualifiedFileName( gameRoot );
	const bool isHL2SB = !V_stricmp( modFolder, "hl2sb" );
	if ( ( !isHL2SB && V_stricmp( modFolder, "garrysmod" ) ) || !V_IsAbsolutePath( gameRoot ) ||
		 !V_StripLastDir( gameRoot, sizeof( gameRoot ) ) )
	{
		Msg( "Open the Steam sign-in tool from the game installation directory.\n" );
		return;
	}

	wchar_t root[MAX_PATH];
	wchar_t helper[MAX_PATH];
	wchar_t shell[MAX_PATH];
	const UINT systemDirLength = GetSystemDirectoryW( shell, ARRAYSIZE( shell ) );
	if ( !V_UTF8ToUnicode( gameRoot, root, sizeof( root ) ) ||
		 swprintf_s( helper, ARRAYSIZE( helper ), L"%ls\\Steam Login.cmd", root ) < 0 ||
		 GetFileAttributesW( helper ) == INVALID_FILE_ATTRIBUTES ||
		 !systemDirLength || systemDirLength + ARRAYSIZE( L"\\cmd.exe" ) > ARRAYSIZE( shell ) )
	{
		Msg( "Steam Login.cmd could not be found or started from the game installation.\n" );
		return;
	}
	wcscat_s( shell, ARRAYSIZE( shell ), L"\\cmd.exe" );

	// Only fixed commands and native window identifiers are passed to the shell.
	// The game directory is supplied separately as the child working directory.
	wchar_t commandLine[256];
	swprintf_s( commandLine, ARRAYSIZE( commandLine ),
		L"cmd.exe /d /v:off /s /c \"set HL2SB_STEAM_GAME_PID=%lu&set HL2SB_STEAM_GAME_WINDOW=%llu&set HL2SB_STEAM_MOD_HL2SB=%ls&\".\\Steam Login.cmd\"\"",
		processID, static_cast<unsigned long long>( reinterpret_cast< uintptr_t >( window ) ), isHL2SB ? L"1" : L"" );
	STARTUPINFOW startup = {};
	startup.cb = sizeof( startup );
	PROCESS_INFORMATION process = {};
	if ( !CreateProcessW( shell, commandLine, NULL, NULL, FALSE, CREATE_NEW_CONSOLE, NULL, root, &startup, &process ) )
	{
		Warning( "Could not start Steam sign-in (Windows error %lu).\n", GetLastError() );
		return;
	}
	CloseHandle( process.hThread );
	login.handle = process.hProcess;
#else
	Msg( "Open the standalone Steam sign-in tool from the game installation directory.\n" );
#endif
}
}

CON_COMMAND( loginsteam, "Open browser-based Steam sign-in by entering this command directly in the game console." )
{
	Msg( "Enter loginsteam by itself directly in the game console to open Steam sign-in.\n" );
}


//-----------------------------------------------------------------------------
// Purpose: Constructor
//-----------------------------------------------------------------------------
CGameConsoleDialog::CGameConsoleDialog() : BaseClass( NULL, "GameConsole", false )
{
	m_pClearOutput = new Button( this, "ConsoleClearOutput", "Clear output" );
	m_pClearOutput->SetCommand( "ClearConsoleOutput" );
	m_pClearOutput->AddActionSignalTarget( this );
	m_pTools = new CConsoleToolsButton( this );

	m_pExclude = new CheckButton( this, "ConsoleExclude", "Hide matching output" );
	m_pExclude->AddActionSignalTarget( this );
	m_pExclusionText = new TextEntry( this, "ConsoleExclusionText" );
	m_pExclusionText->SetAllowNonAsciiCharacters( true );
	m_pExclusionText->SetMaximumCharCount( 255 );
	m_pExclusionText->AddActionSignalTarget( this );

	if ( NeedProportional() )
		SetProportional( true );
	AddActionSignalTarget( this );
}

void CGameConsoleDialog::Activate()
{
	ConVarRef filterText( "con_filter_text_out", true );
	ConVarRef filterMode( "con_filter_enable", true );
	if ( filterText.IsValid() && filterMode.IsValid() )
	{
		m_pExclusionText->RemoveActionSignalTarget( this );
		m_pExclude->RemoveActionSignalTarget( this );
		m_pExclusionText->SetText( filterText.GetString() );
		m_pExclude->SetSelected( filterMode.GetInt() > 0 );
		m_pExclusionText->AddActionSignalTarget( this );
		m_pExclude->AddActionSignalTarget( this );
	}
	BaseClass::Activate();
}

void CGameConsoleDialog::PerformLayout()
{
	BaseClass::PerformLayout();

	int x, y, width, height;
	GetClientArea( x, y, width, height );
	const auto Scale = [this]( int value )
	{
		return IsProportional() ? scheme()->GetProportionalScaledValueEx( GetScheme(), value ) : value;
	};
	const int inset = Scale( 8 );
	const int gap = Scale( 5 );
	const int row = Scale( 22 );
	const int clearWidth = Scale( 82 );
	const int toolsWidth = Scale( 96 );
	const int checkWidth = Scale( 132 );
	const int left = x + inset;
	const int right = x + width - inset;
	const int top = y + gap;
	m_pClearOutput->SetBounds( left, top, clearWidth, row );
	m_pTools->SetBounds( left + clearWidth + gap, top, toolsWidth, row );

	int filterX = m_pTools->GetWide() + left + clearWidth + 2 * gap;
	int filterY = top;
	if ( right - filterX < checkWidth + gap + Scale( 55 ) )
	{
		filterX = left;
		filterY += row + gap;
	}
	m_pExclude->SetBounds( filterX, filterY, checkWidth, row );
	const int textX = filterX + checkWidth + gap;
	m_pExclusionText->SetBounds( textX, filterY, MAX( 1, right - textX ), row );

	const int contentY = filterY + row;
	m_pConsolePanel->SetBounds( x, contentY, width, MAX( 1, y + height - contentY ) );
}

void CGameConsoleDialog::OnConsoleTool( int which )
{
	if ( which < 0 || which >= ARRAYSIZE( kConsoleTools ) )
		return;

	const ConsoleTool &tool = kConsoleTools[which];
	if ( tool.mode == RunCommand )
	{
		engine->ClientCmd_Unrestricted( tool.name );
		return;
	}

	char command[128];
	if ( tool.mode == ToggleVariable )
		V_snprintf( command, sizeof( command ), "toggle %s %d 0", tool.name, tool.value );
	else
		V_snprintf( command, sizeof( command ), "%s %d", tool.name, tool.value );
	engine->ClientCmd_Unrestricted( command );
}

void CGameConsoleDialog::OnFilterTextChanged( Panel *panel )
{
	if ( panel != m_pExclusionText )
		return;

	ConVarRef filterText( "con_filter_text_out", true );
	if ( !filterText.IsValid() )
		return;

	char text[256];
	m_pExclusionText->GetText( text, sizeof( text ) );
	filterText.SetValue( text );
	m_pExclude->SetSelected( text[0] != '\0' );
}

void CGameConsoleDialog::OnFilterChecked( int state )
{
	ConVarRef filterMode( "con_filter_enable", true );
	if ( filterMode.IsValid() )
		filterMode.SetValue( state ? 1 : 0 );
}

//-----------------------------------------------------------------------------
// Purpose: generic vgui command handler
//-----------------------------------------------------------------------------
void CGameConsoleDialog::OnCommand(const char *command)
{
	if ( !Q_stricmp( command, "ClearConsoleOutput" ) )
	{
		engine->ClientCmd_Unrestricted( "clear" );
		m_pConsolePanel->TextEntryRequestFocus();
		return;
	}

	if ( !Q_stricmp( command, "Close" ) )
	{
		if ( GameUI().IsInBackgroundLevel() )
		{
			// Tell the engine we've hid the console, so that it unpauses the game
			// even though we're still sitting at the menu.
			engine->ClientCmd_Unrestricted( "unpause" );
		}
	}

	BaseClass::OnCommand(command);
}


//-----------------------------------------------------------------------------
// HACK: Allow F key bindings to operate even when typing in the text entry field
//-----------------------------------------------------------------------------
void CGameConsoleDialog::OnKeyCodeTyped(KeyCode code)
{
	BaseClass::OnKeyCodeTyped(code);

	// check for processing
	if ( m_pConsolePanel->TextEntryHasFocus() )
	{
		// HACK: Allow F key bindings to operate even here
		if ( code >= KEY_F1 && code <= KEY_F12 )
		{
			// See if there is a binding for the FKey
			const char *binding = gameuifuncs->GetBindingForButtonCode( code );
			if ( binding && binding[0] )
			{
				// submit the entry as a console commmand
				char szCommand[256];
				Q_strncpy( szCommand, binding, sizeof( szCommand ) );
				engine->ClientCmd_Unrestricted( szCommand );
			}
		}
	}
}


//-----------------------------------------------------------------------------
// Submits a command
//-----------------------------------------------------------------------------
void CGameConsoleDialog::OnCommandSubmitted( const char *pCommand )
{
	// Keep browser launching outside the command buffer shared with scripts and servers.
	if ( pCommand && IsSteamLoginCommand( pCommand ) )
	{
		StartSteamLogin();
		return;
	}
	engine->ClientCmd_Unrestricted( pCommand );
}


//-----------------------------------------------------------------------------
// Submits a command
//-----------------------------------------------------------------------------
void CGameConsoleDialog::OnClosedByHittingTilde()
{
	if ( !LoadingDialog() )
	{
		GameUI().HideGameUI();
	}
	else
	{
		vgui::surface()->RestrictPaintToSinglePanel( LoadingDialog()->GetVPanel() );
	}
}
