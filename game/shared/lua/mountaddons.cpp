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
#include "vgui_controls/Frame.h"
#include "vgui_controls/ListPanel.h"
#include "vgui_controls/RichText.h"
#include "vgui_controls/TextEntry.h"
#include <map>
#include <set>
#include <string>
#ifdef _WIN32
#include <windows.h>
#undef ShellExecute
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
static bool s_CheckReadonlyFiles;
static std::map<std::string, std::string> s_ReportedLocalConflicts;

void HL2SB_LocalAddonDiagnosticsConnect( CreateInterfaceFn factory )
{
	s_LocalAddonDiagnostics = factory ? static_cast<IHL2SBLocalAddonDiagnostics *>(
		factory( HL2SB_LOCAL_ADDON_DIAGNOSTICS_VERSION, NULL ) ) : NULL;
	s_ScanLocalConflicts = s_CheckReadonlyFiles = factory != NULL;
	s_ReportedLocalConflicts.clear();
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

void HL2SB_FlushLocalAddonDiagnostics( lua_State *menu )
{
	if ( !menu )
		return;
	lua_getglobal( menu, "FireProblem" );
	const bool ready = lua_isfunction( menu, -1 );
	lua_pop( menu, 1 );
	if ( !ready )
		return;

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

	FILE *fp = fopen( szFull, "w" );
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

class CHL2SBNativeAddonsDialog : public vgui::Frame
{
	DECLARE_CLASS_SIMPLE( CHL2SBNativeAddonsDialog, vgui::Frame );

public:
	explicit CHL2SBNativeAddonsDialog( vgui::Panel *pParent ) : BaseClass( pParent, "NativeAddonsDialog" )
	{
		SetTitle( "#HL2SB_MainMenu_Addons", false );
		SetSizeable( false );
		SetMinimizeButtonVisible( false );
		SetMaximizeButtonVisible( false );
		SetDeleteSelfOnClose( true );

		int screenWidth, screenHeight;
		vgui::surface()->GetScreenSize( screenWidth, screenHeight );
		SetSize( MIN( 760, screenWidth - 16 ), MIN( 560, screenHeight - 16 ) );

		m_pSearchLabel = new vgui::Label( this, "AddonSearchLabel", "#HL2SB_NativeAddons_Search" );
		m_pSearch = new vgui::TextEntry( this, "AddonSearch" );
		m_pSearch->SetMaximumCharCount( 255 );
		m_pSearch->SetAllowNonAsciiCharacters( true );
		m_pSearch->AddActionSignalTarget( this );
		m_pMultiSelect = new vgui::CheckButton( this, "MultiSelect", "#HL2SB_NativeAddons_MultiSelect" );
		m_pSelectVisible = new vgui::Button( this, "SelectVisible", "#HL2SB_NativeAddons_SelectVisible", this, "selectvisible" );
		m_pClearSelection = new vgui::Button( this, "ClearSelection", "#HL2SB_NativeAddons_ClearSelection", this, "clearselection" );
		m_pAddons = new CHL2SBNativeAddonList( this, m_pMultiSelect );
		m_pAddons->AddActionSignalTarget( this );
		const int secondaryWidth = MIN( 128, GetWide() / 4 );
		m_pAddons->AddColumnHeader( 0, "addon", "#HL2SB_NativeAddons_Name", GetWide() - 40 - 2 * secondaryWidth );
		m_pAddons->AddColumnHeader( 1, "id", "#HL2SB_NativeAddons_WorkshopId", secondaryWidth );
		m_pAddons->AddColumnHeader( 2, "state", "#HL2SB_NativeAddons_State", secondaryWidth );
		m_pDetails = new vgui::RichText( this, "AddonDetails" );
		m_pDetails->SetUnusedScrollbarInvisible( true );
		m_pStatus = new vgui::Label( this, "AddonStatus", "" );
		m_pEnable = new vgui::Button( this, "Enable", "#HL2SB_NativeAddons_Enable", this, "enable" );
		m_pDisable = new vgui::Button( this, "Disable", "#HL2SB_NativeAddons_Disable", this, "disable" );
		m_pClose = new vgui::Button( this, "Close", "#GameUI_Close", this, "Close" );
	}

	void Refresh()
	{
		m_pAddons->RemoveAll();
		std::set<std::string> seen;
		// Read Workshop first so a second representation of the same addon cannot hide its metadata.
		LoadWorkshopAddons( seen );

		char addonRoot[MAX_PATH], addonPattern[MAX_PATH];
		HL2SB_AddonsPath( LUA_PATH_ADDONS, addonRoot, sizeof( addonRoot ) );
		if ( addonRoot[0] )
		{
			V_ComposeFileName( addonRoot, "*", addonPattern, sizeof( addonPattern ) );
			FileFindHandle_t find = FILESYSTEM_INVALID_FIND_HANDLE;
			for ( const char *name = filesystem->FindFirst( addonPattern, &find ); name; name = filesystem->FindNext( find ) )
			{
				if ( name[0] == '.' )
					continue;
				if ( filesystem->FindIsDirectory( find ) )
				{
					AddAddon( name, name, HL2SB_IsWorkshopAddonDirectory( name ), HL2SBLocalGMAMetadata(), seen );
					continue;
				}
				const char *extension = V_GetFileExtension( name );
				if ( !extension || V_stricmp( extension, "gma" ) )
					continue;
				char id[MAX_PATH];
				V_StripExtension( name, id, sizeof( id ) );
				HL2SBLocalGMAMetadata metadata;
				const std::string archive = std::string( addonRoot ) + "/" + name;
				HL2SB_ReadLocalGMAMetadata( archive.c_str(), metadata );
				AddAddon( id, name, HL2SB_IsWorkshopAddonId( id ), metadata, seen );
			}
			if ( find != FILESYSTEM_INVALID_FIND_HANDLE )
				filesystem->FindClose( find );
		}

		m_pAddons->SetSortColumn( 0 );
		m_pAddons->ResetScrollBar();
		ApplySearch();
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
		const int searchLabelWidth = MIN( 144, contentWidth / 3 );
		const int selectorWidth = ( contentWidth - 16 ) / 3;
		const int buttonWidth = MIN( 126, selectorWidth );
		const int buttonY = GetTall() - buttonHeight - 12;
		const int listY = 40 + 2 * buttonHeight;
		const int detailsHeight = MIN( 132, MAX( 32, ( buttonY - listY - 34 ) / 3 ) );
		const int detailsY = buttonY - 30 - detailsHeight;
		m_pSearchLabel->SetBounds( 12, 28, searchLabelWidth, buttonHeight );
		m_pSearch->SetBounds( 20 + searchLabelWidth, 28, contentWidth - searchLabelWidth - 8, buttonHeight );
		m_pMultiSelect->SetBounds( 12, 34 + buttonHeight, selectorWidth, buttonHeight );
		m_pSelectVisible->SetBounds( 20 + selectorWidth, 34 + buttonHeight, selectorWidth, buttonHeight );
		m_pClearSelection->SetBounds( 28 + 2 * selectorWidth, 34 + buttonHeight, selectorWidth, buttonHeight );
		m_pAddons->SetBounds( 12, listY, contentWidth, MAX( 1, detailsY - listY - 6 ) );
		m_pDetails->SetBounds( 12, detailsY, contentWidth, detailsHeight );
		m_pStatus->SetBounds( 12, buttonY - 26, contentWidth, 22 );
		m_pEnable->SetBounds( 12, buttonY, buttonWidth, buttonHeight );
		m_pDisable->SetBounds( 20 + buttonWidth, buttonY, buttonWidth, buttonHeight );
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
		if ( !V_stricmp( command, "selectvisible" ) )
		{
			const int count = m_pAddons->GetItemCount();
			for ( int i = 0; i < count; ++i )
			{
				const int item = m_pAddons->GetItemIDFromRow( i );
				if ( !m_pAddons->IsItemSelected( item ) )
					m_pAddons->AddSelectedItem( item );
			}
			return;
		}
		if ( !V_stricmp( command, "clearselection" ) )
		{
			m_pAddons->ClearSelectedItems();
			m_pAddons->Repaint();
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
	MESSAGE_FUNC( OnTextChanged, "TextChanged" )
	{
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

	static bool AddonsDisabledAtLaunch()
	{
		return CommandLine()->HasParm( "-noaddons" ) && CommandLine()->HasParm( "-noworkshop" );
	}

	static std::wstring ToUnicode( const char *text )
	{
		CUtlVector<wchar_t> buffer;
		buffer.SetCount( V_strlen( text ) + 1 );
		V_UTF8ToUnicode( text, buffer.Base(), buffer.Count() * sizeof( wchar_t ), STRINGCONVERT_REPLACE );
		return std::wstring( buffer.Base() );
	}

	static std::string GetLuaStringField( lua_State *lua, const char *key )
	{
		lua_getfield( lua, -1, key );
		const char *value = lua_tostring( lua, -1 );
		std::string result = value ? value : "";
		lua_pop( lua, 1 );
		return result;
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
					AddAddon( id.c_str(), id.c_str(), true, metadata, seen );
				}
			}
			lua_pop( LGameUI, 1 );
		}
		lua_pop( LGameUI, 1 );
	}

	void SetStatusMessage( bool failed )
	{
		m_pStatus->SetText( failed ? "#HL2SB_NativeAddons_ApplyFailed" :
			AddonsDisabledAtLaunch() ? "#HL2SB_NativeAddons_DisabledAtLaunch" :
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
			if ( !row || row->GetBool( "disabled" ) != enable )
				continue;
			changed.AddToTail( item );
			if ( row->GetBool( "workshop" ) && HL2SB_IsGarrysModGameDirectory() )
			{
				const WorkshopAddonChoice choice = { CUtlString( row->GetName() ), enable };
				workshop.AddToTail( choice );
			}
			else
				HL2SB_SetAddonEnabled( row->GetName(), enable );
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

	void ApplySearch()
	{
		wchar_t query[256];
		m_pSearch->GetText( query, sizeof( query ) );
		std::wstring search = V_wcslower( query );
		const size_t first = search.find_first_not_of( L" \t" );
		if ( first == std::wstring::npos )
			search.clear();
		else
			search = search.substr( first, search.find_last_not_of( L" \t" ) - first + 1 );
		for ( int item = m_pAddons->FirstItem(); item != m_pAddons->InvalidItemID(); item = m_pAddons->NextItem( item ) )
		{
			KeyValues *row = m_pAddons->GetItem( item );
			m_pAddons->SetItemVisible( item, search.empty() || wcsstr( row->GetWString( "search" ), search.c_str() ) );
		}
		m_pAddons->SetEmptyListText( search.empty() ? "#HL2SB_NativeAddons_Empty" : "#HL2SB_NativeAddons_NoMatches" );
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
		bool enable = false, disable = false;
		for ( int i = 0; i < count; ++i )
		{
			KeyValues *row = m_pAddons->GetItem( m_pAddons->GetSelectedItem( i ) );
			if ( row )
			{
				const bool disabled = row->GetBool( "disabled" );
				enable |= disabled;
				disable |= !disabled;
			}
		}
		const bool blocked = AddonsDisabledAtLaunch();
		m_pEnable->SetEnabled( !blocked && enable );
		m_pDisable->SetEnabled( !blocked && disable );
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
			AppendDetail( details, row->GetWString( "id" ), "#HL2SB_NativeAddons_WorkshopId", L"Workshop ID" );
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
		const bool disabled = row->GetBool( "workshop" ) ? HL2SB_IsWorkshopAddonDisabled( row->GetName() ) :
			HL2SB_IsAddonDisabled( row->GetName() );
		row->SetBool( "disabled", disabled );
		const wchar_t *status = g_pVGuiLocalize->Find( disabled ? "#HL2SB_NativeAddons_Disabled" : "#HL2SB_NativeAddons_Enabled" );
		row->SetWString( "state", status ? status : disabled ? L"Disabled" : L"Enabled" );
	}

	void AddAddon( const char *id, const char *name, bool workshop, const HL2SBLocalGMAMetadata &metadata,
		std::set<std::string> &seen )
	{
		char key[MAX_PATH];
		V_strncpy( key, id, sizeof( key ) );
		V_strlower( key );
		if ( !seen.insert( key ).second )
			return;
		KeyValues::AutoDelete row( id );
		row->SetBool( "workshop", workshop );
		row->SetWString( "addon", ToUnicode( metadata.title.empty() ? name : metadata.title.c_str() ).c_str() );
		row->SetWString( "id", workshop ? ToUnicode( id ).c_str() : L"" );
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

	vgui::Label *m_pSearchLabel;
	vgui::TextEntry *m_pSearch;
	vgui::CheckButton *m_pMultiSelect;
	vgui::Button *m_pSelectVisible;
	vgui::Button *m_pClearSelection;
	CHL2SBNativeAddonList *m_pAddons;
	vgui::RichText *m_pDetails;
	vgui::Label *m_pStatus;
	vgui::Button *m_pEnable;
	vgui::Button *m_pDisable;
	vgui::Button *m_pClose;
	bool m_bUpdateSelection = false;
	int m_iDetailItem = -1;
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
