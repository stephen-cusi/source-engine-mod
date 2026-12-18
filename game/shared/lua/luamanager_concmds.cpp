//===== Copyright © 1996-2005, Valve Corporation, All rights reserved. ======//
//
// Purpose: Lua console commands, reload helpers, and diagnostic utilities.
//          Extracted from luamanager.cpp without behavior changes.
//
//===========================================================================//

#include "cbase.h"
#include "filesystem.h"
#include "tier0/icommandline.h"
#include "utldict.h"
#include "luamanager_internal.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

#ifdef LUA_SDK
#ifdef CLIENT_DLL
	void HL2SB_RunLocalLuaCommand( const char *code )
	{
		if ( !L || !g_bLuaInitialized || HL2SB_ClientLuaRequiresServerApproval( L ) )
			return;

		const int top = lua_gettop( L );
		HL2SB_RunStringCore( L, code, "LuaCmd", true );
		lua_settop( L, top );
	}

	CON_COMMAND( lua_dostring_cl, "Run a Lua string" )
	{
		if ( !g_bLuaInitialized )
			return;

		if ( args.ArgC() == 1 )
		{
			Msg( "Usage: lua_dostring_cl <string>\n" );
			return;
		}

		int status = luasrc_dostring( L, args.ArgS() );
		if (status == 0 && lua_gettop(L) > 0) {  /* any result to print? */
		  lua_getglobal(L, "print");
		  lua_insert(L, 1);
		  if (lua_pcall(L, lua_gettop(L)-1, 0, 0) != 0)
			Warning("%s", lua_pushfstring(L,
							  "error calling " LUA_QL("print") " (%s)",
							  lua_tostring(L, -1)));
		}
		lua_settop(L, 0);  /* clear stack */
	}
#else
	CON_COMMAND( lua_dostring, "Run a Lua string" )
	{
		if ( !g_bLuaInitialized )
			return;

		if ( !UTIL_IsCommandIssuedByServerAdmin() )
			return;

		if ( args.ArgC() == 1 )
		{
			Msg( "Usage: lua_dostring <string>\n" );
			return;
		}

		int status = luasrc_dostring( L, args.ArgS() );
		if (status == 0 && lua_gettop(L) > 0) {  /* any result to print? */
		  lua_getglobal(L, "print");
		  lua_insert(L, 1);
		  if (lua_pcall(L, lua_gettop(L)-1, 0, 0) != 0)
			Warning("%s", lua_pushfstring(L,
							  "error calling " LUA_QL("print") " (%s)",
							  lua_tostring(L, -1)));
		}
		lua_settop(L, 0);  /* clear stack */
	}
#endif

//-----------------------------------------------------------------------------
// HL2SB: GMod-style script reload.
//
// GMod's lua_reloadents re-runs the entity scripts on the LIVE state; this fork
// re-runs its entity/weapon loaders on every map load but had no way to do it
// without leaving the map -- iterating on an addon therefore meant a full map
// reload each time.
//
// This runs the same loader sequence the map-load path runs (gameinterface.cpp
// for the server, cdll_client_int.cpp for the client), without the state reset:
// re-registering hooks/concommands overwrites by name (what those registries
// expect), and entity.register( ..., true ) overwrites the class table -- that
// bReload argument exists for exactly this.
//-----------------------------------------------------------------------------
static void HL2SB_LuaReloadCmd( const CCommand &args )
{
	if ( !g_bLuaInitialized )
	{
		Warning( "[HL2SB] lua_reloadents: Lua is not initialized yet\n" );
		return;
	}

	luasrc_LuaInfoMsgF( "[HL2SB] lua_reloadents: reloading scripted entities/weapons...\n" );

	luasrc_LoadWeapons();
	luasrc_LoadEntities();
#ifdef CLIENT_DLL
	luasrc_LoadEffects();
#endif

	// HL2SB (2026-09-21): rebuild the baseclass registry for the reloaded
	// classes -- see luasrc_RunEntsOnLoaded.
	luasrc_RunEntsOnLoaded();

	luasrc_LuaInfoMsgF( "[HL2SB] lua_reloadents: done\n" );
}

// GMod's command name, plus the fork's own alias for discoverability.
static ConCommand lua_reloadents_cmd( "lua_reloadents", HL2SB_LuaReloadCmd,
	"Reload all scripted entities (and weapons/effects) on the live state." );
