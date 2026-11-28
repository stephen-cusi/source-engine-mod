//-----------------------------------------------------------------------------
// HL2SB (sbrust): GMod's third-party binary module contract.
//
// GMod loads binary modules from <game>/lua/bin/ named
//     gm{sv,cl}_{name}_{platform}.dll|.so     (e.g. gmsv_foo_win64.dll)
// and calls their exported  int gmod13_open(lua_State*)  -- and
// gmod13_close(lua_State*) at state teardown.  The module resolves the Lua
// C API itself from the already-loaded lua_shared library (the reason Lua
// builds as a shlib in this branch).
//
// This file implements the engine half as GMod has it inside lua_shared:
//   HL2SB_InstallBinaryModuleSearcher(L, gamedir)  - installs a
//       package.searchers entry that maps require("name") to the module file
//       and invokes gmod13_open (Lua-file searchers run first, so a Lua
//       module with the same name still wins).
//   HL2SB_RunBinaryModuleCloses(L)                 - calls every loaded
//       module's gmod13_close once, right before the engine tears the state
//       down (luamanager's two lua_close sites).
//
// Lives in the lua_shared target on purpose: it is plain C with no engine
// dependencies, so a standalone host (see sbrust/host-test) can exercise the
// exact same code path the game runs.
//
// Naming/platform table (fork convention -- GMod has no android column):
//   win64/win32, linux64/linux, android64/android32, osx64/osx
// chosen at compile time: a binary only ever runs on the ABI it was built
// for, so the suffix is a property of this DLL, not of the runtime.
//
// NOTE: keep this file pure ASCII -- MSVC reads it as code page 936 and a
// UTF-8 byte sequence ending in 0x5C would line-splice the next directive.
//-----------------------------------------------------------------------------

#define LUA_LIB /* LUA_API -> dllexport on Windows (same pattern as bit.c) */
#include "lua.h"
#include "lauxlib.h"

#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

/* Platform suffix: compile-time constant (sbrust plan). */
static const char *HL2SB_BinModSuffix( void )
{
#if defined( _WIN64 )
	return "win64";
#elif defined( _WIN32 )
	return "win32";
#elif defined( __ANDROID__ ) && ( defined( __aarch64__ ) || defined( __x86_64__ ) )
	return "android64";
#elif defined( __ANDROID__ )
	return "android32";
#elif defined( __APPLE__ ) && ( defined( __aarch64__ ) || defined( __x86_64__ ) )
	return "osx64";
#elif defined( __APPLE__ )
	return "osx";
#elif defined( __aarch64__ ) || defined( __x86_64__ )
	return "linux64";
#else
	return "linux";
#endif
}

static const char *HL2SB_BinModExt( void )
{
#ifdef _WIN32
	return ".dll";
#else
	return ".so";
#endif
}

/* GMod's realm prefix formula (util.lua:407): CLIENT and not MENU_DLL -> cl,
 * otherwise sv.  Note the menu realm uses the sv prefix on purpose (GMod
 * quirk), and on Android system.IsLinux() is true so the suffix table in
 * util.lua carries a separate android column. */
static const char *HL2SB_BinModPrefix( lua_State *L )
{
	int bClient = 0;
	int bMenu = 0;

	lua_getglobal( L, "CLIENT" );
	bClient = lua_toboolean( L, -1 );
	lua_pop( L, 1 );

	lua_getglobal( L, "MENU_DLL" );
	bMenu = lua_toboolean( L, -1 );
	lua_pop( L, 1 );

	if ( bClient && !bMenu )
		return "cl";
	return "sv";
}

#ifndef _WIN32
static int HL2SB_IsBinaryModuleInstalled( lua_State *L )
{
	size_t length;
	const char *name;
	const int type = lua_type( L, 1 );
	if ( type != LUA_TSTRING )
		return luaL_error( L, "bad argument #1 to 'IsBinaryModuleInstalled' (string expected, got %s)",
			lua_typename( L, type == LUA_TNONE ? LUA_TNIL : type ) );
	name = lua_tolstring( L, 1, &length );
	if ( !length )
		return luaL_error( L, "bad argument #1 to 'IsBinaryModuleInstalled' (string cannot be empty)" );

	lua_getglobal( L, "file" );
	lua_getfield( L, -1, "Exists" );
	lua_pushfstring( L, "lua/bin/gm%s_%s_%s%s",
		HL2SB_BinModPrefix( L ), name, HL2SB_BinModSuffix(), HL2SB_BinModExt() );
	lua_pushliteral( L, "MOD" );
	lua_call( L, 2, 1 );
	return 1;
}

