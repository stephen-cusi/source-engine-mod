//========== Copyleft © 2011, Team Sandbox, Some rights reserved. ===========//
//
// Purpose:
//
//===========================================================================//

#include "cbase.h"
#include "filesystem.h"
#include "luamanager.h"
#include "mountaddons.h"
#include "hl2sb_addonlist.h"
#include "hl2sb_gma.h"
#include "filesystem/ihl2sblocaladdondiagnostics.h"
#include "tier0/icommandline.h"
#include "tier1/KeyValues.h"
#include "tier1/checksum_md5.h"
#include "tier1/utlbuffer.h"
#ifdef CLIENT_DLL
#include "vgui_int.h"
#include "tier3/tier3.h"
#include "vgui/IInput.h"
#include "vgui/ILocalize.h"
#include "vgui/ISurface.h"
#include "vgui/ISystem.h"
#include "vgui_controls/Button.h"
#include "vgui_controls/CheckButton.h"
#include "vgui_controls/ComboBox.h"
#include "vgui_controls/DirectorySelectDialog.h"
#include "vgui_controls/FileOpenDialog.h"
#include "vgui_controls/Frame.h"
#include "vgui_controls/ListPanel.h"
#include "vgui_controls/Menu.h"
#include "vgui_controls/MenuButton.h"
#include "vgui_controls/MessageBox.h"
#include "vgui_controls/QueryBox.h"
#include "vgui_controls/RichText.h"
#include "vgui_controls/TextEntry.h"
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <time.h>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#include <shobjidl.h>
#include <winioctl.h>
#undef ShellExecute
#undef PostMessage
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#endif

// memdbgon must be the last include file in a .cpp file!!!
extern ConVar hl2sb_dev_msgs;

#include "tier0/memdbgon.h"

//-----------------------------------------------------------------------------
// HL2SB: the addon enable/disable list.
//
// The main menu's Addons dialog (lua/gameui/addonsdialog.lua) writes
// <gamedir>/addons_disabled.txt: one addon folder name per line, case
// insensitive, '#' comments and blank lines ignored.  An addon named there is
// NOT MOUNTED, and that is what "disabled" means for the Lua side -- every
// loader reaches addon content through the mounted search paths, so an
// unmounted addon is absent from the game search paths. Each realm checks
// the file's modification time because the main menu can change it.
//-----------------------------------------------------------------------------
static bool s_bDisabledAddonsLoaded = false;
static CUtlVector< CUtlString > s_DisabledAddons;
// HL2SB (2026-09-28): mtime of the list file at the last read, for the
// staleness check below.
static time_t s_nDisabledAddonsFileTime = 0;
static const char kWorkshopDisabledFile[] = "cfg/addonnomount.txt";
static const char kWorkshopDisabledRoot[] = "addonnomount";
static CUtlVector< CUtlString > s_DisabledWorkshopAddons;
static bool s_WorkshopDisabledLoaded = false;
static bool s_WorkshopDisabledValid = true;
static time_t s_WorkshopDisabledFileTime;

extern bool HL2SB_IsGarrysModGameDirectory();

static void HL2SB_AddonsPath( const char *relativePath, char *path, int pathSize )
{
	char gamePath[MAX_PATH] = "";
#ifdef CLIENT_DLL
	const char *gameDirectory = engine->GetGameDirectory();
	if ( gameDirectory )
		V_strncpy( gamePath, gameDirectory, sizeof( gamePath ) );
#else
	engine->GetGameDir( gamePath, sizeof( gamePath ) );
#endif
	path[0] = '\0';
	if ( gamePath[0] )
		V_ComposeFileName( gamePath, relativePath, path, pathSize );
}

// The archive and loose-addon diagnostics use paths relative to the active
// game root. Absolute paths outside it are never shown as local addon problems.
bool HL2SB_LocalGameRelativePath( const char *absolute, char *relative, size_t capacity )
{
	char root[MAX_PATH];
	HL2SB_AddonsPath( "", root, sizeof( root ) );
	if ( !absolute || !V_IsAbsolutePath( absolute ) || !root[0] )
		return false;
	V_FixSlashes( root, '/' );
	V_StripTrailingSlash( root );
	char path[MAX_PATH];
	if ( V_strlen( absolute ) >= sizeof( path ) )
		return false;
	V_strncpy( path, absolute, sizeof( path ) );
	V_FixSlashes( path, '/' );
	const size_t rootLength = V_strlen( root );
#ifdef _WIN32
	const bool sameRoot = !V_strnicmp( path, root, rootLength );
#else
	const bool sameRoot = !V_strncmp( path, root, rootLength );
#endif
	if ( !sameRoot || path[rootLength] != '/' || !path[rootLength + 1] )
		return false;
	V_strncpy( relative, path + rootLength + 1, capacity );
	return true;
}

#ifdef CLIENT_DLL
static IHL2SBLocalAddonDiagnostics *s_LocalAddonDiagnostics;
static bool s_ScanLocalConflicts;
static bool s_ScanBrokenLinks;
static bool s_CheckReadonlyFiles;
static std::map<std::string, std::string> s_ReportedLocalConflicts;
static std::set<std::string> s_ReportedBrokenLinks;

struct HL2SBBrokenAddonLink
{
	std::string path;
	std::string name;
	std::string target;
	std::string title;
	bool isWorkshop;
};

static void CollectBrokenAddonLinks( std::vector<HL2SBBrokenAddonLink> &out );

void HL2SB_LocalAddonDiagnosticsConnect( CreateInterfaceFn factory )
{
	s_LocalAddonDiagnostics = factory ? static_cast<IHL2SBLocalAddonDiagnostics *>(
		factory( HL2SB_LOCAL_ADDON_DIAGNOSTICS_VERSION, NULL ) ) : NULL;
	s_ScanLocalConflicts = s_ScanBrokenLinks = s_CheckReadonlyFiles = factory != NULL;
	s_ReportedLocalConflicts.clear();
	s_ReportedBrokenLinks.clear();
}

// The existing markup consumer interprets angle brackets and line breaks.
static void SanitizeProblemText( char *text )
{
	for ( char *p = text; *p; ++p )
		if ( *p == '<' || *p == '>' || *p == '\r' || *p == '\n' )
			*p = '?';
}

struct ReadonlyPath
{
	const char *path;
	const char *effect;
};

static const ReadonlyPath s_ReadonlyPaths[] = {
	{ "cfg/config.cfg", "User settings will not save!" },
	{ "cfg/client.vdf", "Client settings will not save!" },
	{ "cfg/server.vdf", "Server settings will not save!" },
	{ "cfg/mountdepots.txt", "Mounted game settings will not save!" },
	{ kWorkshopDisabledFile, "Disabled status of Workshop Addons will not save!" },
	{ "addons_disabled.txt", "Addon enable and disable settings will not save!" },
	{ "settings/addonpresets.txt", "Addon presets will not save!" },
	{ "cl.db", "Client data will not save!" },
	{ "sv.db", "Server data will not save!" },
	{ "mn.db", "Menu data will not save!" },
};

static void ReportReadonlyFile( lua_State *menu, const char *relative )
{
	const char *effect = "Changes to this file will not save!";
	for ( const ReadonlyPath &item : s_ReadonlyPaths )
		if ( !V_stricmp( relative, item.path ) )
		{
			effect = item.effect;
			break;
		}
	char text[MAX_PATH + 128];
	V_snprintf( text, sizeof( text ), "'%s' is not writable! %s", relative, effect );
	SanitizeProblemText( text );
	lua_getglobal( menu, "FireProblemFromEngine" );
	if ( !lua_isfunction( menu, -1 ) )
	{
		lua_pop( menu, 1 );
		return;
	}
	lua_pushliteral( menu, "readonly_file" );
	lua_pushinteger( menu, 1 );
	lua_pushstring( menu, text );
	luasrc_pcall( menu, 3, 0, 0 );
}

static void ReportMenuAddonProblem( lua_State *menu, const char *id, const char *text, int severity )
{
	lua_getglobal( menu, "FireProblem" );
	if ( !lua_isfunction( menu, -1 ) )
	{
		lua_pop( menu, 1 );
		return;
	}
	lua_createtable( menu, 0, 4 );
	lua_pushstring( menu, id ); lua_setfield( menu, -2, "id" );
	lua_pushstring( menu, text ); lua_setfield( menu, -2, "text" );
	lua_pushliteral( menu, "addons" ); lua_setfield( menu, -2, "type" );
	lua_pushinteger( menu, severity ); lua_setfield( menu, -2, "severity" );
	luasrc_pcall( menu, 1, 0, 0 );
}

using LocalAddonPair = std::pair<std::string, std::string>;
using LocalAddonConflicts = std::map<LocalAddonPair, std::set<std::string>>;

static void CollectLocalAddonConflict( const char *addon, const char *previous, const char *path, void *context )
{
	auto &conflicts = *static_cast<LocalAddonConflicts *>( context );
	LocalAddonPair pair( addon, previous );
	if ( pair.second < pair.first )
		pair = LocalAddonPair( previous, addon );
	conflicts[pair].insert( path );
}

static std::string FormatLocalAddonConflict( lua_State *menu, const std::string &first, const std::string &second, const std::string &paths )
{
	const int top = lua_gettop( menu );
	lua_getglobal( menu, "string" );
	if ( lua_istable( menu, -1 ) )
		lua_getfield( menu, -1, "format" );
	else
		lua_pushnil( menu );
	lua_getglobal( menu, "language" );
	if ( lua_istable( menu, -1 ) )
		lua_getfield( menu, -1, "GetPhrase" );
	else
		lua_pushnil( menu );
	lua_remove( menu, -2 );
	lua_pushliteral( menu, "problem.addon_conflict" );
	std::string text;
	if ( lua_isfunction( menu, top + 2 ) && lua_isfunction( menu, top + 3 ) &&
		!luasrc_pcall( menu, 1, 1, 0 ) && lua_isstring( menu, -1 ) &&
		V_strcmp( lua_tostring( menu, -1 ), "problem.addon_conflict" ) )
	{
		// The bundled localization files preserve escaped line breaks in this phrase.
		std::string format = lua_tostring( menu, -1 );
		for ( size_t offset = 0; ( offset = format.find( "\\n", offset ) ) != std::string::npos; ++offset )
			format.replace( offset, 2, "\n" );
		lua_pop( menu, 1 );
		lua_pushstring( menu, format.c_str() );
		lua_pushstring( menu, first.c_str() );
		lua_pushstring( menu, second.c_str() );
		lua_pushstring( menu, paths.c_str() );
		if ( !luasrc_pcall( menu, 4, 1, 0 ) && lua_isstring( menu, -1 ) )
			text = lua_tostring( menu, -1 );
	}
	lua_settop( menu, top );
	if ( text.empty() )
		text = "Local addons '" + first + "' and '" + second + "' both contain the following Lua files:\n\n" + paths;
	return text;
}

static void ReportLocalAddonConflicts( lua_State *menu, const LocalAddonConflicts &conflicts )
{
	std::map<std::string, std::string> current;
	for ( const auto &conflict : conflicts )
	{
		std::string first = conflict.first.first;
		std::string second = conflict.first.second;
		SanitizeProblemText( &first[0] );
		SanitizeProblemText( &second[0] );
		std::string paths;
		for ( std::string path : conflict.second )
		{
			SanitizeProblemText( &path[0] );
			paths += path + "\n";
		}
		const std::string id = "hl2sb_local_addon_conflict:" + std::to_string( conflict.first.first.size() ) +
			":" + conflict.first.first + conflict.first.second;
		const std::string text = FormatLocalAddonConflict( menu, first, second, paths );
		// The stock workshop-conflict callback calls Steam for both IDs.
		// Local conflicts go straight to the same Problems panel.
		const auto previous = s_ReportedLocalConflicts.find( id );
		if ( previous == s_ReportedLocalConflicts.end() || previous->second != text )
			ReportMenuAddonProblem( menu, id.c_str(), text.c_str(), 0 );
		current.emplace( id, text );
	}
	for ( const auto &old : s_ReportedLocalConflicts )
		if ( current.find( old.first ) == current.end() )
		{
			lua_getglobal( menu, "ClearProblem" );
			if ( lua_isfunction( menu, -1 ) )
			{
				lua_pushstring( menu, old.first.c_str() );
				luasrc_pcall( menu, 1, 0, 0 );
			}
			else
				lua_pop( menu, 1 );
		}
	s_ReportedLocalConflicts.swap( current );
}

static void ReportLocalAddonMountProblem( lua_State *menu, const HL2SBLocalFileProblem &problem, const char *relative )
{
	const char *reason = "could not be opened";
	if ( problem.type == HL2SB_ADDON_MISSING )
		reason = "was missing when it was mounted";
	else if ( problem.type == HL2SB_ADDON_INVALID )
		reason = "is not a readable GMA archive";
	char text[MAX_PATH + 96];
	V_snprintf( text, sizeof( text ), "Local addon '%s' %s.", relative, reason );
	SanitizeProblemText( text );

	// The stock missing_addon_file phrase asks the player to verify the game
	// through Steam. Local archives use the same problem list with local wording.
	char id[MAX_PATH + 32];
	V_snprintf( id, sizeof( id ), "hl2sb_local_addon_mount:%s", relative );
	ReportMenuAddonProblem( menu, id, text, 2 );
}

static void ReportBrokenAddonLinks( lua_State *menu, const std::vector<HL2SBBrokenAddonLink> &links )
{
	std::set<std::string> current;
	for ( size_t i = 0; i < links.size(); ++i )
	{
		const HL2SBBrokenAddonLink &link = links[i];
		const std::string id = "hl2sb_broken_link:" + link.path;
		current.insert( id );
		if ( s_ReportedBrokenLinks.find( id ) == s_ReportedBrokenLinks.end() )
		{
			std::string name = link.title.empty() ? link.name : link.title;
			std::string target = link.target;
			if ( !name.empty() )
				SanitizeProblemText( &name[0] );
			if ( !target.empty() )
				SanitizeProblemText( &target[0] );
			std::string text = "Workshop symlink '" + name + "' target is missing (unsubscribed in Steam or drive disconnected)";
			if ( !target.empty() )
				text += ": " + target;
			text += ". Open Addons Manager to clean broken links.";
			ReportMenuAddonProblem( menu, id.c_str(), text.c_str(), 1 );
		}
	}
	for ( std::set<std::string>::const_iterator it = s_ReportedBrokenLinks.begin(); it != s_ReportedBrokenLinks.end(); ++it )
	{
		if ( current.find( *it ) == current.end() )
		{
			lua_getglobal( menu, "ClearProblem" );
			if ( lua_isfunction( menu, -1 ) )
			{
				lua_pushstring( menu, it->c_str() );
				luasrc_pcall( menu, 1, 0, 0 );
			}
			else
			{
				lua_pop( menu, 1 );
			}
		}
	}
	s_ReportedBrokenLinks.swap( current );
}

void HL2SB_FlushLocalAddonDiagnostics( lua_State *menu )
{
	if ( !menu )
		return;
	lua_getglobal( menu, "FireProblem" );
	const bool ready = lua_isfunction( menu, -1 );
	lua_pop( menu, 1 );
	if ( !ready )
		return;

	if ( s_ScanBrokenLinks )
	{
		s_ScanBrokenLinks = false;
		std::vector<HL2SBBrokenAddonLink> brokenLinks;
		CollectBrokenAddonLinks( brokenLinks );
		ReportBrokenAddonLinks( menu, brokenLinks );
	}
	if ( s_ScanLocalConflicts && s_LocalAddonDiagnostics )
	{
		s_ScanLocalConflicts = false;
		char addonRoot[MAX_PATH];
		HL2SB_AddonsPath( LUA_PATH_ADDONS, addonRoot, sizeof( addonRoot ) );
		// Collect from the actual mount table; disabled addons and -noaddons
		// have no eligible search paths here.
		LocalAddonConflicts conflicts;
		s_LocalAddonDiagnostics->ReadConflicts( addonRoot, CollectLocalAddonConflict, &conflicts );
		ReportLocalAddonConflicts( menu, conflicts );
	}
	if ( s_CheckReadonlyFiles && filesystem )
	{
		s_CheckReadonlyFiles = false;
		for ( const ReadonlyPath &item : s_ReadonlyPaths )
		{
			char absolute[MAX_PATH];
			HL2SB_AddonsPath( item.path, absolute, sizeof( absolute ) );
			if ( absolute[0] && filesystem->FileExists( absolute ) && !filesystem->IsDirectory( absolute ) &&
				!filesystem->IsFileWritable( absolute ) )
				ReportReadonlyFile( menu, item.path );
		}
	}
	for ( int i = 0; s_LocalAddonDiagnostics && i < 32; ++i )
	{
		HL2SBLocalFileProblem problem;
		if ( !s_LocalAddonDiagnostics->PopProblem( problem ) )
			break;
		char relative[MAX_PATH];
		if ( !HL2SB_LocalGameRelativePath( problem.path, relative, sizeof( relative ) ) )
			continue;
		if ( problem.type == HL2SB_FILE_READONLY )
			ReportReadonlyFile( menu, relative );
		else if ( !V_strnicmp( relative, LUA_PATH_ADDONS "/", sizeof( LUA_PATH_ADDONS "/" ) - 1 ) &&
			!strchr( relative + sizeof( LUA_PATH_ADDONS "/" ) - 1, '/' ) )
			ReportLocalAddonMountProblem( menu, problem, relative );
	}
}
#endif

static void HL2SB_LoadDisabledAddons( bool force = false )
{
	// HL2SB (2026-09-28): "read once per process" was wrong in practice.  The
	// main-menu Addons dialog / addons page rewrites the file at RUNTIME and
	// only the realm that ran the dialog updates its in-memory copy; every
	// other copy (the SERVER's, above all) keeps the boot-time list until the
	// whole application exits.  Re-enabling scp173 at the menu then starting
	// a new game in the same process left the server skipping its entities
	// ("npc_scp173" unknown / gm_spawn no such class) while the client loaded
	// them fine -- a per-realm split that survived any number of map restarts.
	// The file's mtime is the shared invalidation signal both realms can see.
	char path[MAX_PATH];
	HL2SB_AddonsPath( "addons_disabled.txt", path, sizeof( path ) );
	if ( !path[0] )
		return;

	time_t fileTime = g_pFullFileSystem->GetFileTime( path, "MOD" );
	if ( !force && s_bDisabledAddonsLoaded && fileTime == s_nDisabledAddonsFileTime )
		return;

	if ( s_bDisabledAddonsLoaded && fileTime != s_nDisabledAddonsFileTime )
	{
		if ( hl2sb_dev_msgs.GetBool() )
			Msg( "[HL2SB] addons: addons_disabled.txt changed on disk - reloading the disabled list\n" );
	}
	s_DisabledAddons.RemoveAll();
	s_bDisabledAddonsLoaded = true;
	s_nDisabledAddonsFileTime = fileTime;

	// Use the active mod's file so an addon's search path cannot shadow it.
	FileHandle_t fhFile = g_pFullFileSystem->Open( path, "r" );
	if ( fhFile == FILESYSTEM_INVALID_HANDLE )
	{
		if ( hl2sb_dev_msgs.GetBool() )
			Msg( "[HL2SB] addons: no local addons_disabled.txt found\n" );
		return;
	}

	if ( hl2sb_dev_msgs.GetBool() )
		Msg( "[HL2SB] addons: reading disabled list from %s\n", path );

	char szLine[ 256 ];
	while ( g_pFullFileSystem->ReadLine( szLine, sizeof( szLine ), fhFile ) != NULL )
	{
		if ( const char *name = HL2SB_ParseDisabledAddonName( szLine ) )
		{
			s_DisabledAddons.AddToTail( CUtlString( name ) );
			if ( hl2sb_dev_msgs.GetBool() )
				Msg( "[HL2SB] addons: '%s' disabled by addons_disabled.txt - not mounted\n", name );
		}
	}

	g_pFullFileSystem->Close( fhFile );
}

static int HL2SB_FindDisabledAddon( const CUtlVector< CUtlString > &addons, const char *name )
{
	for ( int i = 0; i < addons.Count(); ++i )
		if ( !V_stricmp( addons[i].String(), name ) )
			return i;
	return -1;
}

static bool HL2SB_ParseWorkshopDisabledFile( const char *path )
{
	CUtlBuffer data( 0, 0, CUtlBuffer::TEXT_BUFFER );
	if ( !filesystem->ReadFile( path, NULL, data ) )
		return false;
	data.PutChar( '\0' );
	const char *position = static_cast<const char *>( data.Base() );
	if ( !V_strncmp( position, "\xEF\xBB\xBF", 3 ) )
		position += 3;

	char token[64];
	position = engine->ParseFile( position, token, sizeof( token ) );
	if ( !position || V_stricmp( token, kWorkshopDisabledRoot ) )
		return false;
	position = engine->ParseFile( position, token, sizeof( token ) );
	if ( !position || V_strcmp( token, "{" ) )
		return false;

	// Read the values as tokens. The general KeyValues loader can narrow a
	// quoted numeric value to a signed int on platforms with 64-bit long.
	CUtlVector< CUtlString > parsed;
	while ( ( position = engine->ParseFile( position, token, sizeof( token ) ) ) != NULL )
	{
		if ( !V_strcmp( token, "}" ) )
		{
			s_DisabledWorkshopAddons.Swap( parsed );
			return true;
		}
		if ( !V_strcmp( token, "{" ) )
			return false;
		position = engine->ParseFile( position, token, sizeof( token ) );
		if ( !position || !V_strcmp( token, "{" ) || !V_strcmp( token, "}" ) )
			return false;
		if ( HL2SB_IsWorkshopAddonId( token ) && HL2SB_FindDisabledAddon( parsed, token ) < 0 )
			parsed.AddToTail( CUtlString( token ) );
	}
	return false;
}

static void HL2SB_LoadDisabledWorkshopAddons( bool force = false )
{
	if ( !HL2SB_IsGarrysModGameDirectory() )
		return;

	char path[MAX_PATH];
	HL2SB_AddonsPath( kWorkshopDisabledFile, path, sizeof( path ) );
	const time_t modified = filesystem->GetFileTime( path );
	if ( !force && s_WorkshopDisabledLoaded && modified == s_WorkshopDisabledFileTime )
		return;
	s_WorkshopDisabledLoaded = true;
	s_WorkshopDisabledFileTime = modified;
	s_WorkshopDisabledValid = true;
	s_DisabledWorkshopAddons.RemoveAll();
	if ( !filesystem->FileExists( path ) )
		return;

	s_WorkshopDisabledValid = HL2SB_ParseWorkshopDisabledFile( path );
	if ( !s_WorkshopDisabledValid )
	{
		Warning( "[HL2SB] Workshop: could not read %s\n", kWorkshopDisabledFile );
		return;
	}

}

bool HL2SB_IsAddonDisabled( const char *pszAddonName )
{
	if ( pszAddonName == NULL || pszAddonName[0] == '\0' )
		return false;

	HL2SB_LoadDisabledAddons();
	return HL2SB_FindDisabledAddon( s_DisabledAddons, pszAddonName ) >= 0;
}

bool HL2SB_IsWorkshopAddonDisabled( const char *id )
{
	if ( HL2SB_IsAddonDisabled( id ) )
		return true;
	if ( !HL2SB_IsGarrysModGameDirectory() || !HL2SB_IsWorkshopAddonId( id ) )
		return false;
	HL2SB_LoadDisabledWorkshopAddons();
	return HL2SB_FindDisabledAddon( s_DisabledWorkshopAddons, id ) >= 0;
}

//-----------------------------------------------------------------------------
// HL2SB: live addon switching (main-menu Addons dialog).
//
// The dialog used to only rewrite addons_disabled.txt, so every change waited
// for a restart.  Nothing actually stops us from re-doing the mount right away
// while we are still at the main menu -- nothing has been loaded from an addon
// yet, the search paths are only search paths, and the Lua passes run later,
// per map load.  Only once a map is running is remounting unsafe (models are
// loaded, entity factories are registered from the addon's scripts), so there
// the change is still deferred to the next start.
//-----------------------------------------------------------------------------
static bool HL2SB_AddonsInMap( void )
{
#ifdef CLIENT_DLL
	if ( engine == NULL )
		return true;
	// At the main menu neither is set; during load or play both are.
	return engine->IsConnected() || engine->IsInGame();
#else
	// The server never shows the dialog, and for it a map is always loaded.
	return true;
#endif
}