static ConCommand hl2sb_lua_reload_cmd( "hl2sb_lua_reload", HL2SB_LuaReloadCmd,
	"Reload all scripted entities (and weapons/effects) on the live state." );

// ---------------------------------------------------------------------------
// HL2SB: GMod's gamemode_reload / gamemode_reload_cl.
//
// Reference semantics: re-run the gamemode files on the live state.  This is
// exactly the boot sequence (gameinterface.cpp / cdll_client_int.cpp walk
// base first, then the active gamemode, then re-publish GAMEMODE), so the
// reload re-walks it on the calling realm's state.  Scripts that re-register
// on reload (net receivers, concommands, hooks) are handled by the same
// re-entry guards the reference relies on (hook.lua / module loaders keep a
// loaded-table sentinel).
static void HL2SB_GamemodeReloadCmd( const CCommand &args )
{
	const char *pszCurrent = gamemode.GetString();
	if ( !pszCurrent || pszCurrent[ 0 ] == '\0' )
	{
		Warning( "gamemode_reload: no active gamemode\n" );
		return;
	}

	luasrc_LuaInfoMsgF( "[HL2SB] gamemode_reload: reloading '%s'\n", pszCurrent );
	luasrc_LoadGamemode( LUA_BASE_GAMEMODE );
	luasrc_LoadGamemode( pszCurrent );
	if ( luasrc_SetGamemode( pszCurrent ) )
	{
		extern void OPGM_InitializeGamemode( bool dispatchLoadHooks );
		OPGM_InitializeGamemode( false );
	}
	luasrc_LuaInfoMsgF( "[HL2SB] gamemode_reload: '%s' reloaded\n", pszCurrent );
}

// Both names exist in both realms of the reference build; each registration
// lands in its own realm DLL and acts on that realm's state.
static ConCommand gamemode_reload_cmd( "gamemode_reload", HL2SB_GamemodeReloadCmd,
	"Reload the current gamemode (re-runs base and the active gamemode files)." );
static ConCommand gamemode_reload_cl_cmd( "gamemode_reload_cl", HL2SB_GamemodeReloadCmd,
	"Reload the current gamemode (re-runs base and the active gamemode files)." );

#ifndef CLIENT_DLL
// ---------------------------------------------------------------------------
// HL2SB: GMod's lua_filestats (server realm).  Prints per-bucket counts of
// the Lua files visible to the loader under the game root, mirroring the
// reference command's purpose (statistics about the Lua file tree).
static int HL2SB_FileStatsWalk( const char *pszDir, const char *pszBucket,
                                CUtlDict<int, int> &buckets, int &total )
{
	char szWild[MAX_PATH];
	Q_snprintf( szWild, sizeof( szWild ), "%s/*", pszDir );
	FileFindHandle_t fh;
	const char *fn = g_pFullFileSystem->FindFirstEx( szWild, "MOD", &fh );
	int count = 0;
	while ( fn )
	{
		if ( fn[0] != '.' )
		{
			char szPath[MAX_PATH];
			Q_snprintf( szPath, sizeof( szPath ), "%s/%s", pszDir, fn );
			if ( g_pFullFileSystem->FindIsDirectory( fh ) )
			{
				count += HL2SB_FileStatsWalk( szPath, pszBucket, buckets, total );
			}
			else if ( Q_stristr( fn, ".lua" ) != NULL )
			{
				int idx = buckets.Find( pszBucket );
				if ( idx == buckets.InvalidIndex() )
					idx = buckets.Insert( pszBucket, 0 );
				buckets[idx]++;
				count++;
				total++;
			}
		}
		fn = g_pFullFileSystem->FindNext( fh );
	}
	g_pFullFileSystem->FindClose( fh );
	return count;
}

static void HL2SB_LuaFileStatsCmd( const CCommand &args )
{
	static const char *const kRoots[] = {
		"lua/gameui", "lua/includes", "lua/game", "lua/gamemodes",
		"lua/entities", "lua/weapons", "lua/effects", "lua/postprocess",
		"lua/matproxy", "lua/autorun", "lua/vgui", "lua/derma",
		"lua/skins", "lua/menu", "lua/drive", "lua/hl2sb",
	};
	CUtlDict<int, int> buckets;
	int total = 0;
	for ( int i = 0; i < ( int )NELEMS( kRoots ); i++ )
		HL2SB_FileStatsWalk( kRoots[i], kRoots[i] + 4 /* skip "lua/" */, buckets, total );

	Msg( "Lua file stats (MOD):\n" );
	for ( int i = buckets.First(); i != buckets.InvalidIndex(); i = buckets.Next(i) )
		Msg( "  %-14s %d\n", buckets.GetElementName(i), buckets[i] );
	Msg( "  %-14s %d\n", "total", total );
}