LUA_API void HL2SB_InstallBinaryModuleQuery( lua_State *L )
{
	lua_getglobal( L, "util" );
	if ( lua_istable( L, -1 ) )
	{
		lua_pushcfunction( L, HL2SB_IsBinaryModuleInstalled );
		lua_setfield( L, -2, "IsBinaryModuleInstalled" );
	}
	lua_pop( L, 1 );
}
#endif

/* Pass the module path as the sole Lua argument to gmod13_open. */
static int HL2SB_BinModLoader( lua_State *L )
{
	lua_CFunction pfnOpen = ( lua_CFunction )lua_touserdata( L, lua_upvalueindex( 1 ) );
	lua_settop( L, 0 );
	lua_pushvalue( L, lua_upvalueindex( 2 ) );
	return pfnOpen( L );
}

/* Protected wrapper for gmod13_close: an error inside close must not
 * longjmp out of the shutdown path. */
static int HL2SB_BinModCloser( lua_State *L )
{
	lua_CFunction pfnClose = ( lua_CFunction )lua_touserdata( L, lua_upvalueindex( 1 ) );
	pfnClose( L );
	return 0;
}

#define HL2SB_BINMOD_CLOSES_KEY "HL2SB_BINMOD_CLOSES"

/* Register the close function in a registry table (key = full path); the
 * engine walks and calls them right before lua_close. */
static void HL2SB_BinModRegisterClose( lua_State *L, const char *pszPath, lua_CFunction pfnClose )
{
	if ( pfnClose == NULL )
		return;

	lua_getfield( L, LUA_REGISTRYINDEX, HL2SB_BINMOD_CLOSES_KEY );
	if ( !lua_istable( L, -1 ) )
	{
		lua_pop( L, 1 );
		lua_newtable( L );
		lua_pushvalue( L, -1 );
		lua_setfield( L, LUA_REGISTRYINDEX, HL2SB_BINMOD_CLOSES_KEY );
	}

	lua_pushstring( L, pszPath );
	lua_pushlightuserdata( L, (void *)pfnClose );
	lua_pushcclosure( L, HL2SB_BinModCloser, 1 );
	lua_settable( L, -3 );

	lua_pop( L, 1 );
}

/* The searcher: returns the loader function, or an error note (require
 * aggregates searcher errors into "module 'x' not found").  Error strings
 * are verbatim from lua_shared.dll's string table. */
static int HL2SB_BinaryModuleSearcher( lua_State *L )
{
	const char *pszName = lua_tolstring( L, 1, NULL );
	const char *pszGameDir;
	const char *pszPrefix;
	char szPath[ 1024 ];

	if ( pszName == NULL || pszName[ 0 ] == '\0' )
	{
		lua_pushliteral( L, "\n\tModule not found!" );
		return 1;
	}

	/* Path safety: no directory separators or upward traversal in the name. */
	if ( strstr( pszName, ".." ) || strchr( pszName, '/' ) || strchr( pszName, '\\' ) )
	{
		lua_pushfstring( L, "\n\tModule not found! (invalid name '%s')", pszName );
		return 1;
	}

	pszGameDir = lua_tolstring( L, lua_upvalueindex( 1 ), NULL );
	pszPrefix = HL2SB_BinModPrefix( L );

	snprintf( szPath, sizeof( szPath ), "%s/lua/bin/gm%s_%s_%s%s",
		pszGameDir ? pszGameDir : "", pszPrefix, pszName, HL2SB_BinModSuffix(), HL2SB_BinModExt() );

#ifdef _WIN32
	{
		HMODULE hLib;
		UINT uOldErrorMode = SetErrorMode( SEM_FAILCRITICALERRORS );
		hLib = LoadLibraryA( szPath );
		SetErrorMode( uOldErrorMode );
		if ( hLib == NULL )
		{
			lua_pushfstring( L, "\n\tCouldn't load module library! (%s)", szPath );
			return 1;
		}
		else
		{
			lua_CFunction pfnOpen = ( lua_CFunction )GetProcAddress( hLib, "gmod13_open" );
			lua_CFunction pfnClose = ( lua_CFunction )GetProcAddress( hLib, "gmod13_close" );
			if ( pfnOpen == NULL )
			{
				lua_pushfstring( L, "\n\tCouldn't find function in library! (%s)", szPath );
				return 1;
			}
			HL2SB_BinModRegisterClose( L, szPath, pfnClose );
			lua_pushlightuserdata( L, (void *)pfnOpen );
			lua_pushstring( L, szPath );
			lua_pushcclosure( L, HL2SB_BinModLoader, 2 );
		}
	}
#else
	{
		void *hLib = dlopen( szPath, RTLD_NOW );
		if ( hLib == NULL )
		{
			const char *pszDl = dlerror();
			lua_pushfstring( L, "\n\tCouldn't load module library! (%s) [%s]",
				szPath, pszDl ? pszDl : "unknown dlopen failure" );
			return 1;
		}
		else
		{
			lua_CFunction pfnOpen = ( lua_CFunction )dlsym( hLib, "gmod13_open" );
			lua_CFunction pfnClose = ( lua_CFunction )dlsym( hLib, "gmod13_close" );
			if ( pfnOpen == NULL )
			{
				lua_pushfstring( L, "\n\tCouldn't find function in library! (%s)", szPath );
				return 1;
			}
			HL2SB_BinModRegisterClose( L, szPath, pfnClose );
			lua_pushlightuserdata( L, (void *)pfnOpen );
			lua_pushstring( L, szPath );
			lua_pushcclosure( L, HL2SB_BinModLoader, 2 );
		}
	}
#endif

	return 1;
}