// Rewrites the list file from s_DisabledAddons (sorted, commented header).
static bool HL2SB_WriteDisabledAddons( const CUtlVector< CUtlString > &addons )
{
	char szFull[MAX_PATH];
	HL2SB_AddonsPath( "addons_disabled.txt", szFull, sizeof( szFull ) );
	if ( !szFull[0] )
		return false;

#ifdef _WIN32
	wchar_t wszFull[MAX_PATH] = {};
	V_UTF8ToUnicode( szFull, wszFull, sizeof( wszFull ), STRINGCONVERT_REPLACE );
	FILE *fp = wszFull[0] ? _wfopen( wszFull, L"w" ) : NULL;
#else
	FILE *fp = fopen( szFull, "w" );
#endif
	if ( fp == NULL )
	{
		luasrc_LuaWarnMsgF( "[HL2SB] addons: could not write %s\n", szFull );
		return false;
	}

	fprintf( fp, "# HL2SB: addons switched off in the main menu. One folder name per line.\n" );
	fprintf( fp, "# Changes apply immediately when they are made outside a map,\n" );
	fprintf( fp, "# otherwise on the next start.\n" );

	// sorted copy: a stable file that diffs cleanly
	CUtlVector< CUtlString > sorted;
	for ( int i = 0; i < addons.Count(); ++i )
		sorted.AddToTail( addons[i] );

	for ( int i = 1; i < sorted.Count(); ++i )
	{
		for ( int j = i; j > 0 && V_stricmp( sorted[ j-1 ].String(), sorted[ j ].String() ) > 0; --j )
		{
			CUtlString tmp = sorted[ j-1 ];
			sorted[ j-1 ] = sorted[ j ];
			sorted[ j ] = tmp;
		}
	}

	for ( int i = 0; i < sorted.Count(); ++i )
		fprintf( fp, "%s\n", sorted[ i ].String() );

	const bool written = !ferror( fp );
	return fclose( fp ) == 0 && written;
}

#ifdef CLIENT_DLL
struct WorkshopAddonChoice
{
	CUtlString id;
	bool enable;
};

static CUtlVector< WorkshopAddonChoice > s_WorkshopAddonChoices;

static void HL2SB_UpdateDisabledList( CUtlVector< CUtlString > &addons, const char *name, bool enable )
{
	int found = HL2SB_FindDisabledAddon( addons, name );
	if ( enable )
	{
		while ( found >= 0 )
		{
			addons.Remove( found );
			found = HL2SB_FindDisabledAddon( addons, name );
		}
	}
	else if ( found < 0 )
		addons.AddToTail( CUtlString( name ) );
}

static bool HL2SB_SaveWorkshopDisabledAddons( const CUtlVector< CUtlString > &addons )
{
	char path[MAX_PATH], temporary[MAX_PATH];
	HL2SB_AddonsPath( kWorkshopDisabledFile, path, sizeof( path ) );
	const int length = V_snprintf( temporary, sizeof( temporary ), "%s.tmp", path );
	if ( !path[0] || length < 0 || length >= (int)sizeof( temporary ) )
		return false;

	KeyValues::AutoDelete settings( kWorkshopDisabledRoot );
	for ( int i = 0; i < addons.Count(); ++i )
	{
		char key[16];
		V_snprintf( key, sizeof( key ), "%d", i + 1 );
		settings->SetString( key, addons[i].String() );
	}
	CUtlBuffer buffer( 0, 0, CUtlBuffer::TEXT_BUFFER );
	settings->RecursiveSaveToFile( buffer, 0 );
	bool saved = filesystem->WriteFile( temporary, NULL, buffer );
	if ( saved )
	{
#ifdef _WIN32
		saved = MoveFileExA( temporary, path, MOVEFILE_REPLACE_EXISTING ) != 0;
#else
		saved = rename( temporary, path ) == 0;
#endif
	}
	if ( !saved )
		filesystem->RemoveFile( temporary );
	return saved;
}

static bool HL2SB_ApplyWorkshopAddonChoices( const WorkshopAddonChoice *choices, int count )
{
	HL2SB_LoadDisabledWorkshopAddons( true );
	if ( !s_WorkshopDisabledValid )
		return false;
	HL2SB_LoadDisabledAddons();

	CUtlVector< CUtlString > workshop, legacy;
	workshop.CopyArray( s_DisabledWorkshopAddons.Base(), s_DisabledWorkshopAddons.Count() );
	legacy.CopyArray( s_DisabledAddons.Base(), s_DisabledAddons.Count() );
	bool bChanged = false;
	for ( int i = 0; i < count; ++i )
	{
		const WorkshopAddonChoice &choice = choices[i];
		if ( HL2SB_IsWorkshopAddonDisabled( choice.id.String() ) == choice.enable )
			bChanged = true;
		HL2SB_UpdateDisabledList( workshop, choice.id.String(), choice.enable );
		// Users upgrading from SB may already have Workshop IDs in the local
		// list. An explicit enable must clear those entries too.
		if ( choice.enable )
			HL2SB_UpdateDisabledList( legacy, choice.id.String(), true );
	}
	if ( !HL2SB_SaveWorkshopDisabledAddons( workshop ) )
	{
		Warning( "[HL2SB] Workshop: could not save %s\n", kWorkshopDisabledFile );
		return false;
	}
	s_DisabledWorkshopAddons.Swap( workshop );
	if ( legacy.Count() != s_DisabledAddons.Count() )
	{
		if ( !HL2SB_WriteDisabledAddons( legacy ) )
			return false;
		s_DisabledAddons.Swap( legacy );
	}

	if ( bChanged && HL2SB_AddonsApplyLive() && !CommandLine()->HasParm( "-noworkshop" ) )
	{
		Msg( "Addons have changes - remounting\n" );
		for ( int i = 0; i < count; ++i )
			if ( !choices[i].enable )
				HL2SB_UnmountWorkshopAddon( choices[i].id.String() );
		HL2SB_MountGMAAddons( true );
		s_ScanLocalConflicts = true;
	}
	return true;
}
#endif

bool HL2SB_AddonsApplyLive( void )
{
	return !HL2SB_AddonsInMap();
}

bool HL2SB_SetAddonEnabled( const char *pszAddonName, bool bEnabled )
{
	if ( !pszAddonName || !pszAddonName[0] || strpbrk( pszAddonName, "/\\:" ) ||
		!V_strcmp( pszAddonName, "." ) || !V_strcmp( pszAddonName, ".." ) )
		return false;

	HL2SB_LoadDisabledAddons();

	int iFound = -1;
	for ( int i = 0; i < s_DisabledAddons.Count(); ++i )
	{
		if ( !V_stricmp( s_DisabledAddons[ i ].String(), pszAddonName ) )
		{
			iFound = i;
			break;
		}
	}

	if ( bEnabled && iFound >= 0 )
		s_DisabledAddons.Remove( iFound );
	else if ( !bEnabled && iFound < 0 )
		s_DisabledAddons.AddToTail( CUtlString( pszAddonName ) );

	// The choice is persisted whatever the realm ends up doing with it.
	if ( !HL2SB_WriteDisabledAddons( s_DisabledAddons ) )
	{
		s_bDisabledAddonsLoaded = false;
		s_DisabledAddons.RemoveAll();
		return false;
	}

	if ( !HL2SB_AddonsApplyLive() )
	{
		if ( hl2sb_dev_msgs.GetBool() )
			Msg( "[HL2SB] addons: '%s' -> %s saved for the next start (a map is loaded)\n",
			pszAddonName, bEnabled ? "enabled" : "disabled" );
		return false;
	}

	const bool skipLegacy = CommandLine()->HasParm( "-noaddons" );
	if ( skipLegacy && ( CommandLine()->HasParm( "-noworkshop" ) ||
		!HL2SB_IsWorkshopAddonDirectory( pszAddonName ) ) )
		return false;

	char relativePath[MAX_PATH];
	V_snprintf( relativePath, sizeof( relativePath ), LUA_PATH_ADDONS "/%s", pszAddonName );
	char addonPath[MAX_PATH];
	HL2SB_AddonsPath( relativePath, addonPath, sizeof( addonPath ) );
	if ( !addonPath[0] )
		return false;

	if ( bEnabled )
	{
		// Mirror MountAddons() exactly, then let the GMA pass pick up an
		// archive the user just re-enabled (mounting is idempotent).
		if ( !skipLegacy && filesystem->IsDirectory( addonPath ) && !HL2SB_IsWorkshopAddonDirectory( pszAddonName ) )
		{
			filesystem->AddSearchPath( addonPath, "MOD", PATH_ADD_TO_TAIL );
			filesystem->AddSearchPath( addonPath, "GAME", PATH_ADD_TO_TAIL );
		}
		HL2SB_MountGMAAddons();
	}
	else
	{
		// The prop browser also registers the directory under the addon title.
		filesystem->RemoveSearchPath( addonPath, "MOD" );
		filesystem->RemoveSearchPath( addonPath, "GAME" );
		filesystem->RemoveSearchPath( addonPath, pszAddonName );

		char szArchiveRelative[ 512 ];
		Q_snprintf( szArchiveRelative, sizeof( szArchiveRelative ), LUA_PATH_ADDONS "/%s.gma", pszAddonName );
		filesystem->RemoveSearchPath( szArchiveRelative, "MOD" );
		filesystem->RemoveSearchPath( szArchiveRelative, "GAME" );
		HL2SB_UnmountWorkshopAddon( pszAddonName );
	}

	if ( hl2sb_dev_msgs.GetBool() )
		Msg( "[HL2SB] addons: '%s' %s now\n", pszAddonName, bEnabled ? "mounted" : "unmounted" );
#ifdef CLIENT_DLL
	s_ScanLocalConflicts = true;
#endif
	return true;
}