static ConCommand lua_filestats_cmd( "lua_filestats", HL2SB_LuaFileStatsCmd,
	"Print statistics about the Lua files under the game root." );
#endif

static int DoFileCompletion( const char *partial, char commands[ COMMAND_COMPLETION_MAXITEMS ][ COMMAND_COMPLETION_ITEM_LENGTH ] )
{
	const char *args = partial + strcspn( partial, " \t" );
	const int cmdLength = args - partial;
	args += strspn( args, " \t" );
	if ( *args == '"' )
		++args;

	char prefix[MAX_PATH];
	const int prefixLength = V_snprintf( prefix, sizeof( prefix ), "%s", args );
	if ( prefixLength >= sizeof( prefix ) || Q_strstr( prefix, ".." ) || Q_strstr( prefix, ":" ) )
		return 0;
	Q_FixSlashes( prefix, '/' );
	if ( prefix[0] == '/' )
		return 0;

	const bool hasLuaRoot = !Q_strnicmp( prefix, LUA_ROOT "/", sizeof( LUA_ROOT ) );
	const char *scriptPrefix = hasLuaRoot ? prefix + sizeof( LUA_ROOT ) : prefix;
	char wildcard[MAX_PATH];
	if ( V_snprintf( wildcard, sizeof( wildcard ), LUA_ROOT "/%s*", scriptPrefix ) >= sizeof( wildcard ) )
		return 0;

	const char *lastSlash = strrchr( prefix, '/' );
	const int dirLength = lastSlash ? lastSlash - prefix + 1 : 0;
	int count = 0;
	FileFindHandle_t find;
	for ( const char *name = g_pFullFileSystem->FindFirstEx( wildcard, "MOD", &find );
	      name && count < COMMAND_COMPLETION_MAXITEMS; name = g_pFullFileSystem->FindNext( find ) )
	{
		const char *extension = Q_GetFileExtension( name );
		if ( name[0] == '.' || g_pFullFileSystem->FindIsDirectory( find ) ||
		     !extension || Q_stricmp( extension, "lua" ) )
			continue;

		char completion[MAX_PATH];
		V_snprintf( completion, sizeof( completion ), "%.*s%s", dirLength, prefix, name );
		const char *quote = strpbrk( completion, " \t" ) ? "\"" : "";
		const int length = V_snprintf( commands[count], COMMAND_COMPLETION_ITEM_LENGTH,
		                               "%.*s %s%s%s", cmdLength, partial, quote, completion, quote );
		if ( length < COMMAND_COMPLETION_ITEM_LENGTH )
			++count;
	}
	g_pFullFileSystem->FindClose( find );
	return count;
}