/* Engine call site: tail of luasrc_setmodulepaths (shared by the menu,
 * server and client states).  Absolute game dir -- Android's cwd is "/",
 * so a relative loadlib path could never work; absolute from day one.
 *
 * extern "C" guard on the exported entry points: this tree may be compiled
 * as C++ (lapi.h's HL2SB_LuaApiStackOverflow exports decorated for the same
 * reason), and the undecorated names are what modules bind to. */
#ifdef __cplusplus
extern "C" {
#endif

LUA_API void HL2SB_InstallBinaryModuleSearcher( lua_State *L, const char *pszGameDir )
{
	if ( L == NULL )
		return;

	/* upvalue 1 = game dir */
	lua_pushstring( L, pszGameDir ? pszGameDir : "" );
	lua_pushcclosure( L, HL2SB_BinaryModuleSearcher, 1 );	/* [fn] */

	/* table.insert( package.searchers, 3, fn ) -- after preload(1) and the
	 * Lua-file searcher(2), before the legacy cpath searcher: GMod tries
	 * Lua modules first, binary second.  The core here is LuaJIT (Lua 5.1),
	 * whose searcher table spells "loaders"; keep the 5.2+ "searchers" name
	 * working whenever a future core provides it. */
	lua_getglobal( L, "table" );				/* [fn table] */
	lua_getfield( L, -1, "insert" );			/* [fn table insert] */
	lua_getglobal( L, "package" );				/* [fn table insert package] */
	lua_getfield( L, -1, "searchers" );			/* [fn table insert package searchers|nil] */
	if ( lua_isnil( L, -1 ) )
	{
		lua_pop( L, 1 );
		lua_getfield( L, -1, "loaders" );			/* [fn table insert package loaders] */
	}
	lua_remove( L, -2 );					/* [fn table insert searchers] */
	lua_pushinteger( L, 3 );				/* [fn table insert searchers 3] */
	lua_pushvalue( L, -5 );					/* [fn table insert searchers 3 fn] */
	lua_call( L, 3, 0 );					/* [fn table] */
	lua_pop( L, 2 );

	/* stash the absolute game dir: GMOD_LoadBinaryModule resolves bare
	 * module names through it after the searcher's upvalue is gone. */
	lua_pushstring( L, pszGameDir ? pszGameDir : "" );
	lua_setfield( L, LUA_REGISTRYINDEX, "HL2SB_GAMEDIR" );

	/* close registry */
	lua_newtable( L );
	lua_setfield( L, LUA_REGISTRYINDEX, HL2SB_BINMOD_CLOSES_KEY );
}

/* Engine call site: before each lua_close.  Calls every loaded module's
 * gmod13_close once, swallows errors (no longjmp out of shutdown), then
 * clears the registry so a double run is a no-op. */
LUA_API void HL2SB_RunBinaryModuleCloses( lua_State *L )
{
	if ( L == NULL )
		return;

	lua_getfield( L, LUA_REGISTRYINDEX, HL2SB_BINMOD_CLOSES_KEY );
	if ( lua_istable( L, -1 ) )
	{
		lua_pushnil( L );
		while ( lua_next( L, -2 ) != 0 )
		{
			/* stack: ... table key value */
			if ( lua_isfunction( L, -1 ) )
				lua_pcall( L, 0, 0, 0 );	/* pcall consumes the closure; key stays on top */
			else
				lua_pop( L, 1 );		/* pop the non-function value; key stays on top */
		}
	}
	lua_pop( L, 1 );

	lua_pushnil( L );
	lua_setfield( L, LUA_REGISTRYINDEX, HL2SB_BINMOD_CLOSES_KEY );
}

/* GMod's GMOD_LoadBinaryModule (lua_shared 0x1cab0, called with the
 * module path/name as its second argument): resolve the library, look up
 * the "gmod13_open" entry (the literal its helper passes down) and run it.
 * Ours returns 0 on success; on failure it pushes the same style of note
 * GMod's loader builds ("Couldn't load module library! (%s)") and returns
 * -1, with the error left on top of the stack. */
LUA_API int GMOD_LoadBinaryModule( lua_State *L, const char *pszPath )
{
	char szPath[ 1024 ];
	const char *pszUse;
	const char *pszGameDir;
	const char *pszEntry;
	size_t nPath, nExt;
	lua_CFunction pfnOpen;
	lua_CFunction pfnClose;

	if ( L == NULL )
		return -1;

	if ( pszPath == NULL || pszPath[ 0 ] == '\0' )
	{
		lua_pushliteral( L, "Couldn't load module library! (empty path)" );
		return -1;
	}

	/* A path (directory separator or platform extension) loads directly; a
	 * bare name goes through the gm{sv,cl}_<name>_<platform> recipe the
	 * searcher uses, resolved against the stashed absolute game dir. */
	nPath = strlen( pszPath );
	nExt = strlen( HL2SB_BinModExt() );
	if ( strchr( pszPath, '/' ) || strchr( pszPath, '\\' ) ||
	     ( nPath >= nExt && strcmp( pszPath + nPath - nExt, HL2SB_BinModExt() ) == 0 ) )
	{
		pszUse = pszPath;
	}
	else
	{
		lua_getfield( L, LUA_REGISTRYINDEX, "HL2SB_GAMEDIR" );
		pszGameDir = lua_tostring( L, -1 );
		lua_pop( L, 1 );
		snprintf( szPath, sizeof( szPath ), "%s/lua/bin/gm%s_%s_%s%s",
			pszGameDir ? pszGameDir : "", HL2SB_BinModPrefix( L ),
			pszPath, HL2SB_BinModSuffix(), HL2SB_BinModExt() );
		pszUse = szPath;
	}

	/* The name gmod13_open receives: the argument the caller passed, like
	 * require() hands the module name to the searcher's loader. */
	pszEntry = pszPath;

#ifdef _WIN32
	{
		HMODULE hLib;
		UINT uOldErrorMode = SetErrorMode( SEM_FAILCRITICALERRORS );
		hLib = LoadLibraryA( pszUse );
		SetErrorMode( uOldErrorMode );
		if ( hLib == NULL )
		{
			lua_pushfstring( L, "Couldn't load module library! (%s)", pszUse );
			return -1;
		}
		pfnOpen = ( lua_CFunction )GetProcAddress( hLib, "gmod13_open" );
		pfnClose = ( lua_CFunction )GetProcAddress( hLib, "gmod13_close" );
		if ( pfnOpen == NULL )
		{
			lua_pushfstring( L, "Couldn't find function in library! (%s)", pszUse );
			return -1;
		}
		HL2SB_BinModRegisterClose( L, pszUse, pfnClose );
	}
#else
	{
		void *hLib = dlopen( pszUse, RTLD_NOW );
		if ( hLib == NULL )
		{
			const char *pszDl = dlerror();
			lua_pushfstring( L, "Couldn't load module library! (%s) [%s]",
				pszUse, pszDl ? pszDl : "unknown dlopen failure" );
			return -1;
		}
		pfnOpen = ( lua_CFunction )dlsym( hLib, "gmod13_open" );
		pfnClose = ( lua_CFunction )dlsym( hLib, "gmod13_close" );
		if ( pfnOpen == NULL )
		{
			lua_pushfstring( L, "Couldn't find function in library! (%s)", pszUse );
			return -1;
		}
		HL2SB_BinModRegisterClose( L, pszUse, pfnClose );
	}
#endif

	lua_pushcfunction( L, pfnOpen );
	lua_pushstring( L, pszEntry );
	if ( lua_pcall( L, 1, 0, 0 ) != 0 )
		return -1;	/* the error note from gmod13_open sits on top */
	return 0;
}

#ifdef __cplusplus
} /* extern "C" */
#endif