#ifdef CLIENT_DLL
namespace
{
static std::wstring ToUnicode( const char *text )
{
	if ( !text || !text[0] )
		return std::wstring();
	CUtlVector<wchar_t> buffer;
	buffer.SetCount( V_strlen( text ) + 1 );
	V_UTF8ToUnicode( text, buffer.Base(), buffer.Count() * sizeof( wchar_t ), STRINGCONVERT_REPLACE );
	return std::wstring( buffer.Base() );
}

#ifdef _WIN32
static std::string ToUtf8( const wchar_t *text )
{
	if ( !text || !text[0] )
		return std::string();
	const int bytes = static_cast<int>( wcslen( text ) * 4 + 4 );
	CUtlVector<char> buffer;
	buffer.SetCount( bytes );
	V_UnicodeToUTF8( text, buffer.Base(), buffer.Count() );
	return std::string( buffer.Base() );
}
#endif

static std::string NormalizePath( std::string path )
{
	for ( size_t i = 0; i < path.size(); ++i )
	{
		if ( path[i] == '\\' )
			path[i] = '/';
	}
	while ( path.size() > 1 && path[path.size() - 1] == '/' )
	{
		if ( path.size() == 3 && path[1] == ':' )
			break;
		path.erase( path.size() - 1 );
	}
	return path;
}

static std::string GetBaseName( const std::string &path )
{
	const std::string normalized = NormalizePath( path );
	const size_t slash = normalized.rfind( '/' );
	return slash == std::string::npos ? normalized : normalized.substr( slash + 1 );
}

static std::string GetAddonsDirectory()
{
	char addonsDir[MAX_PATH];
	HL2SB_AddonsPath( LUA_PATH_ADDONS, addonsDir, sizeof( addonsDir ) );
	return NormalizePath( addonsDir );
}

static std::string GetContentModDirectory()
{
	const char *gameDir = engine ? engine->GetGameDirectory() : NULL;
	if ( !gameDir || !gameDir[0] )
		return std::string();
	const std::string normalized = NormalizePath( gameDir );
	const size_t slash = normalized.rfind( '/' );
	if ( slash == std::string::npos || slash + 1 >= normalized.size() )
		return std::string();
	const std::string base = normalized.substr( 0, slash + 1 );
	const std::string mod = normalized.substr( slash + 1 );
	return base + "content/" + mod;
}

static std::string GetContentWorkshopModDirectory()
{
	const char *gameDir = engine ? engine->GetGameDirectory() : NULL;
	if ( !gameDir || !gameDir[0] )
		return std::string();
	const std::string normalized = NormalizePath( gameDir );
	const size_t slash = normalized.rfind( '/' );
	if ( slash == std::string::npos || slash + 1 >= normalized.size() )
		return std::string();
	const std::string base = normalized.substr( 0, slash + 1 );
	const std::string mod = normalized.substr( slash + 1 );
	return base + "content/workshop/" + mod;
}

static std::string GetCacheWorkshopDirectory()
{
	char cacheDir[MAX_PATH];
	HL2SB_AddonsPath( "cache/workshop", cacheDir, sizeof( cacheDir ) );
	return NormalizePath( cacheDir );
}

static bool PathsEqualCaseAware( const std::string &a, const std::string &b )
{
	const std::string na = NormalizePath( a );
	const std::string nb = NormalizePath( b );
#ifdef _WIN32
	return V_stricmp( na.c_str(), nb.c_str() ) == 0;
#else
	return na == nb;
#endif
}

static bool IsAncestorOrSamePath( const std::string &ancestor, const std::string &descendant )
{
	const std::string na = NormalizePath( ancestor );
	const std::string nd = NormalizePath( descendant );
	if ( na.empty() || nd.empty() )
		return false;
	if ( PathsEqualCaseAware( na, nd ) )
		return true;
	if ( nd.size() <= na.size() || nd[na.size()] != '/' )
		return false;
#ifdef _WIN32
	return V_strnicmp( nd.c_str(), na.c_str(), na.size() ) == 0;
#else
	return nd.compare( 0, na.size(), na ) == 0;
#endif
}

static FILE *OpenFileUtf8( const std::string &path, const wchar_t *wmode, const char *amode )
{
	if ( path.empty() )
		return NULL;
#ifdef _WIN32
	(void)amode;
	const std::wstring wpath = ToUnicode( path.c_str() );
	return wpath.empty() ? NULL : _wfopen( wpath.c_str(), wmode );
#else
	(void)wmode;
	return fopen( path.c_str(), amode );
#endif
}

static bool IsReparseOrSymlink( const std::string &path )
{
	return HL2SB_IsPathSymlink( path.c_str() );
}

static bool PathExistsNative( const std::string &path );
static bool IsDirectoryNative( const std::string &path );
#ifdef _WIN32
static void QuerySteamRegPath( HKEY rootKey, const wchar_t *subKey, const wchar_t *valueName, std::vector<std::string> &outRoots );
#endif

static bool RemovePathSafe( const std::string &path )
{
	if ( path.empty() || !PathExistsNative( path ) )
		return true;
#ifdef _WIN32
	const std::wstring wpath = ToUnicode( path.c_str() );
	const DWORD attr = GetFileAttributesW( wpath.c_str() );
	if ( attr == INVALID_FILE_ATTRIBUTES )
		return true;
	if ( attr & FILE_ATTRIBUTE_READONLY )
		SetFileAttributesW( wpath.c_str(), attr & ~FILE_ATTRIBUTE_READONLY );
	if ( attr & FILE_ATTRIBUTE_REPARSE_POINT )
	{
		// Never recurse into a symlink/junction target.
		return ( attr & FILE_ATTRIBUTE_DIRECTORY ) ? ( RemoveDirectoryW( wpath.c_str() ) != 0 ) : ( DeleteFileW( wpath.c_str() ) != 0 );
	}
	if ( !( attr & FILE_ATTRIBUTE_DIRECTORY ) )
		return DeleteFileW( wpath.c_str() ) != 0;

	const std::wstring pattern = ToUnicode( ( path + "/*" ).c_str() );
	WIN32_FIND_DATAW fd;
	HANDLE hFind = FindFirstFileW( pattern.c_str(), &fd );
	bool ok = true;
	if ( hFind != INVALID_HANDLE_VALUE )
	{
		do
		{
			if ( wcscmp( fd.cFileName, L"." ) == 0 || wcscmp( fd.cFileName, L".." ) == 0 )
				continue;
			ok &= RemovePathSafe( path + "/" + ToUtf8( fd.cFileName ) );
		} while ( FindNextFileW( hFind, &fd ) );
		FindClose( hFind );
	}
	return ok && ( RemoveDirectoryW( wpath.c_str() ) != 0 );
#else
	struct stat st;
	if ( lstat( path.c_str(), &st ) != 0 )
		return true;
	if ( S_ISLNK( st.st_mode ) || !S_ISDIR( st.st_mode ) )
		return unlink( path.c_str() ) == 0;
	DIR *dir = opendir( path.c_str() );
	if ( !dir )
		return false;
	bool ok = true;
	while ( struct dirent *entry = readdir( dir ) )
	{
		if ( strcmp( entry->d_name, "." ) == 0 || strcmp( entry->d_name, ".." ) == 0 )
			continue;
		ok &= RemovePathSafe( path + "/" + entry->d_name );
	}
	closedir( dir );
	return ok && ( rmdir( path.c_str() ) == 0 );
#endif
}

static bool GetFileStatsNative( const std::string &filePath, uint64 &outSize, time_t &outMtime )
{
#ifdef _WIN32
	const std::wstring wpath = ToUnicode( filePath.c_str() );
	WIN32_FILE_ATTRIBUTE_DATA fad;
	if ( wpath.empty() || !GetFileAttributesExW( wpath.c_str(), GetFileExInfoStandard, &fad ) ||
		( fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ) )
		return false;
	outSize = ( static_cast<uint64>( fad.nFileSizeHigh ) << 32 ) | fad.nFileSizeLow;
	ULARGE_INTEGER ft;
	ft.LowPart = fad.ftLastWriteTime.dwLowDateTime;
	ft.HighPart = fad.ftLastWriteTime.dwHighDateTime;
	outMtime = ft.QuadPart >= 116444736000000000ULL ?
		static_cast<time_t>( ( ft.QuadPart - 116444736000000000ULL ) / 10000000ULL ) : 0;
	return true;
#else
	struct stat st;
	if ( stat( filePath.c_str(), &st ) != 0 || S_ISDIR( st.st_mode ) )
		return false;
	outSize = static_cast<uint64>( st.st_size );
	outMtime = st.st_mtime;
	return true;
#endif
}

static bool IsValidGmaFile( const std::string &filePath )
{
	uint64 size = 0;
	time_t mtime = 0;
	if ( !GetFileStatsNative( filePath, size, mtime ) || size < 22 )
		return false;
	FILE *fp = OpenFileUtf8( filePath, L"rb", "rb" );
	if ( !fp )
		return false;
	unsigned char header[5] = {};
	const size_t bytes = fread( header, 1, sizeof( header ), fp );
	fclose( fp );
	return bytes == 5 && memcmp( header, "GMAD", 4 ) == 0 && header[4] >= 1 && header[4] <= 3;
}

static bool IsValidLegacyBinFile( const std::string &filePath )
{
	uint64 size = 0;
	time_t mtime = 0;
	if ( !GetFileStatsNative( filePath, size, mtime ) || size <= 13 )
		return false;
	FILE *fp = OpenFileUtf8( filePath, L"rb", "rb" );
	if ( !fp )
		return false;
	unsigned char raw[13] = {};
	const size_t bytes = fread( raw, 1, sizeof( raw ), fp );
	fclose( fp );
	if ( bytes < sizeof( raw ) )
		return false;
	if ( raw[0] >= 9 * 5 * 5 )
		return false;
	const uint32 dict = static_cast<uint32>( raw[1] ) | ( static_cast<uint32>( raw[2] ) << 8 ) |
		( static_cast<uint32>( raw[3] ) << 16 ) | ( static_cast<uint32>( raw[4] ) << 24 );
	if ( dict < ( 1u << 12 ) )
		return false;
	uint64 uncompressed = 0;
	for ( int i = 0; i < 8; ++i )
		uncompressed |= static_cast<uint64>( raw[5 + i] ) << ( 8 * i );
	return uncompressed > 0 && uncompressed <= 0xFFFFFFFFull;
}

static bool IsLegacyBinFileName( const char *name )
{
	if ( !name || !name[0] )
		return false;
	static const char kLegacySuffix[] = "_legacy.bin";
	const size_t nameLen = V_strlen( name );
	const size_t suffixLen = sizeof( kLegacySuffix ) - 1;
	return nameLen > suffixLen && !V_stricmp( name + nameLen - suffixLen, kLegacySuffix );
}

static bool IsWorkshopArchiveFileName( const char *name )
{
	if ( !name || !name[0] )
		return false;
	const char *ext = V_GetFileExtension( name );
	if ( ext && !V_stricmp( ext, "gma" ) )
		return true;
	return IsLegacyBinFileName( name );
}

static std::string FindLegacyBinInDir( const std::string &itemDir )
{
	if ( !IsDirectoryNative( itemDir ) )
		return std::string();
#ifdef _WIN32
	const std::wstring pattern = ToUnicode( ( itemDir + "/*_legacy.bin" ).c_str() );
	WIN32_FIND_DATAW fd;
	HANDLE hFind = FindFirstFileW( pattern.c_str(), &fd );
	if ( hFind == INVALID_HANDLE_VALUE )
		return std::string();
	std::string found;
	do
	{
		if ( !( fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ) && ( fd.nFileSizeLow > 0 || fd.nFileSizeHigh > 0 ) )
		{
			found = itemDir + "/" + ToUtf8( fd.cFileName );
			break;
		}
	} while ( FindNextFileW( hFind, &fd ) );
	FindClose( hFind );
	return found;
#else
	DIR *dir = opendir( itemDir.c_str() );
	if ( !dir )
		return std::string();
	std::string found;
	while ( struct dirent *entry = readdir( dir ) )
	{
		if ( IsLegacyBinFileName( entry->d_name ) )
		{
			found = itemDir + "/" + entry->d_name;
			break;
		}
	}
	closedir( dir );
	return found;
#endif
}

static bool HasAnyDirectoryEntries( const std::string &dirPath )
{
	if ( !IsDirectoryNative( dirPath ) )
		return false;
#ifdef _WIN32
	const std::wstring pattern = ToUnicode( ( dirPath + "/*" ).c_str() );
	WIN32_FIND_DATAW fd;
	HANDLE hFind = FindFirstFileW( pattern.c_str(), &fd );
	if ( hFind == INVALID_HANDLE_VALUE )
		return false;
	bool any = false;
	do
	{
		if ( wcscmp( fd.cFileName, L"." ) != 0 && wcscmp( fd.cFileName, L".." ) != 0 )
		{
			any = true;
			break;
		}
	} while ( FindNextFileW( hFind, &fd ) );
	FindClose( hFind );
	return any;
#else
	DIR *dir = opendir( dirPath.c_str() );
	if ( !dir )
		return false;
	bool any = false;
	while ( struct dirent *entry = readdir( dir ) )
	{
		if ( strcmp( entry->d_name, "." ) != 0 && strcmp( entry->d_name, ".." ) != 0 )
		{
			any = true;
			break;
		}
	}
	closedir( dir );
	return any;
#endif
}

static bool HasUnpackedAddonAssetDirs( const std::string &dirPath )
{
	if ( !IsDirectoryNative( dirPath ) )
		return false;
	static const char *const kAssetDirs[] = {
		"lua", "materials", "models", "sound", "maps",
		"gamemodes", "particles", "resource", "scripts", "scenes", "settings"
	};
	for ( size_t i = 0; i < ARRAYSIZE( kAssetDirs ); ++i )
	{
		if ( IsDirectoryNative( dirPath + "/" + kAssetDirs[i] ) )
			return true;
	}
	return false;
}

static bool HasWorkshopItemPayload( const std::string &itemDir )
{
	if ( itemDir.empty() || HL2SB_IsBrokenSymlink( itemDir.c_str() ) || !IsDirectoryNative( itemDir ) )
		return false;
#ifdef _WIN32
	const std::wstring pattern = ToUnicode( ( itemDir + "/*" ).c_str() );
	WIN32_FIND_DATAW fd;
	HANDLE hFind = FindFirstFileW( pattern.c_str(), &fd );
	if ( hFind != INVALID_HANDLE_VALUE )
	{
		bool found = false;
		do
		{
			if ( !( fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ) && ( fd.nFileSizeLow > 0 || fd.nFileSizeHigh > 0 ) )
			{
				const std::string name = ToUtf8( fd.cFileName );
				const std::string full = itemDir + "/" + name;
				const char *ext = V_GetFileExtension( name.c_str() );
				if ( ext && !V_stricmp( ext, "gma" ) && IsValidGmaFile( full ) )
				{
					found = true;
					break;
				}
				if ( IsLegacyBinFileName( name.c_str() ) && IsValidLegacyBinFile( full ) )
				{
					found = true;
					break;
				}
			}
		} while ( FindNextFileW( hFind, &fd ) );
		FindClose( hFind );
		if ( found )
			return true;
	}
#else
	DIR *dir = opendir( itemDir.c_str() );
	if ( dir )
	{
		while ( struct dirent *entry = readdir( dir ) )
		{
			const std::string full = itemDir + "/" + entry->d_name;
			const char *ext = V_GetFileExtension( entry->d_name );
			if ( ext && !V_stricmp( ext, "gma" ) && IsValidGmaFile( full ) )
			{
				closedir( dir );
				return true;
			}
			if ( IsLegacyBinFileName( entry->d_name ) && IsValidLegacyBinFile( full ) )
			{
				closedir( dir );
				return true;
			}
		}
		closedir( dir );
	}
#endif
	if ( PathExistsNative( itemDir + "/addon.json" ) && HasUnpackedAddonAssetDirs( itemDir ) )
		return true;
	return false;
}

static bool LooksLikeUnpackedAddonFolder( const std::string &dirPath )
{
	if ( !IsDirectoryNative( dirPath ) )
		return false;
	static const char *const kMarkers[] = {
		"addon.json", "addon.txt", "info.txt"
	};
	for ( size_t i = 0; i < ARRAYSIZE( kMarkers ); ++i )
	{
		if ( PathExistsNative( dirPath + "/" + kMarkers[i] ) )
			return true;
	}
	return HasUnpackedAddonAssetDirs( dirPath );
}

static bool GetWorkshopArchiveStamp( const std::string &dirPath, uint64 &outSize, time_t &outMtime, bool &outHasLegacy )
{
	outSize = 0;
	outMtime = 0;
	outHasLegacy = false;
	bool found = false;
#ifdef _WIN32
	const std::wstring pattern = ToUnicode( ( dirPath + "/*" ).c_str() );
	WIN32_FIND_DATAW fd;
	HANDLE hFind = FindFirstFileW( pattern.c_str(), &fd );
	if ( hFind != INVALID_HANDLE_VALUE )
	{
		do
		{
			if ( fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY )
				continue;
			const std::string name = ToUtf8( fd.cFileName );
			if ( !IsWorkshopArchiveFileName( name.c_str() ) )
				continue;
			uint64 fsize = 0;
			time_t fmtime = 0;
			if ( GetFileStatsNative( dirPath + "/" + name, fsize, fmtime ) )
			{
				found = true;
				outSize += fsize;
				if ( fmtime > outMtime )
					outMtime = fmtime;
				if ( IsLegacyBinFileName( name.c_str() ) )
					outHasLegacy = true;
			}
		} while ( FindNextFileW( hFind, &fd ) );
		FindClose( hFind );
	}
#else
	DIR *dir = opendir( dirPath.c_str() );
	if ( dir )
	{
		while ( struct dirent *entry = readdir( dir ) )
		{
			if ( !IsWorkshopArchiveFileName( entry->d_name ) )
				continue;
			uint64 fsize = 0;
			time_t fmtime = 0;
			if ( GetFileStatsNative( dirPath + "/" + entry->d_name, fsize, fmtime ) )
			{
				found = true;
				outSize += fsize;
				if ( fmtime > outMtime )
					outMtime = fmtime;
				if ( IsLegacyBinFileName( entry->d_name ) )
					outHasLegacy = true;
			}
		}
		closedir( dir );
	}
#endif
	return found;
}

static bool IsDirectoryNative( const std::string &path );

static void GetDirectoryStatsNative( const std::string &dirPath, uint64 &outSize, time_t &outMtime,
	int depth = 0, int *inOutBudget = NULL )
{
	int defaultBudget = 4096;
	if ( !inOutBudget )
	{
		outSize = 0;
		outMtime = 0;
		inOutBudget = &defaultBudget;
	}
	if ( depth > 8 || *inOutBudget <= 0 || !IsDirectoryNative( dirPath ) )
		return;
#ifdef _WIN32
	const std::wstring pattern = ToUnicode( ( dirPath + "/*" ).c_str() );
	WIN32_FIND_DATAW fd;
	HANDLE hFind = FindFirstFileW( pattern.c_str(), &fd );
	if ( hFind == INVALID_HANDLE_VALUE )
		return;
	do
	{
		if ( wcscmp( fd.cFileName, L"." ) == 0 || wcscmp( fd.cFileName, L".." ) == 0 )
			continue;
		if ( *inOutBudget <= 0 )
			break;
		const std::string name = ToUtf8( fd.cFileName );
		const std::string child = dirPath + "/" + name;
		if ( fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY )
		{
			if ( !( fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT ) )
				GetDirectoryStatsNative( child, outSize, outMtime, depth + 1, inOutBudget );
		}
		else
		{
			--(*inOutBudget);
			const uint64 fsize = ( static_cast<uint64>( fd.nFileSizeHigh ) << 32 ) | fd.nFileSizeLow;
			outSize += fsize;
			ULARGE_INTEGER ft;
			ft.LowPart = fd.ftLastWriteTime.dwLowDateTime;
			ft.HighPart = fd.ftLastWriteTime.dwHighDateTime;
			const time_t fmtime = ft.QuadPart >= 116444736000000000ULL ?
				static_cast<time_t>( ( ft.QuadPart - 116444736000000000ULL ) / 10000000ULL ) : 0;
			if ( fmtime > outMtime )
				outMtime = fmtime;
		}
	} while ( FindNextFileW( hFind, &fd ) );
	FindClose( hFind );
#else
	DIR *dir = opendir( dirPath.c_str() );
	if ( !dir )
		return;
	while ( struct dirent *entry = readdir( dir ) )
	{
		if ( strcmp( entry->d_name, "." ) == 0 || strcmp( entry->d_name, ".." ) == 0 )
			continue;
		if ( *inOutBudget <= 0 )
			break;
		const std::string child = dirPath + "/" + entry->d_name;
		struct stat st;
		if ( lstat( child.c_str(), &st ) != 0 || S_ISLNK( st.st_mode ) )
			continue;
		if ( S_ISDIR( st.st_mode ) )
		{
			GetDirectoryStatsNative( child, outSize, outMtime, depth + 1, inOutBudget );
		}
		else
		{
			--(*inOutBudget);
			outSize += static_cast<uint64>( st.st_size );
			if ( st.st_mtime > outMtime )
				outMtime = st.st_mtime;
		}
	}
	closedir( dir );
#endif
}

static std::wstring FormatByteSizeW( uint64 bytes )
{
	if ( bytes == 0 )
		return L"-";
	wchar_t buf[64];
	if ( bytes < 1024ULL )
		V_swprintf_safe( buf, L"%llu B", static_cast<unsigned long long>( bytes ) );
	else if ( bytes < 1024ULL * 1024ULL )
		V_swprintf_safe( buf, L"%.1f KB", static_cast<double>( bytes ) / 1024.0 );
	else if ( bytes < 1024ULL * 1024ULL * 1024ULL )
		V_swprintf_safe( buf, L"%.1f MB", static_cast<double>( bytes ) / ( 1024.0 * 1024.0 ) );
	else
		V_swprintf_safe( buf, L"%.2f GB", static_cast<double>( bytes ) / ( 1024.0 * 1024.0 * 1024.0 ) );
	return std::wstring( buf );
}

static std::wstring FormatTimestampW( time_t mtime )
{
	if ( mtime <= 0 )
		return L"-";
	struct tm tmVal = {};
#ifdef _WIN32
	if ( localtime_s( &tmVal, &mtime ) != 0 )
		return L"-";
#else
	if ( !localtime_r( &mtime, &tmVal ) )
		return L"-";
#endif
	wchar_t buf[64];
	V_swprintf_safe( buf, L"%04d-%02d-%02d %02d:%02d",
		tmVal.tm_year + 1900, tmVal.tm_mon + 1, tmVal.tm_mday, tmVal.tm_hour, tmVal.tm_min );
	return std::wstring( buf );
}

static int __cdecl SortAddonItemsBySize( vgui::ListPanel *pPanel,
	const vgui::ListPanelItem &item1, const vgui::ListPanelItem &item2 )
{
	(void)pPanel;
	const uint64 s1 = item1.kv ? item1.kv->GetUint64( "size_bytes", 0 ) : 0;
	const uint64 s2 = item2.kv ? item2.kv->GetUint64( "size_bytes", 0 ) : 0;
	if ( s1 < s2 ) return -1;
	if ( s1 > s2 ) return 1;
	return 0;
}

static int __cdecl SortAddonItemsByDate( vgui::ListPanel *pPanel,
	const vgui::ListPanelItem &item1, const vgui::ListPanelItem &item2 )
{
	(void)pPanel;
	const uint64 t1 = item1.kv ? item1.kv->GetUint64( "mtime", 0 ) : 0;
	const uint64 t2 = item2.kv ? item2.kv->GetUint64( "mtime", 0 ) : 0;
	if ( t1 < t2 ) return -1;
	if ( t1 > t2 ) return 1;
	return 0;
}

enum AddonSortMode
{
	ADDON_SORT_NAME_ASC = 0,
	ADDON_SORT_SIZE_DESC,
	ADDON_SORT_SIZE_ASC,
	ADDON_SORT_DATE_DESC,
	ADDON_SORT_DATE_ASC,
	ADDON_SORT_STATE
};

static void PopulateSortComboBox( vgui::ComboBox *pSort )
{
	pSort->RemoveAll();
	pSort->AddItem( "#HL2SB_NativeAddons_SortNameAsc", NULL );
	pSort->AddItem( "#HL2SB_NativeAddons_SortSizeDesc", NULL );
	pSort->AddItem( "#HL2SB_NativeAddons_SortSizeAsc", NULL );
	pSort->AddItem( "#HL2SB_NativeAddons_SortDateDesc", NULL );
	pSort->AddItem( "#HL2SB_NativeAddons_SortDateAsc", NULL );
	pSort->AddItem( "#HL2SB_NativeAddons_SortState", NULL );
	pSort->SilentActivateItemByRow( 0 );
}

static void ApplySortModeToList( vgui::ListPanel *pList, int mode )
{
	switch ( mode )
	{
	case ADDON_SORT_SIZE_DESC:
		pList->SetSortColumnEx( 2, 0, false );
		break;
	case ADDON_SORT_SIZE_ASC:
		pList->SetSortColumnEx( 2, 0, true );
		break;
	case ADDON_SORT_DATE_DESC:
		pList->SetSortColumnEx( 3, 0, false );
		break;
	case ADDON_SORT_DATE_ASC:
		pList->SetSortColumnEx( 3, 0, true );
		break;
	case ADDON_SORT_STATE:
		pList->SetSortColumnEx( 4, 0, true );
		break;
	case ADDON_SORT_NAME_ASC:
	default:
		pList->SetSortColumnEx( 0, -1, true );
		break;
	}
}

static void ConfigureAddonListColumns( vgui::ListPanel *pList, int dialogWide )
{
	const int idWidth = MIN( 104, dialogWide / 7 );
	const int sizeWidth = MIN( 84, dialogWide / 9 );
	const int dateWidth = MIN( 126, dialogWide / 6 );
	const int stateWidth = MIN( 132, dialogWide / 6 );
	const int nameWidth = MAX( 140, dialogWide - 44 - idWidth - sizeWidth - dateWidth - stateWidth );
	pList->AddColumnHeader( 0, "addon", "#HL2SB_NativeAddons_Name", nameWidth,
		vgui::ListPanel::COLUMN_RESIZEWITHWINDOW );
	pList->AddColumnHeader( 1, "id", "#HL2SB_NativeAddons_WorkshopId", idWidth );
	pList->AddColumnHeader( 2, "size", "#HL2SB_NativeAddons_ColSize", sizeWidth );
	pList->AddColumnHeader( 3, "date", "#HL2SB_NativeAddons_ColDate", dateWidth );
	pList->AddColumnHeader( 4, "state", "#HL2SB_NativeAddons_State", stateWidth );
	pList->SetSortFunc( 2, &SortAddonItemsBySize );
	pList->SetSortFunc( 3, &SortAddonItemsByDate );
}

static std::wstring TrimSearchQueryW( vgui::TextEntry *pSearch )
{
	wchar_t query[256];
	pSearch->GetText( query, sizeof( query ) );
	std::wstring search = V_wcslower( query );
	const size_t first = search.find_first_not_of( L" \t" );
	if ( first == std::wstring::npos )
		return std::wstring();
	return search.substr( first, search.find_last_not_of( L" \t" ) - first + 1 );
}

static void ToggleAddonFrameFullscreen( vgui::Frame *pFrame, vgui::Button *pFullscreenBtn,
	bool &bFullscreen, int &iRestoreX, int &iRestoreY, int &iRestoreW, int &iRestoreH )
{
	if ( !bFullscreen )
	{
		pFrame->GetBounds( iRestoreX, iRestoreY, iRestoreW, iRestoreH );
		int sw = 0, sh = 0;
		vgui::surface()->GetScreenSize( sw, sh );
		pFrame->SetBounds( 0, 0, sw, sh );
		bFullscreen = true;
		pFullscreenBtn->SetText( "#HL2SB_NativeAddons_Restore" );
	}
	else
	{
		pFrame->SetBounds( iRestoreX, iRestoreY, iRestoreW, iRestoreH );
		bFullscreen = false;
		pFullscreenBtn->SetText( "#HL2SB_NativeAddons_Fullscreen" );
	}
	pFrame->InvalidateLayout();
}

static time_t GetPathLinkMtimeNative( const std::string &path )
{
	if ( path.empty() )
		return 0;
#ifdef _WIN32
	WIN32_FILE_ATTRIBUTE_DATA fad;
	if ( !GetFileAttributesExW( ToUnicode( path.c_str() ).c_str(), GetFileExInfoStandard, &fad ) )
		return 0;
	ULARGE_INTEGER ft;
	ft.LowPart = fad.ftLastWriteTime.dwLowDateTime;
	ft.HighPart = fad.ftLastWriteTime.dwHighDateTime;
	return ft.QuadPart >= 116444736000000000ULL ?
		static_cast<time_t>( ( ft.QuadPart - 116444736000000000ULL ) / 10000000ULL ) : 0;
#else
	struct stat st;
	return lstat( path.c_str(), &st ) == 0 ? st.st_mtime : 0;
#endif
}

static void PopulateRowSizeAndDate( KeyValues *row, uint64 sizeBytes, time_t mtime )
{
	row->SetUint64( "size_bytes", sizeBytes );
	row->SetUint64( "mtime", mtime > 0 ? static_cast<uint64>( mtime ) : 0 );
	row->SetWString( "size", FormatByteSizeW( sizeBytes ).c_str() );
	row->SetWString( "date", FormatTimestampW( mtime ).c_str() );
}

static std::string ResolveWorkshopImportTargetDir( const std::string &wsid )
{
	const std::string contentDir = GetContentModDirectory();
	const std::string workshopDir = GetContentWorkshopModDirectory();
	if ( !contentDir.empty() && PathExistsNative( contentDir + "/" + wsid ) )
		return contentDir + "/" + wsid;
	if ( !workshopDir.empty() && PathExistsNative( workshopDir + "/" + wsid ) )
		return workshopDir + "/" + wsid;
	return contentDir.empty() ? std::string() : ( contentDir + "/" + wsid );
}

enum WorkshopImportStatus
{
	WORKSHOP_STATUS_AVAILABLE = 0,
	WORKSHOP_STATUS_IMPORTED_COPY,
	WORKSHOP_STATUS_IMPORTED_LINK,
	WORKSHOP_STATUS_OUTDATED,
	WORKSHOP_STATUS_BROKEN_LINK,
	WORKSHOP_STATUS_INCOMPLETE
};

static bool IsCopiedArchiveOutdated( const std::string &sourceDir, uint64 dstSize, time_t dstMtime, bool dstIsLegacy )
{
	uint64 srcSize = 0;
	time_t srcMtime = 0;
	bool srcIsLegacy = false;
	if ( !GetWorkshopArchiveStamp( sourceDir, srcSize, srcMtime, srcIsLegacy ) )
		return false;
	if ( srcMtime > dstMtime + 2 )
		return true;
	if ( srcIsLegacy == dstIsLegacy && srcSize != dstSize )
		return true;
	return false;
}

static WorkshopImportStatus CheckWorkshopAddonStatus( const std::string &wsid, const std::string &sourceDir )
{
	const std::string contentDir = GetContentModDirectory();
	const std::string workshopDir = GetContentWorkshopModDirectory();
	const std::string addonsDir = GetAddonsDirectory();

	const std::string dirCandidates[] = {
		contentDir.empty() ? "" : ( contentDir + "/" + wsid ),
		workshopDir.empty() ? "" : ( workshopDir + "/" + wsid ),
		addonsDir.empty() ? "" : ( addonsDir + "/" + wsid ),
	};
	for ( size_t i = 0; i < ARRAYSIZE( dirCandidates ); ++i )
	{
		if ( dirCandidates[i].empty() || !PathExistsNative( dirCandidates[i] ) )
			continue;
		if ( HL2SB_IsBrokenSymlink( dirCandidates[i].c_str() ) )
			return WORKSHOP_STATUS_BROKEN_LINK;
		if ( !HasWorkshopItemPayload( dirCandidates[i] ) )
			continue;
		if ( IsReparseOrSymlink( dirCandidates[i] ) )
			return HasWorkshopItemPayload( sourceDir ) ? WORKSHOP_STATUS_IMPORTED_LINK : WORKSHOP_STATUS_INCOMPLETE;
		if ( !HasWorkshopItemPayload( sourceDir ) )
			return WORKSHOP_STATUS_INCOMPLETE;
		uint64 dstSize = 0;
		time_t dstMtime = 0;
		bool dstIsLegacy = false;
		if ( GetWorkshopArchiveStamp( dirCandidates[i], dstSize, dstMtime, dstIsLegacy ) &&
			IsCopiedArchiveOutdated( sourceDir, dstSize, dstMtime, dstIsLegacy ) )
			return WORKSHOP_STATUS_OUTDATED;
		return WORKSHOP_STATUS_IMPORTED_COPY;
	}

	const std::string fileCandidates[] = {
		contentDir.empty() ? "" : ( contentDir + "/" + wsid + ".gma" ),
		workshopDir.empty() ? "" : ( workshopDir + "/" + wsid + ".gma" ),
		addonsDir.empty() ? "" : ( addonsDir + "/" + wsid + ".gma" ),
	};
	for ( size_t i = 0; i < ARRAYSIZE( fileCandidates ); ++i )
	{
		if ( fileCandidates[i].empty() || !PathExistsNative( fileCandidates[i] ) || !IsValidGmaFile( fileCandidates[i] ) )
			continue;
		if ( !HasWorkshopItemPayload( sourceDir ) )
			return WORKSHOP_STATUS_INCOMPLETE;
		uint64 dstSize = 0;
		time_t dstMtime = 0;
		if ( GetFileStatsNative( fileCandidates[i], dstSize, dstMtime ) &&
			IsCopiedArchiveOutdated( sourceDir, dstSize, dstMtime, false ) )
			return WORKSHOP_STATUS_OUTDATED;
		return WORKSHOP_STATUS_IMPORTED_COPY;
	}

	if ( !HasWorkshopItemPayload( sourceDir ) )
		return WORKSHOP_STATUS_INCOMPLETE;
	return WORKSHOP_STATUS_AVAILABLE;
}

static void CollectCandidateSteamRoots( std::vector<std::string> &steamRoots )
{
#ifdef _WIN32
	QuerySteamRegPath( HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", steamRoots );
	QuerySteamRegPath( HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath", steamRoots );
	QuerySteamRegPath( HKEY_LOCAL_MACHINE, L"SOFTWARE\\Valve\\Steam", L"InstallPath", steamRoots );
	steamRoots.push_back( "C:/Program Files (x86)/Steam" );
	steamRoots.push_back( "C:/Program Files/Steam" );
	steamRoots.push_back( "D:/Steam" );
	steamRoots.push_back( "D:/SteamLibrary" );
	steamRoots.push_back( "E:/Steam" );
	steamRoots.push_back( "E:/SteamLibrary" );
#else
	const char *home = getenv( "HOME" );
	if ( home && home[0] )
	{
		const std::string h = NormalizePath( home );
		steamRoots.push_back( h + "/.local/share/Steam" );
		steamRoots.push_back( h + "/.steam/steam" );
		steamRoots.push_back( h + "/.var/app/com.valvesoftware.Steam/.local/share/Steam" );
		steamRoots.push_back( h + "/.var/app/com.valvesoftware.Steam/.steam/steam" );
		steamRoots.push_back( h + "/snap/steam/common/.local/share/Steam" );
		steamRoots.push_back( h + "/Library/Application Support/Steam" );
	}
#endif
}

static bool CheckAnySteamRootPresent()
{
	std::vector<std::string> steamRoots;
	CollectCandidateSteamRoots( steamRoots );
	for ( size_t i = 0; i < steamRoots.size(); ++i )
	{
		if ( IsDirectoryNative( NormalizePath( steamRoots[i] ) ) )
			return true;
	}
	return false;
}

static std::string ResolvePickedWorkshopDir( const std::string &picked )
{
	const std::string norm = NormalizePath( picked );
	const std::string subCandidates[] = {
		norm + "/steamapps/workshop/content/4000",
		norm + "/workshop/content/4000",
		norm + "/content/4000",
		norm + "/4000",
	};
	for ( size_t i = 0; i < ARRAYSIZE( subCandidates ); ++i )
	{
		if ( IsDirectoryNative( subCandidates[i] ) )
			return subCandidates[i];
	}
	return norm;
}

static void ParseSteamLibraryFoldersVdf( const std::string &steamRoot, std::vector<std::string> &outLibraries );

static bool PathExistsNative( const std::string &path )
{
	if ( path.empty() )
		return false;
#ifdef _WIN32
	const std::wstring wpath = ToUnicode( path.c_str() );
	return GetFileAttributesW( wpath.c_str() ) != INVALID_FILE_ATTRIBUTES;
#else
	struct stat st;
	return lstat( path.c_str(), &st ) == 0;
#endif
}

static bool IsDirectoryNative( const std::string &path )
{
	if ( path.empty() )
		return false;
#ifdef _WIN32
	const std::wstring wpath = ToUnicode( path.c_str() );
	const DWORD attr = GetFileAttributesW( wpath.c_str() );
	return attr != INVALID_FILE_ATTRIBUTES && ( attr & FILE_ATTRIBUTE_DIRECTORY ) != 0;
#else
	struct stat st;
	return stat( path.c_str(), &st ) == 0 && S_ISDIR( st.st_mode );
#endif
}

static bool EnsureDirectoryTree( const std::string &path )
{
	const std::string normalized = NormalizePath( path );
	if ( normalized.empty() )
		return false;
	if ( IsDirectoryNative( normalized ) )
		return true;
	const size_t slash = normalized.rfind( '/' );
	if ( slash != std::string::npos && slash > 0 )
	{
		const std::string parent = normalized.substr( 0, slash );
		if ( !( parent.size() == 2 && parent[1] == ':' ) )
		{
			if ( !EnsureDirectoryTree( parent ) )
				return false;
		}
	}
#ifdef _WIN32
	const std::wstring wpath = ToUnicode( normalized.c_str() );
	return CreateDirectoryW( wpath.c_str(), NULL ) != 0 || GetLastError() == ERROR_ALREADY_EXISTS;
#else
	return mkdir( normalized.c_str(), 0755 ) == 0 || IsDirectoryNative( normalized );
#endif
}

static bool ComputeFileMD5( const std::string &path, unsigned char digest[MD5_DIGEST_LENGTH] )
{
#ifdef _WIN32
	const std::wstring wpath = ToUnicode( path.c_str() );
	HANDLE hFile = CreateFileW( wpath.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL );
	if ( hFile == INVALID_HANDLE_VALUE )
		return false;
	MD5Context_t ctx;
	MD5Init( &ctx );
	std::vector<unsigned char> buf( 64 * 1024 );
	DWORD readBytes = 0;
	BOOL ok = TRUE;
	while ( ( ok = ReadFile( hFile, &buf[0], static_cast<DWORD>( buf.size() ), &readBytes, NULL ) ) && readBytes > 0 )
		MD5Update( &ctx, &buf[0], static_cast<unsigned int>( readBytes ) );
	CloseHandle( hFile );
	if ( !ok )
		return false;
	MD5Final( digest, &ctx );
	return true;
#else
	std::ifstream file( path.c_str(), std::ios::binary );
	if ( !file.is_open() )
		return false;
	MD5Context_t ctx;
	MD5Init( &ctx );
	std::vector<unsigned char> buf( 64 * 1024 );
	while ( file.read( reinterpret_cast<char *>( &buf[0] ), buf.size() ) || file.gcount() > 0 )
		MD5Update( &ctx, &buf[0], static_cast<unsigned int>( file.gcount() ) );
	MD5Final( digest, &ctx );
	return true;
#endif
}

static bool CopyFileNative( const std::string &src, const std::string &dst )
{
	unsigned char srcDigest[MD5_DIGEST_LENGTH] = {};
	if ( !ComputeFileMD5( src, srcDigest ) )
		return false;
#ifdef _WIN32
	const std::wstring wsrc = ToUnicode( src.c_str() );
	const std::wstring wdst = ToUnicode( dst.c_str() );
	if ( !CopyFileW( wsrc.c_str(), wdst.c_str(), FALSE ) )
		return false;
	const DWORD dstAttr = GetFileAttributesW( wdst.c_str() );
	if ( dstAttr != INVALID_FILE_ATTRIBUTES && ( dstAttr & FILE_ATTRIBUTE_READONLY ) )
		SetFileAttributesW( wdst.c_str(), dstAttr & ~FILE_ATTRIBUTE_READONLY );
#else
	{
		std::ifstream in( src.c_str(), std::ios::binary );
		if ( !in.is_open() )
			return false;
		std::ofstream out( dst.c_str(), std::ios::binary | std::ios::trunc );
		if ( !out.is_open() )
			return false;
		out << in.rdbuf();
		if ( !out.good() )
			return false;
	}
#endif
	unsigned char dstDigest[MD5_DIGEST_LENGTH] = {};
	if ( !ComputeFileMD5( dst, dstDigest ) || memcmp( srcDigest, dstDigest, MD5_DIGEST_LENGTH ) != 0 )
	{
		Warning( "[HL2SB] addons: MD5 verification failed copying '%s' -> '%s'\n", src.c_str(), dst.c_str() );
		RemovePathSafe( dst );
		return false;
	}
	return true;
}

static bool CopyDirectoryRecursive( const std::string &srcDir, const std::string &dstDir )
{
	if ( !EnsureDirectoryTree( dstDir ) )
		return false;
	bool ok = true;
#ifdef _WIN32
	const std::wstring pattern = ToUnicode( ( srcDir + "/*" ).c_str() );
	WIN32_FIND_DATAW fd;
	HANDLE hFind = FindFirstFileW( pattern.c_str(), &fd );
	if ( hFind == INVALID_HANDLE_VALUE )
		return false;
	do
	{
		if ( wcscmp( fd.cFileName, L"." ) == 0 || wcscmp( fd.cFileName, L".." ) == 0 )
			continue;
		const std::string name = ToUtf8( fd.cFileName );
		const std::string childSrc = srcDir + "/" + name;
		const std::string childDst = dstDir + "/" + name;
		if ( fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY )
			ok &= CopyDirectoryRecursive( childSrc, childDst );
		else
			ok &= CopyFileNative( childSrc, childDst );
	} while ( FindNextFileW( hFind, &fd ) );
	FindClose( hFind );
#else
	DIR *dir = opendir( srcDir.c_str() );
	if ( !dir )
		return false;
	while ( struct dirent *entry = readdir( dir ) )
	{
		if ( strcmp( entry->d_name, "." ) == 0 || strcmp( entry->d_name, ".." ) == 0 )
			continue;
		const std::string childSrc = srcDir + "/" + entry->d_name;
		const std::string childDst = dstDir + "/" + entry->d_name;
		if ( IsDirectoryNative( childSrc ) )
			ok &= CopyDirectoryRecursive( childSrc, childDst );
		else
			ok &= CopyFileNative( childSrc, childDst );
	}
	closedir( dir );
#endif
	return ok;
}

#ifdef _WIN32
struct HL2SBReparseMountPointBuffer
{
	DWORD ReparseTag;
	WORD ReparseDataLength;
	WORD Reserved;
	WORD SubstituteNameOffset;
	WORD SubstituteNameLength;
	WORD PrintNameOffset;
	WORD PrintNameLength;
	WCHAR PathBuffer[1];
};

static bool CreateNtfsJunction( const std::wstring &targetWinPath, const std::wstring &linkWinPath )
{
	if ( !CreateDirectoryW( linkWinPath.c_str(), NULL ) )
		return false;

	HANDLE hDir = CreateFileW( linkWinPath.c_str(), GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
		FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL );
	if ( hDir == INVALID_HANDLE_VALUE )
	{
		RemoveDirectoryW( linkWinPath.c_str() );
		return false;
	}

	const std::wstring substituteName = L"\\??\\" + targetWinPath;
	const std::wstring printName = targetWinPath;
	const WORD substituteBytes = static_cast<WORD>( substituteName.size() * sizeof( WCHAR ) );
	const WORD printBytes = static_cast<WORD>( printName.size() * sizeof( WCHAR ) );
	const size_t totalSize = offsetof( HL2SBReparseMountPointBuffer, PathBuffer ) +
		substituteBytes + sizeof( WCHAR ) + printBytes + sizeof( WCHAR );

	std::vector<BYTE> storage( totalSize, 0 );
	HL2SBReparseMountPointBuffer *reparse = reinterpret_cast<HL2SBReparseMountPointBuffer *>( &storage[0] );
	reparse->ReparseTag = IO_REPARSE_TAG_MOUNT_POINT;
	reparse->ReparseDataLength = static_cast<WORD>( totalSize - 8 );
	reparse->Reserved = 0;
	reparse->SubstituteNameOffset = 0;
	reparse->SubstituteNameLength = substituteBytes;
	reparse->PrintNameOffset = static_cast<WORD>( substituteBytes + sizeof( WCHAR ) );
	reparse->PrintNameLength = printBytes;
	memcpy( reparse->PathBuffer, substituteName.c_str(), substituteBytes );
	memcpy( reinterpret_cast<BYTE *>( reparse->PathBuffer ) + reparse->PrintNameOffset, printName.c_str(), printBytes );

	DWORD returned = 0;
	const BOOL ok = DeviceIoControl( hDir, FSCTL_SET_REPARSE_POINT, reparse, static_cast<DWORD>( totalSize ),
		NULL, 0, &returned, NULL );
	CloseHandle( hDir );
	if ( !ok )
	{
		RemoveDirectoryW( linkWinPath.c_str() );
		return false;
	}
	return true;
}
#endif

static bool SupportsSymlinkOrJunction( const std::string &targetPath )
{
#ifdef _WIN32
	std::string norm = NormalizePath( targetPath );
	std::wstring wroot;
	if ( norm.size() >= 2 && norm[1] == ':' )
		wroot = ToUnicode( ( norm.substr( 0, 2 ) + "/" ).c_str() );
	else if ( norm.compare( 0, 2, "//" ) == 0 )
	{
		const size_t s1 = norm.find( '/', 2 );
		const size_t s2 = s1 != std::string::npos ? norm.find( '/', s1 + 1 ) : std::string::npos;
		if ( s2 != std::string::npos )
			wroot = ToUnicode( ( norm.substr( 0, s2 ) + "/" ).c_str() );
	}
	if ( wroot.empty() )
		return true;
	for ( size_t i = 0; i < wroot.size(); ++i )
		if ( wroot[i] == L'/' )
			wroot[i] = L'\\';
	DWORD fsFlags = 0;
	if ( GetVolumeInformationW( wroot.c_str(), NULL, 0, NULL, NULL, &fsFlags, NULL, 0 ) )
		return ( fsFlags & FILE_SUPPORTS_REPARSE_POINTS ) != 0;
	return true;
#else
	(void)targetPath;
	return true;
#endif
}

static bool CreateDirectoryLinkOrJunction( const std::string &targetDir, const std::string &linkPath )
{
	const size_t slash = linkPath.rfind( '/' );
	if ( slash != std::string::npos && !EnsureDirectoryTree( linkPath.substr( 0, slash ) ) )
		return false;
#ifdef _WIN32
	std::wstring targetW = ToUnicode( targetDir.c_str() );
	std::wstring linkW = ToUnicode( linkPath.c_str() );
	for ( size_t i = 0; i < targetW.size(); ++i )
		if ( targetW[i] == L'/' )
			targetW[i] = L'\\';
	for ( size_t i = 0; i < linkW.size(); ++i )
		if ( linkW[i] == L'/' )
			linkW[i] = L'\\';
	const DWORD kAllowUnprivileged = 0x2;
	if ( CreateSymbolicLinkW( linkW.c_str(), targetW.c_str(), SYMBOLIC_LINK_FLAG_DIRECTORY | kAllowUnprivileged ) )
		return true;
	return CreateNtfsJunction( targetW, linkW );
#else
	return symlink( targetDir.c_str(), linkPath.c_str() ) == 0;
#endif
}

static std::string ExtractJsonStringField( const std::string &json, const char *key )
{
	const std::string token = std::string( "\"" ) + key + "\"";
	size_t pos = json.find( token );
	if ( pos == std::string::npos )
		return std::string();
	pos = json.find( ':', pos + token.size() );
	if ( pos == std::string::npos )
		return std::string();
	pos = json.find( '"', pos + 1 );
	if ( pos == std::string::npos )
		return std::string();
	std::string out;
	for ( size_t i = pos + 1; i < json.size(); ++i )
	{
		const char ch = json[i];
		if ( ch == '\\' && i + 1 < json.size() )
		{
			++i;
			out.push_back( json[i] );
		}
		else if ( ch == '"' )
		{
			break;
		}
		else
		{
			out.push_back( ch );
		}
	}
	return out;
}

static void ParseLibraryFoldersVdfFile( const std::string &vdfPath, std::vector<std::string> &outLibraries )
{
	FILE *fp = OpenFileUtf8( vdfPath, L"r", "r" );
	if ( !fp )
		return;
	char buf[2048];
	while ( fgets( buf, sizeof( buf ), fp ) )
	{
		const std::string line( buf );
		size_t q1 = line.find( '"' );
		if ( q1 == std::string::npos ) continue;
		size_t q2 = line.find( '"', q1 + 1 );
		if ( q2 == std::string::npos ) continue;
		const std::string key = line.substr( q1 + 1, q2 - q1 - 1 );
		if ( V_stricmp( key.c_str(), "path" ) != 0 )
			continue;
		size_t q3 = line.find( '"', q2 + 1 );
		if ( q3 == std::string::npos ) continue;
		size_t q4 = line.find( '"', q3 + 1 );
		if ( q4 == std::string::npos ) continue;
		std::string raw = line.substr( q3 + 1, q4 - q3 - 1 );
		std::string unescaped;
		for ( size_t i = 0; i < raw.size(); ++i )
		{
			if ( raw[i] == '\\' && i + 1 < raw.size() && raw[i + 1] == '\\' )
				++i;
			unescaped.push_back( raw[i] );
		}
		unescaped = NormalizePath( unescaped );
		if ( !unescaped.empty() )
			outLibraries.push_back( unescaped );
	}
	fclose( fp );
}

static void ParseSteamLibraryFoldersVdf( const std::string &steamRoot, std::vector<std::string> &outLibraries )
{
	ParseLibraryFoldersVdfFile( steamRoot + "/steamapps/libraryfolders.vdf", outLibraries );
	ParseLibraryFoldersVdfFile( steamRoot + "/config/libraryfolders.vdf", outLibraries );
}

#ifdef _WIN32
static void QuerySteamRegPath( HKEY rootKey, const wchar_t *subKey, const wchar_t *valueName, std::vector<std::string> &outRoots )
{
	HKEY hKey = NULL;
	if ( RegOpenKeyExW( rootKey, subKey, 0, KEY_READ, &hKey ) != ERROR_SUCCESS )
		return;
	wchar_t buf[MAX_PATH * 2];
	DWORD bufBytes = sizeof( buf ) - sizeof( wchar_t );
	DWORD type = 0;
	if ( RegQueryValueExW( hKey, valueName, NULL, &type, reinterpret_cast<BYTE *>( buf ), &bufBytes ) == ERROR_SUCCESS &&
		( type == REG_SZ || type == REG_EXPAND_SZ ) )
	{
		buf[bufBytes / sizeof( wchar_t )] = L'\0';
		const std::string path = NormalizePath( ToUtf8( buf ) );
		if ( !path.empty() )
			outRoots.push_back( path );
	}
	RegCloseKey( hKey );
}
#endif

static std::vector<std::string> DiscoverSteamWorkshop4000Dirs()
{
	std::vector<std::string> steamRoots;
	CollectCandidateSteamRoots( steamRoots );

	std::vector<std::string> libraries;
	for ( size_t i = 0; i < steamRoots.size(); ++i )
	{
		const std::string root = NormalizePath( steamRoots[i] );
		if ( root.empty() )
			continue;
		libraries.push_back( root );
		ParseSteamLibraryFoldersVdf( root, libraries );
	}

	std::vector<std::string> candidates;
	// Also check if the game itself resides inside a steamapps/common/... tree.
	const char *gameDir = engine ? engine->GetGameDirectory() : NULL;
	if ( gameDir && gameDir[0] )
	{
		std::string cur = NormalizePath( gameDir );
		for ( int depth = 0; depth < 5; ++depth )
		{
			const size_t slash = cur.rfind( '/' );
			if ( slash == std::string::npos )
				break;
			cur = cur.substr( 0, slash );
			candidates.push_back( cur + "/workshop/content/4000" );
			candidates.push_back( cur + "/steamapps/workshop/content/4000" );
		}
	}

	for ( size_t i = 0; i < libraries.size(); ++i )
		candidates.push_back( libraries[i] + "/steamapps/workshop/content/4000" );

	std::vector<std::string> found;
	std::set<std::string> seen;
	for ( size_t i = 0; i < candidates.size(); ++i )
	{
		const std::string norm = NormalizePath( candidates[i] );
		char lowerKey[MAX_PATH * 2];
		V_strncpy( lowerKey, norm.c_str(), sizeof( lowerKey ) );
		V_strlower( lowerKey );
		if ( seen.insert( lowerKey ).second && IsDirectoryNative( norm ) )
			found.push_back( norm );
	}
	return found;
}

struct SteamWorkshopEntry
{
	std::string id;
	std::string title;
	std::string sourceDir;
	WorkshopImportStatus status;
	bool isLegacyBin;
	uint64 sizeBytes;
	time_t mtime;
};

static std::string ReadWorkshopItemTitle( const std::string &itemDir, const std::string &wsid )
{
	HL2SBLocalGMAMetadata metadata;
#ifdef _WIN32
	const std::wstring pattern = ToUnicode( ( itemDir + "/*" ).c_str() );
	WIN32_FIND_DATAW fd;
	HANDLE hFind = FindFirstFileW( pattern.c_str(), &fd );
	if ( hFind != INVALID_HANDLE_VALUE )
	{
		do
		{
			if ( !( fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ) )
			{
				const std::string name = ToUtf8( fd.cFileName );
				if ( IsWorkshopArchiveFileName( name.c_str() ) )
				{
					const std::string archivePath = itemDir + "/" + name;
					if ( HL2SB_ReadLocalGMAMetadata( archivePath.c_str(), metadata ) && !metadata.title.empty() )
						break;
				}
			}
		} while ( FindNextFileW( hFind, &fd ) );
		FindClose( hFind );
	}
#else
	DIR *dir = opendir( itemDir.c_str() );
	if ( dir )
	{
		while ( struct dirent *entry = readdir( dir ) )
		{
			if ( IsWorkshopArchiveFileName( entry->d_name ) )
			{
				const std::string archivePath = itemDir + "/" + entry->d_name;
				if ( HL2SB_ReadLocalGMAMetadata( archivePath.c_str(), metadata ) && !metadata.title.empty() )
					break;
			}
		}
		closedir( dir );
	}
#endif
	if ( !metadata.title.empty() )
		return metadata.title;

	FILE *jsonFp = OpenFileUtf8( itemDir + "/addon.json", L"rb", "rb" );
	if ( jsonFp )
	{
		char chunk[4096];
		std::string contents;
		size_t n = 0;
		while ( ( n = fread( chunk, 1, sizeof( chunk ), jsonFp ) ) > 0 && contents.size() < 65536 )
			contents.append( chunk, n );
		fclose( jsonFp );
		const std::string title = ExtractJsonStringField( contents, "title" );
		if ( !title.empty() )
			return title;
	}
	return wsid;
}

static void ScanWorkshopDirectory( const std::string &workshopDir,
	std::vector<SteamWorkshopEntry> &entries, std::set<std::string> &seenIds )
{
	// Handle picking a single Workshop item directory directly (e.g. .../4000/<wsid>).
	const std::string base = GetBaseName( workshopDir );
	if ( HL2SB_IsWorkshopAddonId( base.c_str() ) && HasWorkshopItemPayload( workshopDir ) && seenIds.insert( base ).second )
	{
		SteamWorkshopEntry item;
		item.id = base;
		item.sourceDir = workshopDir;
		item.title = ReadWorkshopItemTitle( workshopDir, base );
		item.status = CheckWorkshopAddonStatus( base, workshopDir );
		item.isLegacyBin = !FindLegacyBinInDir( workshopDir ).empty();
		item.sizeBytes = 0;
		item.mtime = 0;
		bool dummyLegacy = false;
		if ( !GetWorkshopArchiveStamp( workshopDir, item.sizeBytes, item.mtime, dummyLegacy ) )
			GetDirectoryStatsNative( workshopDir, item.sizeBytes, item.mtime );
		entries.push_back( item );
		return;
	}

#ifdef _WIN32
	const std::wstring pattern = ToUnicode( ( workshopDir + "/*" ).c_str() );
	WIN32_FIND_DATAW fd;
	HANDLE hFind = FindFirstFileW( pattern.c_str(), &fd );
	if ( hFind == INVALID_HANDLE_VALUE )
		return;
	do
	{
		if ( !( fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ) )
			continue;
		const std::string name = ToUtf8( fd.cFileName );
		const std::string itemPath = workshopDir + "/" + name;
		if ( !HL2SB_IsWorkshopAddonId( name.c_str() ) || !HasAnyDirectoryEntries( itemPath ) || !seenIds.insert( name ).second )
			continue;
		SteamWorkshopEntry item;
		item.id = name;
		item.sourceDir = itemPath;
		item.title = ReadWorkshopItemTitle( item.sourceDir, name );
		item.status = CheckWorkshopAddonStatus( name, item.sourceDir );
		item.isLegacyBin = !FindLegacyBinInDir( item.sourceDir ).empty();
		item.sizeBytes = 0;
		item.mtime = 0;
		bool dummyLegacy = false;
		if ( !GetWorkshopArchiveStamp( item.sourceDir, item.sizeBytes, item.mtime, dummyLegacy ) )
			GetDirectoryStatsNative( item.sourceDir, item.sizeBytes, item.mtime );
		entries.push_back( item );
	} while ( FindNextFileW( hFind, &fd ) );
	FindClose( hFind );
#else
	DIR *dir = opendir( workshopDir.c_str() );
	if ( !dir )
		return;
	while ( struct dirent *entry = readdir( dir ) )
	{
		const std::string name = entry->d_name;
		if ( !HL2SB_IsWorkshopAddonId( name.c_str() ) )
			continue;
		const std::string full = workshopDir + "/" + name;
		if ( !IsDirectoryNative( full ) || !HasAnyDirectoryEntries( full ) || !seenIds.insert( name ).second )
			continue;
		SteamWorkshopEntry item;
		item.id = name;
		item.sourceDir = full;
		item.title = ReadWorkshopItemTitle( full, name );
		item.status = CheckWorkshopAddonStatus( name, full );
		item.isLegacyBin = !FindLegacyBinInDir( full ).empty();
		item.sizeBytes = 0;
		item.mtime = 0;
		bool dummyLegacy = false;
		if ( !GetWorkshopArchiveStamp( full, item.sizeBytes, item.mtime, dummyLegacy ) )
			GetDirectoryStatsNative( full, item.sizeBytes, item.mtime );
		entries.push_back( item );
	}
	closedir( dir );
#endif
}

static std::string ResolveExistingAddonLocation( const std::string &id, bool isWorkshop, bool &outIsSymlink )
{
	outIsSymlink = false;
	const std::string contentDir = GetContentModDirectory();
	const std::string workshopDir = GetContentWorkshopModDirectory();
	const std::string addonsDir = GetAddonsDirectory();

	std::vector<std::string> candidates;
	if ( isWorkshop )
	{
		if ( !workshopDir.empty() )
		{
			candidates.push_back( workshopDir + "/" + id );
			candidates.push_back( workshopDir + "/" + id + ".gma" );
		}
		if ( !contentDir.empty() )
		{
			candidates.push_back( contentDir + "/" + id );
			candidates.push_back( contentDir + "/" + id + ".gma" );
		}
	}
	if ( !addonsDir.empty() )
	{
		candidates.push_back( addonsDir + "/" + id );
		candidates.push_back( addonsDir + "/" + id + ".gma" );
	}

	for ( size_t i = 0; i < candidates.size(); ++i )
	{
		if ( PathExistsNative( candidates[i] ) )
		{
			outIsSymlink = IsReparseOrSymlink( candidates[i] );
			return candidates[i];
		}
	}
	return std::string();
}

static void RemoveWorkshopImportCopiesAndCache( const std::string &wsid )
{
	if ( !HL2SB_IsWorkshopAddonId( wsid.c_str() ) )
		return;

	HL2SB_UnmountWorkshopAddon( wsid.c_str() );
	const std::string contentDir = GetContentModDirectory();
	const std::string workshopDir = GetContentWorkshopModDirectory();
	const std::string addonsDir = GetAddonsDirectory();
	const std::string cacheDir = GetCacheWorkshopDirectory();

	const std::string targets[] = {
		contentDir.empty() ? "" : ( contentDir + "/" + wsid ),
		contentDir.empty() ? "" : ( contentDir + "/" + wsid + ".gma" ),
		workshopDir.empty() ? "" : ( workshopDir + "/" + wsid ),
		workshopDir.empty() ? "" : ( workshopDir + "/" + wsid + ".gma" ),
		addonsDir.empty() ? "" : ( addonsDir + "/" + wsid ),
		addonsDir.empty() ? "" : ( addonsDir + "/" + wsid + ".gma" ),
		cacheDir.empty() ? "" : ( cacheDir + "/" + wsid + ".gma" ),
	};
	for ( size_t i = 0; i < ARRAYSIZE( targets ); ++i )
	{
		if ( !targets[i].empty() && PathExistsNative( targets[i] ) )
		{
			filesystem->RemoveSearchPath( targets[i].c_str(), "MOD" );
			filesystem->RemoveSearchPath( targets[i].c_str(), "GAME" );
			RemovePathSafe( targets[i] );
		}
	}
}

static void RemoveDisabledListEntries( const std::string &id, bool isWorkshop )
{
	if ( id.empty() )
		return;
	HL2SB_LoadDisabledAddons();
	if ( HL2SB_FindDisabledAddon( s_DisabledAddons, id.c_str() ) >= 0 )
	{
		for ( int i = s_DisabledAddons.Count() - 1; i >= 0; --i )
		{
			if ( !V_stricmp( s_DisabledAddons[i].String(), id.c_str() ) )
				s_DisabledAddons.Remove( i );
		}
		HL2SB_WriteDisabledAddons( s_DisabledAddons );
	}
	if ( isWorkshop && HL2SB_IsGarrysModGameDirectory() && HL2SB_IsWorkshopAddonId( id.c_str() ) )
	{
		HL2SB_LoadDisabledWorkshopAddons( true );
		if ( s_WorkshopDisabledValid && HL2SB_FindDisabledAddon( s_DisabledWorkshopAddons, id.c_str() ) >= 0 )
		{
			for ( int i = s_DisabledWorkshopAddons.Count() - 1; i >= 0; --i )
			{
				if ( !V_stricmp( s_DisabledWorkshopAddons[i].String(), id.c_str() ) )
					s_DisabledWorkshopAddons.Remove( i );
			}
			HL2SB_SaveWorkshopDisabledAddons( s_DisabledWorkshopAddons );
		}
	}
}

static void ScanBrokenLinksInDirectory( const std::string &dirPath, bool workshopOnly,
	std::vector<HL2SBBrokenAddonLink> &out, std::set<std::string> &seenPaths )
{
	if ( dirPath.empty() || !IsDirectoryNative( dirPath ) )
		return;
	const std::string cacheDir = GetCacheWorkshopDirectory();
#ifdef _WIN32
	const std::wstring pattern = ToUnicode( ( dirPath + "/*" ).c_str() );
	WIN32_FIND_DATAW fd;
	HANDLE hFind = FindFirstFileW( pattern.c_str(), &fd );
	if ( hFind == INVALID_HANDLE_VALUE )
		return;
	do
	{
		if ( wcscmp( fd.cFileName, L"." ) == 0 || wcscmp( fd.cFileName, L".." ) == 0 )
			continue;
		if ( !( fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT ) )
			continue;
		const std::string name = ToUtf8( fd.cFileName );
		if ( workshopOnly && !HL2SB_IsWorkshopAddonId( name.c_str() ) )
			continue;
		const std::string full = dirPath + "/" + name;
		if ( !HL2SB_IsBrokenSymlink( full.c_str() ) )
			continue;
		char lower[MAX_PATH * 2];
		V_strncpy( lower, full.c_str(), sizeof( lower ) );
		V_strlower( lower );
		if ( !seenPaths.insert( lower ).second )
			continue;
		HL2SBBrokenAddonLink entry;
		entry.path = full;
		entry.name = name;
		entry.target = HL2SB_GetSymlinkTarget( full.c_str() );
		entry.isWorkshop = HL2SB_IsWorkshopAddonId( name.c_str() );
		if ( entry.isWorkshop && !cacheDir.empty() )
		{
			const std::string cacheGma = cacheDir + "/" + name + ".gma";
			if ( PathExistsNative( cacheGma ) )
			{
				HL2SBLocalGMAMetadata meta;
				if ( HL2SB_ReadLocalGMAMetadata( cacheGma.c_str(), meta ) )
					entry.title = meta.title;
			}
		}
		out.push_back( entry );
	} while ( FindNextFileW( hFind, &fd ) );
	FindClose( hFind );
#else
	DIR *dir = opendir( dirPath.c_str() );
	if ( !dir )
		return;
	while ( struct dirent *entry = readdir( dir ) )
	{
		if ( strcmp( entry->d_name, "." ) == 0 || strcmp( entry->d_name, ".." ) == 0 )
			continue;
		const std::string name = entry->d_name;
		if ( workshopOnly && !HL2SB_IsWorkshopAddonId( name.c_str() ) )
			continue;
		const std::string full = dirPath + "/" + name;
		if ( !HL2SB_IsBrokenSymlink( full.c_str() ) )
			continue;
		if ( !seenPaths.insert( full ).second )
			continue;
		HL2SBBrokenAddonLink item;
		item.path = full;
		item.name = name;
		item.target = HL2SB_GetSymlinkTarget( full.c_str() );
		item.isWorkshop = HL2SB_IsWorkshopAddonId( name.c_str() );
		if ( item.isWorkshop && !cacheDir.empty() )
		{
			const std::string cacheGma = cacheDir + "/" + name + ".gma";
			if ( PathExistsNative( cacheGma ) )
			{
				HL2SBLocalGMAMetadata meta;
				if ( HL2SB_ReadLocalGMAMetadata( cacheGma.c_str(), meta ) )
					item.title = meta.title;
			}
		}
		out.push_back( item );
	}
	closedir( dir );
#endif
}

}

static void CollectBrokenAddonLinks( std::vector<HL2SBBrokenAddonLink> &out )
{
	out.clear();
	std::set<std::string> seenPaths;
	ScanBrokenLinksInDirectory( GetContentWorkshopModDirectory(), true, out, seenPaths );
	ScanBrokenLinksInDirectory( GetContentModDirectory(), true, out, seenPaths );
	ScanBrokenLinksInDirectory( GetAddonsDirectory(), false, out, seenPaths );
}

namespace {

#ifdef _WIN32
static bool PickLocalFolderWin32( std::string &outFolder )
{
	const HRESULT hrInit = CoInitializeEx( NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE );
	IFileOpenDialog *pDialog = NULL;
	HRESULT hr = CoCreateInstance( CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS( &pDialog ) );
	bool ok = false;
	if ( SUCCEEDED( hr ) && pDialog )
	{
		DWORD options = 0;
		if ( SUCCEEDED( pDialog->GetOptions( &options ) ) )
			pDialog->SetOptions( options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST );
		if ( SUCCEEDED( pDialog->Show( NULL ) ) )
		{
			IShellItem *pItem = NULL;
			if ( SUCCEEDED( pDialog->GetResult( &pItem ) ) && pItem )
			{
				PWSTR pszPath = NULL;
				if ( SUCCEEDED( pItem->GetDisplayName( SIGDN_FILESYSPATH, &pszPath ) ) && pszPath )
				{
					outFolder = NormalizePath( ToUtf8( pszPath ) );
					CoTaskMemFree( pszPath );
					ok = !outFolder.empty();
				}
				pItem->Release();
			}
		}
		pDialog->Release();
	}
	if ( SUCCEEDED( hrInit ) )
		CoUninitialize();
	return ok;
}

static bool PickLocalGmaFilesWin32( std::vector<std::string> &outFiles )
{
	const HRESULT hrInit = CoInitializeEx( NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE );
	IFileOpenDialog *pDialog = NULL;
	HRESULT hr = CoCreateInstance( CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS( &pDialog ) );
	bool ok = false;
	if ( SUCCEEDED( hr ) && pDialog )
	{
		DWORD options = 0;
		if ( SUCCEEDED( pDialog->GetOptions( &options ) ) )
			pDialog->SetOptions( options | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_ALLOWMULTISELECT );
		const COMDLG_FILTERSPEC filters[] = {
			{ L"GMA Addons (*.gma)", L"*.gma" },
			{ L"All Files (*.*)", L"*.*" }
		};
		pDialog->SetFileTypes( ARRAYSIZE( filters ), filters );
		if ( SUCCEEDED( pDialog->Show( NULL ) ) )
		{
			IShellItemArray *pItems = NULL;
			if ( SUCCEEDED( pDialog->GetResults( &pItems ) ) && pItems )
			{
				DWORD count = 0;
				pItems->GetCount( &count );
				for ( DWORD i = 0; i < count; ++i )
				{
					IShellItem *pItem = NULL;
					if ( SUCCEEDED( pItems->GetItemAt( i, &pItem ) ) && pItem )
					{
						PWSTR pszPath = NULL;
						if ( SUCCEEDED( pItem->GetDisplayName( SIGDN_FILESYSPATH, &pszPath ) ) && pszPath )
						{
							const std::string file = NormalizePath( ToUtf8( pszPath ) );
							CoTaskMemFree( pszPath );
							if ( !file.empty() )
								outFiles.push_back( file );
						}
						pItem->Release();
					}
				}
				pItems->Release();
				ok = !outFiles.empty();
			}
		}
		pDialog->Release();
	}
	if ( SUCCEEDED( hrInit ) )
		CoUninitialize();
	return ok;
}
#endif

class CHL2SBNativeAddonsDialog;

class CHL2SBNativeAddonList : public vgui::ListPanel
{
	DECLARE_CLASS_SIMPLE( CHL2SBNativeAddonList, vgui::ListPanel );

public:
	CHL2SBNativeAddonList( vgui::Panel *parent, vgui::CheckButton *multiSelect ) :
		BaseClass( parent, "AddonList" ), m_pMultiSelect( multiSelect )
	{
		SetMultiselectEnabled( true );
		SetIgnoreDoubleClick( true );
	}

protected:
	void OnMousePressed( vgui::MouseCode code ) OVERRIDE
	{
		if ( code != MOUSE_LEFT || !m_pMultiSelect->IsSelected() )
		{
			BaseClass::OnMousePressed( code );
			return;
		}

		int x, y, row, column;
		vgui::input()->GetCursorPos( x, y );
		if ( !GetCellAtPos( x, y, row, column ) )
			return;
		const int id = GetItemIDFromRow( row );
		if ( !IsValidItemID( id ) )
			return;
		RequestFocus();
		if ( !IsItemSelected( id ) )
		{
			AddSelectedItem( id );
			return;
		}

		CUtlVector<int> remaining;
		for ( int i = 0; i < GetSelectedItemsCount(); ++i )
		{
			const int selected = GetSelectedItem( i );
			if ( selected != id )
				remaining.AddToTail( selected );
		}
		ClearSelectedItems();
		for ( int i = 0; i < remaining.Count(); ++i )
			AddSelectedItem( remaining[i] );
		Repaint();
	}

private:
	vgui::CheckButton *m_pMultiSelect;
};

class CHL2SBWorkshopImportDialog : public vgui::Frame
{
	DECLARE_CLASS_SIMPLE( CHL2SBWorkshopImportDialog, vgui::Frame );

public:
	CHL2SBWorkshopImportDialog( vgui::Panel *pParent, vgui::Panel *pOwner ) :
		BaseClass( pParent, "WorkshopImportDialog" )
	{
		m_pOwner.Set( pOwner );
		SetTitle( "#HL2SB_NativeAddons_WorkshopTitle", false );
		SetSizeable( true );
		SetMinimizeButtonVisible( false );
		SetMaximizeButtonVisible( true );
		SetDeleteSelfOnClose( true );

		int screenWidth, screenHeight;
		vgui::surface()->GetScreenSize( screenWidth, screenHeight );
		SetMinimumSize( MIN( 540, screenWidth - 24 ), MIN( 380, screenHeight - 24 ) );
		SetSize( MIN( 800, screenWidth - 24 ), MIN( 560, screenHeight - 24 ) );

		m_pSearchLabel = new vgui::Label( this, "WorkshopSearchLabel", "#HL2SB_NativeAddons_Search" );
		m_pSearch = new vgui::TextEntry( this, "WorkshopSearch" );
		m_pSearch->SetMaximumCharCount( 255 );
		m_pSearch->SetAllowNonAsciiCharacters( true );
		m_pSearch->AddActionSignalTarget( this );
		m_pBrowse = new vgui::Button( this, "BrowseWorkshop", "#HL2SB_NativeAddons_BrowseFolder", this, "browse" );
		m_pFullscreen = new vgui::Button( this, "ToggleFullscreen", "#HL2SB_NativeAddons_Fullscreen", this, "toggle_fullscreen" );

		m_pMultiSelect = new vgui::CheckButton( this, "WorkshopMultiSelect", "#HL2SB_NativeAddons_MultiSelect" );
		m_pSelectAll = new vgui::Button( this, "WorkshopSelectAll", "#HL2SB_NativeAddons_SelectVisible", this, "selectall" );
		m_pDeselectAll = new vgui::Button( this, "WorkshopDeselectAll", "#HL2SB_NativeAddons_ClearSelection", this, "deselectall" );
		m_pFilter = new vgui::ComboBox( this, "WorkshopFilter", 6, false );
		m_pFilter->AddItem( "#HL2SB_NativeAddons_FilterAll", NULL );
		m_pFilter->AddItem( "#HL2SB_NativeAddons_FilterAvailable", NULL );
		m_pFilter->AddItem( "#HL2SB_NativeAddons_FilterImported", NULL );
		m_pFilter->AddItem( "#HL2SB_NativeAddons_FilterOutdated", NULL );
		m_pFilter->AddItem( "#HL2SB_NativeAddons_FilterBroken", NULL );
		m_pFilter->AddItem( "#HL2SB_NativeAddons_FilterIncomplete", NULL );
		m_pFilter->SilentActivateItemByRow( 0 );
		m_pFilter->AddActionSignalTarget( this );
		m_pSort = new vgui::ComboBox( this, "WorkshopSort", 6, false );
		PopulateSortComboBox( m_pSort );
		m_pSort->AddActionSignalTarget( this );

		m_pList = new CHL2SBNativeAddonList( this, m_pMultiSelect );
		m_pList->AddActionSignalTarget( this );
		ConfigureAddonListColumns( m_pList, GetWide() );

		m_pStatus = new vgui::Label( this, "WorkshopStatus", "" );
		m_pExtractLegacy = new vgui::CheckButton( this, "ExtractLegacy", "#HL2SB_NativeAddons_ExtractLegacy" );
		m_pSymlink = new vgui::Button( this, "ImportSymlink", "#HL2SB_NativeAddons_ImportSymlink", this, "import_symlink" );
		m_pCopy = new vgui::Button( this, "ImportCopy", "#HL2SB_NativeAddons_ImportCopy", this, "import_copy" );
		m_pClose = new vgui::Button( this, "Close", "#GameUI_Close", this, "Close" );
	}

	void ScanDefaultDirs()
	{
		m_WorkshopDirs = DiscoverSteamWorkshop4000Dirs();
		ReloadList();
	}

protected:
	void PerformLayout() OVERRIDE
	{
		BaseClass::PerformLayout();
#ifdef __ANDROID__
		const int buttonHeight = 42;
#else
		const int buttonHeight = 28;
#endif
		const int contentWidth = GetWide() - 24;
		const int searchLabelWidth = MIN( 72, contentWidth / 6 );
		const int browseWidth = MIN( 128, contentWidth / 4 );
		const int fullWidth = MIN( 84, contentWidth / 6 );
		const int multiWidth = MIN( 84, contentWidth / 7 );
		const int selBtnWidth = MIN( 96, MAX( 60, ( contentWidth - multiWidth - 32 ) / 6 ) );
		const int comboAvail = MAX( 160, contentWidth - multiWidth - 2 * selBtnWidth - 32 );
		const int filterWidth = comboAvail / 2;
		const int sortWidth = comboAvail - filterWidth;
		const int actionWidth = MIN( 220, ( contentWidth - 116 ) / 2 );
		const int closeWidth = MIN( 100, contentWidth / 5 );
		const int buttonY = GetTall() - buttonHeight - 12;
		const int listY = 40 + 2 * buttonHeight;

		m_pSearchLabel->SetBounds( 12, 28, searchLabelWidth, buttonHeight );
		m_pSearch->SetBounds( 20 + searchLabelWidth, 28, MAX( 60, contentWidth - searchLabelWidth - browseWidth - fullWidth - 24 ), buttonHeight );
		m_pBrowse->SetBounds( GetWide() - 12 - fullWidth - 8 - browseWidth, 28, browseWidth, buttonHeight );
		m_pFullscreen->SetBounds( GetWide() - 12 - fullWidth, 28, fullWidth, buttonHeight );
		m_pMultiSelect->SetBounds( 12, 34 + buttonHeight, multiWidth, buttonHeight );
		m_pSelectAll->SetBounds( 20 + multiWidth, 34 + buttonHeight, selBtnWidth, buttonHeight );
		m_pDeselectAll->SetBounds( 28 + multiWidth + selBtnWidth, 34 + buttonHeight, selBtnWidth, buttonHeight );
		m_pFilter->SetBounds( 36 + multiWidth + 2 * selBtnWidth, 34 + buttonHeight, filterWidth, buttonHeight );
		m_pSort->SetBounds( 44 + multiWidth + 2 * selBtnWidth + filterWidth, 34 + buttonHeight, sortWidth, buttonHeight );
		const int extractHeight = m_bHasLegacyItems ? 24 : 0;
		m_pList->SetBounds( 12, listY, contentWidth, MAX( 1, buttonY - 32 - extractHeight - listY ) );
		m_pStatus->SetBounds( 12, buttonY - 28 - extractHeight, contentWidth, 22 );
		m_pExtractLegacy->SetVisible( m_bHasLegacyItems );
		if ( m_bHasLegacyItems )
			m_pExtractLegacy->SetBounds( 12, buttonY - 28, contentWidth, 22 );
		m_pSymlink->SetBounds( 12, buttonY, actionWidth, buttonHeight );
		m_pCopy->SetBounds( 20 + actionWidth, buttonY, actionWidth, buttonHeight );
		m_pClose->SetBounds( GetWide() - 12 - closeWidth, buttonY, closeWidth, buttonHeight );
	}

	void OnThink() OVERRIDE
	{
		BaseClass::OnThink();
		if ( m_bUpdateSelection )
			UpdateButtons();
	}

	void OnCommand( const char *command ) OVERRIDE
	{
		if ( !V_stricmp( command, "selectall" ) )
		{
			m_pMultiSelect->SetSelected( true );
			const int count = m_pList->GetItemCount();
			for ( int i = 0; i < count; ++i )
			{
				const int item = m_pList->GetItemIDFromRow( i );
				if ( !m_pList->IsItemSelected( item ) )
					m_pList->AddSelectedItem( item );
			}
			m_pList->Repaint();
			UpdateButtons();
			return;
		}
		if ( !V_stricmp( command, "deselectall" ) )
		{
			m_pList->ClearSelectedItems();
			m_pList->Repaint();
			UpdateButtons();
			return;
		}
		if ( !V_stricmp( command, "browse" ) )
		{
#ifdef _WIN32
			std::string picked;
			if ( PickLocalFolderWin32( picked ) )
			{
				m_WorkshopDirs.clear();
				m_WorkshopDirs.push_back( ResolvePickedWorkshopDir( picked ) );
				ReloadList();
			}
#else
			vgui::DirectorySelectDialog *pDlg = new vgui::DirectorySelectDialog( this, "#HL2SB_NativeAddons_BrowseFolder" );
			pDlg->AddActionSignalTarget( this );
			pDlg->DoModal();
#endif
			return;
		}
		if ( !V_stricmp( command, "toggle_fullscreen" ) || !V_stricmp( command, "maximize" ) )
		{
			ToggleAddonFrameFullscreen( this, m_pFullscreen, m_bFullscreen,
				m_iRestoreX, m_iRestoreY, m_iRestoreW, m_iRestoreH );
			return;
		}
		if ( !V_stricmp( command, "confirm_import_overwrite" ) )
		{
			ExecuteImport( m_bPendingSymlink, true );
			return;
		}
		if ( !V_stricmp( command, "confirm_import_skip" ) )
		{
			ExecuteImport( m_bPendingSymlink, false );
			return;
		}
		const bool symlinkMode = !V_stricmp( command, "import_symlink" );
		if ( symlinkMode || !V_stricmp( command, "import_copy" ) )
		{
			StartImport( symlinkMode );
			return;
		}
		BaseClass::OnCommand( command );
	}

private:
	MESSAGE_FUNC( OnMaximize, "Maximize" )
	{
		ToggleAddonFrameFullscreen( this, m_pFullscreen, m_bFullscreen,
			m_iRestoreX, m_iRestoreY, m_iRestoreW, m_iRestoreH );
	}

	MESSAGE_FUNC( OnTextChanged, "TextChanged" )
	{
		const int activeSort = m_pSort ? m_pSort->GetActiveItem() : ADDON_SORT_NAME_ASC;
		if ( activeSort >= 0 && activeSort != m_iSortMode )
		{
			m_iSortMode = activeSort;
			ApplySortModeToList( m_pList, m_iSortMode );
		}
		ApplySearch();
	}

	MESSAGE_FUNC( OnItemSelected, "ItemSelected" )
	{
		m_bUpdateSelection = true;
	}

	MESSAGE_FUNC( OnItemDeselected, "ItemDeselected" )
	{
		m_bUpdateSelection = true;
	}

	MESSAGE_FUNC_CHARPTR( OnDirectorySelected, "DirectorySelected", dir )
	{
		if ( dir && dir[0] )
		{
			m_WorkshopDirs.clear();
			m_WorkshopDirs.push_back( ResolvePickedWorkshopDir( NormalizePath( dir ) ) );
			ReloadList();
		}
	}

	void ReloadList()
	{
		m_pList->RemoveAll();
		std::vector<SteamWorkshopEntry> entries;
		std::set<std::string> seenIds;
		for ( size_t i = 0; i < m_WorkshopDirs.size(); ++i )
			ScanWorkshopDirectory( m_WorkshopDirs[i], entries, seenIds );

		const wchar_t *availText = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_Available" );
		const wchar_t *availLegacyText = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_AvailableLegacy" );
		const wchar_t *importedText = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_Imported" );
		const wchar_t *importedLinkText = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_ImportedLink" );
		const wchar_t *outdatedText = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_UpdateAvailable" );
		const wchar_t *brokenLinkText = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_BrokenLink" );
		const wchar_t *incompleteText = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_NotDownloaded" );
		m_bHasLegacyItems = false;
		for ( size_t i = 0; i < entries.size(); ++i )
		{
			const SteamWorkshopEntry &entry = entries[i];
			if ( entry.isLegacyBin )
				m_bHasLegacyItems = true;
			KeyValues::AutoDelete row( entry.id.c_str() );
			row->SetString( "srcdir", entry.sourceDir.c_str() );
			row->SetInt( "status", static_cast<int>( entry.status ) );
			row->SetBool( "legacy", entry.isLegacyBin );
			row->SetBool( "imported", entry.status == WORKSHOP_STATUS_IMPORTED_COPY ||
				entry.status == WORKSHOP_STATUS_IMPORTED_LINK || entry.status == WORKSHOP_STATUS_OUTDATED );
			row->SetWString( "addon", ToUnicode( entry.title.c_str() ).c_str() );
			row->SetWString( "id", ToUnicode( entry.id.c_str() ).c_str() );
			PopulateRowSizeAndDate( row, entry.sizeBytes, entry.mtime );
			const wchar_t *stateLabel = entry.isLegacyBin
				? ( availLegacyText ? availLegacyText : L"Available (Legacy Compressed)" )
				: ( availText ? availText : L"Available" );
			if ( entry.status == WORKSHOP_STATUS_IMPORTED_LINK )
				stateLabel = importedLinkText ? importedLinkText : L"Imported (Link)";
			else if ( entry.status == WORKSHOP_STATUS_IMPORTED_COPY )
				stateLabel = importedText ? importedText : L"Imported";
			else if ( entry.status == WORKSHOP_STATUS_OUTDATED )
				stateLabel = outdatedText ? outdatedText : L"Update Available";
			else if ( entry.status == WORKSHOP_STATUS_BROKEN_LINK )
				stateLabel = brokenLinkText ? brokenLinkText : L"Broken Link";
			else if ( entry.status == WORKSHOP_STATUS_INCOMPLETE )
				stateLabel = incompleteText ? incompleteText : L"Incomplete";
			row->SetWString( "state", stateLabel );
			const std::wstring search = ToUnicode( ( entry.id + "\n" + entry.title ).c_str() );
			CUtlVector<wchar_t> filter;
			filter.CopyArray( search.c_str(), search.size() + 1 );
			row->SetWString( "search", V_wcslower( filter.Base() ) );
			m_pList->AddItem( row, 0, false, false );
		}

		ApplySortModeToList( m_pList, m_iSortMode );
		m_pList->ResetScrollBar();
		ApplySearch();
		if ( m_WorkshopDirs.empty() )
			m_pStatus->SetText( CheckAnySteamRootPresent() ? "#HL2SB_NativeAddons_WorkshopNotFound" : "#HL2SB_NativeAddons_SteamNotFound" );
		else if ( entries.empty() )
			m_pStatus->SetText( "#HL2SB_NativeAddons_WorkshopNotFound" );
		else
			m_pStatus->SetText( ToUnicode( m_WorkshopDirs[0].c_str() ).c_str() );
		if ( !m_bHasLegacyItems )
			m_pExtractLegacy->SetSelected( false );
		InvalidateLayout();
		UpdateButtons();
	}

	enum WorkshopFilterMode
	{
		WORKSHOP_FILTER_ALL = 0,
		WORKSHOP_FILTER_AVAILABLE,
		WORKSHOP_FILTER_IMPORTED,
		WORKSHOP_FILTER_OUTDATED,
		WORKSHOP_FILTER_BROKEN,
		WORKSHOP_FILTER_INCOMPLETE
	};

	bool MatchesWorkshopFilter( KeyValues *row ) const
	{
		const int filterMode = m_pFilter ? m_pFilter->GetActiveItem() : WORKSHOP_FILTER_ALL;
		const int status = row->GetInt( "status", WORKSHOP_STATUS_AVAILABLE );
		switch ( filterMode )
		{
		case WORKSHOP_FILTER_AVAILABLE:
			return status == WORKSHOP_STATUS_AVAILABLE;
		case WORKSHOP_FILTER_IMPORTED:
			return status == WORKSHOP_STATUS_IMPORTED_COPY ||
				status == WORKSHOP_STATUS_IMPORTED_LINK || status == WORKSHOP_STATUS_OUTDATED;
		case WORKSHOP_FILTER_OUTDATED:
			return status == WORKSHOP_STATUS_OUTDATED;
		case WORKSHOP_FILTER_BROKEN:
			return status == WORKSHOP_STATUS_BROKEN_LINK;
		case WORKSHOP_FILTER_INCOMPLETE:
			return status == WORKSHOP_STATUS_INCOMPLETE;
		case WORKSHOP_FILTER_ALL:
		default:
			return true;
		}
	}

	void ApplySearch()
	{
		const std::wstring search = TrimSearchQueryW( m_pSearch );
		const bool hasFilter = m_pFilter && m_pFilter->GetActiveItem() > 0;
		for ( int item = m_pList->FirstItem(); item != m_pList->InvalidItemID(); item = m_pList->NextItem( item ) )
		{
			KeyValues *row = m_pList->GetItem( item );
			const bool textMatch = search.empty() || wcsstr( row->GetWString( "search" ), search.c_str() );
			m_pList->SetItemVisible( item, textMatch && MatchesWorkshopFilter( row ) );
		}
		const char *emptyToken = m_WorkshopDirs.empty() && !CheckAnySteamRootPresent()
			? "#HL2SB_NativeAddons_SteamNotFound"
			: "#HL2SB_NativeAddons_WorkshopNotFound";
		m_pList->SetEmptyListText( ( search.empty() && !hasFilter ) ? emptyToken : "#HL2SB_NativeAddons_NoMatches" );
		m_pList->SortList();
		m_pList->InvalidateLayout();
		UpdateButtons();
	}

	void UpdateButtons()
	{
		m_bUpdateSelection = false;
		const int selected = m_pList->GetSelectedItemsCount();
		const int total = m_pList->GetItemCount();
		bool anySelectedLegacy = false;
		for ( int i = 0; i < selected; ++i )
		{
			KeyValues *row = m_pList->GetItem( m_pList->GetSelectedItem( i ) );
			if ( row && row->GetBool( "legacy" ) )
			{
				anySelectedLegacy = true;
				break;
			}
		}
		m_pExtractLegacy->SetEnabled( m_bHasLegacyItems && ( selected == 0 || anySelectedLegacy ) );
		m_pSelectAll->SetEnabled( total > 0 && selected < total );
		m_pDeselectAll->SetEnabled( selected > 0 );
		m_pSymlink->SetEnabled( selected > 0 );
		m_pCopy->SetEnabled( selected > 0 );
	}

	void StartImport( bool symlinkMode )
	{
		const std::string contentModDir = GetContentModDirectory();
		if ( contentModDir.empty() || !EnsureDirectoryTree( contentModDir ) )
		{
			m_pStatus->SetText( "#HL2SB_NativeAddons_ImportFailed" );
			return;
		}
		if ( symlinkMode && !m_pExtractLegacy->IsSelected() && !SupportsSymlinkOrJunction( contentModDir ) )
		{
			m_pStatus->SetText( "#HL2SB_NativeAddons_SymlinkUnsupported" );
			return;
		}

		int existingCount = 0;
		int validNewCount = 0;
		int incompleteCount = 0;
		const int count = m_pList->GetSelectedItemsCount();
		for ( int i = 0; i < count; ++i )
		{
			KeyValues *row = m_pList->GetItem( m_pList->GetSelectedItem( i ) );
			if ( !row )
				continue;
			const char *wsid = row->GetName();
			const char *srcDir = row->GetString( "srcdir" );
			if ( !wsid || !wsid[0] || !srcDir || !srcDir[0] )
				continue;
			if ( !HasWorkshopItemPayload( srcDir ) )
			{
				++incompleteCount;
				continue;
			}
			const int status = row->GetInt( "status", WORKSHOP_STATUS_AVAILABLE );
			if ( row->GetBool( "imported" ) )
				++existingCount;
			else if ( status == WORKSHOP_STATUS_BROKEN_LINK )
				++validNewCount;
			else
			{
				const std::string targetDir = ResolveWorkshopImportTargetDir( wsid );
				if ( !targetDir.empty() && PathExistsNative( targetDir ) && !HL2SB_IsBrokenSymlink( targetDir.c_str() ) )
					++existingCount;
				else
					++validNewCount;
			}
		}

		if ( existingCount == 0 && validNewCount == 0 )
		{
			m_pStatus->SetText( incompleteCount > 0 ? "#HL2SB_NativeAddons_NotDownloaded" : "#HL2SB_NativeAddons_ImportFailed" );
			return;
		}

		if ( existingCount > 0 )
		{
			if ( !HL2SB_AddonsApplyLive() && validNewCount == 0 )
			{
				m_pStatus->SetText( "#HL2SB_NativeAddons_CannotModifyInMap" );
				return;
			}
			m_bPendingSymlink = symlinkMode;
			const wchar_t *title = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_ConfirmOverwriteTitle" );
			const wchar_t *fmt = g_pVGuiLocalize->Find( validNewCount > 0 ?
				"#HL2SB_NativeAddons_PromptOverwriteMixed" : "#HL2SB_NativeAddons_PromptOverwriteAll" );
			wchar_t prompt[512];
			if ( validNewCount > 0 )
			{
				V_swprintf_safe( prompt, fmt ? fmt : L"Selected addons include %d already imported item(s) and %d new item(s).\nOverwrite existing addons?",
					existingCount, validNewCount );
			}
			else
			{
				V_swprintf_safe( prompt, fmt ? fmt : L"All %d selected addon(s) are already imported.\nOverwrite existing files?", existingCount );
			}
			vgui::QueryBox *pQuery = new vgui::QueryBox( title ? title : L"Overwrite Existing Addons?", prompt, this );
			pQuery->AddActionSignalTarget( this );
			if ( const wchar_t *okBtn = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_OverwriteBtn" ) )
				pQuery->SetOKButtonText( okBtn );
			pQuery->SetOKCommand( new KeyValues( "Command", "command", "confirm_import_overwrite" ) );
			if ( validNewCount > 0 )
			{
				if ( const wchar_t *skipBtn = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_SkipBtn" ) )
					pQuery->SetCancelButtonText( skipBtn );
				pQuery->SetCancelCommand( new KeyValues( "Command", "command", "confirm_import_skip" ) );
			}
			pQuery->DoModal( this );
			return;
		}

		ExecuteImport( symlinkMode, false );
	}

	void ExecuteImport( bool symlinkMode, bool overwrite )
	{
		const std::string contentModDir = GetContentModDirectory();
		if ( contentModDir.empty() || !EnsureDirectoryTree( contentModDir ) )
		{
			m_pStatus->SetText( "#HL2SB_NativeAddons_ImportFailed" );
			return;
		}
		int addedCount = 0;
		int overwrittenCount = 0;
		int skippedCount = 0;
		int failedCount = 0;
		bool blockedByMap = false;
		bool symlinkFailed = false;
		const int count = m_pList->GetSelectedItemsCount();
		for ( int i = 0; i < count; ++i )
		{
			KeyValues *row = m_pList->GetItem( m_pList->GetSelectedItem( i ) );
			if ( !row )
				continue;
			const char *wsid = row->GetName();
			const char *srcDir = row->GetString( "srcdir" );
			if ( !wsid || !wsid[0] || !srcDir || !srcDir[0] )
				continue;
			if ( !HasWorkshopItemPayload( srcDir ) )
			{
				++failedCount;
				continue;
			}

			const std::string targetDir = ResolveWorkshopImportTargetDir( wsid );
			const std::string dstDir = targetDir.empty() ? ( contentModDir + "/" + wsid ) : targetDir;
			if ( PathsEqualCaseAware( srcDir, dstDir ) )
			{
				++skippedCount;
				continue;
			}

			bool existingSymlink = false;
			const std::string existingLoc = ResolveExistingAddonLocation( wsid, true, existingSymlink );
			const bool hasBroken = row->GetInt( "status", WORKSHOP_STATUS_AVAILABLE ) == WORKSHOP_STATUS_BROKEN_LINK ||
				( !existingLoc.empty() && HL2SB_IsBrokenSymlink( existingLoc.c_str() ) );
			const bool alreadyExists = !hasBroken && ( !existingLoc.empty() || row->GetBool( "imported" ) );
			if ( alreadyExists )
			{
				if ( !overwrite )
				{
					++skippedCount;
					continue;
				}
				if ( !HL2SB_AddonsApplyLive() )
				{
					blockedByMap = true;
					++failedCount;
					continue;
				}
				RemoveWorkshopImportCopiesAndCache( wsid );
			}
			else if ( hasBroken )
			{
				RemoveWorkshopImportCopiesAndCache( wsid );
			}

			const std::string legacyBin = m_pExtractLegacy->IsSelected() ? FindLegacyBinInDir( srcDir ) : std::string();
			bool ok = false;
			if ( !legacyBin.empty() )
			{
				const std::string dstGma = dstDir + "/" + wsid + ".gma";
				ok = EnsureDirectoryTree( dstDir ) &&
					HL2SB_ExtractLegacyWorkshopBin( legacyBin.c_str(), dstGma.c_str() ) &&
					IsValidGmaFile( dstGma );
				if ( !ok )
					RemovePathSafe( dstDir );
			}
			else
			{
				if ( symlinkMode )
				{
					ok = CreateDirectoryLinkOrJunction( srcDir, dstDir );
					if ( !ok )
						symlinkFailed = true;
				}
				else
				{
					ok = CopyDirectoryRecursive( srcDir, dstDir );
				}
			}
			if ( ok )
			{
				if ( alreadyExists )
					++overwrittenCount;
				else
					++addedCount;
			}
			else
			{
				++failedCount;
			}
		}

		if ( ( addedCount + overwrittenCount ) > 0 )
		{
			s_ScanBrokenLinks = true;
			if ( HL2SB_AddonsApplyLive() && !CommandLine()->HasParm( "-noworkshop" ) )
			{
				HL2SB_MountGMAAddons( true );
				s_ScanLocalConflicts = true;
			}
		}
		ReloadList();
		if ( addedCount == 0 && overwrittenCount == 0 && blockedByMap )
		{
			m_pStatus->SetText( "#HL2SB_NativeAddons_CannotModifyInMap" );
		}
		else if ( addedCount == 0 && overwrittenCount == 0 && symlinkFailed )
		{
			m_pStatus->SetText( "#HL2SB_NativeAddons_SymlinkUnsupported" );
		}
		else
		{
			const wchar_t *sumFmt = g_pVGuiLocalize->Find( ( !HL2SB_AddonsApplyLive() && ( addedCount + overwrittenCount ) > 0 ) ?
				"#HL2SB_NativeAddons_ImportSummaryRestart" : "#HL2SB_NativeAddons_ImportSummary" );
			wchar_t summary[256];
			V_swprintf_safe( summary, sumFmt ? sumFmt : L"Import: +%d new, %d overwritten, %d skipped, %d failed",
				addedCount, overwrittenCount, skippedCount, failedCount );
			m_pStatus->SetText( summary );
		}
		if ( m_pOwner.Get() )
			PostMessage( m_pOwner.Get(), new KeyValues( "Command", "command", "refresh_addons" ) );
	}

	vgui::PHandle m_pOwner;
	std::vector<std::string> m_WorkshopDirs;
	vgui::Label *m_pSearchLabel;
	vgui::TextEntry *m_pSearch;
	vgui::Button *m_pBrowse;
	vgui::Button *m_pFullscreen;
	vgui::CheckButton *m_pMultiSelect;
	vgui::Button *m_pSelectAll;
	vgui::Button *m_pDeselectAll;
	vgui::ComboBox *m_pFilter;
	vgui::ComboBox *m_pSort;
	CHL2SBNativeAddonList *m_pList;
	vgui::Label *m_pStatus;
	vgui::CheckButton *m_pExtractLegacy;
	vgui::Button *m_pSymlink;
	vgui::Button *m_pCopy;
	vgui::Button *m_pClose;
	bool m_bUpdateSelection = false;
	bool m_bPendingSymlink = true;
	bool m_bHasLegacyItems = false;
	bool m_bFullscreen = false;
	int m_iSortMode = ADDON_SORT_NAME_ASC;
	int m_iRestoreX = 0;
	int m_iRestoreY = 0;
	int m_iRestoreW = 0;
	int m_iRestoreH = 0;
};

class CHL2SBNativeAddonsDialog : public vgui::Frame
{
	DECLARE_CLASS_SIMPLE( CHL2SBNativeAddonsDialog, vgui::Frame );

public:
	explicit CHL2SBNativeAddonsDialog( vgui::Panel *pParent ) : BaseClass( pParent, "NativeAddonsDialog" )
	{
		SetTitle( "#HL2SB_MainMenu_Addons", false );
		SetSizeable( true );
		SetMinimizeButtonVisible( false );
		SetMaximizeButtonVisible( true );
		SetDeleteSelfOnClose( true );

		int screenWidth, screenHeight;
		vgui::surface()->GetScreenSize( screenWidth, screenHeight );
		SetMinimumSize( MIN( 540, screenWidth - 16 ), MIN( 400, screenHeight - 16 ) );
		SetSize( MIN( 800, screenWidth - 16 ), MIN( 580, screenHeight - 16 ) );

		m_pSearchLabel = new vgui::Label( this, "AddonSearchLabel", "#HL2SB_NativeAddons_Search" );
		m_pSearch = new vgui::TextEntry( this, "AddonSearch" );
		m_pSearch->SetMaximumCharCount( 255 );
		m_pSearch->SetAllowNonAsciiCharacters( true );
		m_pSearch->AddActionSignalTarget( this );
		m_pImport = new vgui::MenuButton( this, "ImportAddons", "#HL2SB_NativeAddons_Import" );
		vgui::Menu *pImportMenu = new vgui::Menu( m_pImport, "ImportAddonsMenu" );
		pImportMenu->AddMenuItem( "ImportWorkshop", "#HL2SB_NativeAddons_ImportWorkshop", "import_workshop", this );
		pImportMenu->AddMenuItem( "ImportLocalDir", "#HL2SB_NativeAddons_ImportLocalDir", "import_local_dir", this );
		pImportMenu->AddMenuItem( "ImportLocalGma", "#HL2SB_NativeAddons_ImportLocalGma", "import_local_gma", this );
		m_pImport->SetMenu( pImportMenu );
		m_pImport->SetOpenDirection( vgui::Menu::DOWN );
		m_pFullscreen = new vgui::Button( this, "ToggleFullscreen", "#HL2SB_NativeAddons_Fullscreen", this, "toggle_fullscreen" );
		m_pMultiSelect = new vgui::CheckButton( this, "MultiSelect", "#HL2SB_NativeAddons_MultiSelect" );
		m_pSelectVisible = new vgui::Button( this, "SelectVisible", "#HL2SB_NativeAddons_SelectVisible", this, "selectvisible" );
		m_pClearSelection = new vgui::Button( this, "ClearSelection", "#HL2SB_NativeAddons_ClearSelection", this, "clearselection" );
		m_pFilter = new vgui::ComboBox( this, "AddonFilter", 6, false );
		m_pFilter->AddItem( "#HL2SB_NativeAddons_FilterAll", NULL );
		m_pFilter->AddItem( "#HL2SB_NativeAddons_FilterEnabled", NULL );
		m_pFilter->AddItem( "#HL2SB_NativeAddons_FilterDisabled", NULL );
		m_pFilter->AddItem( "#HL2SB_NativeAddons_FilterWorkshop", NULL );
		m_pFilter->AddItem( "#HL2SB_NativeAddons_FilterLocal", NULL );
		m_pFilter->AddItem( "#HL2SB_NativeAddons_FilterBroken", NULL );
		m_pFilter->SilentActivateItemByRow( 0 );
		m_pFilter->AddActionSignalTarget( this );
		m_pSort = new vgui::ComboBox( this, "AddonSort", 6, false );
		PopulateSortComboBox( m_pSort );
		m_pSort->AddActionSignalTarget( this );
		m_pAddons = new CHL2SBNativeAddonList( this, m_pMultiSelect );
		m_pAddons->AddActionSignalTarget( this );
		ConfigureAddonListColumns( m_pAddons, GetWide() );
		m_pDetails = new vgui::RichText( this, "AddonDetails" );
		m_pDetails->SetUnusedScrollbarInvisible( true );
		m_pStatus = new vgui::Label( this, "AddonStatus", "" );
		m_pEnable = new vgui::Button( this, "Enable", "#HL2SB_NativeAddons_Enable", this, "enable" );
		m_pDisable = new vgui::Button( this, "Disable", "#HL2SB_NativeAddons_Disable", this, "disable" );
		m_pRemove = new vgui::Button( this, "Remove", "#HL2SB_NativeAddons_Remove", this, "remove_selected" );
		m_pCleanBroken = new vgui::Button( this, "CleanBroken", "#HL2SB_NativeAddons_CleanBroken", this, "clean_broken" );
		m_pClose = new vgui::Button( this, "Close", "#GameUI_Close", this, "Close" );
	}

	void Refresh( bool updateStatus = true )
	{
		m_pAddons->RemoveAll();
		m_iDetailItem = -1;
		CollectBrokenAddonLinks( m_BrokenLinks );
		std::set<std::string> seen;
		// Read Workshop first so a second representation of the same addon cannot hide its metadata.
		LoadWorkshopAddons( seen );

		char addonRoot[MAX_PATH], addonPattern[MAX_PATH];
		HL2SB_AddonsPath( LUA_PATH_ADDONS, addonRoot, sizeof( addonRoot ) );
		if ( addonRoot[0] )
		{
			const std::string normAddonRoot = NormalizePath( addonRoot );
			V_ComposeFileName( addonRoot, "*", addonPattern, sizeof( addonPattern ) );
			FileFindHandle_t find = FILESYSTEM_INVALID_FIND_HANDLE;
			for ( const char *name = filesystem->FindFirst( addonPattern, &find ); name; name = filesystem->FindNext( find ) )
			{
				if ( name[0] == '.' )
					continue;
				const std::string entryPath = normAddonRoot + "/" + name;
				if ( filesystem->FindIsDirectory( find ) )
				{
					if ( HL2SB_IsBrokenSymlink( entryPath.c_str() ) )
						continue;
					uint64 sizeBytes = 0;
					time_t mtime = 0;
					GetDirectoryStatsNative( entryPath, sizeBytes, mtime );
					AddAddon( name, name, HL2SB_IsWorkshopAddonDirectory( name ), HL2SBLocalGMAMetadata(),
						seen, entryPath, sizeBytes, mtime );
					continue;
				}
				const char *extension = V_GetFileExtension( name );
				if ( !extension || V_stricmp( extension, "gma" ) )
					continue;
				char id[MAX_PATH];
				V_StripExtension( name, id, sizeof( id ) );
				HL2SBLocalGMAMetadata metadata;
				HL2SB_ReadLocalGMAMetadata( entryPath.c_str(), metadata );
				uint64 sizeBytes = 0;
				time_t mtime = 0;
				GetFileStatsNative( entryPath, sizeBytes, mtime );
				AddAddon( id, name, HL2SB_IsWorkshopAddonId( id ), metadata, seen, entryPath, sizeBytes, mtime );
			}
			if ( find != FILESYSTEM_INVALID_FIND_HANDLE )
				filesystem->FindClose( find );
		}

		for ( size_t i = 0; i < m_BrokenLinks.size(); ++i )
			AddBrokenLinkRow( m_BrokenLinks[i], seen );

		ApplySortModeToList( m_pAddons, m_iSortMode );
		m_pAddons->ResetScrollBar();
		ApplySearch();
		if ( updateStatus )
			SetStatusMessage( false );
	}

protected:
	void PerformLayout() OVERRIDE
	{
		BaseClass::PerformLayout();
#ifdef __ANDROID__
		const int buttonHeight = 42;
#else
		const int buttonHeight = 28;
#endif
		const int contentWidth = GetWide() - 24;
		const int searchLabelWidth = MIN( 72, contentWidth / 6 );
		const int importWidth = MIN( 140, contentWidth / 4 );
		const int fullWidth = MIN( 84, contentWidth / 6 );
		const int multiWidth = MIN( 84, contentWidth / 7 );
		const int selBtnWidth = MIN( 96, MAX( 60, ( contentWidth - multiWidth - 32 ) / 6 ) );
		const int comboAvail = MAX( 160, contentWidth - multiWidth - 2 * selBtnWidth - 32 );
		const int filterWidth = comboAvail / 2;
		const int sortWidth = comboAvail - filterWidth;
		const int buttonWidth = MIN( 116, ( contentWidth - 32 ) / 5 );
		const int buttonY = GetTall() - buttonHeight - 12;
		const int listY = 40 + 2 * buttonHeight;
		const int detailsHeight = MIN( 132, MAX( 32, ( buttonY - listY - 34 ) / 3 ) );
		const int detailsY = buttonY - 30 - detailsHeight;
		m_pSearchLabel->SetBounds( 12, 28, searchLabelWidth, buttonHeight );
		m_pSearch->SetBounds( 20 + searchLabelWidth, 28, MAX( 60, contentWidth - searchLabelWidth - importWidth - fullWidth - 24 ), buttonHeight );
		m_pImport->SetBounds( GetWide() - 12 - fullWidth - 8 - importWidth, 28, importWidth, buttonHeight );
		m_pFullscreen->SetBounds( GetWide() - 12 - fullWidth, 28, fullWidth, buttonHeight );
		m_pMultiSelect->SetBounds( 12, 34 + buttonHeight, multiWidth, buttonHeight );
		m_pSelectVisible->SetBounds( 20 + multiWidth, 34 + buttonHeight, selBtnWidth, buttonHeight );
		m_pClearSelection->SetBounds( 28 + multiWidth + selBtnWidth, 34 + buttonHeight, selBtnWidth, buttonHeight );
		m_pFilter->SetBounds( 36 + multiWidth + 2 * selBtnWidth, 34 + buttonHeight, filterWidth, buttonHeight );
		m_pSort->SetBounds( 44 + multiWidth + 2 * selBtnWidth + filterWidth, 34 + buttonHeight, sortWidth, buttonHeight );
		m_pAddons->SetBounds( 12, listY, contentWidth, MAX( 1, detailsY - listY - 6 ) );
		m_pDetails->SetBounds( 12, detailsY, contentWidth, detailsHeight );
		m_pStatus->SetBounds( 12, buttonY - 26, contentWidth, 22 );
		m_pEnable->SetBounds( 12, buttonY, buttonWidth, buttonHeight );
		m_pDisable->SetBounds( 20 + buttonWidth, buttonY, buttonWidth, buttonHeight );
		m_pRemove->SetBounds( 28 + 2 * buttonWidth, buttonY, buttonWidth, buttonHeight );
		m_pCleanBroken->SetBounds( 36 + 3 * buttonWidth, buttonY, buttonWidth, buttonHeight );
		m_pClose->SetBounds( GetWide() - 12 - buttonWidth, buttonY, buttonWidth, buttonHeight );
	}

	void OnThink() OVERRIDE
	{
		BaseClass::OnThink();
		if ( m_bUpdateSelection )
			UpdateSelection();
	}

	void OnCommand( const char *command ) OVERRIDE
	{
		if ( !V_stricmp( command, "refresh_addons" ) )
		{
			Refresh();
			return;
		}
		if ( !V_stricmp( command, "toggle_fullscreen" ) || !V_stricmp( command, "maximize" ) )
		{
			ToggleAddonFrameFullscreen( this, m_pFullscreen, m_bFullscreen,
				m_iRestoreX, m_iRestoreY, m_iRestoreW, m_iRestoreH );
			return;
		}
		if ( !V_stricmp( command, "confirm_local_dir_unrecognized" ) )
		{
			ImportLocalDirectory( m_PendingLocalDir, true, false );
			return;
		}
		if ( !V_stricmp( command, "confirm_local_dir_overwrite" ) )
		{
			ImportLocalDirectory( m_PendingLocalDir, true, true );
			return;
		}
		if ( !V_stricmp( command, "confirm_local_gma_overwrite" ) )
		{
			ExecuteLocalGmaImport( m_PendingLocalGmas, true );
			return;
		}
		if ( !V_stricmp( command, "confirm_local_gma_skip" ) )
		{
			ExecuteLocalGmaImport( m_PendingLocalGmas, false );
			return;
		}
		if ( !V_stricmp( command, "import_workshop" ) )
		{
			if ( !m_hWorkshopImport.Get() )
			{
				m_hWorkshopImport = new CHL2SBWorkshopImportDialog( GetParent(), this );
				m_hWorkshopImport->MoveToCenterOfScreen();
			}
			m_hWorkshopImport->ScanDefaultDirs();
			m_hWorkshopImport->Activate();
			return;
		}
		if ( !V_stricmp( command, "import_local_dir" ) )
		{
#ifdef _WIN32
			std::string picked;
			if ( PickLocalFolderWin32( picked ) )
				ImportLocalDirectory( picked );
#else
			vgui::DirectorySelectDialog *pDlg = new vgui::DirectorySelectDialog( this, "#HL2SB_NativeAddons_ImportLocalDir" );
			pDlg->AddActionSignalTarget( this );
			pDlg->DoModal();
#endif
			return;
		}
		if ( !V_stricmp( command, "import_local_gma" ) )
		{
#ifdef _WIN32
			std::vector<std::string> files;
			if ( PickLocalGmaFilesWin32( files ) )
				ImportLocalGmaFiles( files );
#else
			vgui::FileOpenDialog *pDlg = new vgui::FileOpenDialog( this, "#HL2SB_NativeAddons_ImportLocalGma", true );
			pDlg->AddFilter( "*.gma", "GMA Addons (*.gma)", true );
			pDlg->AddActionSignalTarget( this );
			pDlg->DoModal( false );
#endif
			return;
		}
		if ( !V_stricmp( command, "selectvisible" ) )
		{
			m_pMultiSelect->SetSelected( true );
			const int count = m_pAddons->GetItemCount();
			for ( int i = 0; i < count; ++i )
			{
				const int item = m_pAddons->GetItemIDFromRow( i );
				if ( !m_pAddons->IsItemSelected( item ) )
					m_pAddons->AddSelectedItem( item );
			}
			m_pAddons->Repaint();
			UpdateSelection();
			return;
		}
		if ( !V_stricmp( command, "clearselection" ) )
		{
			m_pAddons->ClearSelectedItems();
			m_pAddons->Repaint();
			UpdateSelection();
			return;
		}
		if ( !V_stricmp( command, "remove_selected" ) )
		{
			PromptRemoveSelected();
			return;
		}
		if ( !V_stricmp( command, "confirm_remove_selected" ) )
		{
			ExecuteRemoveSelected();
			return;
		}
		if ( !V_stricmp( command, "clean_broken" ) )
		{
			PromptCleanBrokenLinks();
			return;
		}
		if ( !V_stricmp( command, "confirm_clean_broken" ) )
		{
			ExecuteCleanBrokenLinks();
			return;
		}
		const bool enable = !V_stricmp( command, "enable" );
		if ( enable || !V_stricmp( command, "disable" ) )
		{
			if ( !AddonsDisabledAtLaunch() )
				ApplySelection( enable );
			return;
		}
		BaseClass::OnCommand( command );
	}

private:
	MESSAGE_FUNC( OnMaximize, "Maximize" )
	{
		ToggleAddonFrameFullscreen( this, m_pFullscreen, m_bFullscreen,
			m_iRestoreX, m_iRestoreY, m_iRestoreW, m_iRestoreH );
	}

	MESSAGE_FUNC( OnTextChanged, "TextChanged" )
	{
		const int activeSort = m_pSort ? m_pSort->GetActiveItem() : ADDON_SORT_NAME_ASC;
		if ( activeSort >= 0 && activeSort != m_iSortMode )
		{
			m_iSortMode = activeSort;
			ApplySortModeToList( m_pAddons, m_iSortMode );
		}
		ApplySearch();
	}

	MESSAGE_FUNC( OnItemSelected, "ItemSelected" )
	{
		m_bUpdateSelection = true;
	}

	MESSAGE_FUNC( OnItemDeselected, "ItemDeselected" )
	{
		m_bUpdateSelection = true;
	}

	MESSAGE_FUNC_CHARPTR( OnDirectorySelected, "DirectorySelected", dir )
	{
		if ( dir && dir[0] )
			ImportLocalDirectory( NormalizePath( dir ) );
	}

	MESSAGE_FUNC_CHARPTR( OnFileSelected, "FileSelected", fullpath )
	{
		if ( fullpath && fullpath[0] )
		{
			std::vector<std::string> files;
			files.push_back( NormalizePath( fullpath ) );
			ImportLocalGmaFiles( files );
		}
	}

	void ImportLocalDirectory( const std::string &srcDir, bool skipStructureCheck = false, bool allowOverwrite = false )
	{
		const std::string addonsDir = GetAddonsDirectory();
		const std::string folderName = GetBaseName( srcDir );
		const std::string gameDir = engine && engine->GetGameDirectory() ? NormalizePath( engine->GetGameDirectory() ) : std::string();
		const std::string dstDir = ( !addonsDir.empty() && !folderName.empty() ) ? ( addonsDir + "/" + folderName ) : std::string();
		if ( addonsDir.empty() || folderName.empty() || dstDir.empty() ||
			IsAncestorOrSamePath( srcDir, addonsDir ) || IsAncestorOrSamePath( srcDir, dstDir ) ||
			IsAncestorOrSamePath( dstDir, srcDir ) ||
			( !gameDir.empty() && IsAncestorOrSamePath( srcDir, gameDir ) ) || !EnsureDirectoryTree( addonsDir ) )
		{
			m_pStatus->SetText( "#HL2SB_NativeAddons_ImportFailed" );
			return;
		}

		if ( !skipStructureCheck && !LooksLikeUnpackedAddonFolder( srcDir ) )
		{
			m_PendingLocalDir = srcDir;
			const wchar_t *title = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_ConfirmLocalFolderTitle" );
			const wchar_t *body = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_PromptLocalUnrecognized" );
			vgui::QueryBox *pQuery = new vgui::QueryBox(
				title ? title : L"Unrecognized Addon Folder",
				body ? body : L"This folder does not contain addon.json or standard addon directories (lua, materials, models, sound, maps).\nImport it into addons anyway?",
				this );
			pQuery->AddActionSignalTarget( this );
			pQuery->SetOKCommand( new KeyValues( "Command", "command", "confirm_local_dir_unrecognized" ) );
			pQuery->DoModal( this );
			return;
		}

		if ( PathsEqualCaseAware( srcDir, dstDir ) )
		{
			Refresh();
			m_pStatus->SetText( "#HL2SB_NativeAddons_ImportSuccess" );
			return;
		}
		if ( PathExistsNative( dstDir ) )
		{
			if ( !allowOverwrite )
			{
				if ( !HL2SB_AddonsApplyLive() )
				{
					m_pStatus->SetText( "#HL2SB_NativeAddons_CannotModifyInMap" );
					return;
				}
				m_PendingLocalDir = srcDir;
				const wchar_t *title = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_ConfirmOverwriteTitle" );
				const wchar_t *fmt = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_PromptLocalOverwrite" );
				wchar_t prompt[512];
				V_swprintf_safe( prompt, fmt ? fmt : L"Addon folder '%ls' already exists in addons.\nOverwrite existing files?",
					ToUnicode( folderName.c_str() ).c_str() );
				vgui::QueryBox *pQuery = new vgui::QueryBox( title ? title : L"Overwrite Existing Addons?", prompt, this );
				pQuery->AddActionSignalTarget( this );
				if ( const wchar_t *okBtn = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_OverwriteBtn" ) )
					pQuery->SetOKButtonText( okBtn );
				pQuery->SetOKCommand( new KeyValues( "Command", "command", "confirm_local_dir_overwrite" ) );
				pQuery->DoModal( this );
				return;
			}
			if ( !HL2SB_AddonsApplyLive() )
			{
				m_pStatus->SetText( "#HL2SB_NativeAddons_CannotModifyInMap" );
				return;
			}
			const std::string relDir = std::string( LUA_PATH_ADDONS ) + "/" + folderName;
			filesystem->RemoveSearchPath( dstDir.c_str(), "MOD" );
			filesystem->RemoveSearchPath( dstDir.c_str(), "GAME" );
			filesystem->RemoveSearchPath( relDir.c_str(), "MOD" );
			filesystem->RemoveSearchPath( relDir.c_str(), "GAME" );
			HL2SB_UnmountWorkshopAddon( folderName.c_str() );
			if ( !RemovePathSafe( dstDir ) )
			{
				m_pStatus->SetText( "#HL2SB_NativeAddons_ImportFailed" );
				return;
			}
		}
		if ( !CopyDirectoryRecursive( srcDir, dstDir ) )
		{
			m_pStatus->SetText( "#HL2SB_NativeAddons_ImportFailed" );
			return;
		}
		if ( HL2SB_AddonsApplyLive() && !CommandLine()->HasParm( "-noaddons" ) )
		{
			filesystem->AddSearchPath( dstDir.c_str(), "MOD", PATH_ADD_TO_TAIL );
			filesystem->AddSearchPath( dstDir.c_str(), "GAME", PATH_ADD_TO_TAIL );
			s_ScanLocalConflicts = true;
		}
		Refresh( false );
		m_pStatus->SetText( "#HL2SB_NativeAddons_ImportSuccess" );
	}

	void ImportLocalGmaFiles( const std::vector<std::string> &files )
	{
		const std::string addonsDir = GetAddonsDirectory();
		if ( addonsDir.empty() || !EnsureDirectoryTree( addonsDir ) )
		{
			m_pStatus->SetText( "#HL2SB_NativeAddons_ImportFailed" );
			return;
		}
		int existingCount = 0;
		int newCount = 0;
		int invalidCount = 0;
		for ( size_t i = 0; i < files.size(); ++i )
		{
			const std::string fileName = GetBaseName( files[i] );
			const char *ext = V_GetFileExtension( fileName.c_str() );
			if ( fileName.empty() || !ext || V_stricmp( ext, "gma" ) != 0 || !IsValidGmaFile( files[i] ) )
			{
				++invalidCount;
				continue;
			}
			const std::string dstFile = addonsDir + "/" + fileName;
			if ( PathsEqualCaseAware( files[i], dstFile ) )
				continue;
			if ( PathExistsNative( dstFile ) )
				++existingCount;
			else
				++newCount;
		}
		if ( existingCount > 0 )
		{
			if ( !HL2SB_AddonsApplyLive() && newCount == 0 )
			{
				m_pStatus->SetText( "#HL2SB_NativeAddons_CannotModifyInMap" );
				return;
			}
			m_PendingLocalGmas = files;
			const wchar_t *title = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_ConfirmOverwriteTitle" );
			const wchar_t *fmt = g_pVGuiLocalize->Find( newCount > 0 ?
				"#HL2SB_NativeAddons_PromptOverwriteMixed" : "#HL2SB_NativeAddons_PromptOverwriteAll" );
			wchar_t prompt[512];
			if ( newCount > 0 )
			{
				V_swprintf_safe( prompt, fmt ? fmt : L"Selected files include %d existing .gma addon(s) and %d new addon(s).\nOverwrite existing files?",
					existingCount, newCount );
			}
			else
			{
				V_swprintf_safe( prompt, fmt ? fmt : L"All %d selected .gma addon(s) already exist in addons.\nOverwrite existing files?", existingCount );
			}
			vgui::QueryBox *pQuery = new vgui::QueryBox( title ? title : L"Overwrite Existing Addons?", prompt, this );
			pQuery->AddActionSignalTarget( this );
			if ( const wchar_t *okBtn = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_OverwriteBtn" ) )
				pQuery->SetOKButtonText( okBtn );
			pQuery->SetOKCommand( new KeyValues( "Command", "command", "confirm_local_gma_overwrite" ) );
			if ( newCount > 0 )
			{
				if ( const wchar_t *skipBtn = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_SkipBtn" ) )
					pQuery->SetCancelButtonText( skipBtn );
				pQuery->SetCancelCommand( new KeyValues( "Command", "command", "confirm_local_gma_skip" ) );
			}
			pQuery->DoModal( this );
			return;
		}
		ExecuteLocalGmaImport( files, false );
	}

	void ExecuteLocalGmaImport( const std::vector<std::string> &files, bool overwrite )
	{
		const std::string addonsDir = GetAddonsDirectory();
		if ( addonsDir.empty() || !EnsureDirectoryTree( addonsDir ) )
		{
			m_pStatus->SetText( "#HL2SB_NativeAddons_ImportFailed" );
			return;
		}
		int addedCount = 0;
		int overwrittenCount = 0;
		int skippedCount = 0;
		int failedCount = 0;
		for ( size_t i = 0; i < files.size(); ++i )
		{
			const std::string fileName = GetBaseName( files[i] );
			const char *ext = V_GetFileExtension( fileName.c_str() );
			if ( fileName.empty() || !ext || V_stricmp( ext, "gma" ) != 0 || !IsValidGmaFile( files[i] ) )
			{
				++failedCount;
				continue;
			}
			const std::string dstFile = addonsDir + "/" + fileName;
			if ( PathsEqualCaseAware( files[i], dstFile ) )
			{
				++skippedCount;
				continue;
			}
			const bool exists = PathExistsNative( dstFile );
			if ( exists && ( !overwrite || !HL2SB_AddonsApplyLive() ) )
			{
				if ( overwrite && !HL2SB_AddonsApplyLive() )
					++failedCount;
				else
					++skippedCount;
				continue;
			}
			if ( exists )
			{
				const std::string relGma = std::string( LUA_PATH_ADDONS ) + "/" + fileName;
				char stem[MAX_PATH];
				V_StripExtension( fileName.c_str(), stem, sizeof( stem ) );
				filesystem->RemoveSearchPath( dstFile.c_str(), "MOD" );
				filesystem->RemoveSearchPath( dstFile.c_str(), "GAME" );
				filesystem->RemoveSearchPath( relGma.c_str(), "MOD" );
				filesystem->RemoveSearchPath( relGma.c_str(), "GAME" );
				HL2SB_UnmountWorkshopAddon( stem );
			}
			if ( CopyFileNative( files[i], dstFile ) )
			{
				if ( exists )
					++overwrittenCount;
				else
					++addedCount;
			}
			else
			{
				++failedCount;
			}
		}
		if ( ( addedCount + overwrittenCount ) > 0 && HL2SB_AddonsApplyLive() )
		{
			HL2SB_MountGMAAddons( true );
			s_ScanLocalConflicts = true;
		}
		Refresh( false );
		const wchar_t *sumFmt = g_pVGuiLocalize->Find( ( !HL2SB_AddonsApplyLive() && ( addedCount + overwrittenCount ) > 0 ) ?
			"#HL2SB_NativeAddons_ImportSummaryRestart" : "#HL2SB_NativeAddons_ImportSummary" );
		wchar_t summary[256];
		V_swprintf_safe( summary, sumFmt ? sumFmt : L"Import: +%d new, %d overwritten, %d skipped, %d failed",
			addedCount, overwrittenCount, skippedCount, failedCount );
		m_pStatus->SetText( summary );
	}

	static bool AddonsDisabledAtLaunch()
	{
		return CommandLine()->HasParm( "-noaddons" ) && CommandLine()->HasParm( "-noworkshop" );
	}

	static std::string GetLuaStringField( lua_State *lua, const char *key )
	{
		lua_getfield( lua, -1, key );
		const char *value = lua_tostring( lua, -1 );
		std::string result = value ? value : "";
		lua_pop( lua, 1 );
		return result;
	}

	static uint64 GetLuaUint64Field( lua_State *lua, const char *key )
	{
		lua_getfield( lua, -1, key );
		const lua_Number val = lua_isnumber( lua, -1 ) ? lua_tonumber( lua, -1 ) : 0;
		lua_pop( lua, 1 );
		return val > 0 ? static_cast<uint64>( val ) : 0;
	}

	void LoadWorkshopAddons( std::set<std::string> &seen )
	{
		if ( !LGameUI )
			return;
		HL2SB_PushLocalWorkshopContent( LGameUI, engine->GetGameDirectory(), true );
		const int count = static_cast<int>( lua_objlen( LGameUI, -1 ) );
		for ( int i = 1; i <= count; ++i )
		{
			lua_rawgeti( LGameUI, -1, i );
			lua_getfield( LGameUI, -1, "installed" );
			const bool installed = lua_toboolean( LGameUI, -1 );
			lua_pop( LGameUI, 1 );
			if ( installed )
			{
				const std::string id = GetLuaStringField( LGameUI, "wsid" );
				if ( !id.empty() )
				{
					HL2SBLocalGMAMetadata metadata;
					metadata.title = GetLuaStringField( LGameUI, "title" );
					metadata.type = GetLuaStringField( LGameUI, "type" );
					metadata.tags = GetLuaStringField( LGameUI, "tags" );
					metadata.author = GetLuaStringField( LGameUI, "author" );
					metadata.description = GetLuaStringField( LGameUI, "description" );
					uint64 sizeBytes = GetLuaUint64Field( LGameUI, "size" );
					time_t mtime = static_cast<time_t>( GetLuaUint64Field( LGameUI, "updated" ) );
					bool isSym = false;
					const std::string loc = ResolveExistingAddonLocation( id, true, isSym );
					if ( ( sizeBytes == 0 || mtime == 0 ) && !loc.empty() )
					{
						uint64 diskSize = 0;
						time_t diskMtime = 0;
						if ( IsDirectoryNative( loc ) )
							GetDirectoryStatsNative( loc, diskSize, diskMtime );
						else
							GetFileStatsNative( loc, diskSize, diskMtime );
						if ( sizeBytes == 0 )
							sizeBytes = diskSize;
						if ( mtime == 0 )
							mtime = diskMtime;
					}
					AddAddon( id.c_str(), id.c_str(), true, metadata, seen, loc, sizeBytes, mtime );
				}
			}
			lua_pop( LGameUI, 1 );
		}
		lua_pop( LGameUI, 1 );
	}

	void SetStatusMessage( bool failed )
	{
		if ( failed )
		{
			m_pStatus->SetText( "#HL2SB_NativeAddons_ApplyFailed" );
			return;
		}
		if ( !m_BrokenLinks.empty() )
		{
			const wchar_t *fmt = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_BrokenDetected" );
			wchar_t msg[256];
			V_swprintf_safe( msg, fmt ? fmt : L"Found %d broken Workshop symlink(s) (target missing).",
				static_cast<int>( m_BrokenLinks.size() ) );
			m_pStatus->SetText( msg );
			return;
		}
		m_pStatus->SetText( AddonsDisabledAtLaunch() ? "#HL2SB_NativeAddons_DisabledAtLaunch" :
			HL2SB_AddonsApplyLive() ? "" : "#HL2SB_NativeAddons_Deferred" );
	}

	void ApplySelection( bool enable )
	{
		CUtlVector<WorkshopAddonChoice> workshop;
		CUtlVector<int> changed;
		for ( int i = 0; i < m_pAddons->GetSelectedItemsCount(); ++i )
		{
			const int item = m_pAddons->GetSelectedItem( i );
			KeyValues *row = m_pAddons->GetItem( item );
			if ( !row || row->GetBool( "broken" ) || row->GetBool( "disabled" ) != enable )
				continue;
			changed.AddToTail( item );
			const char *addonId = row->GetString( "addonid", row->GetName() );
			if ( row->GetBool( "workshop" ) && HL2SB_IsGarrysModGameDirectory() )
			{
				const WorkshopAddonChoice choice = { CUtlString( addonId ), enable };
				workshop.AddToTail( choice );
			}
			else
				HL2SB_SetAddonEnabled( addonId, enable );
		}
		bool failed = workshop.Count() > 0 && !HL2SB_ApplyWorkshopAddonChoices( workshop.Base(), workshop.Count() );
		for ( int i = 0; i < changed.Count(); ++i )
		{
			KeyValues *row = m_pAddons->GetItem( changed[i] );
			SetRowStatus( row );
			failed |= row->GetBool( "disabled" ) == enable;
			m_pAddons->ApplyItemChanges( changed[i] );
		}
		SetStatusMessage( failed );
		UpdateSelection();
	}

	void PromptRemoveSelected()
	{
		const int count = m_pAddons->GetSelectedItemsCount();
		if ( count <= 0 )
			return;
		bool anyNonBroken = false;
		for ( int i = 0; i < count; ++i )
		{
			KeyValues *row = m_pAddons->GetItem( m_pAddons->GetSelectedItem( i ) );
			if ( row && !row->GetBool( "broken" ) )
			{
				anyNonBroken = true;
				break;
			}
		}
		if ( anyNonBroken && !HL2SB_AddonsApplyLive() )
		{
			m_pStatus->SetText( "#HL2SB_NativeAddons_CannotModifyInMap" );
			return;
		}
		const wchar_t *title = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_ConfirmRemoveTitle" );
		const wchar_t *fmt = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_PromptRemove" );
		wchar_t prompt[512];
		V_swprintf_safe( prompt, fmt ? fmt : L"Remove %d selected addon(s)?\nSymlinks only remove the link itself and never delete Steam files.", count );
		vgui::QueryBox *pQuery = new vgui::QueryBox( title ? title : L"Remove Selected Addons?", prompt, this );
		pQuery->AddActionSignalTarget( this );
		if ( const wchar_t *okBtn = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_RemoveBtn" ) )
			pQuery->SetOKButtonText( okBtn );
		pQuery->SetOKCommand( new KeyValues( "Command", "command", "confirm_remove_selected" ) );
		pQuery->DoModal( this );
	}

	void ExecuteRemoveSelected()
	{
		int removed = 0;
		bool blocked = false;
		const int count = m_pAddons->GetSelectedItemsCount();
		for ( int i = 0; i < count; ++i )
		{
			KeyValues *row = m_pAddons->GetItem( m_pAddons->GetSelectedItem( i ) );
			if ( !row )
				continue;
			const bool isBroken = row->GetBool( "broken" );
			if ( !isBroken && !HL2SB_AddonsApplyLive() )
			{
				blocked = true;
				continue;
			}
			const bool isWorkshop = row->GetBool( "workshop" );
			const std::string addonId = row->GetString( "addonid", row->GetName() );
			const std::string loc = row->GetString( "location", "" );
			bool ok = false;
			if ( isWorkshop )
			{
				RemoveWorkshopImportCopiesAndCache( addonId );
				ok = true;
			}
			if ( !loc.empty() && PathExistsNative( loc ) )
			{
				filesystem->RemoveSearchPath( loc.c_str(), "MOD" );
				filesystem->RemoveSearchPath( loc.c_str(), "GAME" );
				const std::string relAddons = std::string( LUA_PATH_ADDONS ) + "/" + GetBaseName( loc );
				filesystem->RemoveSearchPath( relAddons.c_str(), "MOD" );
				filesystem->RemoveSearchPath( relAddons.c_str(), "GAME" );
				ok = RemovePathSafe( loc );
			}
			if ( ok )
			{
				RemoveDisabledListEntries( addonId, isWorkshop );
				++removed;
			}
		}
		if ( removed > 0 )
		{
			s_ScanBrokenLinks = true;
			s_ScanLocalConflicts = true;
		}
		Refresh( false );
		if ( removed == 0 && blocked )
		{
			m_pStatus->SetText( "#HL2SB_NativeAddons_CannotModifyInMap" );
			return;
		}
		const wchar_t *fmt = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_RemoveSummary" );
		wchar_t summary[256];
		V_swprintf_safe( summary, fmt ? fmt : L"Removed %d addon(s).", removed );
		m_pStatus->SetText( summary );
	}

	void PromptCleanBrokenLinks()
	{
		if ( m_BrokenLinks.empty() )
			return;
		const wchar_t *title = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_ConfirmCleanTitle" );
		const wchar_t *fmt = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_PromptCleanBroken" );
		wchar_t prompt[512];
		V_swprintf_safe( prompt, fmt ? fmt : L"Clean %d broken symlink(s) whose Steam target folder is missing?",
			static_cast<int>( m_BrokenLinks.size() ) );
		vgui::QueryBox *pQuery = new vgui::QueryBox( title ? title : L"Clean Broken Symlinks?", prompt, this );
		pQuery->AddActionSignalTarget( this );
		if ( const wchar_t *okBtn = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_CleanBtn" ) )
			pQuery->SetOKButtonText( okBtn );
		pQuery->SetOKCommand( new KeyValues( "Command", "command", "confirm_clean_broken" ) );
		pQuery->DoModal( this );
	}

	void ExecuteCleanBrokenLinks()
	{
		int cleaned = 0;
		const std::string cacheDir = GetCacheWorkshopDirectory();
		for ( size_t i = 0; i < m_BrokenLinks.size(); ++i )
		{
			const HL2SBBrokenAddonLink &link = m_BrokenLinks[i];
			if ( RemovePathSafe( link.path ) )
			{
				++cleaned;
				if ( link.isWorkshop )
				{
					if ( !cacheDir.empty() )
						RemovePathSafe( cacheDir + "/" + link.name + ".gma" );
					RemoveDisabledListEntries( link.name, true );
				}
				else
				{
					RemoveDisabledListEntries( link.name, false );
				}
			}
		}
		s_ScanBrokenLinks = true;
		Refresh( false );
		const wchar_t *fmt = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_CleanSummary" );
		wchar_t summary[256];
		V_swprintf_safe( summary, fmt ? fmt : L"Cleaned %d broken link(s).", cleaned );
		m_pStatus->SetText( summary );
	}

	enum AddonManagerFilterMode
	{
		ADDON_FILTER_ALL = 0,
		ADDON_FILTER_ENABLED,
		ADDON_FILTER_DISABLED,
		ADDON_FILTER_WORKSHOP,
		ADDON_FILTER_LOCAL,
		ADDON_FILTER_BROKEN
	};

	bool MatchesAddonFilter( KeyValues *row ) const
	{
		const int filterMode = m_pFilter ? m_pFilter->GetActiveItem() : ADDON_FILTER_ALL;
		const bool broken = row->GetBool( "broken" );
		const bool disabled = row->GetBool( "disabled" );
		const bool workshop = row->GetBool( "workshop" );
		switch ( filterMode )
		{
		case ADDON_FILTER_ENABLED:
			return !broken && !disabled;
		case ADDON_FILTER_DISABLED:
			return !broken && disabled;
		case ADDON_FILTER_WORKSHOP:
			return workshop;
		case ADDON_FILTER_LOCAL:
			return !workshop;
		case ADDON_FILTER_BROKEN:
			return broken;
		case ADDON_FILTER_ALL:
		default:
			return true;
		}
	}

	void ApplySearch()
	{
		const std::wstring search = TrimSearchQueryW( m_pSearch );
		const bool hasFilter = m_pFilter && m_pFilter->GetActiveItem() > 0;
		for ( int item = m_pAddons->FirstItem(); item != m_pAddons->InvalidItemID(); item = m_pAddons->NextItem( item ) )
		{
			KeyValues *row = m_pAddons->GetItem( item );
			const bool textMatch = search.empty() || wcsstr( row->GetWString( "search" ), search.c_str() );
			m_pAddons->SetItemVisible( item, textMatch && MatchesAddonFilter( row ) );
		}
		m_pAddons->SetEmptyListText( ( search.empty() && !hasFilter ) ? "#HL2SB_NativeAddons_Empty" : "#HL2SB_NativeAddons_NoMatches" );
		m_pAddons->SortList();
		m_pAddons->InvalidateLayout();
		UpdateSelection();
	}

	void AppendDetail( std::wstring &details, const wchar_t *value, const char *token, const wchar_t *fallback )
	{
		if ( !value[0] )
			return;
		const wchar_t *label = g_pVGuiLocalize->Find( token );
		details += L"\n";
		details += label ? label : fallback;
		details += L": ";
		details += value;
	}

	void UpdateSelection()
	{
		m_bUpdateSelection = false;
		const int count = m_pAddons->GetSelectedItemsCount();
		bool enable = false, disable = false, anyValidLocation = false;
		for ( int i = 0; i < count; ++i )
		{
			KeyValues *row = m_pAddons->GetItem( m_pAddons->GetSelectedItem( i ) );
			if ( row )
			{
				const bool broken = row->GetBool( "broken" );
				if ( !broken )
				{
					const bool disabled = row->GetBool( "disabled" );
					enable |= disabled;
					disable |= !disabled;
				}
				const char *loc = row->GetString( "location", "" );
				if ( ( loc && loc[0] ) || row->GetBool( "workshop" ) )
					anyValidLocation = true;
			}
		}
		const bool blocked = AddonsDisabledAtLaunch();
		m_pEnable->SetEnabled( !blocked && enable );
		m_pDisable->SetEnabled( !blocked && disable );
		m_pRemove->SetEnabled( count > 0 && anyValidLocation );
		m_pCleanBroken->SetEnabled( !m_BrokenLinks.empty() );
		m_pSelectVisible->SetEnabled( count < m_pAddons->GetItemCount() );
		m_pClearSelection->SetEnabled( count > 0 );
		const int detailItem = count == 1 ? m_pAddons->GetSelectedItem( 0 ) : m_pAddons->InvalidItemID();
		if ( m_iDetailItem == detailItem )
			return;
		m_iDetailItem = detailItem;
		std::wstring details;
		if ( KeyValues *row = m_pAddons->GetItem( detailItem ) )
		{
			details = row->GetWString( "addon" );
			if ( row->GetBool( "broken" ) )
			{
				const wchar_t *brokenMsg = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_BrokenDetailsMissing" );
				details += L"\n";
				details += brokenMsg ? brokenMsg : L"Target missing (unsubscribed in Steam or library drive disconnected).";
			}
			AppendDetail( details, row->GetWString( "id" ), "#HL2SB_NativeAddons_WorkshopId", L"Workshop ID" );
			AppendDetail( details, row->GetWString( "size" ), "#HL2SB_NativeAddons_ColSize", L"Size" );
			AppendDetail( details, row->GetWString( "date" ), "#HL2SB_NativeAddons_ColDate", L"Date" );
			AppendDetail( details, row->GetWString( "location_w" ), "#HL2SB_NativeAddons_SourcePath", L"Location" );
			AppendDetail( details, row->GetWString( "target_w" ), "#HL2SB_NativeAddons_LinkTarget", L"Link Target" );
			AppendDetail( details, row->GetWString( "type" ), "#HL2SB_NativeAddons_Type", L"Type" );
			AppendDetail( details, row->GetWString( "tags" ), "#HL2SB_NativeAddons_Tags", L"Tags" );
			AppendDetail( details, row->GetWString( "author" ), "#HL2SB_NativeAddons_Author", L"Author" );
			const wchar_t *description = row->GetWString( "description" );
			if ( description[0] )
			{
				details += L"\n\n";
				details += description;
			}
		}
		m_pDetails->SetText( details.c_str() );
	}

	void SetRowStatus( KeyValues *row )
	{
		if ( row->GetBool( "broken" ) )
		{
			const wchar_t *broken = g_pVGuiLocalize->Find( "#HL2SB_NativeAddons_BrokenLink" );
			row->SetWString( "state", broken ? broken : L"Broken Link" );
			return;
		}
		const char *addonId = row->GetString( "addonid", row->GetName() );
		const bool disabled = row->GetBool( "workshop" ) ? HL2SB_IsWorkshopAddonDisabled( addonId ) :
			HL2SB_IsAddonDisabled( addonId );
		row->SetBool( "disabled", disabled );
		const wchar_t *status = g_pVGuiLocalize->Find( disabled ? "#HL2SB_NativeAddons_Disabled" : "#HL2SB_NativeAddons_Enabled" );
		row->SetWString( "state", status ? status : disabled ? L"Disabled" : L"Enabled" );
	}

	void AddAddon( const char *id, const char *name, bool workshop, const HL2SBLocalGMAMetadata &metadata,
		std::set<std::string> &seen, const std::string &location = std::string(),
		uint64 sizeBytes = 0, time_t mtime = 0 )
	{
		char key[MAX_PATH];
		V_strncpy( key, id, sizeof( key ) );
		V_strlower( key );
		if ( !seen.insert( key ).second )
			return;
		KeyValues::AutoDelete row( id );
		row->SetString( "addonid", id );
		row->SetBool( "workshop", workshop );
		row->SetBool( "broken", false );
		row->SetString( "location", location.c_str() );
		row->SetWString( "location_w", ToUnicode( location.c_str() ).c_str() );
		const std::string target = ( !location.empty() && IsReparseOrSymlink( location ) ) ?
			HL2SB_GetSymlinkTarget( location.c_str() ) : std::string();
		row->SetWString( "target_w", ToUnicode( target.c_str() ).c_str() );
		row->SetWString( "addon", ToUnicode( metadata.title.empty() ? name : metadata.title.c_str() ).c_str() );
		row->SetWString( "id", workshop ? ToUnicode( id ).c_str() : L"" );
		PopulateRowSizeAndDate( row, sizeBytes, mtime );
		row->SetWString( "type", ToUnicode( metadata.type.c_str() ).c_str() );
		row->SetWString( "tags", ToUnicode( metadata.tags.c_str() ).c_str() );
		row->SetWString( "author", ToUnicode( metadata.author.c_str() ).c_str() );
		row->SetWString( "description", ToUnicode( metadata.description.c_str() ).c_str() );
		const std::wstring search = ToUnicode( ( std::string( id ) + "\n" + name + "\n" + metadata.title + "\n" +
			metadata.type + "\n" + metadata.tags + "\n" + metadata.author + "\n" + metadata.description ).c_str() );
		CUtlVector<wchar_t> filter;
		filter.CopyArray( search.c_str(), search.size() + 1 );
		row->SetWString( "search", V_wcslower( filter.Base() ) );
		SetRowStatus( row );
		m_pAddons->AddItem( row, 0, false, false );
	}

	void AddBrokenLinkRow( const HL2SBBrokenAddonLink &link, std::set<std::string> &seen )
	{
		char keyBuf[MAX_PATH];
		V_strncpy( keyBuf, link.name.c_str(), sizeof( keyBuf ) );
		V_strlower( keyBuf );
		std::string rowName = link.name;
		if ( !seen.insert( keyBuf ).second )
			rowName = "broken:" + link.path;
		KeyValues::AutoDelete row( rowName.c_str() );
		row->SetString( "addonid", link.name.c_str() );
		row->SetBool( "workshop", link.isWorkshop );
		row->SetBool( "broken", true );
		row->SetBool( "disabled", false );
		row->SetString( "location", link.path.c_str() );
		row->SetWString( "location_w", ToUnicode( link.path.c_str() ).c_str() );
		row->SetWString( "target_w", ToUnicode( link.target.c_str() ).c_str() );
		const std::string display = link.title.empty() ? link.name : link.title;
		row->SetWString( "addon", ToUnicode( display.c_str() ).c_str() );
		row->SetWString( "id", link.isWorkshop ? ToUnicode( link.name.c_str() ).c_str() : L"" );
		PopulateRowSizeAndDate( row, 0, GetPathLinkMtimeNative( link.path ) );
		const std::wstring search = ToUnicode( ( link.name + "\n" + display + "\n" + link.target + "\nbroken" ).c_str() );
		CUtlVector<wchar_t> filter;
		filter.CopyArray( search.c_str(), search.size() + 1 );
		row->SetWString( "search", V_wcslower( filter.Base() ) );
		SetRowStatus( row );
		m_pAddons->AddItem( row, 0, false, false );
	}

	vgui::Label *m_pSearchLabel;
	vgui::TextEntry *m_pSearch;
	vgui::MenuButton *m_pImport;
	vgui::Button *m_pFullscreen;
	vgui::CheckButton *m_pMultiSelect;
	vgui::Button *m_pSelectVisible;
	vgui::Button *m_pClearSelection;
	vgui::ComboBox *m_pFilter;
	vgui::ComboBox *m_pSort;
	CHL2SBNativeAddonList *m_pAddons;
	vgui::RichText *m_pDetails;
	vgui::Label *m_pStatus;
	vgui::Button *m_pEnable;
	vgui::Button *m_pDisable;
	vgui::Button *m_pRemove;
	vgui::Button *m_pCleanBroken;
	vgui::Button *m_pClose;
	vgui::DHANDLE<CHL2SBWorkshopImportDialog> m_hWorkshopImport;
	std::vector<HL2SBBrokenAddonLink> m_BrokenLinks;
	std::string m_PendingLocalDir;
	std::vector<std::string> m_PendingLocalGmas;
	bool m_bUpdateSelection = false;
	bool m_bFullscreen = false;
	int m_iSortMode = ADDON_SORT_NAME_ASC;
	int m_iDetailItem = -1;
	int m_iRestoreX = 0;
	int m_iRestoreY = 0;
	int m_iRestoreW = 0;
	int m_iRestoreH = 0;
};

vgui::DHANDLE<CHL2SBNativeAddonsDialog> s_NativeAddonsDialog;
}

void HL2SB_ShowNativeAddonsDialog()
{
	vgui::Panel *pParent = VGui_GetGameUIPanel();
	if ( !pParent )
		return;
	if ( !s_NativeAddonsDialog.Get() )
	{
		s_NativeAddonsDialog = new CHL2SBNativeAddonsDialog( pParent );
		s_NativeAddonsDialog->MoveToCenterOfScreen();
	}
	s_NativeAddonsDialog->Refresh();
	s_NativeAddonsDialog->Activate();
}
#endif

extern void HL2SB_RefreshGameContentPaths();
extern void HL2SB_MountSelectedGameContent();

void MountAddons()
{
	// Listen servers share the client's filesystem. Only report once at startup.
#ifdef CLIENT_DLL
	const bool bReportWorkshop = true;
#else
	const bool bReportWorkshop = engine->IsDedicatedServer();
#endif
	HL2SB_MountSelectedGameContent();
	HL2SB_RefreshGameContentPaths();
	HL2SB_LoadDisabledAddons( true );
	HL2SB_LoadDisabledWorkshopAddons( true );
	// GMod treats loose/legacy addons and Workshop content as separate groups.
	if ( CommandLine()->FindParm( "-noaddons" ) != 0 )
	{
		if ( hl2sb_dev_msgs.GetBool() )
			Msg( "[HL2SB] addons: -noaddons on the command line - skipping legacy addons\n" );
		HL2SB_MountGMAAddons( bReportWorkshop );
		return;
	}

	// Andrew; mount the Lua cache directory first. We consider this a temporary
	// addon used across servers
	char fullpath[ 512 ] = { 0 };
	bool bGetCurrentDirectory = V_GetCurrentDirectory( fullpath, sizeof( fullpath ) );
	if ( bGetCurrentDirectory )
	{
#ifdef CLIENT_DLL
		const char *gamePath = engine->GetGameDirectory();
#else
		char gamePath[ 256 ];
		engine->GetGameDir( gamePath, 256 );
#endif
		V_SetCurrentDirectory( gamePath );
	}
	filesystem->AddSearchPath( LUA_PATH_CACHE, "MOD", PATH_ADD_TO_TAIL );
	if ( bGetCurrentDirectory )
		V_SetCurrentDirectory( fullpath );

	FileFindHandle_t fh;

	char relativepath[ MAX_PATH ] = { 0 };
	char addonName[ 255 ] = { 0 };

	char const *fn = g_pFullFileSystem->FindFirstEx( LUA_PATH_ADDONS "/*", "MOD", &fh );
	while ( fn )
	{
		Q_strcpy( addonName, fn );
		if ( fn[0] != '.' )
		{
			if ( g_pFullFileSystem->FindIsDirectory( fh ) )
			{
				char absAddonPath[MAX_PATH];
				HL2SB_AddonsPath( LUA_PATH_ADDONS, absAddonPath, sizeof( absAddonPath ) );
				if ( absAddonPath[0] )
				{
					char fullEntry[MAX_PATH];
					V_ComposeFileName( absAddonPath, addonName, fullEntry, sizeof( fullEntry ) );
					if ( HL2SB_IsBrokenSymlink( fullEntry ) )
					{
						if ( hl2sb_dev_msgs.GetBool() )
							Warning( "[HL2SB] addons: '%s' is a broken symlink/junction (target missing) - skipping mount\n", addonName );
						fn = g_pFullFileSystem->FindNext( fh );
						continue;
					}
				}
				// HL2SB: the main-menu Addons dialog can switch an addon off;
				// a disabled one is not mounted (see HL2SB_IsAddonDisabled).
				if ( HL2SB_IsAddonDisabled( addonName ) || HL2SB_IsWorkshopAddonDirectory( addonName ) )
				{
					if ( hl2sb_dev_msgs.GetBool() && HL2SB_IsAddonDisabled( addonName ) )
					Msg( "[HL2SB] addons: '%s' is disabled - not mounted this session\n", addonName );
					fn = g_pFullFileSystem->FindNext( fh );
					continue;
				}

#ifdef GAME_DLL
				if ( hl2sb_dev_msgs.GetBool() )
				Msg( "Mounting addon \"%s\"...\n", addonName );
#endif

				Q_snprintf( relativepath, sizeof( relativepath ), LUA_PATH_ADDONS "/%s", addonName );
				char fullpath[ 512 ] = { 0 };
				bool bGetCurrentDirectory = V_GetCurrentDirectory( fullpath, sizeof( fullpath ) );
				if ( bGetCurrentDirectory )
				{
#ifdef CLIENT_DLL
					const char *gamePath = engine->GetGameDirectory();
#else
					char gamePath[ 256 ];
					engine->GetGameDir( gamePath, 256 );
#endif
					V_SetCurrentDirectory( gamePath );
				}
				filesystem->AddSearchPath( relativepath, "MOD", PATH_ADD_TO_TAIL );
				filesystem->AddSearchPath( relativepath, "GAME", PATH_ADD_TO_TAIL );
				if ( bGetCurrentDirectory )
					V_SetCurrentDirectory( fullpath );
			}
		}

		fn = g_pFullFileSystem->FindNext( fh );
	}
	g_pFullFileSystem->FindClose( fh );
	HL2SB_MountGMAAddons( bReportWorkshop );
}

//-----------------------------------------------------------------------------
// HL2SB: how the main menu's Addons dialog reaches this file.  Two globals,
// registered into the GameUI Lua state only (luamanager.cpp):
//
//   hl2sb_setaddon( name, enabled ) -> true when it took effect NOW
//   hl2sb_addons_live()             -> whether a change can take effect NOW
//-----------------------------------------------------------------------------
static int HL2SB_LuaSetAddon( lua_State *L )
{
	const char *pszName = luaL_checkstring( L, 1 );
	const bool bEnabled = ( lua_toboolean( L, 2 ) != 0 );

	lua_pushboolean( L, HL2SB_SetAddonEnabled( pszName, bEnabled ) );
	return 1;
}

static int HL2SB_LuaAddonsLive( lua_State *L )
{
	lua_pushboolean( L, HL2SB_AddonsApplyLive() );
	return 1;
}

#ifdef CLIENT_DLL
static int HL2SB_MenuViewFile( lua_State *L )
{
	const char *id = luaL_checkstring( L, 1 );
	if ( HL2SB_IsWorkshopAddonId( id ) && vgui::system() )
	{
		char url[128];
		V_snprintf( url, sizeof( url ), "https://steamcommunity.com/sharedfiles/filedetails/?id=%s", id );
		vgui::system()->ShellExecute( "open", url );
	}
	return 0;
}

static int HL2SB_MenuIsSubscribed( lua_State *L )
{
	// The menu polls this twice per group per frame. Use local installation
	// status until the menu has a Steam subscription provider.
	const char *id = luaL_checkstring( L, 1 );
	static std::map<std::string, bool> installed;
	static double refreshAt = 0;
	const double now = Plat_FloatTime();
	if ( now >= refreshAt )
	{
		installed.clear();
		refreshAt = now + 2.0;
	}
	bool present = false;
	if ( HL2SB_IsWorkshopAddonId( id ) )
	{
		auto it = installed.find( id );
		if ( it == installed.end() )
			it = installed.emplace( id, HL2SB_HasLocalWorkshopContent( engine->GetGameDirectory(), id ) ).first;
		present = it->second;
	}
	lua_pushboolean( L, present );
	return 1;
}

static const char kAddonPresetsFile[] = "settings/addonpresets.txt";

static int HL2SB_MenuLoadAddonPresets( lua_State *L )
{
	CUtlBuffer data;
	if ( !filesystem->ReadFile( kAddonPresetsFile, "MOD", data ) || !data.TellPut() )
		return 0;

	lua_pushlstring( L, static_cast<const char *>( data.Base() ), data.TellPut() );
	return 1;
}

static int HL2SB_MenuSaveAddonPresets( lua_State *L )
{
	size_t length;
	const char *json = luaL_checklstring( L, 1, &length );
	CUtlBuffer data;
	data.Put( json, static_cast<int>( length ) );
	filesystem->CreateDirHierarchy( "settings", "MOD" );
	if ( !filesystem->WriteFile( kAddonPresetsFile, "MOD", data ) )
		Warning( "Failed to save %s\n", kAddonPresetsFile );
	return 0;
}

int HL2SB_MenuFileInfo( lua_State *L );
int HL2SB_MenuPreview( lua_State *L );

static int HL2SB_MenuOpenWorkshop( lua_State * )
{
	if ( vgui::system() )
		vgui::system()->ShellExecute( "open", "https://steamcommunity.com/app/4000/workshop/" );
	return 0;
}

static int HL2SB_MenuDownloadedItems( lua_State *L )
{
	HL2SB_PushLocalWorkshopContent( L, engine->GetGameDirectory() );
	const int items = lua_gettop( L );
	const int count = (int)lua_objlen( L, items );
	lua_createtable( L, count, 0 );
	for ( int i = 1; i <= count; ++i )
	{
		lua_rawgeti( L, items, i );
		lua_getfield( L, -1, "wsid" );
		lua_rawseti( L, -3, i );
		lua_pop( L, 1 );
	}
	return 1;
}

// The menu always consumes a result, even without a Steam UGC provider.
// Keep remote search separate from the installed/subscribed items.
static int HL2SB_MenuGetList( lua_State *L )
{
	luaL_checktype( L, 7, LUA_TFUNCTION );
	lua_pushvalue( L, 7 );
	lua_newtable( L );
	lua_pushinteger( L, 0 ); lua_setfield( L, -2, "totalresults" );
	lua_newtable( L ); lua_setfield( L, -2, "results" );
	luasrc_pcall( L, 1, 0, 0 );
	return 0;
}

static int HL2SB_MenuFileUserInfo( lua_State *L )
{
	luaL_checktype( L, 2, LUA_TFUNCTION );
	lua_pushvalue( L, 2 );
	lua_newtable( L );
	lua_pushliteral( L, "Steam UGC unavailable" ); lua_setfield( L, -2, "error" );
	luasrc_pcall( L, 1, 0, 0 );
	return 0;
}

static int HL2SB_MenuUnavailable( lua_State *L )
{
	if ( lua_isfunction( L, 2 ) )
	{
		lua_pushvalue( L, 2 );
		lua_pushnil( L );
		luasrc_pcall( L, 1, 0, 0 );
	}
	return 0;
}

static int HL2SB_MenuPublish( lua_State *L )
{
	if ( lua_isfunction( L, 6 ) )
	{
		lua_pushvalue( L, 6 );
		lua_pushnil( L );
		lua_pushliteral( L, "Steam UGC unavailable" );
		luasrc_pcall( L, 2, 0, 0 );
	}
	return 0;
}

static int HL2SB_MenuSteamAction( lua_State * )
{
	// TODO: Steam UGC. Never remove a local archive or linked Workshop directory.
	return 0;
}

static int HL2SB_LuaShouldMountAddon( lua_State *L )
{
	const char *id = luaL_checkstring( L, 1 );
	for ( const WorkshopAddonChoice &choice : s_WorkshopAddonChoices )
	{
		if ( !V_strcmp( choice.id.String(), id ) )
		{
			lua_pushboolean( L, choice.enable );
			return 1;
		}
	}
	lua_pushboolean( L, HL2SB_IsWorkshopAddonId( id ) && !HL2SB_IsWorkshopAddonDisabled( id ) );
	return 1;
}

static int HL2SB_LuaSetShouldMountAddon( lua_State *L )
{
	const char *id = luaL_checkstring( L, 1 );
	luaL_checktype( L, 2, LUA_TBOOLEAN );
	if ( !HL2SB_IsWorkshopAddonId( id ) )
		return 0;

	const bool enable = lua_toboolean( L, 2 ) != 0;
	for ( WorkshopAddonChoice &choice : s_WorkshopAddonChoices )
	{
		if ( !V_strcmp( choice.id.String(), id ) )
		{
			choice.enable = enable;
			return 0;
		}
	}
	s_WorkshopAddonChoices.AddToTail( WorkshopAddonChoice{ CUtlString( id ), enable } );
	return 0;
}

static int HL2SB_LuaApplyAddons( lua_State *L )
{
	if ( !s_WorkshopAddonChoices.IsEmpty() &&
		HL2SB_ApplyWorkshopAddonChoices( s_WorkshopAddonChoices.Base(), s_WorkshopAddonChoices.Count() ) )
	{
		s_WorkshopAddonChoices.RemoveAll();
		lua_getglobal( L, "UpdateSubscribedAddons" );
		if ( lua_isfunction( L, -1 ) )
			luasrc_pcall( L, 0, 0, 0 );
		else
			lua_pop( L, 1 );
	}
	return 0;
}
#endif

void HL2SB_LuaRegisterAddons( lua_State *L )
{
	if ( L == NULL )
		return;

	lua_pushcfunction( L, HL2SB_LuaSetAddon );
	lua_setglobal( L, "hl2sb_setaddon" );

	lua_pushcfunction( L, HL2SB_LuaAddonsLive );
	lua_setglobal( L, "hl2sb_addons_live" );
#ifdef CLIENT_DLL
	s_WorkshopAddonChoices.RemoveAll();
	if ( HL2SB_IsGarrysModGameDirectory() )
	{
		lua_register( L, "LoadAddonPresets", HL2SB_MenuLoadAddonPresets );
		lua_register( L, "SaveAddonPresets", HL2SB_MenuSaveAddonPresets );
		lua_getglobal( L, "steamworks" );
		if ( !lua_istable( L, -1 ) )
		{
			lua_pop( L, 1 );
			lua_newtable( L );
		}
		static const luaL_Reg functions[] = {
			{ "ViewFile", HL2SB_MenuViewFile },
			{ "OpenWorkshop", HL2SB_MenuOpenWorkshop },
			{ "GetList", HL2SB_MenuGetList },
			{ "GetDownloadedItems", HL2SB_MenuDownloadedItems },
			{ "FileInfo", HL2SB_MenuFileInfo },
			{ "Download", HL2SB_MenuPreview },
			{ "FileUserInfo", HL2SB_MenuFileUserInfo },
			{ "DownloadUGC", HL2SB_MenuUnavailable },
			{ "RequestPlayerInfo", HL2SB_MenuUnavailable },
			{ "Publish", HL2SB_MenuPublish },
			{ "IsSubscribed", HL2SB_MenuIsSubscribed },
			{ "Subscribe", HL2SB_MenuSteamAction },
			{ "Unsubscribe", HL2SB_MenuSteamAction },
			{ "SetFavorite", HL2SB_MenuSteamAction },
			{ "Vote", HL2SB_MenuSteamAction },
			{ "MarkDownloadedItemAsUnused", HL2SB_MenuSteamAction },
			{ "ShouldMountAddon", HL2SB_LuaShouldMountAddon },
			{ "SetShouldMountAddon", HL2SB_LuaSetShouldMountAddon },
			{ "ApplyAddons", HL2SB_LuaApplyAddons },
			{ NULL, NULL }
		};
		luaL_register( L, NULL, functions );
		lua_setglobal( L, "steamworks" );
	}
#endif
}

//-----------------------------------------------------------------------------
// HL2SB: verdict tool for "the menu disabled an addon but it still loads".
// Prints the disabled list exactly as THIS dll read it, plus every addons/
// entry with its folder/file state and whether the disable applies to it.
// Run from the console after a start where a disabled addon showed up: a wrong
// read (empty list), a name mismatch (entry not flagged) or a missed mount is
// immediately visible instead of guessed at.
//-----------------------------------------------------------------------------
CON_COMMAND( hl2sb_addons_dump, "Dump the addon disabled list and mount state" )
{
	HL2SB_LoadDisabledAddons();

	Msg( "[HL2SB] addons: %d disabled entr%s:\n", s_DisabledAddons.Count(),
		( s_DisabledAddons.Count() == 1 ) ? "y" : "ies" );
	for ( int i = 0; i < s_DisabledAddons.Count(); ++i )
		Msg( "[HL2SB] addons:   disabled: '%s'\n", s_DisabledAddons[ i ].String() );
	HL2SB_LoadDisabledWorkshopAddons();
	for ( int i = 0; i < s_DisabledWorkshopAddons.Count(); ++i )
		Msg( "[HL2SB] Workshop: disabled by %s: '%s'\n", kWorkshopDisabledFile, s_DisabledWorkshopAddons[i].String() );

	FileFindHandle_t fh;
	char const *fn = g_pFullFileSystem->FindFirstEx( LUA_PATH_ADDONS "/*", "MOD", &fh );
	while ( fn )
	{
		if ( fn[0] != '.' )
		{
			Msg( "[HL2SB] addons:   addons/%s (%s)%s\n", fn,
				g_pFullFileSystem->FindIsDirectory( fh ) ? "folder" : "file",
				HL2SB_IsAddonDisabled( fn ) ? "  [DISABLED]" : "" );
		}
		fn = g_pFullFileSystem->FindNext( fh );
	}
	g_pFullFileSystem->FindClose( fh );
}