// ---------------------------------------------------------------------------
// HL2SB: shared body for lua_dofile(_cl) / lua_openscript(_cl) /
// lua_refresh_file. The GMod-named open commands also require a .lua suffix.
// ---------------------------------------------------------------------------
static void HL2SB_LuaDoFile_Impl( const CCommand &args, bool bClient, const char *cmdname )
{
	if ( !g_bLuaInitialized )
		return;

	if ( args.ArgC() == 1 )
	{
		Msg( "Usage: %s <filename>\n", cmdname );
		return;
	}

#ifndef CLIENT_DLL
	// Server realm only -- the client has no such helper.
	if ( !UTIL_IsCommandIssuedByServerAdmin() )
		return;
#else
	if ( bClient && HL2SB_ClientLuaRequiresServerApproval( L ) )
	{
		Msg( "%s: refused, sv_allowcslua is 0\n", cmdname );
		return;
	}
#endif

	// Arg(1) drops the space added by console completion and accepts quoted paths.
	const char *requested = args.Arg( 1 );
	char filename[MAX_PATH];
	if ( V_snprintf( filename, sizeof( filename ), LUA_ROOT "/%s", requested ) >= sizeof( filename ) )
	{
		Warning( "%s: script path is too long\n", cmdname );
		return;
	}
	Q_FixSlashes( filename, '/' );

	char *script = filename + sizeof( LUA_ROOT );
	if ( !Q_strnicmp( script, LUA_ROOT "/", sizeof( LUA_ROOT ) ) )
		memmove( script, script + sizeof( LUA_ROOT ), Q_strlen( script + sizeof( LUA_ROOT ) ) + 1 );
	if ( !*script || *script == '/' || Q_strstr( script, ":" ) || Q_strstr( script, ".." ) )
	{
		Warning( "%s: invalid script path '%s'\n", cmdname, requested );
		return;
	}

	const bool openScript = !Q_strnicmp( cmdname, "lua_openscript", sizeof( "lua_openscript" ) - 1 );
	const char *extension = Q_GetFileExtension( script );
	if ( openScript && ( !extension || Q_strcmp( extension, "lua" ) ) )
	{
		Warning( "Couldn't include file '%s' - Not a .lua file!\n", requested );
		return;
	}

	if ( !filesystem->FileExists( filename, "MOD" ) )
	{
		Q_strlower( filename );
		if ( !filesystem->FileExists( filename, "MOD" ) )
		{
			Warning( "Couldn't include file '%s' - File not found under " LUA_ROOT "/\n", requested );
			return;
		}
	}

	// Keep the path relative to MOD so the loader can open loose and packed scripts.
	Msg( "Running script %s...\n", requested );
	luasrc_dofile( L, filename );
}

#ifdef CLIENT_DLL
	CON_COMMAND_F_COMPLETION( lua_dofile_cl, "Load and run a Lua file", 0, DoFileCompletion )
	{
		HL2SB_LuaDoFile_Impl( args, true, "lua_dofile_cl" );
	}

	// HL2SB: GMod's name for the same thing (2026-09-20).
	CON_COMMAND_F_COMPLETION( lua_openscript_cl, "Load and run a Lua file (GMod name for lua_dofile_cl)", 0, DoFileCompletion )
	{
		HL2SB_LuaDoFile_Impl( args, true, "lua_openscript_cl" );
	}

	/*
	** HL2SB: GMod's lua_run.  The only way to evaluate Lua in HL2SB used to be
	** lua_dofile_cl, which needs the code written to a file first, so there was no
	** way to poke at the Lua state from the console.  GMod has lua_run (server) and
	** lua_run_cl (client); they are separated by realm for the same reason
	** lua_dofile and lua_dofile_cl are -- both DLLs are loaded in a listen server
	** and a bare lua_run would be registered twice.
	*/
	CON_COMMAND( lua_run_cl, "Run a Lua string (client)" )
	{
		if ( !g_bLuaInitialized )
		{
			// HL2SB: the Lua state is created per level (CHLClient::LevelInitPreEntity),
			// so in the main menu there is nothing to run against -- say so instead of
			// returning silently, which looks like the command did not exist.
			Msg( "lua_run_cl: Lua is not initialized yet (enter a map first)\n" );
			return;
		}

		if ( HL2SB_ClientLuaRequiresServerApproval( L ) )
		{
			Msg( "lua_run_cl: refused, sv_allowcslua is 0\n" );
			return;
		}

		if ( args.ArgC() == 1 )
		{
			Msg( "Usage: lua_run_cl <lua code>\n" );
			return;
		}

		// HL2SB: run through the shared GMod core (chunk named "@lua_run_cl"),
		// so the GLua dialect (// comments, !=, DEFINE_BASECLASS) works in a
		// console one-liner exactly as it does in a file.
		HL2SB_RunStringCore( L, args.ArgS(), "lua_run_cl", true );
	}
#else
	CON_COMMAND_F_COMPLETION( lua_dofile, "Load and run a Lua file", 0, DoFileCompletion )
	{
		HL2SB_LuaDoFile_Impl( args, false, "lua_dofile" );
	}

	// HL2SB: GMod's name for the same thing (2026-09-20).
	CON_COMMAND_F_COMPLETION( lua_openscript, "Load and run a Lua file (GMod name for lua_dofile)", 0, DoFileCompletion )
	{
		HL2SB_LuaDoFile_Impl( args, false, "lua_openscript" );
	}

	// HL2SB: GMod's lua_refresh_file -- simulate a file change so auto-refresh
	// style reloads can be exercised by hand.  Same semantics as lua_dofile:
	// the file is re-executed top to bottom (note that, exactly like GMod, old
	// hook.Add/concommand.Add registrations from the previous run are NOT
	// removed -- clean them up in the file itself).
	CON_COMMAND_F_COMPLETION( lua_refresh_file, "Re-run a Lua file, simulating a file change", 0, DoFileCompletion )
	{
		HL2SB_LuaDoFile_Impl( args, false, "lua_refresh_file" );
	}

	// GMod-parity alias for lua_refresh_file.
	CON_COMMAND_F_COMPLETION( lua_autorefresh_file, "Manually refresh a serverside Lua script, as if it was auto refreshed by editing it.", 0, DoFileCompletion )
	{
		// HL2SB: GMod's -disableluarefresh launch parameter turns the refresh
		// system off.  This fork's refresh paths are manual, so honouring the
		// flag means refusing the manual entry point too.
		if ( CommandLine()->FindParm( "-disableluarefresh" ) != 0 )
		{
			Msg( "lua_autorefresh_file: -disableluarefresh is set\n" );
			return;
		}
		HL2SB_LuaDoFile_Impl( args, false, "lua_autorefresh_file" );
	}

	/* HL2SB: GMod's lua_run, server realm.  See the client one above. */
	CON_COMMAND( lua_run, "Run a Lua string (server)" )
	{
		if ( !g_bLuaInitialized )
			return;

		if ( !UTIL_IsCommandIssuedByServerAdmin() )
			return;

		if ( args.ArgC() == 1 )
		{
			Msg( "Usage: lua_run <lua code>\n" );
			return;
		}

		// HL2SB: same shared GMod core as lua_run_cl (chunk named "@lua_run").
		HL2SB_RunStringCore( L, args.ArgS(), "lua_run", true );
	}
#endif

// ---------------------------------------------------------------------------
// HL2SB: GMod-parity Lua management surface (2026-09-20).
//
// GMod ships a set of ConVars and diagnostics commands around its Lua system;
// addons and debugging workflows expect them.  What already existed here:
// lua_run(_cl), lua_dofile(_cl) (+GMod-name lua_openscript(_cl) above),
// lua_reloadents, include, AddCSLuaFile (no-op stub).  What this block adds:
//
//   sv_allowcslua   (in luamanager.cpp) - replicated, default 0
//   lua_openscript(_cl), lua_refresh_file        - GMod command names
//   lua_dumpfonts(_menu)      - dump the per-state font registry
//   lua_dumptimers(_cl/_sv/_menu) - dump timer.* state (needs timer.Dump,
//                               lua/includes/modules/timer.lua)
//   lua_filestats             - count lua/ files per top folder
//   sv_kickerrornum, lua_strict, lua_networkvar_bytespertick, lua_matproxy,
//   lua_log_cl, lua_log_sv    - GMod-parity ConVars (see each comment)
//
// Realm placement mirrors GMod: _cl commands register in client.dll, bare ones
// in server.dll, _menu ones in client.dll (the menu lua_State lives there --
// cdll_client_int.cpp calls luasrc_init_gameui).  No name is registered by
// both DLLs (a bare name in both would collide, exactly like lua_run).
// ---------------------------------------------------------------------------

static ConVar sv_kickerrornum( "sv_kickerrornum", "0", FCVAR_REPLICATED,
	"Kick a client after this many Lua errors (0 = never). HL2SB registers this for addon compatibility; the count is not enforced yet" );
static ConVar lua_strict( "lua_strict", "0", FCVAR_REPLICATED | FCVAR_NOTIFY,
	"Show optional Lua compatibility diagnostics without stopping scripts." );
static ConVar lua_networkvar_bytespertick( "lua_networkvar_bytespertick", "256", FCVAR_REPLICATED,
	"Bytes per tick available for NW variable replication. HL2SB NW variables are local-only, so this is advisory" );
static ConVar lua_matproxy( "lua_matproxy", "1", FCVAR_REPLICATED,
	"Enable Lua material proxies" );

// GMod's miscellaneous console variables (ConVars In Garrysmod): the names and
// defaults are the documented ones.  Entries whose feature needs a subsystem
// this tree does not carry are still registered so addons that query them read
// the reference value instead of nil.
#ifdef CLIENT_DLL
static ConVar cl_steamoverlay_pos( "cl_steamoverlay_pos", "1", FCVAR_ARCHIVE,
	"Corner in which Steam notifications appear (0 top-left, 1 top-right, 2 bottom-left, 3 bottom-right). No overlay in this build; registered for compatibility" );
static ConVar gmod_delete_temp_files( "gmod_delete_temp_files", "1", FCVAR_ARCHIVE,
	"Delete temporary files downloaded from servers such as sprays." );
#else
static ConVar gmod_sneak_attack( "gmod_sneak_attack", "1", FCVAR_REPLICATED,
	"If set to 0 disables HL2's sneak attack, where headshotting NPCs that have not seen the player is an instant kill" );
static ConVar mp_weaponrespawn( "mp_weaponrespawn", "0", FCVAR_ARCHIVE | FCVAR_REPLICATED,
	"Enables Half-Life 2 Deathmatch pickup respawning" );
#endif

static bool HL2SB_LuaStateReady( lua_State *pL, const char *cmdname, const char *realmname )
{
	if ( pL == NULL )
	{
		Msg( "%s: the %s Lua state is not available in this realm\n", cmdname, realmname );
		return false;
	}
	if ( pL == L && !g_bLuaInitialized )
	{
		Msg( "%s: Lua is not initialized yet (enter a map first)\n", cmdname );
		return false;
	}
	return true;
}

// Fonts live in a per-state registry table under the key below, filled by
// surface.CreateFont( name, fontData ) -- public/lua/vgui/LISurface.cpp owns
// the key, keep the two literals in sync.
#define HL2SB_LUA_FONTS_REGISTRY_KEY  "hl2sb_lua_fonts"

static void HL2SB_LuaDumpFonts( lua_State *pL, const char *cmdname )
{
	if ( !HL2SB_LuaStateReady( pL, cmdname, "target" ) )
		return;

	lua_getfield( pL, LUA_REGISTRYINDEX, HL2SB_LUA_FONTS_REGISTRY_KEY );
	if ( !lua_istable( pL, -1 ) )
	{
		lua_pop( pL, 1 );
		Msg( "%s: no fonts have been created in this state yet\n", cmdname );
		return;
	}

	int n = 0;
	lua_pushnil( pL );
	while ( lua_next( pL, -2 ) != 0 )
	{
		Msg( "  %-32s HFont %d\n", lua_tostring( pL, -2 ), (int)lua_tointeger( pL, -1 ) );
		++n;
		lua_pop( pL, 1 );
	}
	lua_pop( pL, 1 );
	Msg( "%s: %d font(s) registered in this state\n", cmdname, n );
}

static void HL2SB_LuaDumpTimers( lua_State *pL, const char *cmdname )
{
	if ( !HL2SB_LuaStateReady( pL, cmdname, "target" ) )
		return;

	// timer.* is a pure Lua module (lua/includes/modules/timer.lua); its table
	// is module-local, so the dump goes through timer.Dump() added there.
	luasrc_dostring( pL, "if timer ~= nil and type(timer.Dump) == \"function\" then timer.Dump() else print(\"[HL2SB] timer module (or its Dump) is not loaded in this realm\") end" );
}

#ifdef CLIENT_DLL
	CON_COMMAND( lua_dumpfonts, "Dump fonts registered via surface.CreateFont (client)" )
	{
		HL2SB_LuaDumpFonts( L, "lua_dumpfonts" );
	}

	CON_COMMAND( lua_dumpfonts_menu, "Dump fonts registered in the main-menu Lua state" )
	{
		HL2SB_LuaDumpFonts( LGameUI, "lua_dumpfonts_menu" );
	}

	CON_COMMAND( lua_dumptimers_cl, "Dump all active Lua timers (client)" )
	{
		HL2SB_LuaDumpTimers( L, "lua_dumptimers_cl" );
	}

	CON_COMMAND( lua_dumptimers_menu, "Dump all active Lua timers (menu)" )
	{
		HL2SB_LuaDumpTimers( LGameUI, "lua_dumptimers_menu" );
	}
#else
	CON_COMMAND( lua_dumptimers_sv, "Dump all active Lua timers (server)" )
	{
		HL2SB_LuaDumpTimers( L, "lua_dumptimers_sv" );
	}

	static int HL2SB_CountLuaFiles( const char *pszDir, int nDepth )
	{
		if ( nDepth > 8 )
			return 0;

		char szWild[ MAX_PATH ];
		Q_snprintf( szWild, sizeof( szWild ), "%s/*", pszDir );
		Q_FixSlashes( szWild );

		int n = 0;
		FileFindHandle_t fh;
		char const *fn = g_pFullFileSystem->FindFirstEx( szWild, "MOD", &fh );
		while ( fn )
		{
			if ( fn[ 0 ] != '.' )
			{
				char szSub[ MAX_PATH ];
				Q_snprintf( szSub, sizeof( szSub ), "%s/%s", pszDir, fn );
				if ( g_pFullFileSystem->FindIsDirectory( fh ) )
				{
					n += HL2SB_CountLuaFiles( szSub, nDepth + 1 );
				}
				else if ( Q_stristr( fn, ".lua" ) || Q_stristr( fn, ".dll" ) )
				{
					++n;
				}
			}
			fn = g_pFullFileSystem->FindNext( fh );
		}
		g_pFullFileSystem->FindClose( fh );
		return n;
	}

	// GMod's lua_filestats: summary of the Lua filesystem.  Ours counts what is
	// visible under lua/ in the MOD search path (own tree + mounted addons).
	CON_COMMAND( lua_filestats, "Show Lua file statistics (counts per lua/ folder)" )
	{
		if ( !g_pFullFileSystem )
			return;

		char szRoot[ MAX_PATH ];
		Q_snprintf( szRoot, sizeof( szRoot ), LUA_ROOT );
		Q_FixSlashes( szRoot );

		int nTotal = 0;
		FileFindHandle_t fh;
		char szWild[ MAX_PATH ];
		Q_snprintf( szWild, sizeof( szWild ), "%s/*", szRoot );
		Q_FixSlashes( szWild );

		Msg( "lua_filestats (search path \"MOD\", root %s):\n", szRoot );
		char const *fn = g_pFullFileSystem->FindFirstEx( szWild, "MOD", &fh );
		while ( fn )
		{
			if ( fn[ 0 ] != '.' )
			{
				char szSub[ MAX_PATH ];
				Q_snprintf( szSub, sizeof( szSub ), "%s/%s", szRoot, fn );
				if ( g_pFullFileSystem->FindIsDirectory( fh ) )
				{
					int n = HL2SB_CountLuaFiles( szSub, 1 );
					Msg( "  %-24s %d file(s)\n", fn, n );
					nTotal += n;
				}
				else if ( Q_stristr( fn, ".lua" ) )
				{
					Msg( "  %-24s 1 file(s)\n", fn );
					++nTotal;
				}
			}
			fn = g_pFullFileSystem->FindNext( fh );
		}
		g_pFullFileSystem->FindClose( fh );
		Msg( "  %-24s %d file(s)\n", "TOTAL", nTotal );
	}
#endif

#if DEBUG
#ifdef CLIENT_DLL
	CON_COMMAND( lua_dumpstack_cl, "Prints the Lua stack" )
	{
	  if (!g_bLuaInitialized)
	    return;
	  int n = lua_gettop(L);  /* number of objects */
	  int i;
	  lua_getglobal(L, "tostring");
	  for (i=1; i<=n; i++) {
		const char *s;
		lua_pushvalue(L, -1);  /* function to be called */
		lua_pushvalue(L, i);   /* value to print */
		lua_call(L, 1, 1);
		s = lua_tostring(L, -1);  /* get result */
		Warning( " %d:\t%s\n", i, s );
		lua_pop(L, 1);  /* pop result */
	  }
	  lua_pop(L, 1);  /* pop function */
	  if (n>0)
	    Warning( "Warning: %d object(s) left on the stack!\n", n );
	}
#else
	CON_COMMAND( lua_dumpstack, "Prints the Lua stack" )
	{
	  if (!g_bLuaInitialized)
	    return;
	  int n = lua_gettop(L);  /* number of objects */
	  int i;
	  lua_getglobal(L, "tostring");
	  for (i=1; i<=n; i++) {
		const char *s;
		lua_pushvalue(L, -1);  /* function to be called */
		lua_pushvalue(L, i);   /* value to print */
		lua_call(L, 1, 1);
		s = lua_tostring(L, -1);  /* get result */
		Warning( " %d:\t%s\n", i, s );
		lua_pop(L, 1);  /* pop result */
	  }
	  lua_pop(L, 1);  /* pop function */
	  if (n>0)
	    Warning( "Warning: %d object(s) left on the stack!\n", n );
	}
#endif
#endif
#endif
